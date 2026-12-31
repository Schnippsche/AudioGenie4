// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/aiff_plan.hpp"

#include "abi/guard.hpp"
#include "session/tag_edits.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"
#include "write/aiff_tag_plan.hpp"
#include "write/iff_plan.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {
namespace {

using namespace iff;

Bytes payload_of(const IffChunk& c, const ByteSource& src) { return read_exact(src, c.offset + kChunkHeader, static_cast<size_t>(c.size)); }

// An ANNO reads empty when it has no bytes or a NUL is its first byte (A2).
bool anno_reads_empty(const IffChunk& c, const ByteSource& src) { return c.size == 0 || read_exact(src, c.offset + kChunkHeader, 1)[0] == std::byte{0}; }

bool is_gone(const std::vector<bool>& gone, size_t i) { return !gone.empty() && gone[i]; }

bool is_further(const AiffTextChunks& text, size_t i) { return std::find(text.further.begin(), text.further.end(), i) != text.further.end(); }

// The chunk that takes a set Comment: the first COMT with a comment in any run the set leaves, else the first non-empty ANNO (A6, C1).  kNone: no chunk.
size_t comment_target(const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src) {
    size_t anno = kNone;
    for (const AiffRun& r : text.runs) {
        if (is_gone(gone, r.first)) continue;
        for (size_t i = r.first; i <= r.last; ++i) {
            if (form.chunks[i].id == "COMT" && aiff_comt_comments(payload_of(form.chunks[i], src)) > 0) return i;
            if (form.chunks[i].id == "ANNO" && anno == kNone && !anno_reads_empty(form.chunks[i], src)) anno = i;
        }
    }
    return anno;
}

// The run that holds the chunk `i`, or kNone.
size_t run_of(const AiffTextChunks& text, size_t i) {
    for (size_t r = 0; r < text.runs.size(); ++r)
        if (i >= text.runs[r].first && i <= text.runs[r].last) return r;
    return kNone;
}

}  // namespace

bool aiff_comment_fits(const std::string& value, const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src) {
    const size_t target = comment_target(form, text, gone, src);
    return !(target != kNone && form.chunks[target].id == "COMT" && value.size() > kAiffMaxComment);
}

// The field path's change_text of commit 810ddd6 over the runs the set leaves: with `gone` empty its loops visit the same chunks in the same order (the first
// chunk of a once ID always lies in a run, the others are further chunks), so it gives the same bytes and messages.
AiffTextChange aiff_change_text(const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src, const EditSet& edits,
                                bool keep_unfit) {
    AiffTextChange out;
    out.chunk.resize(form.chunks.size());
    const auto keep = [&](Field f) {
        if (!keep_unfit) throw Failure(AG4_INTERNAL, "a value the text cannot hold reached the text as its primary");
        out.warnings.push_back(std::string("the text chunks keep their old ") + field_name(f) + ": they hold only ASCII, and a comment of COMT at most 65,535 bytes");
    };
    const auto drop_further = [&](size_t i) {
        out.chunk[i] = Bytes();
        out.infos.push_back("a further " + aiff_shown_id(form.chunks[i].id) + " chunk is dropped");
    };
    for (const Field f : {Field::Title, Field::Artist, Field::Copyright}) {
        const FieldEdit* e = edits.find(f);
        if (!e) continue;
        if (e->value && !aiff_text_holds(*e->value)) {
            keep(f);
            continue;
        }
        const std::string id = *aiff_text_id(f);
        const bool gone_value = !e->value || e->value->empty();
        bool first = true;
        for (size_t i = 0; i < form.chunks.size(); ++i) {
            if (form.chunks[i].id != id || is_gone(gone, i)) continue;
            if (first && !is_further(text, i))
                out.chunk[i] = gone_value ? Bytes() : aiff_text_chunk(id, *e->value);
            else
                drop_further(i);
            first = first && is_further(text, i);
        }
        if (first && !gone_value) {
            const Bytes c = aiff_text_chunk(id, *e->value);
            out.appended.insert(out.appended.end(), c.begin(), c.end());
        }
    }
    if (const FieldEdit* e = edits.find(Field::Comment)) {
        if (e->value && (!aiff_text_holds(*e->value) || !aiff_comment_fits(*e->value, form, text, gone, src))) {
            keep(Field::Comment);
        } else {
            const bool gone_value = !e->value || e->value->empty();
            const size_t target = gone_value ? kNone : comment_target(form, text, gone, src);
            for (size_t i = 0; i < form.chunks.size(); ++i) {
                const std::string& id = form.chunks[i].id;
                if (is_gone(gone, i)) continue;
                if (id == "COMT" && is_further(text, i))
                    drop_further(i);
                else if (gone_value && (id == "COMT" || id == "ANNO"))
                    out.chunk[i] = Bytes();
            }
            if (!gone_value) {
                if (target == kNone) {
                    const Bytes c = aiff_text_chunk("ANNO", *e->value);
                    out.appended.insert(out.appended.end(), c.begin(), c.end());
                } else if (form.chunks[target].id == "COMT") {
                    out.chunk[target] = aiff_comt_with_first(payload_of(form.chunks[target], src), *e->value);
                } else {
                    out.chunk[target] = aiff_text_chunk("ANNO", *e->value);
                }
            }
        }
    }
    return out;
}

AiffTextTargets aiff_text_targets(const AiffForm& form, const AiffTextChunks& text, const std::vector<bool>& gone, const ByteSource& src, const EditSet& edits,
                                  bool keep_unfit) {
    AiffTextTargets out;
    out.runs.resize(text.runs.size());
    const auto put = [&](size_t run, Field f) {
        std::vector<Field>& fields = out.runs[run];
        if (std::find(fields.begin(), fields.end(), f) == fields.end()) fields.push_back(f);
    };
    for (const Field f : {Field::Title, Field::Artist, Field::Copyright}) {
        const FieldEdit* e = edits.find(f);
        if (!e || (e->value && !aiff_text_holds(*e->value))) continue;
        const std::string id = *aiff_text_id(f);
        size_t at = kNone;
        for (size_t i = 0; i < form.chunks.size() && at == kNone; ++i)
            if (form.chunks[i].id == id && !is_gone(gone, i) && !is_further(text, i)) at = i;
        if (at != kNone) put(run_of(text, at), f);
        else if (e->value && !e->value->empty()) out.appended.push_back(f);
    }
    if (const FieldEdit* e = edits.find(Field::Comment)) {
        if (e->value && (!aiff_text_holds(*e->value) || !aiff_comment_fits(*e->value, form, text, gone, src))) {
            (void)keep_unfit;   // the value goes nowhere; aiff_change_text tells it (or refuses it as Internal for a primary)
        } else if (!e->value || e->value->empty()) {
            for (size_t r = 0; r < text.runs.size(); ++r) {
                if (is_gone(gone, text.runs[r].first)) continue;
                for (size_t i = text.runs[r].first; i <= text.runs[r].last; ++i)
                    if (form.chunks[i].id == "COMT" || form.chunks[i].id == "ANNO") put(r, Field::Comment);
            }
        } else if (const size_t target = comment_target(form, text, gone, src); target != kNone) {
            put(run_of(text, target), Field::Comment);
        } else {
            out.appended.push_back(Field::Comment);
        }
    }
    return out;
}

// Step 6 (plan 2026-11-14, P4, 6d): the field path is a wrapper over the resolver and the planner per tag; its rules live in resolve_aiff and in the seam of
// plan_aiff_tags.  A comment of COMT changed by the field path keeps its time stamp, so no stamp is needed (0).
WritePlan plan_aiff_save(const FileModel& model, const ByteSource& src, const EditSet& edits, const ConfigValues& config) {
    TagEdits set;
    set.add_fields(edits);   // one segment, also when it is empty: an empty set copies the file as before
    return plan_aiff_tags(model, src, resolve_aiff(model, src, set, config), config, 0);
}

}  // namespace ag4
