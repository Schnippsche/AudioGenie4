// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/id3v2_frames.hpp"

#include "abi/guard.hpp"
#include "tags/id3v2.hpp"
#include "tags/inflate.hpp"
#include "text/encoding.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace ag4 {
namespace {

constexpr size_t kHeadRead = 4 * 1024;   // the head of a large picture or object frame: its fields, not its data
constexpr size_t kNone = static_cast<size_t>(-1);

unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

// Thrown by a decoder that needs more of a frame than its head.
struct NeedMore {};

// The structure path of a frame for a diagnostic, built only when a diagnostic is added.
struct Path {
    const std::string& id;
    operator std::string() const { return "id3v2/" + id; }
};

// The value of a frame: its data with the unsynchronisation undone and decompressed, or the head of it.
struct FrameValue {
    std::vector<std::byte> bytes;
    MemoryHold hold;                      // the memory of `bytes` and `removed_after` on the budget
    bool complete = true;                 // false: `bytes` is the head of the data
    bool zlib = false;                    // the bytes are decompressed: their positions have no file position
    uint64_t file_offset = 0;             // the file position of the stored data
    std::vector<uint64_t> removed_after;  // the unsynchronisation that was undone (positions in `bytes`)
    const Id3v2Frame* frame = nullptr;
};

// The file range of the n bytes from position k of the value (not for a decompressed value).
ByteRange file_range(const FrameValue& v, uint64_t k, uint64_t n) {
    const uint64_t begin = v.file_offset + unsynchronised_position(v.removed_after, k);
    const uint64_t end = n == 0 ? begin : v.file_offset + unsynchronised_position(v.removed_after, k + n - 1) + 1;
    return {begin, end - begin};
}

// The value bytes [k, end of the value) as a payload of `item`; returns the range the bytes come from in the file.
ByteRange set_payload(Item& item, const FrameValue& v, uint64_t k) {
    const Id3v2Frame& f = *v.frame;
    item.transform = f.transform;
    if (v.zlib) {
        item.payload = f.data;
        item.value_offset = k;
        item.value_size = v.bytes.size() - k;
    } else if (v.complete) {
        item.payload = file_range(v, k, v.bytes.size() - k);
        item.value_size = v.bytes.size() - k;
    } else {   // the head of a large frame without a transform: the file bytes are the value
        item.payload = ByteRange{f.data.offset + k, f.data.length - k};
        item.value_size = f.data.length - k;
    }
    return *item.payload;
}

Encoding encoding_of(std::byte b) {
    switch (u8(b)) {
        case 0: return Encoding::Fallback;   // ISO-8859-1 in the standard; decision 2: the TextFallback
        case 1: return Encoding::Utf16Bom;
        case 2: return Encoding::Utf16Be;
        case 3: return Encoding::Utf8;
        default: throw Failure(AG4_INVALID_STRUCTURE, "the text encoding $" + std::to_string(u8(b)) + " is not defined");
    }
}

bool wide(Encoding e) { return e == Encoding::Utf16Bom || e == Encoding::Utf16Be; }

// The position of the terminator of the string that begins at `from` (one zero byte, or two at an even distance from `from` for UTF-16), or
// kNone.
size_t terminator(std::span<const std::byte> b, size_t from, Encoding e) {
    if (wide(e)) {
        for (size_t i = from; i + 1 < b.size(); i += 2)
            if (b[i] == std::byte{0} && b[i + 1] == std::byte{0}) return i;
        return kNone;
    }
    for (size_t i = from; i < b.size(); ++i)
        if (b[i] == std::byte{0}) return i;
    return kNone;
}

// The terminator of a field the decoder needs; NeedMore if the head ends before it, InvalidStructure if the frame does.
size_t required_terminator(const FrameValue& v, size_t from, Encoding e, const char* what) {
    const size_t t = terminator(v.bytes, from, e);
    if (t != kNone) return t;
    if (!v.complete) throw NeedMore{};
    throw Failure(AG4_INVALID_STRUCTURE, std::string("the ") + what + " has no terminator");
}

void require_bytes(const FrameValue& v, size_t n, const char* what) {
    if (v.bytes.size() >= n) return;
    if (!v.complete) throw NeedMore{};
    throw Failure(AG4_INVALID_STRUCTURE, std::string("the frame is too short for ") + what);
}

class Decoder {
public:
    Decoder(const ByteSource& src, const Id3v2Tag& parsed, TextFallback fallback, const Limits& limits, Budget& budget, Diagnostics& diagnostics)
        : src_(src), parsed_(parsed), fallback_(fallback), limits_(limits), budget_(budget), diag_(diagnostics) {}

    Id3v2Read run() {
        items_ = parsed_.frames.size();   // the frames of the tag; subframes are added as they are read
        Id3v2Read r;
        r.tag = parsed_.tag;
        for (const Id3v2Frame& f : parsed_.frames) r.tag.items.push_back(frame_item(f, 0));
        check_toc_cycles();
        size_t index = 0;
        size_t picture = 0;
        number_pictures(r.tag.items, index, picture);
        charge_keys(r.tag.items);
        r.pictures = std::move(pictures_);
        return r;
    }

private:
    const ByteSource& src_;
    const Id3v2Tag& parsed_;
    TextFallback fallback_;
    const Limits& limits_;
    Budget& budget_;
    Diagnostics& diag_;
    std::vector<PictureInfo> pictures_;
    std::vector<MemoryHold> toc_holds_;   // the copies of the CTOC entries in toc_, for as long as the decoder lives
    uint64_t decompressed_ = 0;
    uint64_t items_ = 0;
    uint64_t chapter_nodes_ = 0;
    std::map<std::string, std::vector<std::string>> toc_;   // CTOC element ID -> child element IDs

    unsigned major() const { return parsed_.tag.version_major; }

    // The texts of the items are charged to budget.memory when they are decoded (decode_text_charged: the exact UTF-8 size, before the string is
    // allocated), the keys (the frame IDs) once the items are final (charge_keys), and the strings made otherwise where they are made (copy,
    // number_text).  tag_memory (container_tags.cpp) counts none of them again.
    std::string text(std::span<const std::byte> b, Encoding e, uint64_t position, const Path& path) {
        DecodedText d = decode_text_charged(b, e, fallback_, budget_);
        if (d.replaced) diag_.add(Severity::Info, position, path, "an invalid character was replaced by U+FFFD");
        return std::move(d.utf8);
    }

    std::vector<std::string> texts(std::span<const std::byte> b, Encoding e, uint64_t position, const Path& path) {
        std::vector<std::span<const std::byte>> values;
        try {
            values = split_values(b, e, limits_.max_items_per_tag);
        } catch (const Failure& f) {
            if (f.status() != AG4_LIMIT_EXCEEDED) throw;
            throw Failure(AG4_INVALID_STRUCTURE, std::string(f.what()) + " in one frame (MaxItemsPerTag)");
        }
        std::vector<std::string> out;
        for (const auto value : values) out.push_back(text(value, e, position, path));
        return out;
    }

    std::string latin1(std::span<const std::byte> b) { return decode_text_charged(b, Encoding::Latin1, fallback_, budget_).utf8; }

    // A string that is a copy of a decoded one (an item keeps the MIME type and the description of its picture as well): its size is charged
    // again before the copy is made.
    const std::string& copy(const std::string& s) {
        budget_.memory.add(s.size());
        return s;
    }

    // The decimal text of a number (PCNT, POPM).
    std::string number_text(uint64_t n) {
        std::string s = std::to_string(n);
        budget_.memory.add(s.size());
        return s;
    }

    // One text as the list of an item (an initializer list would copy it).
    static std::vector<std::string> one(std::string s) {
        std::vector<std::string> v;
        v.push_back(std::move(s));
        return v;
    }

    // The keys of the items are the frame IDs (at most 4 characters), charged once the items are final.
    void charge_keys(const std::vector<Item>& items) {
        for (const Item& i : items) {
            budget_.memory.add(i.key.size());
            charge_keys(i.children);
        }
    }

    // The kind of reading a frame ID needs.
    enum class Need { Whole, Head, Nothing };

    // The v2.3 ID of a v2.2 frame whose layout is the same in both versions, so that one decoder reads both.  PIC is not mapped: its layout
    // differs from APIC (a three-letter image format instead of a MIME string), and picture() tells the two apart by the ID.
    static std::string normal_id(const std::string& id) {
        static const std::map<std::string, std::string, std::less<>> kV22 = {
            {"COM", "COMM"}, {"ULT", "USLT"}, {"TXX", "TXXX"}, {"WXX", "WXXX"},
            {"CNT", "PCNT"}, {"POP", "POPM"}, {"UFI", "UFID"}, {"GEO", "GEOB"},
            {"IPL", "IPLS"}, {"GP1", "GRP1"}, {"MVN", "MVNM"}, {"MVI", "MVIN"}};
        if (id.size() == 3) {
            const auto it = kV22.find(id);
            if (it != kV22.end()) return it->second;
        }
        return id;
    }

    static Need need_of(const std::string& id) {
        if (id == "PIC" || id == "APIC" || id == "GEOB" || id == "PRIV" || id == "UFID") return Need::Head;
        if (id3v2_is_text_frame(id) || id[0] == 'W' || id == "COMM" || id == "USLT" || id == "USER" || id == "PCNT" || id == "POPM" || id == "CHAP" ||
            id == "CTOC")
            return Need::Whole;
        return Need::Nothing;
    }

    // The value of a frame, or nothing if it is not read (an opaque frame) or cannot be decoded (a diagnostic says why).  The bytes of a
    // subframe (depth > 0) are those of its parent's value: the unsynchronisation is undone already.
    std::optional<FrameValue> load(const Id3v2Frame& f, Need need, size_t head, uint32_t depth) {
        const Path path{f.id};
        if (need == Need::Nothing) return std::nullopt;
        if (f.encrypted) {
            diag_.add(Severity::Info, f.raw.offset, path, "the frame is encrypted: kept as it is");
            return std::nullopt;
        }
        FrameValue v;
        v.frame = &f;
        v.file_offset = f.data.offset;
        const bool frame_unsync = depth == 0 && major() == 4 && (f.transform & kTransformUnsync);
        const bool compressed = (f.transform & kTransformZlib) != 0;
        if (f.bytes_read) {
            v.hold = MemoryHold(budget_.memory, f.bytes.size() + 8 * f.removed_after.size());   // before the copies
            v.bytes = f.bytes;
            v.removed_after = f.removed_after;
        } else if (need == Need::Whole || frame_unsync || compressed) {
            HeldChunk held = read_held(src_, f.data.offset, f.data.length, "the ID3v2 frame " + f.id, limits_.max_tag_size, budget_);
            v.hold = std::move(held.hold);
            v.bytes = std::move(held.chunk.data);
        } else {
            v.bytes = read_chunk(src_, f.data.offset, static_cast<size_t>(std::min<uint64_t>(f.data.length, head))).data;
            v.complete = v.bytes.size() == f.data.length;
        }
        if (frame_unsync) {
            MemoryHold copy(budget_.memory, resynchronised_cost(v.bytes));   // before the copy is allocated; the hold of v.bytes ends with the copy
            Resynchronised r = resynchronise(v.bytes);
            v.bytes = std::move(r.bytes);
            v.removed_after = std::move(r.removed_after);
            v.hold = std::move(copy);
        }
        if (compressed) {
            MemoryHold inflated;
            bool memory_exceeded = false;   // the hold failed: the analysis is out of memory, the frame is not merely too large for MaxDecompressedPerTag
            try {
                v.bytes = inflate_zlib(v.bytes, limits_.max_decompressed_per_tag - decompressed_, [&](uint64_t n) {
                    try {
                        inflated = MemoryHold(budget_.memory, n);   // before the output is allocated
                    } catch (const Failure&) {
                        memory_exceeded = true;
                        throw;
                    }
                });
            } catch (const Failure& e) {
                if (memory_exceeded) throw;
                diag_.add(Severity::Warning, f.data.offset, path,
                          e.status() == AG4_LIMIT_EXCEEDED ? "the decompressed frames of the tag exceed MaxDecompressedPerTag: kept as it is"
                                                           : std::string("the compressed frame is damaged: ") + e.what());
                return std::nullopt;
            }
            v.hold = std::move(inflated);   // the hold of the compressed bytes ends here
            decompressed_ += v.bytes.size();
            v.zlib = true;
            v.removed_after.clear();
            if (f.decompressed_size != 0 && f.decompressed_size != v.bytes.size())
                diag_.add(Severity::Info, f.data.offset, path, "the decompressed size differs from the size the frame gives");
        }
        return v;
    }

    void count_item() {
        if (++items_ > limits_.max_items_per_tag)
            throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag has more than " + std::to_string(limits_.max_items_per_tag) + " items");
    }

    Item opaque(const Id3v2Frame& f) {
        Item item;
        item.key = f.id;
        item.kind = ItemKind::Opaque;
        item.raw = f.raw;
        item.payload = f.data;
        item.transform = f.transform;
        item.value_size = f.transform == kTransformNone ? f.data.length : 0;
        item.encrypted = f.encrypted;
        return item;
    }

    Item frame_item(const Id3v2Frame& f, uint32_t depth) {
        const std::string id = normal_id(f.id);
        const Need need = need_of(id);
        const Path path{f.id};
        for (size_t head = kHeadRead;; head = kId3v2ReadLimit) {
            try {
                std::optional<FrameValue> v = load(f, need, head, depth);
                if (!v) return opaque(f);
                Item item;
                item.key = f.id;
                item.raw = f.raw;
                decode(id, *v, item, depth);
                return item;
            } catch (const NeedMore&) {
                if (head == kId3v2ReadLimit) {
                    diag_.add(Severity::Warning, f.raw.offset, path, "the fields of the frame are longer than 64 KiB: kept as it is");
                    return opaque(f);
                }
            } catch (const Failure& e) {
                if (e.status() != AG4_INVALID_STRUCTURE && e.status() != AG4_TRUNCATED) throw;
                diag_.add(Severity::Warning, f.raw.offset, path, std::string("the frame cannot be decoded: ") + e.what());
                return opaque(f);
            }
        }
    }

    void decode(const std::string& id, const FrameValue& v, Item& item, uint32_t depth) {
        const std::span<const std::byte> b = v.bytes;
        const uint64_t at = v.file_offset;
        const Path path{v.frame->id};
        if (id == "TXXX" || id == "WXXX") {
            require_bytes(v, 1, "the encoding");
            const Encoding e = encoding_of(b[0]);
            const size_t t = terminator(b, 1, e);
            const size_t end = t == kNone ? b.size() : t;
            const size_t rest = t == kNone ? b.size() : t + (wide(e) ? 2 : 1);
            item.encoding = e;
            item.description = text(b.subspan(1, end - 1), e, at, path);
            if (id == "TXXX") {
                item.kind = ItemKind::Text;
                item.texts = texts(b.subspan(rest), e, at, path);
            } else {
                item.kind = ItemKind::Url;
                item.texts = one(url(b.subspan(rest)));
            }
        } else if (id3v2_is_text_frame(id)) {
            item.kind = ItemKind::Text;
            if (b.empty()) return;
            item.encoding = encoding_of(b[0]);
            item.texts = texts(b.subspan(1), item.encoding, at, path);
        } else if (id[0] == 'W') {
            item.kind = ItemKind::Url;
            item.encoding = Encoding::Latin1;
            item.texts = one(url(b));
        } else if (id == "COMM" || id == "USLT" || id == "USER") {
            require_bytes(v, 4, "the encoding and the language");
            const Encoding e = encoding_of(b[0]);
            item.kind = id == "COMM" ? ItemKind::Comment : (id == "USLT" ? ItemKind::Lyrics : ItemKind::Text);
            item.encoding = e;
            item.language = latin1(b.subspan(1, 3));
            size_t rest = 4;
            if (id != "USER") {
                const size_t t = terminator(b, 4, e);
                const size_t end = t == kNone ? b.size() : t;
                item.description = text(b.subspan(4, end - 4), e, at, path);
                rest = t == kNone ? b.size() : t + (wide(e) ? 2 : 1);
            }
            if (id == "COMM") {
                item.texts = texts(b.subspan(rest), e, at, path);
            } else {   // USLT and USER hold one text: what follows its terminator is not part of it (mutagen reads it the same way)
                const size_t t = terminator(b, rest, e);
                const size_t end = t == kNone ? b.size() : t;
                if (end > rest) item.texts = one(text(b.subspan(rest, end - rest), e, at, path));
            }
        } else if (id == "APIC" || id == "PIC") {
            picture(id, v, item);
        } else if (id == "PCNT") {
            item.kind = ItemKind::Number;
            const uint64_t n = counter(b);
            item.numbers = {n};
            item.texts = one(number_text(n));
        } else if (id == "POPM") {
            const size_t t = required_terminator(v, 0, Encoding::Latin1, "e-mail address");
            require_bytes(v, t + 2, "the rating");
            item.kind = ItemKind::Number;
            item.description = latin1(b.first(t));
            const unsigned rating = u8(b[t + 1]);
            item.numbers = {rating, counter(b.subspan(t + 2), true)};
            item.texts = one(number_text(rating));
        } else if (id == "UFID" || id == "PRIV") {
            const size_t t = required_terminator(v, 0, Encoding::Latin1, "owner");
            item.kind = ItemKind::Binary;
            item.description = latin1(b.first(t));
            set_payload(item, v, t + 1);
        } else if (id == "GEOB") {
            require_bytes(v, 1, "the encoding");
            const Encoding e = encoding_of(b[0]);
            const size_t m = required_terminator(v, 1, Encoding::Latin1, "MIME type");
            const size_t step = wide(e) ? 2 : 1;
            const size_t name = required_terminator(v, m + 1, e, "file name");
            const size_t desc = required_terminator(v, name + step, e, "description");
            item.kind = ItemKind::Binary;
            item.encoding = e;
            item.mime = latin1(b.subspan(1, m - 1));
            item.texts = one(text(b.subspan(m + 1, name - m - 1), e, at, path));
            item.description = text(b.subspan(name + step, desc - name - step), e, at, path);
            set_payload(item, v, desc + step);
        } else if (id == "CHAP" || id == "CTOC") {
            chapter(id, v, item, depth);
        } else {
            item = opaque(*v.frame);
        }
    }

    std::string url(std::span<const std::byte> b) {
        const size_t t = terminator(b, 0, Encoding::Latin1);
        return latin1(t == kNone ? b : b.first(t));
    }

    // A big-endian counter of any length (PCNT: at least 4 bytes in the standard; POPM: optional).  More than 64 bits that are not zero
    // are refused.
    static uint64_t counter(std::span<const std::byte> b, bool optional = false) {
        if (b.empty() && !optional) throw Failure(AG4_INVALID_STRUCTURE, "the counter is empty");
        uint64_t n = 0;
        for (std::byte x : b) {
            if (n >> 56) throw Failure(AG4_INVALID_STRUCTURE, "the counter is larger than 64 bits");
            n = (n << 8) | u8(x);
        }
        return n;
    }

    void picture(const std::string& id, const FrameValue& v, Item& item) {
        const std::span<const std::byte> b = v.bytes;
        require_bytes(v, 1, "the encoding");
        const Encoding e = encoding_of(b[0]);
        PictureInfo pic;
        size_t type_at = 0;
        std::string format;
        if (id == "PIC" && major() == 2) {   // v2.2: a three-letter image format.  A PIC frame in a v2.3 tag (old iTunes, the ID padded with
                                             // a zero byte) has the layout of APIC: its "PNG" is a MIME string with a terminator
            require_bytes(v, 5, "the image format and the picture type");
            format = latin1(b.subspan(1, 3));
            pic.linked = format == "-->";
            pic.mime = copy(mime_of_format(format));
            type_at = 4;
        } else {
            const size_t m = required_terminator(v, 1, Encoding::Latin1, "MIME type");
            pic.mime = latin1(b.subspan(1, m - 1));
            pic.linked = pic.mime == "-->";
            type_at = m + 1;
            require_bytes(v, type_at + 1, "the picture type");
        }
        const unsigned type = u8(b[type_at]);
        pic.type = type <= static_cast<unsigned>(PictureType::PublisherLogo) ? static_cast<PictureType>(type) : PictureType::Other;
        const size_t desc = required_terminator(v, type_at + 1, e, "description");
        pic.description = text(b.subspan(type_at + 1, desc - type_at - 1), e, v.file_offset, Path{v.frame->id});
        const size_t data = desc + (wide(e) ? 2 : 1);
        item.kind = ItemKind::Picture;
        item.encoding = e;
        item.mime = copy(pic.mime);
        item.description = copy(pic.description);
        if (pic.linked) {   // the data are a reference (concept 7.2): reported, never opened
            item.texts = one(url(b.subspan(std::min(data, b.size()))));
        } else {
            pic.data = set_payload(item, v, data);
            pic.transform = item.transform;
            pic.value_offset = item.value_offset;
            pic.size = item.value_size;
        }
        pictures_.push_back(std::move(pic));
    }

    static std::string mime_of_format(const std::string& format) {
        if (format == "JPG") return "image/jpeg";
        if (format == "PNG") return "image/png";
        if (format == "GIF") return "image/gif";
        if (format == "BMP") return "image/bmp";
        if (format == "-->") return "-->";
        std::string lower = format;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return "image/" + lower;
    }

    // CHAP and CTOC (ID3v2 Chapter Frame Addendum 1.0): the element ID, then the times or the entries, then subframes.
    void chapter(const std::string& id, const FrameValue& v, Item& item, uint32_t depth) {
        if (++chapter_nodes_ > limits_.max_chapter_nodes)
            throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 tag has more than " + std::to_string(limits_.max_chapter_nodes) + " CHAP and CTOC frames");
        const std::span<const std::byte> b = v.bytes;
        const size_t t = required_terminator(v, 0, Encoding::Latin1, "element ID");
        item.kind = ItemKind::Chapter;
        item.description = latin1(b.first(t));
        size_t p = t + 1;
        if (id == "CHAP") {
            require_bytes(v, p + 16, "the times and offsets");
            for (size_t i = 0; i < 4; ++i, p += 4)
                item.numbers.push_back((uint64_t{u8(b[p])} << 24) | (u8(b[p + 1]) << 16) | (u8(b[p + 2]) << 8) | u8(b[p + 3]));
        } else {
            require_bytes(v, p + 2, "the flags and the entry count");
            item.numbers = {u8(b[p])};
            const unsigned count = u8(b[p + 1]);
            p += 2;
            for (unsigned i = 0; i < count; ++i) {
                const size_t e = required_terminator(v, p, Encoding::Latin1, "child element ID");
                item.texts.push_back(latin1(b.subspan(p, e - p)));
                p = e + 1;
            }
            uint64_t copied = item.description.size();   // the copy in toc_ lives as long as the decoder
            for (const std::string& s : item.texts) copied += memory_bytes<std::string>() + s.size();
            toc_holds_.emplace_back(budget_.memory, copied);
            toc_.emplace(item.description, item.texts);
        }
        subframes(v, p, item, depth + 1);
    }

    // The subframes of CHAP and CTOC: frames with the headers of the tag's version (v2.3 and v2.4 only; the addendum came with v2.3).
    // Subframes with flags that change the data (compression, encryption, unsynchronisation, grouping, data length) are kept opaque.
    void subframes(const FrameValue& v, size_t p, Item& parent, uint32_t depth) {
        if (depth > limits_.max_nesting_depth)
            throw Failure(AG4_LIMIT_EXCEEDED, "the subframes of the ID3v2 tag are nested deeper than " + std::to_string(limits_.max_nesting_depth));
        const std::span<const std::byte> b = v.bytes;
        const Id3v2Frame& outer = *v.frame;
        while (p + 10 <= b.size() && b[p] != std::byte{0}) {
            Id3v2Frame f;
            f.id.assign(reinterpret_cast<const char*>(b.data() + p), 4);
            const unsigned shift = major() == 4 ? 7 : 8;   // v2.4: synchsafe
            uint64_t declared = 0;
            for (size_t i = 4; i < 8; ++i) declared = (declared << shift) | u8(b[p + i]);
            const bool id_ok = std::all_of(f.id.begin(), f.id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
            if (!id_ok || declared > b.size() - p - 10) {
                diag_.add(Severity::Warning, outer.raw.offset, "id3v2/" + outer.id, "a subframe does not fit: the subframes end here");
                return;
            }
            const size_t size = static_cast<size_t>(declared);   // fits: it is at most the size of the value
            f.flags = static_cast<uint16_t>((u8(b[p + 8]) << 8) | u8(b[p + 9]));
            const unsigned format_mask = major() == 4 ? 0x4F : 0xE0;
            // the subframe as a frame of its own: its bytes are those of the parent's value
            uint64_t removed = 0;
            if (!v.zlib)
                for (uint64_t k : v.removed_after)
                    if (k >= p + 10 && k < p + 10 + size) ++removed;
            f.bytes_hold = MemoryHold(budget_.memory, size + 8 * removed);   // before the copies are made
            f.bytes.assign(b.begin() + static_cast<std::ptrdiff_t>(p + 10), b.begin() + static_cast<std::ptrdiff_t>(p + 10 + size));
            f.bytes_read = true;
            if (v.zlib) {   // no file positions inside a decompressed value: the ranges of the parent
                f.raw = outer.raw;
                f.data = outer.data;
                f.transform = outer.transform;
            } else {
                f.raw = file_range(v, p, 10 + size);
                f.data = file_range(v, p + 10, size);
                f.transform = static_cast<uint8_t>(outer.transform & kTransformUnsync);
                for (uint64_t k : v.removed_after)
                    if (k >= p + 10 && k < p + 10 + size) f.removed_after.push_back(k - (p + 10));
            }
            count_item();
            if (u8(b[p + 9]) & format_mask) {
                Item item = opaque(f);
                if (v.zlib) {
                    item.value_offset = p + 10;
                    item.value_size = size;
                }
                parent.children.push_back(std::move(item));
            } else {
                parent.children.push_back(subframe_item(f, v, p + 10, depth));
            }
            p += 10 + size;
        }
    }

    Item subframe_item(const Id3v2Frame& f, const FrameValue& outer, size_t at, uint32_t depth) {
        if (!outer.zlib) return frame_item(f, depth);
        // inside a decompressed value: decode the bytes directly and point the payloads into the parent's value
        Item item;
        item.key = f.id;
        item.raw = f.raw;
        FrameValue v;
        v.hold = MemoryHold(budget_.memory, f.bytes.size());   // before the copy
        v.bytes = f.bytes;
        v.zlib = true;
        v.frame = &f;
        const size_t first_picture = pictures_.size();
        try {
            decode(normal_id(f.id), v, item, depth);
        } catch (const Failure& e) {
            if (e.status() != AG4_INVALID_STRUCTURE) throw;
            diag_.add(Severity::Warning, f.raw.offset, "id3v2/" + f.id, std::string("the subframe cannot be decoded: ") + e.what());
            pictures_.resize(first_picture);
            item = opaque(f);
        }
        if (item.kind == ItemKind::Opaque) item.value_size = f.bytes.size();
        shift(item, at);
        for (size_t i = first_picture; i < pictures_.size(); ++i)
            if (!pictures_[i].linked) pictures_[i].value_offset += at;
        return item;
    }

    // Payload positions of a subframe decoded on its own become positions in the decompressed value of its parent.
    static void shift(Item& item, size_t at) {
        if (item.payload) item.value_offset += at;
        for (Item& child : item.children) shift(child, at);
    }

    // A table of contents that refers to itself would make an expansion endless (concept 7.1).
    void check_toc_cycles() {
        std::map<std::string, int> state;   // 1: on the path, 2: done
        for (const auto& [root, unused] : toc_) {
            (void)unused;
            if (state[root] == 2) continue;
            std::vector<std::pair<std::string, size_t>> stack{{root, 0}};
            state[root] = 1;
            while (!stack.empty()) {
                auto& [node, next] = stack.back();
                const auto it = toc_.find(node);
                if (it == toc_.end() || next >= it->second.size()) {
                    state[node] = 2;
                    stack.pop_back();
                    continue;
                }
                const std::string child = it->second[next++];
                const int s = state[child];
                if (s == 1) throw Failure(AG4_LIMIT_EXCEEDED, "the table of contents of the ID3v2 tag refers to itself (CTOC \"" + child + "\")");
                if (s == 0) {
                    state[child] = 1;
                    stack.emplace_back(child, 0);
                }
            }
        }
    }

    void number_pictures(std::vector<Item>& items, size_t& index, size_t& picture) {
        for (Item& item : items) {
            if (item.kind == ItemKind::Picture && picture < pictures_.size()) pictures_[picture++].item_index = index;
            ++index;
            number_pictures(item.children, index, picture);
        }
    }
};

}  // namespace

std::optional<Id3v2FrameHead> id3v2_frame_head(const std::string& key, std::span<const std::byte> b, TextFallback fallback) {
    // A terminated string from `from`; the position behind its terminator goes to `next`.  No terminator: nothing can be said about the frame.
    const auto terminated = [&](size_t from, Encoding e, size_t& next) -> std::optional<std::string> {
        if (from > b.size()) return std::nullopt;
        const size_t t = terminator(b, from, e);
        if (t == kNone) return std::nullopt;
        next = t + (wide(e) ? 2 : 1);
        return decode_text(b.subspan(from, t - from), e, fallback).utf8;
    };
    const auto language = [&] { return decode_text(b.subspan(1, 3), Encoding::Latin1, fallback).utf8; };
    Id3v2FrameHead head;
    size_t next = 0;
    std::optional<std::string> s;
    try {
        if (key == "COMM" || key == "USLT") {   // encoding, language, descriptor
            if (b.size() < 4) return std::nullopt;
            head.language = language();
            s = terminated(4, encoding_of(b[0]), next);
        } else if (key == "SYLT") {             // encoding, language, time stamp format, content type, descriptor
            if (b.size() < 6) return std::nullopt;
            head.language = language();
            s = terminated(6, encoding_of(b[0]), next);
        } else if (key == "WXXX") {             // encoding, description
            if (b.empty()) return std::nullopt;
            s = terminated(1, encoding_of(b[0]), next);
        } else if (key == "USER") {             // encoding, language
            if (b.size() < 4) return std::nullopt;
            (void)encoding_of(b[0]);
            head.language = language();
            return head;
        } else if (key == "RVA2" || key == "AENC" || key == "ENCR" || key == "GRID") {   // a Latin-1 string to a NUL; ENCR and GRID: the symbol byte behind it
            s = terminated(0, Encoding::Latin1, next);
            if (s && (key == "ENCR" || key == "GRID")) {
                if (next >= b.size()) return std::nullopt;
                head.symbol = static_cast<uint8_t>(u8(b[next]));
            }
        } else if (key == "EQU2") {             // the interpolation method byte, then the string
            if (b.empty()) return std::nullopt;
            s = terminated(1, Encoding::Latin1, next);
        } else {
            return std::nullopt;
        }
    } catch (const Failure&) {   // an encoding that is not defined; a text that TextFallback::Utf8Strict refuses
        return std::nullopt;
    }
    if (!s) return std::nullopt;
    head.description = std::move(*s);
    return head;
}

Id3v2Read read_id3v2(const ByteSource& src, uint64_t offset, uint64_t length, TextFallback fallback, const Limits& limits, Budget& budget,
                     Diagnostics& diagnostics) {
    const Id3v2Tag parsed = parse_id3v2(src, offset, length, limits, budget, diagnostics, 0);   // each frame is read as its decoder needs it
    return Decoder(src, parsed, fallback, limits, budget, diagnostics).run();
}

}  // namespace ag4
