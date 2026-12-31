// SPDX-License-Identifier: LGPL-2.1-or-later
#include "write/mp4_tag_plan.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "formats/mp4_box.hpp"
#include "formats/tag_extents.hpp"
#include "tags/ape.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_write.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "tags/mp4_udta_write.hpp"
#include "write/around_audio_plan.hpp"
#include "write/mp4_layout.hpp"
#include "write/plan_regions.hpp"
#include "write/resolve_fields.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ag4 {
namespace {

constexpr const char* kJunk = "data behind the boxes";   // the reader's node for bytes between the last box and the tags

const LayoutNode* child(const LayoutNode* n, const std::string& name) noexcept {
    if (n == nullptr) return nullptr;
    for (const LayoutNode& c : n->children)
        if (c.name == name) return &c;
    return nullptr;
}

// The `meta` of moov/udta, as the layout chooses it: in the first `udta` that has one.
const LayoutNode* movie_meta(const FileModel& model) noexcept {
    const LayoutNode* moov = child(&model.layout, "moov");
    if (moov == nullptr) return nullptr;
    for (const LayoutNode& u : moov->children)
        if (u.name == "udta")
            if (const LayoutNode* meta = child(&u, "meta")) return meta;
    return nullptr;
}

// The first box as an `ftyp`; nothing for another box.
std::optional<Mp4Box> ftyp_of(const std::vector<LayoutNode>& regions, size_t first_box) {
    if (first_box >= regions.size() || regions[first_box].name != "ftyp" || regions[first_box].range.length < 8) return std::nullopt;
    const ByteRange& r = regions[first_box].range;
    Mp4Box ftyp;
    ftyp.type = mp4_type("ftyp");
    ftyp.range = r;
    ftyp.header_size = 8;
    ftyp.payload = {r.offset + 8, r.length - 8};
    return ftyp;
}

bool is_quicktime(const std::vector<LayoutNode>& regions, size_t first_box, const ByteSource& src) {
    if (first_box >= regions.size() || regions[first_box].name != "ftyp") return true;
    const std::optional<Mp4Box> ftyp = ftyp_of(regions, first_box);
    return ftyp && mp4_is_quicktime(src, *ftyp);
}

// Whether `ftyp` names a brand of 3GPP or 3GPP2 (3gp4, 3gr6, 3g2a, ...).
bool is_3gpp(const std::vector<LayoutNode>& regions, size_t first_box, const ByteSource& src) {
    const std::optional<Mp4Box> ftyp = ftyp_of(regions, first_box);
    if (!ftyp) return false;
    const Chunk c = read_chunk(src, ftyp->payload.offset, static_cast<size_t>(std::min<uint64_t>(ftyp->payload.length, 256)));
    for (size_t i = 0; i + 4 <= c.data.size(); i += i == 0 ? 8 : 4)   // the major brand, the minor version, then the compatible brands
        if (c.data[i] == std::byte{'3'} && c.data[i + 1] == std::byte{'g'}) return true;
    return false;
}

// ---- the tags of the movie

// Where a tag stands in `moov`: 1 in moov/meta, 2 directly in moov/udta, 3 in moov/udta/meta; 0 elsewhere.
int place_in_movie(const FileModel& model, const TagInstance& t) noexcept {
    const auto holds = [&](const LayoutNode& n) { return n.range.offset <= t.range.offset && t.range.offset < n.range.end(); };
    const LayoutNode* moov = child(&model.layout, "moov");
    if (moov == nullptr || !holds(*moov)) return 0;
    for (const LayoutNode& n : moov->children) {
        if (!holds(n)) continue;
        if (n.name == "meta") return 1;
        if (n.name != "udta") return 0;
        for (const LayoutNode& k : n.children)
            if (holds(k)) return k.name == "meta" ? 3 : 2;
        return 2;
    }
    return 0;
}

// The tags of the movie beside which no new one of the type can stand, the one whose place a new one takes first: moov/meta in front of moov/udta/meta, then in file order.
std::vector<const TagInstance*> movie_tags(const FileModel& model, TagType type) {
    std::vector<const TagInstance*> out;
    if (type == TagType::Mp4Ilst) {
        if (const TagInstance* list = mp4_movie_list(model)) out.push_back(list);
        return out;
    }
    const bool user_data = type == TagType::Mp4Udta || type == TagType::Asset3gpp;
    for (const TagInstance& t : model.tags)
        if (const int place = t.type == type ? place_in_movie(model, t) : 0; place != 0 && (place == 2) == user_data) out.push_back(&t);
    std::sort(out.begin(), out.end(), [&](const TagInstance* a, const TagInstance* b) {
        const int x = place_in_movie(model, *a), y = place_in_movie(model, *b);
        return x != y ? x < y : a->range.offset < b->range.offset;
    });
    return out;
}

Mp4Place new_place(TagType type) {
    switch (type) {
        case TagType::Mp4Ilst: return {{}, Mp4New::MovieIlst};
        case TagType::Mp4Mdta: return {{}, Mp4New::MovieMeta, mp4_type("mdta")};
        case TagType::Id3v2InContainer: return {{}, Mp4New::MovieMeta, mp4_type("ID32")};
        default: return {{}, Mp4New::MovieUserData};
    }
}

// The removed tag whose place the new one of the type takes: one rewrite, as if the tag had changed.  nullptr: the new one goes to its own place.
const TagInstance* place_taken(const FileModel& model, const ByteSource& src, ByteRange boxes, const TagEdits& edits, const ConfigValues& config, TagType type) {
    for (const TagInstance* t : movie_tags(model, type)) {
        const TagEdit* e = edits.find(t->id);
        if (e == nullptr || !e->removed) continue;
        // S31: what awaits a tag in moov/meta comes in front of FFmpeg's place
        if (type == TagType::Mp4Mdta && place_in_movie(model, *t) == 3 && mp4_movie_meta_awaits_mdta(src, boxes, config)) return nullptr;
        return t;
    }
    return nullptr;
}

const char* name_of(TagType type) noexcept {
    switch (type) {
        case TagType::Mp4Ilst: return "iTunes metadata (ilst)";
        case TagType::Mp4Mdta: return "QuickTime metadata (mdta)";
        case TagType::Mp4Udta: return "QuickTime user data";
        case TagType::Asset3gpp: return "3GPP boxes";
        default: return "ID3v2 tags (ID32)";
    }
}

// ---- the boxes of a new `mdta` tag and of ID32

uint32_t be32_at(const std::vector<std::byte>& b, size_t at) noexcept {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) v = v << 8 | std::to_integer<uint32_t>(b[at + i]);
    return v;
}

// `emptied`, the boxes a removed tag leaves, with the `keys` and the `ilst` of the new tag in place of the empty ones; what stands between them stays.
std::vector<std::byte> in_place_of(const std::vector<std::byte>& emptied, const std::vector<std::byte>& fresh) {
    const auto each = [](const std::vector<std::byte>& boxes, const auto& f) {
        for (size_t at = 0; at + 8 <= boxes.size();) {
            uint64_t size = be32_at(boxes, at);
            if (size == 1 && at + 16 <= boxes.size()) size = static_cast<uint64_t>(be32_at(boxes, at + 8)) << 32 | be32_at(boxes, at + 12);
            if (size < 8 || size > boxes.size() - at) throw Failure(AG4_INTERNAL, "the boxes of mdta metadata do not follow each other");
            f(be32_at(boxes, at + 4), std::span(boxes).subspan(at, static_cast<size_t>(size)));
            at += static_cast<size_t>(size);
        }
    };
    std::vector<std::byte> out;
    each(emptied, [&](uint32_t type, std::span<const std::byte> old) {
        std::span<const std::byte> bytes = old;
        if (type == mp4_type("keys") || type == mp4_type("ilst"))
            each(fresh, [&](uint32_t t, std::span<const std::byte> b) {
                if (t == type) bytes = b;
            });
        out.insert(out.end(), bytes.begin(), bytes.end());
    });
    return out;
}

// The `ID32` box that holds the tag: its bytes from version and flags to the tag are 6.
ByteRange id32_box_of(const FileModel& model, const TagInstance& t) {
    const std::vector<LayoutNode>* level = &model.layout.children;
    for (bool down = true; down;) {
        down = false;
        for (const LayoutNode& n : *level) {
            if (n.range.offset >= t.range.offset || t.range.offset > n.range.end()) continue;
            if (n.name == "ID32") return n.range;
            if (n.children.empty()) continue;
            level = &n.children;
            down = true;
            break;
        }
    }
    throw Failure(AG4_INTERNAL, "an ID3v2 tag inside an MP4 file without its ID32 box");
}

std::vector<std::byte> id32_box(std::array<std::byte, 2> language, const Id3v2Built& built) {
    const std::vector<std::byte> tag = finish_id3v2_tag(built, id3v2_min_size(built));   // no padding: the room is the `free` behind the box (S33)
    const uint64_t size = uint64_t{14} + tag.size();                                      // below 2^32: the size field of the tag has 28 bits
    std::vector<std::byte> box;
    box.reserve(static_cast<size_t>(size));
    const auto put = [&](uint32_t v) {
        for (const int shift : {24, 16, 8, 0}) box.push_back(static_cast<std::byte>(v >> shift & 0xFF));
    };
    put(static_cast<uint32_t>(size));
    put(mp4_type("ID32"));
    put(0);   // version and flags
    box.insert(box.end(), language.begin(), language.end());
    box.insert(box.end(), tag.begin(), tag.end());
    return box;
}

// Whether the box at `at` says "to the end of the file" (size 0): a tag behind it would become a part of it.
bool runs_to_the_end(const ByteSource& src, const LayoutNode& box) {
    if (box.range.length < 8) return false;
    std::array<std::byte, 4> size{};
    read_exact(src, box.range.offset, size);
    return std::all_of(size.begin(), size.end(), [](std::byte b) { return b == std::byte{0}; });
}

void take_messages(WritePlan& to, WritePlan& from) {
    std::move(from.warnings.begin(), from.warnings.end(), std::back_inserter(to.warnings));
    std::move(from.infos.begin(), from.infos.end(), std::back_inserter(to.infos));
}

// The boxes among the regions: [first, last).
std::pair<size_t, size_t> box_regions(const std::vector<LayoutNode>& regions) {
    size_t first = 0, last = regions.size();
    while (first < regions.size() && is_tag_node(regions[first])) ++first;
    while (last > first && is_tag_node(regions[last - 1])) --last;
    if (first == last) throw Failure(AG4_INTERNAL, "an MP4 file without a box");
    return {first, last};
}

void refuse_behind_open_box(const ByteSource& src, const LayoutNode& last) {   // S13
    if (last.name != kJunk && runs_to_the_end(src, last))
        throw Failure(AG4_UNSUPPORTED, "the last box ('" + last.name + "') reaches to the end of the file (size 0): a tag behind it would become a part of it");
}

}  // namespace

bool mp4_outer_tag(const TagInstance& tag) noexcept {
    return (tag.position == TagPosition::Start || tag.position == TagPosition::End) &&
           (is_id3v2(tag.type) || is_ape(tag.type) || tag.type == TagType::Id3v1 || tag.type == TagType::Lyrics3v1 || tag.type == TagType::Lyrics3v2);
}

const TagInstance* mp4_movie_list(const FileModel& model) noexcept {
    const LayoutNode* list = child(movie_meta(model), "ilst");
    if (list == nullptr) return nullptr;
    for (const TagInstance& t : model.tags)
        if (t.type == TagType::Mp4Ilst && t.range.offset == list->range.offset) return &t;
    return nullptr;
}

void refuse_changed_audio(const WritePlan& plan, const AudioRanges& audio) {
    std::vector<ByteRange> ranges = audio.ranges;   // in the order of the samples; here by offset, touching ones as one, as the plan verifier takes them
    std::sort(ranges.begin(), ranges.end(), [](const ByteRange& a, const ByteRange& b) { return a.offset < b.offset; });
    std::vector<ByteRange> sound;
    for (const ByteRange& a : ranges) {
        if (!sound.empty() && a.offset <= sound.back().end()) sound.back().length = std::max(sound.back().end(), a.end()) - sound.back().offset;
        else sound.push_back(a);
    }
    for (const Step& s : plan.steps) {
        if (s.kind == StepKind::Copy) continue;
        // an insertion changes the sound around it, not the sound that begins or ends there
        const bool insertion = s.source.length == 0;
        const auto it = std::upper_bound(sound.begin(), sound.end(), s.source.offset, [](uint64_t p, const ByteRange& a) { return p < a.end(); });
        if (it == sound.end() || (insertion ? it->offset >= s.source.offset : it->offset >= s.source.end())) continue;
        const uint64_t at = std::max(it->offset, s.source.offset);
        throw Failure(AG4_UNSUPPORTED, "the sample tables place sound at " + std::to_string(at) + ", in bytes this save writes: the save would change the audio", static_cast<int64_t>(at));
    }
}

bool mp4_box_tag(TagType type) noexcept {
    return type == TagType::Mp4Ilst || type == TagType::Mp4Mdta || type == TagType::Mp4Udta || type == TagType::Asset3gpp || type == TagType::Id3v2InContainer;
}

ByteRange mp4_boxes_of(const FileModel& model) {
    const std::vector<LayoutNode>& regions = regions_of(model, model.layout.range.length);
    const auto [first, last] = box_regions(regions);
    return {regions[first].range.offset, regions[last - 1].range.end() - regions[first].range.offset};
}

void check_new_mp4_tag(const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, TagType type) {
    const std::vector<LayoutNode>& regions = regions_of(model, src.size());
    const auto [first, last] = box_regions(regions);
    const uint64_t begin = regions[first].range.offset;
    const ByteRange boxes{begin, regions[last - 1].range.end() - begin};
    if (mp4_box_tag(type)) {
        const std::string name = name_of(type);
        for (const TagEdit& e : edits.tags())
            if (e.new_type == type) throw Failure(AG4_UNSUPPORTED, "the movie gets " + name + " in this set of changes already: change them, or remove them first");
        for (const TagInstance* t : movie_tags(model, type))
            if (const TagEdit* e = edits.find(t->id); e == nullptr || !e->removed) throw Failure(AG4_UNSUPPORTED, "the movie holds " + name + ": change them, or remove them first");
        // both are the content of the `meta` of moov, which there is once
        const TagType other = type == TagType::Mp4Mdta ? TagType::Id3v2InContainer : TagType::Mp4Mdta;
        const bool in_moov = (type == TagType::Mp4Mdta || type == TagType::Id3v2InContainer) && place_taken(model, src, boxes, edits, config, type) == nullptr;
        for (const TagEdit& e : edits.tags())
            if (in_moov && e.new_type == other && place_taken(model, src, boxes, edits, config, other) == nullptr)
                throw Failure(AG4_UNSUPPORTED, "new QuickTime metadata (mdta) and a new ID3v2 tag (ID32) need a 'meta' each, and only one 'meta' is allowed in moov");
        // all new tags of the set together: a `meta` that a removed tag leaves empty is given once
        std::vector<TagType> fresh{type};
        for (const TagEdit& e : edits.tags())
            if (mp4_box_tag(e.new_type)) fresh.push_back(e.new_type);
        std::vector<Mp4Place> places;
        std::vector<const TagInstance*> taken;
        for (const TagType t : fresh) {
            if (const TagInstance* place = place_taken(model, src, boxes, edits, config, t)) taken.push_back(place);
            else places.push_back(new_place(t));
        }
        std::vector<ByteRange> removed;
        for (const TagInstance& t : model.tags)
            if (const TagEdit* e = edits.find(t.id); e != nullptr && e->removed && mp4_box_tag(t.type) && std::find(taken.begin(), taken.end(), &t) == taken.end())
                removed.push_back(t.type == TagType::Id3v2InContainer ? id32_box_of(model, t) : t.range);
        if (!places.empty()) check_new_mp4_boxes(src, boxes, places, std::move(removed), config);
    } else if (is_id3v2(type)) {
        // the room of a tag that is there may take the new one: seen at the save
        if (const std::string reason = first == 0 ? mp4_in_place_reason(src, boxes, config) : std::string(); !reason.empty())
            throw Failure(AG4_UNSUPPORTED, reason + ": it can only be written in place, and a new tag in front of its boxes moves them");
    } else {
        refuse_behind_open_box(src, regions[last - 1]);
    }
}

namespace {

// The rewrites of the tags inside the boxes; their messages go into the plan.
class BoxTags {
public:
    BoxTags(WritePlan& plan, const FileModel& model, const ByteSource& src, const TagEdits& edits, const ConfigValues& config, const std::vector<LayoutNode>& regions, size_t first, ByteRange boxes)
        : plan_(plan), model_(model), src_(src), edits_(edits), config_(config), limits_(config.limits()), regions_(regions), first_(first), boxes_(boxes) {}

    std::vector<Mp4Rewrite> run() {
        // the new tags: one that takes the place of a removed one is written there
        std::vector<std::pair<const TagEdit*, const TagInstance*>> fresh;
        for (const TagEdit& e : edits_.tags())
            if (mp4_box_tag(e.new_type)) fresh.emplace_back(&e, place_taken(model_, src_, boxes_, edits_, config_, e.new_type));
        for (const TagInstance& t : model_.tags) {
            const TagEdit* e = edits_.find(t.id);
            if (e == nullptr || (!e->removed && e->changes.empty()) || mp4_outer_tag(t)) continue;
            if (!mp4_box_tag(t.type)) throw Failure(AG4_UNSUPPORTED, "a tag of this type cannot be changed in an MP4 file");
            if (!e->removed) {
                change(t, *e);
                continue;
            }
            const auto taker = std::find_if(fresh.begin(), fresh.end(), [&](const auto& f) { return f.second == &t; });
            remove(t, taker != fresh.end() ? taker->first : nullptr);
        }
        for (const TagType type : {TagType::Mp4Udta, TagType::Asset3gpp, TagType::Mp4Ilst, TagType::Mp4Mdta, TagType::Id3v2InContainer})   // S19: in the user data the (c) boxes first
            for (const auto& [e, place] : fresh)
                if (e->new_type == type && place == nullptr) create(*e);
        return std::move(rewrites_);
    }

private:
    struct Built {
        std::vector<std::byte> boxes;
        ByteRange replaces;
        bool unchanged = false;
    };

    void say(std::vector<std::string>& infos, std::vector<std::string>& warnings) {
        std::move(infos.begin(), infos.end(), std::back_inserter(plan_.infos));
        std::move(warnings.begin(), warnings.end(), std::back_inserter(plan_.warnings));
    }

    Built build(TagType type, const TagInstance* t, const std::vector<TagChange>& changes) {
        const ByteRange range = t != nullptr ? t->range : ByteRange{};
        if (type == TagType::Mp4Ilst) {
            Mp4IlstBuilt b = build_mp4_ilst(t, src_, changes, limits_);
            say(b.infos, b.warnings);
            plan_.gapless_changed = plan_.gapless_changed || b.gapless_changed;
            return {std::move(b.box), range, b.unchanged};
        }
        if (type == TagType::Mp4Mdta) {
            Mp4MdtaBuilt b = build_mp4_mdta(t, src_, boxes_, changes, limits_);
            say(b.infos, b.warnings);
            return {std::move(b.boxes), b.replaces, b.unchanged};
        }
        if (type == TagType::Id3v2InContainer) return build_id32(t, changes);
        Mp4UserDataBuilt b = build_mp4_user_data(type, t, src_, changes, limits_);
        say(b.infos, b.warnings);
        return {std::move(b.boxes), range, b.unchanged};
    }

    Built build_id32(const TagInstance* t, const std::vector<TagChange>& changes) {
        if (t != nullptr && t->damaged) throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag in ID32 is damaged: it can be removed, not changed", static_cast<int64_t>(t->range.offset));
        Id3v2WriteOptions o;
        o.version = static_cast<uint8_t>(config_.get_int(AG4_OPT_ID3V2_VERSION));
        o.encoding = config_.get_enum<Id3v2Encoding>(AG4_OPT_ID3V2_ENCODING);
        o.padding = 0;
        o.strict = true;   // rule 2: what would be cut is refused
        const Id3v2Built b = build_id3v2_changes(t, src_, changes, o);
        plan_.warnings.insert(plan_.warnings.end(), b.warnings.begin(), b.warnings.end());
        std::array<std::byte, 2> language{std::byte{0x55}, std::byte{0xC4}};   // und
        if (t == nullptr) return {b.frames.empty() ? std::vector<std::byte>() : id32_box(language, b), {}, false};
        const ByteRange box = id32_box_of(model_, *t);
        if (b.unchanged) {
            plan_.infos.push_back("the changes leave the frames of the ID3v2 tag as they are: the tag was copied");
            return {{}, box, true};
        }
        tell_bytes_behind(*t, box);
        if (b.frames.empty()) {   // N2
            plan_.infos.push_back("the ID3v2 tag holds no frame after the changes: the ID32 box was removed");
            return {{}, box, false};
        }
        read_exact(src_, t->range.offset - 2, language);
        return {id32_box(language, b), box, false};
    }

    void tell_bytes_behind(const TagInstance& t, ByteRange box) {
        if (t.range.end() >= box.end()) return;
        constexpr uint64_t kBlock = uint64_t{64} * 1024;
        for (uint64_t at = t.range.end(); at < box.end(); at += kBlock) {
            std::vector<std::byte> block(static_cast<size_t>(std::min(kBlock, box.end() - at)));
            read_exact(src_, at, block);
            if (std::all_of(block.begin(), block.end(), [](std::byte x) { return x == std::byte{0}; })) continue;
            plan_.infos.push_back("the ID32 box holds " + std::to_string(box.end() - t.range.end()) + " bytes behind its tag that are not all zero: the rewrite does not keep them");
            return;
        }
    }

    void change(const TagInstance& t, const TagEdit& e) {
        Built b = build(t.type, &t, e.changes);
        if (!b.unchanged) rewrites_.push_back({{b.replaces}, std::move(b.boxes)});
    }

    // `next`: the new tag that takes the place.
    void remove(const TagInstance& t, const TagEdit* next) {
        std::vector<std::byte> boxes;
        if (next != nullptr) {
            boxes = build(t.type, nullptr, next->changes).boxes;
            if (!boxes.empty()) tell_place(t.type);
        }
        ByteRange range = t.range;
        if (t.type == TagType::Mp4Mdta) {   // S31: `keys` and `ilst` stay, empty
            Mp4MdtaBuilt emptied = remove_mp4_mdta(t, src_, boxes_, limits_);
            say(emptied.infos, emptied.warnings);
            range = emptied.replaces;
            boxes = boxes.empty() ? std::move(emptied.boxes) : in_place_of(emptied.boxes, boxes);
        } else if (t.type == TagType::Id3v2InContainer) {
            range = id32_box_of(model_, t);
        } else if (t.type == TagType::Mp4Ilst && mp4_holds_gapless(t) && !plan_.gapless_changed) {
            plan_.gapless_changed = true;
            plan_.warnings.push_back(mp4_gapless_warning());
        }
        rewrites_.push_back({{range}, std::move(boxes), next == nullptr});
    }

    void create(const TagEdit& e) {
        Built b = build(e.new_type, nullptr, e.changes);
        if (b.boxes.empty()) {
            plan_.infos.push_back(e.new_type == TagType::Id3v2InContainer ? "the new ID3v2 tag (ID32) holds no frame: it was not written"
                                                                         : std::string("the new ") + name_of(e.new_type) + " have no item: they were not written");
            return;
        }
        rewrites_.push_back({new_place(e.new_type), std::move(b.boxes)});
        tell_place(e.new_type);
        if (e.new_type == TagType::Mp4Ilst && is_quicktime(regions_, first_, src_))   // M6
            plan_.infos.push_back("the file is a QuickTime movie: the new iTunes metadata (ilst) stand in moov/udta/meta, where some QuickTime programs do not look");
    }

    void tell_place(TagType type) {
        if (type == TagType::Asset3gpp && !is_3gpp(regions_, first_, src_))   // S27
            plan_.infos.push_back("the file has no 3GPP brand: most programs do not look for the new 3GPP boxes in it");
        if (type == TagType::Mp4Mdta && !is_quicktime(regions_, first_, src_))   // S32
            plan_.infos.push_back("the file is no QuickTime movie: many programs look only at the iTunes metadata (ilst) in it, not at the new QuickTime metadata (mdta)");
    }

    WritePlan& plan_;
    const FileModel& model_;
    const ByteSource& src_;
    const TagEdits& edits_;
    const ConfigValues& config_;
    const Limits limits_;
    const std::vector<LayoutNode>& regions_;
    const size_t first_;
    const ByteRange boxes_;
    std::vector<Mp4Rewrite> rewrites_;
};

}  // namespace

WritePlan plan_mp4_tags(const FileModel& model, const ByteSource& src, const TagEdits& caller, const ConfigValues& config) {
    if (model.format.container != Container::Mp4) throw Failure(AG4_INTERNAL, "a container this planner does not write");
    if (!caller.segments().empty()) throw Failure(AG4_INTERNAL, "general fields in a set of an MP4 file");
    const ResolvedEdits edits(caller);
    const Limits limits = config.limits();
    WritePlan plan;
    plan.old_size = src.size();
    const std::vector<LayoutNode>& regions = regions_of(model, plan.old_size);
    const auto [first, last] = box_regions(regions);
    for (const TagEdit& e : caller.tags())
        if (e.new_type != TagType::None && e.new_type != TagType::Id3v1 && !is_id3v2(e.new_type) && !is_ape(e.new_type) && !mp4_box_tag(e.new_type))
            throw Failure(AG4_UNSUPPORTED, "a new tag of this type cannot be written in an MP4 file");

    const uint64_t begin = regions[first].range.offset, end = regions[last - 1].range.end();
    std::vector<Mp4Rewrite> rewrites = BoxTags(plan, model, src, caller, config, regions, first, {begin, end - begin}).run();

    // the tags around the boxes (R1 to R3 of 2026-12-24-caller-decides-a2.md)
    Mp4Around around;
    around.boxes = {begin, end - begin};
    WritePlan front, back;
    front.old_size = back.old_size = plan.old_size;
    EdgeTagState state;
    new_front_tag_steps(front, src, edits, config);
    if (std::any_of(front.steps.begin(), front.steps.end(), [](const Step& s) { return s.kind == StepKind::Emit; }))
        front.warnings.push_back("many programs do not open an MP4 file with an ID3v2 tag in front of its boxes");   // M5
    const auto edge = [&](WritePlan& p, const LayoutNode& n) {
        if (const TagInstance* t = tag_at(model, n.range); t && t->type == TagType::Ape1 && adds_picture(edits.find(t->id))) throw Failure(AG4_INTERNAL, "a picture in an APE v1 tag");
        if (!edge_tag_steps(p, model, src, n, edits, config, RangeKind::Tag, state)) throw Failure(AG4_INTERNAL, "a region around the boxes that is no tag");
    };
    for (size_t i = 0; i < first; ++i) edge(front, regions[i]);
    std::optional<std::vector<std::byte>> new_ape = new_ape_tag(back, model, src, edits, config);
    const uint64_t ape_at = std::max(new_ape_offset(regions, plan.old_size), end);
    const bool ape_comes = new_ape.has_value();
    const auto ape_step = [&] {
        back.steps.push_back(emit_step({ape_at, 0}, RangeKind::Tag, std::move(*new_ape)));
        new_ape.reset();
    };
    for (size_t i = last; i < regions.size(); ++i) {
        if (new_ape && regions[i].range.offset == ape_at) ape_step();
        edge(back, regions[i]);
    }
    if (new_ape) ape_step();
    const bool id3v1_comes = new_id3v1_steps(back, edits, config);
    finish_edge_tags(back, state, id3v1_comes);
    const LayoutNode& last_region = regions[last - 1];
    if (ape_comes || id3v1_comes) {
        refuse_behind_open_box(src, last_region);
        const bool index = std::any_of(regions.begin() + static_cast<std::ptrdiff_t>(first), regions.begin() + static_cast<std::ptrdiff_t>(last), [](const LayoutNode& n) { return n.name == "mfra"; });
        back.infos.push_back(std::string("other programs may not find a tag behind the boxes of an MP4 file") +   // S46
                             (index ? ", and programs that look for the index of the fragments (mfra) at the end of the file do not find it" : ""));
    }
    take_messages(plan, front);
    around.front = std::move(front.steps);
    const bool tags_behind = std::any_of(back.steps.begin(), back.steps.end(), [](const Step& s) { return new_length(s) != 0; });
    uint64_t back_length = 0;
    for (const Step& s : back.steps) back_length += new_length(s);
    take_messages(plan, back);
    around.back = std::move(back.steps);

    lay_out_mp4(plan, src, std::move(rewrites), std::move(around), config);

    // the tags behind the boxes read back: the walk of the boxes must end where they end now, and the scan of the tags must find what was written (check B)
    if (tags_behind) {
        Budget old_budget(limits);
        const uint64_t scan = walk_boxes(src, {begin, plan.old_size - begin}, 0, 0, limits, old_budget).end;   // the end of the last whole box
        const std::unique_ptr<ByteSource> file = planned_file(plan, src);
        Diagnostics ignored;
        const uint64_t start = find_leading_tags(*file, limits, ignored).audio_start;
        Budget budget(limits);
        const Mp4Walk walk = walk_boxes(*file, {start, file->size() - start}, 0, 0, limits, budget);
        if (!walk.stopped_early || walk.end != file->size() - back_length - (end - scan))
            throw Failure(AG4_UNSUPPORTED, "the first bytes of the tag behind the boxes would be read as a further box: the tag would not be found");
        check_tags_at_end(plan, model, src, limits, scan);
    }
    return plan;
}

}  // namespace ag4
