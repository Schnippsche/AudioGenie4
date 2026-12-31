// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What the readers of the containers share about tags (M2.6a, moved out of the MPEG reader unchanged): the reading of one tag extent by its
// codec, the layout node of a tag, the adding of a read tag with its pictures to the model, and the tags behind a RIFF/FORM chunk.  And what
// every reader charges to budget.memory (MaxMemoryPerHandle, concept 7.1; the estimates of core/budget.hpp memory_bytes): the tags with their
// items and pictures (add_tag), the layout nodes (layout_node, tag_node) and the diagnostics (charge_diagnostics).

#include "core/budget.hpp"
#include "formats/reader_options.hpp"
#include "formats/tag_extents.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct TagRead {
    TagInstance tag;
    std::vector<PictureInfo> pictures;
};

// "id3v2", "ape", "id3v1", "lyrics3v1", "lyrics3v2": the name of a tag in the layout and in diagnostics.
const char* tag_name(TagKind k);

// The tag of an extent read by its codec, or nothing (a diagnostic) if the codec finds its bytes invalid.  The raw bytes of the tag are held on
// budget.memory (read_held) for as long as the codec parses them, and the codec charges the strings it keeps (decode_text_charged):
// Failure(LimitExceeded) before anything is allocated that does not fit.
std::optional<TagRead> read_tag(const ByteSource& src, const TagExtent& t, TagPosition position, const ReaderOptions& o, Budget& budget,
                                Diagnostics& diagnostics);

// ---- the memory of the analysis (budget.memory)

// The estimates: an item with its key, description, language, MIME type, texts, numbers and children; a read tag with its items and its
// pictures (each with its MIME type and description); a layout node with its name (its children are charged where they are made); the
// diagnostics kept (each with its path and text).  The bytes of the strings of the items and pictures (key, description, language, MIME type, texts)
// are not counted: every codec charges them to budget.memory when it makes them (decode_text_charged, concept 7.1), before the string is
// allocated; the object sizes, the numbers and the sizes of the string objects are counted.
uint64_t item_memory(const Item& item);
uint64_t tag_memory(const TagRead& read);
uint64_t layout_node_memory(std::string_view name);
uint64_t diagnostics_memory(const Diagnostics& diagnostics);

// A layout node, charged to budget.memory (layout_node_memory) before it is made: every reader makes the nodes that grow with the input
// through this function, chunk_leaf/chunk_with_parts (riff_layout.hpp) or tag_node.
LayoutNode layout_node(Budget& budget, std::string name, ByteRange range, Understanding state, std::vector<LayoutNode> children = {});

// The diagnostics (at most Diagnostics::kMaxEntries, whose texts may hold keys from the file) are charged once, when the reader has finished.
void charge_diagnostics(Budget& budget, const Diagnostics& diagnostics);

// ---- the tags

// The layout node of a tag: its items (the top level; the subframes of a chapter lie inside their item) and the bytes between them, so that
// the children cover the tag.  Without a tag (its codec could not read it): one opaque leaf.  The nodes are charged to budget.memory.
LayoutNode tag_node(const TagExtent& t, const TagInstance* tag, Budget& budget);

// Appends a read tag to model.tags and its pictures to model.pictures (with tag_index set).  The tag is charged to budget.memory (tag_memory)
// before it is kept: Failure(LimitExceeded) beyond limits.max_memory_per_handle, when the file would have more than limits.max_tags_per_file
// tags (the one place that counts the tags of the readers) and when the pictures of the file would exceed limits.max_pictures_per_file.  The tag is model.tags.back() afterwards.
void add_tag(FileModel& model, TagRead read, const Limits& limits, Budget& budget);

// read_tag, then add_tag if the codec read it; returns the layout node of the extent (tag_node).
LayoutNode add_extent_tag(FileModel& model, const ByteSource& src, const TagExtent& t, TagPosition position, const ReaderOptions& options,
                          Budget& budget);

// The bytes behind a RIFF/FORM chunk that ends at `form_end` (deviation 1 of M2.6a): the trailing tags there (find_trailing_tags, never one
// that starts inside the form; `tags_before` = the tags in front of and inside the form, for limits.max_tags_per_file) are read with
// add_extent_tag (TagPosition::End); the bytes between the form and the first of them are one opaque leaf "data behind the container" with
// an info diagnostic.  Appends the layout nodes to `file_children` in file order.  Nothing if the form ends with the file.
void add_trailing_tags(FileModel& model, const ByteSource& src, uint64_t form_end, const std::string& form_name, uint64_t tags_before,
                       const ReaderOptions& options, Budget& budget, std::vector<LayoutNode>& file_children);

}  // namespace ag4
