// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/analyze.hpp"

#include "abi/guard.hpp"
#include "formats/aac_reader.hpp"
#include "formats/aiff_reader.hpp"
#include "formats/ape_audio_reader.hpp"
#include "formats/musepack_reader.hpp"
#include "formats/tta_reader.hpp"
#include "formats/wavpack_reader.hpp"
#include "formats/asf_reader.hpp"
#include "formats/flac_reader.hpp"
#include "formats/mp4_reader.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/ogg_reader.hpp"
#include "formats/probe.hpp"
#include "formats/wav_reader.hpp"
#include "io/block_cache.hpp"
#include "io/callback_source.hpp"
#include "io/file_source.hpp"
#include "io/identity.hpp"

#include <algorithm>
#include <cstring>

namespace ag4 {
namespace {

constexpr uint64_t kBlockSize = 32 * 1024;   // ReaderOptions::block_size; chosen by measurement (docs/formats/mpeg-audio.md)

// A ByteSource that owns what it reads from: a file, or the callbacks of the application.
class OwnedSource final : public ByteSource {
public:
    explicit OwnedSource(const SourceSpec& spec) {
        if (spec.io) {
            callbacks_.emplace(*spec.io);
        } else {
            file_ = FileSource::open(spec.path);
        }
    }
    uint64_t size() const override { return file_ ? file_->size() : callbacks_->size(); }
    size_t read_at(uint64_t offset, std::span<std::byte> dst) const override {
        return file_ ? file_->read_at(offset, dst) : callbacks_->read_at(offset, dst);
    }
    const FileSource* file() const noexcept { return file_.get(); }

private:
    std::unique_ptr<FileSource> file_;
    std::optional<CallbackSource> callbacks_;
};

// The identity of the source: the values of the open file (none for custom I/O: its size only) and the content sample from `bytes`.
Identity identity_of(const OwnedSource& src, const ByteSource& bytes) {
    Identity id;
    if (src.file()) id.stat = src.file()->stat();
    else id.stat.size = src.size();
    id.sample = read_content_sample(bytes);
    return id;
}

}  // namespace

SourceSpec make_source_spec(const char* path_utf8, const ag4_io* io) {
    SourceSpec spec;
    if (io) {
        constexpr size_t kVersion1 = offsetof(ag4_io, extension_hint) + sizeof(io->extension_hint);
        if (io->struct_size < 0 || static_cast<size_t>(io->struct_size) < kVersion1)
            throw Failure(AG4_INVALID_ARGUMENT, "ag4_io.struct_size is too small");
        ag4_io copy{};
        std::memcpy(&copy, io, std::min(static_cast<size_t>(io->struct_size), sizeof(ag4_io)));
        copy.struct_size = static_cast<int32_t>(sizeof(ag4_io));
        if (copy.extension_hint) spec.extension_hint = copy.extension_hint;
        copy.extension_hint = nullptr;
        spec.io = copy;
        return spec;
    }
    if (!path_utf8) throw Failure(AG4_INVALID_ARGUMENT, "path is null and there is no custom I/O");
    spec.path = path_utf8;
    spec.extension_hint = std::string(extension_of(spec.path));
    return spec;
}

FileModel read_model(const ByteSource& src, std::string_view extension_hint, const ConfigValues& config, bool source_is_cached) {
    const Limits limits = config.limits();
    const FormatInfo format = probe(src, extension_hint, limits);
    switch (format.container) {
        case Container::MpegAudio:
        case Container::Wav:
        case Container::Rifx:
        case Container::Rf64:
        case Container::Bw64:
        case Container::Aiff:
        case Container::Flac:
        case Container::Mp4:
        case Container::Asf:
        case Container::MonkeysAudio:
        case Container::WavPack:
        case Container::Tta:
        case Container::Musepack:
        case Container::Ogg:
        case Container::AacAdts:
        case Container::AacAdif: break;
        default:
            throw Failure(AG4_UNSUPPORTED_FORMAT, "the format of the file is not supported yet: only MPEG audio, WAV, AIFF, FLAC, MP4, ASF, Monkey's Audio, "
                                                  "WavPack, TTA, Musepack, Ogg and AAC (ADTS, ADIF) are read so far");
    }
    ReaderOptions options;
    options.limits = limits;
    options.exact_frame_scan = config.get_int(AG4_OPT_EXACT_FRAME_SCAN) != 0;
    options.extension_hint = extension_hint;
    options.text_fallback = config.get_enum<TextFallback>(AG4_OPT_TEXT_FALLBACK);
    options.block_size = static_cast<uint32_t>(kBlockSize);
    options.source_is_cached = source_is_cached;
    return format.container == Container::MpegAudio ? read_mpeg_audio(src, options)
           : format.container == Container::Aiff   ? read_aiff(src, options)
           : format.container == Container::Flac   ? read_flac(src, options)
           : format.container == Container::Mp4    ? read_mp4(src, options)
           : format.container == Container::Asf    ? read_asf(src, options)
           : format.container == Container::MonkeysAudio ? read_ape_audio(src, options)
           : format.container == Container::WavPack ? read_wavpack(src, options)
           : format.container == Container::Tta    ? read_tta(src, options)
           : format.container == Container::Musepack ? read_musepack(src, options)
           : format.container == Container::Ogg    ? read_ogg(src, options)
           : format.container == Container::AacAdts || format.container == Container::AacAdif ? read_aac(src, options)
                                                   : read_wav(src, options);
}

AudioRanges compute_exact_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits) {
    if (model.audio_ranges.exact) return model.audio_ranges;
    // per container: the MPEG frames are walked, the FLAC frames end where the footer of the last one holds, the MP4 samples are located in
    // the sample tables and the runs of the fragments, the Ogg pages are walked (every page, the comment packet left out); WAV and AIFF are exact
    // already
    if (model.format.container == Container::Flac) return compute_flac_audio_ranges(src, model, limits);
    if (model.format.container == Container::Mp4) return compute_mp4_audio_ranges(src, model, limits);
    if (model.format.container == Container::Ogg) return compute_ogg_audio_ranges(src, model, limits);
    return compute_audio_ranges(src, model, limits);
}

std::unique_ptr<ag4_file> analyze(SourceSpec source, const ConfigValues& config) {
    const OwnedSource src(source);
    const BlockCache cache(src, kBlockSize);   // shared by the probe, the reader and the content sample: no read twice
    FileModel model = read_model(cache, source.extension_hint, config, true);
    Identity identity = identity_of(src, cache);
    std::string path = source.path;
    return std::make_unique<ag4_file>(config, std::move(path), std::move(identity), std::move(source), std::move(model));
}

const AudioRanges& exact_audio_ranges(const ag4_file& file) {
    if (file.model.audio_ranges.exact) return file.model.audio_ranges;
    return file.exact_ranges.get([&] {
        const std::unique_ptr<ByteSource> src = reopen(file);
        return compute_exact_audio_ranges(*src, file.model, file.config.limits());
    });
}

std::unique_ptr<ByteSource> reopen(const ag4_file& file) {
    try {
        auto src = std::make_unique<OwnedSource>(file.source);
        Identity current;   // the stat parts first; the content sample (two reads) only when they are equal
        if (src->file()) current.stat = src->file()->stat();
        else current.stat.size = src->size();
        current.sample = file.identity.sample;
        std::string part = identity_difference(file.identity, current);
        if (part.empty()) {
            current.sample = read_content_sample(*src);
            part = identity_difference(file.identity, current);
        }
        if (!part.empty()) throw Failure(AG4_FILE_CHANGED, "the file changed since it was analyzed: " + part);
        return src;
    } catch (const Failure& f) {
        if (f.status() == AG4_FILE_CHANGED || f.status() == AG4_NOT_FOUND) {
            file.access.invalidate();
            if (f.status() == AG4_NOT_FOUND) throw Failure(AG4_FILE_CHANGED, "the file changed since it was analyzed: it is gone");
        }
        throw;
    }
}

}  // namespace ag4
