// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The four attribute objects of an ASF file (M2.6d, digest docs/formats/asf-sources.md section 5, plan Decisions 1 and 5), each read into one tag
// instance:
//   Content Description Object (3.10)            TagType::AsfContent          five strings, lengths in bytes, no names
//   Extended Content Description Object (3.11)   TagType::AsfExtended         name, type, value (16-bit length); BOOL is 32 bits
//   Metadata Object (4.7)                        TagType::AsfMetadata         stream, name, type, value (32-bit length); BOOL is 16 bits
//   Metadata Library Object (4.8)                TagType::AsfMetadataLibrary  as Metadata with a language index; adds the GUID type
// Text is UTF-16LE, NUL-terminated or not.  Shared by the ASF reader and, later, the writer.

#include "core/budget.hpp"
#include "core/limits.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

enum class AsfAttributeObject : uint8_t { Content, Extended, Metadata, Library };

struct AsfAttributesRead {
    TagInstance tag;
    std::vector<PictureInfo> pictures;   // the WM/Picture attributes; item_index set, tag_index and the IDs by the caller (add_tag)
};

// `payload`: the object behind its 24 header bytes; `object_offset`: the position of the object (its GUID) in the file.  The tag's range is the whole
// object.  The items:
// - Content Description: one Text item per non-empty string, key Title, Author, Copyright, Description or Rating, raw = the string's bytes.
// - the others: one item per attribute, key = the name (UTF-16 to UTF-8, trailing NULs dropped), raw = the record to the end of its value (from the name length in the
//   Extended Content Description Object, from the reserved or language index field in the Metadata and Metadata Library Objects), stream = the stream number (Metadata and Library; 0 = the whole file), language = the RFC 1766 id that the Language List gives for the
//   language index of a Library record (empty without a valid index).  A string is a Text item (texts = {the value}, trailing NULs dropped); a BOOL,
//   WORD, DWORD or QWORD a Number item (numbers = {the value}); a byte array a Binary item whose payload is the value in the file; a GUID a Text
//   item holding the GUID in text form (a warning outside the Metadata Library Object, which alone has the type).  A value whose width does not fit its type (WORD of 3 bytes), an unknown type, and an attribute without a name
//   are Opaque items with a warning.  BOOL in the width of the other objects (2 bytes in the Extended Content Description Object, 4 in the Metadata
//   Objects) is read and reported (the trap of FFmpeg's comment).
// - WM/Picture (a byte array): type, size, MIME type, description, data (asf-sources.md 6; the layout is FFmpeg's, no free primary text states it) is a
//   Picture item (mime, description, numbers = {type}, payload = the data, value_size) with a PictureInfo; a picture type above 20 is PictureType::Other
//   with a warning; data that do not fit, or strings that are not terminated, leave a Binary item with a warning.
// A length that runs past the payload, or fewer records than the count says, ends the walk: the tag is damaged and keeps what it has.  More attributes
// than limits.max_items_per_tag: Failure(AG4_LIMIT_EXCEEDED).  Every string of the items (keys, names, texts, MIME types, descriptions, language ids)
// is charged to `budget.memory` before it is allocated (decode_text_charged): Failure(AG4_LIMIT_EXCEEDED); tag_memory counts none of them again.
AsfAttributesRead read_asf_attributes(AsfAttributeObject which, std::span<const std::byte> payload, uint64_t object_offset,
                                      const std::vector<std::string>& languages, const Limits& limits, Budget& budget, Diagnostics& diagnostics);

}  // namespace ag4
