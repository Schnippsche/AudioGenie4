// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The planner of an AIFF or AIFF-C file (M4 AIFF slice; docs/formats/aiff-write.md, chapter 4, with the owner's decisions A1 to A13, B2,
// C1 to C5, D1, E1 to E4 and F1 to F3 of chapter 7): a pure function; nothing is written, the verifier and the executor take the plan.
//
// The primary tag: an ID3v2 tag in front of the form, else the `ID3 ` chunk (`ID3 ` or `id3 `, keeps its ID), else the text chunks NAME, AUTH, "(c) ", ANNO, COMT.  The text is primary only
// when every set value fits it: a field with a text chunk (Title, Artist, Copyright, Comment), only the bytes 0x01 to 0x7F (A5), and for a target in COMT at most 65,535 bytes; otherwise a
// new `ID3 ` chunk (A10) is the primary and also takes the unedited text values (P1).  Next to an ID3v2 primary the text chunks and an `ID3 ` chunk are secondaries and follow SecondaryTags:
// SyncExisting rewrites them (a value the text cannot hold leaves its chunk, with a warning naming the field), Leave copies them, Remove drops every text chunk, also the further ones (B2).
// Under Remove the primary takes, for every unedited field it does not hold, the value the reader shows now when the tag it is read from goes with this save (E1, F1): the text stays the primary when it can hold those
// values, else a new `ID3 ` chunk takes them all.  An unedited value an ID3v2 primary cannot take is left out with a warning naming the field (F2).  A value of "" makes no new `ID3 ` chunk, and a new chunk holds no empty frames; an existing one keeps the empty frame (F3).  A front primary never gets a new chunk (K1c).  The ID3v1 tag behind the form follows SecondaryTags, Lyrics3 and APE tags
// are copied (K1d).  SyncExisting keeps the tags that exist: a form without any text chunk next to an ID3v2 primary gets none.
//
// A field removed or set to "" that still reads after the save gives one warning naming the tag it is read from and the field (E3, F3, the rule of C4 and C5): a tag the save does not change still holds it.  A rewrite of an `ID3 ` chunk that loses bytes
// behind the tag, not all zero, gives an info with their count (E4).  An unreadable `ID3 ` chunk is refused before the removals-only shortcut (C2).  An odd final chunk without its pad byte is copied as
// stored (D1).
//
// The text: a run is a maximal sequence of adjacent text chunks as the reader groups them, one AiffText instance per run; a second NAME, AUTH, "(c) " or COMT ends the run and is a further chunk.
// Title, Artist, Copyright: the first chunk of the ID takes the value or is dropped, further chunks are dropped with an info (A8), a missing field is appended to the first run.  Comment set: the
// target is the first COMT with a comment in any run, else the first ANNO (C1); only the first comment changes, with its time stamp and marker; further COMT are dropped with an
// info (A13); no target: a new ANNO (A6).  Comment removed: every COMT and every ANNO are dropped (A7).  A value of "" acts as a removal, as the primary and as a secondary: no empty chunk is written (E2).
//
// The layout: the window of a run or of the `ID3 ` chunk is that and the room directly behind it (JUNK or the filler "    ", A9).  In place: the new bytes and, for a rest, one JUNK; the rest is
// 0, or even and at least 8 bytes with a payload up to MaxPadding.  Rebuild: the new bytes and a JUNK of PaddingRiff bytes (an `ID3 ` chunk: PaddingId3v2 inside the tag).  A window that fits keeps
// its in-place layout in a rebuild, except under AlwaysRebuild.  A run without a chunk left and a further chunk are removed alone, the room behind them stays (P2).  New chunks go directly in front of
// the first SSND, text with its room first, then `ID3 `; without SSND behind the last chunk, after a pad byte if that chunk stays and lacks one (A10).  A rebuild emits the 12 header bytes with a
// big-endian PatchField at offset 4: the new length of the form less 8; the verifier refuses a value above 0xFFFFFFFF (A12).  Unknown chunks are copied (A3).
// Since step 6d the runs of text chunks keep their boundaries (lay_out_aiff with `keep_runs_apart`): a run rewritten in place that would stand directly in front
// of another run is laid out in a rebuild with an empty JUNK between them, and InPlaceOnly refuses it ("... would join the text chunks in front of it into one
// run ...").  The field path joined them before (known limit 2 of the AIFF chapter of tag-level-writing.md, fixed by the owner's decision N6 of 2026-11-14).
//
// Failure(Unsupported): a node in front of the form that is no tag, an ID3v2 tag in front of it that the reader could not read, unreadable chunks, a chunk past the form, the form past the file,
// a damaged run that would be rewritten or dropped, an `ID3 ` chunk without a readable tag, InPlaceOnly and a plan that is not in place; the failures of build_id3v2_frames.
// Failure(LimitExceeded) from the verifier for the form size.  Failure(Internal) when the layout or the tags of the model do not agree with the chunks.
//
// Step 6 (plan 2026-11-14, P4, 6d): a wrapper over the resolver (resolve_aiff) and the planner per tag (plan_aiff_tags), where these rules live now.  The frozen
// field path of commit 810ddd6 gave the vectors of tests/test_set_field_vectors.cpp.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "write/aiff_layout.hpp"
#include "write/plan.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

WritePlan plan_aiff_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config);

// ---- the field path's rules of the text (A5 to A13, C1, E2), shared by the resolver (resolve_aiff) and the planner (plan_aiff_tags), step 6d.
// `gone` holds, per chunk of the form, whether it lies in a run the set removes per tag (P5: such a run does not exist for the field path); empty: none.  A
// further chunk is never the first of its ID: it is dropped wherever a field of its ID is changed.

// What the edits do to the text: per chunk of the form unchanged (nullopt), new bytes, or dropped (empty bytes); the chunks to append to the first run the set
// leaves (or to a new run); the warnings of A5 and the infos of A8 and A13.
struct AiffTextChange {
    std::vector<std::optional<std::vector<std::byte>>> chunk;
    std::vector<std::byte> appended;
    std::vector<std::string> warnings, infos;
};

// With `keep_unfit` (the text is secondary) a value the text cannot hold leaves the field as it is, with a warning (A5); without it such a value is
// Failure(Internal) (the resolver makes the text primary only when it holds them all).  A value of "" acts as a removal: no empty chunk is written (E2).
// Failure(Unsupported) for a COMT target whose first comment does not lie inside its payload (aiff_comt_with_first).
AiffTextChange aiff_change_text(const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src, const EditSet& edits,
                                bool keep_unfit);

// Whether a set Comment fits the text: not above 65,535 bytes when its target is a COMT (C1).
bool aiff_comment_fits(const std::string& value, const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src);

// Which run each field of `edits` changes, as aiff_change_text decides it (for the runs that are replayed per tag, P2): per run of `text.runs` its fields, and
// the fields appended to the first run the set leaves (or to a new run).  A field whose value the text cannot hold (keep_unfit) goes nowhere; a removed Comment
// goes into every run that holds a COMT or an ANNO.
struct AiffTextTargets {
    std::vector<std::vector<Field>> runs;
    std::vector<Field> appended;
};
AiffTextTargets aiff_text_targets(const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src, const EditSet& edits,
                                  bool keep_unfit);

}  // namespace ag4
