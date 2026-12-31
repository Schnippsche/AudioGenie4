// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Where the tags at the start and at the end of a file lie (concept 5.2 "Layout", 7.1): only the headers and footers are looked at, so that
// a reader can start behind a leading tag (a picture inside an ID3v2 tag contains byte pairs that look like frame syncs) and stop in front
// of the trailing ones.  The contents are parsed by the tag codecs (M2.3).

#include "core/limits.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ag4 {

enum class TagKind : uint8_t { Id3v2, Ape, Id3v1, Lyrics3v1, Lyrics3v2 };

struct TagExtent {
    TagKind kind;
    ByteRange range;
};

struct TagExtents {
    std::vector<TagExtent> leading;   // in file order, one directly behind the other from offset 0
    std::vector<TagExtent> trailing;  // in file order, one directly behind the other up to the end of the file
    uint64_t audio_start = 0;         // the end of the last leading tag (0 if there is none)
    uint64_t audio_end = 0;           // the start of the first trailing tag (the file size if there is none)
};

// The length of an ID3v2 tag or an APE tag (with a header) whose first bytes are `header` (at least 32 of them where the file has them),
// or nullopt if they start no such tag.  Used by find_tag_extents and by the probe, which reads only the head of a file.
std::optional<uint64_t> leading_tag_length(std::span<const std::byte> header, TagKind* kind = nullptr);

// At the start: ID3v2 and APE tags with a header (an APE tag may lack its footer: bit 30 of its flags).  At the end: ID3v1 as the last one, APE and
// ID3v2.4 tags by their footers, Lyrics3.
// Throws Failure(LimitExceeded) if the file has more than limits.max_tags_per_file tags (leading and trailing together).  A tag whose
// header is valid but whose size does not fit the file is not used and gets a warning.  Reads the first and the last 16 KB, and a few
// bytes more only where a tag lies outside them.
TagExtents find_tag_extents(const ByteSource& src, const Limits& limits, Diagnostics& diagnostics);

// The tags at the start only, as find_tag_extents finds them (the same rules, limit and warnings); the end of the file is not looked at
// (trailing empty, audio_end = the file size).  For the containers, which look for the tags at their end only behind the container (M2.6a,
// deviation 1).  Reads 32 bytes per tag and once behind the last one.
TagExtents find_leading_tags(const ByteSource& src, const Limits& limits, Diagnostics& diagnostics);

// The tags at the end of the file, as find_tag_extents finds them (the same rules: one directly behind the other up to the end of the
// file), but only those that start at or behind `region_begin` (the end of a RIFF/FORM chunk: deviation 1 of M2.6a); leading empty,
// audio_start = region_begin, audio_end = the start of the first trailing tag (the file size if there is none).  Failure(LimitExceeded)
// if `tags_before` (the tags the file has elsewhere) and the trailing tags together are more than limits.max_tags_per_file.  Reads the last
// 16 KB of the region once, and a few bytes more only where a tag lies outside them; nothing if the region is empty.
TagExtents find_trailing_tags(const ByteSource& src, uint64_t region_begin, const Limits& limits, uint64_t tags_before = 0);

}  // namespace ag4
