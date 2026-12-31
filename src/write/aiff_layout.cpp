// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/aiff_layout.hpp"

#include "abi/guard.hpp"
#include "formats/riff.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

using namespace iff;

constexpr ChunkOrder kOrder = ChunkOrder::Big;

bool is_room(const std::string& id) { return id == "JUNK" || id == "    "; }

// The number of bytes a step writes.
uint64_t written(const Step& s) {
    if (s.kind == StepKind::Copy) return s.source.length;
    if (s.kind == StepKind::Emit) return s.bytes.size();
    return 0;
}

// `n` bytes at `at` of the bytes the steps [from, to) write; fewer when they end first.
Bytes written_bytes(const std::vector<Step>& steps, size_t from, size_t to, uint64_t at, uint64_t n, const ByteSource& src) {
    Bytes out;
    uint64_t pos = 0;
    for (size_t k = from; k < to && out.size() < n; ++k) {
        const uint64_t len = written(steps[k]);
        if (at + out.size() < pos + len) {
            const uint64_t skip = at + out.size() - pos;
            const uint64_t take = std::min<uint64_t>(len - skip, n - out.size());
            if (steps[k].kind == StepKind::Copy) {
                const Bytes b = read_exact(src, steps[k].source.offset + skip, static_cast<size_t>(take));
                out.insert(out.end(), b.begin(), b.end());
            } else {
                const auto begin = steps[k].bytes.begin() + static_cast<std::ptrdiff_t>(skip);
                out.insert(out.end(), begin, begin + static_cast<std::ptrdiff_t>(take));
            }
        }
        pos += len;
    }
    return out;
}

// The IDs of the chunks the steps [from, to) write, which are whole chunks (an odd last chunk of the form may lack its pad byte).
std::vector<std::string> written_ids(const std::vector<Step>& steps, size_t from, size_t to, const ByteSource& src) {
    uint64_t total = 0;
    for (size_t k = from; k < to; ++k) total += written(steps[k]);
    std::vector<std::string> ids;
    for (uint64_t pos = 0; pos + kChunkHeader <= total;) {
        const Bytes h = written_bytes(steps, from, to, pos, kChunkHeader, src);
        ids.push_back(id_of(h, 0));
        const uint64_t size = int_at(h, 4, 4, kOrder);
        pos += kChunkHeader + size + (size & 1);
    }
    return ids;
}

// P5 on the planned form: the steps [from, to) of one part of the form (a copied chunk, a window, the insertions), the stretch of adjacent text chunks of
// the input it belongs to, and the first and last chunk it writes.
struct FormPart {
    size_t from = 0, to = 0;
    size_t stretch = kNone;
    size_t chunk = kNone;            // the chunk of the input a copied part is (kNone: a window or the insertions)
    std::string first_id, last_id;   // empty: the part writes no chunk
};

}  // namespace

std::string aiff_shown_id(const std::string& id) {
    const size_t last = id.find_last_not_of(' ');
    return last == std::string::npos ? id : id.substr(0, last + 1);
}

bool aiff_is_once_id(const std::string& id) { return id == "NAME" || id == "AUTH" || id == "(c) " || id == "COMT"; }
bool aiff_is_text_id(const std::string& id) { return aiff_is_once_id(id) || id == "ANNO"; }

AiffForm read_aiff_form(const std::vector<LayoutNode>& regions, const ByteSource& src) {
    AiffForm form;
    size_t index = kNone;
    for (size_t i = 0; i < regions.size(); ++i)
        if (regions[i].name == "FORM") {
            index = i;
            break;
        }
    if (index == kNone) throw Failure(AG4_INTERNAL, "the layout of the AIFF file has no form node");
    for (size_t i = 0; i < index; ++i)
        if (!is_tag_node(regions[i]))
            throw Failure(AG4_UNSUPPORTED, "the FORM does not start the file and no tag stands in front of it: it is not written", static_cast<int64_t>(regions[i].range.offset));
    form.node = &regions[index];
    const uint64_t begin = form.node->range.offset, end = form.node->range.end();
    const Bytes head = read_exact(src, begin, kFormHeader);
    const uint64_t declared = int_at(head, 4, 4, kOrder);
    if (declared > src.size() || 8 + declared > src.size() - begin)
        throw Failure(AG4_UNSUPPORTED, "the FORM runs past the end of the file: it is not written", static_cast<int64_t>(begin));
    for (const LayoutNode& c : form.node->children) {
        if (c.name == "header") continue;
        if (c.name == "unreadable chunks") throw Failure(AG4_UNSUPPORTED, "the FORM holds bytes that are no chunks: it is not written", static_cast<int64_t>(c.range.offset));
        IffChunk r;
        r.node = &c;
        r.whole = c.range;
        r.offset = c.range.offset;
        const Bytes h = read_exact(src, r.offset, kChunkHeader);
        r.id = id_of(h, 0);
        r.size = int_at(h, 4, 4, kOrder);
        if (r.offset + kChunkHeader > end || r.size > end - r.offset - kChunkHeader)
            throw Failure(AG4_UNSUPPORTED, "the chunk " + aiff_shown_id(r.id) + " runs past the end of the FORM: it is not written", static_cast<int64_t>(r.offset));
        if (form.ssnd == kNone && r.id == "SSND") form.ssnd = form.chunks.size();
        if (r.id == "ID3 " || r.id == "id3 ") {
            if (form.id3 == kNone) form.id3 = form.chunks.size();
            ++form.id3_chunks;
        }
        form.chunks.push_back(std::move(r));
    }
    return form;
}

AiffTextChunks aiff_text_runs(const AiffForm& form) {
    AiffTextChunks t;
    std::vector<std::string> seen;
    bool open = false;
    for (size_t i = 0; i < form.chunks.size(); ++i) {
        const std::string& id = form.chunks[i].id;
        if (!aiff_is_text_id(id)) {
            open = false;
            continue;
        }
        if (aiff_is_once_id(id)) {
            if (std::find(seen.begin(), seen.end(), id) != seen.end()) {
                t.further.push_back(i);
                open = false;
                continue;
            }
            seen.push_back(id);
        }
        if (open)
            t.runs.back().last = i;
        else
            t.runs.push_back(AiffRun{i, i});
        open = true;
    }
    return t;
}

size_t aiff_window_end(const AiffForm& form, size_t last) {
    size_t j = last;
    while (j + 1 < form.chunks.size() && is_room(form.chunks[j + 1].id)) ++j;
    return j;
}

Window aiff_replace_window(const AiffForm& form, size_t first, size_t last, const Bytes& bytes, uint64_t max_padding, uint64_t option_padding,
                           const std::string& what) {
    Window w;
    w.first = first;
    w.last = aiff_window_end(form, last);
    const uint64_t offset = form.chunks[first].whole.offset;
    const ByteRange range{offset, form.chunks[w.last].whole.end() - offset};
    lay_out_chunks(w, range, bytes, kOrder, max_padding, option_padding, what);
    return w;
}

bool aiff_text_behind(const AiffForm& form, size_t last) {
    const size_t end = aiff_window_end(form, last);
    return end > last && end + 1 < form.chunks.size() && aiff_is_text_id(form.chunks[end + 1].id);
}

Window aiff_replace_window(const AiffForm& form, size_t first, size_t last, const Bytes& bytes, uint64_t max_padding, uint64_t option_padding,
                           const std::string& what, bool keep_apart) {
    Window w = aiff_replace_window(form, first, last, bytes, max_padding, option_padding, what);
    if (!keep_apart) return w;
    const ByteRange range{form.chunks[first].whole.offset, form.chunks[w.last].whole.end() - form.chunks[first].whole.offset};
    // A rest of 0 consumed the room that kept the runs apart; the rebuilt layout keeps a JUNK (empty for 0) behind the new bytes.
    if (w.in_place_ok && bytes.size() == range.length) {
        w.in_place_ok = false;
        w.in_place.clear();
        w.why = what + " would join the text chunks behind them: they cannot fill the window";
    }
    Bytes rebuilt = bytes;
    const Bytes junk = junk_with_payload(option_padding, kOrder);
    rebuilt.insert(rebuilt.end(), junk.begin(), junk.end());
    w.rebuilt = emit_pieces(range, {Piece{std::move(rebuilt), RangeKind::Tag}});
    return w;
}

Window aiff_removal_window(const AiffForm& form, size_t first, size_t last, uint64_t max_padding, const std::string& reason) {
    Window w;
    w.first = first;
    w.last = aiff_window_end(form, last);
    const uint64_t offset = form.chunks[first].whole.offset;
    const ByteRange range{offset, form.chunks[w.last].whole.end() - offset};
    if (range.length % 2 != 0)
        w.why = "the chunks and the room behind them end on an odd byte: the removal cannot be written in place";
    else if (range.length < kChunkHeader)
        w.why = "the chunks and the room behind them are too short for a JUNK chunk: the removal cannot be written in place";
    else if (range.length - kChunkHeader > max_padding)
        w.why = "the removal would leave a JUNK chunk with " + std::to_string(range.length - kChunkHeader) + " bytes of padding, more than MaxPadding (" +
                std::to_string(max_padding) + "): it cannot be written in place";
    else {
        w.in_place_ok = true;
        w.in_place.push_back(emit_step(range, RangeKind::Padding, junk_chunk(range.length, kOrder)));
    }
    // rebuilt: the chunks go, the room behind them stays; with no room, text chunks on both sides would become one run, so an empty JUNK stays between them
    const ByteRange removed{offset, form.chunks[last].whole.end() - offset};
    w.rebuilt.push_back(removed_step(removed, RangeKind::Tag, reason));
    for (size_t k = last + 1; k <= w.last; ++k) w.rebuilt.push_back(copy_step(form.chunks[k].whole, RangeKind::Padding));
    if (w.last == last && first > 0 && last + 1 < form.chunks.size() && aiff_is_text_id(form.chunks[first - 1].id) && aiff_is_text_id(form.chunks[last + 1].id))
        w.rebuilt.push_back(emit_step({removed.end(), 0}, RangeKind::Padding, junk_chunk(kChunkHeader, kOrder)));
    return w;
}

Window aiff_id3_window(const AiffForm& form, size_t index, const Id3v2Built& b, uint64_t max_padding, uint64_t padding) {
    Window w;
    w.first = index;
    w.last = aiff_window_end(form, index);
    const IffChunk& c = form.chunks[index];
    lay_out_id3(w, c, {c.whole.offset, form.chunks[w.last].whole.end() - c.whole.offset}, b, kOrder, max_padding, padding);
    return w;
}

Window aiff_drop_window(const AiffForm& form, size_t first, size_t last, const std::string& why, const std::string& reason) {
    Window w;
    w.first = first;
    w.last = last;
    w.why = why;
    const ByteRange range{form.chunks[first].whole.offset, form.chunks[last].whole.end() - form.chunks[first].whole.offset};
    w.rebuilt.push_back(removed_step(range, RangeKind::Tag, reason));
    return w;
}

AiffFormSteps lay_out_aiff(const FileModel& model, const ByteSource& src, const AiffForm& form, const std::vector<Window>& windows,
                           const std::vector<Step>& inserts, size_t base_step, WriteStrategy strategy, bool keep_runs_apart) {
    AiffFormSteps out;
    // The reader needs a COMM chunk, so an opened AIFF file has at least one chunk; the insertions below read the last one.  Nothing reads the chunk list
    // before this guard.
    if (form.chunks.empty()) throw Failure(AG4_INTERNAL, "the FORM of the AIFF file holds no chunk");
    // ---- in place when every rewritten region keeps its offsets, else a rebuild
    const bool always_rebuild = strategy == WriteStrategy::AlwaysRebuild;
    bool rebuild = always_rebuild || !inserts.empty();
    std::string why_not = inserts.empty() ? std::string() : "a new chunk needs room in front of SSND: it cannot be written in place";
    for (const Window& w : windows)
        if (!w.in_place_ok) {
            rebuild = true;
            why_not = w.why;
        }
    if (rebuild && strategy == WriteStrategy::InPlaceOnly) throw Failure(AG4_UNSUPPORTED, why_not);

    std::vector<const Window*> starts(form.chunks.size(), nullptr);
    for (const Window& w : windows) starts[w.first] = &w;

    // P5: the stretch of every chunk, the index of the first chunk of the run of adjacent text chunks it stands in (a chunk that is no text chunk is a
    // stretch of its own); the new bytes of a window belong to the stretch of its first chunk, the insertions to a stretch no chunk has.
    std::vector<size_t> stretch(form.chunks.size());
    for (size_t i = 0; i < form.chunks.size(); ++i)
        stretch[i] = i > 0 && aiff_is_text_id(form.chunks[i].id) && aiff_is_text_id(form.chunks[i - 1].id) ? stretch[i - 1] : i;
    const size_t inserted_stretch = form.chunks.size();

    // ---- the steps of the form node in file order; the indexes below are local (0 = the form header)
    std::vector<Step>& steps = out.steps;
    std::vector<FormPart> parts;
    const LayoutNode& n = *form.node;
    constexpr size_t header_step = 0;

    // A new chunk has an empty range at the place it stands: in front of SSND, else behind the last chunk.  D1: when the bytes written into the form so far
    // end on an odd offset (an odd last chunk without its pad byte, copied, or copied as the room of a removal window), the pad byte comes first.
    const auto put_inserts = [&] {
        const uint64_t insert_at = form.ssnd != kNone ? form.chunks[form.ssnd].whole.offset : form.chunks.back().whole.end();
        uint64_t length = 0;
        for (const Step& s : steps) length += written(s);
        if (length % 2 != 0) steps.push_back(emit_step({insert_at, 0}, RangeKind::Padding, Bytes(1, std::byte{0})));
        FormPart part;
        part.from = steps.size();
        part.stretch = inserted_stretch;
        for (Step s : inserts) {
            s.source = ByteRange{insert_at, 0};
            steps.push_back(std::move(s));
        }
        part.to = steps.size();
        parts.push_back(std::move(part));
    };
    const auto assemble = [&] {
        steps.clear();
        parts.clear();
        if (rebuild)
            steps.push_back(emit_step({n.range.offset, kFormHeader}, RangeKind::ContainerMeta, read_exact(src, n.range.offset, kFormHeader)));
        else
            steps.push_back(copy_step({n.range.offset, kFormHeader}, RangeKind::ContainerMeta));
        for (size_t i = 0; i < form.chunks.size(); ++i) {
            if (!inserts.empty() && i == form.ssnd) put_inserts();
            FormPart part;
            part.from = steps.size();
            part.stretch = stretch[i];
            if (const Window* w = starts[i]) {
                const std::vector<Step>& chosen = !always_rebuild && w->in_place_ok ? w->in_place : w->rebuilt;
                for (const Step& s : chosen) steps.push_back(s);
                i = w->last;
            } else {
                steps.push_back(copy_step(form.chunks[i].whole, kind_of(model, *form.chunks[i].node)));
                part.first_id = part.last_id = form.chunks[i].id;
                part.chunk = i;
            }
            part.to = steps.size();
            parts.push_back(std::move(part));
        }
        if (!inserts.empty() && form.ssnd == kNone) put_inserts();
    };
    // The parts whose first chunk is a text chunk directly behind a text chunk of another stretch: the reader would read the two runs as one.
    const auto joins = [&] {
        std::vector<size_t> at;   // indexes into parts
        const FormPart* prev = nullptr;
        for (size_t k = 0; k < parts.size(); ++k) {
            FormPart& p = parts[k];
            if (p.first_id.empty() && p.from < p.to) {   // a window or the insertions: the chunks their steps write
                const std::vector<std::string> ids = written_ids(steps, p.from, p.to, src);
                if (!ids.empty()) {
                    p.first_id = ids.front();
                    p.last_id = ids.back();
                }
            }
            if (p.first_id.empty()) continue;
            if (prev && prev->stretch != p.stretch && aiff_is_text_id(prev->last_id) && aiff_is_text_id(p.first_id)) at.push_back(k);
            prev = &p;
        }
        return at;
    };

    assemble();
    // Q14 as built (the header comment): a further chunk as read that the planned form makes the first of its ID gets a stretch of its own, and the chunks
    // behind it start a new one.  The IDs of the planned form are those of either layout of a window, so the first assembly decides it.
    std::vector<bool> isolated(form.chunks.size(), false);
    if (keep_runs_apart) {
        std::vector<bool> further(form.chunks.size(), false);
        for (const size_t i : aiff_text_runs(form).further) further[i] = true;
        std::vector<std::string> seen;
        bool any = false;
        for (const FormPart& p : parts) {
            const std::vector<std::string> ids = p.chunk != kNone ? std::vector<std::string>{p.first_id} : written_ids(steps, p.from, p.to, src);
            for (const std::string& id : ids) {
                if (!aiff_is_once_id(id) || std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
                seen.push_back(id);
                if (p.chunk != kNone && further[p.chunk]) {
                    isolated[p.chunk] = true;
                    any = true;
                }
            }
        }
        if (any) {
            for (size_t i = 0; i < form.chunks.size(); ++i)
                stretch[i] = i > 0 && !isolated[i] && !isolated[i - 1] && aiff_is_text_id(form.chunks[i].id) && aiff_is_text_id(form.chunks[i - 1].id) ? stretch[i - 1] : i;
            assemble();
        }
    }
    // The isolated chunk a join at parts[k] touches (itself, or the part with chunks in front of it), else kNone.
    const auto isolated_at = [&](size_t k) {
        if (parts[k].chunk != kNone && isolated[parts[k].chunk]) return parts[k].chunk;
        for (size_t j = k; j-- > 0;) {
            if (parts[j].first_id.empty()) continue;
            return parts[j].chunk != kNone && isolated[parts[j].chunk] ? parts[j].chunk : kNone;
        }
        return kNone;
    };
    if (keep_runs_apart) {
        std::vector<size_t> joined = joins();
        if (!rebuild && !joined.empty()) {
            // P5: the in-place layouts would join two runs; the windows keep them in the rebuild, which keeps the runs apart below
            uint64_t offset = n.range.offset;
            for (size_t k = 0; k < parts[joined.front()].from; ++k) offset += written(steps[k]);
            const size_t alone = isolated_at(joined.front());
            if (alone != kNone)
                why_not = "the further " + aiff_shown_id(form.chunks[alone].id) + " chunk at offset " + std::to_string(form.chunks[alone].offset) +
                          " in the file as read would be read as a run of its own: it needs an empty JUNK chunk beside it, so it cannot be written in place";
            else
                why_not = "the " + aiff_shown_id(parts[joined.front()].first_id) + " chunk at offset " + std::to_string(offset) +
                          " would join the text chunks in front of it into one run: it cannot be written in place";
            if (strategy == WriteStrategy::InPlaceOnly) throw Failure(AG4_UNSUPPORTED, why_not);
            rebuild = true;
            assemble();
            joined = joins();
        }
        // an empty JUNK (8 bytes) in front of each joining part, at the start of the range its first step stands for; from the back, so the indexes hold
        for (auto k = joined.rbegin(); k != joined.rend(); ++k) {
            const size_t at = parts[*k].from;
            steps.insert(steps.begin() + static_cast<std::ptrdiff_t>(at), emit_step({steps[at].source.offset, 0}, RangeKind::Padding, junk_chunk(kChunkHeader, kOrder)));
        }
    }
    out.rebuild = rebuild;
    const size_t to_step = steps.size();

    // ---- the form size of a rebuild
    if (rebuild) {
        WritePlan sized;   // patch_form_size works on a plan: the steps of the form alone, moved there and back
        sized.steps = std::move(steps);
        patch_form_size(sized, header_step, to_step, Endian::Big, "the FORM size");
        steps = std::move(sized.steps);
        out.patches = std::move(sized.patches);
        for (PatchField& p : out.patches) {
            p.step += base_step;
            p.from_step += base_step;
            p.to_step += base_step;
        }
    }
    return out;
}

}  // namespace ag4
