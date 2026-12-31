// SPDX-License-Identifier: LGPL-2.1-or-later
// Writing per tag and per item, task 6: the fault and crash sweeps (concept 6.7) over plan_mpeg_tags, as the MP3 sweeps of test_write_sweeps.cpp run them
// over plan_mpeg_save: after an injected failure or a crash at any call the file is the original or the complete new one (a rebuild), or nothing outside
// the Emit regions changed (in place), and the audio is intact either way.
#include "catch2/catch_amalgamated.hpp"

#include "io/artifacts.hpp"
#include "session/call_context.hpp"
#include "session/tag_edits.hpp"
#include "support/executor_fixture.hpp"
#include "support/matrix.hpp"
#include "support/mp4_vectors.hpp"
#include "support/picture_checks.hpp"
#include "support/tempdir.hpp"
#include "support/write_checks.hpp"
#include "testing/sweep.hpp"
#include "write/executor.hpp"
#include "write/flac_tag_plan.hpp"
#include "support/aiff_write_checks.hpp"
#include "support/wav_write_checks.hpp"
#include "session/analyze.hpp"
#include "support/ape_builder.hpp"
#include "support/wavpack_builder.hpp"
#include "support/aac_builder.hpp"
#include "support/asf_vectors.hpp"
#include "support/ogg_vectors.hpp"
#include "support/musepack_vectors.hpp"
#include "support/tta_vectors.hpp"
#include "write/aac_plan.hpp"
#include "write/musepack_plan.hpp"
#include "write/tta_plan.hpp"
#include "write/asf_tag_plan.hpp"
#include "write/ogg_tag_plan.hpp"
#include "write/aiff_tag_plan.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/mp4_tag_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/wav_tag_plan.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace ag4;
using namespace writecheck;
using namespace execfix;

namespace {

uint64_t tag_id_of(const FileModel& model, TagType type) {
    for (const TagInstance& t : model.tags)
        if (t.type == type) return t.id;
    return 0;
}

struct TagScenario {
    Bytes bytes;
    FileModel model;
    AudioRanges exact;
    WritePlan plan;
    Bytes expected;
    bool flac = false;
    bool wav = false;
    bool aiff = false;
    bool around = false;   // Monkey's Audio, WavPack, raw AAC, MP4
    Path file = kFile;
    std::string name = "song.mp3";
    using Build = std::function<TagEdits(const FileModel&)>;
    TagScenario(Bytes b, const Build& build) : bytes(b) {
        const Mp3 mp3(std::move(b));
        model = mp3.model();
        exact = Original::exact_of(mp3);
        const MemorySource src = mp3.source();
        plan = plan_mpeg_tags(model, src, build(model), ConfigValues());
        expected = apply_plan(plan, bytes);
    }
    // An MPEG audio file with a configuration of its own (the pictures: an APIC in ISO-8859-1).
    struct MpegInput {};
    TagScenario(Bytes b, const Build& build, const ConfigValues& config, MpegInput) : bytes(b) {
        const Mp3 mp3(std::move(b));
        model = mp3.model();
        exact = Original::exact_of(mp3);
        const MemorySource src = mp3.source();
        plan = plan_mpeg_tags(model, src, build(model), config);
        expected = apply_plan(plan, bytes);
    }
    // A native FLAC file: the planner is plan_flac_tags.
    TagScenario(Bytes b, const Build& build, const ConfigValues& config) : bytes(b), flac(true), file(kFlacFile), name("song.flac") {
        const flacwrite::Flac f(std::move(b));
        model = f.model();
        exact = FlacOriginal::exact_of(f);
        const MemorySource src = f.source();
        plan = plan_flac_tags(model, src, build(model), config);
        expected = apply_plan(plan, bytes);
    }
    // A WAV file (RIFF, RIFX, RF64, BW64): the planner is plan_wav_tags.
    struct WavInput {};
    TagScenario(Bytes b, const Build& build, const ConfigValues& config, WavInput) : bytes(b), wav(true), file(kWavFile), name("song.wav") {
        const wavwrite::Wav w(std::move(b));
        model = w.model();
        exact = WavOriginal::exact_of(w);
        const MemorySource src = w.source();
        plan = plan_wav_tags(model, src, build(model), config);
        expected = apply_plan(plan, bytes);
    }
    // An AIFF or AIFF-C file: the planner is plan_aiff_tags, with the fixed stamp of 1970-01-01 for a new comment.
    struct AiffInput {};
    TagScenario(Bytes b, const Build& build, const ConfigValues& config, AiffInput) : bytes(b), aiff(true), file(kAiffFile), name("song.aiff") {
        const aiffwrite::Aiff a(std::move(b));
        model = a.model();
        exact = AiffOriginal::exact_of(a);
        const MemorySource src = a.source();
        plan = plan_aiff_tags(model, src, build(model), config, 0x7C25B080u);
        expected = apply_plan(plan, bytes);
    }
    // A Monkey's Audio ("ape"), WavPack ("wv"), raw AAC ("aac"), MP4 ("m4a"), Ogg ("ogg") or ASF ("wma") file: the planner is plan_ape_audio_tags, plan_aac_tags,
    // plan_mp4_tags, plan_ogg_tags or plan_asf_tags.
    struct ApeAudioInput {
        std::string extension;
    };
    static AudioRanges exact_of(const Bytes& b, const std::string& extension) {
        const MemorySource src{std::span<const std::byte>(b)};
        return compute_exact_audio_ranges(src, read_model(src, extension, ConfigValues(), false), ConfigValues().limits());
    }
    TagScenario(Bytes b, const Build& build, const ConfigValues& config, const ApeAudioInput& input)
        : bytes(std::move(b)), exact(exact_of(bytes, input.extension)), around(true), file("/d/song." + input.extension), name("song." + input.extension) {
        const MemorySource src{std::span<const std::byte>(bytes)};
        model = read_model(src, input.extension, ConfigValues(), false);
        plan = input.extension == "m4a" ? plan_mp4_tags(model, src, build(model), config)
             : input.extension == "ogg" ? plan_ogg_tags(model, src, build(model), config)
             : input.extension == "wma" ? plan_asf_tags(model, src, build(model), config)
             : input.extension == "tta" ? plan_tta_tags(model, src, build(model), config)
             : input.extension == "mpc" ? plan_musepack_tags(model, src, build(model), config)
             : input.extension == "aac" ? plan_aac_tags(model, src, build(model), config) : plan_ape_audio_tags(model, src, build(model), config);
        expected = apply_plan(plan, bytes);
    }
};

// A removal in the middle: [ID3v2][audio][APE][ID3v1] without the APE tag.
std::unique_ptr<TagScenario> removal_scenario() {
    return std::make_unique<TagScenario>(mb::cat({id3v2_tag(kTag, "V2 title", "V2 artist"), audio_10000(), ape_tag("Title", "Ape title"), id3v1_tag()}),
                                         [](const FileModel& f) {
                                             TagEdits e;
                                             e.remove_tag(tag_id_of(f, TagType::Ape2));
                                             return e;
                                         });
}

// A field in the ID3v2 tag that fits the padding: in place.
std::unique_ptr<TagScenario> field_scenario() {
    return std::make_unique<TagScenario>(example_file(), [](const FileModel& f) {
        TagEdits e;
        e.of(tag_id_of(f, TagType::Id3v2_3)).changes.emplace_back(FieldEdit{Field::Title, std::string("New title")});
        return e;
    });
}

// A new ID3v1 tag behind the audio.
std::unique_ptr<TagScenario> new_v1_scenario() {
    return std::make_unique<TagScenario>(mb::cat({id3v2_tag(kTag), audio_10000()}), [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Id3v1);
        e.of(1u << 20).changes.emplace_back(FieldEdit{Field::Title, std::string("New v1")});
        return e;
    });
}

// The Title in the APE tag of [ID3v2][audio][APE][ID3v1]: a longer value, so the APE tag changes its size (a rebuild).
std::unique_ptr<TagScenario> ape_title_scenario() {
    return std::make_unique<TagScenario>(mb::cat({id3v2_tag(kTag, "V2 title", "V2 artist"), audio_10000(), ape_tag("Title", "Ape title"), id3v1_tag()}),
                                         [](const FileModel& f) {
                                             TagEdits e;
                                             e.of(tag_id_of(f, TagType::Ape2)).changes.emplace_back(FieldEdit{Field::Title, std::string("A much longer title of the APE tag")});
                                             return e;
                                         });
}

// A new APE tag in [audio][ID3v1]: it goes in front of the ID3v1 tag.
std::unique_ptr<TagScenario> new_ape_scenario() {
    return std::make_unique<TagScenario>(mb::cat({audio_10000(), id3v1_tag()}), [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Ape2);
        e.of(1u << 20).changes.emplace_back(FieldEdit{Field::Title, std::string("New ape")});
        return e;
    });
}

// A native FLAC file: STREAMINFO, a picture run, a comment, padding directly behind the comment (so that the comment can change in place).
Bytes flac_tag_file() {
    namespace fb = flacwrite::fb;
    return flacwrite::flac_stream({fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}}),
                                   fb::vorbis_comment("ref", {"TITLE=Old", "ARTIST=Old artist"}), fb::padding(300)});
}

ConfigValues flac_config(int32_t strategy) {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, strategy);
    c.validate();
    return c;
}

// The Title in the comment, shorter than the padding behind it: in place.
std::unique_ptr<TagScenario> flac_title_scenario() {
    return std::make_unique<TagScenario>(
        flac_tag_file(),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::VorbisComment)).changes.emplace_back(FieldEdit{Field::Title, std::string("New title")});
            return e;
        },
        flac_config(AG4_WRITE_AUTO));
}

// The comment removed: its block becomes room, in place.
std::unique_ptr<TagScenario> flac_comment_removal_scenario() {
    return std::make_unique<TagScenario>(
        flac_tag_file(),
        [](const FileModel& f) {
            TagEdits e;
            e.remove_tag(tag_id_of(f, TagType::VorbisComment));
            return e;
        },
        flac_config(AG4_WRITE_AUTO));
}

// The picture run removed with AlwaysRebuild: the file is written anew.
std::unique_ptr<TagScenario> flac_pictures_removal_scenario() {
    return std::make_unique<TagScenario>(
        flac_tag_file(),
        [](const FileModel& f) {
            TagEdits e;
            e.remove_tag(tag_id_of(f, TagType::FlacPictures));
            return e;
        },
        flac_config(AG4_WRITE_ALWAYS_REBUILD));
}

// A WAV file: the form `id` (RIFF, RIFX, RF64, BW64) with fmt, the chunks of `middle` and 100 frames of wave data; RF64 and BW64 get a ds64 chunk in front.
Bytes wav_tag_file(testsupport::riffb::Form form, const std::vector<testsupport::riffb::Chunk>& middle) {
    namespace rb = testsupport::riffb;
    const bool sixty_four = form == rb::Form::Rf64 || form == rb::Form::Bw64;
    const auto build = [&](uint64_t riff_size) {
        std::vector<rb::Chunk> cs;
        if (sixty_four) cs.push_back(rb::ds64(riff_size, 400, 100));
        cs.push_back(rb::fmt_pcm(2, 44100, 16));
        for (const rb::Chunk& c : middle) cs.push_back(c);
        cs.push_back(rb::data(rb::pcm_payload(100, 2, 16)));
        return rb::file(form, cs);
    };
    Bytes f = build(0);
    if (sixty_four) f = build(f.size() - 8);
    return f;
}

testsupport::riffb::Chunk wav_info(const std::vector<std::pair<std::string, std::string>>& items) {
    std::vector<testsupport::riffb::Chunk> subs;
    for (const auto& [id, value] : items) subs.push_back(testsupport::riffb::zstr(id, value));
    return testsupport::riffb::list("INFO", subs);
}

testsupport::riffb::Chunk wav_junk(size_t n) { return testsupport::riffb::Chunk{"JUNK", Bytes(n), {}}; }

// The Title in the INFO list, shorter than the list and its room: in place.
std::unique_ptr<TagScenario> wav_title_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}, {"IART", "Old artist"}}), wav_junk(100)}),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::RiffInfo)).changes.emplace_back(FieldEdit{Field::Title, std::string("New title, longer")});
            return e;
        },
        ConfigValues(), TagScenario::WavInput{});
}

// The INFO list removed: its chunk and the room behind it become one JUNK chunk of the same length, in place.
std::unique_ptr<TagScenario> wav_info_removal_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}, {"IART", "Old artist"}}), wav_junk(100)}),
        [](const FileModel& f) {
            TagEdits e;
            e.remove_tag(tag_id_of(f, TagType::RiffInfo));
            return e;
        },
        ConfigValues(), TagScenario::WavInput{});
}

// A new id3 chunk in front of the wave data: a rebuild, and the form size is patched.
std::unique_ptr<TagScenario> wav_new_id3_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}})}),
        [](const FileModel&) {
            TagEdits e;
            e.add_new(1u << 20, TagType::Id3v2_3);
            e.of(1u << 20).changes.emplace_back(FieldEdit{Field::Title, std::string("New chunk title")});
            return e;
        },
        ConfigValues(), TagScenario::WavInput{});
}

// An RF64 file whose INFO list outgrows its place: a rebuild that patches the riffSize of ds64 and the 32-bit field.
std::unique_ptr<TagScenario> wav_rf64_growth_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        wav_tag_file(rb::Form::Rf64, {wav_info({{"INAM", "Old title"}})}),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::RiffInfo)).changes.emplace_back(FieldEdit{Field::Comment, std::string(2000, 'c')});
            return e;
        },
        ConfigValues(), TagScenario::WavInput{});
}

// An AIFF file: COMM, the chunks of `middle`, 100 frames of sound data.
Bytes aiff_tag_file(const std::vector<testsupport::riffb::Chunk>& middle) {
    namespace rb = testsupport::riffb;
    std::vector<rb::Chunk> cs = {rb::comm(2, 100, 16, 44100)};
    for (const rb::Chunk& c : middle) cs.push_back(c);
    cs.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
    return rb::file(rb::Form::Aiff, cs);
}

uint64_t item_id_of(const FileModel& model, TagType type, const std::string& key) {
    for (const TagInstance& t : model.tags)
        if (t.type == type)
            for (const Item& i : t.items)
                if (i.key == key) return i.id;
    return 0;
}

ConfigValues aiff_config(int32_t strategy) {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, strategy);
    c.validate();
    return c;
}

// The Title in the run, longer than before and within the room behind the run: in place.
std::unique_ptr<TagScenario> aiff_title_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        aiff_tag_file({rb::text("NAME", "Old title"), rb::text("AUTH", "Old artist"), rb::Chunk{"JUNK", Bytes(100), {}}}),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::AiffText)).changes.emplace_back(FieldEdit{Field::Title, std::string("New title, longer")});
            return e;
        },
        aiff_config(AG4_WRITE_AUTO), TagScenario::AiffInput{});
}

// The run removed: its chunks and the room behind them become one JUNK chunk of the same length, in place.
std::unique_ptr<TagScenario> aiff_run_removal_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        aiff_tag_file({rb::text("NAME", "Old title"), rb::text("AUTH", "Old artist"), rb::Chunk{"JUNK", Bytes(100), {}}}),
        [](const FileModel& f) {
            TagEdits e;
            e.remove_tag(tag_id_of(f, TagType::AiffText));
            return e;
        },
        aiff_config(AG4_WRITE_AUTO), TagScenario::AiffInput{});
}

// A new ID3 chunk in front of SSND: a rebuild, and the form size is patched.
std::unique_ptr<TagScenario> aiff_new_id3_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        aiff_tag_file({rb::text("NAME", "Old title")}),
        [](const FileModel&) {
            TagEdits e;
            e.add_new(1u << 20, TagType::Id3v2_3);
            e.of(1u << 20).changes.emplace_back(FieldEdit{Field::Title, std::string("New chunk title")});
            return e;
        },
        aiff_config(AG4_WRITE_AUTO), TagScenario::AiffInput{});
}

// A comment appended under AlwaysRebuild: the file is written anew, the form size is patched.
std::unique_ptr<TagScenario> aiff_comment_append_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        aiff_tag_file({rb::text("NAME", "Old title"), rb::comt({rb::CommentSpec{100, 3, "first"}}), rb::Chunk{"JUNK", Bytes(40), {}}}),
        [](const FileModel& f) {
            TagEdits e;
            ItemChange c;
            c.op = ItemOp::AppendText;
            c.target = item_id_of(f, TagType::AiffText, "COMT");
            c.text = "second";
            e.of(tag_id_of(f, TagType::AiffText)).changes.emplace_back(c);
            return e;
        },
        aiff_config(AG4_WRITE_ALWAYS_REBUILD), TagScenario::AiffInput{});
}

// ---- step 5: the pictures (plan 2026-11-13-tag-level-pictures.md, Task 5 Step 2).  The changes are those ag4_add_picture and ag4_remove_picture make, the
// spec from cases.inc (rgb.png: PNG, 70 x 3, 24 bits); each scenario checks its new file against the bytes the builders make of the specifications, so a
// planner or codec that writes another picture fails here and not only in the sweep.

const char* const kPictureImage = "rgb.png";

ItemChange add_picture_change(uint64_t target, const std::string& key, PictureType type, const std::string& description) {
    const pictest::ImageCase c = pictest::image_case(kPictureImage);
    ItemChange a;
    a.op = ItemOp::AddPicture;
    a.target = target;
    a.key = key;
    a.description = description;
    a.bytes = pictest::image(kPictureImage);
    a.picture.type = type;
    a.picture.mime = pictest::mime_of(c.format);
    a.picture.format = ImageFormat::Png;
    a.picture.width = static_cast<uint32_t>(c.width);
    a.picture.height = static_cast<uint32_t>(c.height);
    a.picture.depth = static_cast<uint32_t>(c.depth);
    return a;
}

bool contains(const Bytes& haystack, const Bytes& needle) { return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end()) != haystack.end(); }

ConfigValues latin1_config() {
    ConfigValues c;
    c.assign_int(AG4_OPT_ID3V2_ENCODING, 1);   // AG4_ENCODING_LATIN1
    c.validate();
    return c;
}

// An APIC added into the ID3v2 tag of example_file(), whose padding holds it: in place.
std::unique_ptr<TagScenario> apic_in_place_scenario() {
    return std::make_unique<TagScenario>(
        example_file(),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::Id3v2_3)).changes.emplace_back(add_picture_change(1u << 20, "APIC", PictureType::FrontCover, "Front"));
            return e;
        },
        latin1_config(), TagScenario::MpegInput{});
}

// A cover in a new APE tag in [audio][ID3v1]: a rebuild, the tag in front of ID3v1.
std::unique_ptr<TagScenario> ape_cover_new_tag_scenario() {
    return std::make_unique<TagScenario>(mb::cat({audio_10000(), id3v1_tag()}), [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Ape2);
        e.of(1u << 20).changes.emplace_back(add_picture_change((1u << 20) + 1, "Cover Art (Front)", PictureType::FrontCover, ""));
        return e;
    });
}

// A FLAC file whose run of PICTURE blocks has PADDING directly behind it: STREAMINFO, the comment, `pictures` blocks of the run, PADDING of 600 bytes.
Bytes flac_picture_file(int pictures) {
    std::vector<testsupport::flacb::Block> blocks = {flacwrite::fb::vorbis_comment("ref", {"TITLE=Old"})};
    const char* const images[] = {"baseline.jpg", "grey.png", "palette.bmp"};
    for (int i = 0; i < pictures; ++i) blocks.push_back(pictest::flac_picture_block(i, "f" + std::to_string(i), images[i]));
    blocks.push_back(flacwrite::fb::padding(600));
    return flacwrite::flac_stream(blocks);
}

uint64_t item_of_tag(const FileModel& model, TagType type, size_t index) {
    for (const TagInstance& t : model.tags)
        if (t.type == type) return t.items.at(index).id;
    return 0;
}

// A picture added into the PADDING behind the run: in place.
std::unique_ptr<TagScenario> flac_picture_in_place_scenario() {
    return std::make_unique<TagScenario>(
        flac_picture_file(1),
        [](const FileModel& f) {
            TagEdits e;
            e.of(tag_id_of(f, TagType::FlacPictures)).changes.emplace_back(add_picture_change(1u << 20, "PICTURE", PictureType::BackCover, "Back"));
            return e;
        },
        flac_config(AG4_WRITE_AUTO));
}

// The middle block of a run of three removed: a rebuild (P12), the run stays one run.
std::unique_ptr<TagScenario> flac_picture_middle_removal_scenario() {
    return std::make_unique<TagScenario>(
        flac_picture_file(3),
        [](const FileModel& f) {
            TagEdits e;
            ItemChange r;
            r.op = ItemOp::Remove;
            r.target = item_of_tag(f, TagType::FlacPictures, 1);
            e.of(tag_id_of(f, TagType::FlacPictures)).changes.emplace_back(r);
            e.note_removed_item(r.target);
            return e;
        },
        flac_config(AG4_WRITE_AUTO));
}

// A new id3 chunk that holds only a picture: a rebuild, the form size patched.
std::unique_ptr<TagScenario> wav_picture_new_id3_scenario() {
    namespace rb = testsupport::riffb;
    return std::make_unique<TagScenario>(
        wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}})}),
        [](const FileModel&) {
            TagEdits e;
            e.add_new(1u << 20, TagType::Id3v2_3);
            e.of(1u << 20).changes.emplace_back(add_picture_change((1u << 20) + 1, "APIC", PictureType::FrontCover, "Front"));
            return e;
        },
        latin1_config(), TagScenario::WavInput{});
}

SimFs fs_of(const TagScenario& s) {
    Sim sim(s.file, s.bytes);
    return sim.fs;
}

std::function<Identity()> identity_of(const SimFs& initial, const Path& file) {
    SimFs copy = initial;
    const Identity id = identity_in(copy, file);
    return [id] { return id; };
}

Operation save_op(const TagScenario& s, const std::function<Identity()>& identity) {
    return [&s, identity](Vfs& vfs) {
        const Identity recorded = identity();
        CallContext context(nullptr);
        FileModel model;
        Identity identity_out;
        (void)execute_save(vfs, s.file, recorded, s.model, s.exact, s.plan, ConfigValues(), context, model, identity_out, fixed());
    };
}

std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for (const std::string& s : v) out += (out.empty() ? "" : ",") + s;
    return out;
}

std::string intact(const Bytes& content, const TagScenario& s) {
    try {
        const AudioRanges ranges = s.around ? TagScenario::exact_of(content, s.name.substr(5))
                                   : s.flac ? FlacOriginal::exact_of(flacwrite::Flac{Bytes(content)})
                                   : s.wav  ? WavOriginal::exact_of(wavwrite::Wav{Bytes(content)})
                                   : s.aiff ? AiffOriginal::exact_of(aiffwrite::Aiff{Bytes(content)})
                                            : Original::exact_of(Mp3{Bytes(content)});
        if (bytes_of(content, ranges.ranges) != bytes_of(s.bytes, s.exact.ranges)) return "the audio differs from the original's";
    } catch (const std::exception& e) {
        return std::string("the file does not parse: ") + e.what();
    }
    return {};
}

std::string fault_check(const Bytes& content, const std::vector<std::string>& names, const Outcome& outcome, const TagScenario& s) {
    if (joined(names) != s.name) return "stray files: " + joined(names);
    if (outcome.threw) {
        if (content != s.bytes) return "the save failed but the file is not byte-identical to the original";
    } else if (content != s.expected) {
        return "the save succeeded but the file is not the new one";
    }
    return intact(content, s);
}

std::string rebuild_crash_check(SimFs& after, const TagScenario& s) {
    recover_directory(after, kDir);
    const Bytes content = after.contents(s.file);
    if (content != s.bytes && content != s.expected) return "after recovery the file is neither the original nor the new one";
    if (const std::string problem = intact(content, s); !problem.empty()) return problem;
    if (joined(after.list(kDir)) != s.name) return "stray files after recovery: " + joined(after.list(kDir));
    return {};
}

std::string inplace_crash_check(SimFs& after, const TagScenario& s) {
    recover_directory(after, kDir);
    const Bytes content = after.contents(s.file);
    if (content.size() != s.bytes.size()) return "the size changed";
    uint64_t at = 0;
    for (const Step& step : s.plan.steps) {
        const uint64_t length = step.kind == StepKind::Removed ? 0 : step.source.length;
        if (step.kind == StepKind::Copy &&
            !std::equal(content.begin() + static_cast<std::ptrdiff_t>(at), content.begin() + static_cast<std::ptrdiff_t>(at + length),
                        s.bytes.begin() + static_cast<std::ptrdiff_t>(step.source.offset)))
            return "bytes outside the tag regions changed at " + std::to_string(at);
        at += length;
    }
    if (s.name == "song.ogg") {
        // Concept 6.4: a comment page torn by the crash has a wrong CRC, and a reader then loses the headers on it (decided).  What holds: no byte of the sound changed.
        if (bytes_of(content, s.exact.ranges) != bytes_of(s.bytes, s.exact.ranges)) return "bytes of the sound changed";
    } else if (const std::string problem = intact(content, s); !problem.empty()) {
        return problem;
    }
    if (joined(after.list(kDir)) != s.name) return "stray files after recovery: " + joined(after.list(kDir));
    return {};
}

std::string first_failure(const SweepReport& report) { return report.failures.empty() ? std::string() : report.failures.front(); }

void run_sweeps(const TagScenario& s, bool expect_in_place) {
    CHECK((s.plan.mode == PlanMode::InPlace) == expect_in_place);
    const SimFs initial = fs_of(s);
    const SweepReport faults = sweep_faults(initial, save_op(s, identity_of(initial, s.file)), [&](const SimFs& after, const Outcome& outcome, const std::string&) {
        SimFs fs(after);
        return fault_check(fs.contents(s.file), fs.list(kDir), outcome, s);
    });
    INFO(first_failure(faults));
    CHECK(faults.ok());
    CHECK(faults.calls > 5);
    testsupport::note_finding("tag edit fault sweep: " + std::to_string(faults.calls) + " calls, " + std::to_string(faults.cases) + " cases");
    for (const CrashCoverage coverage : {CrashCoverage::Coarse, CrashCoverage::Exhaustive}) {
        const SweepReport crashes = sweep_crashes(
            initial, save_op(s, identity_of(initial, s.file)),
            [&](SimFs& after, const std::string&) { return s.plan.mode == PlanMode::InPlace ? inplace_crash_check(after, s) : rebuild_crash_check(after, s); }, coverage);
        INFO(first_failure(crashes));
        CHECK(crashes.ok());
        CHECK(crashes.cases >= crashes.calls);
        testsupport::note_finding("tag edit crash sweep: " + std::to_string(crashes.calls) + " calls, " + std::to_string(crashes.cases) + " cases");
    }
}

}  // namespace

TEST_CASE("tag edit sweep: the removal of the APE tag in the middle leaves the old or the new file, the audio intact", "[tag-edit][sweep]") {
    const auto s = removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    CHECK(s->expected == mb::cat({id3v2_tag(kTag, "V2 title", "V2 artist"), audio_10000(), id3v1_tag()}));   // the plan is the removal and nothing else
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: a field in the ID3v2 tag in place leaves the audio and the rest intact", "[tag-edit][sweep]") {
    const auto s = field_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: the Title of the APE tag in the middle leaves the old or the new file, the audio intact", "[tag-edit][sweep]") {
    const auto s = ape_title_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    CHECK(s->expected.size() > s->bytes.size());
    run_sweeps(*s, false);
}

// ---- step 6: a general field beside a change per tag in one set, one sweep per container

namespace {

ItemChange mixed_text(const char* key, const char* description) {
    ItemChange c;
    c.op = ItemOp::SetText;
    c.target = 1u << 21;   // a provisional ID
    c.key = key;
    c.description = description;
    c.text = "per tag";
    return c;
}

TagScenario::Build mixed_build(TagType type, const char* key, const char* description) {
    return [=](const FileModel& f) {
        TagEdits e;
        e.set_field(Field::Title, "Mixed title");
        e.append(tag_id_of(f, type), mixed_text(key, description));
        return e;
    };
}

bool holds(const Bytes& b, const std::string& s) {
    const Bytes t = mb::text(s);
    return std::search(b.begin(), b.end(), t.begin(), t.end()) != b.end();
}

}  // namespace

TEST_CASE("tag edit sweep: a field and a TXXX in one set, in place, the ID3v1 tag synced", "[tag-edit][sweep][set-field]") {
    ConfigValues latin1;
    latin1.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    latin1.validate();
    const TagScenario s(example_file(), mixed_build(TagType::Id3v2_3, "TXXX", "d"), latin1, TagScenario::MpegInput{});
    CHECK(holds(s.expected, "per tag"));
    CHECK(holds(s.expected, "TAGMixed title"));   // the sync of the field into ID3v1
    run_sweeps(s, true);
}

TEST_CASE("tag edit sweep: FLAC: a field and an item in one set under AlwaysRebuild", "[tag-edit][sweep][flac][set-field]") {
    const TagScenario s(flac_tag_file(), mixed_build(TagType::VorbisComment, "CUSTOM", ""), flac_config(AG4_WRITE_ALWAYS_REBUILD));
    CHECK(holds(s.expected, "TITLE=Mixed title"));
    CHECK(holds(s.expected, "CUSTOM=per tag"));
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: WAV: a field and an INFO item in one set, in place", "[tag-edit][sweep][wav][set-field]") {
    namespace rb = testsupport::riffb;
    const TagScenario s(wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}, {"IART", "Old artist"}}), wav_junk(100)}), mixed_build(TagType::RiffInfo, "AG4T", ""),
                        ConfigValues(), TagScenario::WavInput{});
    CHECK(holds(s.expected, "Mixed title"));
    CHECK(holds(s.expected, "per tag"));
    run_sweeps(s, true);
}

TEST_CASE("tag edit sweep: AIFF: a field and a text chunk in one set under AlwaysRebuild", "[tag-edit][sweep][aiff][set-field]") {
    namespace rb = testsupport::riffb;
    const TagScenario s(aiff_tag_file({rb::text("NAME", "Old title"), rb::text("AUTH", "Old artist"), rb::Chunk{"JUNK", Bytes(100), {}}}), mixed_build(TagType::AiffText, "ANNO", ""),
                        aiff_config(AG4_WRITE_ALWAYS_REBUILD), TagScenario::AiffInput{});
    CHECK(holds(s.expected, "Mixed title"));
    CHECK(holds(s.expected, "per tag"));
    run_sweeps(s, false);
}

// ---- steps 7a, 7b, 11 and 12: Monkey's Audio, WavPack, raw AAC ("adts", "adif"), TTA and Musepack ("sv7", "sv8")

namespace {

Bytes around_audio_file(const std::string& kind) {
    if (kind == "adts" || kind == "adif") {
        testsupport::aacb::Params p;
        if (kind == "adif") p.adif.emplace();   // no temporary: gcc 15 warns about its copy
        return testsupport::aacb::build(p).bytes;
    }
    if (kind == "tta") return testsupport::ttab::file("plain");
    if (kind == "sv7" || kind == "sv8") return testsupport::mpcb::file(kind);
    return kind == "ape" ? testsupport::apeb::build(testsupport::apeb::Spec{}).bytes : testsupport::wvb::build(testsupport::wvb::Params{}).bytes;
}

TagScenario::ApeAudioInput input_of(const std::string& kind) { return {kind == "adts" || kind == "adif" ? "aac" : kind == "sv7" || kind == "sv8" ? "mpc" : kind}; }

}  // namespace

TEST_CASE("tag edit sweep: tags around the audio: a new APE tag in front of ID3v1 leaves the old or the new file, the audio intact", "[tag-edit][sweep][ape-audio]") {
    const std::string kind = GENERATE(as<std::string>{}, "ape", "wv", "adts", "adif", "tta", "sv7", "sv8");
    const Bytes audio = around_audio_file(kind);
    const TagScenario s(mb::cat({audio, id3v1_tag()}), [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Ape2);
        e.append(1u << 20, FieldEdit{Field::Title, std::string("New ape")});
        return e;
    }, ConfigValues(), input_of(kind));
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    CHECK(Bytes(s.expected.begin(), s.expected.begin() + static_cast<std::ptrdiff_t>(audio.size())) == audio);
    CHECK(Bytes(s.expected.end() - 128, s.expected.end()) == id3v1_tag());
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: tags around the audio: the Title in the APE tag in place leaves the audio and the rest intact", "[tag-edit][sweep][ape-audio]") {
    const std::string kind = GENERATE(as<std::string>{}, "ape", "wv", "adts", "adif", "tta", "sv7", "sv8");
    const Bytes audio = around_audio_file(kind);
    const TagScenario s(mb::cat({audio, ape_tag("Title", "Old title")}), [](const FileModel& f) {
        TagEdits e;
        e.append(tag_id_of(f, TagType::Ape2), FieldEdit{Field::Title, std::string("New title")});
        return e;
    }, ConfigValues(), input_of(kind));
    REQUIRE(s.plan.mode == PlanMode::InPlace);
    CHECK(s.expected == mb::cat({audio, ape_tag("Title", "New title")}));
    run_sweeps(s, true);
}

TEST_CASE("tag edit sweep: tags around the audio: a new ID3v2 tag in front leaves the old or the new file, the audio intact", "[tag-edit][sweep][ape-audio]") {
    const std::string kind = GENERATE(as<std::string>{}, "ape", "wv", "adts", "adif", "tta", "sv7", "sv8");
    const Bytes rest = mb::cat({around_audio_file(kind), ape_tag("Title", "Old title")});
    const TagScenario s(rest, [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Id3v2_3);
        e.append(1u << 20, FieldEdit{Field::Title, std::string("New v2")});
        return e;
    }, ConfigValues(), input_of(kind));
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    REQUIRE(s.expected.size() > rest.size() + 4096);
    CHECK(Bytes(s.expected.end() - static_cast<std::ptrdiff_t>(rest.size()), s.expected.end()) == rest);
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: Monkey's Audio and WavPack: a field and an item in one set under AlwaysRebuild", "[tag-edit][sweep][ape-audio][set-field]") {
    const std::string extension = GENERATE(std::string("ape"), std::string("wv"));
    ConfigValues rebuild;
    rebuild.assign_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD);
    const TagScenario s(mb::cat({around_audio_file(extension), ape_tag("Title", "Old title"), id3v1_tag()}), mixed_build(TagType::Ape2, "Mood", ""), rebuild,
                        TagScenario::ApeAudioInput{extension});
    CHECK(holds(s.expected, "Mixed title"));
    CHECK(holds(s.expected, "per tag"));
    CHECK(holds(s.expected, "TAGMixed title"));   // the sync of the field into ID3v1
    run_sweeps(s, false);
}

// ---- step 8a: MP4

namespace {

TagScenario::Build ilst_title(const std::string& value) {
    return [value](const FileModel& f) {
        TagEdits e;
        e.append(tag_id_of(f, TagType::Mp4Ilst), FieldEdit{Field::Title, value});
        return e;
    };
}

const Bytes& mp4_input(const std::string& name) { return testsupport::mp4v::vectors().inputs.at(name); }

}  // namespace

TEST_CASE("tag edit sweep: MP4: a title in the room of the list leaves the audio and the rest intact", "[tag-edit][sweep][mp4-write]") {
    const TagScenario s(mp4_input("front_room"), ilst_title("New title"), ConfigValues(), TagScenario::ApeAudioInput{"m4a"});
    REQUIRE(s.expected != s.bytes);
    CHECK(holds(s.expected, "New title"));
    run_sweeps(s, true);
}

TEST_CASE("tag edit sweep: MP4: a rebuild that moves the sound corrects the positions in the old or the new file", "[tag-edit][sweep][mp4-write]") {
    const TagScenario s(mp4_input("front_noroom"), ilst_title("A title that is much longer than the one the file holds"), ConfigValues(), TagScenario::ApeAudioInput{"m4a"});
    REQUIRE(s.expected.size() > s.bytes.size());
    const AudioRanges after = TagScenario::exact_of(s.expected, "m4a");
    REQUIRE_FALSE(after.ranges.empty());
    CHECK(after.ranges.front().offset > s.exact.ranges.front().offset);   // the sound moved, so the tables had to change
    run_sweeps(s, false);
}

namespace {

// The file of a case of tests/data/mp4_write/vectors_8b.txt or vectors_8c.txt.
Bytes input_8b(const std::string& case_name) {
    for (const testsupport::mp4v::Vectors8b* v : {&testsupport::mp4v::vectors_8b(), &testsupport::mp4v::vectors_8c()})
        for (const testsupport::mp4v::FileCase8b& c : v->files)
            if (c.name == case_name) return v->inputs.at(c.input);
    throw std::runtime_error("no case " + case_name);
}

struct Kind8b {
    TagType type;
    const char *room, *no_room;   // a file with room behind the tag, and one without
};

TagScenario::Build title_of(TagType type, const std::string& value) {
    return [type, value](const FileModel& f) {
        TagEdits e;
        e.append(tag_id_of(f, type), FieldEdit{Field::Title, value});
        return e;
    };
}

}  // namespace

TEST_CASE("tag edit sweep: MP4: the user data, the 3GPP boxes, mdta and ID32, in place and with a rebuild that moves the sound", "[tag-edit][sweep][mp4-write]") {
    const Kind8b kind = GENERATE(Kind8b{TagType::Mp4Udta, "udta_movie_room/shorter", "udta_movie_noroom/change"}, Kind8b{TagType::Asset3gpp, "3gpp_movie_room/shorter", "3gpp_movie_noroom/change"},
                                 Kind8b{TagType::Mp4Mdta, "mdta_movie_s9/shorter", "mdta_movie_noroom/change"}, Kind8b{TagType::Id3v2InContainer, "id32_movie_room/removal", "id32_movie_noroom/change"});
    CAPTURE(kind.room);
    {
        const TagScenario s(input_8b(kind.room), title_of(kind.type, "Swept"), ConfigValues(), TagScenario::ApeAudioInput{"m4a"});
        REQUIRE(s.plan.mode == PlanMode::InPlace);
        REQUIRE(s.expected != s.bytes);
        run_sweeps(s, true);
    }
    const TagScenario s(input_8b(kind.no_room), title_of(kind.type, "A swept title that is much longer than the one the file holds, so that nothing takes it in"), ConfigValues(),
                        TagScenario::ApeAudioInput{"m4a"});
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    const AudioRanges after = TagScenario::exact_of(s.expected, "m4a");
    REQUIRE_FALSE(after.ranges.empty());
    CHECK(after.ranges.front().offset > s.exact.ranges.front().offset);
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: MP4: a fragmented file, in place and with a rebuild that moves its fragments and their index", "[tag-edit][sweep][mp4-write][fragments]") {
    {
        const TagScenario s(input_8b("explicit/in_place"), ilst_title("Swept"), ConfigValues(), TagScenario::ApeAudioInput{"m4a"});
        REQUIRE(s.plan.mode == PlanMode::InPlace);
        REQUIRE(s.expected != s.bytes);
        run_sweeps(s, true);
    }
    const TagScenario s(input_8b("explicit/grow"), ilst_title("A swept title that is much longer than the one the file holds, so that nothing takes it in"), ConfigValues(), TagScenario::ApeAudioInput{"m4a"});
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    CHECK(TagScenario::exact_of(s.expected, "m4a").ranges.front().offset > s.exact.ranges.front().offset);
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: a new APE tag in front of ID3v1 leaves the old or the new file, the audio intact", "[tag-edit][sweep]") {
    const auto s = new_ape_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);   // the tag is inserted
    REQUIRE(s->expected.size() > s->bytes.size());
    CHECK(Bytes(s->expected.begin(), s->expected.begin() + static_cast<std::ptrdiff_t>(audio_10000().size())) == audio_10000());   // the audio stays in front
    CHECK(Bytes(s->expected.end() - 128, s->expected.end() - 125) == mb::text("TAG"));   // ID3v1 stays last
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: a new ID3v1 tag leaves the old or the new file, the audio intact", "[tag-edit][sweep]") {
    const auto s = new_v1_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);   // 128 bytes are added behind the audio
    REQUIRE(s->expected.size() == s->bytes.size() + 128);
    CHECK(Bytes(s->expected.begin(), s->expected.begin() + static_cast<std::ptrdiff_t>(s->bytes.size())) == s->bytes);   // the old file is the prefix
    CHECK(Bytes(s->expected.end() - 128, s->expected.end() - 125) == mb::text("TAG"));
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: FLAC: the Title in the comment in place leaves the audio and the rest intact", "[tag-edit][sweep][flac]") {
    const auto s = flac_title_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: FLAC: the comment removed in place leaves the audio and the rest intact", "[tag-edit][sweep][flac]") {
    const auto s = flac_comment_removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());   // the block became room
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: FLAC: a picture run removed with AlwaysRebuild leaves the old or the new file, the audio intact", "[tag-edit][sweep][flac]") {
    const auto s = flac_pictures_removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    const flacwrite::Chain chain = flacwrite::parse_chain(s->expected);
    CHECK(std::none_of(chain.blocks.begin(), chain.blocks.end(), [](const flacwrite::ChainBlock& b) { return b.type == 6; }));
    CHECK(std::any_of(chain.blocks.begin(), chain.blocks.end(), [](const flacwrite::ChainBlock& b) { return b.type == 4; }));   // the comment stays
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: WAV: the Title in the INFO list in place leaves the audio and the rest intact", "[tag-edit][sweep][wav]") {
    const auto s = wav_title_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: WAV: the INFO list removed in place (JUNK) leaves the audio and the rest intact", "[tag-edit][sweep][wav]") {
    const auto s = wav_info_removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());   // the chunk became room
    const wavwrite::Form form = wavwrite::parse_form(s->expected);
    CHECK(wavwrite::find(form, "LIST") == nullptr);
    CHECK(wavwrite::find(form, "JUNK") != nullptr);
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: WAV: a new id3 chunk leaves the old or the new file, the audio intact", "[tag-edit][sweep][wav]") {
    const auto s = wav_new_id3_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(s->plan.patches.empty());   // the form size
    REQUIRE(s->expected.size() > s->bytes.size());
    const wavwrite::Form form = wavwrite::parse_form(s->expected);
    CHECK(form.size == s->expected.size() - 8);
    CHECK(wavwrite::find(form, "id3 ") != nullptr);
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: WAV: an RF64 file whose INFO list grows leaves the old or the new file, the audio intact", "[tag-edit][sweep][wav]") {
    const auto s = wav_rf64_growth_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(s->plan.patches.empty());   // riffSize of ds64 and the 32-bit field
    REQUIRE(s->expected.size() > s->bytes.size());
    const wavwrite::Form form = wavwrite::parse_form(s->expected);
    CHECK(form.id == "RF64");
    CHECK(form.size == s->expected.size() - 8);
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: AIFF: the Title in the run in place leaves the audio and the rest intact", "[tag-edit][sweep][aiff]") {
    const auto s = aiff_title_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: AIFF: a run removed in place (JUNK) leaves the audio and the rest intact", "[tag-edit][sweep][aiff]") {
    const auto s = aiff_run_removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    CHECK(s->expected != s->bytes);
    CHECK(s->expected.size() == s->bytes.size());   // the chunks became room
    const aiffwrite::Form form = aiffwrite::parse_form(s->expected);
    CHECK(aiffwrite::find(form, "NAME") == nullptr);
    CHECK(aiffwrite::find(form, "AUTH") == nullptr);
    CHECK(aiffwrite::find(form, "JUNK") != nullptr);
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: AIFF: a new ID3 chunk leaves the old or the new file, the audio intact", "[tag-edit][sweep][aiff]") {
    const auto s = aiff_new_id3_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(s->plan.patches.empty());   // the form size
    REQUIRE(s->expected.size() > s->bytes.size());
    const aiffwrite::Form form = aiffwrite::parse_form(s->expected);
    CHECK(form.size == s->expected.size() - 8);
    CHECK(aiffwrite::find(form, "ID3 ") != nullptr);
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: AIFF: a comment appended under AlwaysRebuild leaves the old or the new file, the audio intact", "[tag-edit][sweep][aiff]") {
    const auto s = aiff_comment_append_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(s->plan.patches.empty());   // the form size
    const aiffwrite::Form form = aiffwrite::parse_form(s->expected);
    CHECK(form.size == s->expected.size() - 8);
    const aiffwrite::ParsedChunk* comt = aiffwrite::find(form, "COMT");
    REQUIRE(comt != nullptr);
    const std::vector<aiffwrite::ParsedComment> comments = aiffwrite::comments_of(aiffwrite::payload(s->expected, *comt));
    REQUIRE(comments.size() == 2);
    CHECK(comments[0].text == "first");
    CHECK(comments[1].text == "second");
    CHECK(comments[1].time_stamp == 0x7C25B080u);
    run_sweeps(*s, false);
}

// ---- step 5: the pictures

TEST_CASE("tag edit sweep: an APIC added in place into the ID3v2 tag leaves the audio and the rest intact", "[tag-edit][sweep][picture]") {
    const auto s = apic_in_place_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    REQUIRE(s->expected.size() == s->bytes.size());
    const Bytes apic = pictest::apic_frame(3, "image/png", 3, "Front", pictest::image(kPictureImage));
    CHECK_FALSE(contains(s->bytes, apic));
    CHECK(contains(Bytes(s->expected.begin(), s->expected.begin() + static_cast<std::ptrdiff_t>(kTag)), apic));   // the frame of the specification, inside the tag
    CHECK(Bytes(s->expected.begin() + static_cast<std::ptrdiff_t>(kTag), s->expected.end()) == Bytes(s->bytes.begin() + static_cast<std::ptrdiff_t>(kTag), s->bytes.end()));
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: an APE cover in a new tag leaves the old or the new file, the audio intact", "[tag-edit][sweep][picture]") {
    const auto s = ape_cover_new_tag_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    const Bytes cover = pictest::ape_cover_item(3, "cover.png", pictest::image(kPictureImage));   // an empty description is cover.<ext> (O4)
    CHECK(contains(s->expected, cover));
    CHECK(Bytes(s->expected.begin(), s->expected.begin() + static_cast<std::ptrdiff_t>(audio_10000().size())) == audio_10000());
    CHECK(Bytes(s->expected.end() - 128, s->expected.end()) == id3v1_tag());   // ID3v1 stays last
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: FLAC: a picture added in place leaves the audio and the rest intact", "[tag-edit][sweep][flac][picture]") {
    const auto s = flac_picture_in_place_scenario();
    REQUIRE(s->plan.mode == PlanMode::InPlace);
    REQUIRE(s->expected.size() == s->bytes.size());
    const flacwrite::Chain chain = flacwrite::parse_chain(s->expected);
    std::vector<int> types;
    for (const flacwrite::ChainBlock& b : chain.blocks) types.push_back(b.type);
    CHECK(types == std::vector<int>{0, 4, 6, 6, 1});
    REQUIRE(chain.blocks.size() == 5);
    const flacwrite::ChainBlock& added = chain.blocks[3];
    CHECK(Bytes(s->expected.begin() + static_cast<std::ptrdiff_t>(added.offset + 4), s->expected.begin() + static_cast<std::ptrdiff_t>(added.offset + 4 + added.length)) ==
          pictest::flac_picture_block(4, "Back", kPictureImage).payload);
    run_sweeps(*s, true);
}

TEST_CASE("tag edit sweep: FLAC: a middle PICTURE block removed by a rebuild leaves the old or the new file, the audio intact", "[tag-edit][sweep][flac][picture]") {
    const auto s = flac_picture_middle_removal_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    const flacwrite::Chain chain = flacwrite::parse_chain(s->expected);
    std::vector<int> types;
    std::vector<Bytes> pictures;
    for (const flacwrite::ChainBlock& b : chain.blocks) {
        types.push_back(b.type);
        if (b.type == 6) pictures.emplace_back(s->expected.begin() + static_cast<std::ptrdiff_t>(b.offset + 4), s->expected.begin() + static_cast<std::ptrdiff_t>(b.offset + 4 + b.length));
    }
    CHECK(types == std::vector<int>{0, 4, 6, 6, 1});   // one run of two blocks, the padding behind it
    CHECK(pictures == std::vector<Bytes>{pictest::flac_picture_block(0, "f0", "baseline.jpg").payload, pictest::flac_picture_block(2, "f2", "palette.bmp").payload});
    run_sweeps(*s, false);
}

TEST_CASE("tag edit sweep: WAV: a picture in a new id3 chunk leaves the old or the new file, the audio intact", "[tag-edit][sweep][wav][picture]") {
    const auto s = wav_picture_new_id3_scenario();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    REQUIRE_FALSE(s->plan.patches.empty());   // the form size
    const wavwrite::Form form = wavwrite::parse_form(s->expected);
    CHECK(form.size == s->expected.size() - 8);
    const wavwrite::ParsedChunk* id3 = wavwrite::find(form, "id3 ");
    REQUIRE(id3 != nullptr);
    CHECK(contains(wavwrite::payload(s->expected, *id3), pictest::apic_frame(3, "image/png", 3, "Front", pictest::image(kPictureImage))));
    run_sweeps(*s, false);
}

// "The caller decides" (docs/formats/tag-level-writing.md, Task 6): one new kind of content each in FLAC and behind audio
TEST_CASE("tag edit sweep: FLAC: a picture of an unknown format leaves the old or the new file, the audio intact", "[tag-edit][sweep][flac][picture]") {
    const Bytes image = mb::text("\xFF\x0A no format AG4 knows");
    const TagScenario s(
        flac_picture_file(1),
        [&](const FileModel& f) {
            ItemChange a = add_picture_change(1u << 20, "PICTURE", PictureType::BackCover, "Back");
            a.bytes = image;
            a.picture = PictureSpec{PictureType::BackCover, "application/octet-stream", ImageFormat::Unknown, 0, 0, 0, 0};
            TagEdits e;
            e.append(tag_id_of(f, TagType::FlacPictures), std::move(a));
            return e;
        },
        flac_config(AG4_WRITE_ALWAYS_REBUILD));
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    CHECK(contains(s.expected, flacwrite::fb::picture(4, "application/octet-stream", "Back", 0, 0, 0, 0, image).payload));
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: a new APE v1 tag in front of ID3v1 leaves the old or the new file, the audio intact", "[tag-edit][sweep][ape1]") {
    const TagScenario s(mb::cat({audio_10000(), id3v1_tag()}), [](const FileModel&) {
        TagEdits e;
        e.add_new(1u << 20, TagType::Ape1);
        e.append(1u << 20, FieldEdit{Field::Title, std::string("New v1")});
        return e;
    });
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    const Bytes audio = audio_10000();
    CHECK(Bytes(s.expected.begin(), s.expected.begin() + static_cast<std::ptrdiff_t>(audio.size())) == audio);
    CHECK(contains(s.expected, mb::cat({mb::text("New v1APETAGEX"), Bytes{std::byte{0xE8}, std::byte{0x03}, std::byte{0}, std::byte{0}}})));
    CHECK(Bytes(s.expected.end() - 128, s.expected.end()) == id3v1_tag());
    run_sweeps(s, false);
}

// A3 and A4 of the audit (docs/formats/tag-level-writing.md, Task 3): the tags in front of the audio
TEST_CASE("tag edit sweep: FLAC: a picture in the ID3v2 tag in front leaves the old or the new file, the audio intact", "[tag-edit][sweep][flac][picture]") {
    const Bytes stream = flac_tag_file();
    ConfigValues config = flac_config(AG4_WRITE_ALWAYS_REBUILD);
    config.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_LATIN1);
    const TagScenario s(
        mb::cat({id3v2_tag(kTag), stream}),
        [](const FileModel& f) {
            TagEdits e;
            e.append(tag_id_of(f, TagType::Id3v2_3), add_picture_change(1u << 20, "APIC", PictureType::FrontCover, "Front"));
            return e;
        },
        config);
    REQUIRE(s.plan.mode == PlanMode::Rebuild);
    CHECK(contains(s.expected, pictest::apic_frame(3, "image/png", 3, "Front", pictest::image(kPictureImage))));
    CHECK(Bytes(s.expected.end() - static_cast<std::ptrdiff_t>(stream.size()), s.expected.end()) == stream);
    run_sweeps(s, false);
}

TEST_CASE("tag edit sweep: an APE tag at the start, in place and by a rebuild, leaves the audio and the rest intact", "[tag-edit][sweep][ape-start]") {
    const bool in_place = GENERATE(true, false);
    const auto le32 = [](uint32_t v) {
        Bytes b;
        pictest::put_le32(b, v);
        return b;
    };
    const auto start_tag = [&](const std::string& title) {
        const Bytes item = mb::cat({le32(static_cast<uint32_t>(title.size())), le32(0), mb::text("Title"), Bytes(1), mb::text(title)});
        const auto block = [&](uint32_t flags) { return mb::cat({mb::text("APETAGEX"), le32(2000), le32(static_cast<uint32_t>(item.size() + 32)), le32(1), le32(flags), Bytes(8)}); };
        return mb::cat({block(0xA0000000u), item, block(0x80000000u)});
    };
    const std::string title = in_place ? "New title" : "A much longer title of the APE tag";
    const Bytes rest = mb::cat({audio_10000(), ape_tag("Title", "End title"), id3v1_tag()});
    const TagScenario s(mb::cat({start_tag("Old title"), rest}), [&](const FileModel& f) {
        REQUIRE(f.tags.front().position == TagPosition::Start);
        TagEdits e;
        e.append(f.tags.front().id, FieldEdit{Field::Title, title});
        return e;
    });
    CHECK(s.expected == mb::cat({start_tag(title), rest}));
    run_sweeps(s, in_place);
}

// A2 of the audit (docs/formats/tag-level-writing.md, Task 5): new tags around a FLAC stream and behind a WAV or AIFF form
TEST_CASE("tag edit sweep: new tags around a FLAC stream or behind a form leave the old or the new file, the audio intact", "[tag-edit][sweep][flac][wav][aiff][outer-tags]") {
    namespace rb = testsupport::riffb;
    const std::string kind = GENERATE("flac", "wav", "aiff");
    const TagScenario::Build build = [&](const FileModel&) {
        TagEdits e;
        if (kind == "flac") {
            e.add_new(1u << 22, TagType::Id3v2_3);
            e.append(1u << 22, FieldEdit{Field::Title, std::string("New v2")});
        }
        e.add_new(1u << 20, TagType::Ape2);
        e.append(1u << 20, FieldEdit{Field::Title, std::string("New ape")});
        e.add_new(1u << 21, TagType::Id3v1);
        e.append(1u << 21, FieldEdit{Field::Title, std::string("New v1")});
        return e;
    };
    const auto s = [&] {
        if (kind == "flac") return std::make_unique<TagScenario>(flac_tag_file(), build, flac_config(AG4_WRITE_AUTO));
        if (kind == "wav") return std::make_unique<TagScenario>(wav_tag_file(rb::Form::Riff, {wav_info({{"INAM", "Old title"}})}), build, ConfigValues(), TagScenario::WavInput{});
        return std::make_unique<TagScenario>(rb::file(rb::Form::Aiff, {rb::comm(2, 100, 16, 44100), rb::text("NAME", "Old title"), rb::ssnd(rb::pcm_payload(100, 2, 16, true, true))}), build,
                                             ConfigValues(), TagScenario::AiffInput{});
    }();
    REQUIRE(s->plan.mode == PlanMode::Rebuild);
    CHECK(contains(s->expected, s->bytes));
    CHECK((s->expected.size() > s->bytes.size() + 128 + 64));
    CHECK(Bytes(s->expected.end() - 128, s->expected.end() - 119) == mb::text("TAGNew v1"));
    run_sweeps(*s, false);
}

// ---- step 9: Ogg

TEST_CASE("tag edit sweep: Ogg: a title in the comment packet, in place and with new page numbers behind it", "[tag-edit][sweep][ogg-write]") {
    const std::string name = GENERATE(as<std::string>{}, "vorbis", "opus", "speex", "flac");
    const bool in_place = GENERATE(true, false);
    INFO(name);
    const TagScenario s(testsupport::oggv::vectors().inputs.at(name), [&](const FileModel& f) {
        TagEdits e;
        e.append(tag_id_of(f, TagType::VorbisComment), FieldEdit{Field::Title, in_place ? std::string("new title") : std::string(66000, 'n')});
        return e;
    }, ConfigValues(), TagScenario::ApeAudioInput{"ogg"});
    REQUIRE((s.plan.mode == PlanMode::InPlace) == in_place);
    REQUIRE(s.expected != s.bytes);
    run_sweeps(s, in_place);
}

TEST_CASE("tag edit sweep: Ogg: the pictures of a FLAC stream go", "[tag-edit][sweep][ogg-write]") {
    const TagScenario s(testsupport::oggv::vectors().inputs.at("pic_two"), [](const FileModel& f) {
        TagEdits e;
        e.remove_tag(tag_id_of(f, TagType::FlacPictures));
        return e;
    }, ConfigValues(), TagScenario::ApeAudioInput{"ogg"});
    REQUIRE(s.expected.size() < s.bytes.size());
    run_sweeps(s, false);
}

// ---- step 10: ASF

TEST_CASE("tag edit sweep: ASF: two objects change, in place and with a longer header", "[tag-edit][sweep][asf-write]") {
    const bool in_place = GENERATE(true, false);
    const TagScenario s(testsupport::asfv::vectors().inputs.at("room"), [&](const FileModel& f) {
        TagEdits e;
        e.append(tag_id_of(f, TagType::AsfContent), FieldEdit{Field::Title, in_place ? std::string("x") : std::string(5000, 'n')});
        e.append(tag_id_of(f, TagType::AsfMetadataLibrary), FieldEdit{Field::Genre, std::string("x")});
        return e;
    }, ConfigValues(), TagScenario::ApeAudioInput{"wma"});
    REQUIRE((s.plan.mode == PlanMode::InPlace) == in_place);
    REQUIRE(s.expected != s.bytes);
    run_sweeps(s, in_place);
}
