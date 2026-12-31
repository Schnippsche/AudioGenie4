// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Whether a kind of tag has a place for a general field, and whether a value fits there, as far as that can be said without the tag: asked by the calls per tag, and by the
// resolver of the rules (write/resolve_rules.*).

#include "core/enums.hpp"

#include <cstdint>
#include <string>

namespace ag4 {

// What every call that would write a Lyrics3 tag answers (Unsupported; owner, 2026-12-27: the format is read, its writing is left out).
inline constexpr const char* kLyrics3NotWritten = "Lyrics3 tags are read and can be removed, not written: use the field Lyrics of an ID3v2 or APE tag";

struct TagFlavour {
    uint8_t id3v2_version = 3;      // the version the frames are written in
    uint32_t ape_version = 2000;
    bool opus = false;              // the comment of an Opus stream
    TextFallback fallback = TextFallback::Windows1252;   // of an ID3v1 tag
};

// Failure(Unsupported): no place for the field; ValueNotRepresentable, ValueTooLarge or InvalidArgument: the value does not fit.  `value` null: a removal.
void check_field_of_tag(TagType type, const TagFlavour& flavour, Field field, const std::string* value);

// The same for a removal, as an answer.
bool tag_has_place(TagType type, const TagFlavour& flavour, Field field);

}  // namespace ag4
