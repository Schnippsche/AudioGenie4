// SPDX-License-Identifier: LGPL-2.1-or-later
// Step 6 (plan 2026-11-14-set-field-as-client.md, "The proof of byte identity"; 6e): what ag4_set_field writes, against fixed vectors.  Builder files with
// seeded random edit sets and configurations go through plan_X_save, the wrapper over the resolver and the planner per tag, and the fingerprint of each
// outcome (the steps, bytes, reasons, patches, mode, warnings and infos in order, or a refusal's status, message and position) is compared with the line
// the frozen field path of commit 810ddd6 gave for it (tests/support/plan_vectors.hpp, tests/data/set_field/).  Two listed differences are in the vectors,
// decided by the owner: a new ID3v2 tag without a frame is not written (MPEG, after 6b), and two runs of AIFF text chunks are not joined (6d).
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "config/values.hpp"
#include "session/edit_set.hpp"
#include "support/aiff_write_checks.hpp"
#include "support/flac_builder.hpp"
#include "support/flac_write_checks.hpp"
#include "support/picture_checks.hpp"
#include "support/plan_vectors.hpp"
#include "support/wav_write_checks.hpp"
#include "support/write_checks.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "write/aiff_plan.hpp"
#include "write/flac_plan.hpp"
#include "write/mpeg_plan.hpp"
#include "write/resolve_rules.hpp"
#include "write/wav_plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace ag4;

namespace {

using Bytes = std::vector<std::byte>;

using Outcome = testsupport::PlanOutcome;

Outcome run(const std::function<WritePlan()>& planner) { return testsupport::plan_outcome(planner); }

// The list that says what the empty option does writes the same file (docs/formats/tag-rules.md, "The code"): the same steps and bytes; the
// messages are its own.  Remove moves values (X3), which the policy does not, and has no counterpart.
struct Rules {
    int same = 0, other = 0;
    void compare(const Outcome& now, const FileModel& model, const MemorySource& src, const Bytes& original, const EditSet& edits, ConfigValues config, const char* key, const std::string& list, const std::string& synced) {
        const auto policy = config.get_int(AG4_OPT_SECONDARY_TAGS);
        if (!now.plan || edits.empty() || policy == AG4_SECONDARY_REMOVE) return;
        config.assign_string(find_option(key)->id, list + (policy == AG4_SECONDARY_SYNC_EXISTING ? synced : ""));
        TagEdits set;
        set.add_fields(edits);
        const Outcome ruled = run([&] { return plan_by_rules(model, src, set, config); });
        INFO("by the rules: " << (ruled.plan ? "a plan" : ruled.message));
        if (!ruled.plan) {
            CHECK(ruled.status == AG4_LIMIT_EXCEEDED);
            ++other;
            return;
        }
        CHECK((writecheck::apply_plan(*ruled.plan, original) == writecheck::apply_plan(*now.plan, original)));
        ++same;
    }

    // The rules AG4 has by itself through the same resolver: what a set with a map, a named field or a list of its own goes by for its other fields.  The file may be laid out
    // otherwise (which of two tags of a kind, values kept that SecondaryTags Remove loses), but every field reads the same.  `File`: opens the bytes.
    template <class File>
    void compare_defaults(const Outcome& now, const FileModel& model, const MemorySource& src, const Bytes& original, const EditSet& edits, const ConfigValues& config) {
        if (!now.plan || edits.empty()) return;
        TagEdits set;
        set.add_fields(edits);
        const Outcome ruled = run([&] { return plan_by_rules(model, src, set, config); });
        if (!ruled.plan) {   // tags or items are counted per tag, or the other layout does not fit the room
            UNSCOPED_INFO("by the rules AG4 has by itself: " << ruled.message);
            CHECK(ruled.status != AG4_INTERNAL);
            ++default_refused;
            return;
        }
        const Bytes a = writecheck::apply_plan(*now.plan, original), b = writecheck::apply_plan(*ruled.plan, original);
        if (a == b) {
            ++default_same;
            return;
        }
        ++default_other;
        const File fa(a), fb(b);
        for (int32_t f = 1; f <= AG4_FIELD_REPLAYGAIN_ALBUM; ++f) {
            const Field field = static_cast<Field>(f);
            const auto was = field_values(fa.model(), field), is = field_values(fb.model(), field), first = field_values(model, field);
            INFO("by the rules AG4 has by itself: " << field_name(field) << " first " << (first.empty() ? "<none>" : first.front()) << " was " << (was.empty() ? "<none>" : was.front()) << " is " << (is.empty() ? "<none>" : is.front()));
            const bool date = field == Field::Year || field == Field::Date;   // one place in most tags
            const FieldEdit* edit = edits.find(field);
            if (!edit && date) edit = edits.find(field == Field::Year ? Field::Date : Field::Year);
            if (date && edits.find(Field::Year) && edits.find(Field::Date)) continue;   // which of the two decides is a matter of the tag
            const bool gone = edit && (!edit->value || edit->value->empty());
            // AIFF: a further NAME, AUTH, (c) or COMT is not read while the first one stands, and is afterwards (the known limit of the calls per tag)
            if (model.format.container == Container::Aiff && was != is && (gone || (!edit && first.empty()))) continue;
            // as the other path leaves it, as asked for, or for a removed field what a tag that is not written still holds
            CHECK((was == is || (gone ? is.empty() || is != first : edit ? !is.empty() && (is.front() == *edit->value || (field == Field::Year && is.front() == edit->value->substr(0, 4))) : is == first)));
        }
    }
    int default_same = 0, default_other = 0, default_refused = 0;
};

// The tallies that show what the random sets reached.
struct Tally {
    int runs = 0, refused = 0, in_place = 0, rebuilt = 0, copied = 0, nothing_to_remove = 0, damaged = 0, new_comment = 0, with_infos = 0, empty_sets = 0;
    std::map<ag4_status, int> statuses;
    void count(const Outcome& o, const EditSet& e) {
        ++runs;
        if (e.empty()) ++empty_sets;
        if (!o.plan) {
            ++refused;
            ++statuses[o.status];
            if (o.message.find("damaged") != std::string::npos) ++damaged;
            return;
        }
        if (!o.plan->infos.empty()) ++with_infos;
        for (const std::string& i : o.plan->infos)
            if (i.find("nothing to remove") != std::string::npos) ++nothing_to_remove;
        bool emits = false;
        for (const Step& s : o.plan->steps) emits = emits || s.kind != StepKind::Copy;
        if (!emits) ++copied;
        else if (o.plan->mode == PlanMode::InPlace) ++in_place;
        else ++rebuilt;
    }
};

// ---- FLAC

const std::vector<std::string> kFieldPool = {
    "TITLE=Old title", "title=lower title", "ARTIST=Old artist", "ALBUM=Keep", "ALBUM ARTIST=aa", "ALBUMARTIST=bb", "YEAR=1999", "DATE=2000-01-02",
    "TRACKNUMBER=3/10", "TRACKNUMBER=4", "TRACKTOTAL=12", "TOTALTRACKS=13", "DISCNUMBER=1/2", "DISCTOTAL=3", "TOTALDISCS=4", "DESCRIPTION=d", "COMMENT=c",
    "TITLE", "COMMENT", "ENCODER=e", "ENCODEDBY=f", "GENRE=Rock", "BPM=120", "ISRC=X", "COMPILATION=1", "REPLAYGAIN_TRACK_GAIN=-1 dB", "LYRICS=la", "CUSTOM=x",
    "COVERARTMIME=image/png", "copyright=(c)",
};

const std::vector<std::string> kValues = {
    "", "v", "New title", "1/2", "7", "12/", "/5", "1/2/3", "2001-02-03", "1999", "\xc3\x9cn\xc3\xaf" "c\xc3\xb8" "d\xc3\xa9", "\xe2\x9c\x93", " spaced ", "a=b",
};

struct FlacCase {
    Bytes bytes;
    std::string what;
};

// One draw per argument list in all the generators below: the order in which a compiler evaluates the arguments of a call is unspecified (gcc and MSVC on x86 take
// the last one first, clang and gcc on s390x the first), and another order is another case than the recorded one.
FlacCase random_flac(std::mt19937& rng) {
    namespace fbl = testsupport::flacb;
    namespace wc = writecheck;
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    std::ostringstream what;
    std::vector<fbl::Block> blocks;
    if (pick(3) == 0) {
        blocks.push_back(fbl::application("abcd", Bytes{std::byte{1}, std::byte{2}, std::byte{3}}));
        what << " app";
    }
    const unsigned comment = pick(10);   // 0, 1: none; 2: damaged; 3: two blocks; else one
    if (comment >= 2) {
        std::vector<std::string> fields;
        for (unsigned i = 0, n = pick(7); i < n; ++i) fields.push_back(kFieldPool[pick(static_cast<unsigned>(kFieldPool.size()))]);
        if (comment == 2) {
            blocks.push_back(fbl::vorbis_comment("ref", fields, static_cast<uint32_t>(fields.size() + 3)));
            what << " damaged-comment";
        } else {
            blocks.push_back(fbl::vorbis_comment("ref", fields));
            what << " comment(" << fields.size() << ")";
        }
    }
    if (pick(3) == 0) {
        blocks.push_back(pictest::flac_picture_block(3, "front", "rgb.png"));
        what << " picture";
    }
    if (comment == 3) {
        blocks.push_back(fbl::vorbis_comment("second", {"TITLE=Second"}));
        what << " second-comment";
    }
    static const size_t kPaddings[] = {0, 4, 50, 300, 5000};
    for (unsigned i = 0, n = pick(3); i < n; ++i) {
        const size_t pad = kPaddings[pick(5)];
        blocks.push_back(fbl::padding(pad));
        what << " padding(" << pad << ")";
    }
    if (pick(40) == 0) {
        blocks.push_back(fbl::block(127, Bytes(8, std::byte{0})));   // refused by the chain
        what << " type127";
    }
    const Bytes stream = flacwrite::flac_stream(blocks);
    Bytes front, back;
    if (pick(4) == 0) {
        front = wc::id3v2_tag(1024, "V2 title", "V2 artist", pick(2) == 0 ? 3 : 4);
        what << " id3v2";
    }
    switch (pick(5)) {
        case 0:
            back = wc::id3v1_tag("V1 title", "V1 artist");
            what << " id3v1";
            break;
        case 1:
            back = wc::ape_tag("Title", "Ape title");
            what << " ape";
            break;
        default: break;
    }
    return {wc::mb::cat({front, stream, back}), what.str()};
}

const std::vector<Field> kFields = {Field::Title,   Field::Artist,   Field::Album,   Field::AlbumArtist, Field::Composer, Field::Genre,           Field::Year,
                                    Field::Date,    Field::Track,    Field::TrackTotal, Field::Disc,     Field::DiscTotal, Field::Comment,       Field::Lyrics,
                                    Field::Copyright, Field::Encoder, Field::Bpm,     Field::Isrc,        Field::Compilation, Field::ReplayGainTrack, Field::ReplayGainAlbum,
                                    Field::Rating};

EditSet random_edits(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    EditSet e;
    const unsigned n = pick(10) == 0 ? 0 : 1 + pick(5);
    for (unsigned i = 0; i < n; ++i) {
        Field f = kFields[pick(static_cast<unsigned>(kFields.size()))];
        if (f == Field::Rating && pick(3) != 0) f = Field::Title;   // Rating is refused: now and then
        if (pick(60) == 0) f = Field::None;
        if (pick(4) == 0) {
            e.remove(f);
            what << " remove " << field_name(f) << ";";
        } else {
            std::string v = kValues[pick(static_cast<unsigned>(kValues.size()))];
            if (pick(30) == 0) v = std::string(300, 'x');
            e.set(f, v);
            what << " set " << field_name(f) << " '" << v << "';";
        }
    }
    return e;
}

// The defaults, with the one that depends on the pointer size set to its 64-bit value (MaxTagSize: 256 MiB, 64 MiB in a 32-bit build): it is part of the case in
// words, and the recorded fingerprint of the input holds on every platform.
ConfigValues same_on_every_platform() {
    ConfigValues c;
    c.assign_int(AG4_OPT_MAX_TAG_SIZE, int64_t{256} * 1024 * 1024);
    return c;
}

ConfigValues random_config(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    ConfigValues c = same_on_every_platform();
    static const int32_t kStrategies[] = {AG4_WRITE_AUTO, AG4_WRITE_ALWAYS_REBUILD, AG4_WRITE_IN_PLACE_ONLY};
    const int32_t strategy = kStrategies[pick(3)];
    c.assign_int(AG4_OPT_WRITE, strategy);
    static const int64_t kPaddings[] = {0, 4, 1000, 4096};
    int64_t padding = kPaddings[pick(4)];
    int64_t max_padding = -1;
    switch (pick(6)) {
        case 0: max_padding = 100; break;
        case 1: max_padding = 0x2000000; padding = pick(2) == 0 ? 0x1000000 : padding; break;   // PaddingFlac above the 24 bits of a block
        default: break;
    }
    if (max_padding >= 0) {   // MaxPadding is not below any padding option
        for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF})
            c.assign_int(id, std::min<int64_t>(max_padding, 100));
        c.assign_int(AG4_OPT_MAX_PADDING, max_padding);
    }
    if (max_padding < 0 || padding <= max_padding) c.assign_int(AG4_OPT_PADDING_FLAC, padding);
    c.validate();
    // the limits of the save: the field path holds a set of field calls alone to none of them but the 24 bits of a block (no check B, no per-tag limits: P8)
    const auto lowered = [&](int32_t option, int64_t value) {
        ConfigValues t = c;
        try {
            t.assign_int(option, value);
            t.validate();
            c = t;
        } catch (const Failure&) {
        }
    };
    if (pick(6) == 0) lowered(AG4_OPT_MAX_TAGS_PER_FILE, 1 + pick(2));
    if (pick(6) == 0) lowered(AG4_OPT_MAX_ITEMS_PER_TAG, 1 + pick(3));
    if (pick(6) == 0) lowered(AG4_OPT_MAX_TAG_SIZE, 60 + pick(100));
    what << " strategy " << strategy << " PaddingFlac " << c.get_int(AG4_OPT_PADDING_FLAC) << " MaxPadding " << c.get_int(AG4_OPT_MAX_PADDING) << " MaxTagsPerFile "
         << c.get_int(AG4_OPT_MAX_TAGS_PER_FILE) << " MaxItemsPerTag " << c.get_int(AG4_OPT_MAX_ITEMS_PER_TAG) << " MaxTagSize " << c.get_int(AG4_OPT_MAX_TAG_SIZE);
    return c;
}

}  // namespace

TEST_CASE("set-field vectors: FLAC, plan_flac_save gives the recorded outcomes (3000 cases, fixed seed)", "[set-field][vectors][flac]") {
    constexpr unsigned kSeed = 20261114;
    std::mt19937 rng(kSeed);
    Tally tally;
    testsupport::PlanVectors vectors("flac");
    REQUIRE(vectors.size() == 3000);
    Rules rules;
    for (int run_no = 0; run_no < 3000; ++run_no) {
        const FlacCase file = random_flac(rng);
        std::ostringstream what;
        what << "seed " << kSeed << " run " << run_no << ":" << file.what << " |";
        const EditSet edits = random_edits(rng, what);
        what << " |";
        const ConfigValues config = random_config(rng, what);
        INFO(what.str());
        const flacwrite::Flac f(file.bytes);
        const MemorySource src = f.source();
        const Outcome now = run([&] { return plan_flac_save(f.model(), src, edits, config); });
        const std::string got = vectors.line(what.str(), file.bytes, now);
        CHECK(got == vectors.recorded(static_cast<size_t>(run_no)));
        tally.count(now, edits);
        rules.compare(now, f.model(), src, file.bytes, edits, config, "Flac.Write", "VorbisComment:create", "");
        rules.compare_defaults<flacwrite::Flac>(now, f.model(), src, file.bytes, edits, config);
        if (now.plan)
            for (const Step& s : now.plan->steps)
                if (s.kind == StepKind::Emit && s.source.length == 0 && s.range == RangeKind::Tag) {
                    ++tally.new_comment;
                    break;
                }
    }
    INFO("the defaults by the rules: " << rules.default_same << " same, " << rules.default_other << " otherwise laid out, " << rules.default_refused << " refused");
    CHECK(rules.default_same > 800);
    CHECK(rules.default_refused < 200);
    std::ostringstream counts;
    counts << "runs " << tally.runs << " refused " << tally.refused << " in place " << tally.in_place << " rebuilt " << tally.rebuilt << " copied " << tally.copied
           << " nothing to remove " << tally.nothing_to_remove << " damaged " << tally.damaged << " new comment " << tally.new_comment << " with infos " << tally.with_infos
           << " empty sets " << tally.empty_sets << " statuses:";
    for (const auto& [status, n] : tally.statuses) counts << " " << status << "x" << n;
    INFO(counts.str());
    WARN(counts.str());
    // the random sets reach every branch of the field path
    CHECK(tally.refused > 100);
    CHECK(tally.in_place > 300);
    CHECK(tally.rebuilt > 300);
    CHECK(tally.copied > 100);
    CHECK(tally.nothing_to_remove > 10);
    CHECK(tally.damaged > 50);
    CHECK(tally.new_comment > 100);
    CHECK(tally.with_infos > 50);
    CHECK(tally.statuses.size() >= 3);
    INFO("by the rules " << rules.same << " same, " << rules.other << " refused");
    CHECK(rules.same > 1000);
    CHECK(rules.other < 100);
}

TEST_CASE("set-field vectors: FLAC, a comment above the 24 bits of a block and a PaddingFlac above them are refused", "[set-field][vectors][flac]") {
    namespace fbl = testsupport::flacb;
    const Bytes bytes = flacwrite::flac_stream({fbl::vorbis_comment("ref", {"TITLE=Old"}), fbl::padding(300)});
    const flacwrite::Flac f(bytes);
    const MemorySource src = f.source();
    EditSet big;
    big.set(Field::Lyrics, std::string(0x1000000, 'x'));
    const ConfigValues plain;
    Outcome now = run([&] { return plan_flac_save(f.model(), src, big, plain); });
    CHECK(now.status == AG4_LIMIT_EXCEEDED);
    CHECK(testsupport::fingerprint(now) == "a411df90d8797c65");
    ConfigValues padded;
    padded.assign_int(AG4_OPT_MAX_PADDING, 0x2000000);
    padded.assign_int(AG4_OPT_PADDING_FLAC, 0x1000000);
    padded.assign_int(AG4_OPT_WRITE, AG4_WRITE_ALWAYS_REBUILD);
    padded.validate();
    EditSet title;
    title.set(Field::Title, "New");
    now = run([&] { return plan_flac_save(f.model(), src, title, padded); });
    CHECK(now.status == AG4_LIMIT_EXCEEDED);
    CHECK(testsupport::fingerprint(now) == "c6ef112f642ca802");
}

// ---- MPEG audio (6b)

namespace {

namespace ib = id3v2_builder;
namespace wc = writecheck;

Bytes latin1(const std::string& s) { return wc::mb::cat({ib::b({0}), wc::mb::text(s)}); }

Bytes comm(const std::string& description, const std::string& text, int version) {
    return ib::frame("COMM", wc::mb::cat({ib::b({0}), wc::mb::text("eng"), wc::mb::text(description), ib::b({0}), wc::mb::text(text)}), 0, version);
}

// The frames of a v2.3 or v2.4 tag, drawn from a pool that reaches the rules of the field path: Date and Year in both versions, the pairs, COMM with and
// without a description, an encrypted COMM and USLT (opaque), TSSE and TENC, TXXX, a picture.
Bytes random_frames(std::mt19937& rng, int version, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    Bytes body;
    for (unsigned i = 0, n = pick(7); i < n; ++i) {
        switch (pick(15)) {
            case 0: ib::put(body, ib::frame("TIT2", latin1("Old title"), 0, version)); what << " TIT2"; break;
            case 1: ib::put(body, ib::frame("TPE1", latin1("Old artist"), 0, version)); what << " TPE1"; break;
            case 2: ib::put(body, ib::frame("TYER", latin1("1999"), 0, version)); what << " TYER"; break;
            case 3: ib::put(body, ib::frame("TDRC", latin1("1998-07-06"), 0, version)); what << " TDRC"; break;
            case 4: ib::put(body, ib::frame("TRCK", latin1(pick(2) ? "3/10" : "4"), 0, version)); what << " TRCK"; break;
            case 5: ib::put(body, ib::frame("TPOS", latin1("1/2"), 0, version)); what << " TPOS"; break;
            case 6: ib::put(body, comm("", "Old comment", version)); what << " COMM"; break;
            case 7: ib::put(body, comm("iTunNORM", " 0000", version)); what << " COMM(desc)"; break;
            case 8: ib::put(body, ib::frame(pick(2) ? "COMM" : "USLT", wc::mb::cat({ib::b({0x2A}), wc::mb::text("secret")}), version == 3 ? 0x0040 : 0x0004, version)); what << " encrypted"; break;
            case 9: ib::put(body, ib::frame(pick(2) ? "TSSE" : "TENC", latin1("enc"), 0, version)); what << " TSSE/TENC"; break;
            case 10: ib::put(body, ib::frame("TXXX", wc::mb::cat({ib::b({0}), wc::mb::text("CUSTOM"), ib::b({0}), wc::mb::text("x")}), 0, version)); what << " TXXX"; break;
            case 11: ib::put(body, ib::frame("APIC", wc::mb::cat({ib::b({0}), wc::mb::text("image/png"), ib::b({0, 3, 0, 1, 2, 3})}), 0, version)); what << " APIC"; break;
            case 12: ib::put(body, ib::frame("USLT", wc::mb::cat({ib::b({0}), wc::mb::text("eng"), ib::b({0}), wc::mb::text("la la")}), 0, version)); what << " USLT"; break;
            case 13: ib::put(body, ib::frame("TCON", latin1("Rock"), 0, version)); what << " TCON"; break;
            default: ib::put(body, ib::frame("ZZZZ", latin1("unknown"), version == 3 ? 0x8000 : 0x4000, version)); what << " ZZZZ(alter)"; break;   // discarded on rewriting
        }
    }
    return body;
}

struct Mp3Case {
    Bytes bytes;
    std::string what;
};

Mp3Case random_mp3(std::mt19937& rng) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    std::ostringstream what;
    static const size_t kPaddings[] = {0, 10, 100, 1000, 5000};
    Bytes front;
    switch (pick(12)) {
        case 0:
        case 1: what << " no-id3v2"; break;
        case 2: {   // v2.2
            front = ib::tag_bytes(2, 0, wc::mb::cat({ib::frame22("TT2", latin1("Hi")), ib::frame22("TYE", latin1("1990")), ib::frame22("COM", ib::b({0, 'e', 'n', 'g', 0, 'c'})),
                                                       ib::frame22("XYZ", latin1("odd"))}),
                                  kPaddings[pick(5)]);
            what << " v2.2";
            break;
        }
        case 3: {   // damaged: a frame larger than the tag
            Bytes body = ib::frame("TIT2", latin1("a"), 0, 3);
            ib::put(body, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));
            front = ib::tag_bytes(3, 0, body);
            what << " damaged";
            break;
        }
        case 4: {   // filler text behind the frames
            Bytes body = ib::frame("TIT2", latin1("a"), 0, 3);
            ib::put(body, wc::mb::text("MP3ext V3.3.19(unicode) MP3ext V3.3.19(unicode) "));
            front = ib::tag_bytes(3, 0, body);
            what << " filler";
            break;
        }
        case 5: {   // the tag-wide unsynchronisation flag (v2.3; the frames hold no 0xFF), an extended header
            const auto padding = kPaddings[pick(5)];
            const Bytes extended = pick(2) ? Bytes{} : ib::b({0, 0, 0, 6, 0, 0, 0, 0, 0, 0});
            const Bytes frames = random_frames(rng, 3, what);
            front = ib::tag_bytes(3, pick(2) ? 0x80 : 0x40, wc::mb::cat({extended, frames}), padding);
            what << " flags";
            break;
        }
        default: {
            const int version = pick(2) ? 3 : 4;
            const auto padding = kPaddings[pick(5)];
            front = ib::tag_bytes(version, 0, random_frames(rng, version, what), padding);
            what << " v2." << version;
            if (pick(6) == 0) {   // a second ID3v2 tag behind the first
                front = wc::mb::cat({front, wc::id3v2_tag(200, "Second", "Tag", 3)});
                what << " second-id3v2";
            }
        }
    }
    Bytes middle = pick(4) == 0 ? wc::mb::junk(50, 3) : Bytes{};
    if (!middle.empty()) what << " junk";
    Bytes back;
    if (pick(3) == 0) {
        back = wc::mb::cat({back, wc::ape_tag("Title", "Ape title")});
        what << " ape";
    }
    if (pick(5) == 0) {
        back = wc::mb::cat({back, wc::mb::text("LYRICSBEGIN"), wc::mb::text("LYR00005Hello"), wc::mb::text("000024LYRICS200")});
        what << " lyrics3";
    }
    switch (pick(4)) {
        case 0: break;
        case 1:
            back = wc::mb::cat({back, wc::tag_plus("Title continuation", "", "Album continuation"), wc::id3v1_tag(std::string(30, 'T'), "Old artist", static_cast<uint8_t>(pick(3)))});
            what << " tag+id3v1";
            break;
        default: {
            Bytes v1 = wc::id3v1_tag("Old title", "Old artist", static_cast<uint8_t>(pick(3)));
            if (pick(3) == 0)
                for (size_t i = 97; i < 127; ++i) v1[i] = std::byte{'c'};   // a comment of 30 bytes: a track cuts it
            back = wc::mb::cat({back, v1});
            what << " id3v1";
        }
    }
    return {wc::mb::cat({front, middle, wc::audio_10000(), back}), what.str()};
}

const std::vector<std::string> kMpegValues = {
    "", "v", "New title", "1/2", "7", "300", "12/", "/5", "1/2/3", "2001-02-03", "1999", "May 2020", "Rock", "rock", "Unknown genre", "\xc3\x9cn\xc3\xaf" "c\xc3\xb8" "d\xc3\xa9",
    "\xe2\x9c\x93", "\xf0\x9f\x98\x80", " spaced ", std::string(30, 'q'), std::string(31, 'r'), std::string(40, 's'), "a\xc3\xa9", std::string(30, 'q'), std::string(35, 'u'),
    "2001-02-03", "1987-12",
};

// The fields of the MPEG sets: the ID3v1 slots and the date more often; Rating and ReplayGain (refused by ID3v2) now and then.
const std::vector<Field> kMpegFields = {Field::Title,     Field::Title,  Field::Title,  Field::Artist,     Field::Artist, Field::Album,           Field::Album,          Field::Year,
                                        Field::Date,      Field::Date,   Field::Date,   Field::Track,      Field::Track,  Field::TrackTotal,      Field::Disc,           Field::DiscTotal,
                                        Field::Comment,   Field::Comment, Field::Lyrics, Field::Genre,     Field::Genre,  Field::Encoder,         Field::Composer,       Field::AlbumArtist,
                                        Field::Copyright, Field::Bpm,    Field::Isrc,   Field::Compilation, Field::Rating, Field::ReplayGainTrack, Field::ReplayGainAlbum};

EditSet random_mpeg_edits(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    EditSet e;
    const unsigned n = pick(10) == 0 ? 0 : 1 + pick(5);
    for (unsigned i = 0; i < n; ++i) {
        Field f = kMpegFields[pick(static_cast<unsigned>(kMpegFields.size()))];
        if ((f == Field::Rating || f == Field::ReplayGainTrack || f == Field::ReplayGainAlbum) && pick(4) != 0) f = Field::Title;   // refused: now and then
        if (pick(60) == 0) f = Field::None;
        if (pick(4) == 0) {
            e.remove(f);
            what << " remove " << field_name(f) << ";";
        } else {
            std::string v = kMpegValues[pick(static_cast<unsigned>(kMpegValues.size()))];
            if (pick(40) == 0) v = std::string(20001, 'x');
            e.set(f, v);
            what << " set " << field_name(f) << " '" << (v.size() > 40 ? v.substr(0, 10) + "..." : v) << "';";
        }
    }
    return e;
}

ConfigValues random_mpeg_config(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    ConfigValues c = same_on_every_platform();
    static const int32_t kStrategies[] = {AG4_WRITE_AUTO, AG4_WRITE_ALWAYS_REBUILD, AG4_WRITE_IN_PLACE_ONLY};
    c.assign_int(AG4_OPT_WRITE, kStrategies[pick(3)]);
    static const int32_t kPolicies[] = {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE};
    c.assign_int(AG4_OPT_SECONDARY_TAGS, kPolicies[pick(3)]);
    c.assign_int(AG4_OPT_ID3V2_VERSION, pick(2) ? 3 : 4);
    static const int32_t kEncodings[] = {AG4_ID3V2_LATIN1, AG4_ID3V2_UTF16, AG4_ID3V2_UTF16BE, AG4_ID3V2_UTF8};
    c.assign_int(AG4_OPT_ID3V2_ENCODING, kEncodings[pick(4)]);
    try {
        ConfigValues t = c;
        t.validate();
    } catch (const Failure&) {   // UTF-8 and UTF-16BE need version 4
        c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16);
    }
    static const int32_t kFallbacks[] = {AG4_TEXT_FALLBACK_WINDOWS1252, AG4_TEXT_FALLBACK_LATIN1, AG4_TEXT_FALLBACK_UTF8_STRICT};
    c.assign_int(AG4_OPT_TEXT_FALLBACK, kFallbacks[pick(3)]);
    static const int64_t kPaddings[] = {0, 4, 1000, 4096};
    const int64_t padding = kPaddings[pick(4)];
    if (pick(4) == 0) {   // MaxPadding low: an in-place write leaves too much padding
        c.assign_int(AG4_OPT_PADDING_ID3V2, std::min<int64_t>(padding, 100));
        for (const int32_t id : {AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(id, 0);
        c.assign_int(AG4_OPT_MAX_PADDING, 100);
    } else {
        c.assign_int(AG4_OPT_PADDING_ID3V2, padding);
    }
    c.validate();
    const auto lowered = [&](int32_t option, int64_t value) {
        ConfigValues t = c;
        try {
            t.assign_int(option, value);
            t.validate();
            c = t;
        } catch (const Failure&) {
        }
    };
    if (pick(8) == 0) lowered(AG4_OPT_MAX_TAGS_PER_FILE, 1 + pick(3));   // check B: the tags at the end are counted
    if (pick(8) == 0) lowered(AG4_OPT_MAX_TAG_SIZE, 60 + pick(100));
    what << " strategy " << c.get_int(AG4_OPT_WRITE) << " policy " << c.get_int(AG4_OPT_SECONDARY_TAGS) << " version " << c.get_int(AG4_OPT_ID3V2_VERSION) << " encoding "
         << c.get_int(AG4_OPT_ID3V2_ENCODING) << " fallback " << c.get_int(AG4_OPT_TEXT_FALLBACK) << " PaddingId3v2 " << c.get_int(AG4_OPT_PADDING_ID3V2) << " MaxPadding "
         << c.get_int(AG4_OPT_MAX_PADDING) << " MaxTagsPerFile " << c.get_int(AG4_OPT_MAX_TAGS_PER_FILE) << " MaxTagSize " << c.get_int(AG4_OPT_MAX_TAG_SIZE);
    return c;
}

// What the MPEG sets reached, beyond the common tally.
struct MpegTally {
    int removed_id3v1 = 0, synced_id3v1 = 0, stale_continuation = 0, lyrics3_warning = 0, not_changed = 0, cannot_be_read = 0, new_tag = 0, empty_tag_left_out = 0, emptied_tag = 0,
        dropped_frames = 0, date_wins = 0, tyer_cut = 0, check_b = 0, in_place_only = 0;
    std::map<std::string, int> refusals;   // by the first words of the message
    void count(const Outcome& o) {
        if (!o.plan) {
            ++refusals[o.message.substr(0, 24)];
            check_b += o.message.find("would not read back") != std::string::npos || o.message.find("has more than") != std::string::npos ? 1 : 0;
            in_place_only += o.message.find("in place") != std::string::npos ? 1 : 0;
            return;
        }
        const auto has = [](const std::vector<std::string>& v, const char* s) { return std::any_of(v.begin(), v.end(), [&](const std::string& x) { return x.find(s) != std::string::npos; }); };
        for (const Step& s : o.plan->steps) {
            removed_id3v1 += s.kind == StepKind::Removed && s.reason == "SecondaryTagPolicy::Remove" ? 1 : 0;
            synced_id3v1 += s.kind == StepKind::Emit && s.bytes.size() == 128 && s.source.length == 128 ? 1 : 0;
            if (s.kind == StepKind::Emit && s.source.length == 0 && s.source.offset == 0) {
                ++new_tag;
            } else if (s.kind == StepKind::Emit && s.source.offset == 0 && s.bytes.size() > 10 && s.bytes[0] == std::byte{'I'} && s.bytes[10] == std::byte{0}) {
                ++emptied_tag;
            }
        }
        empty_tag_left_out += has(o.plan->infos, "the new ID3v2 tag holds no frame: it was not written") ? 1 : 0;
        stale_continuation += has(o.plan->infos, "TAG+") ? 1 : 0;
        lyrics3_warning += has(o.plan->warnings, "Lyrics3") ? 1 : 0;
        not_changed += has(o.plan->infos, "was not changed") ? 1 : 0;
        cannot_be_read += has(o.plan->infos, "cannot be read") ? 1 : 0;
        dropped_frames += has(o.plan->warnings, "was dropped") ? 1 : 0;
        date_wins += has(o.plan->warnings, "Date is written") ? 1 : 0;
        tyer_cut += has(o.plan->warnings, "ID3v2.3 holds a date as year") ? 1 : 0;
    }
};

}  // namespace

TEST_CASE("set-field vectors: MPEG, plan_mpeg_save gives the recorded outcomes (4000 cases, fixed seed)", "[set-field][vectors][mpeg]") {
    constexpr unsigned kSeed = 20261115;
    std::mt19937 rng(kSeed);
    Tally tally;
    testsupport::PlanVectors vectors("mpeg");
    REQUIRE(vectors.size() == 4000);
    MpegTally mpeg;
    Rules rules;
    for (int run_no = 0; run_no < 4000; ++run_no) {
        const Mp3Case file = random_mp3(rng);
        std::ostringstream what;
        what << "seed " << kSeed << " run " << run_no << ":" << file.what << " |";
        const EditSet edits = random_mpeg_edits(rng, what);
        what << " |";
        const ConfigValues config = random_mpeg_config(rng, what);
        INFO(what.str());
        const wc::Mp3 f(file.bytes);
        const MemorySource src = f.source();
        FileModel model = f.model();
        if (rng() % 12 == 0 && !model.tags.empty()) {   // a tag the reader could not read: its layout node stays, the TagInstance goes
            const size_t gone = rng() % model.tags.size();
            what << " without the tag at " << model.tags[gone].range.offset;
            UNSCOPED_INFO("without the tag at " << model.tags[gone].range.offset);
            model.tags.erase(model.tags.begin() + static_cast<std::ptrdiff_t>(gone));
        }
        const Outcome now = run([&] { return plan_mpeg_save(model, src, edits, config); });
        const std::string got = vectors.line(what.str(), file.bytes, now);
        CHECK(got == vectors.recorded(static_cast<size_t>(run_no)));
        tally.count(now, edits);
        mpeg.count(now);
        // of two ID3v2 tags a list writes the one the field is read from (W5), the empty option the first
        if (std::count_if(model.tags.begin(), model.tags.end(), [](const TagInstance& t) { return is_id3v2(t.type); }) < 2) rules.compare(now, model, src, file.bytes, edits, config, "Mp3.Write", "Id3v2:create", ", Id3v1");
        rules.compare_defaults<wc::Mp3>(now, model, src, file.bytes, edits, config);
    }
    INFO("the defaults by the rules: " << rules.default_same << " same, " << rules.default_other << " otherwise laid out, " << rules.default_refused << " refused");
    CHECK(rules.default_same > 800);
    CHECK(rules.default_refused < 200);
    std::ostringstream counts;
    counts << "runs " << tally.runs << " refused " << tally.refused << " in place " << tally.in_place << " rebuilt " << tally.rebuilt << " copied " << tally.copied
           << " damaged " << tally.damaged << " with infos " << tally.with_infos << " empty sets " << tally.empty_sets << " removed ID3v1 " << mpeg.removed_id3v1
           << " synced ID3v1 " << mpeg.synced_id3v1 << " TAG+ " << mpeg.stale_continuation << " Lyrics3 warning " << mpeg.lyrics3_warning << " not changed "
           << mpeg.not_changed << " cannot be read " << mpeg.cannot_be_read << " new tag " << mpeg.new_tag << " new empty tag left out " << mpeg.empty_tag_left_out << " emptied tag "
           << mpeg.emptied_tag << " frames dropped " << mpeg.dropped_frames << " Date wins " << mpeg.date_wins << " TYER cut " << mpeg.tyer_cut << " check B "
           << mpeg.check_b << " InPlaceOnly " << mpeg.in_place_only << " statuses:";
    for (const auto& [status, n] : tally.statuses) counts << " " << status << "x" << n;
    counts << " refusals:";
    for (const auto& [message, n] : mpeg.refusals) counts << " [" << message << "] x" << n;
    INFO(counts.str());
    WARN(counts.str());
    // the random sets reach every branch of the field path
    CHECK(tally.refused > 100);
    CHECK(tally.in_place > 300);
    CHECK(tally.rebuilt > 300);
    CHECK(tally.copied > 100);
    CHECK(tally.damaged > 50);
    CHECK(mpeg.removed_id3v1 > 100);
    CHECK(mpeg.synced_id3v1 > 100);
    CHECK(mpeg.stale_continuation > 10);
    CHECK(mpeg.lyrics3_warning > 10);
    CHECK(mpeg.not_changed > 100);
    CHECK(mpeg.new_tag > 100);
    CHECK(mpeg.empty_tag_left_out > 10);
    CHECK(mpeg.emptied_tag > 5);
    CHECK(mpeg.dropped_frames > 50);
    CHECK(mpeg.date_wins > 10);
    CHECK(mpeg.tyer_cut > 10);
    CHECK(mpeg.check_b > 5);
    CHECK(mpeg.in_place_only > 50);
    CHECK(mpeg.cannot_be_read > 10);
    CHECK(mpeg.refusals["the ID3v2 tag at the sta"] > 10);
    INFO("by the rules " << rules.same << " same, " << rules.other << " refused");
    CHECK(rules.same > 1000);
    CHECK(rules.other < 100);
    CHECK(tally.statuses.size() >= 4);
}

// A new ID3v2 tag without a frame is not counted by check B (fuzz_write, empty_new_id3v2_tag_count_at_the_default_limit.bin): an MP3 without an ID3v2 tag and
// with 32 tags behind the audio, Title removed, Auto, SyncExisting.  The old field path wrote the frame-less tag, counted 33 tags and refused ("the file has
// more than 32 tags"); plan_mpeg_save writes no tag, so 32 stay and the set is planned (listed difference, owner, after 6b).
TEST_CASE("set-field vectors: MPEG, a new tag without a frame is not counted by check B at the default MaxTagsPerFile", "[set-field][vectors][mpeg]") {
    std::ifstream in(std::string(AG4_TEST_DATA_DIR) + "/fuzz/fuzz_write/empty_new_id3v2_tag_count_at_the_default_limit.bin", std::ios::binary);
    REQUIRE(in);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(raw.size() > 8);
    Bytes bytes;
    for (size_t i = 8; i < raw.size(); ++i) bytes.push_back(static_cast<std::byte>(raw[i]));   // the eight control bytes of fuzz_write aside
    const wc::Mp3 f(bytes);
    const MemorySource src = f.source();
    REQUIRE(f.model().tags.size() == 32);
    EditSet edits;
    edits.remove(Field::Title);
    ConfigValues config;
    config.assign_int(AG4_OPT_PADDING_ID3V2, 4080);
    config.validate();
    REQUIRE(config.get_int(AG4_OPT_MAX_TAGS_PER_FILE) == 32);
    const Outcome now = run([&] { return plan_mpeg_save(f.model(), src, edits, config); });
    REQUIRE(now.plan);
    CHECK(now.plan->infos.front() == "the new ID3v2 tag holds no frame: it was not written");
    CHECK(testsupport::fingerprint(now) == "49adf4b0c40c6db2");
}

// ---- WAV (6c): RIFF, RIFX, RF64, BW64

namespace {

namespace rb = testsupport::riffb;

Bytes zbytes(const std::string& s) { return wc::mb::cat({wc::mb::text(s), ib::b({0})}); }
rb::Chunk zchunk(const std::string& id, const std::string& v) { return rb::Chunk{id, zbytes(v), {}}; }

// An INFO list drawn from a pool that reaches the rules of the field path: the eight IDs of the map, ICRD with a date and with a text, a second subchunk of an
// ID, an unknown ID, non-ASCII bytes, an empty value.
rb::Chunk random_info(std::mt19937& rng, bool big, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    std::vector<rb::Chunk> subs;
    for (unsigned i = 0, n = pick(6); i < n; ++i) {
        switch (pick(14)) {
            case 12: subs.push_back(rb::Chunk{"IART", wc::mb::cat({ib::b({0xD0, 0x96, 0xE2, 0x82, 0xAC}), ib::b({0})}), {}}); break;   // UTF-8 (CSET 65001), or bytes of 1252
            case 13: subs.push_back(rb::Chunk{"ICMT", wc::mb::cat({wc::mb::text("price "), ib::b({0x80}), ib::b({0})}), {}}); break;   // the Euro sign of 1252
            case 0: subs.push_back(zchunk("INAM", "Old title")); break;
            case 1: subs.push_back(zchunk("IART", "Old artist")); break;
            case 2: subs.push_back(zchunk("IPRD", "Old album")); break;
            case 3: subs.push_back(zchunk("ICRD", "1999-05-03")); break;
            case 4: subs.push_back(zchunk("ICRD", "May 1999")); break;
            case 5: subs.push_back(zchunk("IGNR", "Rock")); break;
            case 6: subs.push_back(zchunk("ICMT", "Old comment")); break;
            case 7: subs.push_back(zchunk("ICOP", "(c) old")); break;
            case 8: subs.push_back(zchunk("ISFT", "Old encoder")); break;
            case 9: subs.push_back(zchunk("IXYZ", "unknown")); break;
            case 10: subs.push_back(rb::Chunk{"INAM", wc::mb::cat({ib::b({0xC4, 'r', 'g', 0x80}), ib::b({0})}), {}}); break;   // bytes above 0x7F
            default: subs.push_back(zchunk("IART", "")); break;
        }
    }
    what << " info(" << subs.size() << ")";
    return rb::list("INFO", subs, big);
}

struct WavCase {
    Bytes bytes;
    std::string what;
};

WavCase random_wav(std::mt19937& rng) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    std::ostringstream what;
    rb::Form form = rb::Form::Riff;
    switch (pick(10)) {
        case 0: form = rb::Form::Rifx; what << " RIFX"; break;
        case 1: form = rb::Form::Rf64; what << " RF64"; break;
        case 2: form = rb::Form::Bw64; what << " BW64"; break;
        default: what << " RIFF"; break;
    }
    const bool big = form == rb::Form::Rifx;
    const bool sixty_four = form == rb::Form::Rf64 || form == rb::Form::Bw64;
    const bool no_ds64 = sixty_four && pick(6) == 0;
    std::vector<rb::Chunk> chunks;
    if (form == rb::Form::Riff && pick(6) == 0) {
        chunks.push_back(rb::Chunk{"JUNK", Bytes(28), {}});   // the RF64 placeholder
        what << " placeholder";
    }
    chunks.push_back(rb::fmt_pcm(2, 44100, 16, 1, big));
    if (pick(3) == 0) {
        static const uint16_t kPages[] = {1252, 28591, 65001, 1251};   // 1251: no encoding in the library
        const uint16_t page = kPages[pick(4)];
        chunks.push_back(rb::cset(page));
        what << " CSET(" << page << ")";
    }
    if (pick(8) == 0) {
        rb::BextSpec bext;
        bext.description = "bext";
        chunks.push_back(rb::bext(bext));
        what << " bext";
    }
    static const size_t kJunk[] = {0, 2, 6, 8, 20, 100, 300, 5000};
    const auto room = [&] {
        switch (pick(5)) {
            case 0: {
                const size_t n = kJunk[pick(8)];
                chunks.push_back(rb::Chunk{"JUNK", Bytes(n), {}});
                what << " JUNK(" << n << ")";
                break;
            }
            case 1: {
                const size_t n = kJunk[pick(8)];
                chunks.push_back(rb::Chunk{"PAD ", Bytes(n), {}});
                what << " PAD(" << n << ")";
                break;
            }
            default: break;
        }
    };
    const auto id3_chunk = [&] {
        switch (pick(14)) {
            case 0: chunks.push_back(rb::Chunk{"id3 ", wc::mb::text("garbage, no tag"), {}}); what << " id3(unreadable)"; break;
            case 1: {   // damaged: a frame larger than the tag
                Bytes body = ib::frame("TIT2", latin1("a"), 0, 3);
                ib::put(body, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));
                chunks.push_back(rb::id3(ib::tag_bytes(3, 0, body), pick(2) == 0));
                what << " id3(damaged)";
                break;
            }
            case 2: {   // bytes behind the tag inside the chunk (E4)
                Bytes tag = wc::id3v2_tag(200, "Chunk title", "Chunk artist", 3);
                ib::put(tag, wc::mb::text(pick(2) ? "trailing bytes" : std::string(10, '\0')));
                chunks.push_back(rb::id3(tag));
                what << " id3(+bytes)";
                break;
            }
            default: {
                const int version = pick(2) ? 3 : 4;
                static const size_t kPad[] = {0, 10, 100, 1000};
                Bytes frames = random_frames(rng, version, what);
                if (pick(4) == 0) {   // a number no ID3v2 tag takes when it moves (F2)
                    ib::put(frames, ib::frame("TRCK", latin1("1/2/3"), 0, version));
                    what << " TRCK(1/2/3)";
                }
                if (pick(3) == 0) {   // two frames of one field (G2)
                    ib::put(frames, ib::frame("TIT2", latin1("Title one"), 0, version));
                    ib::put(frames, ib::frame("TIT2", latin1("Title two"), 0, version));
                    what << " TIT2x2";
                }
                const bool upper = pick(3) == 0;
                chunks.push_back(rb::id3(ib::tag_bytes(version, 0, frames, kPad[pick(4)]), upper));
                what << " id3(v2." << version << ")";
            }
        }
    };
    const unsigned infos = pick(10) < 6 ? 1 : pick(5) == 0 ? 2 : 0;
    const bool id3_first = pick(3) == 0;
    const unsigned id3s = pick(10) < 4 ? 1 : pick(8) == 0 ? 2 : 0;
    if (id3_first)
        for (unsigned i = 0; i < id3s; ++i) {
            id3_chunk();
            room();
        }
    for (unsigned i = 0; i < infos; ++i) {
        if (pick(15) == 0) {   // damaged: a subchunk that runs past the list
            rb::Chunk bad{"LIST", wc::mb::cat({wc::mb::text("INFO"), wc::mb::text("INAM"), ib::b({100, 0, 0, 0}), wc::mb::text("ab")}), {}};
            chunks.push_back(bad);
            what << " info(damaged)";
        } else {
            chunks.push_back(random_info(rng, big, what));
        }
        room();
    }
    if (!id3_first)
        for (unsigned i = 0; i < id3s; ++i) {
            id3_chunk();
            room();
        }
    Bytes pcm(400);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<std::byte>(i * 7 + 3);
    chunks.push_back(rb::Chunk{"data", pcm, {}});
    if (pick(5) == 0) {
        chunks.push_back(rb::Chunk{"LIST", wc::mb::cat({wc::mb::text("adtl"), wc::mb::text("labl"), ib::b({5, 0, 0, 0}), wc::mb::text("cue1"), ib::b({0, 0})}), {}});
        what << " adtl";
    }
    if (pick(5) == 0) {
        chunks.push_back(rb::Chunk{"odd ", wc::mb::text("abc"), {}});   // an odd last chunk
        what << " odd";
    }
    Bytes body;
    if (sixty_four && !no_ds64) {
        std::vector<rb::Chunk> probe = chunks;
        probe.insert(probe.begin(), rb::ds64(0, pcm.size(), 100));
        const Bytes sized = rb::file(form, probe);
        chunks.insert(chunks.begin(), rb::ds64(sized.size() - 8, pcm.size(), 100));
        body = rb::file(form, chunks, pick(3) == 0 ? std::optional<uint32_t>(static_cast<uint32_t>(sized.size() - 8)) : std::nullopt);
    } else if (no_ds64) {
        const Bytes sized = rb::file(form, chunks);
        body = rb::file(form, chunks, static_cast<uint32_t>(sized.size() - 8));
        what << " no-ds64";
    } else {
        body = rb::file(form, chunks);
    }
    Bytes front, back;
    switch (pick(12)) {
        case 0: {
            const int version = pick(2) ? 3 : 4;
            front = wc::id3v2_tag(pick(2) ? 1024 : 40, "V2 title", "V2 artist", version);
            what << " front";
            break;
        }
        case 3:
            front = ib::tag_bytes(3, 0, wc::mb::cat({ib::frame("TIT2", latin1("Front one"), 0, 3), ib::frame("TIT2", latin1("Front two"), 0, 3)}), 200);
            what << " front(TIT2x2)";
            break;
        case 1:
            front = wc::mb::cat({wc::id3v2_tag(300, "V2 title", "", 3), wc::id3v2_tag(200, "Second", "Tag", 4)});
            what << " front x2";
            break;
        case 2: {
            Bytes b = ib::frame("TIT2", latin1("a"), 0, 3);
            ib::put(b, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));
            front = ib::tag_bytes(3, 0, b);
            what << " front(damaged)";
            break;
        }
        default: break;
    }
    if (pick(5) == 0) {
        back = wc::mb::cat({back, wc::ape_tag("Title", "Ape title")});
        what << " ape";
    }
    if (pick(6) == 0) {
        back = wc::mb::cat({back, wc::mb::text("LYRICSBEGIN"), wc::mb::text("LYR00005Hello"), wc::mb::text("000024LYRICS200")});
        what << " lyrics3";
    }
    switch (pick(4)) {
        case 0:
            back = wc::mb::cat({back, wc::id3v1_tag("Old v1 title", "Old v1 artist", static_cast<uint8_t>(pick(3)))});
            what << " id3v1";
            break;
        case 1:
            if (pick(3) == 0) {
                back = wc::mb::cat({back, wc::tag_plus("Title continuation", "", ""), wc::id3v1_tag(std::string(30, 'T'), "Old artist")});
                what << " tag+id3v1";
            }
            break;
        default: break;
    }
    return {wc::mb::cat({front, body, back}), what.str()};
}

const std::vector<std::string> kWavValues = {
    "", "", "", "v", "New title", "1/2", "7", "12/", "/5", "1/2/3", "2001-02-03", "1999", "2001", "May 2020", "Rock", "\xc3\x9cn\xc3\xaf" "c\xc3\xb8" "d\xc3\xa9",
    "\xe2\x82\xac uro", "\xe2\x9c\x93", "\xd0\x96", " spaced ", "a\nb", std::string(40, 's'), "Old title", "Old artist",
};

// The fields of the WAV sets: the eight INFO fields more often, then the fields only an ID3v2 tag holds (they move the primary into an id3 chunk).
const std::vector<Field> kWavFields = {Field::Title,   Field::Title,   Field::Artist,  Field::Album,  Field::Year,       Field::Year,   Field::Date,   Field::Date,
                                       Field::Genre,   Field::Comment, Field::Comment, Field::Copyright, Field::Encoder, Field::Track,  Field::TrackTotal, Field::Disc,
                                       Field::DiscTotal, Field::Lyrics, Field::Composer, Field::AlbumArtist, Field::Bpm,   Field::Isrc,   Field::Compilation, Field::Rating,
                                       Field::ReplayGainTrack};

EditSet random_wav_edits(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    EditSet e;
    const unsigned n = pick(10) == 0 ? 0 : 1 + pick(5);
    for (unsigned i = 0; i < n; ++i) {
        Field f = kWavFields[pick(static_cast<unsigned>(kWavFields.size()))];
        if ((f == Field::Rating || f == Field::ReplayGainTrack) && pick(4) != 0) f = Field::Title;   // refused: now and then
        if (pick(80) == 0) f = Field::None;
        if (pick(3) == 0) {
            e.remove(f);
            what << " remove " << field_name(f) << ";";
        } else {
            std::string v = kWavValues[pick(static_cast<unsigned>(kWavValues.size()))];
            if (pick(50) == 0) v = std::string(9000, 'x');
            e.set(f, v);
            what << " set " << field_name(f) << " '" << (v.size() > 40 ? v.substr(0, 10) + "..." : v) << "';";
        }
    }
    return e;
}

ConfigValues random_wav_config(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    ConfigValues c = same_on_every_platform();
    static const int32_t kStrategies[] = {AG4_WRITE_AUTO, AG4_WRITE_ALWAYS_REBUILD, AG4_WRITE_IN_PLACE_ONLY};
    c.assign_int(AG4_OPT_WRITE, kStrategies[pick(3)]);
    static const int32_t kPolicies[] = {AG4_SECONDARY_SYNC_EXISTING, AG4_SECONDARY_LEAVE, AG4_SECONDARY_REMOVE};
    c.assign_int(AG4_OPT_SECONDARY_TAGS, kPolicies[pick(3)]);
    c.assign_int(AG4_OPT_ID3V2_VERSION, pick(2) ? 3 : 4);
    static const int32_t kEncodings[] = {AG4_ID3V2_LATIN1, AG4_ID3V2_UTF16, AG4_ID3V2_UTF16BE, AG4_ID3V2_UTF8};
    c.assign_int(AG4_OPT_ID3V2_ENCODING, kEncodings[pick(4)]);
    try {
        ConfigValues t = c;
        t.validate();
    } catch (const Failure&) {   // UTF-8 and UTF-16BE need version 4
        c.assign_int(AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF16);
    }
    static const int32_t kFallbacks[] = {AG4_TEXT_FALLBACK_WINDOWS1252, AG4_TEXT_FALLBACK_LATIN1, AG4_TEXT_FALLBACK_UTF8_STRICT};
    c.assign_int(AG4_OPT_TEXT_FALLBACK, kFallbacks[pick(3)]);
    static const int64_t kPaddings[] = {0, 4, 100, 4096};
    const int64_t riff = kPaddings[pick(4)], id3 = kPaddings[pick(4)];
    if (pick(4) == 0) {   // MaxPadding low: an in-place layout leaves too much room
        for (const int32_t id : {AG4_OPT_PADDING_ID3V2, AG4_OPT_PADDING_MP4, AG4_OPT_PADDING_FLAC, AG4_OPT_PADDING_ASF, AG4_OPT_PADDING_OPUS_TAGS, AG4_OPT_PADDING_RIFF}) c.assign_int(id, 0);
        c.assign_int(AG4_OPT_PADDING_RIFF, std::min<int64_t>(riff, 50));
        c.assign_int(AG4_OPT_PADDING_ID3V2, std::min<int64_t>(id3, 50));
        c.assign_int(AG4_OPT_MAX_PADDING, 50);
    } else {
        c.assign_int(AG4_OPT_PADDING_RIFF, riff);
        c.assign_int(AG4_OPT_PADDING_ID3V2, id3);
    }
    c.validate();
    const auto lowered = [&](int32_t option, int64_t value) {
        ConfigValues t = c;
        try {
            t.assign_int(option, value);
            t.validate();
            c = t;
        } catch (const Failure&) {
        }
    };
    if (pick(8) == 0) lowered(AG4_OPT_MAX_TAGS_PER_FILE, 1 + pick(3));   // the field path has no check B: no effect on a set of field calls alone
    if (pick(8) == 0) lowered(AG4_OPT_MAX_ITEMS_PER_TAG, 1 + pick(3));
    if (pick(8) == 0) lowered(AG4_OPT_MAX_TAG_SIZE, 60 + pick(100));
    what << " strategy " << c.get_int(AG4_OPT_WRITE) << " policy " << c.get_int(AG4_OPT_SECONDARY_TAGS) << " version " << c.get_int(AG4_OPT_ID3V2_VERSION) << " encoding "
         << c.get_int(AG4_OPT_ID3V2_ENCODING) << " PaddingRiff " << c.get_int(AG4_OPT_PADDING_RIFF) << " PaddingId3v2 " << c.get_int(AG4_OPT_PADDING_ID3V2) << " MaxPadding "
         << c.get_int(AG4_OPT_MAX_PADDING) << " MaxTagsPerFile " << c.get_int(AG4_OPT_MAX_TAGS_PER_FILE) << " MaxItemsPerTag " << c.get_int(AG4_OPT_MAX_ITEMS_PER_TAG)
         << " MaxTagSize " << c.get_int(AG4_OPT_MAX_TAG_SIZE);
    return c;
}

// What the WAV sets reached.
struct WavTally {
    int front = 0, id3 = 0, info = 0, none = 0;   // the tags of the file of a set that was planned and writes
    int new_info = 0, new_id3 = 0, both_new = 0, info_copied = 0, p2_drop = 0, policy_drop = 0, synced_id3v1 = 0, removed_id3v1 = 0, lyrics3_warning = 0;
    int f2 = 0, e3 = 0, g2 = 0, e4 = 0, c4 = 0, cset = 0, skip = 0, nothing_to_remove = 0, form_copied = 0, not_changed = 0, cannot_be_read = 0, patched = 0;
    std::map<std::string, int> refusals;
    void count(const Outcome& o, const FileModel& model) {
        if (!o.plan) {
            std::string key = o.message.substr(0, 28);
            for (size_t i = 1; i < key.size(); ++i)   // a number in the message (a size) is no part of its kind
                if (key[i] >= '0' && key[i] <= '9' && (key[i - 1] == ' ' || key[i - 1] == '#')) key[i] = '#';
            ++refusals[key];
            return;
        }
        const auto has = [](const std::vector<std::string>& v, const char* s) { return std::any_of(v.begin(), v.end(), [&](const std::string& x) { return x.find(s) != std::string::npos; }); };
        bool emits = false, form_whole = false, info_insert = false, id3_insert = false;
        for (const Step& s : o.plan->steps) {
            emits = emits || s.kind != StepKind::Copy;
            if (s.kind == StepKind::Emit && s.source.length == 0 && s.bytes.size() >= 12 && std::memcmp(s.bytes.data(), "LIST", 4) == 0) info_insert = true;
            if (s.kind == StepKind::Emit && s.source.length == 0 && s.bytes.size() == 8 && std::memcmp(s.bytes.data(), "id3 ", 4) == 0) id3_insert = true;
            p2_drop += s.kind == StepKind::Removed && s.reason == "the INFO list lost its last subchunk" ? 1 : 0;
            if (s.kind == StepKind::Removed && s.reason == "SecondaryTagPolicy::Remove") (s.source.length == 128 || s.source.length == 355 ? removed_id3v1 : policy_drop) += 1;
            synced_id3v1 += s.kind == StepKind::Emit && s.bytes.size() == 128 && s.source.length == 128 ? 1 : 0;
        }
        for (const LayoutNode& n : model.layout.children)
            if (n.name == "RIFF" || n.name == "RIFX" || n.name == "RF64" || n.name == "BW64")
                for (const Step& s : o.plan->steps) form_whole = form_whole || (s.kind == StepKind::Copy && s.source.offset == n.range.offset && s.source.length == n.range.length);
        new_info += info_insert ? 1 : 0;
        new_id3 += id3_insert ? 1 : 0;
        both_new += info_insert && id3_insert ? 1 : 0;
        patched += o.plan->patches.empty() ? 0 : 1;
        if (emits) {
            const auto holds = [&](auto pred) { return std::any_of(model.tags.begin(), model.tags.end(), pred); };
            if (holds([](const TagInstance& t) { return (t.type == TagType::Id3v2_3 || t.type == TagType::Id3v2_4 || t.type == TagType::Id3v2_2) && t.position == TagPosition::Start; })) ++front;
            else if (holds([](const TagInstance& t) { return t.type == TagType::Id3v2InContainer; })) ++id3;
            else if (holds([](const TagInstance& t) { return t.type == TagType::RiffInfo; })) ++info;
            else ++none;
        }
        form_copied += form_whole && emits ? 0 : form_whole ? 1 : 0;
        f2 += has(o.plan->warnings, "it is left out") ? 1 : 0;
        e3 += has(o.plan->warnings, "still holds") ? 1 : 0;
        g2 += has(o.plan->warnings, "holds another frame") ? 1 : 0;
        e4 += has(o.plan->infos, "bytes behind its tag") ? 1 : 0;
        c4 += has(o.plan->infos, "a second") ? 1 : 0;
        cset += has(o.plan->warnings, "CSET chunk is not supported") ? 1 : 0;
        skip += has(o.plan->warnings, "cannot be written in its text encoding") ? 1 : 0;
        nothing_to_remove += has(o.plan->infos, "nothing to remove") ? 1 : 0;
        not_changed += has(o.plan->infos, "was not changed") ? 1 : 0;
        cannot_be_read += has(o.plan->infos, "cannot be read") ? 1 : 0;
        lyrics3_warning += has(o.plan->warnings, "Lyrics3") ? 1 : 0;
    }
};

}  // namespace

TEST_CASE("set-field vectors: WAV, plan_wav_save gives the recorded outcomes (4000 cases, fixed seed)", "[set-field][vectors][wav]") {
    constexpr unsigned kSeed = 20261116;
    std::mt19937 rng(kSeed);
    Tally tally;
    testsupport::PlanVectors vectors("wav");
    REQUIRE(vectors.size() == 4000);
    Rules rules;
    WavTally wav;
    for (int run_no = 0; run_no < 4000; ++run_no) {
        const WavCase file = random_wav(rng);
        std::ostringstream what;
        what << "seed " << kSeed << " run " << run_no << ":" << file.what << " |";
        const EditSet edits = random_wav_edits(rng, what);
        what << " |";
        const ConfigValues config = random_wav_config(rng, what);
        INFO(what.str());
        std::unique_ptr<wavwrite::Wav> opened;
        try {
            opened = std::make_unique<wavwrite::Wav>(file.bytes);
        } catch (const Failure&) {
            FAIL("the test file does not open");
        }
        const wavwrite::Wav& f = *opened;
        const MemorySource src = f.source();
        FileModel model = f.model();
        if (rng() % 12 == 0 && !model.tags.empty()) {   // a tag the reader could not read: its layout node stays, the TagInstance goes
            const size_t gone = rng() % model.tags.size();
            what << " without the tag at " << model.tags[gone].range.offset;
            UNSCOPED_INFO("without the tag at " << model.tags[gone].range.offset);
            model.tags.erase(model.tags.begin() + static_cast<std::ptrdiff_t>(gone));
        }
        const Outcome now = run([&] { return plan_wav_save(model, src, edits, config); });
        const std::string got = vectors.line(what.str(), file.bytes, now);
        CHECK(got == vectors.recorded(static_cast<size_t>(run_no)));
        tally.count(now, edits);
        wav.count(now, model);
        rules.compare_defaults<wavwrite::Wav>(now, model, src, file.bytes, edits, config);
    }
    INFO("the defaults by the rules: " << rules.default_same << " same, " << rules.default_other << " otherwise laid out, " << rules.default_refused << " refused");
    CHECK(rules.default_same > 800);
    CHECK(rules.default_refused < 200);
    std::ostringstream counts;
    counts << "runs " << tally.runs << " refused " << tally.refused << " in place " << tally.in_place << " rebuilt " << tally.rebuilt << " copied " << tally.copied
           << " damaged " << tally.damaged << " with infos " << tally.with_infos << " empty sets " << tally.empty_sets << " | written with: front " << wav.front << " id3 "
           << wav.id3 << " INFO " << wav.info << " none " << wav.none << " | new INFO " << wav.new_info << " new id3 " << wav.new_id3 << " both new " << wav.both_new
           << " P2 drop " << wav.p2_drop << " policy drop " << wav.policy_drop << " ID3v1 synced " << wav.synced_id3v1 << " removed " << wav.removed_id3v1
           << " Lyrics3 warning " << wav.lyrics3_warning << " F2 " << wav.f2 << " E3 " << wav.e3 << " G2 " << wav.g2 << " E4 " << wav.e4 << " C4 " << wav.c4 << " CSET "
           << wav.cset << " skip " << wav.skip << " nothing to remove " << wav.nothing_to_remove << " form copied " << wav.form_copied << " not changed " << wav.not_changed
           << " cannot be read " << wav.cannot_be_read << " patched " << wav.patched << " statuses:";
    for (const auto& [status, n] : tally.statuses) counts << " " << status << "x" << n;
    counts << " refusals:";
    for (const auto& [message, n] : wav.refusals) counts << " [" << message << "] x" << n;
    INFO(counts.str());
    WARN(counts.str());
    // the random sets reach every branch of the field path
    CHECK(tally.refused > 100);
    CHECK(tally.in_place > 200);
    CHECK(tally.rebuilt > 300);
    CHECK(tally.copied > 100);
    CHECK(wav.front > 50);
    CHECK(wav.id3 > 50);
    CHECK(wav.info > 50);
    CHECK(wav.none > 20);
    CHECK(wav.new_info > 20);
    CHECK(wav.new_id3 > 20);
    CHECK(wav.both_new > 5);
    CHECK(wav.p2_drop > 5);
    CHECK(wav.policy_drop > 50);
    CHECK(wav.synced_id3v1 > 50);
    CHECK(wav.removed_id3v1 > 50);
    CHECK(wav.lyrics3_warning > 5);
    CHECK(wav.f2 > 5);
    CHECK(wav.e3 > 20);
    CHECK(wav.g2 > 0);
    CHECK(wav.e4 > 5);
    CHECK(wav.c4 > 20);
    CHECK(wav.cset > 5);
    CHECK(wav.skip > 0);   // only a CSET leaves the INFO list with values it cannot hold
    CHECK(wav.nothing_to_remove > 20);
    CHECK(wav.form_copied > 20);
    CHECK(wav.not_changed > 50);
    CHECK(wav.cannot_be_read > 5);
    CHECK(wav.patched > 100);
    const auto refused = [&](const std::string& prefix) {
        int n = 0;
        for (const auto& [message, count] : wav.refusals) n += message.rfind(prefix, 0) == 0 ? count : 0;   // the keys are the first 28 characters
        return n;
    };
    CHECK(refused("the id3  chunk holds no read") + refused("the ID3  chunk holds no read") > 10);   // C2
    CHECK(refused("the ID3v2 tag in front of th") > 10);                                             // K1e
    CHECK(refused("the INFO list is damaged") > 10);
    CHECK(tally.statuses.size() >= 4);
}

// ---- AIFF and AIFF-C (6d)

namespace {

void put_be(Bytes& b, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
}

// A COMT whose declared comments the payload does not hold: `count` comments declared, one written (damaged for the reader), or a first comment whose text runs
// past the payload.
rb::Chunk bad_comt(bool past) {
    Bytes p;
    put_be(p, past ? 1 : 2, 2);
    put_be(p, 7, 4);
    put_be(p, 0, 2);
    put_be(p, past ? 40 : 1, 2);
    p.push_back(std::byte{'c'});
    p.push_back(std::byte{0});
    return rb::Chunk{"COMT", p, {}};
}

const std::vector<std::string> kAiffTexts = {"Old title", "Old artist", "x", "abc", "", "odd", "Old comment", "New title12"};

// An AIFF or AIFF-C file drawn from a pool that reaches the rules of the field path: runs of text chunks split by room, by other chunks and by further chunks,
// every text ID, empty and NUL-led ANNO, COMT with no, one and two comments, a damaged COMT, room of every size (JUNK and the filler), ID3 chunks readable,
// damaged, unreadable and with bytes behind the tag (ID3 and id3), two of them, text behind SSND, an odd last chunk with and without its pad byte, a long run,
// the tags in front of and behind the form.
struct AiffCase {
    Bytes bytes;
    std::string what;
    std::string fill{};   // a Title that fills the window of the first of two runs exactly (empty: none)
};

AiffCase random_aiff(std::mt19937& rng) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    std::ostringstream what;
    std::string fill;
    const bool aifc = pick(4) == 0;
    std::vector<rb::Chunk> chunks;
    if (aifc) {
        chunks.push_back(rb::fver());
        what << " AIFC";
    }
    chunks.push_back(aifc ? rb::comm_c(2, 100, 16, 44100, "NONE", "not compressed") : rb::comm(2, 100, 16, 44100));
    static const size_t kRoom[] = {0, 2, 4, 8, 12, 20, 100, 5000};
    const auto text_value = [&] { return kAiffTexts[pick(static_cast<unsigned>(kAiffTexts.size()))]; };
    const auto id3_chunk = [&] {
        const bool upper = pick(4) != 0;
        switch (pick(10)) {
            case 0: chunks.push_back(rb::Chunk{upper ? "ID3 " : "id3 ", wc::mb::text("garbage, no tag"), {}}); what << " ID3(unreadable)"; break;
            case 1: {   // damaged: a frame larger than the tag
                Bytes body = ib::frame("TIT2", latin1("a"), 0, 3);
                ib::put(body, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));
                chunks.push_back(rb::id3(ib::tag_bytes(3, 0, body), upper));
                what << " ID3(damaged)";
                break;
            }
            case 2: {   // bytes behind the tag inside the chunk (E4)
                Bytes tag = wc::id3v2_tag(200, "Chunk title", "Chunk artist", 3);
                ib::put(tag, wc::mb::text(pick(2) ? "trailing bytes" : std::string(10, '\0')));
                chunks.push_back(rb::id3(tag, upper));
                what << " ID3(+bytes)";
                break;
            }
            default: {
                const int version = pick(2) ? 3 : 4;
                static const size_t kPad[] = {0, 10, 100, 1000};
                Bytes frames = random_frames(rng, version, what);
                if (pick(4) == 0) {   // a number no ID3v2 tag takes when it moves (F2)
                    ib::put(frames, ib::frame("TRCK", latin1("1/2/3"), 0, version));
                    what << " TRCK(1/2/3)";
                }
                if (pick(3) == 0) {   // two frames of one field (G2)
                    ib::put(frames, ib::frame("TIT2", latin1("Title one"), 0, version));
                    ib::put(frames, ib::frame("TIT2", latin1("Title two"), 0, version));
                    what << " TIT2x2";
                }
                chunks.push_back(rb::id3(ib::tag_bytes(version, 0, frames, kPad[pick(4)]), upper));
                what << " ID3(v2." << version << ")";
            }
        }
    };
    const auto piece = [&] {
        switch (pick(20)) {
            case 0:
            case 1:
            case 2: {
                const std::string v = text_value();
                chunks.push_back(rb::text("NAME", v));
                what << " NAME(" << v << ")";
                break;
            }
            case 3:
            case 4: chunks.push_back(rb::text("AUTH", text_value())); what << " AUTH"; break;
            case 5: chunks.push_back(rb::text("(c) ", text_value())); what << " (c)"; break;
            case 6:
            case 7: {
                const std::string v = pick(8) == 0 ? std::string(5000, 'a') : text_value();
                chunks.push_back(rb::text("ANNO", v));
                what << " ANNO(" << v.size() << ")";
                break;
            }
            case 8: chunks.push_back(rb::Chunk{"ANNO", ib::b({0, 'h', 'i'}), {}}); what << " ANNO(NUL)"; break;
            case 9:
            case 10: {
                std::vector<rb::CommentSpec> comments;
                for (unsigned c = 0, n = pick(3); c < n; ++c) comments.push_back(rb::CommentSpec{7 + c, static_cast<uint16_t>(c), c == 0 ? "c" : "second"});
                chunks.push_back(rb::comt(comments));
                what << " COMT(" << comments.size() << ")";
                break;
            }
            case 11: {
                const bool past = pick(2) == 0;
                chunks.push_back(bad_comt(past));
                what << (past ? " COMT(past)" : " COMT(damaged)");
                break;
            }
            case 12:
            case 13:
            case 14: {
                const size_t n = kRoom[pick(8)];
                chunks.push_back(rb::Chunk{"JUNK", Bytes(n), {}});
                what << " JUNK(" << n << ")";
                break;
            }
            case 15: {
                const size_t n = kRoom[pick(8)];
                chunks.push_back(rb::Chunk{"    ", Bytes(n), {}});
                what << " filler(" << n << ")";
                break;
            }
            case 16: chunks.push_back(rb::Chunk{"APPL", wc::mb::text("abcdxy"), {}}); what << " APPL"; break;
            case 17:
            case 18: id3_chunk(); break;
            default: chunks.push_back(rb::Chunk{"MARK", ib::b({0, 0}), {}}); what << " MARK"; break;
        }
    };
    if (pick(5) == 0) {   // two runs with little room between them: a Title of 11 or 15 bytes fills the window of the first exactly (the join, 6d)
        const size_t room = pick(2) == 0 ? 0 : 4;
        fill = room == 0 ? "New title12" : std::string(15, 'f');
        chunks.push_back(rb::text("NAME", "abc"));
        chunks.push_back(rb::Chunk{"JUNK", Bytes(room), {}});
        chunks.push_back(rb::text(pick(2) == 0 ? "ANNO" : "AUTH", "x"));
        what << " NAME(abc) JUNK(" << room << ") text";
    }
    for (unsigned i = 0, n = pick(9); i < n; ++i) piece();
    chunks.push_back(rb::ssnd(rb::pcm_payload(100, 2, 16, true, true)));
    if (pick(5) == 0) {   // chunks behind SSND
        what << " | behind SSND:";
        for (unsigned i = 0, n = 1 + pick(3); i < n; ++i) piece();
    }
    const bool odd_last = pick(5) == 0;
    if (odd_last) {
        chunks.push_back(rb::Chunk{"APPL", wc::mb::text("odd"), {}});
        what << " odd";
    }
    Bytes body = rb::file(aifc ? rb::Form::Aifc : rb::Form::Aiff, chunks);
    if (odd_last && pick(2) == 0) {   // D1: the last chunk without its pad byte
        body.pop_back();
        const uint64_t size = body.size() - 8;
        for (int i = 0; i < 4; ++i) body[static_cast<size_t>(4 + i)] = static_cast<std::byte>((size >> (8 * (3 - i))) & 0xFF);
        what << "(no pad)";
    }
    Bytes front, back;
    switch (pick(10)) {
        case 0: {
            const int version = pick(2) ? 3 : 4;
            front = wc::id3v2_tag(pick(2) ? 1024 : 40, "V2 title", "V2 artist", version);
            what << " front";
            break;
        }
        case 1:
            front = wc::mb::cat({wc::id3v2_tag(300, "V2 title", "", 3), wc::id3v2_tag(200, "Second", "Tag", 4)});
            what << " front x2";
            break;
        case 2: {
            Bytes b = ib::frame("TIT2", latin1("a"), 0, 3);
            ib::put(b, ib::b({'T', 'I', 'T', '2', 0, 0, 1, 0, 0, 0, 0, 'a', 'b'}));
            front = ib::tag_bytes(3, 0, b);
            what << " front(damaged)";
            break;
        }
        default: break;
    }
    if (pick(6) == 0) {
        back = wc::mb::cat({back, wc::ape_tag("Title", "Ape title")});
        what << " ape";
    }
    if (pick(8) == 0) {
        back = wc::mb::cat({back, wc::mb::text("LYRICSBEGIN"), wc::mb::text("LYR00005Hello"), wc::mb::text("000024LYRICS200")});
        what << " lyrics3";
    }
    if (pick(4) == 0) {
        back = wc::mb::cat({back, wc::id3v1_tag("Old v1 title", "Old v1 artist", static_cast<uint8_t>(pick(3)))});
        what << " id3v1";
    }
    return {wc::mb::cat({front, body, back}), what.str(), fill};
}

const std::vector<std::string> kAiffValues = {
    "", "", "", "v", "New title", "New title12", "A much longer new title", "Old title", "Old artist", "c", "x", "2001-02-03", "1999", "1/2", "Rock",
    "\xc3\x9cn\xc3\xaf" "c\xc3\xb8" "d\xc3\xa9", "\xd0\x96", " spaced ", "a\nb", std::string(40, 's'), std::string(13, 'n'), "New title12", std::string(15, 'f'),
};

// The fields of the AIFF sets: the four text fields more often, then fields only an ID3v2 tag holds (they move the primary into an ID3 chunk).
const std::vector<Field> kAiffFields = {Field::Title,  Field::Title,   Field::Title,  Field::Artist,  Field::Artist, Field::Copyright, Field::Copyright, Field::Comment,
                                        Field::Comment, Field::Comment, Field::Album,  Field::Year,    Field::Date,   Field::Track,     Field::Genre,     Field::Lyrics,
                                        Field::Composer, Field::Rating, Field::ReplayGainTrack};

EditSet random_aiff_edits(std::mt19937& rng, std::ostream& what) {
    const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    EditSet e;
    const unsigned n = pick(10) == 0 ? 0 : 1 + pick(4);
    for (unsigned i = 0; i < n; ++i) {
        Field f = kAiffFields[pick(static_cast<unsigned>(kAiffFields.size()))];
        if ((f == Field::Rating || f == Field::ReplayGainTrack) && pick(4) != 0) f = Field::Title;   // refused: now and then
        if (pick(80) == 0) f = Field::None;
        if (pick(4) == 0) {
            e.remove(f);
            what << " remove " << field_name(f) << ";";
        } else {
            std::string v = kAiffValues[pick(static_cast<unsigned>(kAiffValues.size()))];
            if (pick(60) == 0) v = std::string(70000, 'c');   // above the 65,535 bytes of a COMT comment (C1)
            if (pick(60) == 0) v = std::string(9000, 'x');
            e.set(f, v);
            what << " set " << field_name(f) << " '" << (v.size() > 40 ? v.substr(0, 10) + "..." : v) << "';";
        }
    }
    return e;
}

// What the AIFF sets reached.
struct AiffTally {
    int front = 0, id3 = 0, text = 0, none = 0;   // the primary of a set that was planned and writes, by the tags of the file
    int new_run = 0, new_id3 = 0, further = 0, b2 = 0, lost_last = 0, policy_drop_id3 = 0, synced_id3v1 = 0, removed_id3v1 = 0, lyrics3_warning = 0;
    int f2 = 0, e3 = 0, g2 = 0, e4 = 0, a5 = 0, second_id3 = 0, nothing_to_remove = 0, form_copied = 0, not_changed = 0, patched = 0, comt_rewritten = 0;
    int joins_refused = 0, empty_junk = 0;   // an empty JUNK chunk, among them those that keep two runs apart (6d)
    std::map<std::string, int> refusals;
    void count(const Outcome& o, const FileModel& model) {
        if (!o.plan) {
            joins_refused += o.message.find("would join the text chunks") != std::string::npos ? 1 : 0;
            std::string key = o.message.substr(0, 28);
            for (size_t i = 1; i < key.size(); ++i)
                if (key[i] >= '0' && key[i] <= '9' && (key[i - 1] == ' ' || key[i - 1] == '#')) key[i] = '#';
            ++refusals[key];
            return;
        }
        const auto has = [](const std::vector<std::string>& v, const char* s) { return std::any_of(v.begin(), v.end(), [&](const std::string& x) { return x.find(s) != std::string::npos; }); };
        bool emits = false, form_whole = false;
        for (const Step& s : o.plan->steps) {
            emits = emits || s.kind != StepKind::Copy;
            if (s.kind == StepKind::Emit && s.source.length == 0 && s.bytes.size() >= 8 && std::memcmp(s.bytes.data(), "ID3 ", 4) == 0) ++new_id3;
            if (s.kind == StepKind::Emit && s.source.length == 0 && s.range == RangeKind::Tag && s.bytes.size() >= 8 &&
                (std::memcmp(s.bytes.data(), "NAME", 4) == 0 || std::memcmp(s.bytes.data(), "AUTH", 4) == 0 || std::memcmp(s.bytes.data(), "(c) ", 4) == 0 ||
                 std::memcmp(s.bytes.data(), "ANNO", 4) == 0))
                ++new_run;
            empty_junk += s.kind == StepKind::Emit && s.range == RangeKind::Padding && s.bytes.size() == 8 && std::memcmp(s.bytes.data(), "JUNK", 4) == 0 ? 1 : 0;
            further += s.kind == StepKind::Removed && s.reason == "a further text chunk" ? 1 : 0;
            lost_last += s.kind == StepKind::Removed && s.reason == "the run of text chunks lost its last chunk" ? 1 : 0;
            if (s.kind == StepKind::Removed && s.reason == "SecondaryTagPolicy::Remove") (s.source.length == 128 || s.source.length == 355 ? removed_id3v1 : b2) += 1;
            synced_id3v1 += s.kind == StepKind::Emit && s.bytes.size() == 128 && s.source.length == 128 ? 1 : 0;
            comt_rewritten += s.kind == StepKind::Emit && s.bytes.size() >= 8 && std::memcmp(s.bytes.data(), "COMT", 4) == 0 ? 1 : 0;
        }
        for (const LayoutNode& n : model.layout.children)
            if (n.name == "FORM")
                for (const Step& s : o.plan->steps) form_whole = form_whole || (s.kind == StepKind::Copy && s.source.offset == n.range.offset && s.source.length == n.range.length);
        patched += o.plan->patches.empty() ? 0 : 1;
        if (emits) {
            const auto holds = [&](auto pred) { return std::any_of(model.tags.begin(), model.tags.end(), pred); };
            if (holds([](const TagInstance& t) { return (t.type == TagType::Id3v2_3 || t.type == TagType::Id3v2_4 || t.type == TagType::Id3v2_2) && t.position == TagPosition::Start; })) ++front;
            else if (holds([](const TagInstance& t) { return t.type == TagType::Id3v2InContainer; })) ++id3;
            else if (holds([](const TagInstance& t) { return t.type == TagType::AiffText; })) ++text;
            else ++none;
        }
        form_copied += form_whole && emits ? 0 : form_whole ? 1 : 0;
        f2 += has(o.plan->warnings, "it is left out") ? 1 : 0;
        e3 += has(o.plan->warnings, "still holds") ? 1 : 0;
        g2 += has(o.plan->warnings, "holds another frame") ? 1 : 0;
        e4 += has(o.plan->infos, "bytes behind its tag") ? 1 : 0;
        a5 += has(o.plan->warnings, "keep their old") ? 1 : 0;
        second_id3 += has(o.plan->infos, "a second ID3 chunk") ? 1 : 0;
        nothing_to_remove += has(o.plan->infos, "nothing to remove") ? 1 : 0;
        not_changed += has(o.plan->infos, "was not changed") ? 1 : 0;
        lyrics3_warning += has(o.plan->warnings, "Lyrics3") ? 1 : 0;
    }
};

}  // namespace

TEST_CASE("set-field vectors: AIFF, plan_aiff_save gives the recorded outcomes (4000 cases, fixed seed)", "[set-field][vectors][aiff]") {
    constexpr unsigned kSeed = 20261117;
    std::mt19937 rng(kSeed);
    Tally tally;
    testsupport::PlanVectors vectors("aiff");
    REQUIRE(vectors.size() == 4000);
    Rules rules;
    AiffTally aiff;
    for (int run_no = 0; run_no < 4000; ++run_no) {
        const AiffCase file = random_aiff(rng);
        std::ostringstream what;
        what << "seed " << kSeed << " run " << run_no << ":" << file.what << " |";
        EditSet edits = random_aiff_edits(rng, what);
        if (!file.fill.empty() && rng() % 2 == 0) {   // the Title alone that fills the window exactly
            edits = EditSet{};
            edits.set(Field::Title, file.fill);
            what << " (replaced by: set Title '" << file.fill << "')";
        }
        what << " |";
        const ConfigValues config = random_wav_config(rng, what);
        INFO(what.str());
        std::unique_ptr<aiffwrite::Aiff> opened;
        try {
            opened = std::make_unique<aiffwrite::Aiff>(file.bytes);
        } catch (const Failure&) {
            FAIL("the test file does not open");
        }
        const aiffwrite::Aiff& f = *opened;
        const MemorySource src = f.source();
        FileModel model = f.model();
        if (rng() % 12 == 0 && !model.tags.empty()) {   // a tag the reader could not read: its layout node stays, the TagInstance goes
            const size_t gone = rng() % model.tags.size();
            what << " without the tag at " << model.tags[gone].range.offset;
            UNSCOPED_INFO("without the tag at " << model.tags[gone].range.offset);
            model.tags.erase(model.tags.begin() + static_cast<std::ptrdiff_t>(gone));
        }
        const Outcome now = run([&] { return plan_aiff_save(model, src, edits, config); });
        const std::string got = vectors.line(what.str(), file.bytes, now);
        CHECK(got == vectors.recorded(static_cast<size_t>(run_no)));
        tally.count(now, edits);
        aiff.count(now, model);
        rules.compare_defaults<aiffwrite::Aiff>(now, model, src, file.bytes, edits, config);
    }
    INFO("the defaults by the rules: " << rules.default_same << " same, " << rules.default_other << " otherwise laid out, " << rules.default_refused << " refused");
    CHECK(rules.default_same > 800);
    CHECK(rules.default_refused < 200);
    std::ostringstream counts;
    counts << "runs " << tally.runs << " refused " << tally.refused << " in place " << tally.in_place << " rebuilt " << tally.rebuilt << " copied " << tally.copied
           << " damaged " << tally.damaged << " with infos " << tally.with_infos << " empty sets " << tally.empty_sets << " | written with: front " << aiff.front << " ID3 "
           << aiff.id3 << " text " << aiff.text << " none " << aiff.none << " | new run " << aiff.new_run << " new ID3 " << aiff.new_id3 << " further " << aiff.further
           << " B2 " << aiff.b2 << " lost last " << aiff.lost_last << " ID3v1 synced " << aiff.synced_id3v1 << " removed " << aiff.removed_id3v1 << " Lyrics3 warning "
           << aiff.lyrics3_warning << " F2 " << aiff.f2 << " E3 " << aiff.e3 << " G2 " << aiff.g2 << " E4 " << aiff.e4 << " A5 " << aiff.a5 << " second ID3 "
           << aiff.second_id3 << " nothing to remove " << aiff.nothing_to_remove << " form copied " << aiff.form_copied << " not changed " << aiff.not_changed
           << " patched " << aiff.patched << " COMT rewritten " << aiff.comt_rewritten << " empty JUNK " << aiff.empty_junk << " statuses:";
    for (const auto& [status, n] : tally.statuses) counts << " " << status << "x" << n;
    counts << " refusals:";
    for (const auto& [message, n] : aiff.refusals) counts << " [" << message << "] x" << n;
    INFO(counts.str());
    WARN(counts.str());
    // the random sets reach every branch of the field path
    CHECK(tally.refused > 100);
    CHECK(tally.in_place > 200);
    CHECK(tally.rebuilt > 300);
    CHECK(tally.copied > 50);
    CHECK(aiff.front > 50);
    CHECK(aiff.id3 > 50);
    CHECK(aiff.text > 50);
    CHECK(aiff.none > 20);
    CHECK(aiff.new_run > 20);
    CHECK(aiff.new_id3 > 20);
    CHECK(aiff.further > 5);
    CHECK(aiff.b2 > 20);
    CHECK(aiff.lost_last > 5);
    CHECK(aiff.synced_id3v1 > 20);
    CHECK(aiff.removed_id3v1 > 20);
    CHECK(aiff.f2 > 0);
    CHECK(aiff.e3 > 20);
    CHECK(aiff.e4 > 5);
    CHECK(aiff.a5 > 5);
    CHECK(aiff.second_id3 > 5);
    CHECK(aiff.nothing_to_remove > 20);
    CHECK(aiff.form_copied > 5);
    CHECK(aiff.not_changed > 50);
    CHECK(aiff.patched > 100);
    CHECK(aiff.comt_rewritten > 20);
    CHECK(aiff.empty_junk > 10);
    const auto refused = [&](const std::string& prefix) {
        int n = 0;
        for (const auto& [message, count] : aiff.refusals) n += message.rfind(prefix, 0) == 0 ? count : 0;
        return n;
    };
    CHECK(refused("the ID3 chunk holds no reada") + refused("the id3 chunk holds no reada") > 10);   // C2
    CHECK(refused("the ID3v2 tag in front of th") > 10);                                             // K1e
    CHECK(refused("the text chunks are damaged") > 10);
    CHECK(aiff.joins_refused > 5);   // InPlaceOnly, and the runs would join
    CHECK(tally.statuses.size() >= 4);
}