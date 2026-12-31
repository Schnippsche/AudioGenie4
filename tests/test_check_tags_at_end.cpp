// SPDX-License-Identifier: LGPL-2.1-or-later
// Check B with the start of the reader's scan given (P8): hand-built plans over a hand-built FLAC layout, and the plans of the layout of a WAV form
// (step 4b: the form, its windows and insertions, the tags behind it) and of an AIFF form (step 4c: the runs of text chunks, the ID3 chunk, the empty
// JUNK of P5 and the pad byte of D1 in front of an insertion).
#include "catch2/catch_amalgamated.hpp"

#include "core/limits.hpp"
#include "formats/ape_audio_reader.hpp"
#include "formats/wavpack_reader.hpp"
#include "session/tag_edits.hpp"
#include "support/aiff_write_checks.hpp"
#include "support/ape_builder.hpp"
#include "support/wav_write_checks.hpp"
#include "support/wavpack_builder.hpp"
#include "support/write_checks.hpp"
#include "tags/id3v2_write.hpp"
#include "write/aiff_layout.hpp"
#include "write/plan_regions.hpp"
#include "write/wav_layout.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

using namespace ag4;
using namespace writecheck;

namespace {

const Bytes kApe = ape_tag("Title", "Ape title");
const Bytes kV1 = id3v1_tag("V1 title", "V1 artist");

Bytes filler(size_t n) { return Bytes(n, std::byte{0}); }

void put_text(Bytes& b, size_t at, std::string_view text) {
    std::transform(text.begin(), text.end(), b.begin() + static_cast<std::ptrdiff_t>(at), [](char c) { return static_cast<std::byte>(c); });
}

// One region per piece, named as the FLAC reader names them, and the bytes of the file.
struct Layout {
    FileModel model;
    Bytes bytes;

    uint64_t add(const std::string& name, const Bytes& piece) {
        const uint64_t at = bytes.size();
        model.layout.children.push_back(LayoutNode{name, {at, piece.size()}, Understanding::Understood, {}});
        bytes.insert(bytes.end(), piece.begin(), piece.end());
        model.layout.range = {0, bytes.size()};
        return at;
    }
    WritePlan copy_plan() const {
        WritePlan p;
        p.old_size = bytes.size();
        for (const LayoutNode& n : model.layout.children) p.steps.push_back(copy_step(n.range, RangeKind::Opaque));
        return p;
    }
};

const size_t kStreamInfoEnd = 42;
const size_t kChainEnd = kStreamInfoEnd + 8;

// fLaC, STREAMINFO and a SEEKTABLE, 100 bytes of frames that end in LYRICSEND, an APE tag.
Layout chain_audio_ape() {
    Layout l;
    l.add("fLaC", filler(4));
    l.add("STREAMINFO", filler(kStreamInfoEnd - 4));
    l.add("SEEKTABLE", filler(kChainEnd - kStreamInfoEnd));
    Bytes frames = filler(100);
    put_text(frames, frames.size() - 9, "LYRICSEND");
    l.add("audio", frames);
    l.add("ape", kApe);
    return l;
}

}  // namespace

TEST_CASE("check B with scan_from: an insertion in the chain does not move the scan away from the first frame", "[tag-plan]") {
    Layout l = chain_audio_ape();
    const MemorySource src(l.bytes);
    WritePlan p = l.copy_plan();
    // a comment block where the chain has none: LYRICSBEGIN in it pairs with the LYRICSEND of the frames, for a scan that starts in the chain only
    Bytes block = filler(200);
    block[0] = std::byte{0x04};
    put_text(block, 150, "LYRICSBEGIN");
    p.steps.insert(p.steps.begin() + 2, emit_step({kStreamInfoEnd, 0}, RangeKind::Tag, block));

    CHECK_NOTHROW(check_tags_at_end(p, l.model, src, Limits(), kChainEnd));
}

TEST_CASE("check B with scan_from: an insertion at the first frame stands in the chain too", "[tag-plan]") {
    Layout l = chain_audio_ape();
    const MemorySource src(l.bytes);
    WritePlan p = l.copy_plan();
    Bytes block = filler(200);
    block[0] = std::byte{0x84};
    put_text(block, 150, "LYRICSBEGIN");
    // the planner puts a window at the end of the chain in front of the step of the first frame, with the offset of the first frame
    p.steps.insert(p.steps.begin() + 3, emit_step({kChainEnd, 0}, RangeKind::Tag, block));
    CHECK_NOTHROW(check_tags_at_end(p, l.model, src, Limits(), kChainEnd));
}

TEST_CASE("check B with scan_from: a block in the chain that ends as an APE v1 tag ends is no tag of the end", "[tag-plan]") {
    // a picture may hold any bytes: these end in the footer of an APE v1 tag that counts the whole block
    Layout l = chain_audio_ape();
    const MemorySource src(l.bytes);
    WritePlan p = l.copy_plan();
    Bytes block = filler(200);
    block[0] = std::byte{0x06};
    put_text(block, 100, "LYRICSBEGIN");   // pairs with the LYRICSEND of the frames, for a scan that starts at the block
    put_text(block, 168, "APETAGEX");
    block[176] = std::byte{0xE8};   // version 1000
    block[177] = std::byte{0x03};
    block[180] = std::byte{200};    // the size
    p.steps.insert(p.steps.begin() + 2, emit_step({kStreamInfoEnd, 0}, RangeKind::Tag, block));
    CHECK_NOTHROW(check_tags_at_end(p, l.model, src, Limits(), kChainEnd));
}

TEST_CASE("check B with scan_from: a file without frames takes a block at its end and a new tag behind it", "[tag-plan]") {
    Layout l;
    l.add("fLaC", filler(4));
    l.add("STREAMINFO", filler(kStreamInfoEnd - 4));
    const MemorySource src(l.bytes);
    WritePlan p = l.copy_plan();
    Bytes block = filler(16);
    block[0] = std::byte{0x84};
    p.steps.push_back(emit_step({kStreamInfoEnd, 0}, RangeKind::Tag, block));
    CHECK_NOTHROW(check_tags_at_end(p, l.model, src, Limits(), kStreamInfoEnd));
    p.steps.push_back(emit_step({kStreamInfoEnd, 0}, RangeKind::Tag, kV1));
    CHECK_NOTHROW(check_tags_at_end(p, l.model, src, Limits(), kStreamInfoEnd));
}

TEST_CASE("check B with scan_from: a tag at the end that the scan cannot find is still refused", "[tag-plan]") {
    // the APE region is not the tag it claims to be: the new file does not read back as the plan says
    Layout l;
    l.add("fLaC", filler(4));
    l.add("STREAMINFO", filler(kChainEnd - 4));
    l.add("audio", filler(100));
    l.add("ape", filler(kApe.size()));
    const MemorySource src(l.bytes);
    CHECK_THROWS_AS(check_tags_at_end(l.copy_plan(), l.model, src, Limits(), kChainEnd), Failure);
}

TEST_CASE("check B with scan_from: the blocks of the chain are no tags for max_tags_per_file", "[tag-plan]") {
    const Limits defaults;
    Layout l;
    l.add("fLaC", filler(4));
    const uint64_t comment_at = l.add("VORBIS_COMMENT", filler(4));
    for (uint32_t i = 0; i < defaults.max_tags_per_file + 8; ++i) l.add("APPLICATION", filler(4));
    const uint64_t first_frame = l.add("audio", filler(100));
    l.add("id3v1", kV1);
    const MemorySource src(l.bytes);

    CHECK_NOTHROW(check_tags_at_end(l.copy_plan(), l.model, src, defaults, first_frame));

    // what the reader counts: the tags of the chain, each once
    TagInstance comment;
    comment.type = TagType::VorbisComment;
    comment.position = TagPosition::Inside;
    comment.range = {comment_at, 4};
    l.model.tags.push_back(comment);
    Limits two;
    two.max_tags_per_file = 2;
    CHECK_NOTHROW(check_tags_at_end(l.copy_plan(), l.model, src, two, first_frame));
    Limits one;
    one.max_tags_per_file = 1;
    CHECK_THROWS_AS(check_tags_at_end(l.copy_plan(), l.model, src, one, first_frame), Failure);
}

TEST_CASE("check B with scan_from: a comment block that a plan removes or that becomes padding is not counted, a new one is", "[tag-plan]") {
    Layout l;
    l.add("fLaC", filler(4));
    const uint64_t comment_at = l.add("VORBIS_COMMENT", filler(8));
    const uint64_t first_frame = l.add("audio", filler(100));
    l.add("id3v1", kV1);
    const MemorySource src(l.bytes);
    TagInstance comment;
    comment.type = TagType::VorbisComment;
    comment.position = TagPosition::Inside;
    comment.range = {comment_at, 8};
    l.model.tags.push_back(comment);
    Limits one;
    one.max_tags_per_file = 1;

    WritePlan removed = l.copy_plan();
    removed.steps[1] = removed_step(comment.range, RangeKind::Tag, "the blocks of a removed tag, without padding in their place");
    CHECK_NOTHROW(check_tags_at_end(removed, l.model, src, one, first_frame));

    WritePlan padding = l.copy_plan();
    padding.steps[1] = emit_step(comment.range, RangeKind::Padding, filler(8));
    CHECK_NOTHROW(check_tags_at_end(padding, l.model, src, one, first_frame));

    WritePlan inserted = removed;
    inserted.steps.insert(inserted.steps.begin() + 1, emit_step({comment_at, 0}, RangeKind::Tag, filler(8)));
    CHECK_THROWS_AS(check_tags_at_end(inserted, l.model, src, one, first_frame), Failure);
}

// ---- a WAV form (step 4b): scan_from is the end of the form, where the reader scans for the tags behind it

namespace {

namespace rbw = testsupport::riffb;

Bytes pcm_16() { return Bytes(1600, std::byte{1}); }

Bytes info_chunk() { return rbw::detail::chunk_bytes(rbw::list("INFO", {rbw::zstr("INAM", "Old title")}), false); }

// A WAV file: fmt, `middle` (chunks), data, then the bytes behind the form.
Bytes wav_file(const std::vector<rbw::Chunk>& middle, const Bytes& behind = {}) {
    std::vector<rbw::Chunk> chunks{rbw::fmt_pcm(1, 8000, 16)};
    chunks.insert(chunks.end(), middle.begin(), middle.end());
    chunks.push_back(rbw::data(pcm_16()));
    Bytes f = rbw::file(rbw::Form::Riff, chunks);
    f.insert(f.end(), behind.begin(), behind.end());
    return f;
}

rbw::Chunk info_list(const std::string& title) { return rbw::list("INFO", {rbw::zstr("INAM", title)}); }

rbw::Chunk junk_of(size_t payload) { return rbw::Chunk{"JUNK", Bytes(payload), {}}; }

rbw::Chunk id3_chunk_of(const std::string& title, size_t total) { return rbw::id3(id3v2_tag(total, title, "Artist")); }

Limits limit_of(uint32_t tags) {
    Limits l;
    l.max_tags_per_file = tags;
    return l;
}

// The plan of lay_out_wav over the form of the file, the regions behind it copied.
struct FormPlan {
    WritePlan plan;
    uint64_t scan_from = 0;
};

WavForm form_of(const wavwrite::Wav& w) {
    const MemorySource src = w.source();
    return read_wav_form(regions_of(w.model(), src.size()), src);
}

FormPlan form_plan(const wavwrite::Wav& w, const std::vector<iff::Window>& windows, const std::vector<Step>& inserts, WriteStrategy strategy = WriteStrategy::Auto) {
    const MemorySource src = w.source();
    const std::vector<LayoutNode>& regions = regions_of(w.model(), src.size());
    const WavForm form = read_wav_form(regions, src);
    FormPlan out;
    out.plan.old_size = src.size();
    out.scan_from = form.node->range.end();
    for (const LayoutNode& n : regions) {
        if (&n == form.node) {
            WavFormSteps laid = lay_out_wav(w.model(), src, form, windows, inserts, out.plan.steps.size(), strategy);
            for (Step& s : laid.steps) out.plan.steps.push_back(std::move(s));
            for (PatchField& p : laid.patches) out.plan.patches.push_back(std::move(p));
        } else {
            out.plan.steps.push_back(copy_step(n.range, kind_of(w.model(), n)));
        }
    }
    return out;
}

// The check passes with `tags` as the limit and fails with one less: the count of the tags in front of the scan is exact.
void check_wav(const wavwrite::Wav& w, const FormPlan& p, uint32_t tags) {
    const MemorySource src = w.source();
    CHECK_NOTHROW(check_tags_at_end(p.plan, w.model(), src, limit_of(tags), p.scan_from));
    CHECK_THROWS_AS(check_tags_at_end(p.plan, w.model(), src, limit_of(tags - 1), p.scan_from), Failure);
}

Id3v2Built built_title(const TagInstance* tag, const ByteSource& src, const std::string& title) {
    Id3v2WriteOptions options;
    options.strict = true;
    options.padding = 64;
    const std::vector<TagChange> changes{FieldEdit{Field::Title, title}};
    return build_id3v2_changes(tag, src, changes, options);
}

}  // namespace

TEST_CASE("check B on a WAV form: an ID3v1 tag behind the form is kept, the INFO list rewritten in place is counted once", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({info_list("Old title"), junk_of(100)}, kV1));
    const WavForm form = form_of(w);
    const iff::Window win = wav_replace_window(form, 1, rbw::detail::chunk_bytes(info_list("Newer title"), false), 0xFFFFFFFFull, 4096, "the new INFO list");
    REQUIRE(win.in_place_ok);
    check_wav(w, form_plan(w, {win}, {}), 2);   // the INFO list and the ID3v1 tag
}

TEST_CASE("check B on a WAV form: an ID3v1 tag behind the form removed, the INFO list rewritten as a rebuild", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({info_list("Old title")}, kV1));
    const WavForm form = form_of(w);
    const iff::Window win = wav_replace_window(form, 1, rbw::detail::chunk_bytes(info_list("A much longer title than before"), false), 0xFFFFFFFFull, 16, "the new INFO list");
    REQUIRE_FALSE(win.in_place_ok);
    FormPlan p = form_plan(w, {win}, {});
    p.plan.steps.back() = removed_step(p.plan.steps.back().source, RangeKind::Tag, "ag4_remove_tag");
    const MemorySource src = w.source();
    CHECK_NOTHROW(check_tags_at_end(p.plan, w.model(), src, limit_of(1), p.scan_from));   // the INFO list; no tag stands behind the form, so the limit is not asked
}

TEST_CASE("check B on a WAV form: an APE tag behind the form, kept and rewritten", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({info_list("Old title"), junk_of(100)}, kApe));
    const WavForm form = form_of(w);
    const iff::Window win = wav_replace_window(form, 1, rbw::detail::chunk_bytes(info_list("Newer title"), false), 0xFFFFFFFFull, 4096, "the new INFO list");
    FormPlan p = form_plan(w, {win}, {});
    check_wav(w, p, 2);
    p.plan.steps.back() = emit_step(p.plan.steps.back().source, RangeKind::Tag, ape_tag("Title", "A longer APE title"));
    check_wav(w, p, 2);
}

TEST_CASE("check B on a WAV form: a new INFO list in front of the wave data is one tag", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({}, kV1));
    const WavForm form = form_of(w);
    const std::vector<Step> inserts = iff::emit_pieces({form.chunks[form.wave_data].whole.offset, 0}, {iff::Piece{iff::with_room(info_chunk(), 64, form.order), RangeKind::Tag}});
    check_wav(w, form_plan(w, {}, inserts), 2);
}

TEST_CASE("check B on a WAV form: a removal by one JUNK chunk is no tag", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({info_list("Old title"), junk_of(100)}, kV1));
    const WavForm form = form_of(w);
    const iff::Window win = wav_removal_window(form, 1, 0xFFFFFFFFull, "ag4_remove_tag");
    REQUIRE(win.in_place_ok);
    check_wav(w, form_plan(w, {win}, {}), 1);   // only the ID3v1 tag
}

TEST_CASE("check B on a WAV form: a removal as a rebuild is no tag, and the room chunks behind it are no tags", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({info_list("Old title"), junk_of(100)}, kV1));
    const WavForm form = form_of(w);
    const iff::Window win = wav_removal_window(form, 1, 0xFFFFFFFFull, "ag4_remove_tag");
    check_wav(w, form_plan(w, {win}, {}, WriteStrategy::AlwaysRebuild), 1);
}

TEST_CASE("check B on a WAV form: a rewritten id3 chunk is one tag, in place and rebuilt", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({id3_chunk_of("Old title", 200)}, kV1));
    const WavForm form = form_of(w);
    REQUIRE(w.id3_tag() != nullptr);
    const MemorySource src = w.source();
    const iff::Window win = wav_id3_window(form, 1, built_title(w.id3_tag(), src, "Another title"), 0xFFFFFFFFull, 64);
    REQUIRE(win.in_place_ok);
    check_wav(w, form_plan(w, {win}, {}), 2);   // the id3 chunk and the ID3v1 tag
    check_wav(w, form_plan(w, {win}, {}, WriteStrategy::AlwaysRebuild), 2);   // the header, the tag and the padding are pieces of one tag
}

TEST_CASE("check B on a WAV form: a new id3 chunk in front of the wave data is one tag", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({}, kV1));
    const WavForm form = form_of(w);
    const MemorySource src = w.source();
    const Id3v2Built built = built_title(nullptr, src, "New title");
    const std::vector<Step> inserts =
        iff::emit_pieces({form.chunks[form.wave_data].whole.offset, 0}, iff::id3_chunk_pieces("id3 ", finish_id3v2_tag(built, id3v2_min_size(built) + 64), form.order));
    check_wav(w, form_plan(w, {}, inserts), 2);
}

TEST_CASE("check B on a WAV form: a rebuilt id3 window next to a new INFO list: each tag once", "[check-tags-at-end]") {
    const wavwrite::Wav w(wav_file({id3_chunk_of("Old title", 200)}, kV1));
    const WavForm form = form_of(w);
    const MemorySource src = w.source();
    const iff::Window win = wav_id3_window(form, 1, built_title(w.id3_tag(), src, "Another title"), 0xFFFFFFFFull, 64);
    const std::vector<Step> inserts = iff::emit_pieces({form.chunks[form.wave_data].whole.offset, 0}, {iff::Piece{iff::with_room(info_chunk(), 64, form.order), RangeKind::Tag}});
    check_wav(w, form_plan(w, {win}, inserts), 3);   // the id3 chunk, the new INFO list, the ID3v1 tag
}

// ---- an AIFF form (step 4c): scan_from is the end of the form, where the reader scans for the tags behind it

namespace {

namespace rba = testsupport::riffb;

rba::Chunk aiff_name(const std::string& v) { return rba::text("NAME", v); }
rba::Chunk aiff_junk(size_t payload) { return rba::Chunk{"JUNK", Bytes(payload), {}}; }
rba::Chunk aiff_id3(const std::string& title, size_t total) { return rba::id3(id3v2_tag(total, title, "Artist"), true); }
Bytes aiff_made(const rba::Chunk& c) { return rba::detail::chunk_bytes(c, true); }

// An AIFF file: COMM (800 frames, or 0 without SSND), `middle`, SSND (unless `ssnd` is false), then the bytes behind the form.
Bytes aiff_file(const std::vector<rba::Chunk>& middle, const Bytes& behind = {}, bool ssnd = true) {
    std::vector<rba::Chunk> chunks{rba::comm(1, ssnd ? 800 : 0, 16, 8000)};
    chunks.insert(chunks.end(), middle.begin(), middle.end());
    if (ssnd) chunks.push_back(rba::ssnd(Bytes(1600, std::byte{1})));
    Bytes f = rba::file(rba::Form::Aiff, chunks);
    f.insert(f.end(), behind.begin(), behind.end());
    return f;
}

AiffForm aiff_form_of(const aiffwrite::Aiff& w) {
    const MemorySource src = w.source();
    return read_aiff_form(regions_of(w.model(), src.size()), src);
}

// The plan of lay_out_aiff over the form of the file (P5 on the planned form, as the per-tag planner asks for it), the regions behind it copied.
FormPlan aiff_form_plan(const aiffwrite::Aiff& w, const std::vector<iff::Window>& windows, const std::vector<Step>& inserts, WriteStrategy strategy = WriteStrategy::Auto) {
    const MemorySource src = w.source();
    const std::vector<LayoutNode>& regions = regions_of(w.model(), src.size());
    const AiffForm form = read_aiff_form(regions, src);
    FormPlan out;
    out.plan.old_size = src.size();
    out.scan_from = form.node->range.end();
    for (const LayoutNode& n : regions) {
        if (&n == form.node) {
            AiffFormSteps laid = lay_out_aiff(w.model(), src, form, windows, inserts, out.plan.steps.size(), strategy, true);
            for (Step& s : laid.steps) out.plan.steps.push_back(std::move(s));
            for (PatchField& p : laid.patches) out.plan.patches.push_back(std::move(p));
        } else {
            out.plan.steps.push_back(copy_step(n.range, kind_of(w.model(), n)));
        }
    }
    return out;
}

void check_aiff(const aiffwrite::Aiff& w, const FormPlan& p, uint32_t tags) {
    const MemorySource src = w.source();
    CHECK_NOTHROW(check_tags_at_end(p.plan, w.model(), src, limit_of(tags), p.scan_from));
    CHECK_THROWS_AS(check_tags_at_end(p.plan, w.model(), src, limit_of(tags - 1), p.scan_from), Failure);
}

// The new run as the planner inserts it: the chunks and a JUNK of `padding` bytes.
std::vector<Step> aiff_run_insert(const Bytes& run, uint64_t at, uint64_t padding) {
    return iff::emit_pieces({at, 0}, {iff::Piece{iff::with_room(run, padding, ChunkOrder::Big), RangeKind::Tag}});
}

bool has_empty_emit(const WritePlan& plan, size_t bytes) {
    return std::any_of(plan.steps.begin(), plan.steps.end(),
                       [&](const Step& s) { return s.kind == StepKind::Emit && s.source.length == 0 && s.range == RangeKind::Padding && s.bytes.size() == bytes; });
}

}  // namespace

TEST_CASE("check B on an AIFF form: an ID3v1 tag behind the form is kept, the run rewritten in place is counted once", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({aiff_name("Old"), rba::text("AUTH", "Abc"), aiff_junk(100)}, kV1));
    const AiffForm form = aiff_form_of(w);
    const iff::Window win = aiff_replace_window(form, 1, 2, aiff_made(aiff_name("New title")), 0xFFFFFFFFull, 4096, "the new text chunks", aiff_text_behind(form, 2));
    REQUIRE(win.in_place_ok);
    check_aiff(w, aiff_form_plan(w, {win}, {}), 2);   // the run and the ID3v1 tag
}

TEST_CASE("check B on an AIFF form: an ID3v1 tag behind the form removed, the run rewritten as a rebuild", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({aiff_name("Old")}, kV1));
    const AiffForm form = aiff_form_of(w);
    const iff::Window win = aiff_replace_window(form, 1, 1, aiff_made(aiff_name("A much longer title")), 0xFFFFFFFFull, 16, "the new text chunks", false);
    REQUIRE_FALSE(win.in_place_ok);
    FormPlan p = aiff_form_plan(w, {win}, {});
    check_aiff(w, p, 2);
    p.plan.steps.back() = removed_step(p.plan.steps.back().source, RangeKind::Tag, "ag4_remove_tag");
    const MemorySource src = w.source();
    CHECK_NOTHROW(check_tags_at_end(p.plan, w.model(), src, limit_of(1), p.scan_from));   // no tag behind the form: the limit is not asked
}

TEST_CASE("check B on an AIFF form: an APE tag behind the form, kept and rewritten", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({aiff_name("Old"), aiff_junk(100)}, kApe));
    const AiffForm form = aiff_form_of(w);
    const iff::Window win = aiff_replace_window(form, 1, 1, aiff_made(aiff_name("Newer")), 0xFFFFFFFFull, 4096, "the new text chunks", false);
    FormPlan p = aiff_form_plan(w, {win}, {});
    check_aiff(w, p, 2);
    p.plan.steps.back() = emit_step(p.plan.steps.back().source, RangeKind::Tag, ape_tag("Title", "A longer APE title"));
    check_aiff(w, p, 2);
}

TEST_CASE("check B on an AIFF form: a new run in front of SSND is one tag", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({}, kV1));
    const AiffForm form = aiff_form_of(w);
    check_aiff(w, aiff_form_plan(w, {}, aiff_run_insert(aiff_made(aiff_name("New")), form.chunks[form.ssnd].whole.offset, 64)), 2);
}

TEST_CASE("check B on an AIFF form: a run removed by one JUNK in place and as a rebuild is no tag", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({aiff_name("Old"), aiff_junk(100)}, kV1));
    const AiffForm form = aiff_form_of(w);
    const iff::Window win = aiff_removal_window(form, 1, 1, 0xFFFFFFFFull, "ag4_remove_tag");
    REQUIRE(win.in_place_ok);
    check_aiff(w, aiff_form_plan(w, {win}, {}), 1);   // only the ID3v1 tag
    check_aiff(w, aiff_form_plan(w, {win}, {}, WriteStrategy::AlwaysRebuild), 1);
}

TEST_CASE("check B on an AIFF form: a rewritten ID3 chunk is one tag, in place and rebuilt (its header is no tag)", "[check-tags-at-end]") {
    const aiffwrite::Aiff w(aiff_file({aiff_id3("Old title", 200)}, kV1));
    REQUIRE(w.id3_tag() != nullptr);
    const AiffForm form = aiff_form_of(w);
    const MemorySource src = w.source();
    const iff::Window win = aiff_id3_window(form, 1, built_title(w.id3_tag(), src, "Another title"), 0xFFFFFFFFull, 64);
    REQUIRE(win.in_place_ok);
    check_aiff(w, aiff_form_plan(w, {win}, {}), 2);
    check_aiff(w, aiff_form_plan(w, {win}, {}, WriteStrategy::AlwaysRebuild), 2);
}

TEST_CASE("check B on an AIFF form: the empty JUNK that P5 puts between two runs is no tag", "[check-tags-at-end]") {
    // [NAME][JUNK 0][ID3][ANNO]: the NAME grows into the room, the ID3 chunk goes as a rebuild (MaxPadding 50): the layout keeps the runs apart
    const aiffwrite::Aiff w(aiff_file({aiff_name("Old"), aiff_junk(0), aiff_id3("Old title", 64), rba::text("ANNO", "x")}, kV1));
    const AiffForm form = aiff_form_of(w);
    const iff::Window grow = aiff_replace_window(form, 1, 1, aiff_made(aiff_name("New title12")), 50, 4096, "the new text chunks", aiff_text_behind(form, 1));
    const iff::Window removal = aiff_removal_window(form, 3, 3, 50, "ag4_remove_tag");
    REQUIRE_FALSE(removal.in_place_ok);
    const FormPlan p = aiff_form_plan(w, {grow, removal}, {});
    REQUIRE(has_empty_emit(p.plan, 8));
    check_aiff(w, p, 3);   // the two runs and the ID3v1 tag
}

TEST_CASE("check B on an AIFF form: the pad byte of D1 in front of an insertion is no tag", "[check-tags-at-end]") {
    // no SSND, the last chunk odd and without its pad byte (D1), an ID3v1 tag behind the form
    Bytes f = aiff_file({rba::Chunk{"XYZ1", Bytes(3, std::byte{'a'}), {}}}, {}, false);
    f.pop_back();
    const uint32_t size = static_cast<uint32_t>(f.size() - 8);
    for (size_t i = 0; i < 4; ++i) f[4 + i] = static_cast<std::byte>((size >> (24 - 8 * i)) & 0xFF);
    f.insert(f.end(), kV1.begin(), kV1.end());
    const aiffwrite::Aiff w(f);
    const AiffForm form = aiff_form_of(w);
    const FormPlan p = aiff_form_plan(w, {}, aiff_run_insert(aiff_made(aiff_name("New")), form.chunks.back().whole.end(), 16));
    REQUIRE(has_empty_emit(p.plan, 1));
    check_aiff(w, p, 2);   // the new run and the ID3v1 tag
}

// ---- Monkey's Audio and WavPack (step 7a): the scan starts where the reader of the new file starts it, inside the audio

namespace {

namespace apeb = testsupport::apeb;
namespace wvb = testsupport::wvb;

WritePlan copy_and_append(const FileModel& model, uint64_t size, const Bytes& tag) {
    WritePlan p;
    p.old_size = size;
    for (const LayoutNode& n : model.layout.children) p.steps.push_back(copy_step(n.range, RangeKind::Opaque));
    if (!tag.empty()) p.steps.push_back(emit_step({size, 0}, RangeKind::Tag, tag));
    return p;
}

int status_of_check(const Bytes& file, const FileModel& model, const Bytes& tag, const ScanInside* inside) {
    const MemorySource src(file);
    try {
        check_tags_at_end(copy_and_append(model, file.size(), tag), model, src, Limits(), std::nullopt, inside);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

FileModel read_ape(const Bytes& b) {
    const MemorySource src(b);
    return read_ape_audio(src, ReaderOptions{});
}

}  // namespace

TEST_CASE("check B of Monkey's Audio: an APE tag inside the header data is no tag of the end", "[tag-plan][ape-audio]") {
    // no frames, and the WAV header of the original file is a whole APE tag: a scan from "MAC " finds it, the reader starts behind it
    apeb::Spec s;
    s.frames = 0;
    uint64_t total = 0;
    s.header_data = apeb::detail::ape_tag_bytes(apeb::Spec{}, total);
    const Bytes file = apeb::build(s).bytes;
    const FileModel model = read_ape(file);
    REQUIRE(model.tags.empty());
    const ScanInside inside{model.audio_ranges.ranges.front().offset, ape_tag_scan_start};
    CHECK(status_of_check(file, model, kV1, &inside) == AG4_OK);
    CHECK(status_of_check(file, model, kV1, nullptr) == AG4_VALUE_NOT_REPRESENTABLE);   // the MPEG way
}

TEST_CASE("check B of Monkey's Audio: a new tag that would fill a cut seek table is refused (Q7)", "[tag-plan][ape-audio]") {
    const apeb::Built whole = apeb::build(apeb::Spec{});
    Bytes file(whole.bytes.begin(), whole.bytes.begin() + static_cast<std::ptrdiff_t>(whole.seek_table_offset + 2));   // 10 of its 12 bytes are missing
    FileModel model = read_ape(file);
    ScanInside inside{0, ape_tag_scan_start};
    CHECK(status_of_check(file, model, {}, &inside) == AG4_OK);
    CHECK(status_of_check(file, model, kV1, &inside) == AG4_VALUE_NOT_REPRESENTABLE);

    // one that no tag can fill stays cut at the same place
    for (const size_t i : {size_t{16}, size_t{17}, size_t{18}}) file[i] = std::byte{0xFF};
    file[19] = std::byte{0x7F};   // nSeekTableBytes 0x7FFFFFFF
    model = read_ape(file);
    CHECK(status_of_check(file, model, kV1, &inside) == AG4_OK);
}

TEST_CASE("check B of WavPack: the scan starts behind the header of the first block, also behind an ID3v2 tag that grows", "[tag-plan][wavpack]") {
    wvb::Params params;
    params.tags.front = apeb::id3v2_tag(50);
    const Bytes file = wvb::build(params).bytes;
    const MemorySource src(file);
    ReaderOptions o;
    o.extension_hint = "wv";
    const FileModel model = read_wavpack(src, o);
    const uint64_t start = model.audio_ranges.ranges.front().offset;
    REQUIRE(start == 60);
    CHECK(wavpack_tag_scan_start(src, start) == start + 32);
    const ScanInside inside{start, wavpack_tag_scan_start};
    WritePlan p = copy_and_append(model, file.size(), kV1);
    p.steps.front() = emit_step(p.steps.front().source, RangeKind::Tag, apeb::id3v2_tag(500));
    CHECK_NOTHROW(check_tags_at_end(p, model, src, Limits(), std::nullopt, &inside));
    static uint64_t asked = 0;   // the audio start of the new file: 510 bytes of tag instead of 60
    const ScanInside probe{start, [](const ByteSource&, uint64_t audio_start) {
                               asked = audio_start;
                               return audio_start + 32;
                           }};
    CHECK_NOTHROW(check_tags_at_end(p, model, src, Limits(), std::nullopt, &probe));
    CHECK(asked == 510);
    CHECK_THROWS_AS(check_tags_at_end(p, model, src, Limits(), start, &inside), Failure);   // one of the two ways only
}
