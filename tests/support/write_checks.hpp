// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Helpers of the M3 write tests: MP3 files built with the MPEG and ID3v2 builders, opened in memory through the C API (so that the model is the
// one a handle holds), the new file a WritePlan describes, and checks of a plan against the model of the original.  The deliberately broken
// planners come with the verifier (Task 5); the recording and spoiling Vfs with the executor (Task 6).

#include "abi/guard.hpp"
#include "io/source.hpp"
#include "io/vfs.hpp"
#include "model/model.hpp"
#include "session/file.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mpeg_builder.hpp"
#include "write/plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace writecheck {

using Bytes = std::vector<std::byte>;
namespace ib = id3v2_builder;
namespace mb = testsupport::mpegb;

inline void put_le32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// 10000 bytes of MPEG 1 Layer III frames at 128 kbit/s and 48 kHz: 16 frames of 385 bytes (padding bit set) and 10 of 384.
inline Bytes audio_10000() {
    Bytes all;
    for (int i = 0; i < 26; ++i) {
        mb::FrameSpec s;
        s.sample_rate = 48000;
        s.padding = i < 16;
        mb::append(all, mb::frame(s));
    }
    return all;
}

// An ID3v2.3 tag of exactly `total` bytes: TIT2 and TPE1 (Latin-1), then zero padding.
inline Bytes id3v2_tag(size_t total, const std::string& title = "Old title", const std::string& artist = "Old artist", int version = 3) {
    auto text_frame = [&](const char* id, const std::string& value) {
        Bytes data = ib::b({0});
        ib::put(data, ib::text(value));
        return ib::frame(id, data, 0, version);
    };
    Bytes body = text_frame("TIT2", title);
    ib::put(body, text_frame("TPE1", artist));
    return ib::tag_bytes(version, 0, body, total - 10 - body.size());
}

// An ID3v1.1 tag by hand: "TAG", title, artist, album (30 each), year (4), comment (28), 0, track, genre.
inline Bytes id3v1_tag(const std::string& title = "Old title", const std::string& artist = "Old artist", uint8_t track = 3, uint8_t genre = 17) {
    Bytes b(128, std::byte{0});
    auto put = [&](size_t at, const std::string& s) {
        for (size_t i = 0; i < s.size(); ++i) b[at + i] = static_cast<std::byte>(s[i]);
    };
    put(0, "TAG");
    put(3, title);
    put(33, artist);
    put(63, "Old album");
    put(93, "1999");
    put(97, "Old comment");
    b[126] = static_cast<std::byte>(track);
    b[127] = static_cast<std::byte>(genre);
    return b;
}

// The 227 bytes of an enhanced tag "TAG+" (title, artist, album continuations of 60 bytes, speed, genre 30, start and end time 6 each).
inline Bytes tag_plus(const std::string& title, const std::string& artist, const std::string& album) {
    Bytes b(227, std::byte{0});
    auto put = [&](size_t at, const std::string& s) {
        for (size_t i = 0; i < s.size(); ++i) b[at + i] = static_cast<std::byte>(s[i]);
    };
    put(0, "TAG+");
    put(4, title);
    put(64, artist);
    put(124, album);
    put(185, "Plus genre");
    put(215, "000:00");
    put(221, "001:00");
    return b;
}

// An APE v2 tag with one text item and a footer only.
inline Bytes ape_tag(const std::string& key, const std::string& value) {
    Bytes body;
    put_le32(body, static_cast<uint32_t>(value.size()));
    put_le32(body, 0);
    mb::append(body, mb::text(key));
    body.push_back(std::byte{0});
    mb::append(body, mb::text(value));
    Bytes footer = mb::text("APETAGEX");
    put_le32(footer, 2000);
    put_le32(footer, static_cast<uint32_t>(body.size() + 32));
    put_le32(footer, 1);
    put_le32(footer, 0);
    footer.resize(footer.size() + 8, std::byte{0});
    return mb::cat({body, footer});
}

// A file opened in memory through ag4_open: the model a handle holds, and the bytes.
struct Mp3 {
    testsupport::MemoryStream stream;
    ag4_io io{};
    ag4_file* file = nullptr;
    explicit Mp3(Bytes data) {
        stream.data = std::move(data);
        io = testsupport::memory_io(stream, "mp3");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        if (ag4_open(nullptr, &o, &file, nullptr) != AG4_OK) throw ag4::Failure(AG4_INTERNAL, "the test file does not open");
    }
    ~Mp3() { ag4_close(file); }
    Mp3(const Mp3&) = delete;
    Mp3& operator=(const Mp3&) = delete;
    const ag4::FileModel& model() const { return file->model; }
    const Bytes& bytes() const { return stream.data; }
    ag4::MemorySource source() const { return ag4::MemorySource(stream.data); }
};

// The new file the plan describes, made from the bytes of the original (Copy: the original bytes, Emit: its bytes, Removed: nothing).
inline Bytes apply_plan(const ag4::WritePlan& plan, const Bytes& original) {
    const ag4::WritePlan p = ag4::apply_patches(plan);
    Bytes out;
    for (const ag4::Step& s : p.steps) {
        if (s.kind == ag4::StepKind::Copy)
            out.insert(out.end(), original.begin() + static_cast<std::ptrdiff_t>(s.source.offset),
                       original.begin() + static_cast<std::ptrdiff_t>(s.source.end()));
        else if (s.kind == ag4::StepKind::Emit)
            out.insert(out.end(), s.bytes.begin(), s.bytes.end());
    }
    return out;
}

inline const char* step_name(ag4::StepKind k) {
    switch (k) {
        case ag4::StepKind::Copy: return "Copy";
        case ag4::StepKind::Emit: return "Emit";
        case ag4::StepKind::Removed: return "Removed";
    }
    return "?";
}

// One line per step ("Emit [0,4096) Tag 4096 bytes"), for the messages of failed checks.
inline std::string describe(const ag4::WritePlan& plan) {
    static const char* const kinds[] = {"?", "Audio", "ContainerMeta", "Tag", "Padding", "Opaque", "Trailing"};
    std::string s;
    for (const ag4::Step& st : plan.steps) {
        s += std::string(step_name(st.kind)) + " [" + std::to_string(st.source.offset) + "," + std::to_string(st.source.end()) + ") " +
             kinds[static_cast<unsigned>(st.range) < 7 ? static_cast<unsigned>(st.range) : 0];
        if (st.kind == ag4::StepKind::Emit) s += " " + std::to_string(st.bytes.size()) + " bytes";
        if (!st.reason.empty()) s += " \"" + st.reason + "\"";
        s += "\n";
    }
    return s;
}

// Every byte of the original in exactly one step, the steps in the order of the original (an insertion: an empty source range at the current
// position).  An independent statement of the coverage rule of concept 6.2 for the planner tests (the verifier of Task 5 is the real check).
inline bool accounts_for_every_byte(const ag4::WritePlan& plan) {
    uint64_t p = 0;
    for (const ag4::Step& s : plan.steps) {
        if (s.source.offset != p) return false;
        p += s.source.length;
    }
    return p == plan.old_size;
}

// Every audio range of the model lies inside one Copy step of kind Audio.
inline bool audio_copied(const ag4::WritePlan& plan, const ag4::FileModel& model) {
    for (const ag4::ByteRange& a : model.audio_ranges.ranges) {
        bool inside = false;
        for (const ag4::Step& s : plan.steps)
            if (s.kind == ag4::StepKind::Copy && s.range == ag4::RangeKind::Audio && s.source.offset <= a.offset && a.end() <= s.source.end()) inside = true;
        if (!inside) return false;
    }
    return true;
}

inline bool all_copies(const ag4::WritePlan& plan) {
    for (const ag4::Step& s : plan.steps)
        if (s.kind != ag4::StepKind::Copy) return false;
    return true;
}

// ---- the deliberately broken planners (Task 5; Task 7 reuses them): each takes a valid plan and returns one the verifier must reject.

// The first Emit of the plan that is a whole ID3v2 tag (RangeKind::Tag, begins with "ID3"), or null.
inline ag4::Step* first_id3_tag_emit(ag4::WritePlan& plan) {
    for (ag4::Step& s : plan.steps)
        if (s.kind == ag4::StepKind::Emit && s.range == ag4::RangeKind::Tag && s.bytes.size() >= 10 && s.bytes[0] == std::byte{'I'} &&
            s.bytes[1] == std::byte{'D'} && s.bytes[2] == std::byte{'3'})
            return &s;
    return nullptr;
}

// Loses a byte: the first Copy longer than one byte (else the first step with a longer source) forgets its last original byte.  Coverage: a gap.
inline ag4::WritePlan broken_drop_byte(ag4::WritePlan plan) {
    for (const bool copies_only : {true, false})
        for (ag4::Step& s : plan.steps)
            if (s.source.length > 1 && (!copies_only || s.kind == ag4::StepKind::Copy)) {
                --s.source.length;
                return plan;
            }
    plan.old_size += 1;   // nothing to shorten: the plan then stops short of the file
    return plan;
}

// Moves the audio: the step that holds the first audio byte changes places with its predecessor (with its successor if it is the first), so the audio
// lands in the wrong order.  Coverage: a step backwards.
inline ag4::WritePlan broken_move_audio(ag4::WritePlan plan, const ag4::AudioRanges& audio) {
    if (audio.ranges.empty() || plan.steps.size() < 2) return plan;
    const uint64_t at = audio.ranges.front().offset;
    for (size_t i = 0; i < plan.steps.size(); ++i) {
        const ag4::Step& s = plan.steps[i];
        if (s.source.offset <= at && at < s.source.end()) {
            std::swap(plan.steps[i], plan.steps[i > 0 ? i - 1 : 1]);
            return plan;
        }
    }
    return plan;
}

// Forgets the padding: the first ID3v2 tag is emitted without its trailing zero bytes (one byte shorter if it has no padding) while its size field
// still counts them.  Limits: a synchsafe size that does not match the tag.
inline ag4::WritePlan broken_forget_padding(ag4::WritePlan plan) {
    if (ag4::Step* tag = first_id3_tag_emit(plan)) {
        const size_t before = tag->bytes.size();
        while (tag->bytes.size() > 10 && tag->bytes.back() == std::byte{0}) tag->bytes.pop_back();
        if (tag->bytes.size() == before) tag->bytes.pop_back();
    }
    return plan;
}

// An ID3v2.3 tag of `total` bytes (a valid header whose size field is total - 10, at most 2^28 - 1) in place of the first tag Emit.  Limits.
inline ag4::WritePlan broken_oversized_tag(ag4::WritePlan plan, uint64_t total) {
    if (ag4::Step* tag = first_id3_tag_emit(plan)) {
        const uint64_t field = total - 10 < (uint64_t{1} << 28) ? total - 10 : (uint64_t{1} << 28) - 1;
        tag->bytes.assign(static_cast<size_t>(total), std::byte{0});
        tag->bytes[0] = std::byte{'I'};
        tag->bytes[1] = std::byte{'D'};
        tag->bytes[2] = std::byte{'3'};
        tag->bytes[3] = std::byte{3};
        for (int i = 0; i < 4; ++i) tag->bytes[6 + i] = static_cast<std::byte>((field >> (7 * (3 - i))) & 0x7F);
    }
    return plan;
}

// ---- a Vfs that records the calls of the executor and can spoil one write (Task 6; Task 7 reuses it).

// Wraps another Vfs.  Every call is a line of `log` ("write <path> <offset> <length>", "sync <path>", "create_exclusive <path>", "open_readwrite
// <path>", "open_read <path>", "replace <original> <replacement> <backup>", "rename_new", "remove", "sync_directory", "copy_metadata", "facts",
// "resolve", "exists", "list"; reads are not logged).  `flip_write` = n: the n-th write_at (counted from 0) reaches the inner file with one byte
// flipped (the middle one): a disk that took the write wrong, for the verification.  `before(op, path)` runs before a call reaches the inner Vfs
// (to change the file between two steps of the executor).
// Task 7 uses it to build deliberately broken executors without touching the real one (a check that cannot fail is a bug): `drop_sync` = every
// sync() of a file does nothing; `drop_remove` = remove() does nothing (the temporary file stays); `drop_writes_after_error` = once a write_at of a
// file has thrown, later writes to it vanish (no restore); `scribble_at` = the first write_at is followed by a stray byte at that offset of the same
// file (a write into the audio region).
class TapVfs final : public ag4::Vfs {
public:
    explicit TapVfs(ag4::Vfs& inner) : inner_(inner) {}

    std::vector<std::string> log;
    int64_t flip_write = -1;
    bool drop_sync = false;
    bool drop_remove = false;
    bool drop_writes_after_error = false;
    int64_t scribble_at = -1;
    std::function<void(const std::string& op, const ag4::Path& path)> before;

    // The lines of `log` that begin with `prefix`.
    std::vector<std::string> lines(const std::string& prefix) const {
        std::vector<std::string> out;
        for (const std::string& l : log)
            if (l.rfind(prefix, 0) == 0) out.push_back(l);
        return out;
    }
    // The position of the first line that begins with `prefix`, or -1.
    int64_t first(const std::string& prefix) const {
        for (size_t i = 0; i < log.size(); ++i)
            if (log[i].rfind(prefix, 0) == 0) return static_cast<int64_t>(i);
        return -1;
    }
    int64_t last(const std::string& prefix) const {
        for (size_t i = log.size(); i-- > 0;)
            if (log[i].rfind(prefix, 0) == 0) return static_cast<int64_t>(i);
        return -1;
    }

    std::unique_ptr<ag4::WritableFile> create_exclusive(const ag4::Path& path) override {
        note("create_exclusive", path);
        return std::make_unique<File>(*this, path, inner_.create_exclusive(path));
    }
    std::unique_ptr<ag4::WritableFile> open_readwrite(const ag4::Path& path) override {
        note("open_readwrite", path);
        return std::make_unique<File>(*this, path, inner_.open_readwrite(path));
    }
    std::unique_ptr<ag4::ByteSource> open_read(const ag4::Path& path) override {
        note("open_read", path);
        return inner_.open_read(path);
    }
    void replace(const ag4::Path& original, const ag4::Path& replacement, const ag4::Path& backup) override {
        note("replace", original + " " + replacement + " " + backup);
        inner_.replace(original, replacement, backup);
    }
    void rename_new(const ag4::Path& from, const ag4::Path& to) override {
        note("rename_new", from + " " + to);
        inner_.rename_new(from, to);
    }
    void remove(const ag4::Path& path) override {
        note("remove", path);
        if (drop_remove) return;
        inner_.remove(path);
    }
    void sync_directory(const ag4::Path& dir) override {
        note("sync_directory", dir);
        inner_.sync_directory(dir);
    }
    std::vector<std::string> list(const ag4::Path& dir) override {
        note("list", dir);
        return inner_.list(dir);
    }
    bool exists(const ag4::Path& path) override {
        note("exists", path);
        return inner_.exists(path);
    }
    ag4::FileFacts facts(const ag4::Path& path) override {
        note("facts", path);
        return inner_.facts(path);
    }
    ag4::Path resolve(const ag4::Path& path) override {
        note("resolve", path);
        return inner_.resolve(path);
    }
    void copy_metadata(const ag4::Path& from, const ag4::Path& to, const ag4::MetadataOptions& options) override {
        note("copy_metadata", from + " " + to);
        inner_.copy_metadata(from, to, options);
    }
    std::vector<std::string> take_diagnostics() override { return inner_.take_diagnostics(); }

private:
    class File final : public ag4::WritableFile {
    public:
        File(TapVfs& owner, ag4::Path path, std::unique_ptr<ag4::WritableFile> inner) : owner_(owner), path_(std::move(path)), inner_(std::move(inner)) {}
        uint64_t size() const override { return inner_->size(); }
        size_t read_at(uint64_t offset, std::span<std::byte> dst) const override { return inner_->read_at(offset, dst); }
        void write_at(uint64_t offset, std::span<const std::byte> data) override {
            owner_.note("write", path_ + " " + std::to_string(offset) + " " + std::to_string(data.size()));
            if (failed_ && owner_.drop_writes_after_error) return;
            const int64_t index = owner_.writes_++;
            try {
                if (index == owner_.flip_write && !data.empty()) {
                    std::vector<std::byte> spoiled(data.begin(), data.end());
                    spoiled[spoiled.size() / 2] ^= std::byte{0x5A};
                    inner_->write_at(offset, spoiled);
                } else {
                    inner_->write_at(offset, data);
                }
            } catch (...) {
                failed_ = true;
                throw;
            }
            if (index == 0 && owner_.scribble_at >= 0) {
                const std::byte stray{0xEE};
                inner_->write_at(static_cast<uint64_t>(owner_.scribble_at), std::span<const std::byte>(&stray, 1));
            }
        }
        void truncate(uint64_t new_size) override {
            owner_.note("truncate", path_);
            inner_->truncate(new_size);
        }
        void sync() override {
            owner_.note("sync", path_);
            if (owner_.drop_sync) return;
            inner_->sync();
        }
        bool holds_lock() const noexcept override { return inner_->holds_lock(); }
        const ag4::FileStat* opened_stat() const noexcept override { return inner_->opened_stat(); }

    private:
        TapVfs& owner_;
        ag4::Path path_;
        std::unique_ptr<ag4::WritableFile> inner_;
        bool failed_ = false;
    };

    void note(const std::string& op, const std::string& what) {
        if (before) before(op, what);
        log.push_back(op + " " + what);
    }

    ag4::Vfs& inner_;
    int64_t writes_ = 0;
};

inline Bytes slice(const Bytes& b, uint64_t at, uint64_t n) {
    Bytes part(static_cast<size_t>(n));   // not by the iterator constructor: gcc 14 at -O3 warns there without a reason (-Wfree-nonheap-object)
    std::copy(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n), part.begin());
    return part;
}

inline ag4_status status_of(const std::function<void()>& f, std::string* message = nullptr) {
    try {
        f();
    } catch (const ag4::Failure& e) {
        if (message) *message = e.what();
        return e.status();
    }
    return AG4_OK;
}

}  // namespace writecheck
