// SPDX-License-Identifier: LGPL-2.1-or-later
#include "formats/probe.hpp"

#include "abi/guard.hpp"
#include "core/budget.hpp"
#include "core/checked.hpp"
#include "formats/aac.hpp"
#include "formats/aac_reader.hpp"
#include "formats/ape_audio.hpp"
#include "formats/mpeg_reader.hpp"
#include "formats/mpeg_scan.hpp"
#include "formats/ogg_headers.hpp"
#include "formats/ogg_page.hpp"
#include "formats/tag_extents.hpp"
#include "formats/wavpack.hpp"
#include "formats/wavpack_reader.hpp"

#include <cctype>
#include <cstring>
#include <optional>
#include <string>

namespace ag4 {
namespace {

constexpr size_t kHead = 16 * 1024;

bool at(const std::vector<std::byte>& b, size_t pos, std::string_view s) {
    return pos + s.size() <= b.size() && std::memcmp(b.data() + pos, s.data(), s.size()) == 0;
}

uint32_t be32(const std::vector<std::byte>& b, size_t pos) {
    return (static_cast<uint32_t>(b[pos]) << 24) | (static_cast<uint32_t>(b[pos + 1]) << 16) | (static_cast<uint32_t>(b[pos + 2]) << 8) |
           static_cast<uint32_t>(b[pos + 3]);
}

FormatInfo unique(Container c, Codec codec, uint32_t raw = 0) {
    FormatInfo f;
    f.container = c;
    f.codec = codec;
    f.raw_codec_id = raw;
    f.confidence = 100;
    return f;
}

// An ADTS frame header: twelve sync bits, layer 00; its 13-bit frame length.  nullopt if it is none.
struct Adts {
    uint32_t length;
    unsigned rate_index;
    unsigned channels;
};

std::optional<Adts> adts_at(const std::vector<std::byte>& b, size_t p) {
    if (p + 7 > b.size()) return std::nullopt;
    const unsigned b0 = static_cast<unsigned>(b[p]), b1 = static_cast<unsigned>(b[p + 1]);
    if (b0 != 0xFF || (b1 & 0xF6) != 0xF0) return std::nullopt;   // sync and layer 00
    const unsigned b2 = static_cast<unsigned>(b[p + 2]), b3 = static_cast<unsigned>(b[p + 3]);
    const unsigned b4 = static_cast<unsigned>(b[p + 4]), b5 = static_cast<unsigned>(b[p + 5]);
    const unsigned rate_index = (b2 >> 2) & 0x0F;
    if (rate_index > 12) return std::nullopt;
    const uint32_t length = ((b3 & 0x03u) << 11) | (b4 << 3) | (b5 >> 5);
    if (length < 7) return std::nullopt;
    return Adts{length, rate_index, ((b2 & 1u) << 2) | (b3 >> 6)};
}

// The 1 to 6 bytes of a third frame header that the end of the head leaves: each byte that is there must be what the two whole frames say (sync, layer 00,
// a valid sampling frequency index equal to theirs, the channel configuration bits, a frame length of at least 7).
bool adts_header_cut_matches(const std::vector<std::byte>& b, size_t q, const Adts& first) {
    const size_t n = b.size() - q;   // 1 to 6
    const auto byte = [&](size_t i) { return static_cast<unsigned>(b[q + i]); };
    if (byte(0) != 0xFF) return false;
    if (n >= 2 && (byte(1) & 0xF6) != 0xF0) return false;
    if (n >= 3) {
        if (((byte(2) >> 2) & 0x0F) != first.rate_index) return false;
        if (((byte(2) & 1u) << 2) != (first.channels & 4u)) return false;
    }
    if (n >= 4 && (byte(3) >> 6) != (first.channels & 3u)) return false;
    if (n >= 6 && ((((byte(3) & 0x03u) << 11) | (byte(4) << 3) | (byte(5) >> 5)) < 7)) return false;
    return true;
}

// Three ADTS frames with the same sample rate and channels, one behind the other.  The head may cut the third: it may end where the second ends, or
// inside the third header (frames of 8191 bytes leave 2 bytes of it in a head of 16 KiB), and then what is there of the header must match.
bool adts_chain(const std::vector<std::byte>& b, size_t p) {
    const auto first = adts_at(b, p);
    if (!first) return false;
    size_t q = p;
    auto h = first;
    for (int n = 1; n < 3; ++n) {
        q += h->length;
        if (q >= b.size()) return n >= 2;   // the head ends: two frames and a third that starts behind it
        if (n >= 2 && b.size() - q < 7) return adts_header_cut_matches(b, q, *first);   // the head ends inside the third header
        h = adts_at(b, q);
        if (!h || h->rate_index != first->rate_index || h->channels != first->channels) return false;
    }
    return true;
}

// MP4 files before 2004 have no `ftyp` (QTFF): a first box moov, mdat, free, skip, wide or pnot whose size fits the file, followed by a moov that
// starts within limits.max_scan_without_structure bytes behind `start` (M2.6c, Decision 2).  Every box on the way must fit the file.
bool mp4_without_ftyp(const ByteSource& src, const std::vector<std::byte>& head, uint64_t start, const Limits& limits) {
    // the type of the first box from the head: no read for the files that are something else
    if (!(at(head, 4, "moov") || at(head, 4, "mdat") || at(head, 4, "free") || at(head, 4, "skip") || at(head, 4, "wide") || at(head, 4, "pnot")))
        return false;
    const uint64_t size = src.size();
    uint64_t pos = start;
    for (bool first = true;; first = false) {
        if (pos - start > limits.max_scan_without_structure) return false;
        const Chunk h = read_chunk(src, pos, 16);
        if (h.data.size() < 8) return false;
        uint64_t box = be32(h.data, 0);
        if (box == 1) {
            if (h.data.size() < 16) return false;
            box = (static_cast<uint64_t>(be32(h.data, 8)) << 32) | be32(h.data, 12);
            if (box < 16) return false;
        } else if (box == 0) {
            box = size - pos;   // to the end of the file
        } else if (box < 8) {
            return false;
        }
        if (box > size - pos) return false;
        const auto type_is = [&](const char* t) { return at(h.data, 4, std::string_view(t, 4)); };
        if (type_is("moov")) return true;
        if (first && !(type_is("mdat") || type_is("free") || type_is("skip") || type_is("wide") || type_is("pnot"))) return false;
        pos += box;
    }
}

// The extensions of the Monkey's Audio scan (owner, 2026-10-17): "ape" and "apl" (the name of Monkey's Audio's image link files), in any case, with or
// without a leading dot.
bool ape_extension(std::string_view hint) {
    if (!hint.empty() && hint.front() == '.') hint.remove_prefix(1);
    if (hint.size() != 3) return false;
    std::string e(hint);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == "ape" || e == "apl";
}

// The extensions of Ogg audio (M2.6g): "ogg", "oga", "opus", "spx", in any case, with or without a leading dot.
bool ogg_extension(std::string_view hint) {
    if (!hint.empty() && hint.front() == '.') hint.remove_prefix(1);
    std::string e(hint);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == "ogg" || e == "oga" || e == "opus" || e == "spx";
}

}  // namespace

std::string_view extension_of(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
}

FormatInfo probe(const ByteSource& src, std::string_view extension_hint, const Limits& limits) {
    // the leading tags: their headers say how long they are, and the head is read once more behind them only if it does not reach there
    Chunk head = read_chunk(src, 0, kHead);
    uint64_t start = 0;
    for (uint32_t count = 0;; ++count) {
        if (start + 32 > head.end() && start < src.size()) head = read_chunk(src, start, kHead);
        const size_t offset = static_cast<size_t>(start - head.offset);
        const std::span<const std::byte> h(head.data.data() + std::min(offset, head.data.size()), head.data.size() - std::min(offset, head.data.size()));
        const auto length = leading_tag_length(h.first(std::min<size_t>(32, h.size())));
        uint64_t end = 0;
        if (!length || !checked_add(start, *length, end) || end > src.size()) break;
        if (count + 1 > limits.max_tags_per_file)
            throw Failure(AG4_LIMIT_EXCEEDED, "the file has more than " + std::to_string(limits.max_tags_per_file) + " tags");
        start = end;
    }
    if (start != head.offset) head = read_chunk(src, start, kHead);
    const std::vector<std::byte>& b = head.data;

    // unique signatures
    if (at(b, 0, "fLaC")) return unique(Container::Flac, Codec::Flac);
    if (at(b, 0, "OggS")) {
        // M2.6g (plan, "Rules proposed from the sources"): a page header of version 0 whose segment table is in the head; a bos page whose first packet
        // names Vorbis, Opus, FLAC or Speex is certain; another first packet (a Skeleton stream in front of the audio, an unknown codec) gives a low
        // confidence, raised by the extensions of Ogg audio, and the reader decides (UnsupportedFormat without an audio stream).  A header that does not
        // parse (a version other than 0, cut by the end of the file) is a damaged Ogg file with the same low confidence (M2.6g Task 7, owner's decision
        // D8: the reader says InvalidStructure or Truncated, not UnsupportedFormat).
        OggPage page;
        if (parse_ogg_page_header(b, 0, page) == OggPageFault::None) {
            const OggCodec codec = identify_ogg_bos_page(b);
            if (codec != OggCodec::Unknown) {
                const Codec c = codec == OggCodec::Vorbis ? Codec::Vorbis : codec == OggCodec::Opus ? Codec::Opus : codec == OggCodec::Flac ? Codec::Flac : Codec::Speex;
                return unique(Container::Ogg, c);
            }
        }
        FormatInfo f = unique(Container::Ogg, Codec::Unknown);
        f.confidence = ogg_extension(extension_hint) ? 75 : 50;
        return f;
    }
    // MP4 (M2.6c, Decision 2): `version` is the major brand; the raw codec ID (the sample entry) and the codec come from the reader
    if (at(b, 4, "ftyp") && b.size() >= 12) {
        FormatInfo f = unique(Container::Mp4, Codec::Unknown);
        f.version = be32(b, 8);
        return f;
    }
    if (mp4_without_ftyp(src, b, start, limits)) {
        FormatInfo f = unique(Container::Mp4, Codec::Unknown);
        f.confidence = 90;   // a chain of box sizes, not a signature
        return f;
    }
    if (at(b, 8, "WAVE")) {
        if (at(b, 0, "RIFF")) return unique(Container::Wav, Codec::Unknown);
        if (at(b, 0, "RF64")) return unique(Container::Rf64, Codec::Unknown);
        if (at(b, 0, "RIFX")) return unique(Container::Rifx, Codec::Unknown);
        if (at(b, 0, "BW64")) return unique(Container::Bw64, Codec::Unknown);
    }
    if (at(b, 0, "FORM")) {   // EA IFF 85: only the form types of AIFF; 8SVX and the others fall through
        // The AIFF-C compression type is in the COMM chunk, which may lie further than the head: raw_codec_id stays 0 here (the reader sets it).
        if (at(b, 8, "AIFF")) {
            FormatInfo f = unique(Container::Aiff, Codec::Unknown);
            f.version = 1;
            return f;
        }
        if (at(b, 8, "AIFC")) {
            FormatInfo f = unique(Container::Aiff, Codec::Unknown);
            f.version = 2;
            return f;
        }
    }
    static const char kAsf[16] = {'\x30', '\x26', '\xB2', '\x75', '\x8E', '\x66', '\xCF', '\x11',
                                  '\xA6', '\xD9', '\x00', '\xAA', '\x00', '\x62', '\xCE', '\x6C'};
    if (at(b, 0, std::string_view(kAsf, 16))) return unique(Container::Asf, Codec::Unknown);
    if (at(b, 0, "MAC ")) return unique(Container::MonkeysAudio, Codec::Ape);
    if (at(b, 0, "wvpk")) {
        // a correction file (.wvc) is no WavPack file of its own (M2.6f, Decision 6): its first block holds the wvc bitstream and no wv bitstream
        if (b.size() > kWavpackHeaderSize) {
            uint64_t block = 8;   // ckSize + 8, the block as far as the head holds it
            for (size_t i = 0; i < 4; ++i) block += static_cast<uint64_t>(b[4 + i]) << (8 * i);
            const size_t end = static_cast<size_t>(std::min<uint64_t>(block, b.size()));
            if (end > kWavpackHeaderSize &&
                wavpack_correction_payload(std::span<const std::byte>(b.data() + kWavpackHeaderSize, end - kWavpackHeaderSize)))
                return FormatInfo{};
        }
        return unique(Container::WavPack, Codec::WavPack);
    }
    if (at(b, 0, "TTA1") || at(b, 0, "TTA2")) return unique(Container::Tta, Codec::Tta);
    if (at(b, 0, "MPCK") || at(b, 0, "MP+")) return unique(Container::Musepack, Codec::Musepack);
    if (at(b, 0, "ADIF")) return unique(Container::AacAdif, Codec::Aac);
    if (adts_chain(b, 0)) return unique(Container::AacAdts, Codec::Aac);

    // MPEG audio: a run of three frames in the head, else further on within MaxScanWithoutStructure, as the reader searches (data without a
    // structure behind the tags, such as tens of KB of zeros, must not make ag4_open refuse a file that the reader reads)
    const MemorySource head_source(b);
    Limits head_limits = limits;
    head_limits.max_scan_without_structure = kHead;   // the head is searched completely
    head_limits.max_scan_bytes_per_analysis = kHead;
    Budget head_budget(head_limits);
    std::optional<mpeg::Run> run = mpeg::find_first_run(head_source, 0, b.size(), head_budget);
    if (!run && b.size() == kHead && start + kHead < src.size()) {
        Budget budget(limits);
        try {
            run = mpeg::find_first_run(src, start, src.size(), budget);
        } catch (const Failure& f) {
            if (f.status() != AG4_WORK_BUDGET_EXCEEDED) throw;   // no frames within the limit: not MPEG audio
        }
    }
    if (run) {
        FormatInfo f;
        f.container = Container::MpegAudio;
        f.codec = run->first.layer == mpeg::Layer::I ? Codec::Mp1 : (run->first.layer == mpeg::Layer::II ? Codec::Mp2 : Codec::Mp3);
        f.version = run->first.version == mpeg::Version::Mpeg1 ? 10 : (run->first.version == mpeg::Version::Mpeg2 ? 20 : 25);
        f.layer = static_cast<uint8_t>(run->first.layer);
        f.confidence = mpeg_confidence(extension_hint);
        return f;
    }
    // Monkey's Audio behind junk that is no tag (M2.6e deviation 3, owner 2026-10-17): searched only when the extension says so and nothing else
    // matched, within MaxScanWithoutStructure bytes behind the tags, as the reader searches; "MAC " counts only with a version of 3.80 to 3.99 behind it
    if (ape_extension(extension_hint) && find_ape_magic(src, start, limits.max_scan_without_structure)) {
        FormatInfo f = unique(Container::MonkeysAudio, Codec::Ape);
        f.confidence = 90;   // a scan guided by the extension, not a signature at the start
        return f;
    }
    // WavPack behind junk that is no tag (M2.6f, the rule of Monkey's Audio deviation 3): only for the extension "wv" and when nothing else matched
    if (wavpack_extension(extension_hint) && find_wavpack_block(src, start, limits.max_scan_without_structure)) {
        FormatInfo f = unique(Container::WavPack, Codec::WavPack);
        f.confidence = 90;   // a scan guided by the extension, not a signature at the start
        return f;
    }
    // AAC behind junk that is no tag, and short files (M2.6h, owner's decisions D1, D2 and D6, 2026-10-25): only for the extensions aac, adts and adif (each
    // accepts both kinds: ADTS frames and the ADIF magic) and when nothing else matched.  Within MaxScanWithoutStructure bytes behind the tags the reader's
    // rule applies (find_first_adts_frame): directly behind the tags one valid ADTS header is enough, further on a chain of three frames with the same fixed
    // header or the ADIF magic is needed.  Without the extension a chain of three directly behind the tags is the rule (above).
    if (is_aac_extension(extension_hint)) {
        const AacStart s = find_first_adts_frame(src, start, src.size(), limits.max_scan_without_structure);
        if (s.kind != AacStartKind::None) {
            FormatInfo f = s.kind == AacStartKind::Adts ? unique(Container::AacAdts, Codec::Aac) : unique(Container::AacAdif, Codec::Aac);
            f.confidence = 90;   // a scan guided by the extension, not a signature at the start
            return f;
        }
    }
    return FormatInfo{};
}

}  // namespace ag4
