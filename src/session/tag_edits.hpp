// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The pending changes of a handle per tag and per item (concept 9, design 2026-11-04): what ag4_save_changes writes.  Not synchronised: it is
// changed and read only inside the exclusive scope of the handle.  Step 6 (plan 2026-11-14-set-field-as-client.md, P1): it is also the journal of the
// general fields: ag4_set_field and ag4_remove_field are kept as segments, each a run of field calls with no call per tag between them, and every change
// per tag gets a sequence number from the same counter, so that the resolver places the general fields among the changes per tag at the save (P6).

#include "config/field_map.hpp"
#include "core/enums.hpp"
#include "session/edit_set.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ag4 {

// SetEntry and RemoveEntry are what a mapped or named field is (config/field_map.hpp): they name no item ID but every item of the entry `key` (and `description`), by the rules
// of tags/mapped_fields.hpp, as the changes before them leave the tag.  Behind SetEntry the tag holds the entry once, with `text`; behind RemoveEntry not at all.
enum class ItemOp : uint8_t { SetText = 1, SetBytes, AppendText, ReplaceText, Remove, AddPicture, SetEntry, RemoveEntry };

// What an AddPicture needs besides the bytes and the description (step 5, P4): the type, the media type and the format the call detected (the codecs
// never detect them again; Unknown for bytes AG4 does not know and for a link), and the size from the image head or from the caller (0 where
// it is not known), the colours of an indexed image from the caller.
struct PictureSpec {
    PictureType type = PictureType::Other;
    std::string mime;
    ImageFormat format = ImageFormat::Unknown;
    uint32_t width = 0, height = 0, depth = 0, colors = 0;
};

struct ItemChange {
    ItemOp op = ItemOp::Remove;
    uint64_t target = 0;                      // the ID of the item: of the model, or provisional for an item this set creates
    std::string key, description, language;   // SetText, SetBytes
    std::string text;                         // SetText, AppendText, ReplaceText
    std::vector<std::byte> bytes;             // SetBytes, AddPicture (the image)
    PictureSpec picture{};                    // AddPicture: key APIC, "Cover Art (<name>)" or PICTURE, description in `description`
    bool withdrawn = false;                   // an AddPicture that was removed again (a tombstone, P3): every codec skips it
    // Step 6: the bytes of a SetBytes or an AddPicture in the resolver's copy of a caller's entry (ResolvedEdits::own): the caller's, not copied at the save;
    // `bytes` is empty then.  Never set in the handle.
    const std::vector<std::byte>* shared_bytes = nullptr;
    std::optional<std::vector<std::string>> values{};   // SetBytes of an ID3v2 text frame: the values the reader finds in the bytes; without it none can be read
    std::vector<std::string> notes{};         // AddPicture: what the save tells in its infos (what was not recognised or left out)
};

// The bytes of an item change: its own, or the caller's that the resolver's copy of the entry points to.
inline const std::vector<std::byte>& bytes_of(const ItemChange& c) noexcept { return c.shared_bytes ? *c.shared_bytes : c.bytes; }

// The role of a batch of the resolver (P2): the values of the primary, of a secondary tag next to it, or a sync of the general fields into a tag.
enum class BatchRole : uint8_t { Primary = 1, Secondary, Sync };

// A batch of general fields that the resolver writes into one tag with the field path's rules (P2).  Only the resolver makes one, at the save; the handle
// never stores one.
struct ResolvedBatch {
    EditSet edits{};                     // the fields of the batch, in the order of their first edit in the set
    EditSet taken{};                     // the edits plus the values the resolver moves from another tag (E1, P1); FLAC moves none
    BatchRole role = BatchRole::Primary;
};

using TagChange = std::variant<FieldEdit, ItemChange, ResolvedBatch>;

struct TagEdit {
    uint64_t tag_id = 0;                // of the model, or provisional for a new tag
    TagType new_type = TagType::None;   // a new tag: its type; None for a tag of the model
    bool removed = false;
    std::vector<TagChange> changes;     // in call order
    std::vector<std::pair<uint64_t, Field>> id3v1_items;   // the provisional IDs of ID3v1 items this set created in a slot without an item
    std::vector<uint64_t> seqs{};       // the sequence number of each change, parallel to `changes` (P1); empty where a test pushes to `changes` directly
};

// Whether the entry of a tag of the model changes nothing: not removed, and every change an AddPicture that was removed again (a tombstone, P3), so that the
// tag is written as if the calls had not been made.  True for an entry without a change too.
bool only_withdrawn(const TagEdit& e) noexcept;

// A run of ag4_set_field and ag4_remove_field calls with no call per tag between them (P1): the EditSet of the run and its sequence number.
struct FieldSegment {
    uint64_t seq = 0;
    EditSet edits{};
};

class TagEdits {
public:
    bool empty() const noexcept { return tags_.empty() && segments_.empty(); }   // no change at all: neither per tag nor of a general field
    bool has_per_tag() const noexcept { return !tags_.empty(); }                   // an entry of a tag: changed, removed or new
    void clear() noexcept {   // also releases every held picture (P15)
        tags_.clear();
        removed_items_.clear();
        holds_.clear();
        held_ = 0;
        segments_.clear();
        field_open_ = false;
        names_.clear();
    }
    // The named fields of the set (config/field_map.hpp): what the numbers from kFirstNamedField on in the segments stand for.
    FieldNames& names() noexcept { return names_; }
    const FieldNames& names() const noexcept { return names_; }
    const std::vector<TagEdit>& tags() const noexcept { return tags_; }
    const TagEdit* find(uint64_t tag_id) const noexcept;
    TagEdit& of(uint64_t tag_id);       // the entry of the tag, made if it has none
    void add_new(uint64_t tag_id, TagType type);
    void remove_tag(uint64_t tag_id);   // its changes go; a new tag disappears; a tag of the model is marked `removed`
    // A change per tag in call order, with the next sequence number; it closes the segment of the general fields (the next field call opens a new one).
    void append(uint64_t tag_id, TagChange change);

    // A set of these entries alone, without general fields: what the resolver of the rules gives the planners.
    static TagEdits of_entries(std::vector<TagEdit> tags) {
        TagEdits out;
        out.tags_ = std::move(tags);
        return out;
    }

    // The journal of the general fields (P1): a field call joins the last segment when no call per tag came after it, else it opens a new segment.
    void set_field(Field f, std::string utf8);
    void remove_field(Field f);
    const std::vector<FieldSegment>& segments() const noexcept { return segments_; }
    // When the field was named last: the sequence number of the segment and the place of the call in it; {0, 0}: never.
    std::pair<uint64_t, uint32_t> last_call(Field f) const noexcept;
    // A whole EditSet as one segment of its own, also an empty one: what the wrappers plan_X_save give the resolver (P4).
    void add_fields(EditSet edits);
    void note_removed_item(uint64_t id);
    bool item_removed(uint64_t id) const noexcept;

    // The memory of the pictures the changes hold (P15): only the image bytes and the description of each AddPicture, not the model and not the values of
    // ag4_set_item_bytes.  hold_picture charges `bytes` for the picture `id` of the tag `tag_id`, Failure(LimitExceeded) when the held bytes would exceed `limit`
    // (MaxMemoryPerHandle of the handle); it is taken before the bytes are copied.  A plain sum, not a MemoryHold: TagEdits is copied and moved (tests), and a
    // MemoryHold keeps a pointer to its counter.
    void hold_picture(uint64_t id, uint64_t tag_id, uint64_t bytes, uint64_t limit);
    void release_picture(uint64_t id) noexcept;
    uint64_t held_picture_bytes() const noexcept { return held_; }

    // P3: the AddPicture of the provisional ID `id` becomes a tombstone (withdrawn, its bytes freed), its hold is released and its ID noted as removed.  False
    // when no live AddPicture has that ID.
    bool withdraw_picture(uint64_t id);

private:
    struct PictureHold {
        uint64_t id = 0;
        uint64_t tag_id = 0;
        uint64_t bytes = 0;
    };
    FieldSegment& open_segment();
    std::vector<TagEdit> tags_;
    std::vector<uint64_t> removed_items_;
    std::vector<PictureHold> holds_;
    uint64_t held_ = 0;
    std::vector<FieldSegment> segments_;
    FieldNames names_;
    uint64_t seq_ = 0;          // the last sequence number given; never reset, so that the numbers of one handle only grow
    bool field_open_ = false;   // the last call was a field call: the next one joins its segment
};

}  // namespace ag4
