// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The LIST/INFO serializer of M4 (RIFF 1.0, "INFO List Chunk"): the LIST chunk of a WAV file after the INFO edits.  Every value is a ZSTR in the
// encoding of the file's CSET (ISO 8859-1 without one); the subchunks the edits do not touch are copied byte for byte (also unknown IDs), an edited
// field replaces the first subchunk of its ID in place and drops the others, a missing field is appended.  The planner (write/wav_plan) decides where
// the bytes go and the JUNK behind them.

#include "core/enums.hpp"
#include "core/limits.hpp"
#include "formats/riff.hpp"
#include "io/source.hpp"
#include "model/tags.hpp"
#include "session/edit_set.hpp"
#include "session/tag_edits.hpp"
#include "text/encoding.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ag4 {

// The INFO subchunk ID of a general field (Title INAM, Artist IART, Album IPRD, Year and Date ICRD, Genre IGNR, Comment ICMT, Copyright ICOP,
// Encoder ISFT, Track and TrackTotal IPRT, where a list that has ITRK keeps that one), or nullopt: the inverse of riff_info_field (tags/fields.cpp).
std::optional<std::string> info_id(Field field);

// The bytes of `utf8` in `encoding` (Latin1, Windows1252 or Utf8; Fallback: no CSET, ISO 8859-1 where it holds the text and is not read as UTF-8, else UTF-8),
// without a NUL; nullopt when the encoding cannot hold a code point.
std::optional<std::vector<std::byte>> encode_info_text(const std::string& utf8, Encoding encoding);

struct InfoBuilt {
    std::vector<std::byte> chunk;       // "LIST", size, "INFO", the subchunks (each with its pad byte); empty when no subchunk is left
    std::vector<std::string> warnings;  // the fields left unchanged because the encoding cannot hold the value (each names the field)
};

// The LIST/INFO chunk after the INFO edits of `edits` (edits of other fields are ignored).  `tag` is the existing INFO instance or nullptr (a new list).
// With skip_unrepresentable a value `encoding` cannot hold leaves that field as it was, with a warning; without it, Failure(ValueNotRepresentable).
// Failure(LimitExceeded) when a subchunk or the list does not fit 32 bits.
InfoBuilt build_riff_info(const TagInstance* tag, const ByteSource& src, const EditSet& edits, Encoding encoding, ChunkOrder order, bool skip_unrepresentable);

// ---- writing per tag (step 4b, plan 2026-11-11-tag-level-wav.md, P1 to P5, Q7, Q11)

struct InfoChangesBuilt {
    std::vector<std::byte> chunk;         // the whole LIST/INFO chunk with its header; empty: the list holds no subchunk (the planner removes it)
    std::vector<std::string> infos;
    std::vector<std::string> warnings;    // P2: further subchunks of an ID, an unregistered ID
    bool unchanged = false;               // the new bytes equal the old chunk (read from src): the planner copies it
};

// Four bytes, the Iff alphabet of the reader (0x20 to 0x7E, blanks only at the end).
bool info_valid_id(std::string_view id);
// RIFF 1.0 for a new subchunk: ASCII letters and digits, blanks only at the end.
bool info_new_id(std::string_view id);
// The IDs RIFF 1.0 registers (wav.md).
bool info_registered_id(std::string_view id);

// The live subchunks of the list as the changes so far leave them, for the calls (like vorbis_live_entries): per subchunk its key, the item IDs that name it
// (the model's, and the provisional IDs of the sets that changed it), and whether a field change of the set dropped it.  Failure like the codec for changes
// that cannot be replayed (no source, no encoding, no limits).
struct InfoLiveEntry {
    std::string id;
    std::vector<uint64_t> ids;
    bool dropped = false;
};
std::vector<InfoLiveEntry> info_live_entries(const TagInstance* tag, const std::vector<TagChange>& changes);

// The list of `tag` (nullptr: a new list) after the changes per tag, in call order (P1, P2, P3, P4, P5, Q7, Q11).  Failure(ValueNotRepresentable) for a value the
// encoding cannot hold; Failure(Unsupported) for a damaged tag, an unsupported code page (`supported` false) with a change that sets a value, P3, a field INFO has
// no subchunk for; Failure(InvalidArgument) for an invalid ID; Failure(LimitExceeded) for P5; Failure(Internal) for a target that names no item.
// The field path keeps build_riff_info above: its rule "Date wins over Year" is not the per-tag rule (the later call decides, P1).  A batch of the resolver
// (ResolvedBatch, step 6c) is applied with the rules of build_riff_info: Date wins inside the batch, the Year rule, every ID it sets written anew, the values of
// `taken`; role Primary refuses a value the encoding cannot hold, a secondary list (the sync) keeps its old value with a warning, and with `supported` false
// writes the removals alone with a warning for each value set.  A batch alone on the list as read gives the bytes and the warnings of build_riff_info.
InfoChangesBuilt build_riff_info_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, Encoding encoding, bool supported,
                                         ChunkOrder order, const Limits& limits);

}  // namespace ag4
