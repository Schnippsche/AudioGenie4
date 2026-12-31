// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The metadata block chain of a native FLAC file as a layout (RFC 9639 8.1): read from the block headers behind the fLaC node, and laid out again
// with some of its blocks rewritten.  Shared by the field path (plan_flac_save) and the changes per tag (plan_flac_tags); no policy.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

struct FlacChainBlock {
    uint8_t type = 0;
    bool last = false;
    ByteRange range;   // header and payload
};

struct FlacChain {
    const LayoutNode* marker = nullptr;   // the fLaC node of the regions
    std::vector<FlacChainBlock> blocks;        // from STREAMINFO to the block with the last flag
    uint64_t end = 0;                     // behind the last block: the first frame
};

// The chain, and the refusals the field path has today, with its messages: no fLaC node (Internal); a block of type 127, a block past the end of
// the file, no audio frames behind the chain, a first block that is not STREAMINFO (Unsupported).
FlacChain read_flac_chain(const FileModel& model, const std::vector<LayoutNode>& regions, const ByteSource& src);

// One block of the content of a rewrite (P14 of the pictures plan): a new block, its type and payload, or a copy of a block of the chain.
struct FlacContentBlock {
    uint8_t type = 0;                     // a new block: its type (not PADDING, which the layout adds itself)
    std::vector<std::byte> payload{};     // a new block: its payload, at most 0xFFFFFF bytes
    std::optional<size_t> copy{};         // set: a copy of this block of the chain, header and payload, from the blocks the rewrite replaces
};

FlacContentBlock new_flac_block(uint8_t type, std::vector<std::byte> payload);
FlacContentBlock copied_flac_block(size_t index);

// One rewritten part of the chain: the blocks [first, first + count) and the PADDING run directly behind them (count 0: an insertion in front of
// block `first`, over the PADDING run that starts there), replaced by `blocks` in their order.
struct FlacRewrite {
    size_t first = 0;
    size_t count = 0;
    std::vector<FlacContentBlock> blocks{};   // the content written there; empty: the window becomes room.  A copy names a block of [first, first + count),
                                       // in ascending order of the chain
};

struct FlacChainSteps {
    std::vector<Step> steps;   // the steps of the fLaC node: the marker, then the chain
    bool in_place = true;      // every window kept its in-place layout
    std::string why;           // the reason of the first window that did not; empty under AlwaysRebuild, where no reason is needed
};

// The steps of the fLaC node.  `rewrites` in chain order, not overlapping.  A window keeps its in-place layout when it copies no block and its content C
// (the sum of 4 + payload of its blocks, 0 for none) and its length W have C == W, or C + 4 <= W and W - C - 4 <= MaxPadding (one PADDING block of
// W - C - 4); otherwise, and always under AlwaysRebuild, it gets its content and a PADDING block of PaddingFlac (none for 0) (P5, P12).  `in_place` is
// whether every window kept its layout.  A copied block is a Copy step of its bytes; the blocks of a window that are not copied are superseded by the
// Emit of its new blocks and its PADDING block, or Removed.
// The boundary rule of P12, decided on the planned chain: the end of a window never puts a PICTURE block directly in front of a PICTURE block (two runs
// would read as one tag).  An in-place layout without a PADDING block whose content ends in a PICTURE block followed by one is no in-place layout; a
// rebuilt window without a PADDING block whose last block (its own, or the one in front of it) is a PICTURE block followed by one gets an empty PADDING
// block (4 bytes).  A rebuilt window that writes nothing leaves the decision to its own end.
// Exactly the final block of the new chain carries the last flag: a copied block whose stored flag differs gets an Emit of its 4 header bytes (P6).
// Failure(LimitExceeded) for a PaddingFlac above 0xFFFFFF when a window needs it.  InPlaceOnly and a window that keeps no in-place layout: in_place false and
// why set, no steps at all and no check of PaddingFlac; the caller refuses the save (with no steps; the marker is a step otherwise).
// A window outside the chain, on STREAMINFO or over the window before it, a new block above 0xFFFFFF bytes or of type PADDING, a copy outside the blocks
// of its rewrite or out of order: Failure(Internal).
FlacChainSteps lay_out_flac(const ByteSource& src, const FlacChain& chain, const std::vector<FlacRewrite>& rewrites, const ConfigValues& config);

}  // namespace ag4
