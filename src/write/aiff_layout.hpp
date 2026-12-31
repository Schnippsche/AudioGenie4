// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The FORM of an AIFF or AIFF-C file as a layout: its chunks read from the headers in the source (not from the layout's names alone), the runs of text
// chunks and the further chunks as the reader groups them, the windows of rewritten chunk ranges, and the steps of the form with the form-size patch.
// Shared by the field path (plan_aiff_save) and the changes per tag (plan_aiff_tags); no policy.
//
// P5 (the runs keep their boundaries) is decided on the planned form, by lay_out_aiff with `keep_runs_apart` (the per-tag planner passes true, the field
// path false: its known join, open point 7 of the plan, stays as it is).  A window sees only the chunks of the input around it, but its neighbour in the
// new file can be another window: room used up or dropped in front of a removed chunk, two removed chunks side by side between two runs.  So the layout
// walks the chunks it plans: every chunk of the input belongs to a stretch, the run of adjacent text chunks it stands in (a chunk that is no text chunk is
// a stretch of its own); the new bytes of a window belong to the stretch of the window's first chunk, the insertions to a stretch of their own.  Wherever a
// text chunk of the planned form stands directly in front of a text chunk of another stretch, the reader would read two runs as one; then an in-place save
// is refused as in place (InPlaceOnly: Failure(Unsupported) naming the chunk and its offset; otherwise a rebuild in which the windows keep their in-place
// layouts), and a rebuild puts an empty JUNK (8 bytes, RangeKind::Padding) between the two.  The P5 layouts of the windows (keep_apart, the empty JUNK of
// a removal between text chunks) are what a window can see alone; they keep their bytes, and the planned form adds only what they cannot see, so the
// planner needs no rule of its own for P5.
//
// Q14 as built (Weg 3, decided by the owner 2026-11-12), with `keep_runs_apart` too: a further chunk as read (aiff_text_runs(form).further: a second NAME,
// AUTH, "(c) " or COMT of the form) that becomes the first of its ID in the planned form (the chunks of its ID in front of it removed in the same save)
// would be read with the text chunks beside it, so a run nobody named would gain it, or two runs would become one.  It gets a stretch of its own, and the
// chunks behind it start a new stretch; the rule above then keeps it apart: wherever it stands directly next to a text chunk of another stretch, a rebuild
// puts an empty JUNK between them (in front of it and behind it as needed), and the chunk is read as a run of its own (a new tag).  An in-place layout that
// needs such a JUNK is refused as in place: InPlaceOnly gives Failure(Unsupported) "the further <ID> chunk at offset <N> in the file as read would be read as
// a run of its own: it needs an empty JUNK chunk beside it, so it cannot be written in place", otherwise the rebuild keeps the windows' in-place layouts.  A
// JUNK or filler that stays between them is the separator already (decided on the planned form); a further chunk that stays a further chunk changes nothing.
// The IDs of the planned form are the same under either layout of a window, so the first assembly decides which chunks are isolated.  Conservative: a text
// chunk behind an isolated chunk that the reader would read as a further chunk anyway also gets the JUNK, which forces the rebuild (no wrong bytes).

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "tags/id3v2_write.hpp"
#include "write/iff_plan.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag4 {

struct AiffForm {
    const LayoutNode* node = nullptr;
    std::vector<iff::IffChunk> chunks;   // in file order
    size_t ssnd = iff::kNone;            // the first SSND
    size_t id3 = iff::kNone;             // the first "ID3 " / "id3 " chunk
    size_t id3_chunks = 0;               // their number, also those without a readable tag
};

struct AiffRun {
    size_t first = 0, last = 0;          // chunk indexes
};

// The runs as the reader groups them, and the further chunks that end a run.
struct AiffTextChunks {
    std::vector<AiffRun> runs;
    std::vector<size_t> further;         // the further NAME, AUTH, "(c) ", COMT chunks: in no run
};

// The form and the refusals of the field path with their messages (Internal without a form node; Unsupported: a node in front of the form that is no tag,
// unreadable chunks, a chunk past the form, the form past the file).
AiffForm read_aiff_form(const std::vector<LayoutNode>& regions, const ByteSource& src);
AiffTextChunks aiff_text_runs(const AiffForm& form);
bool aiff_is_text_id(const std::string& id);   // NAME, AUTH, "(c) ", ANNO, COMT
bool aiff_is_once_id(const std::string& id);   // NAME, AUTH, "(c) ", COMT
// The ID for a message: without its trailing blanks ("ID3 ", "(c) "); the filler stays as it is.
std::string aiff_shown_id(const std::string& id);
// The index of the last chunk of the window whose content ends at chunk `last`: the run of JUNK / "    " behind it.
size_t aiff_window_end(const AiffForm& form, size_t last);

// The window of the chunks first..last rewritten as `bytes` (whole chunks with their pad bytes): lay_out_chunks over the chunks and the room behind them.
// `what` names the bytes in the reason ("the new text chunks").
iff::Window aiff_replace_window(const AiffForm& form, size_t first, size_t last, const iff::Bytes& bytes, uint64_t max_padding, uint64_t option_padding,
                                const std::string& what);
// P5: whether the window whose content ends at chunk `last` holds room (aiff_window_end(form, last) > last) and the chunk behind that room is a text chunk.
// A run directly followed by a text chunk (a further chunk) had nothing between them, so there is nothing to keep apart.  The caller applies the result only
// when the last chunk of the window's new bytes is a text chunk: a window that ends with an ID3 chunk or a JUNK joins no run.
bool aiff_text_behind(const AiffForm& form, size_t last);
// aiff_replace_window with P5: `keep_apart` (the per-tag planner passes aiff_text_behind of the window's end) makes a rest of 0 no in-place layout (the
// reason "the new text chunks would join the text chunks behind them: they cannot fill the window") and ends the rebuilt layout with a JUNK of
// `option_padding` payload bytes, an empty one for 0.  Without it the layouts are those of the overload above (the field path passes false).  It gives the
// rewritten run its room; the runs stay apart without it too when lay_out_aiff keeps them apart (an empty JUNK then).
iff::Window aiff_replace_window(const AiffForm& form, size_t first, size_t last, const iff::Bytes& bytes, uint64_t max_padding, uint64_t option_padding,
                                const std::string& what, bool keep_apart);
// The window of the chunks first..last removed (Q15): in place one JUNK chunk of the same total length over the chunks and the room behind them
// (RangeKind::Padding) when its length is even, at least 8, and its payload at most `max_padding`; else a Removed step for the chunks and Copy steps
// (RangeKind::Padding) for the room behind them, and (P5) an empty JUNK (8 bytes, RangeKind::Padding) in their place when there is no room and text chunks
// stand directly in front of `first` and behind `last` in the input (what the window sees; lay_out_aiff with `keep_runs_apart` decides the rest on the
// planned form).  `reason` names the removal in the Removed step.
iff::Window aiff_removal_window(const AiffForm& form, size_t first, size_t last, uint64_t max_padding, const std::string& reason);
// The window of the ID3 chunk `index` after `b` (lay_out_id3 over the chunk and the room behind it).
iff::Window aiff_id3_window(const AiffForm& form, size_t index, const Id3v2Built& b, uint64_t max_padding, uint64_t padding);
// The field path's removal: the chunks first..last alone, a Removed step, the room behind stays (P2 of the field path); `why` is the reason of the window,
// `reason` names the removal in the Removed step.
iff::Window aiff_drop_window(const AiffForm& form, size_t first, size_t last, const std::string& why, const std::string& reason);

struct AiffFormSteps {
    std::vector<Step> steps;           // the steps of the form node: header, chunks, windows, insertions
    std::vector<PatchField> patches;   // absolute step indexes (base_step added)
    bool rebuild = false;
};

// The steps of the form node.  `windows` do not overlap; `inserts` go in front of the first SSND, else behind the last chunk, with a pad byte in front of
// them when the bytes written into the form so far end on an odd offset (D1: an odd last chunk without its pad byte, copied, or copied as the room of a
// removal window).  Rebuild when the strategy is AlwaysRebuild, anything is inserted, or a window has no in-place layout; in a rebuild a window that has an
// in-place layout keeps it (unless AlwaysRebuild).  Failure(Unsupported) for InPlaceOnly and a rebuild: the reason of the last window without an in-place
// layout in the order the windows are passed, else "a new chunk needs room in front of SSND: it cannot be written in place".  `keep_runs_apart`: P5 on the
// planned form (the header comment), with the reason "the <ID> chunk at offset <N> would join the text chunks in front of it into one run: it cannot be
// written in place" (N: the offset in the in-place layout), or that of Q14 when the join touches an isolated further chunk.  The form size of a rebuild: patch_form_size, big endian, "the FORM size".  The steps start at the index `base_step` of the plan they
// are appended to.  Failure(Internal) for a form without chunks, before anything reads the chunk list.
AiffFormSteps lay_out_aiff(const FileModel& model, const ByteSource& src, const AiffForm& form, const std::vector<iff::Window>& windows,
                           const std::vector<Step>& inserts, size_t base_step, WriteStrategy strategy, bool keep_runs_apart = false);

}  // namespace ag4
