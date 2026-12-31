// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The form of a WAV file (RIFF, RIFX, RF64, BW64) as a layout: its chunks read from the headers in the source (not from the layout's names alone),
// the windows of rewritten chunks, and the steps of the form with the form-size patches.  Shared by the field path (plan_wav_save) and the changes per
// tag (plan_wav_tags); no policy.

#include "config/values.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "tags/id3v2_write.hpp"
#include "text/encoding.hpp"
#include "write/iff_plan.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag4 {

struct WavForm {
    const LayoutNode* node = nullptr;
    std::string id;
    ChunkOrder order = ChunkOrder::Little;
    bool sixty_four = false;
    uint32_t size32 = 0;
    bool ds64_usable = false;              // the first chunk is a ds64 chunk with its fixed fields
    std::vector<iff::IffChunk> chunks;     // in file order
    size_t wave_data = iff::kNone;         // the index of the first data chunk or wavl list
    size_t info = iff::kNone;              // the index of the first LIST/INFO
    size_t id3 = iff::kNone;               // the index of the first "id3 " / "ID3 " chunk
    size_t id3_chunks = 0;                 // their number, also those without a readable tag
};

// The encoding of the INFO list: the first CSET's code page, like the reader; Fallback without one (encode_info_text).
struct InfoEncoding {
    Encoding encoding = Encoding::Fallback;
    bool supported = true;   // false: the CSET names a code page without an encoding, INFO holds no value
};

// The form, and the refusals of the field path with their messages: no form node, no wave data (Internal); a node in front of the form that is no tag,
// unreadable chunks, a chunk past the form, the form past the file, a ds64 table too large for a write (Unsupported).
WavForm read_wav_form(const std::vector<LayoutNode>& regions, const ByteSource& src);
InfoEncoding wav_info_encoding(const WavForm& form, const ByteSource& src);
// The index of the last chunk of the window that begins at chunk i: the run of JUNK / "PAD " behind it, never the RF64 placeholder.
size_t wav_window_end(const WavForm& form, size_t i);

// The window of chunk `index` rewritten as `chunk` (a whole chunk with its pad byte): lay_out_chunks over the chunk and the room behind it.  `what` names
// the bytes in the reason ("the new INFO list").
iff::Window wav_replace_window(const WavForm& form, size_t index, const iff::Bytes& chunk, uint64_t max_padding, uint64_t option_padding, const std::string& what);
// The window of chunk `index` removed (Q15, P7): in place one JUNK chunk of the same total length over the chunk and the room behind it (RangeKind::Padding)
// when its length is even, at least 8, and its payload at most `max_padding`; else a Removed step for the chunk and Copy steps (RangeKind::Padding) for the
// room chunks behind it (the rebuild).  `reason` names the removal in the Removed step.
iff::Window wav_removal_window(const WavForm& form, size_t index, uint64_t max_padding, const std::string& reason);
// The window of the `id3 ` chunk `index` after `b` (lay_out_id3 over the chunk and the room behind it).
iff::Window wav_id3_window(const WavForm& form, size_t index, const Id3v2Built& b, uint64_t max_padding, uint64_t padding);
// The field path's removal by a policy: the chunk alone, the room behind it stays (P2 of wav-write.md).  The reason of the window is "the <what> is removed
// by SecondaryTagPolicy::Remove: it cannot be written in place"; `reason` names the removal in the Removed step.
iff::Window wav_drop_window(const WavForm& form, size_t index, const std::string& what, const std::string& reason);

struct WavFormSteps {
    std::vector<Step> steps;           // the steps of the form node: header, chunks, windows, insertions
    std::vector<PatchField> patches;   // absolute step indexes (base_step added)
    bool rebuild = false;
};

// The steps of the form node.  `windows` do not overlap; `inserts` go in front of the wave data.  Rebuild when the strategy is AlwaysRebuild, anything is
// inserted, or a window has no in-place layout; any number of windows, in a rebuild a window that has an in-place layout keeps it (unless AlwaysRebuild).
// Failure(Unsupported) as the field path has it: InPlaceOnly and a rebuild (the reason of the last window without an in-place layout in the order the windows
// are passed, else "a new chunk needs room in front of the wave data: it cannot be written in place"), an RF64 or BW64 form
// without a usable ds64 chunk as its first chunk in a rebuild; Failure(LimitExceeded) for a form that grows past 64 bits.  The steps start at the index
// `base_step` of the plan they are appended to.
WavFormSteps lay_out_wav(const FileModel& model, const ByteSource& src, const WavForm& form, const std::vector<iff::Window>& windows, const std::vector<Step>& inserts,
                         size_t base_step, WriteStrategy strategy);

}  // namespace ag4
