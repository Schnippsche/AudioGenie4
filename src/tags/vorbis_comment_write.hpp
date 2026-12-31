// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The Vorbis comment as a writer (M4, FLAC): the payload of a VORBIS_COMMENT block from the comment of the model and the edits (RFC 9639 8.6, the Xiph
// comment specification: a vendor string, a field count and the fields, all lengths 32 bit little endian).  The inverse of the read map vorbis_field in
// fields.cpp: an edited field is written under the canonical name of Picard's map and the other names the read map accepts for it are dropped (owner,
// 2026-10-30); the vendor string and every unchanged field are copied byte for byte (raw), so that nothing the library does not understand changes.
// The fields that carry pictures (METADATA_BLOCK_PICTURE, COVERART) are fields like any other for the text calls, whatever their value: a value that is no
// picture reads back as text (the caller decides, A7).  No field goes that the caller did not name (B1).

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

struct VorbisCommentBuilt {
    std::vector<std::byte> body;          // vendor, field count, fields: the payload of a VORBIS_COMMENT block
    std::vector<std::string> infos;       // "the field YEAR was replaced by DATE", ...
    std::vector<std::string> warnings;    // P2
    bool unchanged = false;               // vendor and fields as they were read: the planner copies the block
};

// Canonical name first, then the aliases the read map accepts; empty for a field that is not written (None).
// `opus`: in an Opus stream, where the gain has the names of RFC 7845 (r128_gain.hpp) and the ReplayGain names are replaced by them.
std::vector<std::string> vorbis_names(Field field, bool opus = false);

// The field name of the Vorbis comment specification: one or more bytes from 0x20 to 0x7D, not '='.
bool vorbis_valid_key(std::string_view key);

// The comment of `tag` (nullptr: a new comment, vendor "AudioGenie4 <major.minor.patch>") after the changes per tag, in call order (P1, P2, P4, Q3,
// Q4, Q11); each change applies to the entries as the changes before it left them, and a run of FieldEdit is one batch whose old values are the ones
// the comment has when the batch starts: Year and Date are one slot, the later call wins (D1), and a batch neither finds nor drops an Opaque field of its names
// (it can only be removed by its ID).  A text change takes a field of kind Picture like a text.  A removed COVERART whose COVERARTMIME (of the same rank, as
// the reader pairs them) stays in the result gives one info.  An unchanged field is its raw bytes.  Failure(LimitExceeded) for more fields than limits.max_items_per_tag,
// a body above limits.max_tag_size or above 0xFFFFFF (P9); Failure(Unsupported) for a damaged tag, a text change of an Opaque
// item (P3), the removal or append of the vendor, P4; Failure(InvalidArgument) for Field::None, the slash rules and an invalid
// key; Failure(Internal) for a target that names no item.  A batch of the resolver (ResolvedBatch, step 6) is applied with the field path's rules, as
// build_vorbis_comment applies its edits, to the entries as the changes before it left them.
// `place`: a FLAC block (its size has 24 bits, and its pictures stand in blocks of their own), or the packet of an Ogg stream (Vorbis, Opus, Speex), where an added
// picture is a field METADATA_BLOCK_PICTURE, the base64 of a FLAC picture block (Xiph wiki "VorbisComment", Cover art), and only MaxTagSize limits.
// FlacPacket: the comment packet of a FLAC stream in Ogg, whose size has 24 bits too, but where most programs look for pictures in the comment alone.
enum class VorbisPlace { FlacBlock, FlacPacket, Packet };
VorbisCommentBuilt build_vorbis_comment_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Limits& limits,
                                                VorbisPlace place = VorbisPlace::FlacBlock, bool opus = false);

// One live field of the comment after the changes so far: every ID that reaches it (an item ID of the model, the targets of the calls that made or found it;
// none for a field an append made), its name as stored and its kind.
struct VorbisLiveEntry {
    std::vector<uint64_t> ids;
    std::string name;
    ItemKind kind = ItemKind::Text;
};

// The fields of the comment, in comment order, as the changes (in call order) leave them: the fields build_vorbis_comment_changes would write, from the model and
// the changes alone (no source, no I/O, no limits).  A failure means that the changes are refused at the save too (P4, a damaged comment, an ID that names nothing).
std::vector<VorbisLiveEntry> vorbis_live_entries(const TagInstance* tag, const std::vector<TagChange>& changes, bool opus = false);

// The IDs of the fields the reader will take for pictures after the changes: METADATA_BLOCK_PICTURE and COVERART fields whose value it can decode.
std::vector<uint64_t> vorbis_picture_items(const TagInstance* tag, const std::vector<TagChange>& changes, const Limits& limits);

// The field path: the edits as one batch and no limit but the 24 bits of a FLAC block; the bytes as before (Date wins over Year; a stored field without "=" counts
// as a field of its name).
VorbisCommentBuilt build_vorbis_comment(const TagInstance* tag, const ByteSource& src, const EditSet& edits);

}  // namespace ag4
