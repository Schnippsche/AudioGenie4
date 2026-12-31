// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_open, ag4_open_w, ag4_get_identity, ag4_get_audio_properties (concept 10.2).
#include "abi/guard.hpp"
#include "core/utf8.hpp"
#include "formats/mpeg_reader.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>

namespace {

ag4_status open_source(const char* path_utf8, const ag4_call_options* options, ag4_file** out) {
    if (!out) throw ag4::Failure(AG4_INVALID_ARGUMENT, "out must not be null");
    *out = nullptr;
    const ag4::CallContext context(options);   // checks struct_size
    std::unique_ptr<ag4_file> file = ag4::analyze(ag4::make_source_spec(path_utf8, context.io()), context.config());
    *out = file.release();
    return AG4_OK;
}

// A UTF-16 path as UTF-8; an unpaired surrogate cannot be represented (it would name another file) and is refused.
std::string path_from_utf16(const uint16_t* path) {
    std::u16string s;
    for (const uint16_t* p = path; *p; ++p) s.push_back(static_cast<char16_t>(*p));
    for (size_t i = 0; i < s.size(); ++i) {
        const char16_t c = s[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            ++i;
            continue;
        }
        if (c >= 0xD800 && c <= 0xDFFF) throw ag4::Failure(AG4_INVALID_ARGUMENT, "the path has an unpaired surrogate");
    }
    return ag4::utf16_to_utf8_lossy(s);
}

int32_t to_int32(uint64_t v) { return v > static_cast<uint64_t>(INT32_MAX) ? INT32_MAX : static_cast<int32_t>(v); }
int64_t to_int64(uint64_t v) { return v > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX : static_cast<int64_t>(v); }

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_open(const char* path_utf8, const ag4_call_options* options, ag4_file** out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status { return open_source(path_utf8, options, out); });
}

ag4_status AG4_CALL ag4_open_w(const uint16_t* path_utf16, const ag4_call_options* options, ag4_file** out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (out) *out = nullptr;
        if (!path_utf16) return open_source(nullptr, options, out);   // custom I/O, or InvalidArgument
        const std::string path = path_from_utf16(path_utf16);
        return open_source(path.c_str(), options, out);
    });
}

ag4_status AG4_CALL ag4_get_identity(const ag4_file* file, ag4_identity* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !out || out->struct_size < static_cast<int32_t>(sizeof(ag4_identity)))
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "file or out is null, or out->struct_size is too small");
        ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::FormatInfo& fi = f.model.format;
            const int32_t size = out->struct_size;
            *out = ag4_identity{};
            out->struct_size = size;
            out->container = static_cast<int32_t>(fi.container);
            out->codec = static_cast<int32_t>(fi.codec);
            out->confidence = fi.confidence;
            out->raw_codec_id = static_cast<int32_t>(fi.raw_codec_id);
            out->version = fi.version;
            out->layer = fi.layer;
            out->profile = fi.profile;
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_audio_properties(const ag4_file* file, ag4_audio_properties* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        // the first version ends at audio_end (80 bytes); the fields appended behind it are written only where struct_size holds them
        constexpr int32_t kFirstSize = static_cast<int32_t>(offsetof(ag4_audio_properties, rate_multiplier));
        if (!file || !out || out->struct_size < kFirstSize)
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "file or out is null, or out->struct_size is too small");
        ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::AudioProperties& a = f.model.audio;
            const ag4::AudioRanges& r = f.model.audio_ranges;
            ag4_audio_properties p{};
            p.struct_size = out->struct_size;
            p.sample_rate = to_int32(a.sample_rate);
            p.channels = a.channels;
            p.channel_mode = static_cast<int32_t>(a.mode);
            p.speaker_mask = static_cast<int32_t>(a.speaker_mask);
            p.bits_per_sample = a.bits_per_sample;
            p.bitrate_nominal = to_int32(a.bitrate_nominal);
            p.bitrate_average = to_int32(a.bitrate_average);
            p.vbr = a.vbr ? 1 : 0;
            p.samples_exact = a.samples_exact ? 1 : 0;
            p.encoder_delay = to_int32(a.encoder_delay);
            p.encoder_padding = to_int32(a.encoder_padding);
            p.samples = to_int64(a.samples);
            p.duration_ms = to_int64(ag4::duration_ms(a));
            p.audio_start = r.ranges.empty() ? 0 : to_int64(r.ranges.front().offset);
            p.audio_end = r.ranges.empty() ? 0 : to_int64(r.ranges.back().end());
            p.rate_multiplier = to_int32(a.rate_multiplier);
            std::memcpy(out, &p, std::min(static_cast<size_t>(p.struct_size), sizeof p));
        });
        return AG4_OK;
    });
}

}  // extern "C"
