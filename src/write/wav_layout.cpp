// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/wav_layout.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "write/plan_regions.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

using namespace iff;

constexpr uint64_t kPlaceholder = 28;
constexpr uint64_t kDs64Fixed = 28, kDs64Entry = 12, kDs64TableMax = 1u << 20;
constexpr uint32_t kMinusOne = 0xFFFFFFFFu;

bool is_form_name(const std::string& n) { return n == "RIFF" || n == "RIFX" || n == "RF64" || n == "BW64"; }

// The ds64 chunk (EBU Tech 3306 A.2) that starts at `at`: the table is looked up when a chunk size of 0xFFFFFFFF needs it.
struct Ds64 {
    uint64_t form_size = 0, data_size = 0;
    uint64_t table_at = 0, entries = 0;
};

std::optional<Ds64> read_ds64(const ByteSource& src, uint64_t at) {
    const Chunk h = read_chunk(src, at, 8);
    if (h.data.size() < 8 || id_of(Bytes(h.data.begin(), h.data.end()), 0) != "ds64") return std::nullopt;
    const Bytes header(h.data.begin(), h.data.end());
    const uint64_t declared = int_at(header, 4, 4, ChunkOrder::Little);
    const uint64_t room = src.size() - std::min(src.size(), at + 8);
    const uint64_t length = std::min(declared, room);
    if (length < kDs64Fixed) return std::nullopt;
    const Bytes fixed = read_exact(src, at + 8, static_cast<size_t>(kDs64Fixed));
    Ds64 d;
    d.form_size = int_at(fixed, 0, 8, ChunkOrder::Little);
    d.data_size = int_at(fixed, 8, 8, ChunkOrder::Little);
    d.entries = std::min<uint64_t>(int_at(fixed, 24, 4, ChunkOrder::Little), (length - kDs64Fixed) / kDs64Entry);
    d.table_at = at + 8 + kDs64Fixed;
    if (d.entries * kDs64Entry > kDs64TableMax) throw Failure(AG4_UNSUPPORTED, "the table of the ds64 chunk is too large for a write", static_cast<int64_t>(at));
    return d;
}

uint64_t size_of_chunk(const ByteSource& src, const std::optional<Ds64>& ds64, const std::string& id, uint32_t declared) {
    if (declared != kMinusOne || !ds64) return declared;
    if (id == "data") return ds64->data_size;
    if (ds64->entries == 0) return declared;
    const Bytes table = read_exact(src, ds64->table_at, static_cast<size_t>(ds64->entries * kDs64Entry));
    for (uint64_t i = 0; i < ds64->entries; ++i)
        if (id_of(table, static_cast<size_t>(i * kDs64Entry)) == id) return int_at(table, static_cast<size_t>(i * kDs64Entry + 4), 8, ChunkOrder::Little);
    return declared;
}

bool is_room(const std::string& id) { return id == "JUNK" || id == "PAD "; }

bool is_placeholder(const WavForm& form, size_t i) {
    return i == 0 && (form.id == "RIFF" || form.id == "RIFX") && form.chunks[i].id == "JUNK" && form.chunks[i].size == kPlaceholder;
}

}  // namespace

WavForm read_wav_form(const std::vector<LayoutNode>& regions, const ByteSource& src) {
    WavForm form;
    size_t index = kNone;
    for (size_t i = 0; i < regions.size(); ++i)
        if (is_form_name(regions[i].name)) {
            index = i;
            break;
        }
    if (index == kNone) throw Failure(AG4_INTERNAL, "the layout of the WAVE file has no form node");
    for (size_t i = 0; i < index; ++i)   // the tags in front of the form (K1) are the only thing that may stand there
        if (!is_tag_node(regions[i]))
            throw Failure(AG4_UNSUPPORTED, "the RIFF form does not start the file and no tag stands in front of it: it is not written", static_cast<int64_t>(regions[i].range.offset));
    form.node = &regions[index];
    form.id = form.node->name;
    form.order = form.id == "RIFX" ? ChunkOrder::Big : ChunkOrder::Little;
    form.sixty_four = form.id == "RF64" || form.id == "BW64";
    const uint64_t begin = form.node->range.offset, end = form.node->range.end();
    const Bytes head = read_exact(src, begin, kFormHeader);
    form.size32 = static_cast<uint32_t>(int_at(head, 4, 4, form.order));

    std::optional<Ds64> ds64;
    for (const LayoutNode& c : form.node->children) {
        if (c.name == "header") continue;
        if (c.name == "unreadable chunks")
            throw Failure(AG4_UNSUPPORTED, "the RIFF form holds bytes that are no chunks: it is not written", static_cast<int64_t>(c.range.offset));
        IffChunk r;
        r.node = &c;
        r.whole = c.range;
        r.offset = c.range.offset;
        const Bytes h = read_exact(src, r.offset, kChunkHeader);
        r.id = id_of(h, 0);
        if (form.sixty_four && form.chunks.empty() && r.id == "ds64") {
            ds64 = read_ds64(src, r.offset);
            form.ds64_usable = ds64.has_value();
        }
        r.size = size_of_chunk(src, ds64, r.id, static_cast<uint32_t>(int_at(h, 4, 4, form.order)));
        if (r.offset + kChunkHeader > end || r.size > end - r.offset - kChunkHeader)
            throw Failure(AG4_UNSUPPORTED, "the chunk " + r.id + " runs past the end of the RIFF form: it is not written", static_cast<int64_t>(r.offset));
        if (form.wave_data == kNone) {
            const bool wavl = r.id == "LIST" && r.size >= 4 && id_of(read_exact(src, r.offset + kChunkHeader, 4), 0) == "wavl";
            if (r.id == "data" || wavl) form.wave_data = form.chunks.size();
        }
        if (form.info == kNone && r.id == "LIST" && r.size >= 4 && id_of(read_exact(src, r.offset + kChunkHeader, 4), 0) == "INFO") form.info = form.chunks.size();
        if (r.id == "id3 " || r.id == "ID3 ") {
            if (form.id3 == kNone) form.id3 = form.chunks.size();
            ++form.id3_chunks;
        }
        form.chunks.push_back(std::move(r));
    }
    if (form.wave_data == kNone) throw Failure(AG4_INTERNAL, "the layout of the WAVE file has no wave data");

    uint64_t form_size = form.size32;
    if (form.sixty_four && form.size32 == kMinusOne && ds64) form_size = ds64->form_size;
    if (form_size > src.size() || 8 + form_size > src.size() - begin)
        throw Failure(AG4_UNSUPPORTED, "the RIFF form runs past the end of the file: it is not written", static_cast<int64_t>(begin));
    return form;
}

InfoEncoding wav_info_encoding(const WavForm& form, const ByteSource& src) {
    InfoEncoding choice;
    for (const IffChunk& c : form.chunks) {
        if (c.id != "CSET") continue;
        if (c.size >= 2) {
            const uint16_t code_page = static_cast<uint16_t>(read_int(src, c.offset + kChunkHeader, 2, form.order));
            if (const std::optional<Encoding> e = code_page_encoding(code_page))
                choice.encoding = *e;
            else
                choice.supported = false;
        }
        break;
    }
    return choice;
}

size_t wav_window_end(const WavForm& form, size_t i) {
    size_t j = i;
    while (j + 1 < form.chunks.size() && is_room(form.chunks[j + 1].id) && !is_placeholder(form, j + 1)) ++j;
    return j;
}

Window wav_replace_window(const WavForm& form, size_t index, const Bytes& chunk, uint64_t max_padding, uint64_t option_padding, const std::string& what) {
    const IffChunk& c = form.chunks[index];
    Window w;
    w.first = index;
    w.last = wav_window_end(form, index);
    const ByteRange range{c.whole.offset, form.chunks[w.last].whole.end() - c.whole.offset};
    lay_out_chunks(w, range, chunk, form.order, max_padding, option_padding, what);
    return w;
}

Window wav_removal_window(const WavForm& form, size_t index, uint64_t max_padding, const std::string& reason) {
    const IffChunk& c = form.chunks[index];
    Window w;
    w.first = index;
    w.last = wav_window_end(form, index);
    const ByteRange range{c.whole.offset, form.chunks[w.last].whole.end() - c.whole.offset};
    // in place: one JUNK chunk of the whole window (lay_out_chunks of no bytes, as Padding); it needs an even length of at least a chunk header
    if (range.length % 2 != 0)
        w.why = "the chunk and the room behind it end on an odd byte: the removal cannot be written in place";
    else if (range.length < kChunkHeader)
        w.why = "the chunk and the room behind it are too short for a JUNK chunk: the removal cannot be written in place";
    else if (range.length - kChunkHeader > max_padding)
        w.why = "the removal would leave a JUNK chunk with " + std::to_string(range.length - kChunkHeader) + " bytes of padding, more than MaxPadding (" +
                std::to_string(max_padding) + "): it cannot be written in place";
    else {
        w.in_place_ok = true;
        w.in_place.push_back(emit_step(range, RangeKind::Padding, junk_chunk(range.length, form.order)));
    }
    // rebuilt: the chunk goes, the room chunks behind it are copied
    w.rebuilt.push_back(removed_step(c.whole, RangeKind::Tag, reason));
    for (size_t k = index + 1; k <= w.last; ++k) w.rebuilt.push_back(copy_step(form.chunks[k].whole, RangeKind::Padding));
    return w;
}

Window wav_id3_window(const WavForm& form, size_t index, const Id3v2Built& b, uint64_t max_padding, uint64_t padding) {
    const IffChunk& c = form.chunks[index];
    Window w;
    w.first = index;
    w.last = wav_window_end(form, index);
    lay_out_id3(w, c, {c.whole.offset, form.chunks[w.last].whole.end() - c.whole.offset}, b, form.order, max_padding, padding);
    return w;
}

Window wav_drop_window(const WavForm& form, size_t index, const std::string& what, const std::string& reason) {
    Window w;
    w.first = w.last = index;
    w.why = "the " + what + " is removed by SecondaryTagPolicy::Remove: it cannot be written in place";
    w.rebuilt.push_back(removed_step(form.chunks[index].whole, RangeKind::Tag, reason));
    return w;
}

WavFormSteps lay_out_wav(const FileModel& model, const ByteSource& src, const WavForm& form, const std::vector<Window>& windows, const std::vector<Step>& inserts,
                         size_t base_step, WriteStrategy strategy) {
    WavFormSteps out;
    // ---- in place when every rewritten region keeps its offsets, else a rebuild
    const bool always_rebuild = strategy == WriteStrategy::AlwaysRebuild;
    bool rebuild = always_rebuild || !inserts.empty();
    std::string why_not = inserts.empty() ? std::string() : "a new chunk needs room in front of the wave data: it cannot be written in place";
    for (const Window& w : windows)
        if (!w.in_place_ok) {
            rebuild = true;
            why_not = w.why;
        }
    if (rebuild && strategy == WriteStrategy::InPlaceOnly) throw Failure(AG4_UNSUPPORTED, why_not);
    const bool insertion = !inserts.empty();
    if (rebuild && form.sixty_four && !form.ds64_usable)
        throw Failure(AG4_UNSUPPORTED, "the " + form.id + " form has no usable ds64 chunk as its first chunk: its sizes cannot be rewritten");
    out.rebuild = rebuild;

    std::vector<const Window*> starts(form.chunks.size(), nullptr);
    for (const Window& w : windows) starts[w.first] = &w;

    // ---- the steps of the form node in file order; the indexes below are local (0 = the form header)
    std::vector<Step>& steps = out.steps;
    const LayoutNode& n = *form.node;
    constexpr size_t header_step = 0;
    size_t ds64_step = kNone;
    if (rebuild)
        steps.push_back(emit_step({n.range.offset, kFormHeader}, RangeKind::ContainerMeta, read_exact(src, n.range.offset, kFormHeader)));
    else
        steps.push_back(copy_step({n.range.offset, kFormHeader}, RangeKind::ContainerMeta));
    for (size_t i = 0; i < form.chunks.size(); ++i) {
        const IffChunk& c = form.chunks[i];
        if (rebuild && i == 0 && form.sixty_four) {   // the header of ds64 and riffSize are patched
            ds64_step = steps.size();
            steps.push_back(emit_step({c.whole.offset, 16}, RangeKind::ContainerMeta, read_exact(src, c.whole.offset, 16)));
            steps.push_back(copy_step({c.whole.offset + 16, c.whole.length - 16}, RangeKind::ContainerMeta));
            continue;
        }
        if (insertion && i == form.wave_data)
            for (const Step& s : inserts) steps.push_back(s);
        if (const Window* w = starts[i]) {
            const std::vector<Step>& chosen = !always_rebuild && w->in_place_ok ? w->in_place : w->rebuilt;
            for (const Step& s : chosen) steps.push_back(s);
            i = w->last;
            continue;
        }
        steps.push_back(copy_step(c.whole, kind_of(model, *c.node)));
    }
    const size_t to_step = steps.size();

    // ---- the form size of a rebuild
    if (rebuild) {
        if (!form.sixty_four) {
            WritePlan sized;   // patch_form_size works on a plan: the steps of the form alone, moved there and back
            sized.steps = std::move(steps);
            patch_form_size(sized, header_step, to_step, form.order == ChunkOrder::Big ? Endian::Big : Endian::Little, "the RIFF size");
            steps = std::move(sized.steps);
            out.patches = std::move(sized.patches);
        } else {
            uint64_t length = 0;
            for (size_t k = header_step; k < to_step; ++k) {
                if (!checked_add(length, new_length(steps[k]), length)) throw Failure(AG4_LIMIT_EXCEEDED, "the new RIFF form is too large");
            }
            const uint64_t value = length - 8;
            auto patch = [&](size_t step, uint64_t at, uint8_t width, Endian endian, const char* what) {
                out.patches.push_back(PatchField{step, at, width, endian, value, header_step, to_step, 8, what});
            };
            patch(ds64_step, 8, 8, Endian::Little, "the riffSize of the ds64 chunk");
            if (form.size32 != kMinusOne) {
                if (value <= 0xFFFFFFFFull) {
                    patch(header_step, 4, 4, Endian::Little, "the 32-bit form size");
                } else {
                    for (size_t k = 4; k < 8; ++k) steps[header_step].bytes[k] = std::byte{0xFF};
                }
            }
        }
        for (PatchField& p : out.patches) {
            p.step += base_step;
            p.from_step += base_step;
            p.to_step += base_step;
        }
    }
    return out;
}

}  // namespace ag4
