// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/iff_plan.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/fields.hpp"
#include "tags/fields_write.hpp"

#include <algorithm>
#include <utility>

namespace ag4::iff {

Bytes read_exact(const ByteSource& src, uint64_t at, size_t n) {
    const Chunk c = read_chunk(src, at, n);
    if (c.data.size() != n) throw Failure(AG4_UNSUPPORTED, "the bytes of the form cannot be read", static_cast<int64_t>(at));
    return Bytes(c.data.begin(), c.data.end());
}

uint64_t int_at(const Bytes& b, size_t at, int n, ChunkOrder order) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) {
        const uint64_t byte = static_cast<uint8_t>(b[at + static_cast<size_t>(order == ChunkOrder::Little ? n - 1 - i : i)]);
        v = (v << 8) | byte;
    }
    return v;
}

uint64_t read_int(const ByteSource& src, uint64_t at, int n, ChunkOrder order) { return int_at(read_exact(src, at, static_cast<size_t>(n)), 0, n, order); }

std::string id_of(const Bytes& b, size_t at) {
    std::string id(4, ' ');
    for (size_t i = 0; i < 4; ++i) id[i] = static_cast<char>(static_cast<uint8_t>(b[at + i]));
    return id;
}

void put32(Bytes& out, uint64_t v, ChunkOrder order) {
    for (int i = 0; i < 4; ++i) {
        const int shift = 8 * (order == ChunkOrder::Little ? i : 3 - i);
        out.push_back(static_cast<std::byte>((v >> shift) & 0xFF));
    }
}

Bytes junk_with_payload(uint64_t payload, ChunkOrder order) {
    Bytes out;
    for (char c : {'J', 'U', 'N', 'K'}) out.push_back(static_cast<std::byte>(c));
    put32(out, payload, order);
    out.insert(out.end(), static_cast<size_t>(payload + (payload & 1)), std::byte{0});
    return out;
}

Bytes junk_chunk(uint64_t total, ChunkOrder order) { return junk_with_payload(total - kChunkHeader, order); }

std::vector<Step> emit_pieces(ByteRange superseded, std::vector<Piece> pieces) {
    std::vector<Step> out;
    for (size_t k = 0; k < pieces.size(); ++k) out.push_back(emit_step(k == 0 ? superseded : ByteRange{superseded.end(), 0}, pieces[k].kind, std::move(pieces[k].bytes)));
    return out;
}

Bytes chunk_header(const std::string& id, uint64_t payload, ChunkOrder order) {
    Bytes out;
    for (char c : id) out.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
    put32(out, payload, order);
    return out;
}

std::vector<Piece> id3_chunk_pieces(const std::string& id, Bytes tag, ChunkOrder order) {
    std::vector<Piece> pieces;
    const bool odd = tag.size() % 2 != 0;
    pieces.push_back(Piece{chunk_header(id, tag.size(), order), RangeKind::ContainerMeta});
    pieces.push_back(Piece{std::move(tag), RangeKind::Tag});
    if (odd) pieces.push_back(Piece{Bytes(1, std::byte{0}), RangeKind::Padding});
    return pieces;
}

EditSet removals_of(const EditSet& edits) {
    EditSet out;
    for (const FieldEdit& e : edits.edits())
        if (!e.value) out.remove(e.field);
    return out;
}

Bytes with_room(const Bytes& bytes, uint64_t option_padding, ChunkOrder order) {
    Bytes out = bytes;
    if (option_padding > 0) {
        const Bytes j = junk_with_payload(option_padding, order);
        out.insert(out.end(), j.begin(), j.end());
    }
    return out;
}

void lay_out_chunks(Window& w, ByteRange range, const Bytes& bytes, ChunkOrder order, uint64_t max_padding, uint64_t option_padding, const std::string& what) {
    const uint64_t size = bytes.size();
    if (size <= range.length) {
        const uint64_t rest = range.length - size;
        if (rest == 0 || (rest >= kChunkHeader && rest % 2 == 0 && rest - kChunkHeader <= max_padding)) {
            Bytes out = bytes;
            if (rest > 0) {
                const Bytes j = junk_chunk(rest, order);
                out.insert(out.end(), j.begin(), j.end());
            }
            w.in_place_ok = true;
            w.in_place = emit_pieces(range, {Piece{std::move(out), RangeKind::Tag}});
        }
    }
    if (!w.in_place_ok)
        w.why = what + " of " + std::to_string(size) + " bytes cannot fit the " + std::to_string(range.length) +
                " bytes of the region and the room behind it: it cannot be written in place";
    w.rebuilt = emit_pieces(range, {Piece{with_room(bytes, option_padding, order), RangeKind::Tag}});
}

void lay_out_id3(Window& w, const IffChunk& c, ByteRange range, const Id3v2Built& b, ChunkOrder order, uint64_t max_padding, uint64_t padding) {
    const uint64_t min = id3v2_min_size(b);
    const uint64_t payload = range.length - kChunkHeader;   // the new tag fills the chunk and the room behind it
    const std::string region = "the " + c.id.substr(0, c.id.find_last_not_of(' ') + 1) + " chunk and the room behind it";
    if (range.length % 2 != 0)
        w.why = region + " end on an odd byte: the chunk cannot be written in place";
    else if (min > payload)
        w.why = "the new ID3v2 tag needs " + std::to_string(min) + " bytes, " + region + " have " + std::to_string(payload) +
                ": it cannot be written in place";
    else if (payload - min > max_padding)
        w.why = "the new ID3v2 tag would leave " + std::to_string(payload - min) + " bytes of padding, more than MaxPadding (" + std::to_string(max_padding) +
                "): it cannot be written in place";
    else
        w.in_place_ok = true;
    if (w.in_place_ok) {
        Bytes tag = finish_id3v2_tag(b, payload);
        if (range.length == c.whole.length && c.size == payload) {   // only the tag changes: the header stays
            w.in_place.push_back(copy_step({c.offset, kChunkHeader}, RangeKind::ContainerMeta));
            w.in_place.push_back(emit_step({c.offset + kChunkHeader, payload}, RangeKind::Tag, std::move(tag)));
        } else {
            w.in_place.push_back(emit_step({c.offset, kChunkHeader}, RangeKind::ContainerMeta, chunk_header(c.id, payload, order)));
            w.in_place.push_back(emit_step({c.offset + kChunkHeader, payload}, RangeKind::Tag, std::move(tag)));
        }
    }
    uint64_t total = 0;
    if (!checked_add(min, padding, total)) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag with its padding is too large");
    w.rebuilt = emit_pieces(range, id3_chunk_pieces(c.id, finish_id3v2_tag(b, total), order));
}

void info_bytes_behind_tag(WritePlan& plan, const ByteSource& src, const IffChunk& c, const TagInstance& tag) {
    const uint64_t payload_end = c.offset + kChunkHeader + c.size;
    if (tag.range.end() >= payload_end) return;
    constexpr uint64_t kBlock = 64 * 1024;   // read_form has checked that the chunk lies in the file; the first byte that is not zero ends the reading
    for (uint64_t at = tag.range.end(); at < payload_end; at += kBlock) {
        const Bytes block = read_exact(src, at, static_cast<size_t>(std::min(kBlock, payload_end - at)));
        if (std::any_of(block.begin(), block.end(), [](std::byte x) { return x != std::byte{0}; })) {
            plan.infos.push_back("the " + c.id.substr(0, c.id.find_last_not_of(' ') + 1) + " chunk holds " + std::to_string(payload_end - tag.range.end()) + " bytes behind its tag that are not all zero: the rewrite does not keep them");
            return;
        }
    }
}

void check_front_tags(const FileModel& model, const std::vector<LayoutNode>& regions, const LayoutNode* form, const TagInstance* front, const std::string& form_name) {
    for (const LayoutNode& n : regions) {   // a front tag the reader could not read comes before the primary one: it would be the primary (K1e)
        if (&n == form || (front && n.range.offset >= front->range.offset)) break;
        if (n.name == "id3v2" && !tag_at(model, n.range))
            throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag in front of the " + form_name + " form cannot be read: it is not rewritten", static_cast<int64_t>(n.range.offset));
    }
}

Id3v2WriteOptions id3_write_options(const ConfigValues& config) {
    Id3v2WriteOptions options;
    options.version = static_cast<uint8_t>(config.get_int(AG4_OPT_ID3V2_VERSION));
    options.encoding = config.get_enum<Id3v2Encoding>(AG4_OPT_ID3V2_ENCODING);
    options.padding = static_cast<uint64_t>(config.get_int(AG4_OPT_PADDING_ID3V2));
    return options;
}

bool id3v1_changes(const FileModel& model, const EditSet& edits, SecondaryTagPolicy policy) {
    return policy != SecondaryTagPolicy::Leave && touches_id3v1(edits) &&
           std::any_of(model.tags.begin(), model.tags.end(), [](const TagInstance& t) { return t.type == TagType::Id3v1; });
}

void decide_mode(WritePlan& plan, WriteStrategy strategy) {
    plan.mode = strategy != WriteStrategy::AlwaysRebuild && plan.in_place_capable() ? PlanMode::InPlace : PlanMode::Rebuild;
    if (strategy == WriteStrategy::InPlaceOnly && plan.mode != PlanMode::InPlace)
        throw Failure(AG4_UNSUPPORTED, "the changes cannot be written in place (WriteStrategy InPlaceOnly)");
}

void copy_all(WritePlan& plan, const FileModel& model, const std::vector<LayoutNode>& regions, const LayoutNode* form, OutsideRegions& outside, WriteStrategy strategy, bool with_tags) {
    for (const LayoutNode& n : regions) {
        if (with_tags && &n != form)
            outside.step(plan, n, kind_of(model, n));
        else
            plan.steps.push_back(copy_step(n.range, kind_of(model, n)));
    }
    if (with_tags) outside.finish(plan);
    decide_mode(plan, strategy);
}

std::vector<Field> removed_or_emptied(const EditSet& edits) {
    std::vector<Field> out;
    for (const FieldEdit& e : edits.edits())
        if (!e.value || e.value->empty()) out.push_back(e.field);
    return out;
}

namespace {

// Whether the tag is in the file unchanged after the save: not one of `rewritten`, and not the ID3v1 tag behind the form, which OutsideRegions drops under Remove and takes a removal into under SyncExisting.
// APE, Lyrics3, a second tag in front, a second ID3 chunk and a second INFO list are copied under every policy.
bool tag_stays(const TagInstance& t, const std::vector<const TagInstance*>& rewritten, SecondaryTagPolicy policy) {
    if (std::find(rewritten.begin(), rewritten.end(), &t) != rewritten.end()) return false;
    return !(t.type == TagType::Id3v1 && t.position == TagPosition::End && policy != SecondaryTagPolicy::Leave);
}

// G2: whether the field still reads from the ID3v2 tag after the frame the reader takes it from is emptied (the serializer sets the first frame only).
// The frame is found with the reader's own selection: the one whose emptying changes what the tag reads.  Not for the number and date fields, which are
// parts of one frame.
bool id3v2_frame_remains(const TagInstance& tag, Field f) {
    if (f == Field::Track || f == Field::TrackTotal || f == Field::Disc || f == Field::DiscTotal || f == Field::Year || f == Field::Date) return false;
    const std::vector<std::string> before = field_values(tag, f);
    if (before.empty()) return false;
    for (size_t i = 0; i < tag.items.size(); ++i) {
        if (tag.items[i].texts.empty()) continue;
        TagInstance copy = tag;
        copy.items[i].texts.assign(copy.items[i].texts.size(), std::string());
        const std::vector<std::string> after = field_values(copy, f);
        if (after != before) return !after.empty();
    }
    return false;
}

}  // namespace

void warn_removed_still_reads(WritePlan& plan, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& rewritten, const std::vector<const TagInstance*>& kept_id3,
                              SecondaryTagPolicy policy) {
    const std::vector<Field> removed = removed_or_emptied(edits);
    const auto label = [&](const TagInstance& t) -> std::string {
        const auto is_first = [&](TagType type) { return &*std::find_if(model.tags.begin(), model.tags.end(), [&](const TagInstance& x) { return x.type == type; }) == &t; };
        if (t.type == TagType::AiffText) return "a text chunk";
        if (t.type == TagType::RiffInfo) return is_first(t.type) ? "the INFO list" : "a second INFO list";
        if (t.type == TagType::Id3v2InContainer) return is_first(t.type) ? "the ID3 chunk" : "a second ID3 chunk";
        if (t.type == TagType::Id3v1) return "the ID3v1 tag";
        return "the " + tag_label(t) + " tag";
    };
    for (const Field f : removed) {
        // the tag the field reads from after the save: the reader's order among those that stay
        const TagInstance* source = field_source(model, f, [&](const TagInstance& t) { return tag_stays(t, rewritten, policy); });
        if (source) {
            plan.warnings.push_back(label(*source) + " still holds " + field_name(f) + ": it is not changed, so the field still reads its value");
            continue;
        }
        // G2: a `""` empties one frame of the primary; the field reads on when another frame of it holds a value
        const FieldEdit* e = edits.find(f);
        if (!e || !e->value) continue;
        for (const TagInstance* t : kept_id3)
            if (id3v2_frame_remains(*t, f)) {
                plan.warnings.push_back(label(*t) + " holds another frame of " + field_name(f) + ": only one is emptied, so the field still reads its value");
                break;
            }
    }
}

std::vector<std::string> removed_still_reads(const FileModel& model, const EditSet& edits, const std::function<bool(const TagInstance&)>& stays,
                                             const std::vector<const TagInstance*>& kept_id3) {
    WritePlan plan;   // the label and the frame rule of warn_removed_still_reads, with `stays` in place of tag_stays
    const std::vector<Field> removed = removed_or_emptied(edits);
    const auto label = [&](const TagInstance& t) -> std::string {
        const auto is_first = [&](TagType type) { return &*std::find_if(model.tags.begin(), model.tags.end(), [&](const TagInstance& x) { return x.type == type; }) == &t; };
        if (t.type == TagType::AiffText) return "a text chunk";
        if (t.type == TagType::RiffInfo) return is_first(t.type) ? "the INFO list" : "a second INFO list";
        if (t.type == TagType::Id3v2InContainer) return is_first(t.type) ? "the ID3 chunk" : "a second ID3 chunk";
        if (t.type == TagType::Id3v1) return "the ID3v1 tag";
        return "the " + tag_label(t) + " tag";
    };
    for (const Field f : removed) {
        const TagInstance* source = field_source(model, f, [&](const TagInstance& t) { return stays(t); });
        if (source) {
            plan.warnings.push_back(label(*source) + " still holds " + field_name(f) + ": it is not changed, so the field still reads its value");
            continue;
        }
        const FieldEdit* e = edits.find(f);
        if (!e || !e->value) continue;
        for (const TagInstance* t : kept_id3)
            if (id3v2_frame_remains(*t, f)) {
                plan.warnings.push_back(label(*t) + " holds another frame of " + field_name(f) + ": only one is emptied, so the field still reads its value");
                break;
            }
    }
    return std::move(plan.warnings);
}

void take_shown_values_if(EditSet& target, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& primary,
                          const std::function<bool(const TagInstance&)>& goes) {
    static constexpr Field kFields[] = {Field::Title, Field::Artist, Field::Album, Field::AlbumArtist, Field::Composer, Field::Genre, Field::Date, Field::Track, Field::TrackTotal, Field::Disc,
                                        Field::DiscTotal, Field::Comment, Field::Lyrics, Field::Copyright, Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation, Field::Rating,
                                        Field::ReplayGainTrack, Field::ReplayGainAlbum};
    const auto slash_in = [&](Field number) {
        const FieldEdit* e = edits.find(number);
        return e && e->value && e->value->find('/') != std::string::npos;
    };
    for (const Field f : kFields) {
        if (edits.find(f) || (f == Field::Date && edits.find(Field::Year))) continue;
        if ((f == Field::TrackTotal && slash_in(Field::Track)) || (f == Field::DiscTotal && slash_in(Field::Disc))) continue;
        const bool held = std::any_of(primary.begin(), primary.end(), [&](const TagInstance* t) { return !field_values(*t, f).empty(); });
        if (held) continue;
        const TagInstance* source = field_source(model, f);
        if (!source || !goes(*source)) continue;
        target.set(f, field_values(model, f)[0]);
    }
}

bool id3v2_holds(const FileModel& model, Field field) {
    return std::any_of(model.tags.begin(), model.tags.end(), [&](const TagInstance& t) { return (is_id3v2(t.type) || t.type == TagType::Id3v2InContainer) && !field_values(t, field).empty(); });
}

void take_shown_values(EditSet& target, const FileModel& model, const EditSet& edits, const std::vector<const TagInstance*>& primary, const std::vector<const TagInstance*>& rewritten) {
    static constexpr Field kFields[] = {Field::Title, Field::Artist, Field::Album, Field::AlbumArtist, Field::Composer, Field::Genre, Field::Date, Field::Track, Field::TrackTotal, Field::Disc,
                                        Field::DiscTotal, Field::Comment, Field::Lyrics, Field::Copyright, Field::Encoder, Field::Bpm, Field::Isrc, Field::Compilation, Field::Rating,
                                        Field::ReplayGainTrack, Field::ReplayGainAlbum};
    // a number with a slash sets its total too (I3): a total taken here would override it
    const auto slash_in = [&](Field number) {
        const FieldEdit* e = edits.find(number);
        return e && e->value && e->value->find('/') != std::string::npos;
    };
    for (const Field f : kFields) {
        if (edits.find(f) || (f == Field::Date && edits.find(Field::Year))) continue;
        if ((f == Field::TrackTotal && slash_in(Field::Track)) || (f == Field::DiscTotal && slash_in(Field::Disc))) continue;
        const bool held = std::any_of(primary.begin(), primary.end(), [&](const TagInstance* t) { return !field_values(*t, f).empty(); });
        if (held) continue;
        const TagInstance* source = field_source(model, f);
        if (!source || tag_stays(*source, rewritten, SecondaryTagPolicy::Remove)) continue;   // F1: nothing to read, or it reads on from where it is
        target.set(f, field_values(model, f)[0]);
    }
}

Id3v2Built build_taken_id3v2(const TagInstance* primary, const ByteSource& src, const EditSet& taken, const EditSet& edits, const Id3v2WriteOptions& options) {
    EditSet kept;
    std::vector<std::string> warnings;
    for (const FieldEdit& e : taken.edits()) {
        if (!e.value)
            kept.remove(e.field);
        else if (edits.find(e.field) || id3v2_takes_value(e.field, *e.value, primary, options))
            kept.set(e.field, *e.value);
        else
            warnings.push_back(std::string("the ID3v2 tag cannot hold the value of ") + field_name(e.field) + ": it is left out");
    }
    Id3v2Built built = build_id3v2_frames(primary, src, kept, options);
    built.warnings.insert(built.warnings.end(), warnings.begin(), warnings.end());
    return built;
}

void patch_form_size(WritePlan& plan, size_t header_step, size_t to_step, Endian endian, const char* what) {
    uint64_t length = 0;
    for (size_t k = header_step; k < to_step; ++k) {
        if (!checked_add(length, new_length(plan.steps[k]), length)) throw Failure(AG4_LIMIT_EXCEEDED, std::string(what) + " is too large");
    }
    plan.patches.push_back(PatchField{header_step, 4, 4, endian, length - 8, header_step, to_step, 8, what});
}

}  // namespace ag4::iff
