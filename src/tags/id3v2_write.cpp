// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/id3v2_write.hpp"

#include "abi/guard.hpp"
#include "core/checked.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_frames.hpp"
#include "text/encoding.hpp"
#include "text/nocase.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace ag4 {
namespace {

using Bytes = std::vector<std::byte>;

constexpr uint64_t kMaxSynchsafe = (uint64_t{1} << 28) - 1;   // the 28 bits of a synchsafe size
constexpr size_t kHeader = 10;                                 // the header of the tag and the header of a v2.3/v2.4 frame

std::byte by(uint64_t v) { return static_cast<std::byte>(v & 0xFF); }
unsigned u8(std::byte b) { return static_cast<unsigned>(b); }

void put(Bytes& to, std::string_view s) {
    for (const char c : s) to.push_back(static_cast<std::byte>(static_cast<unsigned char>(c)));
}
void put(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }

// ---- text: UTF-8 in, the bytes of an ID3v2 text encoding out

std::vector<char32_t> code_points(const std::string& s, const char* what) { return utf8_code_points(s, what); }

// The encoding of the new text frames of one tag: the configured one, in the range of the tag's version.
class Texts {
public:
    Texts(uint8_t version, Id3v2Encoding configured, std::vector<std::string>& warnings) : version_(version), enc_(configured), warnings_(warnings) {}

    // The encoding byte of the frame.
    std::byte encoding_byte() {
        switch (effective()) {
            case Id3v2Encoding::Latin1: return std::byte{0};
            case Id3v2Encoding::Utf16: return std::byte{1};
            case Id3v2Encoding::Utf16Be: return std::byte{2};
            case Id3v2Encoding::Utf8: return std::byte{3};
        }
        return std::byte{0};
    }

    // The text without terminator: UTF-16 with a byte order mark (little endian), UTF-16BE without, UTF-8, Latin-1.
    Bytes encode(const std::string& utf8, const char* what) {
        const std::vector<char32_t> cps = code_points(utf8, what);
        Bytes out;
        switch (effective()) {
            case Id3v2Encoding::Latin1:
                for (const char32_t cp : cps) {
                    if (cp > 0xFF) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, std::string("the ") + what + " has a character that ISO-8859-1 cannot hold");
                    out.push_back(by(cp));
                }
                break;
            case Id3v2Encoding::Utf8: put(out, utf8); break;
            case Id3v2Encoding::Utf16:
                out.push_back(std::byte{0xFF});
                out.push_back(std::byte{0xFE});
                for (const char32_t cp : cps) units(cp, out, true);
                break;
            case Id3v2Encoding::Utf16Be:
                for (const char32_t cp : cps) units(cp, out, false);
                break;
        }
        return out;
    }

    // The warning about the encoding, if it was given.
    std::optional<std::string> warning() const {
        if (!warned_) return std::nullopt;
        return std::string("ID3v2.3 has no ") + (enc_ == Id3v2Encoding::Utf8 ? "UTF-8" : "UTF-16BE") + " encoding: new text is written as UTF-16 with a byte order mark";
    }

    // The terminator of a string in the encoding.
    Bytes terminator() {
        const Id3v2Encoding e = effective();
        return (e == Id3v2Encoding::Utf16 || e == Id3v2Encoding::Utf16Be) ? Bytes{std::byte{0}, std::byte{0}} : Bytes{std::byte{0}};
    }

    // A string that is followed by a terminator: an empty one is the terminator alone, but UTF-16 with a BOM keeps its BOM.
    Bytes terminated(const std::string& utf8, const char* what) {
        Bytes out = encode(utf8, what);
        put(out, terminator());
        return out;
    }

    // The body of a text frame: the encoding byte and the text.
    Bytes text_body(const std::string& value, const char* what) {
        Bytes out{encoding_byte()};
        put(out, encode(value, what));
        return out;
    }

    // The body of COMM and USLT: encoding, language, description with its terminator, the text.
    Bytes comment_body(const std::string& language, const std::string& description, const std::string& value, const char* what) {
        Bytes out{encoding_byte()};
        put(out, language);
        put(out, terminated(description, "description"));
        put(out, encode(value, what));
        return out;
    }

private:
    Id3v2Encoding effective() {
        if (version_ == 3 && (enc_ == Id3v2Encoding::Utf8 || enc_ == Id3v2Encoding::Utf16Be)) {
            if (!warned_) {
                warned_ = true;
                warnings_.push_back(*warning());
            }
            return Id3v2Encoding::Utf16;
        }
        return enc_;
    }

    static void units(char32_t cp, Bytes& out, bool little) {
        const auto unit = [&](unsigned u) {
            if (little) { out.push_back(by(u)); out.push_back(by(u >> 8)); }
            else { out.push_back(by(u >> 8)); out.push_back(by(u)); }
        };
        if (cp >= 0x10000) {
            const unsigned v = static_cast<unsigned>(cp - 0x10000);
            unit(0xD800 + (v >> 10));
            unit(0xDC00 + (v & 0x3FF));
        } else {
            unit(static_cast<unsigned>(cp));
        }
    }

    uint8_t version_;
    Id3v2Encoding enc_;
    std::vector<std::string>& warnings_;
    bool warned_ = false;
};

// ---- frames

// One frame of the new tag: header fields and the bytes behind the header (additional header fields and data) in the version of the tag.
struct Frame {
    std::string id;           // 4 characters
    uint16_t flags = 0;
    Bytes body;
    const Item* item = nullptr;   // the decoded item of an existing frame (null for a new one)
    std::optional<std::string> current;   // the text, once the body was written from a text: a later batch of edits combines with this one, not with the item
    uint64_t pending_id = 0;              // the provisional ID of a frame this set of changes creates
    std::string pending_description, pending_language;
    std::vector<std::string> pending_values;   // the values of a frame a change has written
    bool rewritten = false;                    // a change wrote its body: what the reader could not decode is gone
    bool unreadable = false;                   // a text frame set by bytes the reader finds no text in
};

// A frame of the old tag that writing the tag again discards.  A change that names one is an alteration, although the frames after reading do not show it.
struct DroppedFrame {
    const Item* item = nullptr;
    std::string id;       // its name in the tag written, as far as it has one
    std::string reason;
};

struct DroppedFrames {
    std::vector<DroppedFrame> frames;
    bool named = false;   // a change named one of them
};

// A text in a URL frame: ISO-8859-1 (ID3v2.4.0 frames, 4.3), whatever the encoding of the tag.
Bytes latin1_text(const std::string& utf8, const std::string& id) {
    Bytes out;
    for (const char32_t cp : code_points(utf8, id.c_str())) {
        if (cp > 0xFF) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + id + " has a character that ISO-8859-1 cannot hold");
        out.push_back(by(cp));
    }
    return out;
}

// The frames of one version only, by the lists of id3.org, "ID3v2.4.0 changes", sections 4 (deprecated frames) and 5 (new frames); compared with the page on 2026-11-05.
constexpr const char* kOnlyV23[] = {"EQUA", "IPLS", "RVAD", "TDAT", "TIME", "TORY", "TRDA", "TSIZ", "TYER"};
constexpr const char* kOnlyV24[] = {"ASPI", "EQU2", "RVA2", "SEEK", "SIGN", "TDEN", "TDOR", "TDRC", "TDRL", "TDTG", "TIPL", "TMCL", "TMOO", "TPRO", "TSOA", "TSOP", "TSOT", "TSST"};

// The text the frame holds now, or nullptr.
const std::string* current_text(const Frame& f) {
    if (f.current) return &*f.current;
    return f.item && !f.item->texts.empty() ? &f.item->texts.front() : nullptr;
}

Bytes frame_bytes(const Frame& f, uint8_t version) {
    Bytes out;
    out.reserve(kHeader + f.body.size());
    put(out, f.id);
    const uint64_t size = f.body.size();
    if (version == 4) {
        const std::array<std::byte, 4> s = id3v2_synchsafe(size);   // LimitExceeded above 2^28 - 1
        out.insert(out.end(), s.begin(), s.end());
    } else {
        if (size > UINT32_MAX) throw Failure(AG4_LIMIT_EXCEEDED, "the ID3v2 frame " + f.id + " is larger than 4 GiB");
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(by(size >> shift));
    }
    out.push_back(by(f.flags >> 8));
    out.push_back(by(f.flags));
    put(out, f.body);
    return out;
}

// ID3v2.2 frame ID -> ID3v2.3 frame ID (id3.org, ID3v2.2 "Declared ID3v2 frames" against ID3v2.3.0 "Declared ID3v2 frames"; the iTunes IDs
// TCP, TST, TSA, TSP, TS2, TSC, GP1, MVN and MVI are the ones mutagen maps too).
std::optional<std::string> v22_to_v23(const std::string& id) {
    static const std::pair<const char*, const char*> kMap[] = {
        {"BUF", "RBUF"}, {"CNT", "PCNT"}, {"COM", "COMM"}, {"CRA", "AENC"}, {"EQU", "EQUA"}, {"ETC", "ETCO"}, {"GEO", "GEOB"}, {"IPL", "IPLS"},
        {"MCI", "MCDI"}, {"MLL", "MLLT"}, {"PIC", "APIC"}, {"POP", "POPM"}, {"REV", "RVRB"}, {"RVA", "RVAD"}, {"SLT", "SYLT"}, {"STC", "SYTC"},
        {"TAL", "TALB"}, {"TBP", "TBPM"}, {"TCM", "TCOM"}, {"TCO", "TCON"}, {"TCR", "TCOP"}, {"TDA", "TDAT"}, {"TDY", "TDLY"}, {"TEN", "TENC"},
        {"TFT", "TFLT"}, {"TIM", "TIME"}, {"TKE", "TKEY"}, {"TLA", "TLAN"}, {"TLE", "TLEN"}, {"TMT", "TMED"}, {"TOA", "TOPE"}, {"TOF", "TOFN"},
        {"TOL", "TOLY"}, {"TOR", "TORY"}, {"TOT", "TOAL"}, {"TP1", "TPE1"}, {"TP2", "TPE2"}, {"TP3", "TPE3"}, {"TP4", "TPE4"}, {"TPA", "TPOS"},
        {"TPB", "TPUB"}, {"TRC", "TSRC"}, {"TRD", "TRDA"}, {"TRK", "TRCK"}, {"TSI", "TSIZ"}, {"TSS", "TSSE"}, {"TT1", "TIT1"}, {"TT2", "TIT2"},
        {"TT3", "TIT3"}, {"TXT", "TEXT"}, {"TXX", "TXXX"}, {"TYE", "TYER"}, {"UFI", "UFID"}, {"ULT", "USLT"}, {"WAF", "WOAF"}, {"WAR", "WOAR"},
        {"WAS", "WOAS"}, {"WCM", "WCOM"}, {"WCP", "WCOP"}, {"WPB", "WPUB"}, {"WXX", "WXXX"},
        {"TCP", "TCMP"}, {"TST", "TSOT"}, {"TSA", "TSOA"}, {"TSP", "TSOP"}, {"TS2", "TSO2"}, {"TSC", "TSOC"}, {"GP1", "GRP1"}, {"MVN", "MVNM"},
        {"MVI", "MVIN"}};
    for (const auto& [from, to] : kMap)
        if (id == from) return std::string(to);
    return std::nullopt;
}

// A v2.3 frame ID in a v2.4 tag: the renamed frames; nullopt for the frames v2.4 does not have and that cannot be turned into another.
std::optional<std::string> v23_to_v24(const std::string& id) {
    if (id == "TYER") return std::string("TDRC");
    if (id == "TORY") return std::string("TDOR");
    if (id == "IPLS") return std::string("TIPL");
    for (const char* gone : {"TDAT", "TIME", "TRDA", "TSIZ", "EQUA", "RVAD"})
        if (id == gone) return std::nullopt;
    return id;
}

// The identity of an item whose name is `key` already.
bool item_matches(const Item& item, const std::string& key, const std::string& description, const std::string& language, const std::string& url) {
    if (key == "PRIV") return false;
    const bool in_body = key == "TXXX" || key == "WXXX" || key == "COMM" || key == "USLT" || key == "UFID" || key == "POPM" || key == "GEOB" || key == "CHAP" || key == "CTOC" || key == "WOAR" || key == "WCOM" || key == "APIC";
    if (in_body && item.kind == ItemKind::Opaque) return false;   // encrypted or not decodable: its description, language or URL is not the empty one, it is not known
    if (key == "TXXX" || key == "WXXX" || key == "UFID" || key == "POPM" || key == "GEOB" || key == "CHAP" || key == "CTOC" || key == "APIC") return item.description == description;
    if (key == "WOAR" || key == "WCOM") return item.texts.size() == 1 && item.texts.front() == url;   // may repeat, but not with the same content
    if (key == "COMM" || key == "USLT") return item.description == description && (language.empty() || item.language == language);
    return description.empty() || item.description == description;
}

std::string mime_of_format(const std::string& format) {
    std::string lower = format;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "jpg") return "image/jpeg";
    if (lower == "-->") return "-->";
    return "image/" + lower;   // png, gif, bmp and any other format name
}

// The frames of the existing primary tag in the target version.
class Reader {
public:
    Reader(const ByteSource& src, const TagInstance& tag, uint8_t flags, uint8_t target, std::vector<std::string>& warnings, DroppedFrames* dropped)
        : src_(src), tag_(tag), flags_(flags), major_(tag.version_major), target_(target), warnings_(warnings), dropped_(dropped) {}

    std::vector<Frame> frames() {
        std::vector<Frame> out;
        for (const Item& item : tag_.items) {
            std::optional<Frame> f = frame_of(item);
            if (f) out.push_back(std::move(*f));
        }
        return out;
    }

private:
    const ByteSource& src_;
    const TagInstance& tag_;
    uint8_t flags_;       // the flags of the tag header
    unsigned major_;
    uint8_t target_;
    std::vector<std::string>& warnings_;
    DroppedFrames* dropped_;

    void note_dropped(const Item& item, const std::string& id, std::string reason) {
        if (dropped_) dropped_->frames.push_back({&item, id3v2_written_key(id, major_, target_).value_or(id), std::move(reason)});
    }

    [[noreturn]] void cannot_read(const Item& item) {
        throw Failure(AG4_TRUNCATED, "the ID3v2 frame " + item.key + " cannot be read again", static_cast<int64_t>(item.raw.offset));
    }

    std::optional<Frame> frame_of(const Item& item) {
        const size_t header = major_ == 2 ? 6 : kHeader;
        uint64_t end = 0, tag_end = 0;
        if (item.raw.length < header || !checked_add(item.raw.offset, item.raw.length, end) ||
            !checked_add(tag_.range.offset, tag_.range.length, tag_end) || end > src_.size() || item.raw.offset < tag_.range.offset || end > tag_end)
            cannot_read(item);
        Chunk chunk = read_chunk(src_, item.raw.offset, static_cast<size_t>(item.raw.length));
        if (chunk.data.size() != item.raw.length) cannot_read(item);
        Bytes raw = std::move(chunk.data);
        if (major_ <= 3 && (flags_ & 0x80)) raw = resynchronise(raw).bytes;   // the whole tag was unsynchronised; the frame is back in its form
        if (raw.size() < header) cannot_read(item);

        Frame f;
        f.item = &item;
        std::string id(reinterpret_cast<const char*>(raw.data()), major_ == 2 ? 3 : 4);
        if (major_ >= 3 && raw[3] == std::byte{0}) id.resize(3);   // a v2.2 ID padded with a zero byte (old iTunes)
        if (major_ >= 3) f.flags = static_cast<uint16_t>((u8(raw[8]) << 8) | u8(raw[9]));
        f.body.assign(raw.begin() + static_cast<std::ptrdiff_t>(header), raw.end());

        if (major_ == 4) {
            const bool tag_unsync = (flags_ & 0x80) != 0;
            if (tag_unsync) {
                // every frame of the tag is unsynchronised: undo it for the data behind the additional header fields, and say so no more
                size_t extra = 0;
                if (f.flags & 0x0040) extra += 1;   // group
                if (f.flags & 0x0004) extra += 1;   // encryption method
                if (f.flags & 0x0001) extra += 4;   // data length indicator
                if (extra > f.body.size()) cannot_read(item);
                Bytes data(f.body.begin() + static_cast<std::ptrdiff_t>(extra), f.body.end());
                f.body.resize(extra);
                put(f.body, resynchronise(data).bytes);
                f.flags = static_cast<uint16_t>(f.flags & ~0x0002u);
            } else {
                // old iTunes wrote the size as a plain number: it is written as a synchsafe number now
                const std::array<std::byte, 4> safe = id3v2_synchsafe(f.body.size() <= kMaxSynchsafe ? f.body.size() : 0);
                if (!std::equal(safe.begin(), safe.end(), raw.begin() + 4))
                    warnings_.push_back("ID3v2 frame " + id + ": the size was written as a plain number, it is written as a synchsafe number");
            }
        }

        // an unknown (not decoded) frame with the "tag alter preservation" flag (v2.3 bit 0x8000, v2.4 bit 0x4000 of the status flags) is discarded when
        // the tag is rewritten (ID3v2.3.0 and ID3v2.4.0 structure, "Frame header flags")
        if (major_ >= 3 && item.kind == ItemKind::Opaque && (f.flags & (major_ == 3 ? 0x8000u : 0x4000u))) {
            warnings_.push_back("ID3v2 frame " + id + " is unknown and has the tag alter preservation flag: it was discarded because the tag is rewritten");
            note_dropped(item, id, "it is unknown and has the tag alter preservation flag");
            return std::nullopt;
        }

        // the ID in the target version
        if (id.size() == 3) {
            const std::optional<std::string> mapped = v22_to_v23(id);
            if (!mapped) return drop(item, id, target_ == 3 ? "ID3v2.3" : "ID3v2.4");
            if (id == "PIC" && major_ == 2) {   // v2.2: the three-letter image format; APIC: a MIME type with a terminator
                if (f.body.size() < 5) return drop(item, id, target_ == 3 ? "ID3v2.3" : "ID3v2.4");
                const std::string format(reinterpret_cast<const char*>(f.body.data()) + 1, 3);
                Bytes apic{f.body[0]};
                put(apic, mime_of_format(format));
                apic.push_back(std::byte{0});
                apic.insert(apic.end(), f.body.begin() + 4, f.body.end());   // the picture type, the description, the data
                f.body = std::move(apic);
            }
            id = *mapped;
        }
        if (target_ == 4 && major_ != 4) {
            const std::optional<std::string> renamed = v23_to_v24(id);
            if (!renamed) return drop(item, id, "ID3v2.4");
            id = *renamed;
        }
        f.id = std::move(id);
        return f;
    }

    std::optional<Frame> drop(const Item& item, const std::string& id, const char* version) {
        warnings_.push_back("ID3v2 frame " + id + " has no equivalent in " + version + ": it was dropped");
        note_dropped(item, id, std::string("it has no equivalent in ") + version);
        return std::nullopt;
    }
};

// ---- the edits

bool digits_at(const std::string& s, size_t at, size_t n) {
    return s.size() >= at + n && std::all_of(s.begin() + static_cast<std::ptrdiff_t>(at), s.begin() + static_cast<std::ptrdiff_t>(at + n), [](char c) { return c >= '0' && c <= '9'; });
}

// A date as the frames of ID3v2.3 hold it (ID3v2.3.0 4.2.1): TYER the year, TDAT day and month (DDMM), TIME hour and minute (HHMM).
struct DateV23 {
    std::string year, day, time;
    bool whole = true;   // false: the three frames cannot hold all of the value
};

DateV23 date_v23(const std::string& value) {
    DateV23 d;
    d.year = value;
    if (value.size() <= 4 || !digits_at(value, 0, 4)) return d;   // no year in front: the text as it is
    d.year = value.substr(0, 4);
    d.whole = false;
    const auto number = [&](size_t at) { return (value[at] - '0') * 10 + (value[at + 1] - '0'); };
    if (value[4] != '-' || !digits_at(value, 5, 2) || value.size() < 10 || value[7] != '-' || !digits_at(value, 8, 2)) return d;
    if (number(5) < 1 || number(5) > 12 || number(8) < 1 || number(8) > 31) return d;
    if (value.size() > 10 && value[10] != 'T' && value[10] != ' ') return d;
    d.day = value.substr(8, 2) + value.substr(5, 2);
    d.whole = value.size() == 10;
    if (d.whole || !digits_at(value, 11, 2) || value.size() < 16 || value[13] != ':' || !digits_at(value, 14, 2) || number(11) > 23 || number(14) > 59) return d;
    d.time = value.substr(11, 2) + value.substr(14, 2);
    d.whole = value.size() == 16;
    return d;
}

class Editor {
public:
    Editor(std::vector<Frame>& frames, uint8_t version, Texts& texts, std::vector<std::string>& warnings, const EditSet& edits, bool strict, DroppedFrames* dropped = nullptr)
        : frames_(frames), version_(version), texts_(texts), warnings_(warnings), edits_(edits), strict_(strict), dropped_(dropped) {}

    void run() {
        bool done_track = false, done_disc = false, done_date = false;
        for (const FieldEdit& e : edits_.edits()) {
            switch (e.field) {
                case Field::Track:
                case Field::TrackTotal:
                    if (!std::exchange(done_track, true)) pair("TRCK", Field::Track, Field::TrackTotal);
                    break;
                case Field::Disc:
                case Field::DiscTotal:
                    if (!std::exchange(done_disc, true)) pair("TPOS", Field::Disc, Field::DiscTotal);
                    break;
                case Field::Year:
                case Field::Date:
                    if (!std::exchange(done_date, true)) date();
                    break;
                case Field::Rating: rating(e); break;
                case Field::ReplayGainTrack:
                case Field::ReplayGainAlbum: gain(e); break;
                case Field::Comment: comment(e); break;
                case Field::Lyrics: lyrics(e); break;
                case Field::Encoder:
                    if (e.value) {
                        text(frame_id(e.field), *e.value, field_name(e.field));
                    } else {   // the read map takes the encoder from TENC too
                        erase_all("TSSE");
                        erase_all("TENC");
                    }
                    break;
                default:
                    if (!e.value) erase_all(frame_id(e.field));
                    else text(frame_id(e.field), *e.value, field_name(e.field));
                    break;
            }
        }
    }

    // One change of an item.  A frame a field change or the version took is told, and nothing else happens.
    void apply(const ItemChange& c) {
        switch (c.op) {
            case ItemOp::Remove: {
                const auto gone = std::remove_if(frames_.begin(), frames_.end(), [&](const Frame& f) { return (f.item && f.item->id == c.target) || (f.pending_id && f.pending_id == c.target); });
                // a frame of the file that the writing drops goes with the writing, as asked, also when a set before made a pending frame with its ID
                if (dropped_frame(c.target)) dropped_->named = true;
                else if (gone == frames_.end()) warnings_.push_back("an ID3v2 frame to remove was already gone");
                frames_.erase(gone, frames_.end());
                return;
            }
            case ItemOp::SetText:
            case ItemOp::SetBytes: {
                warn_other_version(c.key);
                Frame* at = by_id(c.target);
                if (!at)   // a frame a field change wrote has no ID yet: it is this one, not a second frame of the identity
                    for (Frame& f : frames_)
                        if (!f.item && !f.pending_id && same_identity(f, c)) {
                            f.pending_id = c.target;
                            at = &f;
                            break;
                        }
                if (!at) {
                    Frame f;
                    f.id = c.key;
                    f.pending_id = c.target;
                    f.pending_description = c.description;
                    f.pending_language = c.language;
                    frames_.push_back(std::move(f));
                    at = &frames_.back();
                }
                at->flags = 0;
                at->rewritten = true;
                if (c.op == ItemOp::SetText) {
                    // no language given: the frame keeps its own (an identity without a language finds a frame of any language)
                    write_values(*at, c.key, c.description, c.language.empty() ? language_of(*at) : c.language, {c.text});
                } else {
                    at->body = bytes_of(c);
                    at->current.reset();
                    if (c.key == "WOAR" || c.key == "WCOM") at->current = c.text;   // their identity: the URL in the bytes
                    at->pending_values.clear();
                    if (id3v2_is_text_frame(c.key)) {   // what the frame holds now is what the reader finds in the bytes, never the text of the old frame
                        at->pending_values = c.values.value_or(std::vector<std::string>{});
                        at->current = at->pending_values.empty() ? std::string() : at->pending_values.front();
                        at->unreadable = !c.values;
                    }
                }
                warn_duplicates(c, *at);
                return;
            }
            case ItemOp::AddPicture: {
                if (c.withdrawn) return;   // added and removed again in this set (P3): no frame
                if (c.key != "APIC" || bytes_of(c).empty() || static_cast<unsigned>(c.picture.type) > 20)
                    throw Failure(AG4_INTERNAL, "a picture change without its image or its APIC key");
                // ID3v2.3.0 4.15, ID3v2.4.0 4.14: the encoding, the media type (ISO-8859-1) and a zero byte, the picture type, the description in the encoding with its terminator, the image
                Frame f;
                f.id = "APIC";
                f.pending_id = c.target;
                f.pending_description = c.description;
                f.rewritten = true;
                f.body.push_back(texts_.encoding_byte());
                put(f.body, c.picture.mime);
                f.body.push_back(std::byte{0});
                f.body.push_back(static_cast<std::byte>(static_cast<unsigned>(c.picture.type)));
                put(f.body, texts_.terminated(c.description, "picture description"));
                put(f.body, bytes_of(c));   // the caller's bytes also in the resolver's copy of the entry (step 6)
                frames_.push_back(std::move(f));
                return;
            }
            case ItemOp::SetEntry:
            case ItemOp::RemoveEntry: entry(c); return;
            case ItemOp::ReplaceText:
            case ItemOp::AppendText: {
                Frame* at = by_id(c.target);
                if (!at) {
                    if (const DroppedFrame* d = dropped_frame(c.target))   // rule 2: exact or refused; the value has no frame to go into
                        throw Failure(AG4_UNSUPPORTED, "the ID3v2 frame " + d->item->key + " cannot be changed: writing the tag again discards it, because " + d->reason, static_cast<int64_t>(d->item->raw.offset));
                    warnings_.push_back("an ID3v2 frame to change was already gone");
                    return;
                }
                std::vector<std::string> values = at->item && !at->rewritten ? at->item->texts : at->pending_values;
                if (c.op == ItemOp::ReplaceText) {
                    values = {c.text};
                } else {
                    if (version_ != 4 || at->id[0] != 'T') throw Failure(AG4_UNSUPPORTED, "the frame " + at->id + " of this version holds no list of values");
                    if (at->unreadable || (at->item && at->item->kind == ItemKind::Opaque && !at->rewritten)) throw Failure(AG4_UNSUPPORTED, "the frame " + at->id + " cannot be decoded: a further value would lose its content");
                    values.push_back(c.text);
                }
                at->flags = 0;
                write_values(*at, at->id, description_of(*at), language_of(*at), std::move(values));
                return;
            }
        }
        throw Failure(AG4_INTERNAL, "an unknown item operation");   // P4: no op falls through silently (the tag would read as unchanged and be copied)
    }

private:
    std::vector<Frame>& frames_;
    uint8_t version_;
    Texts& texts_;
    std::vector<std::string>& warnings_;
    const EditSet& edits_;
    bool strict_;
    DroppedFrames* dropped_;

    std::string frame_id(Field f) const { return id3v2_frame_ids(f, version_).front(); }

    const DroppedFrame* dropped_frame(uint64_t item_id) const {
        if (dropped_)
            for (const DroppedFrame& d : dropped_->frames)
                if (d.item->id == item_id) return &d;
        return nullptr;
    }

    void erase_all(const std::string& id) {
        if (dropped_)
            for (const DroppedFrame& d : dropped_->frames)
                if (d.id == id) dropped_->named = true;   // a removal that names it: it goes with the writing
        frames_.erase(std::remove_if(frames_.begin(), frames_.end(), [&](const Frame& f) { return f.id == id; }), frames_.end());
    }

    Frame* first(const std::string& id) {
        for (Frame& f : frames_)
            if (f.id == id) return &f;
        return nullptr;
    }

    // The first frame with the ID gets the new body (and no flags: compression, encryption and the group belonged to the old data); else a new
    // frame is appended.
    void put_body(const std::string& id, Frame* at, Bytes body, std::optional<std::string> current = std::nullopt) {
        if (!at) {
            Frame f;
            f.id = id;
            frames_.push_back(std::move(f));
            at = &frames_.back();
        }
        at->body = std::move(body);
        at->flags = 0;
        at->rewritten = true;
        at->unreadable = false;
        at->pending_values.clear();
        if (current) at->pending_values.push_back(*current);   // a further value goes behind this text, not behind the old one
        at->current = std::move(current);
    }

    // A mapped or named field: one frame of the ID (and of the description, for TXXX, WXXX, COMM and USLT) stays, with the text, or none.
    void entry(const ItemChange& c) {
        const bool described = c.key == "TXXX" || c.key == "WXXX" || c.key == "COMM" || c.key == "USLT";
        const auto named = [&](const Frame& f) {
            if (f.id != c.key) return false;
            if (!described) return true;
            const bool hidden = f.item && f.item->kind == ItemKind::Opaque && !f.rewritten;   // its description cannot be read
            return !hidden && equal_nocase(description_of(f), c.description);
        };
        if (dropped_)
            for (const DroppedFrame& d : dropped_->frames)
                if (d.id == c.key && (!described || equal_nocase(d.item->description, c.description))) dropped_->named = true;
        const auto first_one = std::find_if(frames_.begin(), frames_.end(), named);
        const auto from = c.op == ItemOp::SetEntry && first_one != frames_.end() ? first_one + 1 : first_one;
        frames_.erase(std::remove_if(from, frames_.end(), named), frames_.end());
        if (c.op == ItemOp::RemoveEntry) return;
        warn_other_version(c.key);
        const auto at = std::find_if(frames_.begin(), frames_.end(), named);
        if (at != frames_.end()) {
            at->flags = 0;
            write_values(*at, c.key, description_of(*at), language_of(*at), {c.text});
            return;
        }
        Frame f;
        f.id = c.key;
        f.pending_description = c.description;
        write_values(f, c.key, c.description, language_of(f), {c.text});
        frames_.push_back(std::move(f));
    }

    Frame* by_id(uint64_t id) {
        for (Frame& f : frames_)
            if ((f.item && f.item->id == id) || (f.pending_id && f.pending_id == id)) return &f;
        return nullptr;
    }

    // The body of a text-like frame; Unsupported for a frame that has no text form.
    Bytes text_like_body(const std::string& id, const std::string& description, const std::string& language, const std::vector<std::string>& values) {
        if (id == "COMM" || id == "USLT") return texts_.comment_body(language, description, values.front(), id.c_str());
        if (id == "TXXX") {
            Bytes out{texts_.encoding_byte()};
            put(out, texts_.terminated(description, "description"));
            put(out, list_body(values, id));
            return out;
        }
        if (id == "WXXX") {
            Bytes out{texts_.encoding_byte()};
            put(out, texts_.terminated(description, "description"));
            put(out, latin1_text(values.front(), id));
            return out;
        }
        if (id[0] == 'W') {
            if (values.front().empty()) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the URL frame " + id + " must not be empty: a frame has at least one byte");
            return latin1_text(values.front(), id);
        }
        if (id3v2_is_text_frame(id)) {
            Bytes out{texts_.encoding_byte()};
            put(out, list_body(values, id));
            if (id == "IPLS") put(out, texts_.terminator());   // ID3v2.3.0 4.4: every string of the list is terminated, the last one too
            return out;
        }
        throw Failure(AG4_UNSUPPORTED, "the frame " + id + " has no text form: use ag4_set_item_bytes");
    }

    // The values of a text frame: separated by the terminator of the encoding (ID3v2.4.0 frames, 4.2); in UTF-16 each with its BOM, all of one byte order (structure, 4).
    Bytes list_body(const std::vector<std::string>& values, const std::string& id) {
        Bytes out;
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) put(out, texts_.terminator());
            put(out, texts_.encode(values[i], id.c_str()));
        }
        return out;
    }

    // The frame holds these values now; later batches of edits and later changes read them.
    void write_values(Frame& f, const std::string& id, const std::string& description, const std::string& language, std::vector<std::string> values) {
        f.body = text_like_body(id, description, language, values);
        f.rewritten = true;
        f.unreadable = false;
        f.current = values.front();
        f.pending_values = std::move(values);
    }

    static const std::string& description_of(const Frame& f) { return f.item ? f.item->description : f.pending_description; }

    // The identity of a frame and a change, in what the frames hold by now.  A frame without an item was written by this set of changes, a field change gives it no description and the language XXX.
    bool same_identity(const Frame& f, const ItemChange& c) const {
        if (f.id != c.key || c.key == "PRIV") return false;
        const Id3v2IdentityRule rule = id3v2_identity_rule(c.key, version_);
        if (c.op == ItemOp::SetBytes && rule == Id3v2IdentityRule::Content) return false;   // identical bytes never get this far: the call changed nothing
        if (c.op == ItemOp::SetBytes && (rule == Id3v2IdentityRule::OwnerAndSymbol || (rule == Id3v2IdentityRule::Head && !read_by_the_reader(c.key)))) return same_head(f, c);
        if (c.key == "WOAR" || c.key == "WCOM") {
            const std::string* url = current_text(f);
            return url && *url == c.text;
        }
        if (f.item) return item_matches(*f.item, c.key, c.description, c.language, c.text);
        if (f.pending_description != c.description) return false;
        return c.language.empty() || language_of(f) == c.language;
    }

    static bool read_by_the_reader(const std::string& key) { return key == "COMM" || key == "USLT" || key == "TXXX" || key == "WXXX" || key == "APIC" || key == "UFID" || key == "POPM" || key == "GEOB" || key == "CHAP" || key == "CTOC"; }

    // The frames the reader keeps opaque, and USER: the head of the body as it stands now.  A body behind compression, encryption or another format flag says nothing.
    bool same_head(const Frame& f, const ItemChange& c) const {
        if (f.flags & (version_ == 3 ? 0x00E0u : 0x004Fu)) return false;
        const std::optional<Id3v2FrameHead> a = id3v2_frame_head(c.key, f.body, TextFallback::Latin1);
        const std::optional<Id3v2FrameHead> b = id3v2_frame_head(c.key, bytes_of(c), TextFallback::Latin1);
        if (!a || !b) return false;
        if (b->symbol) return a->description == b->description || a->symbol == b->symbol;
        return a->description == b->description && a->language == b->language;
    }

    void warn_once(std::string text) {
        if (std::find(warnings_.begin(), warnings_.end(), text) == warnings_.end()) warnings_.push_back(std::move(text));
    }

    void warn_duplicates(const ItemChange& c, const Frame& changed) {
        for (const Frame& f : frames_)
            if (&f != &changed && same_identity(f, c)) {
                warn_once("ID3v2 frame " + c.key + ": the file holds more than one frame of this identity: the first one was changed; the others have their own IDs");
                return;
            }
    }

    // N12: a frame of the other version is written, and told.
    void warn_other_version(const std::string& key) {
        const auto holds = [&](const auto& list) { return std::find(std::begin(list), std::end(list), key) != std::end(list); };
        if (version_ == 3 ? holds(kOnlyV24) : holds(kOnlyV23))
            warn_once("ID3v2 frame " + key + " is not defined in ID3v2." + std::to_string(version_) + ": it is written as asked");
    }

    void text(const std::string& id, const std::string& value, const char* what) { put_body(id, first(id), texts_.text_body(value, what), value); }

    // "n/total" in TRCK and TPOS: each field keeps the other part of the old value (Decision 8).
    void pair(const std::string& id, Field number_field, Field total_field) {
        std::string old_number, old_total;
        for (const Frame& f : frames_) {   // the value the read map would use: the first frame with a non-empty text
            const std::string* v = f.id == id ? current_text(f) : nullptr;
            if (!v || v->empty()) continue;
            const size_t slash = v->find('/');
            old_number = v->substr(0, slash);
            old_total = slash == std::string::npos ? std::string() : v->substr(slash + 1);
            break;
        }
        const FieldEdit* number = edits_.find(number_field);
        const FieldEdit* total = edits_.find(total_field);
        // a number with a slash ("5/12", "5/", "/12") sets both parts: the total of the old value is not kept (owner, Task 2 rule 4)
        std::string n = old_number, t = old_total;
        if (number) {
            const std::string v = number->value.value_or(std::string());
            const size_t slash = v.find('/');
            n = v.substr(0, slash);
            if (slash != std::string::npos) t = v.substr(slash + 1);
        }
        if (total) t = total->value.value_or(std::string());
        const bool only_removals = (!number || !number->value) && (!total || !total->value);
        // a part that cannot be written is named by its own field: the total kept from the old value is not the Track
        if (!n.empty()) texts_.text_body(n, field_name(number_field));
        if (!t.empty()) texts_.text_body(t, field_name(total_field));
        std::string value = n;
        if (!t.empty()) value += "/" + t;
        if (value.empty() && only_removals) erase_all(id);
        else text(id, value, field_name(number ? number_field : total_field));
    }

    // Year and Date: TYER with TDAT and TIME (v2.3) or TDRC (v2.4).  The frame of the other version would still be read as the date: it is dropped.
    void date() {
        const std::string own = frame_id(Field::Date);
        const std::string other = own == "TYER" ? "TDRC" : "TYER";
        const FieldEdit* year = edits_.find(Field::Year);
        const FieldEdit* date = edits_.find(Field::Date);
        const FieldEdit* chosen = date ? date : year;
        if (year && date && year->value != date->value) warnings_.push_back("Year and Date are both set to different values: Date is written");
        // Writing per tag changes only what is named (owner, 2026-11-05): the frame of the other version stays, and the caller is told.
        const auto keep_other = [&] {
            if (first(other)) warnings_.push_back("ID3v2 frame " + other + " stays in the tag: only " + own + " was changed, and a reader may still take the date from " + other);
        };
        const bool v23 = own == "TYER";
        if (!chosen->value) {
            erase_all(own);
            if (v23) {
                erase_all("TDAT");
                erase_all("TIME");
            }
            if (strict_) keep_other();
            else erase_all(other);
            return;
        }
        std::string value = *chosen->value;
        const bool year_alone = !date && value.size() <= 4;   // a longer value is a date
        if (own == "TDRC" && year_alone && !value.empty()) {   // Year alone: only the year part of the old value changes (owner, Task 2 rule 5); "" empties the frame as Date "" does (G3)
            std::string old;
            for (const Frame& f : frames_) {
                const std::string* v = f.id == "TDRC" ? current_text(f) : nullptr;
                if (v && !v->empty()) { old = *v; break; }
            }
            if (old.size() >= 4 && std::all_of(old.begin(), old.begin() + 4, [](char c) { return c >= '0' && c <= '9'; })) value += old.substr(4);
        }
        DateV23 parts;
        if (v23) {
            parts = date_v23(value);
            if (!parts.whole) {
                static constexpr const char* kHolds = "ID3v2.3 holds a date as year (TYER), day and month (TDAT), hour and minute (TIME): \"";
                if (strict_) throw Failure(AG4_VALUE_TOO_LARGE, kHolds + value + "\" does not fit");
                warnings_.push_back(kHolds + value + "\" is written as " + parts.year + (parts.day.empty() ? "" : " " + parts.day) + (parts.time.empty() ? "" : " " + parts.time));
            }
            value = parts.year;
        }
        if (strict_) {
            keep_other();
        } else if (first(other)) {
            warnings_.push_back("ID3v2 frame " + other + " was dropped: the date is written to " + own);
            erase_all(other);
        }
        text(own, value, field_name(chosen->field));
        if (!v23 || (year_alone && !value.empty())) return;   // the year alone: day, month and time stay
        for (const auto& [id, part] : {std::pair<const char*, const std::string&>{"TDAT", parts.day}, {"TIME", parts.time}}) {
            if (part.empty()) erase_all(id);
            else text(id, part, field_name(chosen->field));
        }
    }

    static std::string language_of(const Frame& f) {
        const std::string& l = f.item ? f.item->language : f.pending_language;
        const bool ok = l.size() == 3 && std::all_of(l.begin(), l.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });   // not std::isalpha: that goes by the locale of the application
        return ok ? l : "XXX";
    }

    // Writing per tag (owner, 2026-11-05): a COMM or USLT the reader could not decode (encrypted, damaged) has a description nobody can see and gives no field, so no field names it.
    // ag4_set_field still takes it for one without a description (step 6 of the design).
    bool unseen(const Frame& f) const { return strict_ && f.item && f.item->kind == ItemKind::Opaque && !f.rewritten; }

    void tell_unseen(const std::string& id) {
        for (const Frame& f : frames_)
            if (f.id == id && unseen(f)) {
                warn_once("ID3v2 frame " + id + " stays in the tag: it cannot be decoded, so its description is not known and the field does not name it; ag4_remove_item removes it");
                return;
            }
    }

    // TXXX with the description of the field in any case: the first one keeps its place and its spelling, a further one of the name goes, and a removal takes all of them.
    void gain(const FieldEdit& e) {
        const std::string name(id3v2_field_description(e.field));
        const auto named = [&](const Frame& f) { return f.id == "TXXX" && equal_nocase(description_of(f), name); };
        const auto first_one = std::find_if(frames_.begin(), frames_.end(), named);
        const auto from = e.value && first_one != frames_.end() ? first_one + 1 : first_one;
        frames_.erase(std::remove_if(from, frames_.end(), named), frames_.end());
        if (!e.value) return;
        const auto at = std::find_if(frames_.begin(), frames_.end(), named);
        const std::string spelled = at == frames_.end() ? name : description_of(*at);
        Bytes body{texts_.encoding_byte()};
        put(body, texts_.terminated(spelled, "description"));
        put(body, texts_.encode(*e.value, field_name(e.field)));
        const bool made = at == frames_.end();
        put_body("TXXX", made ? nullptr : &*at, std::move(body), e.value);
        if (made) frames_.back().pending_description = spelled;   // its identity for a later change
    }

    // POPM: the frame the read map uses, the first one with a rating.  Its byte alone changes: the address names the program it belongs to, the counter is another value.
    // The frames of other programs stay; a removal takes all of them, or the field would still be read.
    void rating(const FieldEdit& e) {
        if (!e.value) {
            erase_all("POPM");
            return;
        }
        const uint8_t value = id3v2_rating(*e.value);
        const auto holds_rating = [](const Bytes& b) { return b.end() - std::find(b.begin(), b.end(), std::byte{0}) >= 2; };   // the bytes a caller set may have none
        const auto at = std::find_if(frames_.begin(), frames_.end(), [&](const Frame& f) { return f.id == "POPM" && (f.rewritten ? holds_rating(f.body) : f.item && f.item->kind != ItemKind::Opaque); });
        if (at == frames_.end()) {
            put_body("POPM", nullptr, Bytes{std::byte{0}, by(value)}, e.value);   // no address and no counter, which the standard lets a writer leave out
            return;
        }
        Bytes body;
        if (at->rewritten || (at->flags & (version_ == 3 ? 0x00E0u : 0x004Fu)) == 0) {
            body = at->body;
        } else {   // compressed or with a length in front: the values the reader found in it
            body = latin1_text(at->item->description, "POPM");
            body.push_back(std::byte{0});
            body.push_back(std::byte{0});
            const uint64_t counter = at->item->numbers.size() > 1 ? at->item->numbers[1] : 0;
            if (counter) for (int shift = counter > UINT32_MAX ? 56 : 24; shift >= 0; shift -= 8) body.push_back(by(counter >> shift));
        }
        const auto end = std::find(body.begin(), body.end(), std::byte{0});
        if (body.end() - end < 2) throw Failure(AG4_INTERNAL, "a POPM frame without a rating");
        *(end + 1) = by(value);
        put_body("POPM", &*at, std::move(body), e.value);
    }

    // COMM: the frame without a description (a COMM with one is the value of an application, iTunNORM and the like, and stays).  A frame without an item
    // was written by an earlier batch of edits, without a description and with the language XXX, or by an item change: with a description or another language that one is
    // its caller's and stays; with neither it has the identity of the frame this would write.  A frame the writing drops is always one the reader could not decode, so no removal here names it.
    void comment(const FieldEdit& e) {
        const auto plain = [this](const Frame& f) { return f.id == "COMM" && !unseen(f) && (f.item ? f.item->description.empty() : f.pending_description.empty() && language_of(f) == "XXX"); };
        tell_unseen("COMM");
        if (!e.value) {
            frames_.erase(std::remove_if(frames_.begin(), frames_.end(), plain), frames_.end());
            return;
        }
        Frame* at = nullptr;
        for (Frame& f : frames_)
            if (plain(f)) { at = &f; break; }
        put_body("COMM", at, texts_.comment_body(at ? language_of(*at) : "XXX", std::string(), *e.value, "Comment"));
    }

    // USLT: the frame the read map uses (without a description, else the first); a removal drops every USLT.
    void lyrics(const FieldEdit& e) {
        const auto named = [this](const Frame& f) { return f.id == "USLT" && !unseen(f); };
        tell_unseen("USLT");
        if (!e.value) {
            frames_.erase(std::remove_if(frames_.begin(), frames_.end(), named), frames_.end());
            return;
        }
        Frame* at = nullptr;
        for (Frame& f : frames_)
            if (named(f) && description_of(f).empty()) { at = &f; break; }
        if (!at)
            for (Frame& f : frames_)
                if (named(f)) { at = &f; break; }
        put_body("USLT", at, texts_.comment_body(at ? language_of(*at) : "XXX", at ? description_of(*at) : std::string(), *e.value, "Lyrics"));
    }
};

bool is_id3v2_type(TagType t) { return t == TagType::Id3v2_2 || t == TagType::Id3v2_3 || t == TagType::Id3v2_4; }

// The version of the frames: that of the existing tag (3 or 4), else the configured one.
uint8_t version_of(const TagInstance* primary, const Id3v2WriteOptions& options) {
    return primary && (primary->version_major == 3 || primary->version_major == 4) ? static_cast<uint8_t>(primary->version_major) : options.version;
}

// The refusals of a field and its value that do not depend on the encoding.
void check_field_value(Field field, const std::string* value, uint8_t version) {
    if (field == Field::None) throw Failure(AG4_INVALID_ARGUMENT, "Field::None cannot be edited");
    if (id3v2_frame_ids(field, version).empty())
        throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(field) + " cannot be written to an ID3v2 tag");
    if (value && field == Field::Rating) (void)id3v2_rating(*value);
    if (value && (field == Field::TrackTotal || field == Field::DiscTotal) && value->find('/') != std::string::npos)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " must not contain a slash");
    if (value && (field == Field::Track || field == Field::Disc) && std::count(value->begin(), value->end(), '/') > 1)
        throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(field) + " has more than one slash");
}

}  // namespace

Id3v2IdentityRule id3v2_identity_rule(const std::string& key, uint8_t version) {
    const auto in = [&](std::initializer_list<const char*> list) { return std::any_of(list.begin(), list.end(), [&](const char* k) { return key == k; }); };
    if (in({"COMM", "USLT", "SYLT", "WXXX", "AENC", "UFID", "POPM", "GEOB", "CHAP", "CTOC", "TXXX", "APIC"})) return Id3v2IdentityRule::Head;
    if (key[0] == 'T' || in({"GRP1", "MVNM", "MVIN"})) return Id3v2IdentityRule::Key;   // ID3v2.3.0 4.2, ID3v2.4.0 4.2: "There may only be one text information frame of its kind"
    if (in({"ENCR", "GRID"})) return Id3v2IdentityRule::OwnerAndSymbol;
    if (in({"WOAR", "WCOM"})) return Id3v2IdentityRule::Url;
    if (in({"MCDI", "ETCO", "MLLT", "SYTC", "RVRB", "PCNT", "RBUF", "POSS", "OWNE", "WCOP", "WOAF", "WOAS", "WORS", "WPAY", "WPUB"})) return Id3v2IdentityRule::Key;
    if (version == 4) {
        if (in({"RVA2", "EQU2", "USER"})) return Id3v2IdentityRule::Head;
        if (in({"SEEK", "ASPI"})) return Id3v2IdentityRule::Key;
    } else {   // ID3v2.3.0 frames 4.4, 4.12, 4.13, 4.23: "There may only be one" IPLS, RVAD, EQUA and USER
        if (in({"IPLS", "RVAD", "EQUA", "USER"})) return Id3v2IdentityRule::Key;
    }
    return Id3v2IdentityRule::Content;
}

std::optional<std::string> id3v2_written_key(const std::string& key, unsigned tag_major, uint8_t target) {
    std::optional<std::string> id = key;
    if (key.size() == 3) id = v22_to_v23(key);
    if (id && target == 4 && tag_major != 4) id = v23_to_v24(*id);   // as Reader::frame_of
    return id;
}

bool id3v2_same_identity(const Item& item, const std::string& key, const std::string& description, const std::string& language, const std::string& url, unsigned tag_major, uint8_t target) {
    return id3v2_written_key(item.key, tag_major, target) == key && item_matches(item, key, description, language, url);
}

std::array<std::byte, 4> id3v2_synchsafe(uint64_t value) {
    if (value > kMaxSynchsafe) throw Failure(AG4_LIMIT_EXCEEDED, "an ID3v2 size of " + std::to_string(value) + " bytes does not fit the 28 bits of a synchsafe integer");
    return {by(value >> 21 & 0x7F), by(value >> 14 & 0x7F), by(value >> 7 & 0x7F), by(value & 0x7F)};
}

void id3v2_check_frames_total(uint64_t total) {
    if (total > kMaxSynchsafe) throw Failure(AG4_LIMIT_EXCEEDED, "the frames of the ID3v2 tag exceed the 2^28 - 1 bytes of its size field");
}

uint64_t id3v2_min_size(const Id3v2Built& built) noexcept { return kHeader + built.frames.size(); }

std::vector<std::byte> finish_id3v2_tag(const Id3v2Built& built, uint64_t total_size) {
    if (total_size < id3v2_min_size(built))
        throw Failure(AG4_INTERNAL, "the ID3v2 tag of " + std::to_string(total_size) + " bytes cannot hold its " + std::to_string(built.frames.size()) + " bytes of frames");
    const std::array<std::byte, 4> size = id3v2_synchsafe(total_size - kHeader);   // before anything is allocated
    Bytes tag(kHeader, std::byte{0});   // the revision and the flags (no unsynchronisation, no extended header, no footer) stay 0
    tag.reserve(static_cast<size_t>(total_size));
    tag[0] = std::byte{'I'};
    tag[1] = std::byte{'D'};
    tag[2] = std::byte{'3'};
    tag[3] = by(built.version);
    std::copy(size.begin(), size.end(), tag.begin() + 6);
    put(tag, built.frames);
    tag.resize(static_cast<size_t>(total_size), std::byte{0});
    return tag;
}

std::vector<std::byte> finish_appended_id3v2_tag(const Id3v2Built& built) {
    if (built.version != 4) throw Failure(AG4_INTERNAL, "only an ID3v2.4 tag has a footer");
    Bytes tag = finish_id3v2_tag(built, id3v2_min_size(built));
    tag[5] = std::byte{0x10};
    Bytes footer(tag.begin(), tag.begin() + kHeader);
    footer[0] = std::byte{'3'};
    footer[1] = std::byte{'D'};
    footer[2] = std::byte{'I'};
    put(tag, footer);
    return tag;
}

// A tag that is damaged only because the frames end at bytes that are no frame header (old tools wrote filler text such as "MP3ext V3.3.19(unicode) "
// where the padding belongs) is rewritten: the frames before the damage were read, and the rest is dropped.  It is refused if anything that looks like a
// frame lies in the rest - the damage may hide frames, and dropping them would lose data.
static bool filler_after_the_frames(const ByteSource& src, const TagInstance& tag, std::vector<std::string>& warnings) {
    if (!tag.invalid_tail) return false;
    uint64_t tag_end = 0;
    if (!checked_add(tag.range.offset, tag.range.length, tag_end) || *tag.invalid_tail < tag.range.offset || *tag.invalid_tail > tag_end || tag_end > src.size())
        return false;
    const uint64_t length = tag_end - *tag.invalid_tail;
    if (length > (uint64_t{16} << 20)) return false;
    const Chunk rest = read_chunk(src, *tag.invalid_tail, static_cast<size_t>(length));
    if (rest.data.size() != length) return false;
    const size_t major = tag.version_major;
    const size_t id_length = major == 2 ? 3 : 4;
    const size_t header = major == 2 ? 6 : kHeader;
    const auto id_char = [](std::byte b) { return (b >= std::byte{'A'} && b <= std::byte{'Z'}) || (b >= std::byte{'0'} && b <= std::byte{'9'}); };
    for (size_t i = 0; i + header <= rest.data.size(); ++i) {
        bool id = true;
        for (size_t k = 0; k < id_length && id; ++k) id = id_char(rest.data[i + k]);
        if (!id) continue;
        uint64_t size = 0;
        if (major == 2) size = (uint64_t{u8(rest.data[i + 3])} << 16) | (uint64_t{u8(rest.data[i + 4])} << 8) | u8(rest.data[i + 5]);
        else size = (uint64_t{u8(rest.data[i + 4])} << 24) | (uint64_t{u8(rest.data[i + 5])} << 16) | (uint64_t{u8(rest.data[i + 6])} << 8) | u8(rest.data[i + 7]);
        if (major == 4) {   // a synchsafe size, or the plain number old iTunes wrote
            const bool safe = ((u8(rest.data[i + 4]) | u8(rest.data[i + 5]) | u8(rest.data[i + 6]) | u8(rest.data[i + 7])) & 0x80) == 0;
            if (safe) size = (uint64_t{u8(rest.data[i + 4])} << 21) | (uint64_t{u8(rest.data[i + 5])} << 14) | (uint64_t{u8(rest.data[i + 6])} << 7) | u8(rest.data[i + 7]);
        }
        if (size > rest.data.size() - i - header) continue;
        if (major == 3 && ((u8(rest.data[i + 8]) | u8(rest.data[i + 9])) & 0x1F) != 0) continue;   // flag bits that are not defined in v2.3
        if (major == 4 && ((u8(rest.data[i + 8]) & 0x8F) != 0 || (u8(rest.data[i + 9]) & 0xB0) != 0)) continue;   // and in v2.4
        return false;
    }
    warnings.push_back("ID3v2 tag: " + std::to_string(length) + " bytes behind the last frame (from offset " + std::to_string(*tag.invalid_tail) +
                       ") are no frame and were dropped; the " + std::to_string(tag.items.size()) + " frames before them are kept");
    return true;
}

// The refusals of the options and of the old tag (nullptr: a new tag); sets built.version and gives the flags of the tag header.
static uint8_t check_old_tag(const TagInstance* primary, const ByteSource& src, const Id3v2WriteOptions& options, Id3v2Built& built) {
    if (options.version != 3 && options.version != 4) throw Failure(AG4_INVALID_ARGUMENT, "the ID3v2 version to write is 3 or 4");
    if (primary && !is_id3v2_type(primary->type) && primary->type != TagType::Id3v2InContainer)
        throw Failure(AG4_INTERNAL, "the tag to rewrite is no ID3v2 tag");

    uint8_t header_flags = 0;
    if (primary) {
        if (primary->damaged && !filler_after_the_frames(src, *primary, built.warnings))
            throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag is damaged: it is not rewritten", static_cast<int64_t>(primary->range.offset));
        const Chunk head = read_chunk(src, primary->range.offset, kHeader);
        if (head.data.size() < kHeader || head.data[0] != std::byte{'I'} || head.data[1] != std::byte{'D'} || head.data[2] != std::byte{'3'} ||
            u8(head.data[3]) != primary->version_major)
            throw Failure(AG4_UNSUPPORTED, "the ID3v2 tag cannot be read again", static_cast<int64_t>(primary->range.offset));
        header_flags = static_cast<uint8_t>(head.data[5]);
        if (primary->version_major == 2 && (header_flags & 0x40))
            throw Failure(AG4_UNSUPPORTED, "the ID3v2.2 tag has the compression flag: it is not rewritten", static_cast<int64_t>(primary->range.offset));
    }
    built.version = version_of(primary, options);
    return header_flags;
}

// The frames of the old tag in the version of `built`, none for a new tag.
static std::vector<Frame> read_frames(const TagInstance* primary, const ByteSource& src, uint8_t header_flags, Id3v2Built& built, DroppedFrames* dropped = nullptr) {
    if (!primary) return {};
    return Reader(src, *primary, header_flags, built.version, built.warnings, dropped).frames();
}

// The bytes of the frames.
static void put_frames(Id3v2Built& built, const std::vector<Frame>& frames) {
    uint64_t total = 0;
    for (const Frame& f : frames) {
        const Bytes b = frame_bytes(f, built.version);
        if (!checked_add(total, uint64_t{b.size()}, total)) total = UINT64_MAX;
        id3v2_check_frames_total(total);
        put(built.frames, b);
    }
}

bool id3v2_takes_value(Field field, const std::string& value, const TagInstance* primary, const Id3v2WriteOptions& options) {
    const uint8_t version = version_of(primary, options);
    try {
        check_field_value(field, &value, version);
        std::vector<std::string> warnings;   // of the encoding only: the build gives them again
        Texts(version, options.encoding, warnings).encode(value, field_name(field));
    } catch (const Failure&) {
        return false;
    }
    return true;
}

Id3v2Built build_id3v2_frames(const FileModel& model, const ByteSource& src, const EditSet& edits, const Id3v2WriteOptions& options) {
    const TagInstance* primary = nullptr;
    for (const TagInstance& t : model.tags)
        if (is_id3v2_type(t.type) && t.position == TagPosition::Start) {
            primary = &t;
            break;
        }
    return build_id3v2_frames(primary, src, edits, options);
}

Id3v2Built build_id3v2_frames(const TagInstance* primary, const ByteSource& src, const EditSet& edits, const Id3v2WriteOptions& options) {
    Id3v2Built built;
    const uint8_t header_flags = check_old_tag(primary, src, options, built);

    // the fields first: nothing is built for an edit that cannot be written
    for (const FieldEdit& e : edits.edits()) check_field_value(e.field, e.value ? &*e.value : nullptr, built.version);

    Texts texts(built.version, options.encoding, built.warnings);
    std::vector<Frame> frames = read_frames(primary, src, header_flags, built);
    Editor(frames, built.version, texts, built.warnings, edits, options.strict).run();

    put_frames(built, frames);
    return built;
}

Id3v2Built build_id3v2_changes(const TagInstance* tag, const ByteSource& src, const std::vector<TagChange>& changes, const Id3v2WriteOptions& options) {
    Id3v2Built built;
    const uint8_t header_flags = check_old_tag(tag, src, options, built);
    DroppedFrames dropped;
    std::vector<Frame> frames = read_frames(tag, src, header_flags, built, &dropped);
    const size_t told_by_reading = built.warnings.size();   // what writing the tag again would change: true only if it is written again
    struct AsRead {
        std::string id;
        uint16_t flags;
        Bytes body;
    };
    std::vector<AsRead> as_read;
    if (tag) {
        as_read.reserve(frames.size());
        for (const Frame& f : frames) as_read.push_back({f.id, f.flags, f.body});
    }
    Texts texts(built.version, options.encoding, built.warnings);
    size_t i = 0;
    while (i < changes.size()) {
        // step 6 (P2): a batch of the resolver is written with the field path's rules, whatever the options say: non-strict (Date wins inside the batch, TYER
        // cut with a warning, the frame of the other date version dropped, an undecodable COMM or USLT taken).  It is never merged with a run of field edits
        // per tag; every pass of this loop takes at least one change.
        if (const ResolvedBatch* r = std::get_if<ResolvedBatch>(&changes[i])) {
            for (const FieldEdit& f : r->edits.edits()) check_field_value(f.field, f.value ? &*f.value : nullptr, built.version);
            // step 6c (F2, as build_taken_id3v2 of the field path): the batch writes `taken`, the edits and the values the resolver moved (E1, P1); a moved
            // value the tag cannot take is left out with a warning naming the field.  Where nothing moves, `taken` is the edits and this is the batch itself.
            EditSet kept;
            std::vector<std::string> left_out;
            for (const FieldEdit& e : r->taken.edits()) {
                if (!e.value)
                    kept.remove(e.field);
                else if (r->edits.find(e.field) || id3v2_takes_value(e.field, *e.value, tag, options))
                    kept.set(e.field, *e.value);
                else
                    left_out.push_back(std::string("the ID3v2 tag cannot hold the value of ") + field_name(e.field) + ": it is left out");
            }
            Editor(frames, built.version, texts, built.warnings, kept, false, &dropped).run();
            built.warnings.insert(built.warnings.end(), left_out.begin(), left_out.end());
            ++i;
            continue;
        }
        EditSet batch;
        for (; i < changes.size() && std::holds_alternative<FieldEdit>(changes[i]); ++i) {
            const FieldEdit& f = std::get<FieldEdit>(changes[i]);
            // rule 4 of the design: of Year and Date the later call decides; in one batch Date would win whatever the order
            if ((f.field == Field::Year && batch.find(Field::Date)) || (f.field == Field::Date && batch.find(Field::Year))) break;
            check_field_value(f.field, f.value ? &*f.value : nullptr, built.version);
            if (f.value) batch.set(f.field, *f.value);
            else batch.remove(f.field);
        }
        if (!batch.empty()) Editor(frames, built.version, texts, built.warnings, batch, options.strict, &dropped).run();
        if (i < changes.size() && std::holds_alternative<ItemChange>(changes[i])) {
            Editor(frames, built.version, texts, built.warnings, EditSet{}, options.strict, &dropped).apply(std::get<ItemChange>(changes[i]));   // the empty set lives to the end of this statement
            ++i;
        }
    }
    built.unchanged = tag && !dropped.named && std::equal(frames.begin(), frames.end(), as_read.begin(), as_read.end(), [](const Frame& f, const AsRead& r) { return f.id == r.id && f.flags == r.flags && f.body == r.body; });
    if (built.unchanged) {   // the planner copies the tag: nothing the writing would change happens, and no new text is written
        built.warnings.erase(built.warnings.begin(), built.warnings.begin() + static_cast<std::ptrdiff_t>(told_by_reading));
        if (const std::optional<std::string> w = texts.warning()) std::erase(built.warnings, *w);
    }
    // rule 7 of the design: what the format changes in a tag that is written again is told; a tag left without a frame is not written (the planner)
    if (tag && !built.unchanged && !frames.empty()) {
        if (tag->version_major == 2) built.warnings.push_back("the ID3v2.2 tag was converted to ID3v2." + std::to_string(built.version));
        if (header_flags & 0x80) built.warnings.push_back("the tag-wide unsynchronisation of the ID3v2 tag was undone");
        if (tag->version_major >= 3 && (header_flags & 0x40)) built.warnings.push_back("the extended header of the ID3v2 tag was dropped");
        if (tag->version_major == 4 && (header_flags & 0x10) && tag->position != TagPosition::End) built.warnings.push_back("the footer of the ID3v2 tag was dropped");
        if (tag->version_major >= 3) {   // a v2.2 ID padded with a zero byte ("TT2\\0", old iTunes) is written as its v2.3/v2.4 ID
            size_t renamed = 0;
            for (const Frame& f : frames) {
                std::byte fourth{};
                if (f.item && f.item->raw.length >= 4 && src.read_at(f.item->raw.offset + 3, std::span<std::byte>(&fourth, 1)) == 1 && fourth == std::byte{0}) ++renamed;
            }
            if (renamed > 0)
                built.warnings.push_back("the ID3v2 tag held " + std::to_string(renamed) + " frame(s) with a three-letter (ID3v2.2) ID padded with a zero byte: their IDs were renamed to the ID3v2." +
                                         std::to_string(built.version) + " IDs");
        }
    }
    put_frames(built, frames);
    return built;
}

bool id3v2_frame_in_version(std::string_view key, uint8_t version) {
    const auto holds = [&](const auto& list) { return std::find(std::begin(list), std::end(list), key) != std::end(list); };
    return version == 3 ? !holds(kOnlyV24) : !holds(kOnlyV23);
}

}  // namespace ag4
