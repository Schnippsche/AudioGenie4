// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The ID3v2 serializer of M3 (id3.org: ID3v2.2, ID3v2.3.0 and ID3v2.4.0 structure, and the frames of both): the frames of the new primary tag of an
// MP3 file and the bytes of the tag around them.  The unchanged frames of an existing tag are written back as the exact bytes they had (concept 9),
// the changed and the new ones are made from the EditSet in the version and the encoding of the tag or of the configuration.  The planner
// (write/mpeg_plan, Task 4) decides where the bytes go and how much padding follows; the verifier checks the size limits again.

#include "core/enums.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct Id3v2WriteOptions {
    uint8_t version = 3;                           // 3 or 4: the version of a new tag and of a tag that is written again from ID3v2.2
    Id3v2Encoding encoding = Id3v2Encoding::Utf16; // the encoding of new text frames (URL frames would always be Latin-1)
    uint64_t padding = 4096;                       // the zero bytes the planner appends to a new or rebuilt tag (build_id3v2_frames does not use it)
    bool strict = false;                           // rule 2 of the design 2026-11-04: what would be cut is refused
};

struct Id3v2Built {
    std::vector<std::byte> frames;                 // the frames only: no header, no padding
    std::vector<std::string> warnings;             // frames dropped or changed on the way (each names the frame), values cut
    uint8_t version = 3;                           // the version of the frames: that of the existing tag (3 or 4), else options.version
    bool unchanged = false;                        // build_id3v2_changes: the changes left the frames of the existing tag as they were read; the planner copies the tag
};

// The frames of the primary ID3v2 tag after the edits.  The primary tag is the first ID3v2 tag at the start of the file in `model`; without one a
// new tag is built (its frames are only the edited fields).  Secondary ID3v2 tags are not looked at.
//   - An existing v2.3 or v2.4 tag keeps its version; a v2.2 tag is normalised to options.version (frames renamed, PIC turned into APIC, a frame
//     without an equivalent dropped with a warning that names it).  A tag-wide unsynchronisation is undone and not set again; the extended header
//     and the footer are left out.
//   - Unchanged frames are the bytes of Item::raw (read from `src`).  A field with several candidate frames changes the first one in file order;
//     a removal drops every frame the field is read from.  Track and Disc keep the total of the old value and the other way round.
//   - A value that the encoding cannot hold (Latin-1 above U+00FF), a text with a NUL or invalid UTF-8: Failure(ValueNotRepresentable).
//     A Rating that is no whole number from 0 to 255 too (POPM, id3v2_rating).  Field::None:
//     Failure(InvalidArgument).  A damaged tag (TagInstance::damaged), a v2.2 tag with the compression flag: Failure(Unsupported).  Frames above
//     2^28 - 1 bytes in all, or one frame above the size its version can write: Failure(LimitExceeded).
Id3v2Built build_id3v2_frames(const FileModel& model, const ByteSource& src, const EditSet& edits, const Id3v2WriteOptions& options);

// The frames of `primary` (an ID3v2 TagInstance of the model, at any position - also TagType::Id3v2InContainer, the `id3 ` chunk of a WAV file -
// or nullptr for a new tag) after the edits; otherwise as the function above, which calls this one with the first ID3v2 tag at the start.
Id3v2Built build_id3v2_frames(const TagInstance* primary, const ByteSource& src, const EditSet& edits, const Id3v2WriteOptions& options);

// The frames of `tag` (nullptr: a new tag) after the changes of one tag, in call order; consecutive field edits form one batch, so that Track and
// TrackTotal combine, and an item change stands alone.  The checks of the old tag and the refusals are those of build_id3v2_frames; with options.strict
// (always set by the planner of changes per tag) a date TYER, TDAT and TIME cannot hold is Failure(ValueTooLarge).  A ResolvedBatch (step 6, P2) is one batch of its own,
// written with the rules of build_id3v2_frames without strict (the field path's), whatever options.strict says.  `unchanged`: the frame list after the changes is the one after reading (IDs, flags, bodies): what the format
// would change in a tag written again is not told then, because the tag is not written; `frames` still holds what would be written.
Id3v2Built build_id3v2_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Id3v2WriteOptions& options);

// What names a frame of ag4_set_item_bytes, by the uniqueness rules of the version of the tag (id3.org: ID3v2.3.0 and ID3v2.4.0 frames, Chapter Frame Addendum 1.0):
//   Key            "only one" in a tag; also every declared URL frame without a rule of its own ("only one URL link frame of its kind")
//   Head           fields at the head of the body: language, descriptor, owner, ...
//   OwnerAndSymbol ENCR and GRID: only one with the same owner and only one with the same symbol
//   Url            WOAR and WCOM: "not with the same content"
//   Content        no two identical (LINK, COMR, SIGN), and a frame the version does not define: no rule of the standard, so never another frame's place
enum class Id3v2IdentityRule : uint8_t { Key, Head, OwnerAndSymbol, Url, Content };
Id3v2IdentityRule id3v2_identity_rule(const std::string& key, uint8_t version);

// The ID an ID3v2 frame gets in the tag written: a v2.2 ID its v2.3 name, in a target of v2.4 the renamed frames (TYER to TDRC, TORY to TDOR, IPLS to TIPL).  Nothing for a frame that is dropped on the
// way.  `tag_major`: the version of the tag it stands in; `target`: the version written.
std::optional<std::string> id3v2_written_key(const std::string& key, unsigned tag_major, uint8_t target);

// Whether the version defines the frame: false for a frame of the other version alone (TMOO in ID3v2.3); a frame of no list counts as one of both.
bool id3v2_frame_in_version(std::string_view key, uint8_t version);
// The identity of a frame by the uniqueness rules of ID3v2.3.0 and 2.4.0.  PRIV is never the same here (the caller compares its bytes).  WOAR and WCOM go by their `url`, UFID, POPM,
// GEOB, CHAP and CTOC by the owner, e-mail address, description or element ID, given as `description`.  An empty language finds a COMM or a USLT of any language; a frame goes by
// the name id3v2_written_key gives it.  An opaque item never matches a key whose identity lies in the body: what its body holds is not known.
bool id3v2_same_identity(const Item& item, const std::string& key, const std::string& description, const std::string& language, const std::string& url = {}, unsigned tag_major = 3, uint8_t target = 3);

// Whether build_id3v2_frames with `primary` and `options` accepts this value of the field: false for exactly the refusals of a value (a character the encoding cannot hold, a NUL, invalid UTF-8, a slash in a
// total, a second slash in a number) and of a field it does not write.  The limits of a frame and of a tag are no matter of the value.
bool id3v2_takes_value(Field field, const std::string& value, const TagInstance* primary, const Id3v2WriteOptions& options);

// Header ("ID3", version, revision 0, flags 0, synchsafe size = total_size - 10) + frames + zero bytes up to total_size.  Failure(LimitExceeded)
// when the size field would not fit 28 bits (total_size - 10 > 2^28 - 1), Failure(Internal) when total_size < id3v2_min_size(built).
std::vector<std::byte> finish_id3v2_tag(const Id3v2Built& built, uint64_t total_size);

// A tag at the end of the file (ID3v2.4 structure, chapters 3.4 and 5): header with the footer flag, frames, the footer; padding is not allowed there.
std::vector<std::byte> finish_appended_id3v2_tag(const Id3v2Built& built);

// 10 + frames.size(): the smallest total size of the tag.
uint64_t id3v2_min_size(const Id3v2Built& built) noexcept;

// Failure(LimitExceeded) when the frames of a tag together (without header and padding) exceed the 2^28 - 1 bytes its size field can name.
void id3v2_check_frames_total(uint64_t total);

// The four bytes of a synchsafe integer (7 bits per byte, most significant first); Failure(LimitExceeded) above 2^28 - 1.
std::array<std::byte, 4> id3v2_synchsafe(uint64_t value);

}  // namespace ag4
