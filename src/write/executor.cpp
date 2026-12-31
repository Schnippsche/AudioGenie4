// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/executor.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "digest/hashes.hpp"
#include "formats/probe.hpp"
#include "io/source.hpp"
#include "io/targets.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/write_registry.hpp"
#include "write/aac_plan.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/verify_mp4.hpp"
#include "write/verify_asf.hpp"
#include "write/verify_ogg.hpp"
#include "write/verify_plan.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr size_t kId3HeaderSize = 10;

[[noreturn]] void mismatch(const std::string& what) {
    throw Failure(AG4_VERIFICATION_FAILED, "the written file does not verify: " + what);
}

bool copies_only(const WritePlan& plan) {
    return std::all_of(plan.steps.begin(), plan.steps.end(), [](const Step& s) { return s.kind == StepKind::Copy; });
}

// An Emit that is a whole ID3v2 tag: its first 10 bytes are the header with the size field (written last in place).
bool is_id3v2_tag(const Step& s) {
    return s.kind == StepKind::Emit && is_id3v2_tag_bytes(s.bytes);
}

// Touching ranges joined: the same audio, however a reader splits it.
std::vector<ByteRange> merged(const std::vector<ByteRange>& ranges) {
    std::vector<ByteRange> out;
    for (const ByteRange& r : ranges) {
        if (!out.empty() && out.back().end() == r.offset) out.back().length += r.length;
        else out.push_back(r);
    }
    return out;
}

bool same_ranges(const std::vector<ByteRange>& a, const std::vector<ByteRange>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const ByteRange& x, const ByteRange& y) { return x.offset == y.offset && x.length == y.length; });
}

// What the new file is made of, step by step, with the Copy steps that follow each other in the original joined: the planner copies the audio in
// the pieces of the reader's ranges, while the exact ranges are merged where they touch, so one range can lie across two Copy steps.
struct Piece {
    StepKind kind;
    ByteRange source;
    uint64_t length;   // in the new file
};

std::vector<Piece> pieces_of(const std::vector<Step>& steps) {
    std::vector<Piece> out;
    for (const Step& s : steps) {
        if (s.kind == StepKind::Copy && !out.empty() && out.back().kind == StepKind::Copy && out.back().source.end() == s.source.offset) {
            out.back().source.length += s.source.length;
            out.back().length += s.source.length;
        } else {
            out.push_back(Piece{s.kind, s.source, s.kind == StepKind::Copy ? s.source.length : s.kind == StepKind::Emit ? s.bytes.size() : 0});
        }
    }
    return out;
}

// Where the ranges of the original (each inside one Copy step: the verifier proved it for the audio) lie in the new file, in the order given (MP4: the order
// of the samples, which need not ascend).
std::vector<ByteRange> moved_by_plan(const WritePlan& plan, const std::vector<ByteRange>& old_ranges) {
    struct Run {
        ByteRange source;
        uint64_t at;   // where it begins in the new file
    };
    std::vector<Run> copies;
    uint64_t at = 0;
    for (const Piece& s : pieces_of(plan.steps)) {
        if (s.kind == StepKind::Copy) copies.push_back({s.source, at});
        at += s.length;
    }
    std::vector<ByteRange> out;
    out.reserve(old_ranges.size());
    for (const ByteRange& r : old_ranges) {
        auto it = std::upper_bound(copies.begin(), copies.end(), r.offset, [](uint64_t p, const Run& c) { return p < c.source.offset; });
        if (it != copies.begin()) --it;
        if (it == copies.end() || r.offset < it->source.offset || r.end() > it->source.end()) throw Failure(AG4_INTERNAL, "an audio range lies outside the Copy steps of a verified plan");
        out.push_back(ByteRange{it->at + (r.offset - it->source.offset), r.length});
    }
    return merged(out);
}

// The same audio in the order of the file, for the hash of a file read from its start.
std::vector<ByteRange> in_file_order(std::vector<ByteRange> ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
    return merged(ranges);
}

// Hashes the parts of a stream of bytes, given piece by piece in ascending order, that lie inside `ranges` (sorted, disjoint).
class RangeHasher {
public:
    explicit RangeHasher(std::vector<ByteRange> ranges) : ranges_(std::move(ranges)) {}

    void feed(uint64_t offset, std::span<const std::byte> data) {
        const uint64_t end = offset + data.size();
        while (next_ < ranges_.size() && ranges_[next_].end() <= offset) ++next_;
        for (size_t i = next_; i < ranges_.size() && ranges_[i].offset < end; ++i) {
            const uint64_t from = std::max(offset, ranges_[i].offset);
            const uint64_t to = std::min(end, ranges_[i].end());
            if (from < to) {
                hasher_.update(data.subspan(static_cast<size_t>(from - offset), static_cast<size_t>(to - from)));
                hashed_ += to - from;
            }
        }
    }
    uint64_t hashed() const noexcept { return hashed_; }
    std::vector<std::byte> finish() { return hasher_.finish(); }

private:
    std::vector<ByteRange> ranges_;
    size_t next_ = 0;
    Xxh3_128 hasher_;
    uint64_t hashed_ = 0;
};

uint64_t total_length(const std::vector<ByteRange>& ranges) {
    uint64_t total = 0;
    for (const ByteRange& r : ranges) total += r.length;
    return total;
}

// The identity of an opened file against the recorded one (Failure(FileChanged)).
void check_identity(const ByteSource& opened, const Identity& recorded) {
    const FileStat* stat = opened.opened_stat();
    if (!stat) throw Failure(AG4_UNSUPPORTED, "the file system backend gives no identity of an open file: the save cannot check it");
    verify_identity(opened, *stat, recorded);
}

void compare_models(const FileModel& old_model, const FileModel& now, const WritePlan& plan) {
    const FormatInfo& a = old_model.format;
    const FormatInfo& b = now.format;
    if (a.container != b.container || a.codec != b.codec || a.version != b.version || a.layer != b.layer || a.profile != b.profile)
        mismatch("the format differs");
    const AudioProperties& x = old_model.audio;
    const AudioProperties& y = now.audio;
    const auto check = [](bool equal, const char* what) {
        if (!equal) mismatch(std::string("the audio property '") + what + "' differs");
    };
    check(x.sample_rate == y.sample_rate, "sample rate");
    check(x.channels == y.channels, "channels");
    check(x.mode == y.mode, "channel mode");
    // FLAC: the mask is a field of the Vorbis comment, which the save may change, or follows from the channels, compared above
    const bool in_comment = a.codec == Codec::Flac && (a.container == Container::Flac || a.container == Container::Ogg);
    check(in_comment || x.speaker_mask == y.speaker_mask, "speaker mask");
    check(x.bits_per_sample == y.bits_per_sample, "bits per sample");
    check(x.samples == y.samples, "samples");
    check(x.samples_exact == y.samples_exact, "samples exact");
    // Ogg: the average is taken over all pages, those of the comment too, and stands for the nominal one where the stream names none.
    const bool ogg = a.container == Container::Ogg;
    const bool derived = ogg && x.bitrate_nominal == x.bitrate_average && y.bitrate_nominal == y.bitrate_average;
    check(ogg || x.bitrate_average == y.bitrate_average, "average bitrate");
    check(derived || x.bitrate_nominal == y.bitrate_nominal, "nominal bitrate");
    check(x.vbr == y.vbr, "vbr");
    if (!plan.gapless_changed) {   // MP4 (S14): these two stood in iTunSMPB, which the save changes, and a warning said so
        check(x.encoder_delay == y.encoder_delay, "encoder delay");
        check(x.encoder_padding == y.encoder_padding, "encoder padding");
    }
    check(x.rate_multiplier == y.rate_multiplier, "rate multiplier");
    check(x.output_gain_q8 == y.output_gain_q8, "output gain");
    check(x.input_sample_rate == y.input_sample_rate, "input sample rate");
}

// Every Emit region of the new file read back and compared with the plan's bytes.
void compare_emits(const ByteSource& written, const WritePlan& plan) {
    uint64_t at = 0;
    std::vector<std::byte> back;
    for (const Step& s : plan.steps) {
        if (s.kind == StepKind::Emit && !s.bytes.empty()) {
            back.resize(s.bytes.size());
            if (written.read_at(at, back) != back.size() || !std::equal(back.begin(), back.end(), s.bytes.begin()))
                mismatch("the bytes at " + std::to_string(at) + " are not the new " + std::to_string(s.bytes.size()) + " bytes of the plan");
        }
        if (s.kind == StepKind::Copy) at += s.source.length;
        else if (s.kind == StepKind::Emit) at += s.bytes.size();
    }
}

struct Expected {
    std::vector<std::byte> whole;   // XXH3-128 of every byte the plan puts into the new file
    std::vector<std::byte> audio;   // XXH3-128 of the original's exact audio ranges
    uint64_t audio_bytes = 0;
};

class Executor {
public:
    Executor(Vfs& vfs, const Path& path, const Identity& recorded, const FileModel& old_model, const AudioRanges& exact_audio, const WritePlan& plan,
             const ConfigValues& config, CallContext& context, const ExecutorOptions& options)
        : vfs_(vfs), path_(path), recorded_(recorded), old_model_(old_model), exact_audio_(exact_audio), plan_(plan), config_(config),
          context_(context), options_(options), full_(config.get_enum<VerifyLevel>(AG4_OPT_VERIFY) != VerifyLevel::Structure),
          sync_to_disk_(config.get_int(AG4_OPT_SYNC_TO_DISK) != 0),
          block_(static_cast<uint64_t>(std::max<int64_t>(config.get_int(AG4_OPT_COPY_BLOCK_SIZE), 1))) {}

    SaveReport run(FileModel& model_out, Identity& identity_out) {
        report_.warnings = plan_.warnings;
        report_.infos = plan_.infos;
        if (plan_.old_size != recorded_.stat.size)
            throw Failure(AG4_INTERNAL, "the plan was made for a file of " + std::to_string(plan_.old_size) + " bytes, the recorded identity has " +
                                            std::to_string(recorded_.stat.size));
        check_identity_first();
        const bool in_place = plan_.mode == PlanMode::InPlace;
        const SaveTarget target =
            in_place ? precheck_inplace(vfs_, path_)
                     : precheck_rebuild(vfs_, path_, PrecheckOptions{config_.get_int(AG4_OPT_ALLOW_BREAKING_HARD_LINKS) != 0});
        if (target.followed_link) report_.infos.push_back("the save worked on the target of the symbolic link: '" + target.path + "'");
        const WriteRegistry::Claim claim =
            process_write_registry().claim(file_id_of(recorded_.stat), static_cast<uint32_t>(config_.get_int(AG4_OPT_LOCK_TIMEOUT_MS)));
        std::unique_ptr<WritableFile> original = vfs_.open_readwrite(target.path);   // the write lock, held to the end
        check_identity(*original, recorded_);   // the lock protects this file only if the name still leads to it (concept 4.3)
        if (old_model_.format.container == Container::Mp4) verify_mp4_positions(plan_, *original, config_.limits());   // nothing is written yet
        if (old_model_.format.container == Container::Asf) verify_asf_header(plan_, *original, old_model_, config_.limits());
        if (old_model_.format.container == Container::Ogg) verify_ogg_pages(plan_, *original, old_model_, config_.limits());
        FileModel written_model;
        uint64_t sample = 0;
        if (in_place) {
            write_in_place(*original, written_model, sample);
            original.reset();   // closed before the identity is taken: closing a written handle may set its time
        } else {
            rebuild(target, original, written_model, sample);
        }
        identity_out = identity_of_written(target.path, sample);
        model_out = std::move(written_model);
        return std::move(report_);
    }

    SaveReport nothing(FileModel& model_out, Identity& identity_out) {
        report_.warnings = plan_.warnings;
        report_.infos = plan_.infos;
        model_out = old_model_;
        identity_out = recorded_;
        return std::move(report_);
    }

private:
    void check_identity_first() {
        try {
            const std::unique_ptr<ByteSource> now = vfs_.open_read(path_);
            check_identity(*now, recorded_);
        } catch (const Failure& f) {
            if (f.status() == AG4_NOT_FOUND) throw Failure(AG4_FILE_CHANGED, "the file changed since it was analyzed: it is gone");
            throw;
        }
    }

    // ---- in place (concept 6.4)

    void write_regions(WritableFile& file, const std::vector<const Step*>& emits, const std::vector<std::vector<std::byte>>& contents) {
        // payloads first (an ID3v2 tag: its frames and padding behind the header), ...
        for (size_t i = 0; i < emits.size(); ++i) {
            const std::span<const std::byte> bytes(contents[i]);
            if (is_id3v2_tag(*emits[i])) {
                if (bytes.size() > kId3HeaderSize) file.write_at(emits[i]->source.offset + kId3HeaderSize, bytes.subspan(kId3HeaderSize));
            } else {
                file.write_at(emits[i]->source.offset, bytes);
            }
        }
        // ... the headers with their size fields last
        for (size_t i = 0; i < emits.size(); ++i)
            if (is_id3v2_tag(*emits[i])) file.write_at(emits[i]->source.offset, std::span<const std::byte>(contents[i]).first(kId3HeaderSize));
    }

    void write_in_place(WritableFile& file, FileModel& written_model, uint64_t& sample) {
        if (!plan_.in_place_capable()) throw Failure(AG4_INTERNAL, "the plan says InPlace but it is not in-place capable");
        std::vector<const Step*> emits;
        std::vector<std::vector<std::byte>> new_bytes, old_bytes;
        for (const Step& s : plan_.steps) {
            if (s.kind != StepKind::Emit) continue;
            emits.push_back(&s);
            new_bytes.push_back(s.bytes);
        }
        const uint64_t total = plan_.changed_bytes();
        context_.progress(0, static_cast<int64_t>(total));   // the one cancel point: nothing is written yet
        for (const Step* s : emits) {   // the original bytes of every region, before the first write
            std::vector<std::byte> saved(s->bytes.size());
            read_exact(file, s->source.offset, saved);
            old_bytes.push_back(std::move(saved));
        }
        try {
            write_regions(file, emits, new_bytes);
            if (sync_to_disk_) file.sync();
            compare_emits(file, plan_);
            written_model = read_written(file);
            compare_models(old_model_, written_model, plan_);
            if (full_) {
                const AudioRanges now = ranges_to_protect(file, written_model, config_.limits());
                if (!same_ranges(merged(now.ranges), merged(exact_audio_.ranges))) mismatch("the exact audio ranges moved");
            } else {
                check_audio_start(written_model, merged(exact_audio_.ranges));
                check_audio_inside_limit(written_model, merged(exact_audio_.ranges));
            }
            sample = read_content_sample(file);
        } catch (...) {
            const std::exception_ptr failure = std::current_exception();
            bool restored = false;
            try {
                write_regions(file, emits, old_bytes);
                file.sync();   // always: the restore is the repair of a failed save
                restored = true;
            } catch (...) {
            }
            const std::string note = restored ? "; the original bytes were written back" : "; the original bytes could NOT be written back";
            try {
                std::rethrow_exception(failure);
            } catch (const Failure& f) {
                if (f.status() == AG4_VERIFICATION_FAILED) throw Failure(AG4_VERIFICATION_FAILED, f.what() + note);
                throw Failure(AG4_WRITE_FAILED, std::string("the in-place write failed (") + ag4_status_name(f.status()) + "): " + f.what() + note);
            }
        }
        report_.kind = SaveKind::InPlace;
        report_.strategy = WriteStrategy::InPlaceOnly;
        report_.bytes_written = total;
    }

    void check_audio_start(const FileModel& written_model, const std::vector<ByteRange>& expected) {
        const std::vector<ByteRange>& now = written_model.audio_ranges.ranges;
        if (written_model.format.container == Container::Mp4) {   // the model holds the payloads of the mdat boxes, not the samples: they are compared whole
            if (!same_ranges(merged(now), moved_by_plan(plan_, merged(old_model_.audio_ranges.ranges)))) mismatch("the media data do not lie where they should");
            return;
        }
        if (written_model.format.container == Container::Ogg) {   // the model names the first page, the exact ranges begin in the body of the first audio page
            uint64_t at = 0;
            for (const Step& s : plan_.steps) {
                if (s.source.length > 0 && s.source.offset == old_model_.audio_ranges.ranges.front().offset) break;
                at += new_length(s);
            }
            if (now.empty() || now.front().offset != at) mismatch("the first page does not stand where it should");
            return;
        }
        if (now.empty() != expected.empty() || (!now.empty() && now.front().offset != expected.front().offset)) mismatch("the audio does not begin where it should");
    }

    // Verify Structure reads no audio, but the limit the reader gives for the new file shows audio that fell behind it into a tag (found by fuzz_write: an
    // ID3v1 tag behind bytes "TAG+" inside a frame makes them an enhanced tag; a later removal of that tag would cut the frame).  `expected` is sorted.
    // MPEG audio, Monkey's Audio, WavPack, TTA, raw AAC and Ogg: their readers set the limit to the start of the tags at the end.  Whether it means the same in the other readers is not checked.
    void check_audio_inside_limit(const FileModel& written_model, const std::vector<ByteRange>& expected) {
        const Container c = written_model.format.container;
        if ((c != Container::MpegAudio && c != Container::Ogg && !is_ape_audio(c) && !is_aac(c) && c != Container::Tta && c != Container::Musepack) || expected.empty()) return;
        if (expected.back().end() > written_model.audio_ranges.limit) mismatch("the reader takes the end of the audio for a tag");
    }

    // ---- rebuild (concept 6.3)

    void rebuild(const SaveTarget& target, std::unique_ptr<WritableFile>& original, FileModel& written_model, uint64_t& sample) {
        const uint64_t new_size = plan_.new_size();
        const uint64_t total = full_ && new_size <= uint64_t{INT64_MAX} / 2 ? new_size * 2 : new_size;   // the writing, and the reading of the verification
        context_.progress(0, static_cast<int64_t>(total));   // nothing is created yet
        TempFile temp = create_temp(vfs_, target.directory, target.name, options_.tokens ? options_.tokens : random_tokens());
        try {
            const Expected expected = write_steps(*original, *temp.file, total);
            context_.progress(static_cast<int64_t>(new_size), static_cast<int64_t>(total));   // before the sync
            temp.file->sync();   // always (concept 6.3 step 4): no option switches it off
            written_model = verify_new_file(*temp.file, expected, new_size, total);
            sample = read_content_sample(*temp.file);
            temp.file.reset();   // complete and closed before its metadata is set (a handle that wrote would set the time again)
            vfs_.copy_metadata(target.path, temp.path, MetadataOptions{config_.get_int(AG4_OPT_KEEP_MODIFICATION_TIME) != 0});
            for (std::string& line : vfs_.take_diagnostics()) report_.warnings.push_back(std::move(line));
            context_.progress(static_cast<int64_t>(total), static_cast<int64_t>(total));   // the last cancel point: before the replacement
        } catch (...) {
            temp.file.reset();
            try {
                vfs_.remove(temp.path);
            } catch (...) {
            }
            throw;
        }
        replace(target, temp.path);
        original.reset();   // the lock ends with the replacement
        if (sync_to_disk_) {
            try {
                vfs_.sync_directory(target.directory);
            } catch (const Failure& f) {
                report_.warnings.push_back(std::string("the directory could not be synced after the replacement: ") + f.what());
            }
        }
        report_.kind = SaveKind::Rebuild;
        report_.strategy = WriteStrategy::AlwaysRebuild;
        report_.bytes_written = new_size;
    }

    Expected write_steps(const ByteSource& original, WritableFile& out, uint64_t total) {
        Xxh3_128 whole;
        RangeHasher audio(in_file_order(exact_audio_.ranges));
        uint64_t largest = 0;
        for (const Step& s : plan_.steps)
            if (s.kind == StepKind::Copy) largest = std::max(largest, s.source.length);
        std::vector<std::byte> block(static_cast<size_t>(std::min(block_, std::max<uint64_t>(largest, 1))));
        uint64_t at = 0;
        for (const Step& s : plan_.steps) {
            if (s.kind == StepKind::Emit) {
                if (!s.bytes.empty()) out.write_at(at, s.bytes);
                whole.update(s.bytes);
                at += s.bytes.size();
            } else if (s.kind == StepKind::Copy) {
                for (uint64_t done = 0; done < s.source.length;) {
                    const std::span<std::byte> piece(block.data(), static_cast<size_t>(std::min<uint64_t>(block.size(), s.source.length - done)));
                    read_exact(original, s.source.offset + done, piece);
                    out.write_at(at, piece);
                    whole.update(piece);
                    audio.feed(s.source.offset + done, piece);
                    done += piece.size();
                    at += piece.size();
                    context_.progress(static_cast<int64_t>(at), static_cast<int64_t>(total));   // between the blocks of the copy
                }
            }
        }
        Expected e;
        e.audio_bytes = audio.hashed();
        if (e.audio_bytes != total_length(exact_audio_.ranges)) throw Failure(AG4_INTERNAL, "the copy did not pass every audio byte of the original");
        e.whole = whole.finish();
        e.audio = audio.finish();
        return e;
    }

    // The reader's verdict on the new file.  A file that the reader does not take for what it was (found by fuzz_write: a file whose few frames are behind
    // a tag that grew, past the first half of the data where the reader looks for a run of frames) is a failed verification, never a bare reader error.
    // So is a file that exceeds a limit of the reader only once written (found by fuzz_write on a FLAC file with 32 tags: the new comment block is the 33rd).
    FileModel read_written(const ByteSource& written) {
        try {
            return read_model(written, extension_of(path_), config_, false);
        } catch (const Failure& f) {
            if (f.status() == AG4_UNSUPPORTED_FORMAT || f.status() == AG4_INVALID_STRUCTURE || f.status() == AG4_TRUNCATED || f.status() == AG4_LIMIT_EXCEEDED)
                mismatch(std::string("the reader does not take it for the same kind of file: ") + f.what());
            throw;
        }
    }

    FileModel verify_new_file(const ByteSource& written, const Expected& expected, uint64_t new_size, uint64_t total) {
        if (written.size() != new_size)
            mismatch("it has " + std::to_string(written.size()) + " bytes, the plan " + std::to_string(new_size));
        FileModel model = read_written(written);
        compare_models(old_model_, model, plan_);
        const std::vector<ByteRange> moved = moved_by_plan(plan_, merged(exact_audio_.ranges));
        if (!full_) {
            check_audio_start(model, moved);
            check_audio_inside_limit(model, moved);
            compare_emits(written, plan_);
            return model;
        }
        const AudioRanges now = ranges_to_protect(written, model, config_.limits());
        if (!same_ranges(merged(now.ranges), moved)) mismatch("the exact audio ranges are not those of the original moved by the plan");
        Xxh3_128 whole;
        RangeHasher audio(in_file_order(now.ranges));
        std::vector<std::byte> block(static_cast<size_t>(std::min(block_, std::max<uint64_t>(new_size, 1))));
        for (uint64_t at = 0; at < new_size;) {
            const std::span<std::byte> piece(block.data(), static_cast<size_t>(std::min<uint64_t>(block.size(), new_size - at)));
            read_exact(written, at, piece);   // read again from the new file (concept 6.3 step 5)
            whole.update(piece);
            audio.feed(at, piece);
            at += piece.size();
            context_.progress(static_cast<int64_t>(new_size + at), static_cast<int64_t>(total));
        }
        if (audio.hashed() != expected.audio_bytes || audio.finish() != expected.audio) mismatch("the audio digest differs from the original's");
        if (whole.finish() != expected.whole) mismatch("its bytes are not the bytes of the plan");
        return model;
    }

    void replace(const SaveTarget& target, const Path& temp) {
        Path backup;
        if (options_.use_backup) {
            const std::optional<Artifact> a = parse_artifact(temp.substr(temp.rfind('/') + 1));
            if (!a) throw Failure(AG4_INTERNAL, "the temporary name is not one of ours");
            backup = temp.substr(0, temp.rfind('/') + 1) + artifact_name(target.name, ArtifactKind::Backup, a->token);
        }
        try {
            vfs_.replace(target.path, temp, backup);
        } catch (const Failure& f) {
            bool original_in_place = true;   // the original is under its name again (or never left it)
            if (f.status() == AG4_REPLACE_INCOMPLETE) {
                original_in_place = false;
                if (!backup.empty()) {
                    try {
                        vfs_.rename_new(backup, target.path);   // the original name must not stay empty
                        original_in_place = true;
                    } catch (...) {
                    }
                }
            }
            if (original_in_place) {
                try {
                    vfs_.remove(temp);
                } catch (...) {
                }
            }
            throw;
        } catch (...) {   // a crash of the simulation and the like: try to leave nothing behind, as above
            try {
                vfs_.remove(temp);
            } catch (...) {
            }
            throw;
        }
    }

    // ---- after the writing

    // The identity of the file now at `path`, which must be the file just written (its size and content sample); an empty Identity, which matches
    // no file, if it cannot be taken or the file is another one.
    Identity identity_of_written(const Path& path, uint64_t sample) {
        try {
            const std::unique_ptr<ByteSource> now = vfs_.open_read(path);
            if (const FileStat* stat = now->opened_stat()) {
                Identity id = record_identity(*now, *stat);
                if (id.stat.size == plan_.new_size() && id.sample == sample) return id;
                report_.warnings.push_back("the file changed right after it was written: the handle will report FileChanged");
            } else {
                report_.warnings.push_back("the identity of the written file is not available: the handle will report FileChanged");
            }
        } catch (const Failure& f) {
            report_.warnings.push_back(std::string("the identity of the written file could not be read (") + f.what() + "): the handle will report FileChanged");
        }
        return Identity{};
    }

    Vfs& vfs_;
    const Path& path_;
    const Identity& recorded_;
    const FileModel& old_model_;
    const AudioRanges& exact_audio_;
    const WritePlan& plan_;
    const ConfigValues& config_;
    CallContext& context_;
    const ExecutorOptions& options_;
    const bool full_;
    const bool sync_to_disk_;
    const uint64_t block_;
    SaveReport report_;
};

}  // namespace

SaveReport execute_save(Vfs& vfs, const Path& path, const Identity& recorded, const FileModel& old_model, const AudioRanges& exact_audio,
                        const WritePlan& plan, const ConfigValues& config, CallContext& context, FileModel& model_out, Identity& identity_out,
                        const ExecutorOptions& options) {
    // Found by fuzz_write: without audio frames nothing can be protected or verified (the reader's estimate and the exact scan may disagree about
    // where "the audio" begins), so such a file is not written.
    if (exact_audio.ranges.empty()) throw Failure(AG4_UNSUPPORTED, "the file has no audio frames that can be found; the tags of a file without audio are not written");
    verify_plan(plan, old_model, exact_audio, config.limits());   // before anything else, every time
    if (plan.mode == PlanMode::InPlace && !plan.in_place_capable()) throw Failure(AG4_INTERNAL, "the plan says InPlace but it is not in-place capable");
    WritePlan patched;   // the verified patches written into the Emit bytes (a copy only when there are patches); outlives the Executor, which holds it by reference
    const WritePlan& effective = with_patches_applied(plan, patched);
    Executor executor(vfs, path, recorded, old_model, exact_audio, effective, config, context, options);
    if (copies_only(effective)) return executor.nothing(model_out, identity_out);
    return executor.run(model_out, identity_out);
}

}  // namespace ag4
