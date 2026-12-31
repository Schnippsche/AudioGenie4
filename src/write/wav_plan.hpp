// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Step 6 (plan 2026-11-14, P4, 6c): plan_wav_save is a wrapper over resolve_wav and plan_wav_tags (src/write/resolve_fields.*, wav_tag_plan.*); the rules
// below are theirs now, unchanged, and the field path of commit 810ddd6 gave the vectors of tests/test_set_field_vectors.cpp.
//
// The planner of a WAVE file (RIFF, RIFX, RF64, BW64; M4 WAV slice): the general fields go into the id3 chunk when the file has one or a value
// needs one, else into the LIST/INFO list; the room around them is a JUNK chunk, everything else is copied as it is.  A pure function: nothing is written, the verifier and the
// executor take the plan.
//
// The form is read from the chunk headers in the source at the offsets of the layout (as plan_flac_save reads the block chain).  The window of the
// INFO list is the LIST/INFO chunk and the run of JUNK / "PAD " chunks directly behind it, never the RF64 placeholder (a JUNK that is the first
// chunk of a RIFF/RIFX form with a payload of exactly 28 bytes) and never anything behind the form.  Its new content is the list
// (build_riff_info) and, if bytes are left, one JUNK chunk.  WriteStrategy (Write): Auto writes in place when the list and the JUNK rest fill the
// window exactly (the rest is 0, or an even number of at least 8 bytes whose payload is at most MaxPadding), else a rebuild with a JUNK of
// PaddingRiff bytes behind the list (none if that is 0); AlwaysRebuild always takes that layout; InPlaceOnly throws Failure(Unsupported) when the
// plan would not be in-place capable.  plan.mode is decided as for FLAC: InPlace exactly when the strategy is not AlwaysRebuild and the finished
// plan is in_place_capable().  A rebuild emits the form header (and for RF64/BW64 the first 16 bytes of ds64) as ContainerMeta with PatchFields:
// the form size is the new length of the form less 8 (RIFX big endian; RF64/BW64 patch riffSize of ds64, and the 32-bit field too when the
// original was not 0xFFFFFFFF, or set it to 0xFFFFFFFF when the value no longer fits).
//
// A file without an INFO list gets a new one (and its JUNK) directly in front of the wave data (the first data chunk or wavl list); an INFO list
// that loses its last subchunk is removed (the JUNK behind it stays).  An empty EditSet, and removals on a file without tags, give a plan of Copy
// steps only (the ID3v1 tag behind the form still follows SecondaryTags, see below).  A second INFO list is not changed (an info).
//
// The tags around the form (K1, decided 2026-10-31): an ID3v2 tag in front of the form is the primary tag (K1a) and is written as the MPEG writer
// writes its front tag (finish_front_tag of plan_regions: within its old length when the new tag fits and leaves at most MaxPadding bytes, else with
// PaddingId3v2 bytes of padding, the version kept); the form behind it is copied unchanged unless the INFO list or the id3 chunk in it is rewritten,
// and its size fields stay as they are (they count from the form header).  The INFO list and an id3 chunk in the same form are then secondaries and
// follow SecondaryTags (SyncExisting: rewritten from the same edits, a value INFO cannot hold stays with a warning; Leave: copied; Remove: dropped);
// a front primary never gets a new id3 chunk or a new INFO list, and no front tag is ever created (K1e).  The ID3v1 tag behind the form follows
// SecondaryTags in every file as in an MPEG file (K1d: synchronised when an edit names one of its fields, copied, dropped); Lyrics3 and APE tags
// behind the form are copied with the info "not changed" and, when the ID3v1 tag behind a Lyrics3 tag is dropped, with the MPEG writer's warning.
//
// The id3 chunk (`id3 ` or `ID3 `, as stored) is the primary tag when it exists; the INFO list is then the secondary and follows SecondaryTags
// (SyncExisting: rewritten, a value its encoding cannot hold stays with a warning; Leave: copied; Remove: dropped, the JUNK behind it stays).  Its
// window is the chunk and the JUNK / "PAD " run behind it: in place when the new tag (id3v2_min_size) fits the window's even payload and leaves at
// most MaxPadding bytes of padding - the chunk header is copied when only the tag changes - else a rebuild with a tag of PaddingId3v2 bytes of
// padding.  A file without an id3 chunk gets a new one directly in front of the wave data when an edit sets a value INFO cannot hold (a field it lacks,
// a character its encoding lacks, any value when the CSET names an unsupported code page); the new tag also takes the fields INFO holds and the edits
// leave alone (P1), and a new INFO list (its JUNK first, then the id3 chunk) is made for the fields INFO can hold when the file has none and
// SecondaryTags is SyncExisting.  Rating and ReplayGain have no INFO entry and go into the id3 chunk.  An id3 chunk whose tag cannot be read is refused (Unsupported).
//
// Failure(Unsupported): a node in front of the form that is no tag, an ID3v2 tag in front of it that the reader could not read, unreadable chunks, a chunk that runs past the form, a form that runs
// past the file, a damaged INFO list or id3 tag, a RF64/BW64 rebuild without a usable ds64 chunk, an id3 chunk without a readable tag; the failures of build_riff_info and build_id3v2_frames; Failure(LimitExceeded) when the form
// size does not fit its 32-bit field (the verifier); Failure(Internal) when the layout of the model does not cover the source.
//
// Owner's decisions of the AIFF slice (2026-11-02) that hold here too: an id3 chunk without a readable tag is refused also when the edits only remove (C2); a second id3 chunk is copied (C4).  Under
// Remove the primary takes, for every unedited field it does not hold, the value the reader shows now when the tag it is read from goes with this save: INFO stays the primary when it can hold those values, else a new
// id3 chunk takes them all (E1, F1).  An unedited value an ID3v2 primary cannot take is left out with a warning naming the field (F2).  A field removed or set to "" that still reads after the save gives one warning naming
// the tag it is read from and the field: a tag the save does not change still holds it (E3, F3, the rule of C4 and C5).  A rewrite of an id3 chunk that loses
// bytes behind the tag, not all zero, gives an info with their count (E4).
#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "write/plan.hpp"

namespace ag4 {

WritePlan plan_wav_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config);

}  // namespace ag4
