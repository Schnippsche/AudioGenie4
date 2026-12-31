// SPDX-License-Identifier: LGPL-2.1-or-later
// The frames of ID3v2 decoded into items and pictures.  The cases are the reading parts of AG3's tests (AudioGenie3, tests/test_id3v2.cpp,
// test_id3v2_frames.cpp and test_id3v2_spec.cpp), with the values of those tests; the frames are built by hand from the ID3v2 specifications
// (id3.org: ID3v2.2, ID3v2.3.0, ID3v2.4.0 native frames, Chapter Frame Addendum 1.0).  The encoded texts that are not ASCII were produced by
// Python's codecs (latin-1, utf-16 with BOM, utf-16-be, utf-8); the zlib streams by Python's zlib or by hand from RFC 1950/1951.
#include "catch2/catch_amalgamated.hpp"

#include "abi/guard.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "support/id3v2_builder.hpp"
#include "tags/id3v2.hpp"
#include "tags/id3v2_frames.hpp"

#include <string>
#include <vector>

using namespace ag4;
using namespace id3v2_builder;

namespace {

template <size_t N>
Bytes raw(const char (&s)[N]) {
    Bytes r;
    for (size_t i = 0; i + 1 < N; ++i) r.push_back(static_cast<std::byte>(static_cast<unsigned char>(s[i])));
    return r;
}

template <size_t N>
std::string str(const char (&s)[N]) { return std::string(s, N - 1); }

// "Grüße äöü éè Test" (AG3's kLatin1) and "Grüße € 日本語 Ж" (kUnicode), encoded by Python.
constexpr char kLatin1Utf8[] = "\x47\x72\xC3\xBC\xC3\x9F\x65\x20\xC3\xA4\xC3\xB6\xC3\xBC\x20\xC3\xA9\xC3\xA8\x20\x54\x65\x73\x74";
constexpr char kLatin1Iso[] = "\x47\x72\xFC\xDF\x65\x20\xE4\xF6\xFC\x20\xE9\xE8\x20\x54\x65\x73\x74";
constexpr char kUnicodeUtf8[] = "\x47\x72\xC3\xBC\xC3\x9F\x65\x20\xE2\x82\xAC\x20\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\x20\xD0\x96";
constexpr char kUnicodeUtf16[] = "\xFF\xFE\x47\x00\x72\x00\xFC\x00\xDF\x00\x65\x00\x20\x00\xAC\x20\x20\x00\xE5\x65\x2C\x67\x9E\x8A\x20\x00\x16\x04";
constexpr char kUnicodeUtf16Be[] = "\x00\x47\x00\x72\x00\xFC\x00\xDF\x00\x65\x00\x20\x20\xAC\x00\x20\x65\xE5\x67\x2C\x8A\x9E\x00\x20\x04\x16";
// "Zeile 1\r\nZeile 2 äö" and "Zeile 1\r\nZeile 2 € 日" (AG3's lyrics)
constexpr char kLyricsLatin1Utf8[] = "\x5A\x65\x69\x6C\x65\x20\x31\x0D\x0A\x5A\x65\x69\x6C\x65\x20\x32\x20\xC3\xA4\xC3\xB6";
constexpr char kLyricsLatin1Iso[] = "\x5A\x65\x69\x6C\x65\x20\x31\x0D\x0A\x5A\x65\x69\x6C\x65\x20\x32\x20\xE4\xF6";
constexpr char kLyricsUnicodeUtf8[] = "\x5A\x65\x69\x6C\x65\x20\x31\x0D\x0A\x5A\x65\x69\x6C\x65\x20\x32\x20\xE2\x82\xAC\x20\xE6\x97\xA5";
constexpr char kLyricsUnicodeUtf16[] = "\xFF\xFE\x5A\x00\x65\x00\x69\x00\x6C\x00\x65\x00\x20\x00\x31\x00\x0D\x00\x0A\x00\x5A\x00\x65\x00\x69\x00\x6C\x00"
                                       "\x65\x00\x20\x00\x32\x00\x20\x00\xAC\x20\x20\x00\xE5\x65";
constexpr char kLyricsUnicodeUtf16Be[] = "\x00\x5A\x00\x65\x00\x69\x00\x6C\x00\x65\x00\x20\x00\x31\x00\x0D\x00\x0A\x00\x5A\x00\x65\x00\x69\x00\x6C\x00"
                                         "\x65\x00\x20\x00\x32\x00\x20\x20\xAC\x00\x20\x65\xE5";

// A tag version and a text encoding as AG3's tests have them (kAllCfgs).
struct Cfg {
    int version;   // 2, 3, 4
    int encoding;  // the encoding byte
    const char* name;
};
const Cfg kAllCfgs[] = {{4, 0, "v2.4 ISO-8859-1"}, {4, 1, "v2.4 UTF-16"}, {4, 2, "v2.4 UTF-16BE"}, {4, 3, "v2.4 UTF-8"},
                        {3, 0, "v2.3 ISO-8859-1"}, {3, 1, "v2.3 UTF-16"}, {2, 0, "v2.2 ISO-8859-1"}, {2, 1, "v2.2 UTF-16"}};

// ASCII text in an encoding of ID3v2 (the bytes follow from the definitions of the encodings).
Bytes ascii(const std::string& s, int encoding) {
    Bytes r;
    if (encoding == 1) put(r, b({0xFF, 0xFE}));
    for (char c : s) {
        if (encoding == 2) r.push_back(std::byte{0});
        r.push_back(static_cast<std::byte>(c));
        if (encoding == 1) r.push_back(std::byte{0});
    }
    return r;
}

Bytes terminator(int encoding) { return encoding == 1 || encoding == 2 ? b({0, 0}) : b({0}); }

// The test texts in an encoding: the Latin-1 text for ISO-8859-1, the Unicode text otherwise.
Bytes encoded_text(int encoding) {
    switch (encoding) {
        case 0: return raw(kLatin1Iso);
        case 1: return raw(kUnicodeUtf16);
        case 2: return raw(kUnicodeUtf16Be);
        default: return raw(kUnicodeUtf8);
    }
}
std::string expected_text(int encoding) { return encoding == 0 ? str(kLatin1Utf8) : str(kUnicodeUtf8); }

// The frame of a version; v2.2 takes the 3-character ID.
Bytes vframe(int version, const std::string& id4, const std::string& id3, const Bytes& data, uint16_t flags = 0) {
    return version == 2 ? frame22(id3, data) : frame(id4, data, flags, version);
}

struct Read {
    Bytes file;
    Id3v2Read r;
    Diagnostics diag;
};

Read read(const Bytes& tag, TextFallback fallback = TextFallback::Windows1252, const Limits& limits = Limits::defaults()) {
    Read out;
    out.file = tag;
    MemorySource src(out.file);
    Budget budget(limits);
    out.r = read_id3v2(src, 0, out.file.size(), fallback, limits, budget, out.diag);
    return out;
}

std::vector<const Item*> items(const Read& x, const std::string& key) {
    std::vector<const Item*> r;
    for (const Item& i : x.r.tag.items)
        if (i.key == key) r.push_back(&i);
    return r;
}

// A copy (a reference into x would be right, but gcc's -Wdangling-reference cannot tell that from the temporary key).
Item one(const Read& x, const std::string& key) {
    const auto all = items(x, key);
    REQUIRE(all.size() == 1);
    return *all.front();
}

Bytes bytes_at(const Bytes& file, const ByteRange& r) {
    REQUIRE(r.end() <= file.size());
    return Bytes(file.begin() + static_cast<std::ptrdiff_t>(r.offset), file.begin() + static_cast<std::ptrdiff_t>(r.end()));
}

Bytes blob(size_t n, int seed = 1) {
    Bytes r;
    for (size_t i = 0; i < n; ++i) r.push_back(static_cast<std::byte>((i * 7 + static_cast<size_t>(seed)) & 0xFF));
    return r;
}

// Every item inside the tag, every picture inside its item (model/tags.hpp).
bool consistent(const Read& x) {
    FileModel m;
    m.tags.push_back(x.r.tag);
    m.pictures = x.r.pictures;
    assign_ids(m);
    return tags_consistent(m, x.file.size());
}

ag4_status failure_of(const Bytes& tag, const Limits& limits) {
    try {
        (void)read(tag, TextFallback::Windows1252, limits);
    } catch (const Failure& f) {
        return f.status();
    }
    return AG4_OK;
}

// zlib.compress(b"\x00Hello World", 9) (AG3's test: encoding byte 0, then the text; Adler-32 0x180C041D).
const Bytes kCompressedHelloWorld = b({0x78, 0xda, 0x63, 0xf0, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0x08, 0xcf, 0x2f, 0xca, 0x49, 0x01, 0x00, 0x18, 0x0c,
                                       0x04, 0x1d});


// The unsynchronisation of the ID3v2 standard (a zero behind every FF that is followed by a zero or a byte >= E0), as AG3's test has it.
Bytes unsync(const Bytes& in) {
    Bytes out;
    for (size_t i = 0; i < in.size(); ++i) {
        out.push_back(in[i]);
        if (in[i] == std::byte{0xFF} && (i + 1 == in.size() || in[i + 1] == std::byte{0} || static_cast<unsigned>(in[i + 1]) >= 0xE0))
            out.push_back(std::byte{0});
    }
    return out;
}

Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes r;
    for (const Bytes& p : parts) put(r, p);
    return r;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------- text, URL, comment

TEST_CASE("ID3v2 frames: text frames in every version and encoding") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int e = cfg.encoding;
            const Bytes enc = b({e});
            Bytes body = vframe(cfg.version, "TIT2", "TT2", cat({enc, encoded_text(e)}));
            put(body, vframe(cfg.version, "TPE1", "TP1", cat({enc, ascii("Interpret", e)})));
            put(body, vframe(cfg.version, "TRCK", "TRK", cat({enc, ascii("3/12", e)})));
            put(body, vframe(cfg.version, "TCOM", "TCM", cat({enc, ascii("Komponist", e)})));
            const Read x = read(tag_bytes(cfg.version, 0, body, 50));
            const std::string p = cfg.version == 2 ? "" : "x";
            const Item title = one(x, cfg.version == 2 ? "TT2" : "TIT2");
            CHECK(title.kind == ItemKind::Text);
            CHECK(title.texts == std::vector<std::string>{expected_text(e)});
            CHECK(title.encoding == (e == 0 ? Encoding::Fallback : e == 1 ? Encoding::Utf16Bom : e == 2 ? Encoding::Utf16Be : Encoding::Utf8));
            CHECK(one(x, cfg.version == 2 ? "TP1" : "TPE1").texts == std::vector<std::string>{"Interpret"});
            CHECK(one(x, cfg.version == 2 ? "TRK" : "TRCK").texts == std::vector<std::string>{"3/12"});
            CHECK(one(x, cfg.version == 2 ? "TCM" : "TCOM").texts == std::vector<std::string>{"Komponist"});
            CHECK(title.raw.offset == 10);
            CHECK(consistent(x));
            CHECK(x.diag.entries().empty());
        }
    }
}

TEST_CASE("ID3v2 frames: TYER, TDRC and TCON are text frames") {
    const Read v23 = read(tag_bytes(3, 0, cat({frame("TYER", cat({b({0}), text("1999")}), 0, 3), frame("TCON", cat({b({0}), text("Rock")}), 0, 3)})));
    CHECK(one(v23, "TYER").texts == std::vector<std::string>{"1999"});
    CHECK(one(v23, "TCON").texts == std::vector<std::string>{"Rock"});
    const Read v24 = read(tag_bytes(4, 0, frame("TDRC", cat({b({3}), text("2024-05-01")}))));
    CHECK(one(v24, "TDRC").texts == std::vector<std::string>{"2024-05-01"});
}

TEST_CASE("ID3v2 frames: a long text and special characters") {
    std::string long_utf8(3000, 'x');
    long_utf8 += "\xC3\xA4\xE2\x82\xAC";   // ä €
    Bytes long_utf16 = ascii(std::string(3000, 'x'), 1);
    put(long_utf16, b({0xE4, 0x00, 0xAC, 0x20}));
    const std::string special = "mit /Schraegstrich\\ und \"Anfuehrung\" & <tag>";
    const Read v24 = read(tag_bytes(4, 0, cat({frame("TIT2", cat({b({3}), text(long_utf8)})), frame("TALB", cat({b({3}), text(special)}))})));
    CHECK(one(v24, "TIT2").texts == std::vector<std::string>{long_utf8});
    CHECK(one(v24, "TALB").texts == std::vector<std::string>{special});
    const Read v23 = read(tag_bytes(3, 0, frame("TIT2", cat({b({1}), long_utf16}), 0, 3)));
    CHECK(one(v23, "TIT2").texts == std::vector<std::string>{long_utf8});
}

TEST_CASE("ID3v2 frames: several strings, UTF-16BE and the end of a text") {
    CHECK(one(read(tag_bytes(4, 0, frame("TPE1", b({0x03, 'A', 0x00, 'B'})))), "TPE1").texts == std::vector<std::string>{"A", "B"});
    CHECK(one(read(tag_bytes(4, 0, frame("TPE1", b({0x03, 'A', 0x00})))), "TPE1").texts == std::vector<std::string>{"A"});
    CHECK(one(read(tag_bytes(4, 0, frame("TIT2", b({0x02, 0x00, 0x41, 0x00, 0x42})))), "TIT2").texts == std::vector<std::string>{"AB"});
    // an empty text frame has no value
    const Read empty = read(tag_bytes(4, 0, frame("TIT2", {})));
    CHECK(one(empty, "TIT2").kind == ItemKind::Text);
    CHECK(one(empty, "TIT2").texts.empty());
}

TEST_CASE("ID3v2 frames: encoding $00 follows the TextFallback, an undefined encoding is opaque") {
    const Bytes tag = tag_bytes(4, 0, frame("TIT2", b({0x00, 0x80, 'x'})));
    CHECK(one(read(tag, TextFallback::Windows1252), "TIT2").texts == std::vector<std::string>{"\xE2\x82\xAC" "x"});   // U+20AC
    CHECK(one(read(tag, TextFallback::Latin1), "TIT2").texts == std::vector<std::string>{"\xC2\x80" "x"});            // U+0080
    const Read strict = read(tag, TextFallback::Utf8Strict);
    CHECK(one(strict, "TIT2").kind == ItemKind::Opaque);
    CHECK_FALSE(strict.diag.entries().empty());
    const Read undefined = read(tag_bytes(4, 0, frame("TIT2", b({0x04, 'x'}))));
    CHECK(one(undefined, "TIT2").kind == ItemKind::Opaque);
    CHECK(one(undefined, "TIT2").payload->length == 2);
    CHECK_FALSE(undefined.diag.entries().empty());
    // invalid UTF-8 in a frame that declares UTF-8: U+FFFD and a diagnostic
    const Read replaced = read(tag_bytes(4, 0, frame("TIT2", b({0x03, 'a', 0xFF}))));
    CHECK(one(replaced, "TIT2").texts == std::vector<std::string>{"a\xEF\xBF\xBD"});
    CHECK(replaced.diag.entries().size() == 1);
}

TEST_CASE("ID3v2 frames: a text frame larger than 64 KiB is read completely") {
    const std::string lyrics(70000, 'l');
    const Read x = read(tag_bytes(3, 0, cat({frame("USLT", cat({b({0}), text("eng"), b({0}), text(lyrics)}), 0, 3), frame("TIT2", cat({b({0}), text(std::string(70000, 't'))}), 0, 3)})));
    CHECK(one(x, "USLT").texts == std::vector<std::string>{lyrics});
    CHECK(one(x, "TIT2").texts == std::vector<std::string>{std::string(70000, 't')});
}

TEST_CASE("ID3v2 frames: an unknown text frame is text, an unknown frame is opaque") {
    Bytes etco = b({0x02, 0x01, 0x00, 0x00, 0x10, 0x00});
    const Read x = read(tag_bytes(4, 0, cat({frame("TXYZ", b({0x03, 'a', 'b'})), frame("ETCO", etco), frame("ZZZZ", b({1, 2, 3}))}), 100));
    CHECK(one(x, "TXYZ").texts == std::vector<std::string>{"ab"});
    const Item e = one(x, "ETCO");
    CHECK(e.kind == ItemKind::Opaque);
    CHECK(bytes_at(x.file, *e.payload) == etco);
    CHECK(e.value_size == etco.size());
    CHECK(one(x, "ZZZZ").kind == ItemKind::Opaque);
    CHECK(consistent(x));
}

TEST_CASE("ID3v2 frames: URL frames and user-defined URLs") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int e = cfg.encoding;
            Bytes body = vframe(cfg.version, "WOAR", "WAR", text("http://www.example.com/kuenstler"));
            put(body, vframe(cfg.version, "WXXX", "WXX", cat({b({e}), ascii("Beschreibung", e), terminator(e), text("http://www.example.com/x?a=1&b=2")})));
            put(body, vframe(cfg.version, "WXXX", "WXX", cat({b({e}), ascii("Zweite", e), terminator(e), text("http://www.example.com/zwei"), b({0})})));
            const Read x = read(tag_bytes(cfg.version, 0, body));
            const Item woar = one(x, cfg.version == 2 ? "WAR" : "WOAR");
            CHECK(woar.kind == ItemKind::Url);
            CHECK(woar.texts == std::vector<std::string>{"http://www.example.com/kuenstler"});
            const auto wxxx = items(x, cfg.version == 2 ? "WXX" : "WXXX");
            REQUIRE(wxxx.size() == 2);
            CHECK(wxxx[0]->kind == ItemKind::Url);
            CHECK(wxxx[0]->description == "Beschreibung");
            CHECK(wxxx[0]->texts == std::vector<std::string>{"http://www.example.com/x?a=1&b=2"});
            CHECK(wxxx[1]->description == "Zweite");
            CHECK(wxxx[1]->texts == std::vector<std::string>{"http://www.example.com/zwei"});
        }
    }
}

TEST_CASE("ID3v2 frames: comments with language and description") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int e = cfg.encoding;
            Bytes body = vframe(cfg.version, "COMM", "COM", cat({b({e}), text("eng"), terminator(e), encoded_text(e)}));
            put(body, vframe(cfg.version, "COMM", "COM", cat({b({e}), text("deu"), ascii("Anmerkung", e), terminator(e), ascii("zweiter Kommentar", e)})));
            const Read x = read(tag_bytes(cfg.version, 0, body));
            const auto comm = items(x, cfg.version == 2 ? "COM" : "COMM");
            REQUIRE(comm.size() == 2);
            CHECK(comm[0]->kind == ItemKind::Comment);
            CHECK(comm[0]->language == "eng");
            CHECK(comm[0]->description.empty());
            CHECK(comm[0]->texts == std::vector<std::string>{expected_text(e)});
            CHECK(comm[1]->language == "deu");
            CHECK(comm[1]->description == "Anmerkung");
            CHECK(comm[1]->texts == std::vector<std::string>{"zweiter Kommentar"});
        }
    }
}

TEST_CASE("ID3v2 frames: unsynchronised lyrics") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int e = cfg.encoding;
            const Bytes lyrics = e == 0 ? raw(kLyricsLatin1Iso) : e == 1 ? raw(kLyricsUnicodeUtf16) : e == 2 ? raw(kLyricsUnicodeUtf16Be) : raw(kLyricsUnicodeUtf8);
            const Read x = read(tag_bytes(cfg.version, 0, vframe(cfg.version, "USLT", "ULT", cat({b({e}), text("deu"), ascii("Liedtext", e), terminator(e), lyrics}))));
            const Item uslt = one(x, cfg.version == 2 ? "ULT" : "USLT");
            CHECK(uslt.kind == ItemKind::Lyrics);
            CHECK(uslt.language == "deu");
            CHECK(uslt.description == "Liedtext");
            CHECK(uslt.texts == std::vector<std::string>{e == 0 ? str(kLyricsLatin1Utf8) : str(kLyricsUnicodeUtf8)});
        }
    }
}

TEST_CASE("ID3v2 frames: the text of USLT and USER ends at its terminator") {
    // the corpus has USLT frames with other bytes behind the terminator of the lyrics
    const Read x = read(tag_bytes(3, 0, cat({frame("USLT", cat({b({0}), text("eng"), b({0}), text("[3 LINES]"), b({0, 0, 2, 0xD7, '{', 'a', 0, '@'})}), 0, 3),
                                             frame("USER", cat({b({0}), text("eng"), text("Terms"), b({0, 'x', 'y'})}), 0, 3)})));
    CHECK(one(x, "USLT").texts == std::vector<std::string>{"[3 LINES]"});
    CHECK(one(x, "USER").texts == std::vector<std::string>{"Terms"});
    CHECK(one(read(tag_bytes(3, 0, frame("USLT", cat({b({0}), text("eng"), b({0, 0})}), 0, 3))), "USLT").texts.empty());
}

TEST_CASE("ID3v2 frames: user-defined text") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int e = cfg.encoding;
            Bytes body = vframe(cfg.version, "TXXX", "TXX", cat({b({e}), ascii("MOOD", e), terminator(e), encoded_text(e)}));
            put(body, vframe(cfg.version, "TXXX", "TXX", cat({b({e}), ascii("ORIGIN", e), terminator(e), ascii("anderes Feld", e)})));
            const Read x = read(tag_bytes(cfg.version, 0, body));
            const auto txxx = items(x, cfg.version == 2 ? "TXX" : "TXXX");
            REQUIRE(txxx.size() == 2);
            CHECK(txxx[0]->kind == ItemKind::Text);
            CHECK(txxx[0]->description == "MOOD");
            CHECK(txxx[0]->texts == std::vector<std::string>{expected_text(e)});
            CHECK(txxx[1]->description == "ORIGIN");
            CHECK(txxx[1]->texts == std::vector<std::string>{"anderes Feld"});
        }
    }
}

TEST_CASE("ID3v2 frames: terms of use") {
    for (int version : {3, 4}) {
        const Read x = read(tag_bytes(version, 0, frame("USER", cat({b({0}), text("eng"), text("Nur fuer den privaten Gebrauch")}), 0, version)));
        const Item user = one(x, "USER");
        CHECK(user.kind == ItemKind::Text);
        CHECK(user.language == "eng");
        CHECK(user.texts == std::vector<std::string>{"Nur fuer den privaten Gebrauch"});
    }
}

TEST_CASE("ID3v2 frames: the language is three bytes of ISO-8859-1") {
    // AG3 read it with the system code page; the standard says ISO-8859-1 (0xE9 is U+00E9)
    const Bytes lang = b({'d', 0xE9, 'u'});
    const Read x = read(tag_bytes(4, 0, cat({frame("COMM", cat({b({0}), lang, b({0}), text("c")})), frame("USLT", cat({b({0}), lang, b({0}), text("c")})),
                                             frame("USER", cat({b({0}), lang, text("u")}))})));
    CHECK(one(x, "COMM").language == "d\xC3\xA9u");
    CHECK(one(x, "USLT").language == "d\xC3\xA9u");
    CHECK(one(x, "USER").language == "d\xC3\xA9u");
    // a comment shorter than the encoding and the language
    const Read cut = read(tag_bytes(4, 0, frame("COMM", b({0, 'e', 'n'}))));
    CHECK(one(cut, "COMM").kind == ItemKind::Opaque);
}

// ---------------------------------------------------------------------------------------------------------------- counters and binary

TEST_CASE("ID3v2 frames: play counter and popularimeter") {
    for (const Cfg& cfg : kAllCfgs) {
        DYNAMIC_SECTION(cfg.name) {
            const int v = cfg.version;
            Bytes body = vframe(v, "PCNT", "CNT", be32(123456));
            put(body, vframe(v, "POPM", "POP", cat({text("user@example.com"), b({0, 200}), be32(42)})));
            put(body, vframe(v, "POPM", "POP", cat({text("other@example.com"), b({0, 5}), be32(70000)})));
            const Read x = read(tag_bytes(v, 0, body));
            const Item pcnt = one(x, v == 2 ? "CNT" : "PCNT");
            CHECK(pcnt.kind == ItemKind::Number);
            CHECK(pcnt.numbers == std::vector<uint64_t>{123456});
            CHECK(pcnt.texts == std::vector<std::string>{"123456"});
            const auto popm = items(x, v == 2 ? "POP" : "POPM");
            REQUIRE(popm.size() == 2);
            CHECK(popm[0]->description == "user@example.com");
            CHECK(popm[0]->numbers == std::vector<uint64_t>{200, 42});
            CHECK(popm[0]->texts == std::vector<std::string>{"200"});
            CHECK(popm[1]->description == "other@example.com");
            CHECK(popm[1]->numbers == std::vector<uint64_t>{5, 70000});
        }
    }
}

TEST_CASE("ID3v2 frames: counters of any length and optional fields") {
    CHECK(one(read(tag_bytes(4, 0, frame("PCNT", b({0, 0, 0, 0, 0, 7})))), "PCNT").numbers == std::vector<uint64_t>{7});
    CHECK(one(read(tag_bytes(4, 0, frame("POPM", cat({text("a@b.c"), b({0, 200})})))), "POPM").numbers == std::vector<uint64_t>{200, 0});
    CHECK(one(read(tag_bytes(4, 0, frame("POPM", cat({text("a@b.c"), b({0, 100, 0, 0, 0, 0, 9})})))), "POPM").numbers == std::vector<uint64_t>{100, 9});
    // a counter of eight bytes is read, more than 64 bits are not
    CHECK(one(read(tag_bytes(4, 0, frame("PCNT", b({0xFF, 0, 0, 0, 0, 0, 0, 1})))), "PCNT").numbers == std::vector<uint64_t>{0xFF00000000000001ull});
    CHECK(one(read(tag_bytes(4, 0, frame("PCNT", b({1, 0, 0, 0, 0, 0, 0, 0, 1})))), "PCNT").kind == ItemKind::Opaque);
    CHECK(one(read(tag_bytes(4, 0, frame("PCNT", b({0, 0, 0, 0, 0, 0, 0, 0, 1})))), "PCNT").numbers == std::vector<uint64_t>{1});
    CHECK(one(read(tag_bytes(4, 0, frame("PCNT", {}))), "PCNT").kind == ItemKind::Opaque);
    CHECK(one(read(tag_bytes(4, 0, frame("POPM", text("a@b.c")))), "POPM").kind == ItemKind::Opaque);       // no terminator
    CHECK(one(read(tag_bytes(4, 0, frame("POPM", cat({text("a@b.c"), b({0})})))), "POPM").kind == ItemKind::Opaque);   // no rating
}

TEST_CASE("ID3v2 frames: private frames, unique file identifiers and encapsulated objects") {
    for (int version : {3, 4}) {
        const Bytes d1 = blob(40), d2 = Bytes(5, std::byte{200}), ufid = blob(24, 3), object = blob(300, 5);
        Bytes body = frame("PRIV", cat({text("owner1@example.com"), b({0}), d1}), 0, version);
        put(body, frame("PRIV", cat({text("owner2@example.com"), b({0}), d2}), 0, version));
        put(body, frame("UFID", cat({text("http://musicbrainz.org"), b({0}), ufid}), 0, version));
        put(body, frame("GEOB", cat({b({1}), text("application/octet-stream"), b({0}), ascii("datei.bin", 1), b({0, 0}), ascii("Beschreibung", 1), b({0, 0}), object}),
                        0, version));
        const Read x = read(tag_bytes(version, 0, body));
        const auto priv = items(x, "PRIV");
        REQUIRE(priv.size() == 2);
        CHECK(priv[0]->kind == ItemKind::Binary);
        CHECK(priv[0]->description == "owner1@example.com");
        CHECK(bytes_at(x.file, *priv[0]->payload) == d1);
        CHECK(priv[0]->value_size == 40);
        CHECK(priv[1]->description == "owner2@example.com");
        CHECK(bytes_at(x.file, *priv[1]->payload) == d2);
        CHECK(one(x, "UFID").description == "http://musicbrainz.org");
        CHECK(bytes_at(x.file, *one(x, "UFID").payload) == ufid);
        const Item geob = one(x, "GEOB");
        CHECK(geob.kind == ItemKind::Binary);
        CHECK(geob.mime == "application/octet-stream");
        CHECK(geob.texts == std::vector<std::string>{"datei.bin"});
        CHECK(geob.description == "Beschreibung");
        CHECK(bytes_at(x.file, *geob.payload) == object);
        CHECK(consistent(x));
    }
}

// ---------------------------------------------------------------------------------------------------------------- pictures

TEST_CASE("ID3v2 frames: APIC and PIC become pictures") {
    const Bytes png = cat({b({0x89}), text("PNG"), blob(100)});
    const Read v24 = read(tag_bytes(4, 0, cat({frame("TIT2", b({3, 'x'})), frame("APIC", cat({b({3}), text("image/png"), b({0, 3}), text("Vorne"), b({0}), png}))})));
    REQUIRE(v24.r.pictures.size() == 1);
    const PictureInfo& p = v24.r.pictures[0];
    CHECK(p.type == PictureType::FrontCover);
    CHECK(p.mime == "image/png");
    CHECK(p.description == "Vorne");
    CHECK(bytes_at(v24.file, p.data) == png);
    CHECK(p.size == png.size());
    CHECK(p.item_index == 1);
    CHECK_FALSE(p.linked);
    const Item apic = one(v24, "APIC");
    CHECK(apic.kind == ItemKind::Picture);
    CHECK(apic.mime == "image/png");
    CHECK(apic.description == "Vorne");
    CHECK(consistent(v24));

    // v2.2: the image format of three letters; UTF-16 description
    const Bytes jpg = cat({b({0xFF, 0xD8, 0xFF}), blob(50)});
    const Read v22 = read(tag_bytes(2, 0, frame22("PIC", cat({b({1}), text("JPG"), b({4}), ascii("Hinten", 1), b({0, 0}), jpg}))));
    REQUIRE(v22.r.pictures.size() == 1);
    CHECK(v22.r.pictures[0].mime == "image/jpeg");
    CHECK(v22.r.pictures[0].type == PictureType::BackCover);
    CHECK(v22.r.pictures[0].description == "Hinten");
    CHECK(bytes_at(v22.file, v22.r.pictures[0].data) == jpg);
    // a picture type beyond the list is "other"
    const Read odd = read(tag_bytes(4, 0, frame("APIC", cat({b({0}), text("image/gif"), b({0, 77, 0}), blob(3)}))));
    CHECK(odd.r.pictures.at(0).type == PictureType::Other);
}

TEST_CASE("ID3v2 frames: a linked picture is reported, its target is not opened") {
    const Read x = read(tag_bytes(4, 0, frame("APIC", cat({b({0}), text("-->"), b({0, 3, 0}), text("C:\\bilder\\vorne.jpg")}))));
    REQUIRE(x.r.pictures.size() == 1);
    CHECK(x.r.pictures[0].linked);
    CHECK(x.r.pictures[0].data.length == 0);
    CHECK(one(x, "APIC").texts == std::vector<std::string>{"C:\\bilder\\vorne.jpg"});
    CHECK_FALSE(one(x, "APIC").payload.has_value());
    const Read v22 = read(tag_bytes(2, 0, frame22("PIC", cat({b({0}), text("-->"), b({3, 0}), text("http://example.com/a.jpg")}))));
    CHECK(v22.r.pictures.at(0).linked);
    CHECK(consistent(x));
}

TEST_CASE("ID3v2 frames: of a large picture only the head is read") {
    const Bytes image = blob(500 * 1024, 9);
    const Bytes tag = tag_bytes(3, 0, cat({frame("TIT2", b({0, 'x'}), 0, 3), frame("APIC", cat({b({0}), text("image/jpeg"), b({0, 3}), text("Gross"), b({0}), image}), 0, 3),
                                          frame("TPE1", b({0, 'y'}), 0, 3)}));
    Bytes file = tag;
    MemorySource mem(file);
    CountingSource counting(mem);
    Diagnostics diag;
    Budget budget(Limits::defaults());
    const Id3v2Read r = read_id3v2(counting, 0, file.size(), TextFallback::Windows1252, Limits::defaults(), budget, diag);
    REQUIRE(r.pictures.size() == 1);
    CHECK(r.pictures[0].description == "Gross");
    CHECK(r.pictures[0].size == image.size());
    CHECK(bytes_at(file, r.pictures[0].data) == image);
    CHECK(r.tag.items.at(2).texts == std::vector<std::string>{"y"});
    CHECK(counting.bytes() < 16 * 1024);

    // a description longer than the first head: the second head of 64 KiB holds it
    const std::string long_description(6000, 'd');
    const Read longer = read(tag_bytes(3, 0, frame("APIC", cat({b({0}), text("image/jpeg"), b({0, 3}), text(long_description), b({0}), image}), 0, 3)));
    CHECK(longer.r.pictures.at(0).description == long_description);
    CHECK(bytes_at(longer.file, longer.r.pictures[0].data) == image);
    // longer than 64 KiB: kept as it is
    const Read too_long = read(tag_bytes(3, 0, frame("APIC", cat({b({0}), text("image/jpeg"), b({0, 3}), text(std::string(70000, 'd')), b({0}), image}), 0, 3)));
    CHECK(too_long.r.pictures.empty());
    CHECK(one(too_long, "APIC").kind == ItemKind::Opaque);
    CHECK_FALSE(too_long.diag.entries().empty());
}

TEST_CASE("ID3v2 frames: each frame is read as its decoder needs it") {
    // a picture of 60 KB (below the 64 KiB of parse_id3v2's default) and an unknown frame of 30 KB: only the head of the picture is read,
    // nothing of the unknown frame; the text frame behind them completely
    const Bytes image = blob(60 * 1024, 4);
    const Bytes tag = tag_bytes(3, 0, cat({frame("APIC", cat({b({0}), text("image/jpeg"), b({0, 3}), text("Bild"), b({0}), image}), 0, 3),
                                          frame("XXXX", blob(30 * 1024), 0, 3), frame("TIT2", b({0, 'T'}), 0, 3)}));
    MemorySource mem(tag);
    CountingSource counting(mem);
    Diagnostics diag;
    Budget budget(Limits::defaults());
    const Id3v2Read r = read_id3v2(counting, 0, tag.size(), TextFallback::Windows1252, Limits::defaults(), budget, diag);
    REQUIRE(r.pictures.size() == 1);
    CHECK(r.pictures[0].description == "Bild");
    CHECK(r.pictures[0].size == image.size());
    CHECK(r.tag.items.at(1).kind == ItemKind::Opaque);
    CHECK(r.tag.items.at(2).texts == std::vector<std::string>{"T"});
    CHECK(counting.bytes() < 8 * 1024);
}

TEST_CASE("ID3v2 frames: with the unsynchronisation of the whole tag the picture range points to the stuffed bytes in the file") {
    const Bytes image = b({0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0xFF, 0x00, 0x01, 0xFF});
    const Bytes data = cat({b({0}), text("image/jpeg"), b({0, 3, 0}), image});
    Bytes stuffed_frame = text("APIC");
    put(stuffed_frame, be32(static_cast<uint32_t>(data.size())));
    put(stuffed_frame, b({0, 0}));
    put(stuffed_frame, unsync(data));
    const Read x = read(tag_bytes(3, 0x80, cat({stuffed_frame, b({0, 0, 0, 0})})));
    REQUIRE(x.r.pictures.size() == 1);
    const PictureInfo& p = x.r.pictures[0];
    CHECK(p.size == image.size());
    CHECK(p.transform == kTransformUnsync);
    CHECK(resynchronise(bytes_at(x.file, p.data)).bytes == image);
    Bytes stuffed_image = unsync(image);
    stuffed_image.pop_back();   // the zero stuffed behind the last FF lies behind the image
    CHECK(bytes_at(x.file, p.data) == stuffed_image);
    CHECK(consistent(x));
}

// ---------------------------------------------------------------------------------------------------------------- compression

TEST_CASE("ID3v2 frames: compressed frames are decompressed") {
    {   // v2.3: the decompressed size, then the zlib stream
        const Read x = read(tag_bytes(3, 0, frame("TIT2", cat({be32(12), kCompressedHelloWorld}), 0x0080, 3)));
        CHECK(one(x, "TIT2").texts == std::vector<std::string>{"Hello World"});
        CHECK(x.diag.entries().empty());
    }
    {   // v2.4 with a data length indicator
        const Read x = read(tag_bytes(4, 0, frame("TIT2", cat({synchsafe(12), kCompressedHelloWorld}), 0x0009)));
        CHECK(one(x, "TIT2").texts == std::vector<std::string>{"Hello World"});
    }
    {   // v2.4 without it
        const Read x = read(tag_bytes(4, 0, frame("TIT2", kCompressedHelloWorld, 0x0008)));
        CHECK(one(x, "TIT2").texts == std::vector<std::string>{"Hello World"});
        CHECK(x.diag.entries().empty());
    }
    {   // a decompressed size that differs: read, and a diagnostic
        const Read x = read(tag_bytes(3, 0, frame("TIT2", cat({be32(13), kCompressedHelloWorld}), 0x0080, 3)));
        CHECK(one(x, "TIT2").texts == std::vector<std::string>{"Hello World"});
        CHECK(x.diag.entries().size() == 1);
    }
}

TEST_CASE("ID3v2 frames: a damaged, a wrongly summed and an encrypted compressed frame stay opaque") {
    Bytes corrupted = kCompressedHelloWorld;
    corrupted[10] ^= std::byte{0xFF};
    Bytes bad_sum = kCompressedHelloWorld;
    bad_sum.back() ^= std::byte{0xFF};
    for (const Bytes& stream : {corrupted, bad_sum}) {
        const Read x = read(tag_bytes(3, 0, frame("TIT2", cat({be32(12), stream}), 0x0080, 3)));
        CHECK(one(x, "TIT2").kind == ItemKind::Opaque);
        CHECK(one(x, "TIT2").transform == kTransformZlib);
        CHECK_FALSE(x.diag.entries().empty());
    }
    const Read encrypted = read(tag_bytes(3, 0, frame("TIT2", cat({be32(12), b({0x2A}), kCompressedHelloWorld}), 0x00C0, 3)));
    CHECK(one(encrypted, "TIT2").kind == ItemKind::Opaque);
    CHECK(one(encrypted, "TIT2").payload->length == kCompressedHelloWorld.size());
}

TEST_CASE("ID3v2 frames: a compressed and unsynchronised frame is resynchronised first") {
    // zlib.compress(b"\x00iZtiZtOjOWoPrN1r6CF2", 9), unsynchronised (AG3's case): FF 00 inside the DEFLATE data
    const Bytes stream = b({0x78, 0xda, 0x63, 0xc8, 0x8c, 0x2a, 0x01, 0x22, 0xff, 0x2c, 0xff, 0x00, 0xf0, 0xfc, 0x80, 0x22, 0x3f, 0xc3,
                            0x22, 0x33, 0x67, 0x37, 0x23, 0x00, 0x4e, 0x40, 0x06, 0xe1});
    const Read x = read(tag_bytes(4, 0, frame("TIT2", cat({synchsafe(21), stream}), 0x000B), 100));
    CHECK(one(x, "TIT2").texts == std::vector<std::string>{"iZtiZtOjOWoPrN1r6CF2"});
}

TEST_CASE("ID3v2 frames: the decompressed data of a tag are limited together") {
    // AG3's case with 64 MB and two TXXX frames of 40 MB, here with a limit of 1 MiB and two PRIV frames of 600 KiB (zero bytes as a text
    // would be 600,000 empty values, see the next case)
    const size_t runs = 600 * 1024 / 258;
    const Bytes prefix = b({'A'});   // the owner "A", its terminator is the first zero byte; the data are zero bytes
    const Bytes priv = frame("PRIV", cat({synchsafe(static_cast<uint32_t>(prefix.size() + 1 + runs * 258)), zlib_of_zeros(prefix, runs)}), 0x0009);
    Limits limits;
    limits.max_decompressed_per_tag = 1024 * 1024;
    const Read x = read(tag_bytes(4, 0, cat({priv, priv}), 100), TextFallback::Windows1252, limits);
    const auto all = items(x, "PRIV");
    REQUIRE(all.size() == 2);
    CHECK(all[0]->kind == ItemKind::Binary);
    CHECK(all[0]->description == "A");
    CHECK(all[0]->value_offset == 2);
    CHECK(all[0]->value_size == runs * 258);
    CHECK(all[1]->kind == ItemKind::Opaque);
    CHECK_FALSE(x.diag.entries().empty());
    // with the default limit both are read
    const Read y = read(tag_bytes(4, 0, cat({priv, priv}), 100));
    CHECK(items(y, "PRIV")[1]->kind == ItemKind::Binary);
}

TEST_CASE("ID3v2 frames: a text of more values than MaxItemsPerTag is kept as it is") {
    Bytes many;
    for (int k = 0; k < 70000; ++k) put(many, b({'x', 0}));
    const Read x = read(tag_bytes(4, 0, cat({frame("TXXX", cat({b({0, 'A', 0}), many})), frame("TIT2", b({0, 'x'}))})));
    CHECK(one(x, "TXXX").kind == ItemKind::Opaque);
    // zero bytes behind a value pad the field: no empty values (the corpus has TXXX frames like that)
    CHECK(one(read(tag_bytes(3, 0, frame("TXXX", b({0, 'R', 0, 'v', 0, 0, 0}), 0, 3))), "TXXX").texts == std::vector<std::string>{"v"});
    CHECK(one(x, "TIT2").texts == std::vector<std::string>{"x"});
    Limits limits;
    limits.max_items_per_tag = 3;
    const Bytes three = tag_bytes(4, 0, frame("TPE1", b({3, 'a', 0, 'b', 0, 'c'})));
    CHECK(one(read(three, TextFallback::Windows1252, limits), "TPE1").texts.size() == 3);
    const Bytes four = tag_bytes(4, 0, frame("TPE1", b({3, 'a', 0, 'b', 0, 'c', 0, 'd'})));
    CHECK(one(read(four, TextFallback::Windows1252, limits), "TPE1").kind == ItemKind::Opaque);
}

TEST_CASE("ID3v2 frames: a compressed picture keeps the stored stream as its data") {
    // zlib.compress(b"\x00image/png\x00\x03d\x00PIX", 9)
    const Bytes stream = b({0x78, 0xda, 0x63, 0xc8, 0xcc, 0x4d, 0x4c, 0x4f, 0xd5, 0x2f, 0xc8, 0x4b, 0x67, 0x60, 0x4e, 0x61, 0x08, 0xf0, 0x8c,
                            0x00, 0x00, 0x2d, 0xa4, 0x04, 0xd0});
    const Read x = read(tag_bytes(4, 0, frame("APIC", cat({synchsafe(17), stream}), 0x0009)));
    REQUIRE(x.r.pictures.size() == 1);
    const PictureInfo& p = x.r.pictures[0];
    CHECK(p.mime == "image/png");
    CHECK(p.description == "d");
    CHECK(p.transform == kTransformZlib);
    CHECK(bytes_at(x.file, p.data) == stream);
    CHECK(p.value_offset == 14);
    CHECK(p.size == 3);
    CHECK(consistent(x));
}

// ---------------------------------------------------------------------------------------------------------------- unsynchronisation

TEST_CASE("ID3v2.4 frames: the unsynchronisation flag of the tag applies to all frames, and is undone once") {
    const Bytes title = b({0x01, 0xFF, 0xFE, 'T', 0, 0xFF, 0, 'x', 0});   // "T" U+00FF "x"
    const Bytes artist = b({0x01, 0xFF, 0xFE, 'A', 0, 'r', 0, 't', 0});
    auto check = [&](uint8_t tag_flags, uint16_t frame_flags, bool unsynchronised) {
        const Read x = read(tag_bytes(4, tag_flags, cat({frame("TIT2", unsynchronised ? unsync(title) : title, frame_flags),
                                                         frame("TPE1", unsynchronised ? unsync(artist) : artist, frame_flags)})));
        CHECK(one(x, "TIT2").texts == std::vector<std::string>{"T\xC3\xBFx"});
        CHECK(one(x, "TPE1").texts == std::vector<std::string>{"Art"});
    };
    check(0, 0x0002, true);    // the flag of the frames (the standard)
    check(0x80, 0, true);      // the flag of the tag header
    check(0x80, 0x0002, true); // both
    check(0, 0, false);        // none
}

// ---------------------------------------------------------------------------------------------------------------- chapters

namespace {

Bytes chap(const std::string& id, uint32_t start, uint32_t end, const Bytes& subframes = {}) {
    return frame("CHAP", cat({text(id), b({0}), be32(start), be32(end), be32(0xFFFFFFFF), be32(0xFFFFFFFF), subframes}));
}

Bytes ctoc(const std::string& id, uint8_t flags, const std::vector<std::string>& children, const Bytes& subframes = {}) {
    Bytes d = cat({text(id), b({0, flags, static_cast<int>(children.size())})});
    for (const std::string& c : children) put(d, cat({text(c), b({0})}));
    put(d, subframes);
    return frame("CTOC", d);
}

Bytes t(const std::string& id, const std::string& value) { return frame(id, cat({b({3}), text(value)})); }

}  // namespace

TEST_CASE("ID3v2 frames: chapters and the table of contents") {
    Bytes body = ctoc("toc1", 0x03, {"chp1", "chp2"}, cat({t("TIT2", "Inhalt"), t("TIT3", "Beschreibung des Inhalts")}));
    put(body, chap("chp1", 0, 60000, cat({t("TIT2", "Kapitel 1"), t("TIT3", "Einleitung")})));
    put(body, chap("chp2", 60000, 180000, cat({t("TIT2", "Kapitel 2"), t("TIT3", "Hauptteil")})));
    const Read x = read(tag_bytes(4, 0, body));
    const Item toc = one(x, "CTOC");
    CHECK(toc.kind == ItemKind::Chapter);
    CHECK(toc.description == "toc1");
    CHECK(toc.numbers == std::vector<uint64_t>{0x03});   // top level, ordered
    CHECK(toc.texts == std::vector<std::string>{"chp1", "chp2"});
    REQUIRE(toc.children.size() == 2);
    CHECK(toc.children[0].key == "TIT2");
    CHECK(toc.children[0].texts == std::vector<std::string>{"Inhalt"});
    const auto chapters = items(x, "CHAP");
    REQUIRE(chapters.size() == 2);
    CHECK(chapters[1]->description == "chp2");
    CHECK(chapters[1]->numbers == std::vector<uint64_t>{60000, 180000, 0xFFFFFFFF, 0xFFFFFFFF});
    REQUIRE(chapters[0]->children.size() == 2);
    CHECK(chapters[0]->children[0].texts == std::vector<std::string>{"Kapitel 1"});
    CHECK(chapters[1]->children[1].texts == std::vector<std::string>{"Hauptteil"});
    CHECK(consistent(x));
}

TEST_CASE("ID3v2 frames: subframes of a chapter (text, URL, picture)") {
    const Bytes image = blob(80);
    const Bytes subframes = cat({t("TALB", "Sub-Album"), frame("WXXX", cat({b({3}), text("Link"), b({0}), text("http://example.com/sub")})),
                                 frame("APIC", cat({b({3}), text("image/jpeg"), b({0, 3}), text("Sub-Bild"), b({0}), image}))});
    const Read x = read(tag_bytes(4, 0, cat({t("TIT2", "x"), chap("chp1", 0, 1000, subframes)})));
    const Item c = one(x, "CHAP");
    REQUIRE(c.children.size() == 3);
    CHECK(c.children[0].texts == std::vector<std::string>{"Sub-Album"});
    CHECK(c.children[1].kind == ItemKind::Url);
    CHECK(c.children[1].description == "Link");
    CHECK(c.children[1].texts == std::vector<std::string>{"http://example.com/sub"});
    CHECK(c.children[2].kind == ItemKind::Picture);
    REQUIRE(x.r.pictures.size() == 1);
    CHECK(x.r.pictures[0].type == PictureType::FrontCover);
    CHECK(x.r.pictures[0].description == "Sub-Bild");
    CHECK(x.r.pictures[0].item_index == 4);   // TIT2, CHAP, TALB, WXXX, APIC
    CHECK(bytes_at(x.file, x.r.pictures[0].data) == image);
    CHECK(consistent(x));
}

TEST_CASE("ID3v2.4 frames: the subframes of an unsynchronised frame are resynchronised once, with it") {
    const Bytes title = b({0x01, 0xFF, 0xFE, 'T', 0, 0xFF, 0, 'x', 0});   // "T" U+00FF "x": FF 00 in the text itself
    const Bytes image = b({0xFF, 0xD8, 0xFF, 0x00, 0x07});
    const Bytes subframes = cat({frame("TIT2", title), frame("APIC", cat({b({0}), text("image/jpeg"), b({0, 3, 0}), image}))});
    const Bytes data = cat({text("chp1"), b({0}), be32(0), be32(1), be32(0xFFFFFFFF), be32(0xFFFFFFFF), subframes});
    for (const auto& [tag_flags, frame_flags] : {std::pair<uint8_t, uint16_t>{0x80, 0}, std::pair<uint8_t, uint16_t>{0, 0x0002}}) {
        const Read x = read(tag_bytes(4, tag_flags, frame("CHAP", unsync(data), frame_flags)));
        const Item c = one(x, "CHAP");
        REQUIRE(c.children.size() == 2);
        CHECK(c.children[0].texts == std::vector<std::string>{"T\xC3\xBFx"});
        REQUIRE(x.r.pictures.size() == 1);
        CHECK(x.r.pictures[0].size == image.size());
        CHECK(resynchronise(bytes_at(x.file, x.r.pictures[0].data)).bytes == image);
        CHECK(consistent(x));
    }
}

TEST_CASE("ID3v2 frames: a subframe that does not fit ends the subframes, a subframe with format flags is opaque") {
    Bytes broken = t("TIT2", "a");
    put(broken, text("TIT3"));
    put(broken, synchsafe(100));
    put(broken, b({0, 0, 3, 'b'}));
    const Read x = read(tag_bytes(4, 0, chap("chp1", 0, 1, broken)));
    CHECK(one(x, "CHAP").children.size() == 1);
    CHECK_FALSE(x.diag.entries().empty());
    const Read flagged = read(tag_bytes(4, 0, chap("chp1", 0, 1, frame("TIT2", cat({b({3}), text("z")}), 0x0004))));
    REQUIRE(one(flagged, "CHAP").children.size() == 1);
    CHECK(one(flagged, "CHAP").children[0].kind == ItemKind::Opaque);
}

TEST_CASE("ID3v2 frames: a table of contents with a cycle gives LimitExceeded") {
    CHECK(failure_of(tag_bytes(4, 0, ctoc("a", 0x03, {"a"})), Limits::defaults()) == AG4_LIMIT_EXCEEDED);
    CHECK(failure_of(tag_bytes(4, 0, cat({ctoc("a", 0x03, {"b"}), ctoc("b", 0, {"c"}), ctoc("c", 0, {"a"})})), Limits::defaults()) == AG4_LIMIT_EXCEEDED);
    // a graph without a cycle, also where two entries share a child
    CHECK(failure_of(tag_bytes(4, 0, cat({ctoc("a", 0x03, {"b", "c"}), ctoc("b", 0, {"c"}), ctoc("c", 0, {"chp"}), chap("chp", 0, 1)})),
                     Limits::defaults()) == AG4_OK);
}

TEST_CASE("ID3v2 frames: more chapter frames than MaxChapterNodes give LimitExceeded, quickly") {
    Bytes body;
    for (int i = 0; i < 10001; ++i) put(body, chap("c" + std::to_string(i), 0, 1));
    const Bytes tag = tag_bytes(4, 0, body);
    CHECK(failure_of(tag, Limits::defaults()) == AG4_LIMIT_EXCEEDED);
    Limits more;
    more.max_chapter_nodes = 10001;
    CHECK(failure_of(tag, more) == AG4_OK);
}

TEST_CASE("ID3v2 frames: subframes nested deeper than MaxNestingDepth give LimitExceeded") {
    Bytes nested = t("TIT2", "innen");
    for (int i = 0; i < 4; ++i) nested = chap("c" + std::to_string(i), 0, 1, nested);   // 4 levels of CHAP, the text at depth 4
    const Bytes tag = tag_bytes(4, 0, nested);
    Limits limits;
    limits.max_nesting_depth = 3;
    CHECK(failure_of(tag, limits) == AG4_LIMIT_EXCEEDED);
    limits.max_nesting_depth = 4;
    CHECK(failure_of(tag, limits) == AG4_OK);
}

TEST_CASE("ID3v2 frames: subframes count as items") {
    const Bytes tag = tag_bytes(4, 0, chap("c", 0, 1, cat({t("TIT2", "a"), t("TIT3", "b")})));
    Limits limits;
    limits.max_items_per_tag = 2;
    CHECK(failure_of(tag, limits) == AG4_LIMIT_EXCEEDED);
    limits.max_items_per_tag = 3;
    CHECK(failure_of(tag, limits) == AG4_OK);
}

TEST_CASE("ID3v2 frames: a PIC frame in a v2.3 tag has the layout of APIC (old iTunes)") {
    // as a file of the corpus has it: the ID "PIC" padded with a zero byte, then encoding, "PNG" with a terminator, type, description
    const Bytes png = cat({b({0x89}), text("PNG"), b({0x0D, 0x0A, 0x1A, 0x0A}), blob(40)});
    Bytes pic = frame("PICX", cat({b({0}), text("PNG"), b({0, 0, 0}), png}), 0, 3);
    pic[3] = std::byte{0};
    const Read x = read(tag_bytes(3, 0, pic));
    REQUIRE(x.r.pictures.size() == 1);
    CHECK(x.r.pictures[0].mime == "PNG");
    CHECK(x.r.pictures[0].type == PictureType::Other);
    CHECK(bytes_at(x.file, x.r.pictures[0].data) == png);
}

TEST_CASE("ID3v2 frames: v2.2 frame IDs padded with a zero byte in a v2.3 tag (old iTunes)") {
    auto old_frame = [](const std::string& id, const std::string& value) {
        Bytes f = frame(id + "X", cat({b({0}), text(value)}), 0, 3);
        f[3] = std::byte{0};
        return f;
    };
    const Read x = read(tag_bytes(3, 0, cat({old_frame("TT2", "Black Or White"), old_frame("TP1", "Michael Jackson"), frame("TRCK", b({0, '3'}), 0, 3)}), 20));
    CHECK(one(x, "TT2").texts == std::vector<std::string>{"Black Or White"});
    CHECK(one(x, "TP1").texts == std::vector<std::string>{"Michael Jackson"});
    CHECK(one(x, "TRCK").texts == std::vector<std::string>{"3"});
}
