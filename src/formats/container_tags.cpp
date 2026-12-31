// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/container_tags.hpp"

#include "abi/guard.hpp"
#include "tags/ape.hpp"
#include "tags/id3v1.hpp"
#include "tags/id3v2_frames.hpp"
#include "tags/lyrics3.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ag4 {

const char* tag_name(TagKind k) {
    switch (k) {
        case TagKind::Id3v2: return "id3v2";
        case TagKind::Ape: return "ape";
        case TagKind::Id3v1: return "id3v1";
        case TagKind::Lyrics3v1: return "lyrics3v1";
        case TagKind::Lyrics3v2: return "lyrics3v2";
    }
    return "tag";
}

std::optional<TagRead> read_tag(const ByteSource& src, const TagExtent& t, TagPosition position, const ReaderOptions& o, Budget& budget,
                                Diagnostics& diagnostics) {
    const uint64_t offset = t.range.offset;
    try {
        if (t.kind == TagKind::Id3v2) {
            Id3v2Read r = read_id3v2(src, offset, t.range.length, o.text_fallback, o.limits, budget, diagnostics);
            r.tag.position = position;
            return TagRead{std::move(r.tag), std::move(r.pictures)};
        }
        // the raw bytes are held until the codec has parsed them (the hold ends with `bytes`)
        const HeldChunk bytes = read_held(src, offset, t.range.length, std::string("the ") + tag_name(t.kind) + " tag", o.limits.max_tag_size, budget);
        const std::span<const std::byte> raw = bytes.chunk.data;
        switch (t.kind) {
            case TagKind::Ape: {
                ApeRead r = read_ape(raw, offset, position, o.text_fallback, o.limits, budget);
                return TagRead{std::move(r.tag), std::move(r.pictures)};
            }
            case TagKind::Id3v1: return TagRead{read_id3v1(raw, offset, o.text_fallback, budget), {}};
            case TagKind::Lyrics3v1: return TagRead{read_lyrics3(raw, offset, false, o.text_fallback, budget), {}};
            case TagKind::Lyrics3v2: return TagRead{read_lyrics3(raw, offset, true, o.text_fallback, budget), {}};
            case TagKind::Id3v2: break;
        }
    } catch (const Failure& e) {
        if (e.status() != AG4_INVALID_STRUCTURE) throw;
        diagnostics.add(Severity::Warning, offset, tag_name(t.kind), std::string("the tag cannot be read: ") + e.what());
    }
    return std::nullopt;
}

// The bytes of the strings are charged where the codec makes them (decode_text_charged and the helpers of the codecs), before the string is
// allocated; counting them here as well would count them twice.
uint64_t item_memory(const Item& i) {
    uint64_t n = memory_bytes<Item>() + memory_bytes<uint64_t>(i.numbers.size());
    n += i.texts.size() * memory_bytes<std::string>();
    for (const Item& c : i.children) n += item_memory(c);
    return n;
}

uint64_t tag_memory(const TagRead& read) {
    uint64_t n = memory_bytes<TagInstance>();
    for (const Item& i : read.tag.items) n += item_memory(i);
    n += read.pictures.size() * memory_bytes<PictureInfo>();
    return n;
}

uint64_t layout_node_memory(std::string_view name) { return memory_bytes<LayoutNode>() + name.size(); }

uint64_t diagnostics_memory(const Diagnostics& diagnostics) {
    uint64_t n = 0;
    for (const Diagnostic& d : diagnostics.entries()) n += memory_bytes<Diagnostic>() + d.structure_path.size() + d.text.size();
    return n;
}

LayoutNode layout_node(Budget& budget, std::string name, ByteRange range, Understanding state, std::vector<LayoutNode> children) {
    budget.memory.add(layout_node_memory(name));
    return LayoutNode{std::move(name), range, state, std::move(children)};
}

void charge_diagnostics(Budget& budget, const Diagnostics& diagnostics) { budget.memory.add(diagnostics_memory(diagnostics)); }

LayoutNode tag_node(const TagExtent& t, const TagInstance* tag, Budget& budget) {
    LayoutNode node = layout_node(budget, tag_name(t.kind), t.range, Understanding::Opaque);
    if (!tag) return node;
    node.state = tag->damaged ? Understanding::Damaged : Understanding::Understood;
    const char* first_gap = t.kind == TagKind::Lyrics3v1 || t.kind == TagKind::Lyrics3v2 ? "LYRICSBEGIN" : "header";
    const char* last_gap = t.kind == TagKind::Id3v2 ? (tag->position == TagPosition::End ? "footer" : "padding") : (t.kind == TagKind::Ape ? "footer" : "end");
    std::vector<const Item*> items;
    for (const Item& i : tag->items) items.push_back(&i);
    std::stable_sort(items.begin(), items.end(), [](const Item* a, const Item* b) { return a->raw.offset < b->raw.offset; });
    uint64_t p = t.range.offset;
    for (const Item* i : items) {
        if (i->raw.length == 0 || i->raw.offset < p || i->raw.end() > t.range.end()) continue;   // overlapping or outside: covered already
        if (i->raw.offset > p)
            node.children.push_back(layout_node(budget, p == t.range.offset ? first_gap : "unused", {p, i->raw.offset - p}, Understanding::Opaque));
        node.children.push_back(layout_node(budget, i->key, i->raw, i->kind == ItemKind::Opaque ? Understanding::Opaque : Understanding::Understood));
        p = i->raw.end();
    }
    if (node.children.empty()) return node;
    if (p < t.range.end()) node.children.push_back(layout_node(budget, last_gap, {p, t.range.end() - p}, Understanding::Opaque));
    return node;
}

void add_tag(FileModel& model, TagRead read, const Limits& limits, Budget& budget) {
    if (model.tags.size() + 1 > limits.max_tags_per_file)
        throw Failure(AG4_LIMIT_EXCEEDED, "the file has more than " + std::to_string(limits.max_tags_per_file) + " tags",
                      static_cast<int64_t>(read.tag.range.offset));
    budget.memory.add(tag_memory(read));
    for (PictureInfo& p : read.pictures) {
        if (model.pictures.size() >= limits.max_pictures_per_file)
            throw Failure(AG4_LIMIT_EXCEEDED, "the file has more than " + std::to_string(limits.max_pictures_per_file) + " pictures");
        p.tag_index = model.tags.size();
        model.pictures.push_back(std::move(p));
    }
    model.tags.push_back(std::move(read.tag));
}

LayoutNode add_extent_tag(FileModel& model, const ByteSource& src, const TagExtent& t, TagPosition position, const ReaderOptions& options,
                          Budget& budget) {
    std::optional<TagRead> r = read_tag(src, t, position, options, budget, model.diagnostics);
    if (!r) return tag_node(t, nullptr, budget);
    add_tag(model, std::move(*r), options.limits, budget);
    return tag_node(t, &model.tags.back(), budget);
}

void add_trailing_tags(FileModel& model, const ByteSource& src, uint64_t form_end, const std::string& form_name, uint64_t tags_before,
                       const ReaderOptions& options, Budget& budget, std::vector<LayoutNode>& file_children) {
    const uint64_t size = src.size();
    if (form_end >= size) return;
    const TagExtents behind = find_trailing_tags(src, form_end, options.limits, tags_before);
    if (behind.audio_end > form_end) {
        model.diagnostics.add(Severity::Info, form_end, form_name,
                              std::to_string(behind.audio_end - form_end) + " bytes behind the " + form_name + " chunk are no tags and are not read");
        file_children.push_back(layout_node(budget, "data behind the container", {form_end, behind.audio_end - form_end}, Understanding::Opaque));
    }
    for (const TagExtent& t : behind.trailing) file_children.push_back(add_extent_tag(model, src, t, TagPosition::End, options, budget));
}

}  // namespace ag4
