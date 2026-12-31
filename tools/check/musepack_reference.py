# SPDX-License-Identifier: LGPL-2.1-or-later
"""An independent reader and builder of Musepack files (stream versions 7 and 8), written from the digest docs/formats/musepack-sources.md and the plan
docs/formats/musepack.md (G1 to G8, O1, O2), never from src/.

    python -I tools/check/musepack_reference.py <file-or-dir> [--json]     one line per .mpc file (read only)
    python -I tools/check/musepack_reference.py --selftest                 the built files, and files of mpcenc, mpc2sv8 and mpcchap, against mpcdec, ffprobe and mutagen
    python -I tools/check/musepack_reference.py --vectors                  tests/data/musepack/vectors.txt

The Musepack tools are looked for on the PATH (Debian: musepack-tools).  AG4_MUSEPACK_SAMPLES names a directory with real files that the selftest reads as well.

analyze(data) returns a dict or raises Refused(status).  A vector line: <name> <file hex> <the status of the refusal, or key=value joined by ';'>:
    version (7, 8), rate, channels, samples (without the silence at the start; 0: unknown), silence, profile (in eighths), crc (ok, crc; SV7: ok), start (the magic), end (of the
    audio), size, cut (1: no end packet), gain (<item>:<value> joined by ','), chapters (<start ms>:<end ms>:<title> joined by ','), tags (the kinds in file order, by ',')."""
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

RATES = (44100, 48000, 37800, 32000)
FRAME = 1152          # samples
SYNTH_DELAY = 481     # samples of the filter bank, in a file that is not "true gapless"
SV7_HEADER = 28       # the last of its bytes is the encoder version; the three in front of it are the first bits of the frames
GAIN_KEYS = ("REPLAYGAIN_TRACK_GAIN", "REPLAYGAIN_TRACK_PEAK", "REPLAYGAIN_ALBUM_GAIN", "REPLAYGAIN_ALBUM_PEAK")


class Refused(Exception):
    def __init__(self, status):
        super().__init__(status)
        self.status = status


def crc32(data):
    """Bit by bit, from the reflected polynomial of the PNG specification."""
    register = 0xFFFFFFFF
    for byte in data:
        register ^= byte
        for _ in range(8):
            register = register >> 1 ^ (0xEDB88320 if register & 1 else 0)
    return register ^ 0xFFFFFFFF


# ---- the gain

def decibels(numerator, denominator):
    """numerator / denominator hundredths of a dB, rounded to the nearest, half away from zero."""
    size = (2 * abs(numerator) + denominator) // (2 * denominator)
    return "%s%d.%02ddB" % ("-" if numerator < 0 and size else "", size // 100, size % 100)


def sv8_gain(values):
    """The loudness against 64.82 dB in 1/256 dB, the peak in 1/256 dB against full scale 2^15; 0 is not computed."""
    out = []
    for i, v in enumerate(values):
        if v:
            out.append((GAIN_KEYS[i], decibels(6482 * 256 - 100 * v, 256) if i % 2 == 0 else "%.6f" % (10 ** (v / 5120) / 32768)))
    return out


def sv7_gain(values):
    out = []
    for i, v in enumerate(values):
        if v:
            out.append((GAIN_KEYS[i], decibels(v, 1) if i % 2 == 0 else "%d.%06d" % divmod((v * 1000000 + 16384) // 32768, 1000000)))
    return out


# ---- SV7

def words(data, at, count):
    """`count` little-endian 32-bit words from `at` on as one number, zeros behind the end of the data."""
    part = data[at:at + 4 * count].ljust(4 * count, b"\0")
    return int.from_bytes(b"".join(part[i:i + 4][::-1] for i in range(0, 4 * count, 4)), "big")


def sv7_ends(data, start, frames):
    """Where the stream may end by the frame lengths: behind the last frame, and behind the 11 bits that repeat the length of the last frame; both up to a word.  None: the
    frames leave the file."""
    bit = 6 * 32 + 8
    limit = 8 * (len(data) - start)
    for _ in range(frames):
        if bit + 20 > limit:
            return None
        two = words(data, start + bit // 32 * 4, 2)
        bit += 20 + (two >> (64 - 20 - bit % 32) & 0xFFFFF)
        if bit > limit:
            return None
    return {start + (bit + extra + 31) // 32 * 4 for extra in (0, 11)}


def read_sv7(data, start):
    from around_audio_reference import tags_at_end
    version = data[start + 3] & 15
    if version != 7:
        raise Refused("AG4_UNSUPPORTED_FORMAT")
    if len(data) - start < SV7_HEADER:
        raise Refused("AG4_TRUNCATED")
    frames, flags, title_peak, title_gain, album_peak, album_gain, last = struct.unpack_from("<IIHhHhI", data, start + 4)
    samples = frames * FRAME
    if frames:
        used = last >> 20 & 0x7FF
        if last >> 31:
            samples -= FRAME - used if 1 <= used <= FRAME else 0
        else:
            samples -= SYNTH_DELAY
    out = {"version": 7, "rate": RATES[flags >> 16 & 3], "channels": 2, "samples": samples, "silence": 0, "profile": (flags >> 20 & 15) * 8, "crc": "ok", "start": start,
           "gain": sv7_gain((title_gain, title_peak, album_gain, album_peak)), "chapters": [], "lowest": start + SV7_HEADER, "stream_end": None}
    # G5: an ID3v1 tag at the end may be sound: the frames say so
    tags = tags_at_end(data, out["lowest"])[1]
    if tags and tags[-1][0] == "ID3V1" and len(data) in (sv7_ends(data, start, frames) or ()):
        out["lowest"] = len(data)
    return out


# ---- SV8

def varint(data, at):
    """(value, length): 7 bits per byte, the most significant first, at most 9 bytes; None when it does not end."""
    value = 0
    for i in range(9):
        if at + i >= len(data):
            return None
        value = value << 7 | data[at + i] & 0x7F
        if not data[at + i] & 0x80:
            return value, i + 1
    return None


def packets(data, at):
    """((key, position, payload position, end) of each packet up to SE, why the walk ended: "end", "cut" at the end of the data, "bad" bytes, the position behind the last)."""
    out = []
    while True:
        key = data[at:at + 2]
        if not all(0x41 <= c <= 0x5A for c in key):
            return out, "bad", at
        size = varint(data, at + 2) if len(key) == 2 else None
        if size is None:
            return out, "cut" if len(data) - at < 11 else "bad", at
        if size[0] < 2 + size[1]:
            return out, "bad", at
        if at + size[0] > len(data) or key == b"SE" and size[0] != 3:   # SE has exactly 3 bytes: the rest of a cut one, and the first byte of a tag behind it
            return out, "cut", at
        out.append((key, at, at + 2 + size[1], at + size[0]))
        at += size[0]
        if key == b"SE":
            return out, "end", at


def by_seek_table(data, found):
    """The packets in front of the audio and those from ST on, when SO leads there and nothing but tags stands behind SE."""
    from around_audio_reference import tags_at_end
    first = next((i for i, p in enumerate(found) if p[0] in (b"AP", b"SE")), None)
    if first is None:
        return None
    so = next((p for p in found[:first] if p[0] == b"SO"), None)
    offset = varint(data[:so[3]], so[2]) if so else None
    at = so[1] + offset[0] if offset else 0
    if at <= found[first][1] or data[at:at + 2] != b"ST":
        return None
    tail, why, stop = packets(data, at)
    if why != "end" or tags_at_end(data, stop)[0] != stop:
        return None
    return found[:first + 1] + tail, why, stop


def read_sh(payload):
    if len(payload) < 5:
        raise Refused("AG4_INVALID_STRUCTURE")
    if payload[4] != 8:
        raise Refused("AG4_UNSUPPORTED_FORMAT")
    count = varint(payload, 5)
    silence = varint(payload, 5 + count[1]) if count else None
    at = 5 + count[1] + silence[1] if silence else 0
    if not silence or len(payload) < at + 2:
        raise Refused("AG4_INVALID_STRUCTURE")
    bits = struct.unpack_from(">H", payload, at)[0]
    rate = bits >> 13
    return {"crc": "ok" if struct.unpack_from(">I", payload)[0] == crc32(payload[4:]) else "crc", "samples": max(count[0] - silence[0], 0), "silence": silence[0],
            "rate": RATES[rate] if rate < 4 else 0, "channels": (bits >> 4 & 15) + 1}


def chapter_title(tag):
    """The first value of the item "Title" of an APE tag without its first eight bytes."""
    if len(tag) < 24:
        return ""
    count, at = struct.unpack_from("<I", tag, 8)[0], 24
    for _ in range(count):
        if at + 9 > len(tag):
            break
        size = struct.unpack_from("<I", tag, at)[0]
        end = tag.find(b"\0", at + 8)
        if end < 0 or end + 1 + size > len(tag):
            break
        if tag[at + 8:end].lower() == b"title":
            return tag[end + 1:end + 1 + size].split(b"\0")[0].decode("utf-8")
        at = end + 1 + size
    return ""


def read_sv8(data, start):
    found, why, stop = packets(data, start + 4)
    if why != "end":   # G4: damage inside the sound; SO leads past it
        found, why, stop = by_seek_table(data, found) or (found, why, stop)
    first_audio = next((i for i, p in enumerate(found) if p[0] in (b"AP", b"SE")), len(found))
    sh = next((p for p in found[:first_audio] if p[0] == b"SH"), None)
    if sh is None:
        raise Refused("AG4_TRUNCATED" if why == "cut" and first_audio == len(found) else "AG4_INVALID_STRUCTURE")
    out = {"version": 8, "start": start, "profile": 0, "gain": [], "chapters": [], **read_sh(data[sh[2]:sh[3]])}
    chapters = []
    for key, at, payload, end in found:
        body = data[payload:end]
        if key == b"RG" and not out["gain"] and not chapters and at < found[min(first_audio, len(found) - 1)][3] and len(body) >= 9 and body[0] == 1:
            out["gain"] = sv8_gain(struct.unpack_from(">4H", body, 1))
        elif key == b"EI" and body and not out["profile"] and at < found[min(first_audio, len(found) - 1)][3]:
            out["profile"] = body[0] >> 1
        elif key == b"CT":
            sample = varint(body, 0)
            if sample and len(body) >= sample[1] + 4:
                chapters.append((sample[0] * 1000 // out["rate"] if out["rate"] else 0, chapter_title(body[sample[1] + 4:])))
    whole = out["samples"] * 1000 // out["rate"] if out["rate"] else 0
    for i, (begin, title) in enumerate(chapters):
        out["chapters"].append((begin, max(begin, chapters[i + 1][0] if i + 1 < len(chapters) else whole), title))
    out["stream_end"] = stop if why == "end" else None
    # a tag behind a file that was cut may begin inside its last packet
    out["lowest"] = stop if why == "end" or first_audio == len(found) else found[first_audio][1]
    return out


def layout(data, start):
    """The stream at `start`; `lowest` is where a tag at the end may start at the earliest, `stream_end` the end of SE, or None."""
    if data[start:start + 4] == b"MPCK":
        return read_sv8(data, start)
    if data[start:start + 3] == b"MP+" and len(data) > start + 3:
        return read_sv7(data, start)
    raise Refused("AG4_UNSUPPORTED_FORMAT")


def analyze(data):
    import around_audio_reference as around   # the tags at both ends
    start = sum(len(t) for _, t in around.front_tags(data))
    out = layout(data, start)
    end, tags = around.tags_at_end(data, out["lowest"])
    out["end"] = end if out["stream_end"] is None else out["stream_end"]
    out["cut"] = int(out["version"] == 8 and out["stream_end"] is None)
    out["size"] = len(data)
    out["tags"] = [k for k, _ in around.front_tags(data)] + [k for k, _ in tags]
    return out


# ---- the builder

def filler_bits(seed, count):
    """`count` bits, the first of them the most significant of the number."""
    data = bytes((seed * 53 + i * 37 + 11) % 251 for i in range(count // 8 + 1))
    return int.from_bytes(data, "big") >> (8 * len(data) - count)


def build_sv7(frames=(900, 1500, 1211), last=700, gapless=True, rate_index=0, profile=10, gains=(0, 0, 0, 0), minor=0, encoder=115, count=None):
    """`frames`: the lengths in bits; `gains`: title gain, title peak, album gain, album peak as the header holds them; `count`: the number of frames the header claims."""
    head = b"MP+" + bytes([minor << 4 | 7]) + struct.pack("<IIHhHhI", len(frames) if count is None else count, 1 << 30 | 28 << 24 | profile << 20 | rate_index << 16 | 30000,
                                                          gains[1], gains[0], gains[3], gains[2], int(gapless) << 31 | last << 20)
    bits, length = encoder, 8
    for i, n in enumerate(frames):
        bits, length = (bits << 20 | n) << n | filler_bits(i, n), length + 20 + n
    bits, length = bits << 11 | last, length + 11
    pad = -length % 32
    stream = (bits << pad).to_bytes((length + pad) // 8, "big")
    return head + b"".join(stream[i:i + 4][::-1] for i in range(0, len(stream), 4))


def number(value):
    """The code of the sizes."""
    out = bytes([value & 0x7F])
    while value > 0x7F:
        value >>= 7
        out = bytes([value & 0x7F | 0x80]) + out
    return out


def packet(key, payload=b""):
    size = 2 + len(payload)
    for extra in range(1, 10):
        if len(number(size + extra)) == extra:
            return key + number(size + extra) + payload
    raise ValueError(key)


def sh(samples=100000, silence=0, rate_index=0, channels=2, power=3, band=27, version=8):
    body = bytes([version]) + number(samples) + number(silence) + struct.pack(">H", rate_index << 13 | band - 1 << 8 | channels - 1 << 4 | 8 | power)
    return packet(b"SH", struct.pack(">I", crc32(body)) + body)


def rg(title_gain=0, title_peak=0, album_gain=0, album_peak=0, version=1):
    return packet(b"RG", bytes([version]) + struct.pack(">4H", title_gain, title_peak, album_gain, album_peak))


def ei(profile=80):
    return packet(b"EI", bytes([profile << 1, 1, 30, 1]))


def filler(seed, size):
    return bytes((seed * 53 + i * 37 + 11) % 251 for i in range(size))


def ap(seed, size=60):
    return packet(b"AP", filler(seed, size))


def ct(sample, items=(), gain=0, peak=0, tag=None):
    if tag is None:
        body = b"".join(items)
        tag = struct.pack("<IIII", 2000, len(body), len(items), 0xA0000000) + bytes(8) + body if items else b""
    return packet(b"CT", number(sample) + struct.pack(">HH", gain, peak) + tag)


SE = packet(b"SE")
ST = packet(b"ST", b"\x01\x00" + filler(4, 9))


def so(offset, width=6):
    """The offset counts from the first byte of this packet; `width` keeps the packet at one size whatever the offset (leading 0x80 bytes add nothing)."""
    code = number(offset)
    return packet(b"SO", b"\x80" * (width - len(code)) + code)


def build_sv8(head=None, audio=None, behind=(ST,), seek=None, end=SE):
    """MPCK, the packets of `head`, an SO that leads to the first packet behind the audio (or `seek` bytes from itself; False: none), the audio, the packets behind it, SE."""
    head = [sh(), rg(), ei()] if head is None else list(head)
    audio = [ap(i) for i in range(3)] if audio is None else list(audio)
    sound = b"".join(audio)
    if seek is None:
        seek = len(so(0)) + len(sound)
    return b"MPCK" + b"".join(head) + (b"" if seek is False else so(seek)) + sound + b"".join(behind) + end


GAINS8 = dict(title_gain=0x4E8F, title_peak=0x59F5, album_gain=0x3C00, album_peak=0x60C1)   # 78.56 dB, a peak of 0.96 and one of 68813: the examples of the specification


def built():
    """(name, bytes): the files of the vectors."""
    import ape_tag_reference as at
    import around_audio_reference as around
    v1, ape, v2 = around.V1, at.tag_bytes(around.OLD), around.id3v2(b"ID3v2 title")
    title = lambda t: at.item_bytes(b"Title", t)
    p7, p8 = build_sv7(), build_sv8()
    yield "sv8", p8
    yield "sv8_mono_48000", build_sv8([sh(channels=1, rate_index=1), rg(), ei(40)])
    yield "sv8_37800", build_sv8([sh(rate_index=2, channels=16), rg()])
    yield "sv8_32000_silence", build_sv8([sh(samples=50000, silence=1000, rate_index=3), rg(), ei(127)])
    yield "sv8_rate_reserved", build_sv8([sh(rate_index=5), rg(), ei()])
    yield "sv8_no_samples", build_sv8([sh(samples=0), rg(), ei()])
    yield "sv8_only_silence", build_sv8([sh(samples=1000, silence=2000), rg(), ei()])
    yield "sv8_many_samples", build_sv8([sh(samples=(1 << 63) - 1), rg(), ei()])
    yield "sv8_gain", build_sv8([sh(), rg(**GAINS8), ei()])
    yield "sv8_gain_title_only", build_sv8([sh(), rg(title_gain=0x46C8, title_peak=0x5A41), ei()])
    yield "sv8_gain_version_2", build_sv8([sh(), rg(version=2, **GAINS8), ei()])
    yield "sv8_no_gain", build_sv8([sh(), ei()])
    yield "sv8_gain_twice", build_sv8([sh(), rg(**GAINS8), rg(title_gain=1), ei()])
    bad = bytearray(p8)
    bad[8] ^= 1
    yield "sv8_crc", bytes(bad)
    yield "sv8_version_9", build_sv8([sh(version=9), rg()])
    yield "sv8_no_sh", build_sv8([rg(), ei()])
    yield "sv8_sh_behind_audio", build_sv8([rg()], [ap(0), sh()])
    yield "sv8_sh_short", build_sv8([packet(b"SH", b"\0\0\0\0\x08\x01\x00\x1b")])
    yield "sv8_unknown_packet", build_sv8([sh(), packet(b"XY", filler(1, 9)), rg(), ei()])
    yield "sv8_empty_packet", build_sv8([sh(), packet(b"XY"), rg()])
    yield "sv8_no_so", build_sv8(seek=False)
    yield "sv8_so_outside", build_sv8(seek=1 << 40)
    yield "sv8_so_itself", build_sv8(seek=0)
    yield "sv8_so_at_audio", build_sv8(seek=len(so(0)))
    trap = filler(7, 20) + b"ST\x09" + filler(8, 6) + b"SE\x03" + filler(9, 20)   # bytes of the sound that look like the end of a stream
    yield "sv8_so_like_st", build_sv8(audio=[ap(0), packet(b"AP", trap), ap(2)], seek=len(so(0)) + len(ap(0)) + 3 + 20)
    yield "sv8_like_end_in_audio", build_sv8(audio=[ap(0), packet(b"AP", trap), ap(2)])
    yield "sv8_st_in_front", build_sv8([sh(), rg(), ei(), ST], behind=(), seek=False)
    chapters = (ct(0, [at.item_bytes(b"Track", b"1/3"), title(b"One")]), ct(33000, [title("Zwei\u00e9".encode())], 0x4E8F, 0x59F5), ct(90000, [at.item_bytes(b"Track", b"3/3")]))
    yield "sv8_chapters", build_sv8(behind=(ST,) + chapters)
    yield "sv8_chapters_no_so", build_sv8(behind=chapters, seek=False)
    yield "sv8_chapters_and_tags", v2 + build_sv8([sh(), rg(**GAINS8), ei()], behind=(ST,) + chapters) + ape + v1
    yield "sv8_chapters_in_audio", build_sv8(audio=[ap(0), chapters[0], ap(1), chapters[1], ap(2)], behind=(), seek=False)
    yield "sv8_chapter_without_tag", build_sv8(behind=(ST, ct(1000), ct(2000, [title(b"B")])))
    yield "sv8_chapter_order", build_sv8(behind=(ST, ct(50000, [title(b"B")]), ct(1000, [title(b"A")])))
    yield "sv8_chapter_short", build_sv8(behind=(ST, packet(b"CT", b"\x05\0\0"), ct(2000, [title(b"B")])))
    yield "sv8_chapter_tag_damaged", build_sv8(behind=(ST, ct(2000, tag=struct.pack("<IIII", 2000, 99, 2, 0xA0000000) + bytes(8) + title(b"B") + b"\xff" * 12)))
    yield "sv8_chapter_past_the_end", build_sv8(behind=(ST, ct(200000, [title(b"B")])))
    yield "sv8_no_se", build_sv8(end=b"")
    yield "sv8_no_se_and_tags", build_sv8(end=b"") + ape + v1
    yield "sv8_cut", p8[:-40]
    yield "sv8_cut_and_tag", p8[:-40] + ape
    yield "sv8_cut_and_id3v1", p8[:-40] + v1
    yield "sv8_cut_and_tags", v2 + p8[:-40] + ape + v1
    yield "sv8_cut_in_se", p8[:-1]
    yield "sv8_cut_in_se_and_tag", p8[:-1] + ape
    yield "sv8_cut_in_se_and_id3v1", p8[:-1] + v1
    yield "sv8_cut_in_sh", p8[:10]
    yield "sv8_cut_in_ei", p8[:p8.index(b"EI") + 4]
    yield "sv8_cut_in_ei_and_tag", p8[:p8.index(b"EI") + 4] + v1
    yield "sv8_magic_only", b"MPCK"
    yield "sv8_bad_key", build_sv8(audio=[ap(0), b"a!\x05\0\0", ap(1)])
    yield "sv8_size_below_header", build_sv8(audio=[ap(0), b"AP\x02", ap(1)])
    yield "sv8_bad_key_no_so", build_sv8(audio=[ap(0), b"a!\x05\0\0", ap(1)], seek=False)
    yield "sv8_size_below_header_no_so", build_sv8(audio=[ap(0), b"AP\x02", ap(1)], seek=False)
    yield "sv8_bad_key_and_junk", build_sv8(audio=[ap(0), b"a!\x05\0\0", ap(1)]) + filler(9, 50)
    yield "sv8_size_beyond", b"MPCK" + sh() + b"AP" + b"\xff" * 8 + b"\x7f" + filler(1, 40)
    yield "sv8_size_of_10_bytes", b"MPCK" + sh() + b"AP" + b"\x81" * 9 + b"\x01" + filler(1, 40)
    yield "sv8_junk_behind", p8 + filler(9, 50)
    yield "sv8_junk_behind_and_tag", p8 + filler(9, 50) + v1
    like = build_sv8(audio=[ap(0), packet(b"AP", filler(2, 40) + v1)], behind=())
    yield "sv8_audio_like_id3v1", like[:-3] + SE
    yield "sv8_id3v2", v2 + p8
    yield "sv8_all_tags", v2 + p8 + ape + v1
    yield "sv8_small", build_sv8([sh(), rg(**GAINS8), ei()], [ap(0, 20)], (ST, ct(1000, [title(b"Part")])))   # of the callers in tests/abi
    yield "sv8_ape_start", at.tag_bytes(around.START_ITEMS) + p8
    yield "sv7", p7
    yield "sv7_pns_48000", build_sv7(rate_index=1, minor=1)
    yield "sv7_37800", build_sv7(rate_index=2, profile=0)
    yield "sv7_32000", build_sv7(rate_index=3, profile=15)
    yield "sv7_not_gapless", build_sv7(gapless=False, last=0)
    yield "sv7_last_zero", build_sv7(last=0)
    yield "sv7_last_full", build_sv7(last=1152)
    yield "sv7_last_too_long", build_sv7(last=2000)
    yield "sv7_one_frame", build_sv7([400], last=1)
    yield "sv7_empty_frames", build_sv7([0, 0, 0])
    yield "sv7_no_frames", build_sv7([])
    yield "sv7_gain", build_sv7(gains=(-645, 29033, 1234, 40000))
    yield "sv7_gain_one", build_sv7(gains=(0, 0, 7, 0))
    yield "sv7_many_frames", build_sv7(count=0xFFFFFFFF)
    yield "sv7_many_frames_and_id3v1", build_sv7(count=0xFFFFFFFF) + v1
    yield "sv7_version_8", b"MP+\x08" + p7[4:]
    yield "sv7_cut_header", p7[:27]
    yield "sv7_cut_magic", b"MP+"
    yield "sv7_cut", p7[:-60]
    yield "sv7_cut_and_id3v1", p7[:-60] + v1
    yield "sv7_id3v1", p7 + v1
    yield "sv7_ape_id3v1", p7 + ape + v1
    yield "sv7_all_tags", v2 + build_sv7(gains=(-645, 29033, 1234, 40000)) + ape + v1
    yield "sv7_id3v2_odd", v2[:9] + bytes([v2[9] + 1]) + v2[10:] + b"\0" + p7
    yield "sv7_junk_behind", p7 + filler(9, 50)
    # a sound whose last 128 bytes are an ID3v1 tag to who does not walk the frames
    like = build_sv7((900, 1500, 1400))
    like = like[:-128] + v1
    yield "sv7_audio_like_id3v1", like
    yield "sv7_audio_like_id3v1_and_tag", like + v1
    yield "sv7_audio_like_id3v1_and_ape", like + ape


KEYS = ("version", "rate", "channels", "samples", "silence", "profile", "crc", "start", "end", "size", "cut")


def vectors():
    for name, data in built():
        try:
            got = analyze(data)
            text = ";".join("%s=%s" % (k, got[k]) for k in KEYS) + ";gain=" + ",".join("%s:%s" % g for g in got["gain"]) + ";chapters=" + \
                ",".join("%d:%d:%s" % c for c in got["chapters"]) + ";tags=" + ",".join(got["tags"])
        except Refused as r:
            text = r.status
        assert " " not in text, name
        print(name, data.hex(), text)
    return 0


# ---- the selftest

def run(*args, **more):
    return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL, **more)


def selftest():
    failures, count = [], 0

    def check(name, ok, detail=""):
        nonlocal count
        count += 1
        if not ok:
            failures.append(name)
            print("FAIL %s %s" % (name, detail))

    check("crc", crc32(b"123456789") == 0xCBF43926)
    # the SH packet of the example file of the specification
    example = bytes.fromhex("12a5ab620884fac140001b1b")
    check("the SH of the specification", struct.unpack(">I", example[:4])[0] == crc32(example[4:]) == zlib.crc32(example[4:]), example.hex())
    check("its values", {k: read_sh(example)[k] for k in ("crc", "samples", "rate", "channels")} == {"crc": "ok", "samples": 10395840, "rate": 44100, "channels": 2}, read_sh(example))
    check("78.56 dB and 68813", (round(78.56 * 256), round(20 * math.log10(68813) * 256)) == (0x4E8F, 0x60C1))
    gain = dict(sv8_gain((0x4E8F, 0x60C1, 0, 0)))   # 64.82 - 78.56, and 68813 as nearly as 1/256 dB says it
    check("the gain of the specification", gain[GAIN_KEYS[0]] == "-13.74dB" and abs(float(gain[GAIN_KEYS[1]]) * 32768 / 68813 - 1) < 0.00023, gain)
    for value in (0, 127, 128, 16383, 16384, (1 << 63) - 1):
        check("number %d" % value, varint(number(value), 0) == (value, len(number(value))))

    files = dict(built())
    for name, data in files.items():
        try:
            got = analyze(data)
        except Refused as r:
            check(name + " refused", name in ("sv8_version_9", "sv8_no_sh", "sv8_sh_behind_audio", "sv8_sh_short", "sv8_cut_in_sh", "sv8_magic_only", "sv7_version_8", "sv7_cut_header",
                                              "sv7_cut_magic"), r.status)
            continue
        check(name + " bounds", got["start"] < got["end"] <= len(data), got)

    mpcdec, mpcenc, mpcchap, mpc2sv8 = (shutil.which(t) for t in ("mpcdec", "mpcenc", "mpcchap", "mpc2sv8"))
    ffmpeg = shutil.which("ffmpeg") and shutil.which("ffprobe")
    try:
        from mutagen.musepack import Musepack
    except ImportError:
        Musepack = None
    for tool, there in (("mpcdec", mpcdec), ("mpcenc", mpcenc), ("mpcchap", mpcchap), ("mpc2sv8", mpc2sv8), ("ffmpeg", ffmpeg), ("mutagen", Musepack)):
        if not there:
            print("SKIP %s is not there" % tool)

    def compare(name, path, sound=True):
        """The values of a file against every program that is there; `sound`: the frames can be decoded."""
        with open(path, "rb") as f:
            got = analyze(f.read())
        if mpcdec:
            text = run(mpcdec, "-i", path).stderr + run(mpcdec, "-i", path).stdout
            check(name + " mpcdec", "stream version %d" % got["version"] in text and "samplerate: %d Hz" % got["rate"] in text and "channels: %d" % got["channels"] in text
                  and "(%d samples)" % got["samples"] in text, (got, text))
            gains = dict(got["gain"])
            for i, label in enumerate(("track", "album")):
                gain = gains.get(GAIN_KEYS[2 * i])
                line = next((x for x in text.splitlines() if x.startswith(label + " gain")), "")
                if gain:
                    # mpcdec prints the correction to its own reference; the hundredths may be cut off there
                    values = [float(v) for v in line.split(":")[1].replace("dB", "").split("/")]
                    check(name + " mpcdec gain", any(abs(v - float(gain[:-2])) <= 0.011 for v in values), (gain, line))
        if Musepack:
            info = Musepack(path).info
            check(name + " mutagen", (info.version, info.sample_rate, info.channels) == (got["version"], got["rate"], got["channels"]), info.pprint())
            if got["version"] == 8:
                check(name + " mutagen samples", info.samples == got["samples"], info.samples)
            for i, attribute in enumerate(("title_gain", "title_peak", "album_gain", "album_peak")):
                value, mine = getattr(info, attribute, None), dict(got["gain"]).get(GAIN_KEYS[i])
                if mine and i % 2 == 0:
                    check(name + " mutagen " + attribute, abs(value - float(mine[:-2])) <= 0.0051, (value, mine))
                elif mine:   # against 65535 there: the half
                    check(name + " mutagen " + attribute, abs(2 * value - float(mine)) <= 0.0001, (value, mine))
        if ffmpeg:
            r = run("ffprobe", "-v", "error", "-show_streams", "-of", "json", path)
            if got["tags"][:1] == ["ID3V2"] and "Not a Musepack" in r.stderr:   # FFmpeg 8.1; 8.0.1 passes over the tag
                print("note: this FFmpeg does not open %s: it begins with an ID3v2 tag" % name)
                return got
            probe = json.loads(r.stdout or "{}").get("streams")
            check(name + " ffprobe", probe and (int(probe[0]["sample_rate"]), probe[0]["channels"], probe[0]["codec_name"]) == (got["rate"], got["channels"], "musepack%d" % got["version"]), probe)
            if got["version"] == 7 and sound:
                n = json.loads(run("ffprobe", "-v", "error", "-count_packets", "-show_entries", "stream=nb_read_packets", "-of", "json", path).stdout)["streams"][0]["nb_read_packets"]
                with open(path, "rb") as f:
                    data = f.read()
                check(name + " packets", int(n) == struct.unpack_from("<I", data, got["start"] + 4)[0], n)
        return got

    with tempfile.TemporaryDirectory() as d:
        for name in ("sv8", "sv8_mono_48000", "sv8_32000_silence", "sv8_gain", "sv8_gain_title_only", "sv8_unknown_packet", "sv8_no_so", "sv8_chapters_and_tags", "sv8_all_tags", "sv7", "sv7_pns_48000",
                     "sv7_37800", "sv7_32000", "sv7_not_gapless", "sv7_last_zero", "sv7_last_full", "sv7_gain", "sv7_all_tags", "sv7_id3v2_odd"):
            path = os.path.join(d, name + ".mpc")
            with open(path, "wb") as f:
                f.write(files[name])
            compare(name, path)
        if ffmpeg:   # the walk over the frames: the packets of FFmpeg's demuxer
            for name in ("sv7", "sv7_empty_frames", "sv7_audio_like_id3v1"):
                data = files[name]
                ends = sv7_ends(data, 0, struct.unpack_from("<I", data, 4)[0])
                check(name + " walk", max(ends) == len(data), (ends, len(data)))
        if mpcenc and ffmpeg:
            for rate, channels, quality, seconds, tags in ((44100, 2, "standard", 3.0, True), (48000, 2, "radio", 2.0, False), (37800, 2, "extreme", 1.0, True), (32000, 1, "standard", 2.5, False),
                                                           (44100, 1, "insane", 0.02, False), (44100, 2, "thumb", 40, True)):
                name = "mpcenc %d Hz %d ch %s %g s" % (rate, channels, quality, seconds)
                wav, path = os.path.join(d, "a.wav"), os.path.join(d, "a.mpc")
                samples = round(rate * seconds)
                r = run("ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc=0.3*sin(0.05*n)+0.1*random(0):s=%d" % rate, "-af", "atrim=end_sample=%d" % samples, "-ac", str(channels),
                        "-c:a", "pcm_s16le", wav)
                check(name + " source", r.returncode == 0, r.stderr[:200])
                r = run(mpcenc, "--overwrite", "--" + quality, *(["--artist", "Someone", "--tag", "Title=T"] if tags else []), wav, path)
                check(name + " made", r.returncode == 0, r.stderr[-300:])
                got = compare(name, path)
                check(name + " whole", (got["crc"], got["cut"], got["samples"], got["tags"]) == ("ok", 0, samples, ["APE"] if tags else []) and
                      (got["end"] == got["size"]) != tags, got)
                if mpcchap and seconds == 40:
                    ini = os.path.join(d, "c.ini")
                    with open(ini, "w", newline="\n") as f:
                        f.write("[0]\nTitle=First\nArtist=A\n[441000]\nTitle=Second\n[1000000]\nTitle=Third\n")
                    r = run(mpcchap, path, ini)
                    got = compare(name + " with chapters", path)
                    check(name + " chapters", got["chapters"] == [(0, 10000, "First"), (10000, 22675, "Second"), (22675, 40000, "Third")], (got["chapters"], r.stdout, r.stderr))
        elif mpcenc:
            print("SKIP no files of mpcenc without ffmpeg")
        samples = os.environ.get("AG4_MUSEPACK_SAMPLES")
        for path in files_of([samples]) if samples else []:
            name = os.path.basename(path)
            got = compare(name, path)
            check(name + " whole", got["crc"] == "ok" and not got["cut"], got)
            if got["version"] == 7:   # the frames end where the tags begin
                with open(path, "rb") as f:
                    data = f.read()
                check(name + " walk", got["end"] in sv7_ends(data, got["start"], struct.unpack_from("<I", data, got["start"] + 4)[0]), got)
                if mpc2sv8:
                    made = os.path.join(d, "converted.mpc")
                    if os.path.exists(made):
                        os.remove(made)
                    run(mpc2sv8, path, made)
                    new = compare(name + " as SV8", made)
                    check(name + " as SV8", (new["samples"], new["rate"], new["version"]) == (got["samples"], got["rate"], 8), new)
                    for (key, a), (_, b) in zip(got["gain"], new["gain"]):
                        check(name + " gain as SV8", abs(float(a.replace("dB", "")) - float(b.replace("dB", ""))) <= 0.0051, (key, a, b))
    print("%d checks, %d failed" % (count, len(failures)))
    print("FAIL" if failures else "PASS")
    return 1 if failures else 0


def files_of(paths):
    out = []
    for p in paths:
        out += sorted(os.path.join(d, n) for d, _, names in os.walk(p) for n in names if n.lower().endswith(".mpc")) if os.path.isdir(p) else [p]
    return out


def main(argv):
    if "--selftest" in argv:
        return selftest()
    if "--vectors" in argv:
        sys.stdout.reconfigure(newline="\n", encoding="utf-8")
        return vectors()
    paths = [a for a in argv if not a.startswith("--")]
    if not paths:
        print(__doc__)
        return 2
    for p in files_of(paths):
        with open(p, "rb") as f:
            data = f.read()
        try:
            got = analyze(data)
        except Refused as r:
            got = {"status": r.status}
        print(json.dumps({"file": p, **got}) if "--json" in argv else "%s %s" % (p, got))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
