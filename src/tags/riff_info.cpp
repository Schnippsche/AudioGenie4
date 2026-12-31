// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/riff_info.hpp"

#include "abi/guard.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace ag4 {
namespace {

std::string id_string(const std::array<char, 4>& id) { return std::string(id.data(), 4); }

std::span<const std::byte> up_to_nul(std::span<const std::byte> b) {
    size_t n = 0;
    while (n < b.size() && b[n] != std::byte{0}) ++n;
    return b.first(n);
}

// A value of the AIFF text, cut at its first NUL (A2).  The bytes cut off are charged to the memory budget as the text would be: read_held bounds each chunk, only these
// charges bound their sum over the chunks of a file (MaxMemoryPerHandle), and the writer has to read them again.
std::span<const std::byte> aiff_value(std::span<const std::byte> b, Budget& budget) {
    const std::span<const std::byte> value = up_to_nul(b);
    budget.memory.add(b.size() - value.size());
    return value;
}

uint32_t be16(std::span<const std::byte> b, size_t at) {
    return (static_cast<uint32_t>(b[at]) << 8) | static_cast<uint32_t>(b[at + 1]);
}

uint64_t be32(std::span<const std::byte> b, size_t at) {
    return (static_cast<uint64_t>(b[at]) << 24) | (static_cast<uint64_t>(b[at + 1]) << 16) | (static_cast<uint64_t>(b[at + 2]) << 8) |
           static_cast<uint64_t>(b[at + 3]);
}

bool aiff_text_id(const std::array<char, 4>& id) {
    const std::string s = id_string(id);
    return s == "NAME" || s == "AUTH" || s == "(c) " || s == "ANNO" || s == "COMT";
}

}  // namespace

Encoding info_encoding(std::optional<uint16_t> cset_code_page, uint64_t position, Diagnostics& diagnostics) {
    if (!cset_code_page) return Encoding::Fallback;
    if (const std::optional<Encoding> e = code_page_encoding(*cset_code_page)) return *e;
    diagnostics.add(Severity::Warning, position, "CSET",
                    "code page " + std::to_string(*cset_code_page) + " of the CSET chunk is not supported: the text is read as ISO 8859-1");
    return Encoding::Latin1;
}

TagInstance read_riff_info(const ByteSource& src, const RiffChunk& list, ChunkOrder order, Encoding encoding, const Limits& limits, Budget& budget,
                           Diagnostics& diagnostics) {
    TagInstance t;
    t.type = TagType::RiffInfo;
    t.position = TagPosition::Inside;
    t.range = {list.header.offset, list.payload.end() - list.header.offset};
    if (list.payload.length < 4) {
        t.damaged = true;
        diagnostics.add(Severity::Warning, list.payload.offset, "LIST/INFO", "the LIST chunk is too short for its list type");
        return t;
    }
    const uint64_t base = list.payload.offset + 4;
    const uint64_t length = list.payload.length - 4;
    const HeldChunk held = read_held(src, base, length, "the INFO list", limits.max_tag_size, budget);   // held while the list is parsed
    const Chunk& body = held.chunk;
    const MemorySource mem(body.data);
    const ChunkWalk walk = walk_chunks(mem, 0, length, order, ChunkAlphabet::Iff, limits.max_items_per_tag, budget);

    for (const RiffChunk& c : walk.chunks) {
        Item i;
        budget.memory.add(4);   // the key
        i.key = id_string(c.id);
        i.kind = ItemKind::Text;
        i.raw = {base + c.header.offset, 8 + c.payload.length};
        const std::span<const std::byte> value =
            up_to_nul(std::span<const std::byte>(body.data).subspan(static_cast<size_t>(c.payload.offset), static_cast<size_t>(c.payload.length)));
        if (encoding == Encoding::Fallback) {   // no CSET
            UndeclaredText text = decode_undeclared_charged(value, Encoding::Latin1, TextFallback::Latin1, false, budget);
            i.encoding = text.encoding;
            i.texts.push_back(std::move(text.utf8));
        } else {
            i.encoding = encoding;
            i.texts.push_back(decode_text_charged(value, encoding, TextFallback::Latin1, budget).utf8);
        }
        t.items.push_back(std::move(i));
        if (c.clamped) {
            t.damaged = true;
            diagnostics.add(Severity::Warning, base + c.header.offset, "LIST/INFO/" + id_string(c.id),
                            "the subchunk runs past the end of the list and is cut there");
        }
    }
    if (walk.stopped_early) {
        t.damaged = true;
        diagnostics.add(Severity::Warning, base + walk.end, "LIST/INFO", "the bytes behind the last subchunk of the list are no chunk");
    }
    return t;
}

TagInstance read_aiff_text(const ByteSource& src, std::span<const RiffChunk> chunks, TextFallback fallback, const Limits& limits, Budget& budget,
                           Diagnostics& diagnostics) {
    TagInstance t;
    t.type = TagType::AiffText;
    t.position = TagPosition::Inside;
    bool any = false;
    uint64_t first = 0;
    uint64_t last_end = 0;
    for (const RiffChunk& c : chunks) {
        if (!aiff_text_id(c.id)) continue;
        if (!any) first = c.header.offset;
        any = true;
        last_end = std::max(last_end, c.payload.end());
        const std::string id = id_string(c.id);
        const HeldChunk held = read_held(src, c.payload.offset, c.payload.length, id, limits.max_tag_size, budget);   // held while the chunk is parsed
        const std::span<const std::byte> p(held.chunk.data);
        if (c.clamped) {
            t.damaged = true;
            diagnostics.add(Severity::Warning, c.header.offset, id, "the chunk runs past the end of its container and is cut there");
        }
        if (id != "COMT") {
            require_within(t.items.size() + 1, limits.max_items_per_tag, "the number of items of the AIFF text");
            Item i;
            budget.memory.add(id.size());   // the key
            i.key = id;
            i.kind = ItemKind::Text;
            i.raw = {c.header.offset, 8 + c.payload.length};
            UndeclaredText text = decode_undeclared_charged(aiff_value(p, budget), Encoding::Fallback, fallback, false, budget);
            i.encoding = text.encoding;
            i.texts.push_back(std::move(text.utf8));
            t.items.push_back(std::move(i));
            continue;
        }
        // COMT: numComments (UWORD), then per comment timeStamp (ULONG), marker (short), count (UWORD), the text, a pad byte if count is odd
        if (p.size() < 2) {
            t.damaged = true;
            diagnostics.add(Severity::Warning, c.payload.offset, id, "the COMT chunk is too short for its comment count");
            continue;
        }
        const uint32_t declared = be16(p, 0);
        size_t pos = 2;
        for (uint32_t k = 0; k < declared; ++k) {
            const uint64_t at = c.payload.offset + pos;
            if (p.size() - pos < 8) {
                t.damaged = true;
                diagnostics.add(Severity::Warning, at, id, "the COMT chunk holds fewer comments than it declares");
                break;
            }
            const size_t count = be16(p, pos + 6);
            if (count > p.size() - pos - 8) {
                t.damaged = true;
                diagnostics.add(Severity::Warning, at, id, "a comment runs past the end of the COMT chunk");
                break;
            }
            require_within(t.items.size() + 1, limits.max_items_per_tag, "the number of items of the AIFF text");
            Item i;
            budget.memory.add(id.size());   // the key
            i.key = id;
            i.kind = ItemKind::Comment;
            i.raw = {at, 8 + count};
            i.numbers = {be32(p, pos), be16(p, pos + 4)};
            UndeclaredText text = decode_undeclared_charged(aiff_value(p.subspan(pos + 8, count), budget), Encoding::Fallback, fallback, false, budget);
            i.encoding = text.encoding;
            i.texts.push_back(std::move(text.utf8));
            t.items.push_back(std::move(i));
            pos += 8 + count + (count & 1u);
            if (pos > p.size()) pos = p.size();   // a missing pad byte at the very end is no damage
        }
    }
    if (any) t.range = {first, last_end - first};
    return t;
}

}  // namespace ag4
