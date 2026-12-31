// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/flac_layout.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint64_t kHeader = 4;
constexpr uint64_t kMaxBlock = 0xFFFFFF;
constexpr uint8_t kStreamInfo = 0, kPadding = 1, kVorbisComment = 4, kPicture = 6, kInvalid = 127;

RangeKind kind_of_block(uint8_t type) {
    if (type == kPadding) return RangeKind::Padding;
    if (type == kVorbisComment || type == kPicture) return RangeKind::Tag;
    return RangeKind::ContainerMeta;
}

// The blocks from the headers in the source, from the byte behind "fLaC" up to the block with the last flag.
std::vector<FlacChainBlock> read_chain(const ByteSource& src, uint64_t begin) {
    std::vector<FlacChainBlock> blocks;
    uint64_t at = begin;
    for (;;) {
        const Chunk h = read_chunk(src, at, kHeader);
        if (h.data.size() < kHeader) throw Failure(AG4_UNSUPPORTED, "the FLAC metadata blocks run past the end of the file", static_cast<int64_t>(at));
        const uint8_t first = static_cast<uint8_t>(h.data[0]);
        const uint64_t length = (uint64_t{static_cast<uint8_t>(h.data[1])} << 16) | (uint64_t{static_cast<uint8_t>(h.data[2])} << 8) | static_cast<uint8_t>(h.data[3]);
        const uint8_t type = first & 0x7F;
        if (type == kInvalid) throw Failure(AG4_UNSUPPORTED, "a metadata block of the forbidden type 127", static_cast<int64_t>(at));
        if (at + kHeader + length > src.size()) throw Failure(AG4_UNSUPPORTED, "a FLAC metadata block runs past the end of the file", static_cast<int64_t>(at));
        blocks.push_back(FlacChainBlock{type, (first & 0x80) != 0, {at, kHeader + length}});
        at += kHeader + length;
        if (first & 0x80) return blocks;
    }
}

void put_block(Bytes& out, uint8_t type, bool last, const Bytes& payload) {
    out.push_back(static_cast<std::byte>((last ? 0x80u : 0u) | type));
    out.push_back(static_cast<std::byte>((payload.size() >> 16) & 0xFF));
    out.push_back(static_cast<std::byte>((payload.size() >> 8) & 0xFF));
    out.push_back(static_cast<std::byte>(payload.size() & 0xFF));
    out.insert(out.end(), payload.begin(), payload.end());
}

// One rewrite, placed on the chain: the blocks [begin, end) it replaces, and what goes there.
struct Window {
    size_t begin = 0, end = 0;
    ByteRange range;
    const std::vector<FlacContentBlock>* content = nullptr;   // the blocks written there, in order (set by place_window)
    std::optional<uint64_t> padding;                   // the payload size of the PADDING block, or none
    bool in_place = false;
    std::string why;

    bool writes_blocks() const { return !content->empty() || padding.has_value(); }
};

// The size of a block of a content in the new chain: its header and its payload.
uint64_t block_size(const FlacChain& chain, const FlacContentBlock& b) { return b.copy ? chain.blocks[*b.copy].range.length : kHeader + b.payload.size(); }

// The window of a rewrite and its in-place layout, if it has one and may keep it.  `earliest` is the first block the previous window left.
Window place_window(const FlacChain& chain, const FlacRewrite& rewrite, size_t earliest, bool always_rebuild, uint64_t max_padding) {
    const std::vector<FlacChainBlock>& blocks = chain.blocks;
    if (rewrite.first < earliest || rewrite.first > blocks.size() || rewrite.count > blocks.size() - rewrite.first)
        throw Failure(AG4_INTERNAL, "a rewrite of the FLAC chain lies outside the chain, on STREAMINFO or over the window before it");
    bool copies = false;
    size_t next_copy = rewrite.first;   // the copies name blocks of the rewrite in ascending order
    for (const FlacContentBlock& b : rewrite.blocks) {
        if (b.copy) {
            if (*b.copy < next_copy || *b.copy >= rewrite.first + rewrite.count)
                throw Failure(AG4_INTERNAL, "a copied block lies outside its rewrite of the FLAC chain or out of order");
            next_copy = *b.copy + 1;
            copies = true;
            continue;
        }
        if (b.type == kPadding || b.type >= kInvalid) throw Failure(AG4_INTERNAL, "a new FLAC block of the type PADDING or of no valid type");
        if (b.payload.size() > kMaxBlock)
            throw Failure(AG4_INTERNAL, b.type == kVorbisComment ? "the Vorbis comment does not fit the 24-bit size of a FLAC block"
                                                                 : "a new block does not fit the 24-bit size of a FLAC block");
    }

    Window w;
    w.begin = rewrite.first;
    w.end = rewrite.first + rewrite.count;
    while (w.end < blocks.size() && blocks[w.end].type == kPadding) ++w.end;
    const uint64_t window_offset = w.begin < blocks.size() ? blocks[w.begin].range.offset : chain.end;
    const uint64_t window_length = w.end > w.begin ? blocks[w.end - 1].range.end() - window_offset : 0;
    w.range = {window_offset, window_length};
    w.content = &rewrite.blocks;
    if (always_rebuild) return w;

    uint64_t content = 0;   // each block is below 2^24 + 4 bytes, and there are fewer blocks than bytes in the file: no overflow
    for (const FlacContentBlock& b : rewrite.blocks) content += block_size(chain, b);
    if (copies) {   // blocks of the chain move (P12): never in place
        w.why = "the rewrite moves blocks of the FLAC chain (" + std::to_string(content) + " bytes in a window of " + std::to_string(window_length) +
                " bytes): it cannot be written in place";
        return w;
    }
    if (content == window_length) {
        w.in_place = true;
        return w;
    }
    if (content + kHeader <= window_length && window_length - content - kHeader <= max_padding) {
        w.in_place = true;
        w.padding = window_length - content - kHeader;
        return w;
    }
    const bool one_comment = rewrite.blocks.size() == 1 && rewrite.blocks.front().type == kVorbisComment;
    if (one_comment)   // the message of the field path, also for a comment that fits but would leave more than MaxPadding
        w.why = "the new Vorbis comment of " + std::to_string(content) + " bytes does not fit the " + std::to_string(window_length) +
                " bytes of the comment and its padding: it cannot be written in place";
    else if (!rewrite.blocks.empty())
        w.why = "the new blocks of " + std::to_string(content) + " bytes do not fit the " + std::to_string(window_length) +
                " bytes of the blocks they replace and the padding behind them: they cannot be written in place";
    else               // a removal: the window is not empty here (content == window_length is in place), so it holds a block header
        w.why = "the removal of " + std::to_string(window_length) + " bytes of blocks would leave a padding block of " + std::to_string(window_length - kHeader) +
                " bytes, more than the MaxPadding of " + std::to_string(max_padding) + ": it cannot be written in place";
    return w;
}

// The steps of a copied block; a stored flag that is wrong in the new chain is corrected in an Emit of the header (P6).
void put_copied(std::vector<Step>& steps, const ByteSource& src, const FlacChainBlock& b, bool final_in_chain) {
    if (b.last == final_in_chain) {
        steps.push_back(copy_step(b.range, kind_of_block(b.type)));
        return;
    }
    const Chunk h = read_chunk(src, b.range.offset, kHeader);
    Bytes header(h.data.begin(), h.data.end());
    header[0] = (header[0] & std::byte{0x7F}) | (final_in_chain ? std::byte{0x80} : std::byte{0});
    steps.push_back(emit_step({b.range.offset, kHeader}, RangeKind::ContainerMeta, std::move(header)));
    if (b.range.length > kHeader) steps.push_back(copy_step({b.range.offset + kHeader, b.range.length - kHeader}, kind_of_block(b.type)));
}

// The steps of a window whose flag is known, in the order of the original.  A copied block is copied where it stands; the bytes of the window in front
// of it that are not copied are superseded by the new blocks in front of it, or Removed.  The new blocks behind the last copy and the PADDING block
// supersede the rest of the window.  Nothing at all for a window that neither had nor gets bytes.
void put_window(std::vector<Step>& steps, const ByteSource& src, const FlacChain& chain, const Window& w, bool final_in_chain) {
    uint64_t at = w.range.offset;
    Bytes bytes;
    bool tag_bytes = false;   // the bytes hold a block that is not PADDING
    const auto flush = [&](uint64_t upto) {
        const ByteRange superseded{at, upto - at};
        if (!bytes.empty()) steps.push_back(emit_step(superseded, tag_bytes ? RangeKind::Tag : RangeKind::Padding, std::move(bytes)));
        else if (superseded.length > 0) steps.push_back(removed_step(superseded, RangeKind::Tag, "the blocks of a removed tag, without padding in their place"));
        bytes.clear();
        tag_bytes = false;
        at = upto;
    };
    const std::vector<FlacContentBlock>& content = *w.content;
    for (size_t k = 0; k < content.size(); ++k) {
        const bool last = final_in_chain && k + 1 == content.size() && !w.padding;
        const FlacContentBlock& b = content[k];
        if (b.copy) {
            const FlacChainBlock& copied = chain.blocks[*b.copy];
            flush(copied.range.offset);
            put_copied(steps, src, copied, last);
            at = copied.range.end();
            continue;
        }
        put_block(bytes, b.type, last, b.payload);
        tag_bytes = true;
    }
    if (w.padding) put_block(bytes, kPadding, final_in_chain, Bytes(static_cast<size_t>(*w.padding), std::byte{0}));
    flush(w.range.end());
}

}  // namespace

FlacContentBlock new_flac_block(uint8_t type, std::vector<std::byte> payload) {
    FlacContentBlock b;
    b.type = type;
    b.payload = std::move(payload);
    return b;
}

FlacContentBlock copied_flac_block(size_t index) {
    FlacContentBlock b;
    b.copy = index;
    return b;
}

FlacChain read_flac_chain(const FileModel&, const std::vector<LayoutNode>& regions, const ByteSource& src) {
    FlacChain chain;
    for (const LayoutNode& n : regions)
        if (n.name == "fLaC") {
            chain.marker = &n;
            break;
        }
    if (!chain.marker) throw Failure(AG4_INTERNAL, "the layout of the FLAC file has no fLaC marker");
    chain.blocks = read_chain(src, chain.marker->range.end());
    chain.end = chain.blocks.back().range.end();
    const bool frames_follow = std::any_of(regions.begin(), regions.end(), [&](const LayoutNode& n) { return n.name == "audio" && n.range.offset == chain.end; });
    if (!frames_follow) throw Failure(AG4_UNSUPPORTED, "no audio frames follow the FLAC metadata blocks: nothing can be protected", static_cast<int64_t>(chain.end));
    if (chain.blocks.front().type != kStreamInfo) throw Failure(AG4_UNSUPPORTED, "the first metadata block is not STREAMINFO");
    return chain;
}

FlacChainSteps lay_out_flac(const ByteSource& src, const FlacChain& chain, const std::vector<FlacRewrite>& rewrites, const ConfigValues& config) {
    const auto strategy = config.get_enum<WriteStrategy>(AG4_OPT_WRITE);
    const uint64_t max_padding = std::min(static_cast<uint64_t>(config.get_int(AG4_OPT_MAX_PADDING)), kMaxBlock);

    FlacChainSteps out;
    std::vector<Window> windows;
    size_t earliest = 1;   // STREAMINFO stays
    for (const FlacRewrite& rewrite : rewrites) {
        Window w = place_window(chain, rewrite, earliest, strategy == WriteStrategy::AlwaysRebuild, max_padding);
        earliest = w.end;
        windows.push_back(std::move(w));
    }

    // The boundary rule of P12, on the planned chain: the end of a window never puts a PICTURE block directly in front of a PICTURE block, which would join
    // two runs of PICTURE blocks into one tag.  A rebuilt window gets a PADDING block of PaddingFlac when that is not 0 (applied below).
    const std::vector<FlacChainBlock>& blocks = chain.blocks;
    const uint64_t option_padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_FLAC));
    const auto pads = [&](const Window& w) { return w.padding.has_value() || (!w.in_place && option_padding > 0); };
    const auto type_of = [&](const FlacContentBlock& b) { return b.copy ? blocks[*b.copy].type : b.type; };
    const auto first_written = [&](const Window& w) -> std::optional<uint8_t> {
        if (!w.content->empty()) return type_of(w.content->front());
        if (pads(w)) return kPadding;
        return std::nullopt;
    };
    const auto last_written = [&](const Window& w) -> std::optional<uint8_t> {
        if (pads(w)) return kPadding;
        if (!w.content->empty()) return type_of(w.content->back());
        return std::nullopt;
    };
    // the type of the first block behind window k; none at the end of the chain, or where a rebuilt window that writes nothing follows (it decides at
    // its own end)
    const auto first_behind = [&](size_t k) -> std::optional<uint8_t> {
        size_t at = windows[k].end, n = k + 1;
        for (; n < windows.size() && windows[n].begin == at; ++n) {
            if (const auto t = first_written(windows[n])) return t;
            if (!windows[n].in_place) return std::nullopt;
            at = windows[n].end;
        }
        return at < blocks.size() ? std::optional<uint8_t>(blocks[at].type) : std::nullopt;
    };
    // the type of the last block up to the end of window k; STREAMINFO is never in a window, so there is one
    const auto last_up_to = [&](size_t k) -> uint8_t {
        if (const auto t = last_written(windows[k])) return *t;
        size_t at = windows[k].begin, n = k;
        for (; n > 0 && windows[n - 1].end == at; --n) {
            if (const auto t = last_written(windows[n - 1])) return *t;
            at = windows[n - 1].begin;
        }
        return blocks[at - 1].type;
    };
    for (size_t k = 0; k < windows.size(); ++k) {   // an in-place layout that would join two runs is none
        Window& w = windows[k];
        if (w.in_place && !w.padding && !w.content->empty() && type_of(w.content->back()) == kPicture && first_behind(k) == kPicture) {
            w.in_place = false;
            w.why = "the new blocks would end in a PICTURE block directly in front of a PICTURE block of another run, which would join the two runs: "
                    "they cannot be written in place";
        }
    }
    for (const Window& w : windows)
        if (!w.in_place) {
            out.in_place = false;
            if (out.why.empty()) out.why = w.why;
        }
    if (!out.in_place && strategy == WriteStrategy::InPlaceOnly) return out;   // no steps: the caller refuses the save, before the option below is looked at

    if (!out.in_place) {
        for (Window& w : windows) {
            if (w.in_place) continue;
            if (option_padding > kMaxBlock) throw Failure(AG4_LIMIT_EXCEEDED, "the padding of " + std::to_string(option_padding) + " bytes does not fit the 24-bit size of a FLAC block");
            if (option_padding > 0) w.padding = option_padding;
        }
    }
    for (size_t k = 0; k < windows.size(); ++k) {   // a rebuilt window without padding between two runs keeps them apart with an empty PADDING block
        Window& w = windows[k];
        if (!w.in_place && !w.padding && last_up_to(k) == kPicture && first_behind(k) == kPicture) w.padding = 0;
    }

    // the new chain in order: copied blocks and windows
    struct Piece {
        const FlacChainBlock* block;
        const Window* window;
    };
    std::vector<Piece> pieces;
    size_t next = 0;
    for (const Window& w : windows) {
        for (; next < w.begin; ++next) pieces.push_back({&blocks[next], nullptr});
        pieces.push_back({nullptr, &w});
        next = w.end;
    }
    for (; next < blocks.size(); ++next) pieces.push_back({&blocks[next], nullptr});

    // exactly the final block of the new chain carries the last flag; STREAMINFO is never in a window, so a block is always left
    size_t final_piece = pieces.size() - 1;
    while (pieces[final_piece].window && !pieces[final_piece].window->writes_blocks()) --final_piece;

    out.steps.push_back(copy_step(chain.marker->range, RangeKind::ContainerMeta));
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (pieces[i].window) put_window(out.steps, src, chain, *pieces[i].window, i == final_piece);
        else put_copied(out.steps, src, *pieces[i].block, i == final_piece);
    }
    return out;
}

}  // namespace ag4
