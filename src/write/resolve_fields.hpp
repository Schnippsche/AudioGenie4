// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The resolver of the general fields (step 6, plan 2026-11-14-set-field-as-client.md: P1 to P9).  ag4_set_field and ag4_remove_field are kept in the journal
// of TagEdits as segments; at the save the resolver turns them into batches per tag (ResolvedBatch), which the per-tag planners write with the field path's
// rules.  A pure function: the handle is not changed, and a failed save leaves the changes as they were.  One entry per container: FLAC (6a, resolve_flac),
// MPEG audio (6b, resolve_mpeg), WAV (6c, resolve_wav), AIFF (6d, resolve_aiff), Monkey's Audio and WavPack (7a, resolve_ape_audio).
//
// What the resolver gives is a view of the caller's TagEdits (no copy: the pictures they hold are not copied at the save) plus:
//   - the entries of the tags it writes into: the caller's entry of that tag (or none) with the resolver's batches placed among its changes by sequence
//     number (P6);
//   - the tags it makes, with local IDs no handle hands out (C3);
//   - the policy messages (P3).
// The tags around a FLAC stream never get a batch, so the planner gives them the caller's changes.

#include "config/values.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "session/tag_edits.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace ag4 {

class ResolvedEdits {
public:
    explicit ResolvedEdits(const TagEdits& caller) : caller_(&caller) {}

    // The entry of a tag: the one the resolver wrote into, else the caller's (caller_entry); nullptr for a tag nothing changes.
    const TagEdit* find(uint64_t tag_id) const noexcept;
    // The caller's entry of a tag, as the save sees it: nullptr for no entry, and, in a set that holds general fields, for an entry whose every change is
    // an added picture removed again (only_withdrawn; review I1): such a picture "simply does not happen" (ag4.h), so the set stays one of general fields
    // alone where it holds nothing else per tag, and the tag takes the field path's rules (the seam).  A set of calls per tag alone keeps the entry, as before.
    const TagEdit* caller_entry(uint64_t tag_id) const noexcept;
    // The entries in the caller's order (an entry the resolver wrote into instead of the caller's), then the tags the resolver makes.
    std::vector<const TagEdit*> tags() const;
    // The caller's set: the changes per tag alone, without the resolver's batches (the tags around the stream, the picture counts).
    const TagEdits& caller() const noexcept { return *caller_; }
    // P8: the set holds a change per tag (an entry of a tag: changed, removed or new; one caller_entry hides does not count).  Without one, the set is one of
    // field calls alone, and the planner keeps the field path's checks, its mode and its copy of a set that writes nothing.
    bool per_tag() const noexcept;
    // The resolver made at least one batch.
    bool has_batches() const noexcept { return !own_.empty(); }

    // For the resolver: the entry of `tag_id` it writes into, a copy of the caller's (or a new entry of a tag of the model), made on the first use.  The copy
    // holds no image and no payload of ag4_set_item_bytes of the caller: an AddPicture or a SetBytes points to
    // the caller's bytes (ItemChange::shared_bytes), so that a save does not hold them twice.
    TagEdit& own(uint64_t tag_id);
    // For the resolver: a new tag of `type` with a local ID.
    TagEdit& make(TagType type);

    // P2, the seam: the tag is changed by the resolver alone (every change a batch, and caller_entry gives none).  The planner builds it with the
    // field path's entry point and lays it out with the field path's rules.  A tag of the caller (one it changes, or makes with ag4_add_tag) follows the
    // per-tag rules, also when only batches go into it.
    bool seam(const TagEdit& e) const noexcept;
    // The tags a policy removes, of the kind "drop" (SecondaryTags Remove): the planner writes a Removed step with the field path's reason.
    bool dropped(uint64_t tag_id) const noexcept;

    // A policy message the planner tells where it lays out the region that starts at `offset` (MPEG: "the X tag was not changed", in file order as the
    // field path told it, between the messages of the codecs).
    struct RegionInfo {
        uint64_t offset = 0;
        std::string text{};
    };

    std::vector<std::string> warnings, infos;   // the policy messages (P3), in front of the planner's
    std::vector<RegionInfo> region_infos;       // the policy messages told at their region
    std::vector<uint64_t> drops;                // see dropped()
    // The general fields the set removes, of which the planner warns when the planned file still reads a value (warn_still_read): Monkey's Audio and WavPack
    // (step 7a, B4) and FLAC; WAV and AIFF when the set changes or makes an APE or ID3v1 tag per tag, in place of late_warnings (A2, R8).
    std::vector<Field> removed_fields;
    // The rules of the general fields made this set (resolve_rules.*): it may write every tag, so the planner checks it as a set with changes per tag.
    bool by_rules = false;
    // WAV (6c): E3, F3 and G2 of the field path, told behind the warnings of the codecs of the form and in front of those of the tags around it; in a set that
    // copies the form (copy_form) behind those too, as the field path told them.
    std::vector<std::string> late_warnings;
    // WAV (6c) and AIFF (6d): the field path writes nothing into the form (removals on a file without tags, or a new INFO list that would hold no subchunk): a
    // set of general fields alone copies the form node as it is, and the tags around it follow SecondaryTags.
    bool copy_form = false;
    // AIFF (6d): the text of the form as the field path changes it, form-wide (A5 to A13, C1, E2, B2).  The planner applies aiff_change_text(edits, keep_unfit)
    // to the runs only the resolver changes (the seam: the runs no change per tag names, and a new run of the resolver) and its further-chunk drops; the runs the
    // set changes per tag and the caller's new run get the fields that go into them as batches (replayed).  `remove`: SecondaryTags Remove drops every run of
    // the seam and every further chunk (B2).
    struct AiffFieldText {
        bool change = false;
        bool remove = false;
        EditSet edits{};
        bool keep_unfit = false;
    };
    AiffFieldText aiff_text{};

private:
    const TagEdits* caller_;
    std::deque<TagEdit> own_;   // a deque: the references own() and make() give stay valid when the resolver writes into a further tag
    uint64_t next_local_ = 0;
};

// The first local ID of a tag the resolver makes: far above every ID a handle hands out (take_id counts up from the model's IDs).
inline constexpr uint64_t kResolverTagIds = UINT64_MAX - 0xFFFF;

// Whether every change of the entry is a batch of the resolver: a tag only the resolver changes, built and laid out by the field path's rules (P2, the seam).
bool resolver_only(const TagEdit& e) noexcept;

// FLAC (6a): the primary is the Vorbis comment, the caller's new one (P5), else the comment of the model unless the set removes it, else a new one behind
// STREAMINFO.  The union of the segments goes into it in batches placed by P6; removals alone on a file without a comment write nothing, with the info "the
// file has no Vorbis comment: there is nothing to remove".  Refusals, in the order of the field path: those of the chain (read_flac_chain), then a damaged
// comment of the model that the set does not remove ("the Vorbis comment is damaged: it is not rewritten").  A set without a segment is given back as it is.
ResolvedEdits resolve_flac(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// MPEG audio (6b), with the rules of plan_mpeg_save:
//   - The refusals first, in the field path's order: the layout of the model (regions_of), then (for a set that changes a field) an ID3v2 tag at the start
//     that the reader could not read and that lies in front of the primary tag (without a primary tag: anywhere).
//   - The primary: the caller's new ID3v2 tag (P5), else the first ID3v2 tag at the start of the model that the set does not remove, else a new tag the
//     resolver makes (ID3v2.<Id3v2Version>, at offset 0; the planner does not write it when it holds no frame, a listed difference to the field path).  The
//     union of the segments goes into it in batches placed by P6 (Primary).
//   - The ID3v1 tag at the end follows SecondaryTags: SyncExisting and a set that names a field ID3v1 holds: a batch of the ID3v1 fields (Sync, cut with a
//     warning); Remove: a drop, except a tag the set changes per tag, which stays with the info "the ID3v1 tag was not removed: the set changes it per tag"
//     (P5); Leave: nothing.  A tag the caller removes gets nothing; the caller's new ID3v1 tag exists for the policy (P5): it gets the sync, and Remove leaves it.
//   - Every other tag of the start or the end that the set does not change per tag: the info "the X tag was not changed" (or "... that cannot be read") at
//     its region.  The Lyrics3 warning comes from the planner (finish_edge_tags), which counts a drop as an ID3v1 tag that goes.
// A set without a segment is given back as it is; one whose segments change no field gives no batch (the planner copies the file).
ResolvedEdits resolve_mpeg(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// Monkey's Audio and WavPack (step 7a; B3 to B8 and Q1 to Q5 of docs/formats/tag-level-writing.md):
//   - The refusals: an APE tag that the set does not remove and that stands at the start (Q1, B7), is damaged or cannot be read (Q2).
//   - The primary: the caller's new APE tag, else the APE tag at the end that stays, else a new APE v2 tag; removals alone on a file without an APE tag make
//     none, with the info "the file has no APE tag: there is nothing to remove" (Q3).
//   - The ID3v1 tag at the end follows SecondaryTags as in MPEG audio; every other tag stays, with the info "the ID3v2 tag was not changed" (B3) at its region.
//   - The warnings of B4: a removed field that a tag which stays as it is still holds.  A tag the set changes per tag is not named: what it holds is the
//     caller's decision.
ResolvedEdits resolve_ape_audio(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// WAV (6c: RIFF, RIFX, RF64, BW64), with the rules of plan_wav_save (wav-write.md: K1, O1 to O10, P1, R2, E1 to E4, F1 to F3, G2, C2, C4), on the tags as the
// set leaves them (P5: a tag the caller removes does not exist, the caller's new INFO list or id3 chunk does):
//   - The refusals first, in the field path's order: the form (read_wav_form), an unreadable front tag in front of the primary (K1e), the model's INFO list
//     against the form (Internal); a set that changes no field gives no batch (the planner copies the file); an id3 chunk without a readable tag (C2); then,
//     past the removals on a file without tags, a damaged INFO list and the model's id3 tag against the form (Internal).
//   - The primary: the front ID3v2 tag (K1a), else the id3 chunk (the caller's new one first), else, when the INFO list can hold every value set, the INFO
//     list (the caller's new one, the file's, or a new one), else a new id3 chunk (O3, O5).  Its batch (Primary) carries `taken`: under Remove the values a
//     dropped tag shows now (E1, F1), for a new id3 chunk beside an INFO list under SyncExisting and Leave the INFO values (P1).
//   - The secondaries next to an ID3v2 primary follow SecondaryTags: SyncExisting a batch (Secondary), Remove a drop (a tag the set changes per tag stays, with
//     the info "the INFO list was not removed: the set changes it per tag" or "the id3 chunk ..."; a new tag of the caller stays without an info), Leave
//     nothing.  Both new under SyncExisting: a new INFO list (Secondary) for the fields it can hold.  The tags around the form as OutsideRegions (the ID3v1
//     sync or drop, the "not changed" infos at their region).
//   - The messages: the infos of the field path ("a second INFO list is not changed", "nothing to remove"), and E3, F3, G2 as late_warnings.  Removals on a
//     file without tags, and a new INFO list that would hold no subchunk, set copy_form.
ResolvedEdits resolve_wav(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// AIFF and AIFF-C (6d), with the rules of plan_aiff_save (aiff-write.md: A1 to A13, B2, C1 to C5, D1, E1 to E4, F1 to F3, K1 to K1e, P1), on the tags as the set
// leaves them (P5: a run or ID3 chunk the caller removes does not exist, the caller's new run or ID3 chunk does):
//   - The refusals first, in the field path's order: the form (read_aiff_form), an unreadable front tag in front of the primary (K1e), the runs of the model
//     against the text tags (Internal); a set that changes no field gives nothing (the planner copies the file); an ID3 chunk without a readable tag (C2); then,
//     past the removals on a file without tags, the model's ID3 tag against the form (Internal).  A damaged run and a run above MaxTagSize + 4096 are refused by
//     the planner where the field path refused them, in its order.
//   - The primary: the front ID3v2 tag, else the ID3 chunk (the caller's new one first), else the text when it can hold every value set (A5, C1), else a new
//     ID3 chunk (Id3v2Version).  Its batch carries `taken` (E1, F1 under Remove; P1 for a new ID3 chunk next to the text; a new chunk without empty values, F3).
//   - The text (aiff_text and batches): as the primary `taken`, as a secondary next to an ID3v2 primary under SyncExisting the edits (keep_unfit), under Remove
//     B2 (a run the set changes per tag is left, with the info "the text chunks were not removed: the set changes them per tag"); both new under SyncExisting: a
//     new run.  The ID3 chunk next to a front primary follows SecondaryTags as in WAV ("the ID3 chunk was not removed: ...").
//   - The messages: "a second ID3 chunk is not changed", "nothing to remove", E3, F3, G2 as late_warnings; the tags around the form as in WAV.
ResolvedEdits resolve_aiff(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config);

// The one batch of a tag the seam builds (seam() true): its fields.
const EditSet& seam_edits(const TagEdit& e);
// The same batch whole: its fields, the values it takes (E1, P1) and its role.
const ResolvedBatch& seam_batch(const TagEdit& e);

}  // namespace ag4
