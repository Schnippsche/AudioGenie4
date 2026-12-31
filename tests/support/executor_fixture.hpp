// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The fixtures of the executor tests (M3 Tasks 6 and 7): a small MPEG file with an ID3v2 tag in front and an ID3v1 tag behind, the model a handle
// holds for it, its plan for an edit, and a SimFs that holds it at /d/song.mp3.

#include "config/values.hpp"
#include "io/identity.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/analyze.hpp"
#include "session/edit_set.hpp"
#include "support/aiff_write_checks.hpp"
#include "support/flac_write_checks.hpp"
#include "support/wav_write_checks.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"
#include "testing/simfs.hpp"
#include "write/executor.hpp"
#include "write/aiff_plan.hpp"
#include "write/flac_plan.hpp"
#include "write/mpeg_plan.hpp"
#include "write/plan.hpp"
#include "write/wav_plan.hpp"

#include <string>
#include <vector>

namespace execfix {

using namespace ag4;
using namespace writecheck;

inline constexpr uint64_t kTag = 4096;
inline constexpr uint64_t kAudio = 10000;
inline constexpr uint64_t kId3v1At = kTag + kAudio;   // 14096
inline constexpr uint64_t kSize = kId3v1At + 128;     // 14224
inline const Path kDir = "/d";
inline const Path kFile = "/d/song.mp3";
inline const Path kFlacFile = "/d/song.flac";
inline const Path kWavFile = "/d/song.wav";
inline const Path kAiffFile = "/d/song.aiff";

// [ID3v2.3 tag 4096][audio 10000][ID3v1 128]
inline Bytes example_file() { return mb::cat({id3v2_tag(kTag), audio_10000(), id3v1_tag()}); }

inline EditSet title(const std::string& v) {
    EditSet e;
    e.set(Field::Title, v);
    return e;
}

inline ConfigValues config_with(std::initializer_list<std::pair<int32_t, int64_t>> values) {
    ConfigValues c;
    for (const auto& [option, value] : values) c.assign_int(option, value);
    c.validate();
    return c;
}

inline TokenGenerator fixed_tokens() {
    return [] { return std::string("0000000000000001"); };
}

inline ExecutorOptions fixed() {
    ExecutorOptions o;
    o.tokens = fixed_tokens();
    return o;
}

// The bytes of `ranges` of `b`, one after the other: the audio as a demuxer would see it.
inline Bytes bytes_of(const Bytes& b, const std::vector<ByteRange>& ranges) {
    Bytes out;
    for (const ByteRange& r : ranges) {
        const Bytes part = slice(b, r.offset, r.length);
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

inline std::vector<std::string> values(const FileModel& m, Field f) {
    for (const TagInstance& t : m.tags)
        if (t.type == TagType::Id3v2_3 || t.type == TagType::Id3v2_4) return field_values(t, f);
    return {};
}

inline std::vector<std::string> v1_values(const FileModel& m, Field f) {
    for (const TagInstance& t : m.tags)
        if (t.type == TagType::Id3v1) return field_values(t, f);
    return {};
}

// The original of a test: the model a handle holds (opened in memory through the C API), its exact audio ranges, the plan of `edits`.
struct Original {
    Bytes bytes;
    Mp3 mp3;
    AudioRanges exact;
    WritePlan plan;
    Original(Bytes b, const EditSet& edits, const ConfigValues& planner_config = ConfigValues())
        : bytes(b), mp3(std::move(b)), exact(exact_of(mp3)), plan(plan_of(mp3, edits, planner_config)) {}

    static AudioRanges exact_of(const Mp3& m) {
        const MemorySource src = m.source();
        return compute_exact_audio_ranges(src, m.model(), ConfigValues().limits());
    }
    static WritePlan plan_of(const Mp3& m, const EditSet& edits, const ConfigValues& c) {
        const MemorySource src = m.source();
        return plan_mpeg_save(m.model(), src, edits, c);
    }
    Bytes expected() const { return apply_plan(plan, bytes); }
};

// The same for a native FLAC file (M4 Task 4): the Flac fixture of the M4 tests, the exact ranges of the frames, the plan of plan_flac_save.
struct FlacOriginal {
    Bytes bytes;
    flacwrite::Flac flac;
    AudioRanges exact;
    WritePlan plan;
    FlacOriginal(Bytes b, const EditSet& edits, const ConfigValues& planner_config = ConfigValues())
        : bytes(b), flac(std::move(b)), exact(exact_of(flac)), plan(plan_of(flac, edits, planner_config)) {}

    static AudioRanges exact_of(const flacwrite::Flac& f) {
        const MemorySource src = f.source();
        return compute_exact_audio_ranges(src, f.model(), ConfigValues().limits());
    }
    static WritePlan plan_of(const flacwrite::Flac& f, const EditSet& edits, const ConfigValues& c) {
        const MemorySource src = f.source();
        return plan_flac_save(f.model(), src, edits, c);
    }
    Bytes expected() const { return apply_plan(plan, bytes); }
};

// The same for a WAV file (M4 WAV Task 7): the Wav fixture, the exact ranges of the data chunk, the plan of plan_wav_save.
struct WavOriginal {
    Bytes bytes;
    wavwrite::Wav wav;
    AudioRanges exact;
    WritePlan plan;
    WavOriginal(Bytes b, const EditSet& edits, const ConfigValues& planner_config = ConfigValues())
        : bytes(b), wav(std::move(b)), exact(exact_of(wav)), plan(plan_of(wav, edits, planner_config)) {}

    static AudioRanges exact_of(const wavwrite::Wav& w) {
        const MemorySource src = w.source();
        return compute_exact_audio_ranges(src, w.model(), ConfigValues().limits());
    }
    static WritePlan plan_of(const wavwrite::Wav& w, const EditSet& edits, const ConfigValues& c) {
        const MemorySource src = w.source();
        return plan_wav_save(w.model(), src, edits, c);
    }
    Bytes expected() const { return apply_plan(plan, bytes); }
};

// The same for an AIFF file (M4 AIFF Task 5): the Aiff fixture, the exact ranges of the SSND chunk, the plan of plan_aiff_save.
struct AiffOriginal {
    Bytes bytes;
    aiffwrite::Aiff aiff;
    AudioRanges exact;
    WritePlan plan;
    AiffOriginal(Bytes b, const EditSet& edits, const ConfigValues& planner_config = ConfigValues())
        : bytes(b), aiff(std::move(b)), exact(exact_of(aiff)), plan(plan_of(aiff, edits, planner_config)) {}

    static AudioRanges exact_of(const aiffwrite::Aiff& a) {
        const MemorySource src = a.source();
        return compute_exact_audio_ranges(src, a.model(), ConfigValues().limits());
    }
    static WritePlan plan_of(const aiffwrite::Aiff& a, const EditSet& edits, const ConfigValues& c) {
        const MemorySource src = a.source();
        return plan_aiff_save(a.model(), src, edits, c);
    }
    Bytes expected() const { return apply_plan(plan, bytes); }
};

inline Identity identity_in(Vfs& vfs, const Path& path) {
    const auto src = vfs.open_read(path);
    REQUIRE(src->opened_stat() != nullptr);
    return record_identity(*src, *src->opened_stat());
}

// A SimFs with the original at /d/song.mp3 (durable).
struct Sim {
    SimFs fs;
    explicit Sim(const Bytes& bytes) : Sim(kFile, bytes) {}
    Sim(const Path& path, const Bytes& bytes) {
        fs.mkdir(kDir);
        fs.put_file(path, bytes);
    }
    std::vector<std::string> names() { return fs.list(kDir); }
};

}  // namespace execfix
