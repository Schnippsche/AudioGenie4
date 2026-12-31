// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The reader of ASF / WMA (M2.6d): the Microsoft ASF specification revision 01.20.03 (docs/formats/asf-sources.md), as a pure function of a
// ByteSource and the ReaderOptions like read_flac.  The rules it follows, and what it does with input the specification does not define, are
// those of the plan for M2.6d ("The specifications", "Decisions" 1 to 7): the Header Object with its children and the Header Extension Object, the
// four attribute objects as tags (AsfContent, AsfExtended, AsfMetadata, AsfMetadataLibrary), the audio properties from the first audio stream's
// WAVEFORMATEX, the duration from the play duration of File Properties minus the preroll (not exact), the audio range as the Data Object behind its
// 50 header bytes (exact: the digest of concept 8 is this byte range, packets and padding included), and a layout that accounts for every byte.
// The analysis does not walk the data packets.

#include "formats/reader_options.hpp"
#include "io/source.hpp"
#include "model/model.hpp"

namespace ag4 {

// An ASF file: the Header Object GUID at the start.  Failure(UnsupportedFormat) without it; Failure(InvalidStructure) if the Header Object is smaller
// than its 30 bytes or does not fit the file; Failure(LimitExceeded) for more header objects than limits.max_items_per_tag, more attributes in an
// object than that, more pictures than limits.max_pictures_per_file, more tags than limits.max_tags_per_file or more memory than
// limits.max_memory_per_handle (core/budget.hpp memory_bytes).  Reads the Header Object and the 50 bytes of the Data Object, nothing of the packets.
FileModel read_asf(const ByteSource& src, const ReaderOptions& options);

// Whether the Data Object behind the header is that of an unfinished recording (owner, 2026-10-16, deviation 1): the Broadcast flag, and a size of 0 or 50 bytes.
bool asf_unfinished(const ByteSource& src, uint64_t header_end, bool broadcast);
// Where the reader starts to look for the tags at the end: the end of the last object behind the header that fits, and that does not begin as such a tag does (a GUID can
// be any 16 bytes, and the text of an ID3v1 tag can read as a size that fits); the end of the header for an unfinished recording.
uint64_t asf_tag_scan_start(const ByteSource& src, uint64_t header_end, bool unfinished, const Limits& limits);

}  // namespace ag4
