"""An independent reader of MP4-family files (ISO base media, QuickTime, 3GP), written from the digest of the free sources
(docs/formats/mp4-sources.md) and nothing else - not from src/, not from the test builder.  It exists to check the test builder
(tests/support/mp4_builder.hpp) and, later, the library: "a valid file" must not be defined by the library alone (lesson L10).

  python -I tools/check/mp4_reference.py --analyze <file>      the analysis as JSON
  python -I tools/check/mp4_reference.py --selftest <dir>      every exported builder file against the manifest, ffprobe/ffmpeg and mutagen
                                                               (the directory comes from the hidden test [.mp4-builder-export])
  py -3.11 -I tools/check/mp4_reference.py --selftest-write <dir>  writing the tags (step 8a): FFmpeg's files, read back with mutagen, ffprobe
                                                               and FFmpeg (tools/build/mp4-write-selftest.bat)
  py -3.11 -I tools/check/mp4_reference.py --vectors           writes vectors.txt, vectors_8b.txt and vectors_8c.txt of tests/data/mp4_write/

analyze(path) returns a dict:
  file_size, has_ftyp, major_brand, compatible, qt (QuickTime shape), fragmented, problems (a list of strings),
  tracks: [{id, handler, enabled, timescale, media_duration, sample_count, entry_format, data_self, language, edits, tref, ranges (the samples in
            sample order, adjacent ones joined), audio_bytes, codec, rate, channels, bits, oti, asc{...}, ...}],
  tags: [{kind, key, value, lang}], pictures: [{kind, key, type, size, md5}], chapter_sets: [{source, chapters: [{start_ms, title}]}], sidx_refs.
"""
import bisect
import collections
import decimal
import concurrent.futures
import hashlib
import io
import json
import re
import os
import struct
import subprocess
import sys
import threading
import urllib.parse

CONTAINERS = {b"moov", b"trak", b"mdia", b"minf", b"dinf", b"stbl", b"edts", b"tref", b"udta", b"mvex", b"moof", b"traf", b"mfra"}
MAC_ROMAN_LANGUAGES_MAX = 0x400   # a language code below this is a Macintosh code (0x7FFF = unspecified Mac)


class BitReader:
    def __init__(self, data):
        self.data = data
        self.pos = 0   # in bits

    def left(self):
        return len(self.data) * 8 - self.pos

    def read(self, n):
        if n > self.left():
            raise ValueError("ran out of bits")
        v = 0
        for _ in range(n):
            byte = self.data[self.pos >> 3]
            v = (v << 1) | ((byte >> (7 - (self.pos & 7))) & 1)
            self.pos += 1
        return v


def u16(d, p):
    return struct.unpack_from(">H", d, p)[0]


def u32(d, p):
    return struct.unpack_from(">I", d, p)[0]


def u64(d, p):
    return struct.unpack_from(">Q", d, p)[0]


def s32(d, p):
    return struct.unpack_from(">i", d, p)[0]


def s64(d, p):
    return struct.unpack_from(">q", d, p)[0]


def fourcc_text(b):
    return b.decode("latin-1")   # the 0xA9 of "(c)nam" is U+00A9 in Latin-1


# ---------------------------------------------------------------------------------------------------------------------------------------
# Boxes (digest 1)
# ---------------------------------------------------------------------------------------------------------------------------------------

class Box:
    def __init__(self, type_, start, header, end):
        self.type = type_
        self.start = start
        self.header = header
        self.end = end

    @property
    def payload(self):
        return self.start + self.header


def walk(data, start, end, top=False):
    """The boxes in data[start:end]: (Box, problem or None).  A size that does not fit ends the walk."""
    pos = start
    while pos + 8 <= end:
        size = u32(data, pos)
        type_ = bytes(data[pos + 4:pos + 8])
        header = 8
        if size == 1:
            if pos + 16 > end:
                yield None, "64-bit size does not fit at %d" % pos
                return
            size = u64(data, pos + 8)
            header = 16
            if size < 16:
                yield None, "64-bit size below 16 at %d" % pos
                return
        elif size == 0:
            if not top:
                yield None, "size 0 below the top level at %d" % pos
                return
            size = end - pos
        elif size < 8:
            yield None, "box size %d below 8 at %d" % (size, pos)
            return
        if pos + size > end:
            yield None, "box %r at %d runs past its parent (%d > %d)" % (type_, pos, pos + size, end)
            return
        yield Box(type_, pos, header, pos + size), None
        pos += size


def children(data, box, offset=0):
    """The child boxes of `box`, starting `offset` bytes into its payload."""
    out = []
    for b, problem in walk(data, box.payload + offset, box.end):
        if b is not None:
            out.append(b)
    return out


# ---------------------------------------------------------------------------------------------------------------------------------------
# Languages and text
# ---------------------------------------------------------------------------------------------------------------------------------------

def language_label(code):
    """'eng' for a packed ISO 639-2/T code (>= 0x400), 'mac:N' for a Macintosh code (digest 3.4)."""
    if code == 0x7FFF:
        return "mac:unspecified"
    if code < MAC_ROMAN_LANGUAGES_MAX:
        return "mac:%d" % code
    return "".join(chr(((code >> s) & 0x1F) + 0x60) for s in (10, 5, 0))


def decode_text(raw, mac=False):
    if mac:
        return raw.decode("mac_roman")
    if raw[:2] == b"\xfe\xff":
        return raw[2:].decode("utf-16-be")
    return raw.decode("utf-8", "replace")


def decode_c_string(raw):
    """A NUL terminated UTF-8 string, or UTF-16 with a BOM (3GPP asset boxes); returns (text, bytes consumed)."""
    if raw[:2] == b"\xfe\xff":
        i = 2
        while i + 1 < len(raw) and raw[i:i + 2] != b"\x00\x00":
            i += 2
        return raw[2:i].decode("utf-16-be"), min(i + 2, len(raw))
    i = raw.find(b"\x00")
    if i < 0:
        return raw.decode("utf-8", "replace"), len(raw)
    return raw[:i].decode("utf-8", "replace"), i + 1


# ---------------------------------------------------------------------------------------------------------------------------------------
# The AudioSpecificConfig (digest 4.2)
# ---------------------------------------------------------------------------------------------------------------------------------------

ASC_RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350]
GA_AOTS = {1, 2, 3, 4, 6, 7, 17, 19, 20, 21, 22, 23}
EP_AOTS = {17, 19, 20, 21, 22, 23, 24, 25, 26, 27, 39}
CHANNELS_OF_CONFIG = {1: 1, 2: 2, 3: 3, 4: 4, 5: 5, 6: 6, 7: 8}


def asc_aot(r):
    aot = r.read(5)
    if aot == 31:
        aot = 32 + r.read(6)
    return aot


def asc_rate(r):
    index = r.read(4)
    if index == 15:
        return r.read(24)
    if index >= len(ASC_RATES):
        raise ValueError("reserved sampling frequency index %d" % index)
    return ASC_RATES[index]


def parse_pce(r):
    r.read(4)   # element_instance_tag
    r.read(2)   # object_type
    r.read(4)   # sampling_frequency_index
    front, side, back = r.read(4), r.read(4), r.read(4)
    lfe, assoc, coupling = r.read(2), r.read(3), r.read(4)
    if r.read(1):
        r.read(4)
    if r.read(1):
        r.read(4)
    if r.read(1):
        r.read(3)
    channels = 0
    for count in (front, side, back):
        for _ in range(count):
            is_cpe = r.read(1)
            r.read(4)
            channels += 2 if is_cpe else 1
    for _ in range(lfe):
        r.read(4)
    channels += lfe
    for _ in range(assoc):
        r.read(4)
    for _ in range(coupling):
        r.read(5)
    r.pos = (r.pos + 7) & ~7   # byte_alignment() relative to the start of the AudioSpecificConfig
    comment = r.read(8)
    for _ in range(comment):
        r.read(8)
    return channels


def parse_asc(data):
    r = BitReader(data)
    out = {"signalling": "none", "sbr": False, "ps": False}
    aot = asc_aot(r)
    rate = asc_rate(r)
    channel_config = r.read(4)
    out["core_rate"] = rate
    out["channel_config"] = channel_config
    out["out_rate"] = rate
    if aot in (5, 29):
        out["signalling"] = "hierarchical"
        out["sbr"] = True
        out["ps"] = aot == 29
        out["out_rate"] = asc_rate(r)
        aot = asc_aot(r)
        if aot == 22:
            r.read(4)
    out["aot"] = aot
    pce_channels = None
    if aot in GA_AOTS:
        r.read(1)   # frameLengthFlag
        if r.read(1):
            r.read(14)
        extension_flag = r.read(1)
        if channel_config == 0:
            pce_channels = parse_pce(r)
        if aot in (6, 20):
            r.read(3)
        if extension_flag:
            if aot == 22:
                r.read(5 + 11)
            if aot in (17, 19, 20, 23):
                r.read(3)
            r.read(1)
    if aot in EP_AOTS:
        r.read(2)
    if out["signalling"] == "none" and r.left() >= 16:
        save = r.pos
        if r.read(11) == 0x2B7:
            ext_aot = asc_aot(r)
            if ext_aot == 5:
                out["signalling"] = "backward"
                out["sbr"] = bool(r.read(1))
                if out["sbr"]:
                    out["out_rate"] = asc_rate(r)
                    if r.left() >= 12:
                        save2 = r.pos
                        if r.read(11) == 0x548:
                            out["ps"] = bool(r.read(1))
                        else:
                            r.pos = save2
            elif ext_aot == 22:
                out["signalling"] = "backward"
                out["sbr"] = bool(r.read(1))
                if out["sbr"]:
                    out["out_rate"] = asc_rate(r)
                    r.read(4)
        else:
            r.pos = save
    if channel_config == 0:
        out["channels"] = pce_channels if pce_channels is not None else 0
    else:
        out["channels"] = CHANNELS_OF_CONFIG.get(channel_config, 0)
    out["channels_out"] = 2 if out["ps"] else out["channels"]
    return out


# ---------------------------------------------------------------------------------------------------------------------------------------
# Codec configurations
# ---------------------------------------------------------------------------------------------------------------------------------------

def read_length(d, p):
    """The expandable length: 7 bits per byte, bit 7 = another byte follows, at most 4 bytes."""
    v = 0
    for i in range(4):
        b = d[p + i]
        v = (v << 7) | (b & 0x7F)
        if not b & 0x80:
            return v, p + i + 1
    raise ValueError("expandable length longer than 4 bytes")


def parse_esds(d):
    """d = the box payload (version/flags first).  Returns oti, stream_type, buffer, max, avg, asc bytes or None."""
    p = 4
    if d[p] != 0x03:
        raise ValueError("no ES descriptor")
    length, p = read_length(d, p + 1)
    es_end = p + length
    p += 2   # ES_ID
    flags = d[p]
    p += 1
    if flags & 0x80:
        p += 2
    if flags & 0x40:
        p += 1 + d[p]
    if flags & 0x20:
        p += 2
    if d[p] != 0x04:
        raise ValueError("no DecoderConfigDescriptor")
    length, p = read_length(d, p + 1)
    dcd_end = p + length
    oti = d[p]
    stream_type = d[p + 1] >> 2
    buffer = int.from_bytes(d[p + 2:p + 5], "big")
    max_bitrate = u32(d, p + 5)
    avg_bitrate = u32(d, p + 9)
    p += 13
    asc = None
    if p < dcd_end and d[p] == 0x05:
        length, p = read_length(d, p + 1)
        asc = bytes(d[p:p + length])
    return {"oti": oti, "stream_type": stream_type, "buffer": buffer, "max_bitrate": max_bitrate, "avg_bitrate": avg_bitrate, "asc": asc}


AC3_RATES = {0: 48000, 1: 44100, 2: 32000}
AC3_CHANNELS = [2, 1, 2, 3, 3, 4, 4, 5]
DEC3_EXTRA_CHANNELS = [2, 2, 1, 1, 2, 2, 2, 1, 1]   # chan_loc bits 0..8


def parse_dac3(d):
    r = BitReader(d)
    fscod, bsid, bsmod, acmod, lfeon, brc = r.read(2), r.read(5), r.read(3), r.read(3), r.read(1), r.read(5)
    return {"rate": AC3_RATES.get(fscod, 0), "channels": AC3_CHANNELS[acmod] + lfeon, "bsid": bsid, "bit_rate_code": brc}


def parse_dec3(d):
    r = BitReader(d)
    data_rate = r.read(13)
    subs = r.read(3) + 1
    out = {"data_rate": data_rate, "substreams": []}
    for _ in range(subs):
        fscod, bsid = r.read(2), r.read(5)
        r.read(1)
        asvc = r.read(1)
        r.read(3)
        acmod, lfeon = r.read(3), r.read(1)
        r.read(3)
        num_dep = r.read(4)
        chan_loc = r.read(9) if num_dep else (r.read(1) and 0)
        out["substreams"].append({"fscod": fscod, "bsid": bsid, "asvc": asvc, "acmod": acmod, "lfeon": lfeon, "num_dep": num_dep, "chan_loc": chan_loc})
    first = out["substreams"][0]
    out["rate"] = AC3_RATES.get(first["fscod"], 0)
    channels = AC3_CHANNELS[first["acmod"]] + first["lfeon"]
    # chan_loc: 9 bits; the digest lists "0 Lc/Rc ... 8 (MSB) LFE2": bit n of the value (from the least significant bit) is entry n
    for index in range(9):
        if first["chan_loc"] & (1 << index):
            channels += DEC3_EXTRA_CHANNELS[index]
    out["channels"] = channels
    return out


def parse_dops(d):
    out = {"version": d[0], "channels": d[1], "pre_skip": u16(d, 2), "input_rate": u32(d, 4), "gain": struct.unpack_from(">h", d, 8)[0], "family": d[10]}
    if out["family"]:
        out["streams"] = d[11]
        out["coupled"] = d[12]
        out["mapping"] = list(d[13:13 + out["channels"]])
    return out


def parse_streaminfo(b):
    """The 34 bytes of FLAC STREAMINFO: rate(20) channels-1(3) bits-1(5) total(36) at byte 10."""
    v = int.from_bytes(b[10:18], "big")
    return {"rate": v >> 44, "channels": ((v >> 41) & 7) + 1, "bits": ((v >> 36) & 0x1F) + 1, "total": v & 0xFFFFFFFFF}


def parse_dfla(d):
    if d[0] != 0:
        raise ValueError("dfLa version %d" % d[0])
    p = 4
    header = d[p]
    if header & 0x7F != 0:
        raise ValueError("dfLa: the first block is not STREAMINFO")
    length = int.from_bytes(d[p + 1:p + 4], "big")
    return parse_streaminfo(d[p + 4:p + 4 + length])


def parse_alac_cookie(d):
    """d = the 24 bytes of the ALACSpecificConfig."""
    return {"frame_length": u32(d, 0), "compatible_version": d[4], "bits": d[5], "channels": d[9], "max_frame_bytes": u32(d, 12), "avg_bit_rate": u32(d, 16),
            "rate": u32(d, 20)}


MPEG_RATES = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}


def parse_mpeg_header(b):
    """The first four bytes of an MPEG audio frame: version, layer, sampling rate, channels."""
    if len(b) < 4 or b[0] != 0xFF or (b[1] & 0xE0) != 0xE0:
        return None
    version = (b[1] >> 3) & 3
    layer = 4 - ((b[1] >> 1) & 3)
    rate_index = (b[2] >> 2) & 3
    if version == 1 or rate_index == 3 or layer == 4:
        return None
    return {"version": version, "layer": layer, "rate": MPEG_RATES[version][rate_index], "channels": 1 if (b[3] >> 6) == 3 else 2}


# ---------------------------------------------------------------------------------------------------------------------------------------
# Sample entries (digest 4.1)
# ---------------------------------------------------------------------------------------------------------------------------------------

def parse_audio_entry(data, entry, qt, stsd_version=0):
    """entry = Box of the sample entry.  Returns a dict with the codec and what the entry and its configuration say.  The QuickTime layouts of
    version 1 and 2 apply in a QuickTime file, and in any file to an entry of version 1 or 2 in an stsd of version 0 (decision 8, FFmpeg)."""
    d = data
    p = entry.payload
    out = {"format": fourcc_text(entry.type), "problems": []}
    if entry.end - p < 28:
        out["problems"].append("audio entry shorter than 28 bytes")
        return out
    version = u16(d, p + 8)
    if not qt and not (stsd_version == 0 and version in (1, 2)):
        version = 0
    out["entry_version"] = version
    if version == 2:
        # fields after the 8 header bytes: reserved 6, ref 2, version 2, revision 2, vendor 4, always3 2, always16 2, alwaysMinus2 2, always0 2,
        # always65536 4, sizeOfStructOnly 4, rate 8, channels 4, always7F000000 4, constBits 4, flags 4, bytesPerPacket 4, framesPerPacket 4
        base = p + 6 + 2 + 2 + 2 + 4 + 2 + 2 + 2 + 2 + 4
        size_only = u32(d, base)
        rate = struct.unpack_from(">d", d, base + 4)[0]
        channels = u32(d, base + 12)
        bits = u32(d, base + 20)
        flags = u32(d, base + 24)
        out.update({"entry_rate": rate, "entry_channels": channels, "entry_bits": bits, "lpcm_flags": flags})
        child_start = entry.start + size_only
    else:
        out["entry_channels"] = u16(d, p + 16)
        out["entry_bits"] = u16(d, p + 18)
        out["compression_id"] = u16(d, p + 20)
        out["entry_rate"] = u32(d, p + 24) >> 16
        child_start = p + 28
        if version == 1:
            child_start += 16
            out["samples_per_packet"] = u32(d, p + 28)
    kids = []
    if child_start <= entry.end:
        for b, problem in walk(d, child_start, entry.end):
            if b is None:
                break
            kids.append(b)
    out["children"] = [fourcc_text(k.type) if k.type != b"\0\0\0\0" else "<terminator>" for k in kids]
    # `wave` holds the configuration in QuickTime packaging
    flat = []
    for k in kids:
        if k.type == b"wave":
            flat.extend(children(d, k))
        else:
            flat.append(k)
    for k in flat:
        t = k.type
        body = bytes(d[k.payload:k.end])
        if t == b"esds":
            out["esds"] = parse_esds(body)
        elif t == b"alac":
            out["alac"] = parse_alac_cookie(body[4:28])
            if len(body) >= 28 + 24 and body[32:36] == b"chan":
                out["alac_layout_tag"] = u32(body, 40)
        elif t == b"dac3":
            out["dac3"] = parse_dac3(body)
        elif t == b"dec3":
            out["dec3"] = parse_dec3(body)
        elif t == b"dOps":
            out["dops"] = parse_dops(body)
        elif t == b"dfLa":
            out["dfla"] = parse_dfla(body)
        elif t == b"chan":
            out["chan_tag"] = u32(body, 4)
        elif t == b"frma":
            out["frma"] = fourcc_text(body[:4])
    return out


PCM_FORMATS = {"twos", "sowt", "in24", "in32", "raw ", "fl32", "fl64", "lpcm", "NONE"}


def describe_audio(entry_info, first_sample):
    """The codec, rate, channels and bits of an audio track by the digest's priority: the codec configuration first, the entry second."""
    fmt = entry_info["format"]
    out = {"codec": fmt, "rate": entry_info.get("entry_rate", 0), "channels": entry_info.get("entry_channels", 0), "bits": 0, "oti": 0, "has_asc": False}
    if "esds" in entry_info:
        e = entry_info["esds"]
        out["oti"] = e["oti"]
        out["avg_bitrate"] = e["avg_bitrate"]
        if e["asc"] is not None and e["oti"] in (0x40, 0x66, 0x67, 0x68):
            try:
                a = parse_asc(e["asc"])
            except ValueError as ex:
                out["problems"] = ["ASC: %s" % ex]
                return out
            out["has_asc"] = True
            out["asc"] = {"aot": a["aot"], "sbr": a["sbr"], "ps": a["ps"], "core_rate": a["core_rate"], "out_rate": a["out_rate"], "channel_config": a["channel_config"],
                          "channels": a["channels"], "signalling": a["signalling"]}
            out["rate"] = a["out_rate"]
            out["channels"] = a["channels_out"]
            out["bits"] = 0
        elif e["oti"] in (0x69, 0x6B) and first_sample:
            h = parse_mpeg_header(first_sample)
            if h:
                out["rate"], out["channels"], out["layer"] = h["rate"], h["channels"], h["layer"]
            out["bits"] = 0
    elif "alac" in entry_info:
        c = entry_info["alac"]
        if c["compatible_version"] == 0:
            out["rate"], out["channels"], out["bits"] = c["rate"], c["channels"], c["bits"]
    elif "dfla" in entry_info:
        c = entry_info["dfla"]
        out["rate"], out["channels"], out["bits"] = c["rate"], c["channels"], c["bits"]
    elif "dops" in entry_info:
        out["rate"], out["channels"] = 48000, entry_info["dops"]["channels"]
    elif "dac3" in entry_info:
        out["rate"], out["channels"] = entry_info["dac3"]["rate"], entry_info["dac3"]["channels"]
    elif "dec3" in entry_info:
        out["rate"], out["channels"] = entry_info["dec3"]["rate"], entry_info["dec3"]["channels"]
    elif fmt == ".mp3" and first_sample:
        h = parse_mpeg_header(first_sample)
        if h:
            out["rate"], out["channels"] = h["rate"], h["channels"]
    elif fmt in PCM_FORMATS:
        out["bits"] = entry_info.get("entry_bits", 0)
        if entry_info.get("entry_version") == 2:
            out["rate"] = int(entry_info["entry_rate"])
            out["codec"] = fmt
        else:
            out["rate"] = entry_info.get("entry_rate", 0)
    return out


# ---------------------------------------------------------------------------------------------------------------------------------------
# Metadata (digest 6)
# ---------------------------------------------------------------------------------------------------------------------------------------

TEXT_TYPE0_KEYS = {"aART", "cprt", "desc", "ldes", "soal", "soar", "soaa", "sonm", "soco", "sosn", "tvsh", "tvnn", "tven", "keyw", "catg", "purd", "purl", "egid"}


def md5(b):
    return hashlib.md5(bytes(b)).hexdigest()


def format_float(v):
    return repr(float(v))


def utf8_text(raw):
    """A value the format defines as UTF-8 (decisions of 2026-10-15): NULs at the end dropped (3); a UTF-16 byte order mark read as UTF-16 (11);
    bytes that are not UTF-8 read with the default text fallback, Windows-1252 (10; the five bytes code page 1252 leaves undefined are U+FFFD)."""
    raw = bytes(raw)
    if raw[:2] in (b"\xfe\xff", b"\xff\xfe"):
        if len(raw) % 2 == 0:
            while len(raw) >= 4 and raw[-2:] == b"\0\0":
                raw = raw[:-2]
        return raw.decode("utf-16", "replace")
    raw = raw.rstrip(b"\0")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("cp1252", "replace")


def data_value(key, dtype, raw):
    """The canonical text of a `data` atom (see the builder's Tag): text, numbers in decimal, trkn/disk as n/total, binary as hex:."""
    raw = bytes(raw)
    if key == "trkn" and len(raw) >= 6:
        return "%d/%d" % (u16(raw, 2), u16(raw, 4))
    if key == "disk" and len(raw) >= 6:
        return "%d/%d" % (u16(raw, 2), u16(raw, 4))
    if key == "gnre" and len(raw) == 2:
        return str(u16(raw, 0))
    if dtype in (1, 4):
        return utf8_text(raw)
    if dtype in (2, 5):
        if len(raw) % 2 == 0:
            while len(raw) >= 2 and raw[-2:] == b"\0\0":
                raw = raw[:-2]
        return raw.decode("utf-16" if raw[:2] in (b"\xfe\xff", b"\xff\xfe") else "utf-16-be", "replace")
    if dtype == 0 and key == "----":
        # decision 1: a freeform value of type 0 is text when it is UTF-8 without a NUL byte, else binary
        try:
            if b"\0" not in raw:
                return raw.decode("utf-8")
        except UnicodeDecodeError:
            pass
        return "hex:" + raw.hex().upper()
    if dtype == 0 and (key.startswith("©") or key in TEXT_TYPE0_KEYS):
        return utf8_text(raw)
    if dtype == 0 and key != "gnre" and len(raw) in (1, 2, 3, 4, 8) and key in {fourcc_text(t) for t in INT_WIDTHS}:
        return str(int.from_bytes(raw, "big", signed=True))   # the integer items (S3): type 0 leaves the type to the definition of the item
    if dtype in (21, 65, 66, 67, 74) and len(raw) in (1, 2, 3, 4, 8):
        return str(int.from_bytes(raw, "big", signed=True))
    if dtype in (22, 75, 76, 77, 78) and len(raw) in (1, 2, 3, 4, 8):
        return str(int.from_bytes(raw, "big", signed=False))
    if dtype == 23 and len(raw) == 4:
        return format_float(struct.unpack(">f", raw)[0])
    if dtype == 24 and len(raw) == 8:
        return format_float(struct.unpack(">d", raw)[0])
    return "hex:" + raw.hex().upper()


def parse_data_atoms(data, item):
    """The data atoms of an item: [(type code, locale, value bytes)]."""
    out = []
    for b in children(data, item):
        if b.type == b"data" and b.end - b.payload >= 8:
            out.append((int.from_bytes(data[b.payload:b.payload + 4], "big") & 0xFFFFFF, u32(data, b.payload + 4), data[b.payload + 8:b.end]))
    return out


def picture(kind, key, dtype, raw):
    return {"kind": kind, "key": key, "type": dtype, "size": len(raw), "md5": md5(raw)}


def parse_ilst_itunes(data, ilst, tags, pics):
    for item in children(data, ilst):
        key = fourcc_text(item.type)
        if key == "----":
            mean = name = None
            values = []
            for b in children(data, item):
                if b.type == b"mean":
                    mean = data[b.payload + 4:b.end].decode("utf-8", "replace")
                elif b.type == b"name":
                    name = data[b.payload + 4:b.end].decode("utf-8", "replace")
            for dtype, locale, raw in parse_data_atoms(data, item):
                values.append(data_value("----", dtype, raw))
            for v in values:
                tags.append({"kind": "ilst", "key": "----:%s:%s" % (mean, name), "value": v, "lang": ""})
            continue
        for dtype, locale, raw in parse_data_atoms(data, item):
            if key == "covr":
                pics.append(picture("ilst", "covr", dtype, raw))
            else:
                tags.append({"kind": "ilst", "key": key, "value": data_value(key, dtype, raw), "lang": ""})


def parse_keys(data, box):
    count = u32(data, box.payload + 4)
    p = box.payload + 8
    keys = []
    for _ in range(count):
        size = u32(data, p)
        ns = fourcc_text(data[p + 4:p + 8])
        keys.append((ns, bytes(data[p + 8:p + size])))
        p += size
    return keys


def parse_ilst_mdta(data, ilst, keys, tags, pics):
    for item in children(data, ilst):
        index = u32(data, item.start + 4)
        if index < 1 or index > len(keys):
            continue   # an item without a key is opaque
        ns, raw_key = keys[index - 1]
        key = raw_key.decode("latin-1") if ns == "udta" else raw_key.decode("utf-8", "replace")
        for dtype, locale, raw in parse_data_atoms(data, item):
            if key == "com.apple.quicktime.artwork":
                pics.append(picture("mdta", key, dtype, raw))
            else:
                tags.append({"kind": "mdta", "key": key, "value": data_value(key, dtype, raw), "lang": ""})


def parse_id3v2_text_frames(raw):
    """A small reader of an ID3v2.3/2.4 tag: the text frames {frame id: text}."""
    if raw[:3] != b"ID3":
        return []
    major = raw[3]
    size = (raw[6] << 21) | (raw[7] << 14) | (raw[8] << 7) | raw[9]
    p = 10
    end = 10 + size
    frames = []
    while p + 10 <= end and raw[p] != 0:
        fid = raw[p:p + 4].decode("latin-1")
        if major == 4:
            fsize = (raw[p + 4] << 21) | (raw[p + 5] << 14) | (raw[p + 6] << 7) | raw[p + 7]
        else:
            fsize = u32(raw, p + 4)
        body = raw[p + 10:p + 10 + fsize]
        if fid.startswith("T") and body:
            enc = body[0]
            text = body[1:].decode({0: "latin-1", 1: "utf-16", 2: "utf-16-be", 3: "utf-8"}.get(enc, "latin-1"))
            frames.append((fid, text.rstrip("\x00")))
        p += 10 + fsize
    return frames


def fills_with_boxes(data, start, end):
    for b, problem in walk(data, start, end):
        if b is None:
            return False
        start = b.end
    return start == end


def parse_meta(data, meta, tags, pics):
    """A `meta` box in either form (digest 6.2): the QuickTime form has no version/flags, the ISO form has; with `hdlr` in neither place the form
    in which the children fill the box, if exactly one does (decision 7 of 2026-10-15)."""
    p = meta.payload
    if meta.end - p >= 8 and bytes(data[p + 4:p + 8]) == b"hdlr":
        offset = 0
    elif meta.end - p >= 12 and bytes(data[p:p + 4]) == b"\0\0\0\0" and bytes(data[p + 8:p + 12]) == b"hdlr":
        offset = 4
    else:
        qt = fills_with_boxes(data, p, meta.end)
        iso = meta.end - p >= 4 and fills_with_boxes(data, p + 4, meta.end)
        if qt == iso:
            return "meta without a recognisable hdlr", None
        offset = 4 if iso else 0
    kids = children(data, meta, offset)
    handler = None
    keys = []
    for k in kids:
        if k.type == b"hdlr":
            handler = fourcc_text(data[k.payload + 8:k.payload + 12])
        elif k.type == b"keys":
            keys = parse_keys(data, k)
    for k in kids:
        if k.type == b"ilst":
            if handler == "mdta":
                parse_ilst_mdta(data, k, keys, tags, pics)
            else:
                parse_ilst_itunes(data, k, tags, pics)
        elif k.type == b"ID32":
            lang = language_label(u16(data, k.payload + 4))
            for fid, text in parse_id3v2_text_frames(data[k.payload + 6:k.end]):
                tags.append({"kind": "id32", "key": fid, "value": text, "lang": lang})
    return None, handler


def parse_udta(data, udta, tags, pics, chapter_sets, problems):
    for k in children(data, udta):
        t = k.type
        raw = bytes(data[k.payload:k.end])
        if t[0] == 0xA9:
            p = 0
            while p + 4 <= len(raw):
                size = u16(raw, p)   # the length of the text alone (QTFF "User data text strings and language codes"), not of the record
                lang = u16(raw, p + 2)
                if p + 4 + size > len(raw):
                    break
                text_raw = raw[p + 4:p + 4 + size]
                mac = lang < MAC_ROMAN_LANGUAGES_MAX or lang == 0x7FFF
                tags.append({"kind": "udta", "key": fourcc_text(t), "value": decode_text(text_raw, mac=mac), "lang": language_label(lang)})
                p += 4 + size
        elif t == b"meta":
            problem, handler = parse_meta(data, k, tags, pics)
            if problem:
                problems.append(problem)
        elif t == b"chpl":
            def fills(reserved):
                q = 8 if reserved else 4
                if len(raw) < q + 1:
                    return False
                n = raw[q]
                q += 1
                for _ in range(n):
                    if len(raw) - q < 9 or raw[q + 8] > len(raw) - q - 9:
                        return False
                    q += 9 + raw[q + 8]
                return q == len(raw)
            reserved = raw[0] != 0
            if not fills(reserved) and fills(not reserved):
                reserved = not reserved
            p = 8 if reserved else 4
            count = raw[p]
            p += 1
            chapters = []
            for _ in range(count):
                start = u64(raw, p)
                length = raw[p + 8]
                title = raw[p + 9:p + 9 + length].decode("utf-8", "replace")
                chapters.append({"start_ms": start // 10000, "title": title})
                p += 9 + length
            chapter_sets.append({"source": "chpl", "chapters": chapters})
        elif t in (b"titl", b"dscp", b"cprt", b"perf", b"auth", b"gnre", b"coll"):
            lang = language_label(u16(raw, 4))
            text, _ = decode_c_string(raw[6:])
            tags.append({"kind": "3gpp", "key": fourcc_text(t), "value": text, "lang": lang})
        elif t == b"albm":
            lang = language_label(u16(raw, 4))
            text, used = decode_c_string(raw[6:])
            tags.append({"kind": "3gpp", "key": "albm", "value": text, "lang": lang})
            if 6 + used < len(raw):
                tags.append({"kind": "3gpp", "key": "albm.track", "value": str(raw[6 + used]), "lang": lang})
        elif t == b"yrrc":
            tags.append({"kind": "3gpp", "key": "yrrc", "value": str(u16(raw, 4)), "lang": ""})
        elif t == b"urat":
            tags.append({"kind": "3gpp", "key": "urat", "value": str(raw[7]), "lang": ""})
        elif t == b"kywd":
            lang = language_label(u16(raw, 4))
            count = raw[6]
            p = 7
            for _ in range(count):
                size = raw[p]
                text, _ = decode_c_string(raw[p + 1:p + 1 + size])
                tags.append({"kind": "3gpp", "key": "kywd", "value": text, "lang": lang})
                p += 1 + size
        elif t == b"loci":
            lang = language_label(u16(raw, 4))
            text, _ = decode_c_string(raw[6:])
            tags.append({"kind": "3gpp", "key": "loci", "value": text, "lang": lang})
        elif t == b"thmb":
            pics.append({"kind": "3gpp", "key": "thmb", "type": -1, "size": len(raw) - 8, "md5": md5(raw[8:])})
        elif t == b"rtng":
            lang = language_label(u16(raw, 12))
            text, _ = decode_c_string(raw[14:])
            tags.append({"kind": "3gpp", "key": "rtng", "value": text, "lang": lang})
        elif t == b"clsf":
            lang = language_label(u16(raw, 10))
            text, _ = decode_c_string(raw[12:])
            tags.append({"kind": "3gpp", "key": "clsf", "value": text, "lang": lang})


# ---------------------------------------------------------------------------------------------------------------------------------------
# The file
# ---------------------------------------------------------------------------------------------------------------------------------------

def join_ranges(pairs):
    out = []
    for offset, size in pairs:
        if size == 0:
            continue
        if out and out[-1][0] + out[-1][1] == offset:
            out[-1][1] += size
        else:
            out.append([offset, size])
    return out


def parse_stbl(data, stbl, problems):
    """The sample table of a track: {sizes, durations, offsets of the samples, tables seen}."""
    tables = {}
    for k in children(data, stbl):
        tables[k.type] = k
    out = {"samples": [], "entries": [], "problems": [], "stsd_version": 0}
    stsd = tables.get(b"stsd")
    if stsd is not None:
        out["stsd_version"] = data[stsd.payload]
        count = u32(data, stsd.payload + 4)
        p = stsd.payload + 8
        for b, problem in walk(data, p, stsd.end):
            if b is None:
                break
            out["entries"].append(b)
    # sizes
    sizes = []
    if b"stsz" in tables:
        b = tables[b"stsz"]
        constant = u32(data, b.payload + 4)
        count = u32(data, b.payload + 8)
        if constant:
            sizes = [constant] * count
        else:
            sizes = list(struct.unpack_from(">%dI" % count, data, b.payload + 12))
    elif b"stz2" in tables:
        b = tables[b"stz2"]
        field = data[b.payload + 7]
        count = u32(data, b.payload + 8)
        p = b.payload + 12
        if field == 4:
            for i in range(count):
                byte = data[p + i // 2]
                sizes.append((byte >> 4) if i % 2 == 0 else (byte & 0xF))
        elif field == 8:
            sizes = list(data[p:p + count])
        elif field == 16:
            sizes = list(struct.unpack_from(">%dH" % count, data, p))
        elif field == 32:   # not defined; read as the sizes of stsz (decision 6 of 2026-10-15, as FFmpeg)
            sizes = list(struct.unpack_from(">%dI" % count, data, p))
        else:
            out["problems"].append("stz2 field size %d" % field)
    # durations
    durations = []
    if b"stts" in tables:
        b = tables[b"stts"]
        for i in range(u32(data, b.payload + 4)):
            n, delta = struct.unpack_from(">II", data, b.payload + 8 + 8 * i)
            durations.extend([delta] * n)
    # chunk offsets
    offsets = []
    if b"stco" in tables:
        b = tables[b"stco"]
        offsets = list(struct.unpack_from(">%dI" % u32(data, b.payload + 4), data, b.payload + 8))
    elif b"co64" in tables:
        b = tables[b"co64"]
        offsets = list(struct.unpack_from(">%dQ" % u32(data, b.payload + 4), data, b.payload + 8))
    # sample -> chunk
    runs = []
    if b"stsc" in tables:
        b = tables[b"stsc"]
        for i in range(u32(data, b.payload + 4)):
            runs.append(struct.unpack_from(">III", data, b.payload + 8 + 12 * i))
    sample_offsets = []
    index = 0
    for c, offset in enumerate(offsets):
        chunk_no = c + 1
        per_chunk = 0
        for first, n, desc in runs:
            if first <= chunk_no:
                per_chunk = n
        at = offset
        for _ in range(per_chunk):
            if index >= len(sizes):
                break
            sample_offsets.append(at)
            at += sizes[index]
            index += 1
    if len(sample_offsets) != len(sizes):
        out["problems"].append("%d samples located, %d sizes" % (len(sample_offsets), len(sizes)))
    if durations and len(durations) != len(sizes):
        out["problems"].append("stts has %d samples, stsz %d" % (len(durations), len(sizes)))
    out["sizes"] = sizes
    out["durations"] = durations
    out["offsets"] = sample_offsets
    out["has_roll"] = b"sgpd" in tables and b"sbgp" in tables
    return out


def parse_track(data, trak, qt, problems):
    t = {"problems": [], "edits": [], "tref": {}, "samples": []}
    kids = {k.type: k for k in children(data, trak)}
    tkhd = kids.get(b"tkhd")
    if tkhd is None:
        problems.append("trak without tkhd")
        return None
    version = data[tkhd.payload]
    flags = int.from_bytes(data[tkhd.payload + 1:tkhd.payload + 4], "big")
    t["enabled"] = bool(flags & 1)
    t["id"] = u32(data, tkhd.payload + (12 if version == 0 else 20))
    if b"edts" in kids:
        for e in children(data, kids[b"edts"]):
            if e.type == b"elst":
                ver = data[e.payload]
                count = u32(data, e.payload + 4)
                p = e.payload + 8
                for _ in range(count):
                    if ver == 0:
                        dur, mt, rate = struct.unpack_from(">IiI", data, p)
                        p += 12
                    else:
                        dur, mt, rate = struct.unpack_from(">QqI", data, p)
                        p += 20
                    t["edits"].append([dur, mt, rate])
    if b"tref" in kids:
        for r in children(data, kids[b"tref"]):
            n = (r.end - r.payload) // 4
            t["tref"][fourcc_text(r.type)] = list(struct.unpack_from(">%dI" % n, data, r.payload))
    mdia = kids.get(b"mdia")
    if mdia is None:
        problems.append("trak without mdia")
        return None
    m = {k.type: k for k in children(data, mdia)}
    mdhd = m[b"mdhd"]
    ver = data[mdhd.payload]
    if ver == 0:
        t["timescale"], t["media_duration_header"] = struct.unpack_from(">II", data, mdhd.payload + 12)
        lang = u16(data, mdhd.payload + 20)
    else:
        t["timescale"] = u32(data, mdhd.payload + 20)
        t["media_duration_header"] = u64(data, mdhd.payload + 24)
        lang = u16(data, mdhd.payload + 32)
    t["language"] = language_label(lang)
    hdlr = m.get(b"hdlr")
    t["handler"] = fourcc_text(data[hdlr.payload + 8:hdlr.payload + 12]) if hdlr else ""
    t["data_self"] = True
    t["roll"] = False
    t["stsd_version"] = 0
    minf = m.get(b"minf")
    t["stbl"] = None
    if minf is not None:
        mk = {k.type: k for k in children(data, minf)}
        if b"dinf" in mk:
            for d in children(data, mk[b"dinf"]):
                if d.type == b"dref":
                    n = u32(data, d.payload + 4)
                    for e, _ in walk(data, d.payload + 8, d.end):
                        if e is None:
                            break
                        if not (int.from_bytes(data[e.payload:e.payload + 4], "big") & 1):
                            t["data_self"] = False
        if b"stbl" in mk:
            t["stbl"] = parse_stbl(data, mk[b"stbl"], problems)
            t["roll"] = t["stbl"]["has_roll"]
            t["stsd_version"] = t["stbl"]["stsd_version"]
    t["extra"] = [k for k in children(data, trak) if k.type in (b"udta", b"meta")]
    return t


def analyze(path):
    with open(path, "rb") as f:
        data = f.read()
    out = {"file_size": len(data), "has_ftyp": False, "major_brand": "", "compatible": [], "qt": False, "fragmented": False, "problems": [], "tracks": [], "tags": [],
           "pictures": [], "chapter_sets": [], "sidx_refs": []}
    problems = out["problems"]
    tops = []
    start = 0
    while data[start:start + 3] == b"ID3" and len(data) - start >= 10:   # decision 5: the ID3v2 tags in front of the first box
        size = (data[start + 6] << 21) | (data[start + 7] << 14) | (data[start + 8] << 7) | data[start + 9]
        start += 10 + size + (10 if data[start + 5] & 0x10 else 0)
    out["boxes_start"] = start
    for b, problem in walk(data, start, len(data), top=True):
        if b is None:
            problems.append(problem)
            break
        tops.append(b)
    types = [b.type for b in tops]
    if tops and tops[0].type == b"ftyp":
        b = tops[0]
        out["has_ftyp"] = True
        out["major_brand"] = fourcc_text(data[b.payload:b.payload + 4])
        out["compatible"] = [fourcc_text(data[p:p + 4]) for p in range(b.payload + 8, b.end - 3, 4) if bytes(data[p:p + 4]) != b"\0\0\0\0"]
    out["qt"] = out["major_brand"] == "qt  " or "qt  " in out["compatible"]
    moovs = [b for b in tops if b.type == b"moov"]
    if len(moovs) != 1:
        problems.append("%d moov boxes" % len(moovs))
        if not moovs:
            return out
    moov = moovs[0]
    mk = children(data, moov)
    track_boxes = [k for k in mk if k.type == b"trak"]
    trex = {}
    mvex_present = False
    mehd = None
    for k in mk:
        if k.type == b"mvex":
            mvex_present = True
            for e in children(data, k):
                if e.type == b"trex":
                    tid, di, dd, ds, df = struct.unpack_from(">IIIII", data, e.payload + 4)
                    trex[tid] = {"duration": dd, "size": ds, "flags": df}
                elif e.type == b"mehd":
                    mehd = u32(data, e.payload + 4) if data[e.payload] == 0 else u64(data, e.payload + 4)
    out["fragmented"] = mvex_present or any(b.type == b"moof" for b in tops)
    tracks = []
    for tb in track_boxes:
        t = parse_track(data, tb, out["qt"], problems)
        if t is not None:
            tracks.append(t)
    # metadata of moov, of the tracks and of the file
    chapter_sets = out["chapter_sets"]
    for k in mk:
        if k.type == b"udta":
            parse_udta(data, k, out["tags"], out["pictures"], chapter_sets, problems)
        elif k.type == b"meta":
            problem, handler = parse_meta(data, k, out["tags"], out["pictures"])
            if problem:
                problems.append(problem)
    for t, tb in zip(tracks, [x for x in track_boxes]):
        for k in t["extra"]:
            if k.type == b"udta":
                parse_udta(data, k, out["tags"], out["pictures"], chapter_sets, problems)
            elif k.type == b"meta":
                problem, handler = parse_meta(data, k, out["tags"], out["pictures"])
                if problem:
                    problems.append(problem)
    for b in tops:
        if b.type == b"meta":
            problem, handler = parse_meta(data, b, out["tags"], out["pictures"])
            if problem:
                problems.append(problem)
        elif b.type == b"sidx":
            ver = data[b.payload]
            p = b.payload + 4 + 8 + (8 if ver == 0 else 16) + 2
            count = u16(data, p)
            p += 2
            for _ in range(count):
                word = u32(data, p)
                out["sidx_refs"].append(word & 0x7FFFFFFF)
                p += 12
    # the samples: tables, or the fragments
    by_id = {}
    for t in tracks:
        by_id[t["id"]] = t
        t["sample_list"] = []   # (offset, size, duration)
        if t["stbl"] is not None and not out["fragmented"]:
            st = t["stbl"]
            problems.extend(["track %d: %s" % (t["id"], p) for p in st["problems"]])
            durations = st["durations"] or [0] * len(st["sizes"])
            t["sample_list"] = list(zip(st["offsets"], st["sizes"], durations))
    if out["fragmented"]:
        prev_end = None
        next_time = {}   # per track: the decode time behind the last sample (decision 4a: a tfdt sets it for its traf)
        timeline_end = {}
        for b in tops:
            if b.type != b"moof":
                continue
            if prev_end is None:
                prev_end = b.start
            for tf in children(data, b):
                if tf.type != b"traf":
                    continue
                parts = children(data, tf)
                tfhd = [x for x in parts if x.type == b"tfhd"][0]
                flags = int.from_bytes(data[tfhd.payload + 1:tfhd.payload + 4], "big")
                tid = u32(data, tfhd.payload + 4)
                p = tfhd.payload + 8
                base = None
                if flags & 0x1:
                    base = u64(data, p)
                    p += 8
                if flags & 0x2:
                    p += 4
                default_duration = default_size = default_flags = None
                if flags & 0x8:
                    default_duration = u32(data, p)
                    p += 4
                if flags & 0x10:
                    default_size = u32(data, p)
                    p += 4
                if flags & 0x20:
                    default_flags = u32(data, p)
                    p += 4
                if base is None:
                    base = b.start if flags & 0x20000 else prev_end
                trex_t = trex.get(tid, {"duration": 0, "size": 0, "flags": 0})
                if default_duration is None:
                    default_duration = trex_t["duration"]
                if default_size is None:
                    default_size = trex_t["size"]
                t = by_id.get(tid)
                if t is None:
                    problems.append("traf for unknown track %d" % tid)
                    continue
                tfdt = [x for x in parts if x.type == b"tfdt"]
                if tid not in next_time:
                    next_time[tid] = sum(d for _, _, d in t["sample_list"])
                    timeline_end[tid] = next_time[tid]
                if tfdt:
                    x = tfdt[0]
                    next_time[tid] = u32(data, x.payload + 4) if data[x.payload] == 0 else u64(data, x.payload + 4)
                run_end = None
                for r in parts:
                    if r.type != b"trun":
                        continue
                    rflags = int.from_bytes(data[r.payload + 1:r.payload + 4], "big")
                    count = u32(data, r.payload + 4)
                    p = r.payload + 8
                    data_offset = None
                    if rflags & 0x1:
                        data_offset = s32(data, p)
                        p += 4
                    if rflags & 0x4:
                        p += 4
                    at = base + data_offset if data_offset is not None else (run_end if run_end is not None else base)
                    for _ in range(count):
                        dur, size = default_duration, default_size
                        if rflags & 0x100:
                            dur = u32(data, p)
                            p += 4
                        if rflags & 0x200:
                            size = u32(data, p)
                            p += 4
                        if rflags & 0x400:
                            p += 4
                        if rflags & 0x800:
                            p += 4
                        t["sample_list"].append((at, size, dur))
                        at += size
                        next_time[tid] += dur
                        timeline_end[tid] = max(timeline_end[tid], next_time[tid])
                    run_end = at
                    prev_end = at
    # the properties
    for t in tracks:
        sl = t["sample_list"]
        t["sample_count"] = len(sl)
        t["media_duration"] = sum(d for _, _, d in sl)
        if out["fragmented"] and t["id"] in timeline_end:   # decision 4a: the end of the timeline (equal to the sum without tfdt)
            t["media_duration"] = timeline_end[t["id"]]
        t["audio_bytes"] = sum(s for _, s, _ in sl)
        t["ranges"] = join_ranges([(o, s) for o, s, _ in sl]) if t["data_self"] else []
        t["entry_format"] = ""
        if t["stbl"] and t["stbl"]["entries"]:
            entry = t["stbl"]["entries"][0]
            t["entry_format"] = fourcc_text(entry.type)
            if t["handler"] == "soun":
                info = parse_audio_entry(data, entry, out["qt"], t["stsd_version"])
                first = bytes(data[sl[0][0]:sl[0][0] + 4]) if sl and t["data_self"] else b""
                t["entry"] = info
                t.update(describe_audio(info, first))
            else:
                t["codec"] = t["entry_format"]
    # the chapter track (digest 7.1): the first enabled track with `tref chap` names a text track
    for t in tracks:
        if t["enabled"] and "chap" in t["tref"]:
            target = by_id.get(t["tref"]["chap"][0])
            if target is not None and target["data_self"]:
                chapters = []
                start = 0
                for offset, size, dur in target["sample_list"]:
                    raw = data[offset:offset + size]
                    length = u16(raw, 0)
                    text = decode_text(raw[2:2 + length])
                    chapters.append({"start_ms": start * 1000 // target["timescale"], "title": text})
                    start += dur
                chapter_sets.append({"source": "track", "chapters": chapters})
            break
    for t in tracks:
        for key in ("stbl", "extra", "sample_list", "samples"):
            t.pop(key, None)
        if "entry" in t:
            e = t["entry"]
            t["entry"] = {k: v for k, v in e.items() if k not in ("esds",)} | ({"esds": {k: v for k, v in e["esds"].items() if k != "asc"}} if "esds" in e else {})
    out["tracks"] = tracks
    out["mehd"] = mehd
    return out


# ---------------------------------------------------------------------------------------------------------------------------------------
# The self test: reference against the manifest, ffprobe/ffmpeg and mutagen
# ---------------------------------------------------------------------------------------------------------------------------------------

def tool_available(name):
    return subprocess.run(["where.exe" if os.name == "nt" else "which", name], capture_output=True).returncode == 0


def run_ffprobe(path):
    # -v warning: FFmpeg reports a text record whose size field is wrong only as a warning ("overread end of atom"), see compare_ffprobe
    result = subprocess.run(["ffprobe", "-v", "warning", "-show_format", "-show_streams", "-show_chapters", "-of", "json", path], capture_output=True)
    try:
        return json.loads(result.stdout.decode("utf-8", "replace")), result.stderr.decode("utf-8", "replace")
    except ValueError:
        pass
    # ffprobe prints "{" and fails for streams it cannot open (the decoder refuses the configuration): the demuxer's view is in the log
    info = subprocess.run(["ffprobe", "-v", "info", "-i", path], capture_output=True)
    return None, info.stderr.decode("utf-8", "replace")


def ffmpeg_decode_md5(path, stream_index, fmt):
    result = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:%d" % stream_index, "-f", fmt, "-"], capture_output=True)
    if result.returncode != 0:
        return None, result.stderr.decode("utf-8", "replace").strip()
    return hashlib.md5(result.stdout).hexdigest(), ""


# ffprobe's names for the iTunes/QuickTime items (FFmpeg's mov demuxer maps them to its generic keys; the conventions of a tool, not of the
# digest).  Items outside this table are not compared with ffprobe.
FFPROBE_KEYS = {"©nam": "title", "©ART": "artist", "aART": "album_artist", "©alb": "album", "©wrt": "composer", "©day": "date",
                "©gen": "genre", "©cmt": "comment", "©too": "encoder", "©grp": "grouping", "©lyr": "lyrics", "cprt": "copyright",
                "desc": "description", "trkn": "track", "disk": "disc", "soal": "sort_album", "tvsh": "show"}
FFPROBE_CODECS = {"alac": "alac", "fLaC": "flac", "Opus": "opus", "ac-3": "ac3", "ec-3": "eac3", "twos": "pcm_s16be", "sowt": "pcm_s16le", "in24": "pcm_s24be",
                  "in32": "pcm_s32be", "fl32": "pcm_f32be", "raw ": "pcm_u8", ".mp3": "mp3"}

MUTAGEN_TEXT_KEYS = {"©nam", "©ART", "aART", "©alb", "©wrt", "©day", "©gen", "©cmt", "©too", "©grp", "©lyr", "cprt",
                     "desc"}


def norm(tag):
    lang = tag["lang"] if tag["kind"] in ("udta", "3gpp", "id32") else ""
    return (tag["kind"], tag["key"], tag["value"], lang)


def compare_reference(ref, m, problems):
    """(a) the reference reader against the manifest of the builder."""
    for key in ("major_brand", "has_ftyp", "fragmented", "file_size"):
        if ref[key] != m[key]:
            problems.append("reference %s %r != manifest %r" % (key, ref[key], m[key]))
    for p in ref["problems"]:
        problems.append("reference problem: " + p)
    if len(ref["tracks"]) != len(m["tracks"]):
        problems.append("reference tracks %d != %d" % (len(ref["tracks"]), len(m["tracks"])))
        return
    for i, (rt, mt) in enumerate(zip(ref["tracks"], m["tracks"])):
        w = "track %d: " % mt["id"]
        for key in ("id", "handler", "timescale", "media_duration", "sample_count", "enabled", "entry_format", "data_self", "audio_bytes"):
            if rt.get(key) != mt[key]:
                problems.append(w + "reference %s %r != manifest %r" % (key, rt.get(key), mt[key]))
        if [list(r) for r in rt["ranges"]] != mt["ranges"]:
            problems.append(w + "reference ranges %s != manifest %s" % (rt["ranges"][:4], mt["ranges"][:4]))
        if [list(e) for e in rt["edits"]] != [list(e) for e in mt["edits"]]:
            problems.append(w + "reference edits %r != manifest %r" % (rt["edits"], mt["edits"]))
        if rt["tref"] != mt["tref"]:
            problems.append(w + "reference tref %r != manifest %r" % (rt["tref"], mt["tref"]))
        e = mt["expect"]
        if e["codec"]:
            if rt.get("codec") != e["codec"]:
                problems.append(w + "reference codec %r != %r" % (rt.get("codec"), e["codec"]))
            for key in ("rate", "channels"):
                if rt.get(key) != e[key]:
                    problems.append(w + "reference %s %r != manifest %r" % (key, rt.get(key), e[key]))
            if e["bits"] and rt.get("bits") != e["bits"]:
                problems.append(w + "reference bits %r != manifest %r" % (rt.get("bits"), e["bits"]))
            if e["oti"] and rt.get("oti") != e["oti"]:
                problems.append(w + "reference oti %r != manifest %r" % (rt.get("oti"), e["oti"]))
            if e["has_asc"]:
                a = rt.get("asc", {})
                want = e["asc"]
                for key in ("aot", "sbr", "ps", "core_rate", "out_rate", "channel_config", "channels", "signalling"):
                    if a.get(key) != want[key]:
                        problems.append(w + "reference asc %s %r != manifest %r" % (key, a.get(key), want[key]))
    if sorted(map(norm, ref["tags"])) != sorted(map(norm, m["tags"])):
        r = sorted(map(norm, ref["tags"]))
        w = sorted(map(norm, m["tags"]))
        problems.append("reference tags differ: only in reference %s; only in manifest %s" % ([x for x in r if x not in w][:4], [x for x in w if x not in r][:4]))
    key = lambda p: (p["kind"], p["key"], p["type"], p["size"], p["md5"])
    if sorted(map(key, ref["pictures"])) != sorted(map(key, m["pictures"])):
        problems.append("reference pictures %s != manifest %s" % (sorted(map(key, ref["pictures"])), sorted(map(key, m["pictures"]))))
    rs = sorted(ref["chapter_sets"], key=lambda s: s["source"])
    ms = sorted(m["chapter_sets"], key=lambda s: s["source"])
    if rs != ms:
        problems.append("reference chapters %r != manifest %r" % (rs, ms))
    if ref["sidx_refs"] != m["sidx_refs"]:
        problems.append("reference sidx %r != manifest %r" % (ref["sidx_refs"], m["sidx_refs"]))


def presented_seconds(track, movie_timescale):
    """What a player presents of a track, in seconds: the edits (movie timescale) when there are any, else the media duration."""
    if track["edits"] and movie_timescale:
        return sum(e[0] for e in track["edits"]) / movie_timescale
    return track["media_duration"] / track["timescale"] if track["timescale"] else 0.0


def compare_tools(path, ref, m, problems, notes, tool):
    """(b) ffprobe/ffmpeg and (c) mutagen against the manifest (and the reference where the manifest is silent)."""
    if tool == "ffprobe":
        compare_ffprobe(path, ref, m, problems, notes)
    else:
        compare_mutagen(path, ref, m, problems, notes)


def ffprobe_codec_name(e):
    if e["codec"] == "mp4a":
        if e["oti"] in (0x69, 0x6B):
            return "mp3"
        if e["has_asc"] and e["asc"]["aot"] in (32, 33, 34):
            return "mp3on4"   # FFmpeg's name for Layer-1/2/3 in AOT form
        return "aac"
    if e["codec"] == "twos" and e["bits"] == 8:
        return "pcm_s8"
    if e["codec"] == "lpcm":
        return None   # the sample format is in the decode check (the md5 proves the byte order)
    return FFPROBE_CODECS.get(e["codec"])


def compare_ffprobe(path, ref, m, problems, notes):
    probe, log = run_ffprobe(path)
    # FFmpeg clamps a text record whose size is too large and shows (nearly) the right text, but it warns: no builder file may provoke these.
    # Other overreads are not about udta text (the narrow integers of tvsn/tves in ilst_data_types.m4a are deliberate).
    for marker in ("overread end of atom '[169]", "UDTA parsing failed"):
        if marker in log:
            problems.append("ffprobe warns %r" % marker)
    audio_tracks = [(i, t) for i, t in enumerate(m["tracks"]) if t["handler"] == "soun"]
    if probe is None:
        # FFmpeg's AAC decoder opens only the 13 table sampling frequencies: for an explicit rate ffprobe prints "{" and fails.  Exception, by
        # design: only the rate the demuxer parsed from the AudioSpecificConfig (in the log) is compared.
        notes.append("ffprobe cannot open the stream (decoder limit), demuxer view only")
        for i, t in audio_tracks[:1]:
            e = t["expect"]
            if e["rate"] and ("%d Hz" % e["rate"]) not in log:
                problems.append("ffprobe log lacks %d Hz" % e["rate"])
        return
    streams = probe["streams"]
    audio = [s for s in streams if s.get("codec_type") == "audio"]
    if len(audio) != len(audio_tracks):
        problems.append("ffprobe audio streams %d != %d" % (len(audio), len(audio_tracks)))
    movie_timescale = m.get("movie_timescale", 0)
    for (i, mt), s in zip(audio_tracks, audio):
        e = mt["expect"]
        w = "ffprobe track %d: " % mt["id"]
        if int(s.get("sample_rate", 0)) != e["rate"]:
            problems.append(w + "rate %s != %d" % (s.get("sample_rate"), e["rate"]))
        want_channels = e["channels"]
        dec3 = ref["tracks"][i].get("entry", {}).get("dec3") if i < len(ref["tracks"]) else None
        if dec3 and dec3["substreams"][0]["num_dep"]:
            # The builder writes only the independent syncframe; FFmpeg takes the channel count from the frame, which does not know the dependent
            # substream's channels (chan_loc of dec3).  The independent substream's count is what ffprobe can show.
            first = dec3["substreams"][0]
            want_channels = AC3_CHANNELS[first["acmod"]] + first["lfeon"]
        if int(s.get("channels", 0)) != want_channels:
            problems.append(w + "channels %s != %d" % (s.get("channels"), want_channels))
        want = ffprobe_codec_name(e)
        if want and s.get("codec_name") != want:
            problems.append(w + "codec %s != %s" % (s.get("codec_name"), want))
        # decoded samples: the md5 of the output against the builder's known samples
        if e["decoded_format"]:
            digest, error = ffmpeg_decode_md5(path, s["index"], e["decoded_format"])
            if digest is None:
                problems.append(w + "ffmpeg cannot decode: " + error.splitlines()[-1] if error else w + "ffmpeg cannot decode")
            elif digest != e["decoded_md5"]:
                problems.append(w + "decoded md5 %s != %s (%s)" % (digest, e["decoded_md5"], e["decoded_format"]))
    # the duration: the longest presented track (the edit list is honoured); a fragmented file by the sum of its fragments
    if m["tracks"] and max(len(t["edits"]) for t in m["tracks"]) <= 1:
        # (A file with several edits is not compared: FFmpeg turns a leading empty edit into a start offset and derives the duration its own way.)
        expected = max(presented_seconds(t, movie_timescale) for t in m["tracks"])
        got = float(probe["format"].get("duration", 0))
        if abs(got - expected) > 0.003:
            problems.append("ffprobe duration %.6f != %.6f" % (got, expected))
    # pictures: the covers become attached-picture streams
    attached = [s for s in streams if s.get("disposition", {}).get("attached_pic")]
    # FFmpeg attaches only covr data of the types 13 (JPEG), 14 (PNG) and 27 (BMP); a cover of type 0 (implicit) is dropped
    expected_pictures = [p for p in m["pictures"] if p["kind"] in ("ilst", "mdta") and p["type"] in (13, 14, 27)]
    if len(attached) != len(expected_pictures):
        problems.append("ffprobe pictures %d != %d" % (len(attached), len(expected_pictures)))
    # tags: FFmpeg's names (the table above); only keys that exactly one item of the manifest provides are compared
    tags = {}
    for source in [probe["format"]] + audio:
        for k, v in source.get("tags", {}).items():
            tags.setdefault(k.lower(), v)
    by_ffname = {}
    for t in m["tags"]:
        if t["kind"] in ("ilst", "udta") and t["key"] in FFPROBE_KEYS:
            by_ffname.setdefault(FFPROBE_KEYS[t["key"]], []).append(t)
    for ffname, items in by_ffname.items():
        if len(items) != 1 or not items[0].get("ffprobe", True):
            continue   # several values or several sources of the same name: FFmpeg's merging is its own convention
        want = items[0]["value"]
        if items[0]["key"] in ("trkn", "disk") and want.endswith("/0"):
            want = want[:-2]   # FFmpeg shows "N" and not "N/0" when the total is unknown
        got = tags.get(ffname)
        if got != want:
            problems.append("ffprobe tag %s %r != %r" % (ffname, got, want))
    # the first udta string of an item with a packed ISO language: FFmpeg also shows it as "<name>-<language>" (it reads one string per item and
    # ignores the further ones; a wrong size field of a later string shows as the warning above)
    seen_udta = set()
    for t in m["tags"]:
        if t["kind"] != "udta" or t["key"] in seen_udta:
            continue
        seen_udta.add(t["key"])
        if t["key"] in FFPROBE_KEYS and t.get("ffprobe", True) and len(t["lang"]) == 3 and t["lang"].isalpha() and t["lang"] != "und":
            ffname = "%s-%s" % (FFPROBE_KEYS[t["key"]], t["lang"])
            got = tags.get(ffname)
            if got != t["value"]:
                problems.append("ffprobe tag %s %r != %r" % (ffname, got, t["value"]))
    for t in m["tags"]:
        if t["kind"] == "mdta" and t.get("ffprobe", True) and t["key"].startswith("com.apple.quicktime.") and t["key"] not in ("com.apple.quicktime.artwork", "com.apple.quicktime.rating.user"):
            got = tags.get(t["key"].lower())   # the keys come lower-cased from the loop above
            if got != t["value"]:
                problems.append("ffprobe tag %s %r != %r" % (t["key"], got, t["value"]))
    # chapters
    sets = m["chapter_sets"]
    if "chapters" in m.get("ffprobe_skip", []):
        notes.append("ffprobe chapters not compared (see the manifest note)")
    elif len(sets) == 1:
        got = [(round(float(c["start_time"]) * 1000), c.get("tags", {}).get("title")) for c in probe.get("chapters", [])]
        want = [(c["start_ms"], c["title"]) for c in sets[0]["chapters"]]
        if "utf16" in m["name"]:
            # FFmpeg 8.1 reads one byte too many of a UTF-16 chapter sample: the title ends in the low byte of the next sample's length word
            got = [(start, title.rstrip("".join(chr(i) for i in range(32))) if title else title) for start, title in got]
        if got != want:
            problems.append("ffprobe chapters %r != %r" % (got, want))
    elif not sets and probe.get("chapters"):
        problems.append("ffprobe finds chapters %r that the manifest does not have" % [c.get("tags") for c in probe["chapters"]])


def as_list(v):
    return v if isinstance(v, (list, tuple)) else [v]


def compare_mutagen(path, ref, m, problems, notes):
    from mutagen import mp4
    from mutagen._constants import GENRES
    info = None
    tags = None
    with open(path, "rb") as f:
        atoms = mp4.Atoms(f)
        try:
            info = mp4.MP4Info(atoms, f)
        except (mp4.MP4StreamInfoError, mp4.MP4NoTrackError) as ex:
            notes.append("mutagen info unavailable: %s" % ex)
        try:
            tags = mp4.MP4Tags(atoms, f)
        except mp4.MP4MetadataError:
            tags = None   # no moov/udta/meta/ilst: mutagen has no tags to show
        chapters = mp4.MP4Chapters(atoms, f) if mp4.MP4Chapters._can_load(atoms) else None
    first_audio = next((t for t in m["tracks"] if t["handler"] == "soun"), None)
    if info is not None and first_audio is not None:
        e = first_audio["expect"]
        w = "mutagen: "
        # mutagen's length is the media duration of the first soun track: it ignores edits and has none for a fragmented file
        if not m["fragmented"] and first_audio["timescale"]:
            want = first_audio["media_duration"] / first_audio["timescale"]
            if abs(info.length - want) > 0.0005:
                problems.append(w + "length %.6f != %.6f" % (info.length, want))
        if e["codec"] in ("mp4a", "alac", "fLaC", "Opus", "ac-3", "ec-3") and info.codec:
            if not info.codec.startswith(e["codec"]):
                problems.append(w + "codec %s !~ %s" % (info.codec, e["codec"]))
        if e["codec"] in ("alac", "fLaC", "Opus", "ac-3") or (e["codec"] == "mp4a" and e["oti"] == 0x40 and e["has_asc"]):
            # channels: the codec configuration where mutagen reads it (ASC, ALAC cookie, dac3), else the entry field
            if e["codec"] == "mp4a" and e["asc"]["ps"]:
                pass   # mutagen reports the channel configuration of the core, not the two channels PS produces
            elif e["codec"] in ("fLaC", "Opus"):
                pass   # mutagen reads only the entry for these: the builder writes the real channel count there as well
            elif info.channels != e["channels"]:
                problems.append(w + "channels %d != %d" % (info.channels, e["channels"]))
    if info is not None and first_audio is not None:
        e = first_audio["expect"]
        w = "mutagen: "
        rt = ref["tracks"][m["tracks"].index(first_audio)]
        if e["codec"] in ("alac", "Opus", "ac-3"):
            if info.sample_rate != e["rate"]:
                problems.append(w + "sample rate %d != %d" % (info.sample_rate, e["rate"]))
        if e["codec"] == "alac" and info.bits_per_sample != e["bits"]:
            problems.append(w + "bits %d != %d" % (info.bits_per_sample, e["bits"]))
        # (mutagen looks for esds only as a direct child of the entry, not inside the QuickTime `wave` atom: then it has no configuration to show)
        if e["codec"] == "mp4a" and e["oti"] == 0x40 and e["has_asc"] and "esds" in rt["entry"]["children"]:
            # mutagen: the extension rate with SBR signalled, the core rate otherwise (it cannot tell implicit SBR: then the entry's rate)
            asc = e["asc"]
            want_rate = asc["out_rate"] if asc["sbr"] else asc["core_rate"]
            if info.sample_rate != want_rate:
                problems.append(w + "sample rate %d != %d" % (info.sample_rate, want_rate))
            if info.bitrate != rt.get("avg_bitrate"):
                problems.append(w + "bitrate %d != esds avgBitrate %r" % (info.bitrate, rt.get("avg_bitrate")))
            if info.codec != "mp4a.%X.%d" % (e["oti"], asc["aot"]):
                problems.append(w + "codec %s != mp4a.%X.%d" % (info.codec, e["oti"], asc["aot"]))
    # the iTunes items (moov/udta/meta/ilst only: that is where mutagen looks)
    wanted_any = any(t["kind"] == "ilst" and t.get("mutagen", True) for t in m["tags"]) or any(p["kind"] == "ilst" for p in m["pictures"])
    if tags is None and wanted_any:
        problems.append("mutagen finds no iTunes metadata")
    if tags is not None:
        wanted = {}
        for t in m["tags"]:
            if t["kind"] == "ilst" and t.get("mutagen", True):
                if t["key"].startswith("----:") and not t["key"].isascii():
                    continue   # mutagen decodes the mean and name of a freeform item as Latin-1, not UTF-8
                wanted.setdefault(t["key"], []).append(t["value"])
        for key, values in wanted.items():
            if key in MUTAGEN_TEXT_KEYS:
                if tags.get(key) != values:
                    problems.append("mutagen %r %r != %r" % (key, tags.get(key), values))
            elif key in ("trkn", "disk"):
                got = ["%d/%d" % tuple(x) for x in tags.get(key, [])]
                if got != values:
                    problems.append("mutagen %s %r != %r" % (key, got, values))
            elif key.startswith("----:"):
                got = [bytes(x).decode("utf-8") for x in tags.get(key, [])]
                if got != values:
                    problems.append("mutagen %s %r != %r" % (key, got, values))
            elif key in ("tmpo", "stik", "rtng", "tvsn", "tves", "plID", "akID"):
                got = [str(int(x)) for x in as_list(tags.get(key, []))]
                if got != values:
                    problems.append("mutagen %s %r != %r" % (key, got, values))
            elif key in ("cpil", "pgap"):
                got = [str(int(bool(x))) for x in as_list(tags.get(key, []))]
                if got != values:
                    problems.append("mutagen %s %r != %r" % (key, got, values))
            elif key == "gnre":
                # mutagen turns the ID3v1 index (value - 1) into the genre text
                want = [GENRES[int(v) - 1] for v in values]
                if tags.get("©gen") != want:
                    problems.append("mutagen gnre -> %r != %r" % (tags.get("©gen"), want))
        # the covers
        pictures = [p for p in m["pictures"] if p["kind"] == "ilst"]
        covers = tags.get("covr", [])
        if len(covers) != len(pictures):
            problems.append("mutagen covr %d != %d" % (len(covers), len(pictures)))
        else:
            for cover, p in zip(covers, pictures):
                if md5(bytes(cover)) != p["md5"]:
                    problems.append("mutagen covr md5 differs")
    # chapters of the Nero chpl box
    sets = [s for s in m["chapter_sets"] if s["source"] == "chpl"]
    if sets:
        if chapters is None:
            problems.append("mutagen finds no chapters")
        else:
            got = [(round(c.start * 1000), c.title) for c in chapters]
            want = [(c["start_ms"], c["title"]) for c in sets[0]["chapters"]]
            if got != want:
                if m["name"].endswith("chpl_v0.m4b"):
                    # mutagen always skips four reserved bytes (digest section 9, question 8), FFmpeg only when the version is not 0: the version 0 layout
                    # without them is read by FFmpeg and by the reference, not by mutagen.  Not a builder error.
                    notes.append("mutagen chpl version 0: skips four reserved bytes (known difference)")
                else:
                    problems.append("mutagen chapters %r != %r" % (got, want))
    elif chapters is not None and len(chapters):
        problems.append("mutagen finds chapters the manifest does not have")


def selftest(directory):
    with open(os.path.join(directory, "manifest.json"), encoding="utf-8") as f:
        files = json.load(f)["files"]
    have_ffprobe = tool_available("ffprobe") and tool_available("ffmpeg")
    try:
        import mutagen  # noqa: F401
        have_mutagen = True
    except ImportError:
        have_mutagen = False
    notes = []
    if not have_ffprobe:
        notes.append("SKIP ffprobe/ffmpeg: not found on the PATH")
    if not have_mutagen:
        notes.append("SKIP mutagen: not installed")
    rows = []
    failures = 0
    for m in files:
        path = os.path.join(directory, m["name"])
        problems = []
        readers = ["reference"]
        try:
            ref = analyze(path)
        except Exception as ex:   # a reader error is a finding, not a crash
            rows.append((m["name"], "reference", "FAIL", ["reference raised %s: %s" % (type(ex).__name__, ex)]))
            failures += 1
            continue
        compare_reference(ref, m, problems)
        file_notes = []
        if have_ffprobe and m["ffprobe_ok"]:
            readers.append("ffprobe")
            try:
                compare_tools(path, ref, m, problems, file_notes, "ffprobe")
            except Exception as ex:
                problems.append("ffprobe check raised %s: %s" % (type(ex).__name__, ex))
        if have_mutagen and m["mutagen_ok"]:
            readers.append("mutagen")
            try:
                compare_tools(path, ref, m, problems, file_notes, "mutagen")
            except Exception as ex:
                problems.append("mutagen check raised %s: %s" % (type(ex).__name__, ex))
        failures += 1 if problems else 0
        rows.append((m["name"], "+".join(readers), "FAIL" if problems else "PASS", problems + (["(" + "; ".join(file_notes) + ")"] if file_notes and not problems else [])))
    print("%-4s %-46s %-24s %s" % ("", "file", "readers", "note"))
    for name, readers, result, problems in rows:
        print("%-4s %-46s %-24s %s" % (result, name, readers, "; ".join(problems)))
    for note in notes:
        print(note)
    print("all %d files agree" % len(rows) if failures == 0 else "%d of %d files differ" % (failures, len(rows)))
    return 0 if failures == 0 else 1


# ---------------------------------------------------------------------------------------------------------------------------------------
# Writing (step 8a): the reference for writing the tags of MP4 files.  Written from docs/formats/mp4-write.md,
# the rules S1 to S12 of docs/formats/mp4-write.md and the digest, never from the library.  The tags around the boxes
# (S13) and pictures are not covered.
#
#   ilst_item(key, values)                      one item box; values = [(type, bytes)], one per `data` atom
#   apply_ilst_changes(ilst, changes)           (new ilst box or None, message codes); raises Refused
#   plan_mp4(data, ilst_path, new_ilst, padding, max_padding)   (new file, "in-place" | "rebuild"); raises Refused
#   positions(data)                             [(path of a table, [absolute file positions])]
#
# A change is a tuple:
#   ("add",)  ("remove",)                       the tag (ag4_add_tag, ag4_remove_tag)
#   ("field", number, str or None)              ag4_set_tag_field / ag4_remove_tag_field; number = AG4_FIELD_*
#   ("set", key, str)  ("set_bytes", key, bytes)  ag4_set_item_text / ag4_set_item_bytes
#   ("append", index, str)  ("replace", index, str)  ("remove_item", index)
# index = the rank of a `data` atom over all items of the ilst as read, counted from 0; an atom made by a call takes the next number.
#
# Message codes (the C++ texts do not exist yet):
#   info:composer-com, info:encoder-enc, info:genre-gnre     the companion item went with the field (S2, M4)
#   info:hollow-item          an item without a data atom was written anew
#   info:unchanged            the changes leave the ilst as it was read
#   info:empty-not-written    a new tag that holds nothing
#   info:ilst-in-quicktime    a new ilst in a QuickTime file (M6); given by mp4_messages, not by apply_ilst_changes
#   warning:further-values    a set by key changed the first of several values
#   warning:pair-unreadable   a change of one half of trkn or disk over a value that is no pair of numbers: the other half is empty
#   warning:gapless           the encoder delay and padding for gapless playback stood in iTunSMPB, which this save changes (S14)
# ---------------------------------------------------------------------------------------------------------------------------------------

class Refused(Exception):
    def __init__(self, status, detail=""):
        Exception.__init__(self, "%s: %s" % (status, detail))
        self.status = status
        self.detail = detail


def mp4_box(type4, payload, header=8):
    if header == 16:
        return struct.pack(">I4sQ", 1, type4, 16 + len(payload)) + payload
    return struct.pack(">I4s", 8 + len(payload), type4) + payload


def data_atom(type_, value, locale=0):
    return mp4_box(b"data", struct.pack(">II", type_, locale) + value)


def parse_key(key):
    """S1: (type, mean bytes or None, name bytes or None) of a key; AG4_INVALID_ARGUMENT for a key of another form."""
    bad = Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
    if key.startswith("----:"):
        mean, colon, name = key[5:].partition(":")
        if not colon or not mean or not name:
            raise bad
        return b"----", mean.encode("utf-8"), name.encode("utf-8")
    if len(key) == 10 and key.startswith("0x") and all(c in "0123456789abcdefABCDEF" for c in key[2:]):
        type4 = bytes.fromhex(key[2:])
    elif len(key) == 4 and all(" " <= c <= "~" or c == "©" for c in key):
        type4 = key.encode("latin-1")
    else:
        raise bad
    if type4 in (b"----", b"free", b"skip"):
        raise bad
    return type4, None, None


def ilst_item(key, values):
    """One item box of an ilst: values = [(type code, value bytes)], one per `data` atom."""
    type4, mean, name = parse_key(key)
    head = b""
    if type4 == b"----":
        head = mp4_box(b"mean", bytes(4) + mean) + mp4_box(b"name", bytes(4) + name)
    return mp4_box(type4, head + b"".join(data_atom(t, v) for t, v in values))


# S3: the integer items and the width of a new one (type 21, big endian); gnre is 2 bytes of type 0
INT_WIDTHS = {b"cpil": 1, b"pgap": 1, b"pcst": 1, b"hdvd": 1, b"shwm": 1, b"stik": 1, b"rtng": 1, b"akID": 1,
              b"tmpo": 2, b"\xa9mvi": 2, b"\xa9mvc": 2, b"gnre": 2,
              b"tvsn": 4, b"tves": 4, b"cnID": 4, b"geID": 4, b"atID": 4, b"sfID": 4, b"cmID": 4, b"plID": 8}
# the integer types of the digest, 6.4: whether signed, and the widths
INT_TYPES = {21: (True, (1, 2, 3, 4, 8)), 22: (False, (1, 2, 3, 4)), 65: (True, (1,)), 66: (True, (2,)), 67: (True, (4,)), 74: (True, (8,)),
             75: (False, (1,)), 76: (False, (2,)), 77: (False, (4,)), 78: (False, (8,))}
PAIR_SIZES = {b"trkn": 8, b"disk": 6}


class Atom:
    def __init__(self, ident, type_, locale, value, header=8, raw=None):
        self.ident, self.type, self.locale, self.value, self.header, self.raw = ident, type_, locale, value, header, raw

    def bytes(self):
        if self.raw is not None:
            return self.raw
        return mp4_box(b"data", struct.pack(">II", self.type, self.locale) + self.value, self.header)

    def set(self, type_, value):
        if type_ != self.type or value != self.value:
            self.type, self.value, self.raw = type_, value, None


class Item:
    """An item box: its type, its children (Atom objects and the raw bytes of everything else) and, for `----`, mean and name."""
    def __init__(self, type4, header, kids, mean=None, name=None, raw=None):
        self.type, self.header, self.kids, self.mean, self.name, self.raw = type4, header, kids, mean, name, raw
        self.tail = b""           # up to 7 zeros behind the last child: they stay last

    @property
    def atoms(self):
        return [k for k in self.kids if isinstance(k, Atom)]

    def is_key(self, key_id):
        type4, mean, name = key_id
        return self.type == type4 and (type4 != b"----" or (self.mean == mean and self.name == name))

    def bytes(self):
        if self.type in (b"free", b"skip"):
            return self.raw
        body = b"".join(k.bytes() if isinstance(k, Atom) else k for k in self.kids) + self.tail
        return mp4_box(self.type, body, self.header)


def strict_boxes(data, start, end):
    """[(type, start, header, end)] tiling data[start:end]; up to 7 zero bytes may follow.  None: damaged."""
    out = []
    pos = start
    while end - pos >= 8:
        size = u32(data, pos)
        header = 8
        if size == 1:
            if end - pos < 16:
                return None
            size, header = u64(data, pos + 8), 16
        if size < header or pos + size > end:
            return None
        out.append((bytes(data[pos + 4:pos + 8]), pos, header, pos + size))
        pos += size
    if any(data[pos:end]):
        return None
    return out, pos


def parse_ilst(box):
    """(header length, items, trailing bytes) of an ilst box, or None when it is damaged."""
    top = strict_boxes(box, 0, len(box))
    if top is None or len(top[0]) != 1 or top[0][0][0] != b"ilst":
        return None
    header = top[0][0][2]
    inner = strict_boxes(box, header, len(box))
    if inner is None:
        return None
    items = []
    ident = 0
    for type4, start, head, end in inner[0]:
        if type4 in (b"free", b"skip"):
            items.append(Item(type4, head, [], raw=bytes(box[start:end])))
            continue
        kids_boxes = strict_boxes(box, start + head, end)
        if kids_boxes is None:
            return None
        item = Item(type4, head, [])
        for kt, ks, kh, ke in kids_boxes[0]:
            if kt == b"data":
                if ke - ks - kh < 8:
                    return None
                item.kids.append(Atom(ident, u32(box, ks + kh) & 0xFFFFFF, u32(box, ks + kh + 4), bytes(box[ks + kh + 8:ke]), kh, bytes(box[ks:ke])))
                ident += 1
                continue
            if kt == b"mean" and ke - ks - kh >= 4:
                item.mean = bytes(box[ks + kh + 4:ke])
            if kt == b"name" and ke - ks - kh >= 4:
                item.name = bytes(box[ks + kh + 4:ke])
            item.kids.append(bytes(box[ks:ke]))
        if kids_boxes[1] < end:
            item.tail = bytes(box[kids_boxes[1]:end])
        items.append(item)
    return header, items, bytes(box[inner[1]:])


def parse_number(text, signed, width):
    body = text[1:] if signed and text.startswith("-") else text
    if not body or any(c not in "0123456789" for c in body):
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "number %r" % text)
    v = int(text)
    bits = 8 * width
    low, high = (-(1 << (bits - 1)), (1 << (bits - 1)) - 1) if signed else (0, (1 << bits) - 1)
    if not low <= v <= high:
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "number %r in %d bytes" % (text, width))
    return v.to_bytes(width, "big", signed=signed)


def parse_part(text):
    """A half of trkn/disk: None for "", else 0 to 65535."""
    if text == "":
        return None
    if any(c not in "0123456789" for c in text) or int(text) > 0xFFFF:
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "number %r" % text)
    return int(text)


def stored_pair(atom):
    """[number, total] of the value of trkn or disk (None: empty), or None when it is no pair: the numbers of type 0, the text "n" or "n/total", an integer."""
    v = atom.value
    if atom.type == 0:
        return [u16(v, 2) or None, u16(v, 4) or None] if len(v) >= 6 else None
    if atom.type == 1:
        parts = v.rstrip(b"\0").split(b"/")
        if len(parts) > 2 or any(not p or len(p) > 5 or any(c not in b"0123456789" for c in p) or int(p) > 0xFFFF for p in parts):
            return None
        return [int(parts[0]) or None, (int(parts[1]) or None) if len(parts) == 2 else None]
    if len(v) in INT_TYPES.get(atom.type, (False, ()))[1]:
        n = int.from_bytes(v, "big", signed=INT_TYPES[atom.type][0])
        return [n or None, None] if 0 <= n <= 0xFFFF else None
    return None


def pair_value(type4, number, total):
    v = struct.pack(">HHH", 0, number or 0, total or 0)
    return v + bytes(PAIR_SIZES[type4] - 6)


def encode_text(type4, text, existing):
    """(type, value) of a text given for an item of type `type4`; existing: the Atom it replaces, or None."""
    if type4 in PAIR_SIZES:
        number, slash, total = text.partition("/")
        if "/" in total:
            raise Refused("AG4_INVALID_ARGUMENT", "a second slash")
        number, total = parse_part(number), parse_part(total) if slash else None
        if number is None or (slash and total is None):
            raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "%r" % text)
        return 0, pair_value(type4, number, total)
    # An item stored as an integer stays one, under any key: its type and width.  Type 0 states no type, so that readers take the value of an integer
    # item for binary data (all but gnre): 21 in the same width.
    if existing is not None and len(existing.value) in INT_TYPES.get(existing.type, (False, ()))[1]:
        return existing.type, parse_number(text, INT_TYPES[existing.type][0], len(existing.value))
    if type4 == b"gnre":
        return 0, parse_number(text, False, 2)
    if type4 in INT_WIDTHS:
        width = INT_WIDTHS[type4]
        if existing is not None and existing.type == 0 and len(existing.value) in INT_TYPES[21][1]:
            width = len(existing.value)
        return 21, parse_number(text, True, width)
    return 1, text.encode("utf-8")


FIELD_KEYS = {1: ("©nam",), 2: ("©ART",), 3: ("©alb",), 4: ("aART",), 5: ("©wrt", "©com"), 6: ("©gen", "gnre"), 7: ("©day",), 8: ("©day",),
              13: ("©cmt",), 14: ("©lyr",), 15: ("cprt",), 16: ("©too", "©enc"), 17: ("tmpo",), 18: ("----:com.apple.iTunes:ISRC",), 19: ("cpil",),
              21: ("----:com.apple.iTunes:replaygain_track_gain",), 22: ("----:com.apple.iTunes:replaygain_album_gain",)}
COMPANION_INFO = {"©com": "info:composer-com", "©enc": "info:encoder-enc", "gnre": "info:genre-gnre"}
PAIR_FIELDS = {9: (b"trkn", 0), 10: (b"trkn", 1), 11: (b"disk", 0), 12: (b"disk", 1)}
RATING_FIELD = 20


def is_text_atom(item, atom):
    if item.type in PAIR_SIZES or item.type in INT_WIDTHS or item.type == b"covr":
        return False
    if atom.type in (1, 2, 4, 5):
        return True
    return atom.type == 0 and not data_value(fourcc_text(item.type), atom.type, atom.value).startswith("hex:")


class Ilst:
    def __init__(self, items):
        self.items = items
        self.next_ident = sum(len(i.atoms) for i in items)
        self.removed = set()     # atoms taken away by ("remove_item",)
        self.messages = []

    def message(self, code):
        if code not in self.messages:
            self.messages.append(code)

    def new_atom(self, type_, value):
        self.next_ident += 1
        return Atom(self.next_ident - 1, type_, 0, value)

    def of_key(self, key_id):
        return [i for i in self.items if i.is_key(key_id)]

    def find(self, ident):
        for item in self.items:
            for atom in item.atoms:
                if atom.ident == ident:
                    return item, atom
        if ident in self.removed or not 0 <= ident < self.next_ident:
            raise Refused("AG4_NOT_FOUND", "item %d" % ident)
        return None, None   # a field change of this set removed it: a text call is refused, a removal finds nothing left to do (as in a Vorbis comment)

    def drop_atom(self, item, atom):
        item.kids.remove(atom)
        if not item.atoms:
            self.items.remove(item)

    def make_item(self, key_id, type_, value):
        type4, mean, name = key_id
        kids = []
        if type4 == b"----":
            kids = [mp4_box(b"mean", bytes(4) + mean), mp4_box(b"name", bytes(4) + name)]
        item = Item(type4, 8, kids, mean, name)
        item.kids.append(self.new_atom(type_, value))
        self.items.append(item)

    def clear_hollow(self, item):
        """An item without a value is written anew: mutagen and FFmpeg read no `data` atom behind other boxes.  `mean` and `name` are the key of a `----` item."""
        if item.type != b"----" and (item.kids or item.tail):
            item.kids.clear()
            item.tail = b""
            self.message("info:hollow-item")

    def set_value(self, key_id, encode):
        """The first value of the key changes; encode(existing atom or None) -> (type, value).  Returns (item, atom)."""
        boxes = self.of_key(key_id)
        for item in boxes:
            if item.atoms:
                atom = item.atoms[0]
                atom.set(*encode(atom))
                return item, atom
        type_, value = encode(None)
        if boxes:
            self.clear_hollow(boxes[0])
            boxes[0].kids.append(self.new_atom(type_, value))
            return boxes[0], boxes[0].atoms[0]
        self.make_item(key_id, type_, value)
        return self.items[-1], self.items[-1].atoms[0]

    def keep_only(self, key_id, item, atom):
        """A field holds one value: every other box of the key and every other data atom of `item` goes."""
        for other in self.of_key(key_id):
            if other is not item:
                self.items.remove(other)
        item.kids = [k for k in item.kids if not isinstance(k, Atom) or k is atom]

    def remove_key(self, key_id):
        boxes = self.of_key(key_id)
        for item in boxes:
            self.items.remove(item)
        return bool(boxes)

    def field_batch(self, batch):
        """Consecutive field changes: a later edit of a field replaces the earlier one at the place of the first; Year and Date are one slot."""
        slots = {}
        for number, value in batch:
            if number == RATING_FIELD:
                raise Refused("AG4_UNSUPPORTED", "rating")
            if number not in FIELD_KEYS and number not in PAIR_FIELDS:
                raise Refused("AG4_INVALID_ARGUMENT", "field %d" % number)
            slots[8 if number == 7 else number] = value
        done = set()
        for number, value in slots.items():
            if number in PAIR_FIELDS:
                type4 = PAIR_FIELDS[number][0]
                if type4 not in done:
                    done.add(type4)
                    self.pair(type4, {PAIR_FIELDS[n][1]: v for n, v in slots.items() if n in PAIR_FIELDS and PAIR_FIELDS[n][0] == type4})
                continue
            keys = [parse_key(k) for k in FIELD_KEYS[number]]
            if keys[0][0] == b"----":   # the names of freeform items in any case: the first spelling that is there is kept, the others go
                same = lambda i: i.type == b"----" and i.mean.lower() == keys[0][1].lower() and i.name.lower() == keys[0][2].lower()
                there = [(i.type, i.mean, i.name) for i in self.items if same(i)]
                keys = there[:1] or keys
                for key_id in there[1:]:
                    if key_id != keys[0]:
                        self.remove_key(key_id)
            for name, key_id in zip(FIELD_KEYS[number][1:], keys[1:]):
                if self.remove_key(key_id):
                    self.message(COMPANION_INFO[name])
            if value is None:
                self.remove_key(keys[0])
                continue
            type4 = keys[0][0]
            if number == 19 and value not in ("0", "1"):
                raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "compilation %r" % value)
            item, atom = self.set_value(keys[0], lambda existing: encode_text(type4, value, existing))
            self.keep_only(keys[0], item, atom)

    def pair(self, type4, edits):
        """The pair rule (as in a Vorbis comment): edits {0: the number's edit, 1: the total's}; an edited number "5/12" sets both, "5/" empties the
        total, "5" keeps it; an edited total wins over the part behind a slash; an empty part goes, and with neither part left no item."""
        key_id = (type4, None, None)
        old = next((i.atoms[0] for i in self.of_key(key_id) if i.atoms), None)
        parts = stored_pair(old) if old is not None else [None, None]
        if parts is None:
            parts = [None, None]
            if not (1 in edits or "/" in (edits.get(0) or "")) or 0 not in edits:
                self.message("warning:pair-unreadable")
        number, total = parts
        if 0 in edits:
            head, slash, tail = (edits[0] or "").partition("/")
            if "/" in tail:
                raise Refused("AG4_INVALID_ARGUMENT", "a second slash")
            number = parse_part(head)
            if slash:
                total = parse_part(tail)
        if 1 in edits:
            if "/" in (edits[1] or ""):
                raise Refused("AG4_INVALID_ARGUMENT", "a slash in a total")
            total = parse_part(edits[1] or "")
        if number is None and total is None:
            self.remove_key(key_id)
            return
        same = [number, total] == parts
        item, atom = self.set_value(key_id, lambda existing: (existing.type, existing.value) if same and existing is not None
                                    else (0, pair_value(type4, number, total)))
        self.keep_only(key_id, item, atom)


def smpb_bytes(items):
    key_id = (b"----", b"com.apple.iTunes", b"iTunSMPB")
    return [i.bytes() for i in items if i.is_key(key_id)]


def cover_type(image):
    """The type number of a cover by its first bytes (digest 6.4): 13 JPEG, 14 PNG, 27 BMP, else 0 (no type)."""
    if image.startswith(b"\xff\xd8\xff"):
        return 13
    if image.startswith(b"\x89PNG\r\n\x1a\n"):
        return 14
    return 27 if image.startswith(b"BM") else 0


def image_file(name):
    """An image of tests/data/images (written by Pillow)."""
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "images", name), "rb") as f:
        return f.read()


def add_cover(state, image):
    """A further `data` atom behind the last one of the last `covr` that has one; else in an empty `covr`, else a new item at the end."""
    type_ = cover_type(image)
    if type_ == 0:
        state.message("info:cover-type")
    boxes = state.of_key((b"covr", None, None))
    holders = [b for b in boxes if b.atoms] or boxes[:1]
    if not holders:
        state.make_item((b"covr", None, None), type_, image)
        return
    item = holders[-1]
    if not item.atoms:
        state.clear_hollow(item)
    at = max((k for k, x in enumerate(item.kids) if isinstance(x, Atom)), default=len(item.kids) - 1)
    item.kids.insert(at + 1, state.new_atom(type_, image))


def apply_ilst_changes(ilst, changes):
    """(the new ilst box or None for none, message codes).  ilst: the box as read, or None when the file has none."""
    changes = list(changes)
    parsed = parse_ilst(ilst) if ilst is not None else None
    damaged = ilst is not None and parsed is None
    header, items, trailing = parsed if parsed else (8, [], b"")
    old_smpb = smpb_bytes(items)
    state = Ilst(items)
    held = ilst is not None     # a tag of the handle: read, or added
    fresh = False               # added by this set of changes
    i = 0
    while i < len(changes):
        c = changes[i]
        if c[0] == "add":
            if held:
                raise Refused("AG4_UNSUPPORTED", "the file holds an ilst")
            state, header, trailing, damaged = Ilst([]), 8, b"", False
            held = fresh = True
            i += 1
            continue
        if not held:
            raise Refused("AG4_NOT_FOUND", "no ilst")
        if c[0] == "remove":
            state = Ilst([])
            held = fresh = False
            i += 1
            continue
        if damaged:
            raise Refused("AG4_UNSUPPORTED", "a damaged ilst can only be removed")
        if c[0] == "field":
            j = i
            while j < len(changes) and changes[j][0] == "field":
                j += 1
            state.field_batch([(x[1], x[2]) for x in changes[i:j]])
            i = j
            continue
        i += 1
        if c[0] == "add_picture":
            add_cover(state, bytes(c[1]))
        elif c[0] in ("set", "set_bytes"):
            key_id = parse_key(c[1])
            if key_id[0] == b"covr" and c[0] == "set":
                raise Refused("AG4_UNSUPPORTED", "a cover is not set by text")
            if c[0] == "set":
                encode = lambda existing: encode_text(key_id[0], c[2], existing)
            else:
                encode = lambda existing: (existing.type if existing is not None else 0, bytes(c[2]))
            if sum(len(x.atoms) for x in state.of_key(key_id)) > 1:
                state.message("warning:further-values")
            state.set_value(key_id, encode)
        elif c[0] == "append":
            item, atom = state.find(c[1])
            if atom is None:
                raise Refused("AG4_UNSUPPORTED", "a field change of this set removed the item")
            if not is_text_atom(item, atom):
                raise Refused("AG4_UNSUPPORTED", "only a text item takes a further value")
            at = max(k for k, x in enumerate(item.kids) if isinstance(x, Atom))
            item.kids.insert(at + 1, state.new_atom(1, c[2].encode("utf-8")))
        elif c[0] == "replace":
            item, atom = state.find(c[1])
            if atom is None:
                raise Refused("AG4_UNSUPPORTED", "a field change of this set removed the item")
            if item.type == b"covr":
                raise Refused("AG4_UNSUPPORTED", "a picture is not replaced by text")
            atom.set(*encode_text(item.type, c[2], atom))
        elif c[0] == "remove_item":
            item, atom = state.find(c[1])
            if atom is None:
                continue
            state.drop_atom(item, atom)
            state.removed.add(c[1])
        else:
            raise ValueError("unknown change %r" % (c,))
    messages = state.messages
    new = None
    if held and any(x.type not in (b"free", b"skip") for x in state.items):
        new = mp4_box(b"ilst", b"".join(x.bytes() for x in state.items) + trailing, header)
    if ilst is not None and damaged and held:
        new = bytes(ilst)
    if ilst is None and new is None and fresh:
        messages.append("info:empty-not-written")
    elif ilst is not None and new == bytes(ilst):
        messages.append("info:unchanged")
    if old_smpb != (smpb_bytes(state.items) if new is not None else []):
        messages.append("warning:gapless")
    return new, messages


# ---- the file: the boxes as a tree

TREE_CONTAINERS = {b"moov", b"trak", b"mdia", b"minf", b"stbl", b"udta", b"meta", b"edts", b"dinf", b"mvex", b"meco"}
TABLE_TYPES = {b"stco", b"co64", b"saio", b"iloc"}
ROOM_TYPES = {b"free", b"skip"}


class Node:
    def __init__(self, type_, start, header, end, to_end, name, parent):
        self.type, self.start, self.header, self.end, self.to_end, self.name, self.parent = type_, start, header, end, to_end, name, parent
        self.lead = 0             # bytes of the payload in front of the children (meta: version and flags)
        self.kids = []
        self.tail = end           # where the bytes that form no box begin
        self.damaged = False      # they are more than a terminator of zeros

    @property
    def payload(self):
        return self.start + self.header

    @property
    def path(self):
        return self.name if self.parent is None or self.parent.type is None else self.parent.path + "/" + self.name


def read(data, p, n):
    return data[p:p + n]


def meta_lead(data, node):
    """0 for the QuickTime form of `meta`, 4 for the ISO form (the rule of parse_meta above)."""
    p, size = node.payload, node.end - node.payload
    if size >= 8 and bytes(read(data, p + 4, 4)) == b"hdlr":
        return 0
    if size >= 12 and bytes(read(data, p, 4)) == b"\0\0\0\0" and bytes(read(data, p + 8, 4)) == b"hdlr":
        return 4
    def fills(at):
        while node.end - at >= 8:
            n = u32(read(data, at, 4), 0)
            if n < 8 or at + n > node.end:
                return False
            at += n
        return at == node.end
    iso = size >= 4 and fills(p + 4)
    if fills(p) == iso:
        raise Refused("AG4_UNSUPPORTED", "meta of unknown form")
    return 4 if iso else 0


def read_children(data, node, start):
    pos = start
    counts = {}
    top = node.type is None
    while node.end - pos >= 8:
        head = bytes(read(data, pos, 8))
        size, type_ = u32(head, 0), head[4:]
        header, to_end = 8, False
        if size == 1:
            size, header = u64(read(data, pos + 8, 8), 0), 16
        elif size == 0 and top:
            size, to_end = node.end - pos, True
        if size < header or pos + size > node.end:
            node.damaged = any(read(data, pos, node.end - pos))
            break
        n = counts.get(type_, 0)
        counts[type_] = n + 1
        name = fourcc_text(type_) + ("[%d]" % n if n else "")
        kid = Node(type_, pos, header, pos + size, to_end, name, node)
        if type_ in TREE_CONTAINERS:
            if type_ == b"meta":
                kid.lead = meta_lead(data, kid)
            read_children(data, kid, kid.payload + kid.lead)
        node.kids.append(kid)
        pos += size
    node.tail = pos


def parse_tree(data):
    root = Node(None, 0, 0, len(data), False, "", None)
    read_children(data, root, 0)
    return root


def child(node, type_):
    return next((k for k in node.kids if k.type == type_), None)


def descend(node):
    for k in node.kids:
        yield k
        yield from descend(k)


def node_at(root, path):
    node = root
    for part in path.split("/"):
        node = next((k for k in node.kids if k.name == part), None)
        if node is None:
            return None
    return node


# ---- the position tables (S11)

class Table:
    """A table of positions: `entries` = absolute positions, `external` = per entry, whether the data lie in another file."""
    def __init__(self, data, node):
        self.node = node
        self.kind = node.type
        d = bytes(read(data, node.payload, node.end - node.payload))
        self.body = d
        self.version = d[0]
        self.wide = self.kind == b"co64"
        bad = Refused("AG4_UNSUPPORTED", "%s: a table that cannot be read" % node.path)
        self.entries, self.external = [], []
        try:
            if self.kind in (b"stco", b"co64"):
                count = u32(d, 4)
                fmt = "Q" if self.wide else "I"
                self.entries = list(struct.unpack_from(">%d%s" % (count, fmt), d, 8))
            elif self.kind == b"saio":
                p = 4 + (8 if int.from_bytes(d[1:4], "big") & 1 else 0)
                count = u32(d, p)
                if self.version > 1:
                    raise Refused("AG4_UNSUPPORTED", "%s: version %d" % (node.path, self.version))
                self.at = p + 4
                self.entries = list(struct.unpack_from(">%d%s" % (count, "Q" if self.version else "I"), d, self.at))
            else:
                self.parse_iloc(d)
        except (struct.error, IndexError):
            raise bad
        self.external = self.external or [False] * len(self.entries)

    def parse_iloc(self, d):
        if self.version > 2:
            raise Refused("AG4_UNSUPPORTED", "%s: version %d" % (self.node.path, self.version))
        def number(p, n):
            if p + n > len(d):
                raise IndexError
            return int.from_bytes(d[p:p + n], "big")
        offset_size, length_size = d[4] >> 4, d[4] & 15
        base_size, index_size = d[5] >> 4, d[5] & 15 if self.version else 0
        if any(n not in (0, 4, 8) for n in (offset_size, length_size, base_size, index_size)):
            raise Refused("AG4_UNSUPPORTED", "%s: a field width" % self.node.path)
        narrow = self.version < 2
        p = 6
        items = number(p, 2 if narrow else 4)
        p += 2 if narrow else 4
        self.fields = []          # per entry: (where the extent offset stands, its width, where the base stands, its width, base, extent offset)
        refs = []
        for _ in range(items):
            p += 2 if narrow else 4
            method = 0
            if self.version:
                method = number(p, 2) & 15
                p += 2
            ref = number(p, 2)
            p += 2
            base_at = p
            base = number(p, base_size)
            p += base_size
            count = number(p, 2)
            p += 2
            for _ in range(count):
                p += index_size
                offset_at = p
                offset = number(p, offset_size)
                p += offset_size
                number(p, length_size)
                p += length_size
                if method == 0:
                    self.fields.append((offset_at, offset_size, base_at, base_size, base, offset))
                    self.entries.append(base + offset)
                    refs.append(ref)
        meta = self.node.parent
        self.refs = refs
        self.meta = meta

    def locate(self, data):
        """Which entries point into another file (dref)."""
        if self.kind == b"iloc":
            selves = dref_selves(data, child(self.meta, b"dinf"))
            self.external = [r != 0 and not (r <= len(selves) and selves[r - 1]) for r in self.refs]
            return
        stbl = self.node.parent
        minf = stbl.parent
        selves = dref_selves(data, child(minf, b"dinf") if minf is not None and minf.type == b"minf" else None)
        stsd = child(stbl, b"stsd")
        if stsd is None or not selves:
            return
        descriptions = []
        d = bytes(read(data, stsd.payload, stsd.end - stsd.payload))
        p = 8
        while p + 16 <= len(d):
            size = u32(d, p)
            ref = u16(d, p + 14)
            descriptions.append(0 < ref <= len(selves) and not selves[ref - 1])
            if size < 8:
                break
            p += size
        if not descriptions:
            return
        if self.kind == b"saio":
            self.external = [all(descriptions)] * len(self.entries)
            return
        stsc = child(stbl, b"stsc")
        runs = []
        if stsc is not None:
            d = bytes(read(data, stsc.payload, stsc.end - stsc.payload))
            runs = [struct.unpack_from(">III", d, 8 + 12 * i) for i in range(u32(d, 4))]
        for chunk in range(1, len(self.entries) + 1):
            index = 1
            for first, _, description in runs:
                if first <= chunk:
                    index = description
            self.external[chunk - 1] = bool(0 < index <= len(descriptions) and descriptions[index - 1])

    def new_length(self, wide):
        """The length of the box as written; wide: an stco becomes a co64."""
        extra = 4 * len(self.entries) if wide and self.kind == b"stco" else 0
        size = self.node.end - self.node.start + extra
        return size

    def emit(self, values, wide):
        """The box with the new positions (values: one per entry)."""
        d = bytearray(self.body)
        type_ = self.kind
        if self.kind in (b"stco", b"co64"):
            if wide:
                type_ = b"co64"
            fmt = "Q" if type_ == b"co64" else "I"
            end = 8 + (8 if self.wide else 4) * len(self.entries)
            d = bytearray(self.body[:8] + struct.pack(">%d%s" % (len(values), fmt), *values) + self.body[end:])
        elif self.kind == b"saio":
            width = 8 if self.version else 4
            for i, v in enumerate(values):
                if v >> (8 * width):
                    raise Refused("AG4_UNSUPPORTED", "%s: a position does not fit version %d" % (self.node.path, self.version))
                d[self.at + width * i:self.at + width * (i + 1)] = v.to_bytes(width, "big")
        else:
            for v, (offset_at, offset_size, base_at, base_size, base, offset) in zip(values, self.fields):
                if v == base + offset:
                    continue
                if offset_size:
                    at, size, x = offset_at, offset_size, v - base
                else:
                    at, size, x = base_at, base_size, v
                if size == 0 or x < 0 or x >> (8 * size):
                    raise Refused("AG4_UNSUPPORTED", "%s: a position does not fit its field" % self.node.path)
                if not offset_size and x != int.from_bytes(d[at:at + size], "big") and int.from_bytes(d[at:at + size], "big") != base:
                    raise Refused("AG4_UNSUPPORTED", "%s: two extents share one base offset" % self.node.path)
                d[at:at + size] = x.to_bytes(size, "big")
        return mp4_header(type_, len(d) + self.node.header, self.node.header, self.node.to_end) + bytes(d)


def dref_selves(data, dinf):
    """Per entry of the dref: whether the data are in this file; [] without a dref.  Flag 1 says so.  An entry without the flag that names nothing (no byte behind
    the flags; for `url ` and `urn ` an empty string) names no other file either, and the data are read from this one."""
    dref = child(dinf, b"dref") if dinf is not None else None
    if dref is None:
        return []
    d = bytes(read(data, dref.payload, dref.end - dref.payload))
    out = []
    p = 8
    while p + 12 <= len(d):
        size = u32(d, p)
        if size < 12 or p + size > len(d):
            raise Refused("AG4_UNSUPPORTED", "%s: an entry of a wrong size" % dref.path)
        if d[p + 4:p + 8] in (b"imdt", b"snim"):     # the positions count from the `imda` box it names, by ways no free source describes
            raise Refused("AG4_UNSUPPORTED", "%s: data in an 'imda' box" % dref.path)
        name = d[p + 12:p + size]
        names = len(name) > 0 and not (d[p + 4:p + 8] in (b"url ", b"urn ") and name[0] == 0)
        out.append(bool(int.from_bytes(d[p + 8:p + 12], "big") & 1) or not names)
        p += size
    return out


def tables_of(data, root, readable_only=False, unread=None):
    """Every table inside a moov, a meta or a meco, wherever that stands (S11), in file order."""
    out = []

    def walk(node, inside):
        for n in node.kids:
            if inside and n.type in TABLE_TYPES:
                try:
                    t = Table(data, n)
                    t.locate(data)
                except Refused:
                    if not readable_only:
                        raise
                    if unread is not None:
                        unread.append(n.path)
                else:
                    out.append(t)
            walk(n, inside or n.type in (b"moov", b"meta", b"meco"))
    walk(root, False)
    return out


class Targets:
    """The places the tables name in this file: what a save in place must not write over."""
    def __init__(self, data, root):
        unread = [n.path for n in descend(root) if n.damaged and n.type not in (b"udta", b"meta")]
        rooms = [(n.start, n.end) for n in descend(root) if n.type in (b"free", b"skip", b"wide")]
        self.at = sorted((p, t.node.path) for t in tables_of(data, root, True, unread) for p, ext in zip(t.entries, t.external) if not ext and p < len(data))
        self.spans = []      # the bytes of the runs of the fragments, and the first byte of what a saio of a traf names
        try:
            tracks, trex = track_facts(data, root)
        except Refused as r:
            unread.append(r.detail)
            tracks, trex = {}, {}
        for moof in (k for k in root.kids if k.type == b"moof"):
            try:
                trafs, located = read_moof(data, moof, tracks, trex)
            except Refused as r:     # it refuses the save that moves bytes, and in place its data may lie in any room
                unread.append(r.detail)
                continue
            if located:
                unread.append("an iloc in a moof")
            for t in trafs:
                if not t.external:
                    self.spans += [(r.old, r.old + r.size) for r in t.runs if r.size]
                    self.spans += [(t.old_base + e, t.old_base + e + 1) for _, _, _, entries in t.saio for e in entries]
        if unread:      # S37a: nobody knows where the data lie that something unreadable names, so no room is free
            self.spans += rooms

    def inside(self, start, end):
        i = bisect.bisect_left(self.at, (start, ""))
        return i < len(self.at) and self.at[i][0] < end or any(a < end and b > start for a, b in self.spans)

    def checked(self, pieces):
        """The pieces of a save in place, refused when a place lies in bytes they do not copy."""
        at = 0
        for piece in pieces:
            if piece[0] == "copy" and at < piece[1] and self.inside(at, piece[1]):
                raise Refused("AG4_UNSUPPORTED", "a position in %d to %d, which the save writes" % (at, piece[1]))
            if piece[0] == "copy":
                at = piece[2]
        return pieces


def positions(data):
    """[(path of the table, its absolute positions)]; entries whose data lie in another file are left out."""
    root = tree_of(data)
    return [(t.node.path, [p for p, ext in zip(t.entries, t.external) if not ext]) for t in tables_of(data, root)]


# ---- the fragments and their indexes (step 8c: S37 to S47 of docs/formats/mp4-write.md; digest, chapter 8 and 3.6a)

INFO_INDEX = "info:fragment-index-wrong"
INFO_MANIFEST = "info:streaming-manifest"
TEXTS_8C = {INFO_INDEX: "the index of the fragments (tfra or sidx) was wrong before and stays so",
            INFO_MANIFEST: "a streaming manifest that names byte ranges of this file has to be made again"}


def refuse(node, why):
    raise Refused("AG4_UNSUPPORTED", "%s: %s" % (node.path, why))


def front_length(data):
    """The bytes of the ID3v2 tags in front of the first box."""
    at = 0
    while bytes(data[at:at + 3]) == b"ID3" and len(data) - at >= 10:
        head = bytes(data[at:at + 10])
        at += 10 + (head[6] << 21 | head[7] << 14 | head[8] << 7 | head[9]) + (10 if head[5] & 0x10 else 0)
    return at


def tree_of(data):
    """parse_tree of a file that may hold ID3v2 tags in front; every position stays one in the file."""
    root = Node(None, 0, 0, len(data), False, "", None)
    read_children(data, root, front_length(data))
    return root


def inner(data, node):
    """The children of a box that parse_tree does not enter."""
    if not node.kids:
        read_children(data, node, node.payload)
    return node.kids


def body_of(data, node):
    return bytes(read(data, node.payload, node.end - node.payload))


def need(node, body, length):
    if len(body) < length:
        refuse(node, "it declares more than it holds")


def track_facts(data, root):
    """({track_ID: per sample description, whether it names another file}, {track_ID: (default description, default sample size) of trex})."""
    tracks, trex = {}, {}
    moov = child(root, b"moov")
    for box in moov.kids if moov is not None else []:
        if box.type == b"mvex":
            for k in box.kids:
                if k.type == b"trex" and k.end - k.payload >= 24:
                    d = body_of(data, k)
                    trex[u32(d, 4)] = (u32(d, 8), u32(d, 16))
        if box.type != b"trak":
            continue
        tkhd, mdia = child(box, b"tkhd"), child(box, b"mdia")
        minf = child(mdia, b"minf") if mdia is not None else None
        stbl = child(minf, b"stbl") if minf is not None else None
        stsd = child(stbl, b"stsd") if stbl is not None else None
        if tkhd is None or stsd is None:
            continue
        d = body_of(data, tkhd)
        number = u32(d, 20 if d[0] else 12)
        selves = dref_selves(data, child(minf, b"dinf"))
        d = body_of(data, stsd)
        external, p = [], 8
        while p + 16 <= len(d):
            size, ref = u32(d, p), u16(d, p + 14)
            external.append(0 < ref <= len(selves) and not selves[ref - 1])
            if size < 8:
                break
            p += size
        tracks[number] = external
    return tracks, trex


class Run:
    """A trun: `size` = the bytes of its samples; `offset` = its data_offset, or None; `old` = the position of its first byte."""
    def __init__(self, data, node, default_size):
        d = body_of(data, node)
        need(node, d, 8)
        if d[0] > 1:
            refuse(node, "version %d" % d[0])
        flags, count = int.from_bytes(d[1:4], "big"), u32(d, 4)
        p = 8
        self.node, self.offset, self.offset_at, self.old, self.new = node, None, None, None, None
        if flags & 0x1:
            need(node, d, p + 4)
            self.offset, self.offset_at = s32(d, p), node.payload + p
            p += 4
        if flags & 0x4:
            p += 4
        per = 4 * bin(flags & 0xF00).count("1")
        need(node, d, p + per * count)
        if flags & 0x200:
            first = 4 if flags & 0x100 else 0
            self.size = sum(u32(d, p + per * i + first) for i in range(count))
        else:
            self.size = count * default_size


class Traf:
    """A track fragment: `base` = the explicit base of its tfhd or None; `old_base` = the base its offsets count from."""
    def __init__(self, data, node, tracks, trex):
        self.node = node
        kids = inner(data, node)
        if node.damaged or any(read(data, node.tail, node.end - node.tail)):
            refuse(node, "damaged")
        tfhd = child(node, b"tfhd")
        if tfhd is None:
            refuse(node, "no tfhd")
        d = body_of(data, tfhd)
        need(tfhd, d, 8)
        if d[0] != 0:
            refuse(tfhd, "version %d" % d[0])
        self.tfhd, self.flags, track = tfhd, int.from_bytes(d[1:4], "big"), u32(d, 4)
        description, default_size = trex.get(track, (1, 0))
        need(tfhd, d, 8 + (8 if self.flags & 1 else 0) + 4 * sum(bool(self.flags & bit) for bit in (0x2, 0x8, 0x10, 0x20)))
        p, self.base, self.base_at = 8, None, None
        if self.flags & 0x1:
            self.base, self.base_at = u64(d, p), tfhd.payload + p
            p += 8
        if self.flags & 0x2:
            description = u32(d, p)
            p += 4
        if self.flags & 0x8:
            p += 4
        if self.flags & 0x10:
            default_size = u32(d, p)
        held = tracks.get(track, [])
        self.external = 0 < description <= len(held) and held[description - 1]
        self.runs = [Run(data, k, default_size) for k in kids if k.type == b"trun"]
        self.saio = []      # (node, width, position of the first entry, entries)
        for k in kids:
            if k.type != b"saio":
                continue
            d = body_of(data, k)
            need(k, d, 8)
            if d[0] > 1:
                refuse(k, "version %d" % d[0])
            p = 4 + (8 if int.from_bytes(d[1:4], "big") & 1 else 0)
            need(k, d, p + 4)
            count, width = u32(d, p), 8 if d[0] else 4
            p += 4
            need(k, d, p + width * count)
            self.saio.append((k, width, k.payload + p, [int.from_bytes(d[p + width * i:p + width * (i + 1)], "big") for i in range(count)]))


def read_moof(data, moof, tracks, trex):
    """(the track fragments with the old positions of their runs, whether an iloc stands anywhere inside)."""
    inner(data, moof)
    if moof.damaged or any(read(data, moof.tail, moof.end - moof.tail)):
        refuse(moof, "damaged")
    trafs = [Traf(data, k, tracks, trex) for k in moof.kids if k.type == b"traf"]     # (which reads the children of every traf)
    located = any(n.type == b"iloc" for n in descend(moof))
    end = moof.start
    for number, t in enumerate(trafs):
        t.old_base = t.base if t.base is not None else moof.start if t.flags & 0x20000 or number == 0 else end
        run_end = None
        for r in t.runs:
            r.old = t.old_base + r.offset if r.offset is not None else run_end if run_end is not None else t.old_base
            run_end = r.old + r.size
        end = run_end if run_end is not None else t.old_base
    return trafs, located


def read_tfra(data, node):
    """(version, the body, [(position of the entry in the body, moof_offset)], the length of an entry)."""
    d = body_of(data, node)
    need(node, d, 16)
    version = d[0]
    if version > 1:
        refuse(node, "version %d" % version)
    lengths, count = u32(d, 8), u32(d, 12)
    half = 8 if version else 4
    length = 2 * half + sum((lengths >> shift & 3) + 1 for shift in (4, 2, 0))
    need(node, d, 16 + length * count)
    return version, d, [(16 + length * i, int.from_bytes(d[16 + length * i + half:16 + length * i + 2 * half], "big")) for i in range(count)], length


def read_sidx(data, node):
    """(width of first_offset, its position in the body, its value, [(position of the reference in the body, its first word)])."""
    d = body_of(data, node)
    need(node, d, 4)
    if d[0] > 1:
        refuse(node, "version %d" % d[0])
    width = 8 if d[0] else 4
    at = 12 + width
    need(node, d, at + width + 4)
    first = int.from_bytes(d[at:at + width], "big")
    count, p = u16(d, at + width + 2), at + width + 4
    need(node, d, p + 12 * count)
    return width, at, first, [(p + 12 * i, u32(d, p + 12 * i)) for i in range(count)]


def sidx_bounds(node, first_offset, references):
    """The first referenced byte and the end of every reference."""
    bounds = [node.end + first_offset]
    for _, word in references:
        bounds.append(bounds[-1] + (word & 0x7FFFFFFF))
    return bounds


def fragment_positions(data):
    """[(path, field, target)]: every run that has samples, every saio entry of a traf, every tfra entry, every sidx reference (its first byte).
    Runs and entries of tracks whose data lie in another file are left out."""
    root = tree_of(data)
    tracks, trex = track_facts(data, root)
    out = []
    for box in root.kids:
        if box.type == b"moof":
            for t in read_moof(data, box, tracks, trex)[0]:
                if t.external:
                    continue
                out += [(r.node.path, "data_offset", r.old) for r in t.runs if r.size]
                for node, _, _, entries in t.saio:
                    out += [(node.path, "entry[%d]" % i, t.old_base + e) for i, e in enumerate(entries)]
        elif box.type == b"mfra":
            for k in inner(data, box):
                if k.type == b"tfra":
                    out += [(k.path, "entry[%d]" % i, offset) for i, (_, offset) in enumerate(read_tfra(data, k)[2])]
        elif box.type == b"sidx":
            _, _, first, references = read_sidx(data, box)
            out += [(box.path, "reference[%d]" % i, p) for i, p in enumerate(sidx_bounds(box, first, references)[:-1])]
    return out


def move_traf(t, moof, previous_end, place, fields):
    """S39 to S41, S45: the fields of one track fragment; returns the new end of its data."""
    start = place(moof.start)
    if t.external:       # S45: the samples stay where they are in the other file; a base that counts from the moof moves, so data_offset takes the difference
        place = lambda p: p
    for r in t.runs:
        if not r.size:
            continue
        first, last = place(r.old), place(r.old + r.size - 1)
        if first is None or last is None:
            refuse(r.node, "a byte of the run is not copied")
        if last - first != r.size - 1:
            refuse(r.node, "the first and the last byte of the run move apart")
        r.new = first
    if t.base is None:
        base = start if t.flags & 0x20000 or previous_end is None else previous_end
    else:
        leading = next((r for r in t.runs if r.size), None)
        if leading is None:
            base = place(t.base)
            base = t.base if base is None else base
        else:
            base = t.base + leading.new - leading.old
            if not 0 <= base < 1 << 64:      # a base cannot be negative: it stays, and data_offset takes the difference
                base = t.base
        if base != t.base:
            fields.append((t.base_at, struct.pack(">Q", base)))
    end = None
    for r in t.runs:
        follows = end if end is not None else base
        if r.offset is None:
            if r.size and r.new != follows:
                refuse(r.node, "the run has no data_offset and no longer follows the run before")
            at = follows
        elif r.size:
            offset = r.new - base
            if not -(1 << 31) <= offset < 1 << 31:
                refuse(r.node, "data_offset does not fit its 32 bits")
            if offset != r.offset:
                fields.append((r.offset_at, struct.pack(">i", offset)))
            at = r.new
        else:
            at = base + r.offset
            if at < 0 <= r.old:      # S40a: a run without bytes names nothing, but its position stays in the file
                fields.append((r.offset_at, bytes(4)))
                at = base
        end = at + r.size
    for node, width, entries_at, entries in t.saio:
        for i, entry in enumerate(entries):
            target = place(t.old_base + entry)
            if target is None:
                refuse(node, "the position %d is in no copied range" % (t.old_base + entry))
            value = target - base
            if not 0 <= value < 1 << (8 * width):
                refuse(node, "a position does not fit its field")
            if value != entry:
                fields.append((entries_at + width * i, value.to_bytes(width, "big")))
    return end if end is not None else base


def moved_tfra(data, node, place, moofs, wrong):
    """S42: the new tfra box, or None when nothing changes."""
    version, d, entries, length = read_tfra(data, node)
    values = []
    for _, offset in entries:
        if offset in moofs:
            values.append(place(offset))
        else:
            values.append(offset)
            wrong.append(node.path)
    if values == [offset for _, offset in entries]:
        return None
    widen = version == 0 and any(v > 0xFFFFFFFF for v in values)
    half = 8 if version else 4
    out = bytearray(d)
    if not widen:
        for (at, _), v in zip(entries, values):
            out[at + half:at + 2 * half] = v.to_bytes(half, "big")
    else:
        out = bytearray(b"\1" + d[1:16])
        for (at, _), v in zip(entries, values):
            out += struct.pack(">QQ", u32(d, at), v) + d[at + 8:at + length]
        out += d[16 + length * len(entries):]
    return mp4_header(b"tfra", len(out) + node.header, node.header, node.to_end) + bytes(out)


def fragment_moves(data, root, place, boundary):
    """S38 to S45 for the boxes of `root`.  place(p): the new position of an original byte, or None; boundary(p): that of the point in front of
    byte p, and whether that is exact: inside replaced bytes it is the end of what is kept in front of them.  Returns (fields [(old position, bytes of the same length)], {start of an mfra:
    (node, the new box)}, infos)."""
    fields, boxes, infos = [], {}, []
    if not any(k.type in (b"moof", b"sidx", b"mfra") for k in root.kids):
        return fields, boxes, infos
    tracks, trex = track_facts(data, root)
    moofs = {k.start for k in root.kids if k.type == b"moof"}
    starts = {k.start for k in root.kids}
    wrong = []
    resized = {}        # start of a sidx: whether a referenced_size changed
    last_sidx = None
    # the recording broke off in its last box: the bytes that box declares and never got move with it
    head = bytes(read(data, root.tail, min(16, root.end - root.tail)))
    declared = 0 if len(head) < 8 else u32(head, 0) if u32(head, 0) != 1 else u64(head, 8) if len(head) == 16 else 0
    broken = range(root.end, root.tail + declared) if root.damaged else range(0)
    there = place
    place = lambda p: there(root.tail) + p - root.tail if p in broken else there(p)
    for box in root.kids:
        if box.type == b"moof":
            trafs, located = read_moof(data, box, tracks, trex)
            if located:     # no free source says from where its positions count, so no save that moves boxes is safe
                refuse(box, "it holds an iloc: only in place")
            end = None
            for t in trafs:
                end = move_traf(t, box, end, place, fields)
        elif box.type == b"mfra":
            kids = inner(data, box)
            if box.damaged:
                refuse(box, "damaged")
            moved = {k.start: moved_tfra(data, k, place, moofs, wrong) for k in kids if k.type == b"tfra"}
            moved = {at: b for at, b in moved.items() if b is not None}
            if not moved:
                continue
            growth = sum(len(moved[k.start]) - (k.end - k.start) for k in kids if k.start in moved)
            body = bytearray()
            for k in kids:
                one = moved.get(k.start, bytes(read(data, k.start, k.end - k.start)))
                if k.type == b"mfro" and growth and len(one) >= k.header + 8:
                    at = k.header + 4
                    one = one[:at] + struct.pack(">I", u32(one, at) + growth) + one[at + 4:]
                body += one
            body += bytes(read(data, box.tail, box.end - box.tail))
            boxes[box.start] = (box, mp4_header(b"mfra", len(body) + box.header, box.header, box.to_end) + bytes(body))
        elif box.type == b"sidx":
            last_sidx = box
            resized[box.start] = False
            width, at, first, references = read_sidx(data, box)
            bounds = sidx_bounds(box, first, references)
            if bounds[0] not in starts and bounds[0] != root.tail:     # where a box that broke off begins, or the end
                wrong.append(box.path)
                continue
            new = [boundary(p) for p in bounds]
            if not all(exact for _, exact in new):      # S43a: the other boundaries are right and follow
                wrong.append(box.path)
            new = [q for q, _ in new]
            value = new[0] - (place(box.start) + box.end - box.start)
            if not 0 <= value < 1 << (8 * width):
                refuse(box, "first_offset does not fit its field")
            if value != first:
                fields.append((box.payload + at, value.to_bytes(width, "big")))
            for i, (where, word) in enumerate(references):
                size = new[i + 1] - new[i]
                if not 0 <= size < 1 << 31:
                    refuse(box, "a referenced_size above 31 bits")
                if size != word & 0x7FFFFFFF:
                    resized[box.start] = True
                    fields.append((box.payload + where, struct.pack(">I", word & 0x80000000 | size)))
        elif box.type == b"ssix":
            if last_sidx is not None and resized[last_sidx.start]:
                refuse(box, "its subsegments change their length")
    if wrong:
        infos.append(INFO_INDEX)
    if any(k.type == b"sidx" for k in root.kids):
        infos.append(INFO_MANIFEST)
    return fields, boxes, infos


def boundary_of(data, root, place, growth, marks=None, kept=lambda p: 0):
    """(the new position of the point in front of byte p, whether it is exact).  A point at or behind the end of the last box moves with that end.
    kept(p): the new end of the copied bytes in front of p."""
    def boundary(p):
        if p >= root.tail:
            return p + growth, True
        if marks is not None and p in marks:
            return marks[p], True
        q = place(p)
        if q is not None:
            return q, True
        q = place(p - 1) if p else None
        return (kept(p), False) if q is None else (q + 1, True)
    return boundary


def move_fragments(data, new, place, boundary=None, infos=None):
    """`new`, the file as it is laid out with the boxes of `data` still unchanged in it, with the fields of the fragments and their indexes
    written for it (S39 to S45).  place(p): the new position of an original byte, or None."""
    root = tree_of(data)
    if boundary is None:
        boundary = boundary_of(data, root, place, len(new) - len(data))
    fields, boxes, said = fragment_moves(data, root, place, boundary)
    out = bytearray(new)
    for at, value in fields:
        q = place(at)
        out[q:q + len(value)] = value
    for start, (node, box) in sorted(boxes.items(), reverse=True):
        if len(box) != node.end - node.start and node is not root.kids[-1]:
            refuse(node, "it grows and is not the last box: only the layout can place what follows")
        q = place(start)
        out[q:q + node.end - node.start] = box
    if infos is not None:
        infos.extend(said)
    return bytes(out)


def with_front(data, tag, infos=None):
    """S13: the file with `tag` (b"": none) in place of the ID3v2 tags in front of its boxes; every position follows."""
    n = front_length(data)
    delta = len(tag) - n
    new = bytearray(tag + bytes(data[n:]))
    for t in tables_of(data, tree_of(data)):
        box = t.emit([p if ext else p + delta for p, ext in zip(t.entries, t.external)], False)
        new[t.node.start + delta:t.node.end + delta] = box
    return move_fragments(data, new, lambda p: p + delta if p >= n else None, infos=infos)


def location(root, p):
    """(type, rank among the top-level boxes of that type, offset inside) of the box that holds p, or None."""
    ranks = {}
    for k in root.kids:
        ranks[k.type] = ranks.get(k.type, -1) + 1
        if k.start <= p < k.end:
            return k.type, ranks[k.type], p - k.start
    return None


def edge(root, p):
    """What a boundary is: a start of a top-level box, a point at or behind the end of the last one, or a point inside a box."""
    if p >= root.tail:
        return "end", p - root.tail
    at = location(root, p)
    return ("start",) + at[:2] if at is not None and at[2] == 0 else ("inside", at)


def check_fragments(before, after):
    """Every position of the fragments and their indexes names what it named before: a list of problems.  A file whose fragments cannot be
    read may only come out with them unchanged."""
    rb, ra = tree_of(before), tree_of(after)
    boxes = lambda data, root: [(k.type, bytes(read(data, k.start, k.end - k.start))) for k in root.kids if k.type in (b"moof", b"sidx", b"mfra")]
    try:
        fb, fa = fragment_positions(before), fragment_positions(after)
    except Refused as r:
        return [] if boxes(before, rb) == boxes(after, ra) else ["unreadable fragments were changed: %s" % r.detail]
    if [f[1] for f in fb] != [f[1] for f in fa]:
        return ["the positions of the fragments differ: %d / %d" % (len(fb), len(fa))]
    problems = []
    moofs = {k.start for k in rb.kids if k.type == b"moof"}
    for (path, field, p), (_, _, q) in zip(fb, fa):
        if field.startswith("reference"):
            continue
        if "/tfra" in path:
            if (edge(rb, p) != edge(ra, q)) if p in moofs else p != q:
                problems.append("%s %s: %d is not what %d was" % (path, field, q, p))
            continue
        was = location(rb, p)
        n = 8 if was is None else min(8, next(k.end for k in rb.kids if k.start == p - was[2]) - p)
        if bytes(before[p:p + n]) != bytes(after[q:q + n]):
            problems.append("%s %s: other bytes at %d than at %d" % (path, field, q, p))
        elif was is not None and was[0] in (b"mdat", b"moof") and location(ra, q) != was:
            problems.append("%s %s: not the same place in the %s" % (path, field, was[0].decode()))
    new_sidx = [k for k in ra.kids if k.type == b"sidx"]
    for old, new in zip([k for k in rb.kids if k.type == b"sidx"], new_sidx):
        _, _, first, references = read_sidx(before, old)
        _, _, first2, references2 = read_sidx(after, new)
        was = [edge(rb, p) for p in sidx_bounds(old, first, references)]
        now = [edge(ra, p) for p in sidx_bounds(new, first2, references2)]
        unchanged = body_of(before, old) == body_of(after, new)
        if (was[0][0] != "start" and was[0] != ("end", 0)) or unchanged and any(e[0] == "inside" for e in was):
            if not unchanged:
                problems.append("%s: an index that was wrong before was changed" % old.path)
        elif any(a != b for a, b in zip(was, now) if a[0] != "inside"):
            problems.append("%s: the references name %r, before %r" % (old.path, now, was))
    for old, new in zip(*([k for k in tree_of(data).kids if k.type == b"mfra"] for data in (before, after))):
        mfro, mfro2 = (next((k for k in inner(data, box) if k.type == b"mfro"), None) for data, box in ((before, old), (after, new)))
        named = lambda data, box: u32(read(data, box.payload + 4, 4), 0)
        if mfro is not None and named(before, mfro) == old.end - old.start and named(after, mfro2) != new.end - new.start:
            problems.append("%s: mfro names %d, the box has %d bytes" % (new.path, named(after, mfro2), new.end - new.start))
    return problems


# ---- the layout

def mp4_header(type_, size, header, to_end):
    if header == 16:
        return struct.pack(">I4sQ", 1, type_, size)
    if to_end:
        return struct.pack(">I4s", 0, type_)
    if size > 0xFFFFFFFF:
        raise Refused("AG4_UNSUPPORTED", "%s: a size above 32 bits in an 8-byte header" % fourcc_text(type_))
    return struct.pack(">I4s", size, type_)


def free_box(n):
    return b"" if n == 0 else struct.pack(">I4s", n, b"free") + bytes(n - 8)


def new_hdlr():
    """The `hdlr` of iTunes metadata as FFmpeg writes it, 33 bytes."""
    return mp4_box(b"hdlr", bytes(8) + b"mdir" + b"appl" + bytes(8) + b"\0")


def piece_length(piece):
    return piece[2] - piece[1] if piece[0] == "copy" else (len(piece[1]) if piece[0] == "bytes" else piece[2])     # table, resized, mark (0)


class Layout:
    """The pieces of the new file: ("copy", start, end) of the old file, ("bytes", b), ("table", Table, length), ("resized", node, length) for an
    mfra that gets another length, and ("mark", start, 0) in front of what the top-level box at `start` of the old file becomes."""
    def __init__(self, data, splices, tables, wide, resized=None):
        self.data, self.wide = data, wide
        self.resized = resized or {}     # start of a top-level box: its new length
        self.splices = {}       # id of the parent -> [(start, stop, pieces)] in file order
        for parent, start, stop, content in splices:
            self.splices.setdefault(id(parent), []).append((start, stop, content))
        self.tables = {id(t.node): t for t in tables}
        self.touched = set()
        for n in [t.node for t in tables] + [s[0] for s in splices]:
            while n is not None:
                self.touched.add(id(n))
                n = n.parent

    def pieces(self, node):
        if node.parent is not None and node.parent.type is None and node.start in self.resized:
            return [("resized", node, self.resized[node.start])]
        if id(node) in self.tables:
            t = self.tables[id(node)]
            return [("table", t, t.new_length(id(node) in self.wide))]
        if id(node) not in self.touched:
            return [("copy", node.start, node.end)]
        body = []
        if node.lead:
            body.append(("copy", node.payload, node.payload + node.lead))
        own = self.splices.get(id(node), [])
        next_splice = 0
        for kid in node.kids:
            if node.type is None:
                body.append(("mark", kid.start, 0))
            while next_splice < len(own) and kid.start >= own[next_splice][0]:
                body.extend(own[next_splice][2])
                next_splice += 1
            if any(start <= kid.start and kid.end <= stop for start, stop, _ in own):
                continue
            body.extend(self.pieces(kid))
        for _, _, content in own[next_splice:]:
            body.extend(content)
        if node.tail < node.end:
            body.append(("copy", node.tail, node.end))
        if node.type is None:
            return body
        size = node.header + sum(map(piece_length, body))
        old = node.end - node.start
        head = ("copy", node.start, node.payload) if size == old else ("bytes", mp4_header(node.type, size, node.header, node.to_end))
        return [head] + body


def patched(pieces, fields):
    """The pieces with the fields [(old position, bytes)] written into the copied ranges."""
    fields = sorted(fields)
    out = []
    for piece in pieces:
        if piece[0] != "copy":
            out.append(piece)
            continue
        at = piece[1]
        i = bisect.bisect_left(fields, (at, b""))
        while i < len(fields) and fields[i][0] < piece[2]:
            where, value = fields[i]
            assert where + len(value) <= piece[2]
            out += [("copy", at, where), ("bytes", value)]
            at = where + len(value)
            i += 1
        out.append(("copy", at, piece[2]))
    return out


def lay_out_rebuild(data, root, splices, infos=None):
    """The pieces of a rebuild that puts, for every splice (parent, start, stop, pieces), the pieces in place of [start, stop) among the children
    of `parent`, with the tables filled in and the positions of the fragments and their indexes moved (infos: gets their messages); an stco
    whose entry no longer fits becomes a co64, a tfra gets wide, and the layout starts again."""
    for n in descend(root):     # bytes that form no box are copied; in user data they hold no positions, in the boxes of a track they may
        if n.damaged and n.type not in (b"udta", b"meta"):
            raise Refused("AG4_UNSUPPORTED", "%s: damaged" % n.path)
    tables = tables_of(data, root)
    wide, resized = set(), {}
    while True:
        pieces = Layout(data, splices, tables, wide, resized).pieces(root)
        copies = []     # (old start, old end, new start)
        marks = {}      # start of a top-level box: where what stands there begins now
        at = 0
        for piece in pieces:
            if piece[0] == "copy":
                copies.append((piece[1], piece[2], at))
            elif piece[0] == "mark":
                marks[piece[1]] = at
            at += piece_length(piece)
        copies.sort()
        starts = [c[0] for c in copies]

        def place(p):
            i = bisect.bisect_right(starts, p) - 1
            return None if i < 0 or p >= copies[i][1] else copies[i][2] + p - copies[i][0]

        def kept(p):
            i = bisect.bisect_right(starts, p) - 1
            return 0 if i < 0 else copies[i][2] + copies[i][1] - copies[i][0]

        def moved(p, path):
            q = place(p)
            if q is None:
                raise Refused("AG4_UNSUPPORTED", "%s: the position %d is in no copied range" % (path, p))
            return q

        values = {}
        widened = False
        for t in tables:
            v = [p if ext else moved(p, t.node.path) for p, ext in zip(t.entries, t.external)]
            values[id(t.node)] = v
            if t.kind == b"stco" and id(t.node) not in wide and any(x > 0xFFFFFFFF for x in v):
                wide.add(id(t.node))
                widened = True
        fields, boxes, said = fragment_moves(data, root, place, boundary_of(data, root, place, at - len(data), marks, kept))
        for start, (node, box) in boxes.items():
            if len(box) != resized.get(start, node.end - node.start):
                resized[start] = len(box)
                widened = True
        if not widened:
            break
    targets = Targets(data, root)
    for where, value in fields:      # a damaged table or run can name bytes in which a position is written
        if targets.inside(where, where + len(value)):
            raise Refused("AG4_UNSUPPORTED", "a position names the bytes at %d, which the save writes" % where)
    if infos is not None:
        infos.extend(said)
    out = []
    pieces = [("bytes", boxes[p[1]][1]) if p[0] == "copy" and p[1] in boxes and p[2] == boxes[p[1]][0].end else p for p in pieces]    # a changed mfra
    for piece in patched([p for p in pieces if p[0] != "mark"], fields):
        if piece[0] == "resized":
            out.append(("bytes", boxes[piece[1].start][1]))
        elif piece[0] == "table":
            box = piece[1].emit(values[id(piece[1].node)], id(piece[1].node) in wide)
            assert len(box) == piece[2]
            out.append(("bytes", box))
        else:
            out.append(piece)
    return out


def materialize(data, pieces):
    return b"".join(bytes(data[p[1]:p[2]]) if p[0] == "copy" else p[1] for p in pieces)


def is_quicktime(data, root):
    ftyp = root.kids[0] if root.kids and root.kids[0].type == b"ftyp" else None
    if ftyp is None:
        return True
    body = bytes(read(data, ftyp.payload, ftyp.end - ftyp.payload))
    return body[:4] == b"qt  " or b"qt  " in [body[i:i + 4] for i in range(8, len(body), 4)]


def room_behind(siblings, index, targets, types=ROOM_TYPES):
    """The end of the run of free/skip boxes behind siblings[index - 1], starting at siblings[index].  A box with data of a track or an item is no room."""
    end = None
    while index < len(siblings) and siblings[index].type in types and not targets.inside(siblings[index].start, siblings[index].end):
        end = siblings[index].end
        index += 1
    return end


BIG_FREE = 1 << 20     # of a free box with a larger payload only the header is written, and zeros over the old ilst


# ---- the layout of any run of boxes (8a S8 to S10, S12; 8b S17 to S19)
#
# A rewrite is (place, new boxes).  place:
#   "<start>-<end>"   the bytes of adjacent whole children of one box, or of the file, in the file as it is
#   "new:ilst"        a new ilst in moov/udta/meta (S7)
#   "new:udta"        new user data or 3GPP boxes at the end of moov/udta (S23, S27)
#   "new:meta"        a new meta of moov; the content is the payload of that meta, its hdlr included (S32, S34)
# new boxes b"": the boxes of the place go.

USER_DATA_TYPES_3GPP = (b"titl", b"dscp", b"cprt", b"perf", b"auth", b"gnre", b"coll", b"rtng", b"clsf", b"kywd", b"loci", b"albm", b"yrrc",
                        b"urat", b"thmb")


def run_kind(type4):
    """The kind of a box among the children of a udta: "udta" for a (c) box, "3gpp" for a 3GPP box, else None."""
    if type4[:1] == b"\xa9":
        return "udta"
    return "3gpp" if type4 in USER_DATA_TYPES_3GPP else None


def kind_in(parent, node):
    return run_kind(node.type) if parent is not None and parent.type == b"udta" else None


def content_kinds(parent, content):
    """(kind of the first box, kind of the last box) of new boxes among the children of `parent`."""
    top = strict_boxes(content, 0, len(content)) if content else None
    if parent is None or parent.type != b"udta" or top is None or not top[0]:
        return None, None
    return run_kind(top[0][0][0]), run_kind(top[0][-1][0])


class Slot:
    """One place that is written: the children of `parent` in [start, own_end), with the room up to `stop`, or a place new boxes go into.
    items: the new boxes as a tree, ("raw", bytes), ("meta", bytes in front of the body, body) and ("udta", items)."""
    def __init__(self, parent, start, own_end, stop, items, windows, front=None, removal=False):
        self.parent, self.start, self.own_end, self.stop, self.items = parent, start, own_end, stop, items
        self.windows = windows       # where the room in place may begin (S8)
        self.front = front
        self.removal = removal
        self.depth = 0
        n = parent
        while n is not None and n.type is not None:
            self.depth += 1
            n = n.parent

    def kid_before(self, position):
        return next((k for k in reversed(self.parent.kids) if k.end <= position), None)

    def kid_at(self, position):
        return next((k for k in self.parent.kids if k.start == position), None)

    def first_kind(self):
        if self.items and self.items[0][0] == "raw":
            return content_kinds(self.parent, self.items[0][1])[0]
        return None

    def last_kind(self):
        if self.items and self.items[-1][0] == "raw":
            return content_kinds(self.parent, self.items[-1][1])[1]
        return None

    def keeps_apart_behind(self):
        """S18: the box behind the room is of the kind the new boxes end with, so the room is never filled to the last byte."""
        behind = self.kid_at(self.stop)
        kind = self.last_kind()
        return kind is not None and behind is not None and kind_in(self.parent, behind) == kind

    def moves_to_its_kind(self, ws):
        """S18: the new boxes would begin in the `free` directly behind a box of their kind."""
        kind = self.first_kind()
        if kind is None or ws == self.start and self.start != self.own_end:
            return False
        before = self.kid_before(ws)
        return before is not None and kind_in(self.parent, before) == kind


def emit_items(items, free, beyond=0):
    """The bytes of the items of a slot with `free` at the very end, inside the innermost new box; `beyond`: bytes that follow and belong to it."""
    out = []
    for i, item in enumerate(items):
        last = i == len(items) - 1
        f, b = (free, beyond) if last else (b"", 0)
        if item[0] == "raw":
            out.append(item[1] + f)
            continue
        if item[0] == "meta":
            body, type4 = item[1] + item[2] + f, b"meta"
        else:
            body, type4 = emit_items(item[1], f, b), b"udta"
        out.append(struct.pack(">I4s", 8 + len(body) + b, type4) + body)
    return b"".join(out)


def fill(ws, stop, slot):
    """The pieces that fill [ws, stop) with the new boxes of the slot and one free box."""
    rest = stop - ws - len(emit_items(slot.items, b""))
    if rest - 8 <= BIG_FREE:
        return [("bytes", emit_items(slot.items, free_box(rest)))]
    head = emit_items(slot.items, struct.pack(">I4s", rest, b"free"), rest - 8)
    pieces = [("bytes", head)]
    at = ws + len(head)
    if slot.start != slot.own_end and slot.own_end > at:
        zeros = max(at, slot.start)
        pieces += [("copy", at, zeros)] if zeros > at else []
        pieces.append(("bytes", bytes(slot.own_end - zeros)))
        at = slot.own_end
    return pieces + [("copy", at, stop)]


def in_place_reason(root):
    """S37, S47: why a file is written in place only, or None."""
    return "several moov boxes" if sum(k.type == b"moov" for k in root.kids) > 1 else None


def find_run(root, start, end):
    """(parent, index of the first, index behind the last) of the adjacent whole boxes that are [start, end)."""
    for node in [root] + list(descend(root)):
        first = next((i for i, k in enumerate(node.kids) if k.start == start), None)
        if first is None:
            continue
        for last in range(first, len(node.kids)):
            if node.kids[last].end == end:
                return node, first, last + 1
    raise Refused("AG4_UNSUPPORTED", "%d to %d are not whole boxes of one box" % (start, end))


def run_slot(data, root, targets, start, end, content):
    parent, first, behind = find_run(root, start, end)
    if not content:
        return Slot(parent, start, end, end, [], [start], removal=True)
    stop = room_behind(parent.kids, behind, targets) or end
    front = None
    if first and parent.kids[first - 1].type == b"free" and not targets.inside(parent.kids[first - 1].start, parent.kids[first - 1].end):
        front = parent.kids[first - 1]
    windows = [start] + ([front.start] if front is not None else [])
    return Slot(parent, start, end, stop, [("raw", content)], windows, front)


def behind_hdlr_slot(data, targets, meta, items):
    """New boxes behind the hdlr of a meta that is there; the room is the run of free boxes behind the hdlr."""
    hdlr = child(meta, b"hdlr")
    index = meta.kids.index(hdlr) + 1 if hdlr is not None else 0
    start = hdlr.end if hdlr is not None else meta.payload + meta.lead
    stop = room_behind(meta.kids, index, targets) or start
    return Slot(meta, start, start, stop, items, [start])


def handler_of(data, meta):
    hdlr = child(meta, b"hdlr")
    return None if hdlr is None else bytes(read(data, hdlr.payload + 8, 4))


def meta_content_parts(content):
    """(handler, the content behind the hdlr) of the payload of a new meta."""
    lead = 0 if content[4:8] == b"hdlr" else 4
    size = u32(content, lead)
    return content[lead + 16:lead + 20], content[lead + size:]


def spent_meta(data, meta, targets, rewrites):
    """Whether a meta holds nothing but its hdlr, keys, room, and an ilst or ID32 boxes without an item, as they are or as the rewrites leave them."""
    if meta.tail != meta.end:
        return False
    left = {}       # the ranges of the rewrites that leave no item
    for place, content in rewrites:
        if not place.startswith("new:"):
            top = strict_boxes(content, 0, len(content)) if content else ([],)
            if top is not None and all(b[0] == b"keys" or b[0] in ROOM_TYPES or b[0] == b"ilst" and not has_item(bytes(content[b[1]:b[3]])) for b in top[0]):
                left[tuple(int(x) for x in place.split("-"))] = True
    for k in meta.kids:
        if k.type in ROOM_TYPES:
            if targets.inside(k.start, k.end):
                return False
        elif k.type in (b"ilst", b"ID32"):
            hollow = k.type == b"ilst" and not has_item(bytes(data[k.start:k.end]))
            if not hollow and not any(a <= k.start and k.end <= b for a, b in left):
                return False
        elif k.type not in (b"hdlr", b"keys"):
            return False
    return True


def instead_of_meta(data, root, targets, meta, lead, content):
    """The slot of a new meta that takes the place of a spent one; its room is inside it."""
    slot = run_slot(data, root, targets, meta.start, meta.end, b"-")
    slot.items = [("meta", lead, content)]
    return slot


def make_slots(data, root, targets, rewrites):
    """The slots of the rewrites in file order."""
    slots = []
    new_ilst, new_metas, new_user = None, [], []
    for place, content in rewrites:
        if not place.startswith("new:"):
            start, end = (int(x) for x in place.split("-"))
            if bytes(data[start:end]) != content:
                slots.append(run_slot(data, root, targets, start, end, content))
        elif not content:
            continue
        elif place == "new:ilst":
            new_ilst = content
        elif place == "new:udta":
            new_user.append(content)
        elif place == "new:meta":
            new_metas.append(content)
        else:
            raise ValueError("unknown place %s" % place)
    if new_ilst is None and not new_user and not new_metas:
        return sorted(slots, key=lambda s: (s.start, -s.depth))

    moov = child(root, b"moov")
    if moov is None:
        raise Refused("AG4_UNSUPPORTED", "no moov")
    moov_end = []      # what goes behind the last child of moov: the new meta first, then the new udta (S19)
    for content in new_metas:
        handler, rest = meta_content_parts(content)
        metas = [k for k in moov.kids if k.type == b"meta"]
        if not metas:
            moov_end.append(("meta", b"", content))
            continue
        meta = metas[0]
        keys, ilst = child(meta, b"keys"), child(meta, b"ilst")
        fits = handler_of(data, meta) == handler and (keys is None) == (ilst is None)
        if not fits and spent_meta(data, meta, targets, rewrites):
            slots = [s for s in slots if s.parent is not meta]
            slots.append(instead_of_meta(data, root, targets, meta, content[:len(content) - len(rest)], rest))
            continue
        if handler_of(data, meta) != handler:
            raise Refused("AG4_UNSUPPORTED", "moov holds a meta of another handler")
        if handler == b"mdta":
            if keys is None and ilst is None:
                slots.append(behind_hdlr_slot(data, targets, meta, [("raw", rest)]))
            elif keys is not None and ilst is not None and u32(read(data, keys.payload + 4, 4), 0) == 0 and ilst.end == ilst.payload:
                slots.append(run_slot(data, root, targets, min(keys.start, ilst.start), max(keys.end, ilst.end), rest))
            else:
                raise Refused("AG4_UNSUPPORTED", "moov/meta holds keys or an ilst")
        else:
            if child(meta, b"ID32") is not None:
                raise Refused("AG4_UNSUPPORTED", "moov/meta holds an ID32 box")
            slots.append(behind_hdlr_slot(data, targets, meta, [("raw", rest)]))

    udtas = [k for k in moov.kids if k.type == b"udta"]
    udta = next((u for u in udtas if child(u, b"meta") is not None), udtas[0] if udtas else None)
    new_user.sort(key=lambda c: 0 if c[4:5] == b"\xa9" else 1)     # the (c) boxes, then the 3GPP boxes (S19)
    udta_end = [("raw", c) for c in new_user]
    if new_ilst is not None:
        meta = child(udta, b"meta") if udta is not None else None
        if meta is not None:
            if handler_of(data, meta) in (None, b"mdir"):
                slots.append(behind_hdlr_slot(data, targets, meta, [("raw", new_ilst)]))
            elif spent_meta(data, meta, targets, rewrites):
                slots = [s for s in slots if s.parent is not meta]
                slots.append(instead_of_meta(data, root, targets, meta, bytes(4) + new_hdlr(), new_ilst))
            else:
                raise Refused("AG4_UNSUPPORTED", "moov/udta holds a meta of another handler")
        else:
            udta_end.append(("meta", bytes(4) + new_hdlr(), new_ilst))
    if udta is None and udta_end:
        moov_end.append(("udta", udta_end))
    elif udta_end:
        # only new user data alone has a room of its own: the free and skip boxes that end the children of the udta (S19)
        start = udta.tail
        if all(item[0] == "raw" for item in udta_end):
            for k in reversed(udta.kids):
                if k.end != start or k.type not in ROOM_TYPES or targets.inside(k.start, k.end):
                    break
                start = k.start
        slots.append(Slot(udta, start, start, udta.tail, udta_end, [start] if start != udta.tail else []))
    if moov_end:
        slots.append(Slot(moov, moov.tail, moov.tail, moov.tail, moov_end, []))
    return sorted(slots, key=lambda s: (s.start, -s.depth))


def rebuild_content(slot, padding):
    """The pieces of a place laid out as in a rebuild (S10, S18)."""
    if slot.removal:
        return []
    pad = 0 if padding == 0 else 8 + padding
    if pad == 0 and slot.keeps_apart_behind():
        pad = 8
    return [("bytes", emit_items(slot.items, free_box(pad)))]


def keep_apart(data, splices):
    """S18: a run that goes in a rebuild leaves an empty free when the boxes on both sides, free and skip not counted, are of one kind.
    splices: [parent, start, stop, pieces, gone]."""
    for parent in {id(s[0]): s[0] for s in splices if s[4]}.values():
        own = [s for s in splices if s[0] is parent]
        sequence = []       # (position, first kind, last kind, the splice of a run that goes or None)
        for k in parent.kids:
            if not any(s[1] <= k.start and k.end <= s[2] for s in own) and k.type not in ROOM_TYPES:
                sequence.append((k.start, kind_in(parent, k), kind_in(parent, k), None))
        for s in own:
            if s[4]:
                sequence.append((s[1], None, None, s))
                continue
            top = strict_boxes(materialize(data, s[3]), 0, sum(map(piece_length, s[3])))
            boxes = [b for b in top[0] if b[0] not in ROOM_TYPES] if top is not None and parent.type == b"udta" else []
            if boxes:
                sequence.append((s[1], run_kind(boxes[0][0]), run_kind(boxes[-1][0]), None))
        sequence.sort(key=lambda e: e[0])
        for i, entry in enumerate(sequence):
            if entry[3] is None:
                continue
            before = next((e for e in reversed(sequence[:i]) if e[3] is None), None)
            behind = next((e for e in sequence[i + 1:] if e[3] is None), None)
            if before is not None and behind is not None and before[2] is not None and before[2] == behind[1]:
                entry[3][3] = [("bytes", free_box(8))]


def plan_box_pieces(data, rewrites, padding, max_padding, infos=None):
    """(pieces, mode) of the save that carries out the rewrites; infos gets the messages of the positions that move (S43, O5, O6)."""
    root = parse_tree(data)
    targets = Targets(data, root)
    whole = [("copy", 0, len(data))]
    slots = make_slots(data, root, targets, rewrites)
    if not slots:
        return whole, "in-place"

    # MaxPadding bounds the payload of the free box, as in the other formats; it does not bind a file that can only be written in place (M7)
    reason = in_place_reason(root)

    def allowed(free_length):
        return free_length == 0 or 8 <= free_length <= 0xFFFFFFFF and (free_length - 8 <= max_padding or reason is not None)

    def fits(slot, ws, stop):
        rest = stop - ws - len(emit_items(slot.items, b""))
        if slot.moves_to_its_kind(ws) or rest == 0 and slot.keeps_apart_behind():
            return False
        return allowed(rest)

    def by_s9(slot, taken):
        """(ws, the end of the boxes behind moov) when the slot can take them, else None."""
        chain = []
        n = slot.parent
        while n is not root:
            chain.append(n)
            n = n.parent
        if not chain or chain[-1].type != b"moov" or any(n.end != slot.stop for n in chain):
            return None
        trail = room_behind(root.kids, root.kids.index(chain[-1]) + 1, targets, (b"free", b"skip", b"wide"))
        if trail is None:
            return None
        grow = trail - slot.stop
        if not all(n.header == 16 or n.to_end or n.end - n.start + grow <= 0xFFFFFFFF for n in chain):
            return None
        ws = next((w for w in slot.windows or [slot.start] if w >= taken and fits(slot, w, trail)), None)
        return None if ws is None else (ws, trail, chain)

    # S19: the rewrites in file order; each fits its room or is laid out as in a rebuild, and the last one may use the boxes behind moov (S9)
    splices = []        # [parent, start, stop, pieces, a run that goes in a rebuild]
    headers = []        # the edits of the headers above an S9 room
    rebuilt = None      # the first slot that is laid out as in a rebuild
    taken = 0           # the end of the rooms taken so far
    for number, slot in enumerate(slots):
        if slot.removal:     # S6
            if allowed(slot.own_end - slot.start):
                splices.append([slot.parent, slot.start, slot.own_end, [("bytes", free_box(slot.own_end - slot.start))], False])
                taken = max(taken, slot.own_end)
                continue
        else:                # S8
            ws = next((w for w in slot.windows if w >= taken and fits(slot, w, slot.stop)), None)
            if ws is not None:
                splices.append([slot.parent, ws, slot.stop, fill(ws, slot.stop, slot), False])
                taken = max(taken, slot.stop)
                continue
            found = by_s9(slot, taken) if number == len(slots) - 1 else None
            if found is not None:
                ws, trail, chain = found
                splices.append([slot.parent, ws, slot.stop, fill(ws, trail, slot), False])
                splices.append([root, slot.stop, trail, [], False])
                headers = [[n.start, n.payload, [("bytes", mp4_header(n.type, n.end - n.start + trail - slot.stop, n.header, n.to_end))]]
                           for n in chain]
                continue
        if rebuilt is None:
            rebuilt = slot
        start = max(slot.start, taken)
        stop = max(slot.own_end if slot.removal else slot.stop, start)
        taken = stop
        # PaddingMp4 does not go above MaxPadding (a MaxPadding below 0 is the tools' way to force a rebuild)
        splices.append([slot.parent, start, stop, rebuild_content(slot, min(padding, max_padding) if max_padding >= 0 else padding), slot.removal])
    if rebuilt is None:
        # nothing changes its length: the headers above an S9 room grow by what the boxes behind moov give
        edits = []
        for i, (parent, start, stop, pieces, _) in enumerate(splices):
            if parent is root:
                continue
            behind = splices[i + 1] if i + 1 < len(splices) else None
            if behind is not None and behind[0] is root:     # the S9 room: the fill runs to the end of the boxes behind moov
                stop = behind[2]
            edits.append((start, stop, pieces))
        edits += [tuple(h) for h in headers]
        edits.sort(key=lambda e: e[0])
        return targets.checked(splice_pieces(data, edits)), "in-place"
    if reason is not None:
        room = rebuilt.stop - (rebuilt.windows[-1] if rebuilt.windows else rebuilt.start)
        raise Refused("AG4_UNSUPPORTED", "%s: only in place, %d bytes are free" % (reason, room))
    keep_apart(data, splices)
    return lay_out_rebuild(data, root, [tuple(x[:4]) for x in splices], infos), "rebuild"


def splice_pieces(data, edits):
    pieces = []
    at = 0
    for start, stop, content in edits:
        pieces.append(("copy", at, start))
        pieces += content
        at = stop
    pieces.append(("copy", at, len(data)))
    return pieces


def plan_mp4_boxes(data, rewrites, padding, max_padding, infos=None):
    """(the new file, "in-place" | "rebuild") of the save that carries out the rewrites [(place, new boxes)]."""
    pieces, mode = plan_box_pieces(data, rewrites, padding, max_padding, infos)
    return materialize(data, pieces), mode


def plan_mp4_pieces(data, ilst_path, new_ilst, padding, max_padding, infos=None):
    """(pieces, mode) of the save that gives the ilst at `ilst_path` the bytes `new_ilst` (None: no ilst)."""
    root = parse_tree(data)
    ilst = itunes_ilst(data, root, ilst_path)
    if ilst is not None:
        rewrite = ("%d-%d" % (ilst.start, ilst.end), new_ilst or b"")
    else:
        if new_ilst is None:
            return [("copy", 0, len(data))], "in-place"
        if ilst_path != "moov/udta/meta/ilst":
            raise Refused("AG4_NOT_FOUND", ilst_path)
        rewrite = ("new:ilst", new_ilst)
    return plan_box_pieces(data, [rewrite], padding, max_padding, infos)


def plan_mp4(data, ilst_path, new_ilst, padding, max_padding, infos=None):
    """(the new file, "in-place" | "rebuild")."""
    pieces, mode = plan_mp4_pieces(data, ilst_path, new_ilst, padding, max_padding, infos)
    return materialize(data, pieces), mode


def mp4_messages(data, ilst_path, new_ilst):
    """The messages that come from the file and not from the ilst: M6."""
    root = parse_tree(data)
    if new_ilst is not None and itunes_ilst(data, root, ilst_path) is None and is_quicktime(data, root):
        return ["info:ilst-in-quicktime"]
    return []


def itunes_ilst(data, root, ilst_path):
    """The ilst node at the path, or None.  An ilst under a meta whose handler is not `mdir` is another tag (`mdta`, 8b); a meta without hdlr has
    its ilst read as iTunes metadata (docs/formats/mp4.md, deviation 7)."""
    n = node_at(root, ilst_path)
    if n is None or n.type != b"ilst" or n.parent.type != b"meta":
        return None
    hdlr = child(n.parent, b"hdlr")
    if hdlr is not None and bytes(read(data, hdlr.payload + 8, 4)) != b"mdir":
        return None
    return n


def ilst_of(data, ilst_path="moov/udta/meta/ilst"):
    n = itunes_ilst(data, parse_tree(data), ilst_path)
    return None if n is None else bytes(data[n.start:n.end])


def mp4_save(data, ilst_path, changes, padding, max_padding):
    """Both steps: (new file, mode, messages, new ilst)."""
    old = ilst_of(data, ilst_path)
    new, messages = apply_ilst_changes(old, changes)
    messages = messages + mp4_messages(data, ilst_path, new)
    if new == old:
        return bytes(data), "in-place", messages, new
    infos = []
    out, mode = plan_mp4(data, ilst_path, new, padding, max_padding, infos)
    return out, mode, messages + infos, new


# ---------------------------------------------------------------------------------------------------------------------------------------
# The other metadata (step 8b): QuickTime user data, 3GPP boxes and mdta.  Written from the rules S17 to S35 of
# docs/formats/mp4-write.md and the digest (6.1, 6.3, 6.4, 6.6).
# ---------------------------------------------------------------------------------------------------------------------------------------
# A change is a tuple:
#   ("add",)  ("remove",)  ("field", number, str or None)
#   ("set", key, language or None, str)  ("set_bytes", key, bytes)                        mdta has no languages: None
#   ("append", index, str)  ("replace", index, str)  ("remove_item", index)
#   ("add_picture", bytes, picture type, description or None)
# index = the rank of an item as read, from 0: user data: the records of the boxes of the run; 3GPP: the boxes; mdta: the data atoms of
# the items of the ilst, an item without a key counting once.  An item made by a call takes the next number.
#
# Message codes beside those of the ilst:
#   info:language-und           the text does not fit the Macintosh language of the record; it is und and UTF-8 now (S22)
#   info:field-other-names      further names of the field went (S35)
#   info:field-further-values   further records, boxes or values of the name went (S35)
#   warning:further-values      a set changed the first of several records, boxes or values of the identity
#   info:3gpp-brand             new 3GPP boxes in a file without a 3GPP brand (S27)
#   info:mdta-not-quicktime     new mdta metadata in a file that is no QuickTime movie (S32)

FIELD_NUMBERS = range(1, 23)
UND = 0x55C4
# the Macintosh language codes whose script is certainly Roman, and certainly another; no other code is used here
MAC_ROMAN_SCRIPT = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 13, 0x7FFF}
MAC_OTHER_SCRIPT = {10, 11, 12, 14, 19, 21, 22, 23, 32, 33}


class ItemCodec:
    """What the three codecs share: the order of the calls, the field batches, the messages and the numbers of new items."""
    table = {}       # field number -> names

    def __init__(self):
        self.messages = []
        self.next_ident = 0
        self.removed = set()

    def message(self, code):
        if code not in self.messages:
            self.messages.append(code)

    def ident(self):
        self.next_ident += 1
        return self.next_ident - 1

    def missing(self, ident):
        """A by-ID call whose item is not there: None when a field change of this set removed it, else AG4_NOT_FOUND."""
        if ident in self.removed or not 0 <= ident < self.next_ident:
            raise Refused("AG4_NOT_FOUND", "item %d" % ident)
        return None

    def dropped(self):
        raise Refused("AG4_UNSUPPORTED", "a field change of this set removed the item")

    def field_batch(self, batch):
        """Consecutive field changes: a later edit of a field replaces the earlier one at the place of the first; Year and Date are one slot."""
        slots = {}
        for number, value in batch:
            if number not in FIELD_NUMBERS:
                raise Refused("AG4_INVALID_ARGUMENT", "field %d" % number)
            if number not in self.table:
                raise Refused("AG4_UNSUPPORTED", "field %d has no name here" % number)
            slots[8 if number == 7 else number] = value
        for number, value in slots.items():
            self.field(number, value, slots)


def drive(state, held, damaged, fresh_state, changes):
    """The calls in order.  held: there is a tag.  Returns (state or None for no tag, added by this set, removed by this set)."""
    changes = list(changes)
    fresh = removed = False
    i = 0
    while i < len(changes):
        c = changes[i]
        if c[0] == "add":
            if held:
                raise Refused("AG4_UNSUPPORTED", "the file holds the tag")
            messages = state.messages if state is not None else []
            state = fresh_state()
            state.messages = messages
            held, fresh, damaged = True, True, False
            i += 1
            continue
        if not held:
            raise Refused("AG4_NOT_FOUND", "no tag")
        if c[0] == "remove":
            held, fresh, damaged, removed = False, False, False, True
            i += 1
            continue
        if damaged:
            raise Refused("AG4_UNSUPPORTED", "a damaged tag can only be removed")
        if c[0] == "field":
            j = i
            while j < len(changes) and changes[j][0] == "field":
                j += 1
            state.field_batch([(x[1], x[2]) for x in changes[i:j]])
            i = j
            continue
        state.call(c)
        i += 1
    return (state if held else None), fresh, removed


def language_code(language):
    """The 16 bits of "eng" or "mac:<n>"."""
    if language.startswith("mac:"):
        rest = language[4:]
        if rest == "unspecified":
            return 0x7FFF
        if rest and all(c in "0123456789" for c in rest) and int(rest) < MAC_ROMAN_LANGUAGES_MAX:
            return int(rest)
    elif len(language) == 3 and all("a" <= c <= "z" for c in language):
        return (ord(language[0]) - 0x60) << 10 | (ord(language[1]) - 0x60) << 5 | (ord(language[2]) - 0x60)
    raise Refused("AG4_INVALID_ARGUMENT", "language %r" % language)


def user_data_text(code, text):
    """The bytes of a text in a record of the language `code`, or None when that language cannot hold it (S22)."""
    if code == 0x7FFF or code < MAC_ROMAN_LANGUAGES_MAX:
        if code in MAC_OTHER_SCRIPT:
            return None
        if code not in MAC_ROMAN_SCRIPT:
            raise ValueError("the script of the Macintosh language %d is not in the reference" % code)
        try:
            return text.encode("mac_roman")
        except UnicodeEncodeError:
            return None
    return text.encode("utf-8")


# ---- QuickTime user data (S21 to S23)

class Record:
    def __init__(self, ident, lang, text):
        self.ident, self.lang, self.text = ident, lang, text

    def bytes(self):
        return struct.pack(">HH", len(self.text), self.lang) + self.text


class TextBox:
    def __init__(self, type4, header=8, records=None, tail=b""):
        self.type, self.header, self.records, self.tail = type4, header, records if records is not None else [], tail
        self.emptied = False

    def bytes(self):
        return mp4_box(self.type, b"".join(r.bytes() for r in self.records) + self.tail, self.header)


def udta_key(key):
    if key.startswith("0x"):   # as the reader shows a type with other characters (S1, S21)
        type4 = parse_key(key)[0]
        if type4[0] != 0xA9:
            raise Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
        return type4
    if len(key) != 4 or key[0] != "©" or any(not 0x20 <= ord(c) <= 0x7E for c in key[1:]):
        raise Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
    return b"\xa9" + key[1:].encode("ascii")


class UserData(ItemCodec):
    table = {1: ("©nam",), 2: ("©ART", "©prf"), 3: ("©alb",), 5: ("©com",), 6: ("©gen",), 7: ("©day",), 8: ("©day",), 13: ("©cmt", "©inf"),
             15: ("©cpy",), 16: ("©swr",), 18: ("©isr",)}

    def __init__(self, boxes=None):
        ItemCodec.__init__(self)
        self.boxes = boxes if boxes is not None else []

    @staticmethod
    def parse(data):
        """The codec of a run of (c) boxes, or None when it is damaged."""
        top = strict_boxes(data, 0, len(data))
        if top is None or top[1] != len(data):
            return None
        state = UserData()
        for type4, start, header, end in top[0]:
            box = TextBox(type4, header)
            p = start + header
            while p + 4 <= end:
                size, lang = u16(data, p), u16(data, p + 2)
                if p + 4 + size > end:
                    return None
                box.records.append(Record(state.ident(), lang, bytes(data[p + 4:p + 4 + size])))
                p += 4 + size
            box.tail = bytes(data[p:end])
            state.boxes.append(box)
        return state

    def bytes(self):
        return b"".join(b.bytes() for b in self.boxes if not (b.emptied and not b.records))

    def records_of(self, type4):
        return [r for b in self.boxes if b.type == type4 for r in b.records]

    def add_record(self, type4, lang, text):
        box = next((b for b in self.boxes if b.type == type4), None)
        if box is None:
            box = TextBox(type4)
            self.boxes.append(box)
        box.records.append(Record(self.ident(), lang, text))

    def drop(self, record):
        for box in self.boxes:
            if record in box.records:
                box.records.remove(record)
                box.emptied = True
        self.boxes = [b for b in self.boxes if not (b.emptied and not b.records)]

    def checked(self, text):
        if len(text) > 0xFFFF:
            raise Refused("AG4_VALUE_TOO_LARGE", "%d bytes" % len(text))
        return text

    def write_text(self, type4, record, code, text, named):
        """(language, bytes) of a text for a record of the language `code`; record: the one it replaces, or None."""
        encoded = user_data_text(code, text)
        if encoded is None:
            if named:
                raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "%r in the language %s" % (text, language_label(code)))
            if any(r.lang == UND and r is not record for r in self.records_of(type4)):
                raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "the key holds an und record")
            self.message("info:language-und")
            code, encoded = UND, text.encode("utf-8")
        return code, self.checked(encoded)

    def target(self, type4, language):
        """(the record the identity names or None, the language of the identity, how many further records have it)."""
        records = self.records_of(type4)
        if language is not None:
            code = language_code(language)
            matches = [r for r in records if r.lang == code]
        else:
            matches = [r for r in records if r.lang == records[0].lang] if records else []
            code = matches[0].lang if matches else UND
        return (matches[0] if matches else None), code, max(len(matches) - 1, 0)

    def set_text(self, type4, text, language):
        record, code, more = self.target(type4, language)
        code, encoded = self.write_text(type4, record, code, text, language is not None)
        if more:
            self.message("warning:further-values")
        if record is not None:
            record.lang, record.text = code, encoded
        else:
            self.add_record(type4, code, encoded)

    def find(self, ident):
        for box in self.boxes:
            for record in box.records:
                if record.ident == ident:
                    return record
        return self.missing(ident)

    def call(self, c):
        if c[0] == "set":
            self.set_text(udta_key(c[1]), c[3], c[2])
        elif c[0] == "set_bytes":     # the record behind its length: the language code, then the text as it is
            type4, raw = udta_key(c[1]), bytes(c[2])
            if len(raw) < 2:
                raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "less than the 2 bytes of a language")
            code, text = u16(raw, 0), self.checked(raw[2:])
            matches = [r for r in self.records_of(type4) if r.lang == code]
            if len(matches) > 1:
                self.message("warning:further-values")
            if matches:
                matches[0].text = text
            else:
                self.add_record(type4, code, text)
        elif c[0] == "replace":
            record = self.find(c[1])
            if record is None:
                self.dropped()
            type4 = next(b.type for b in self.boxes if record in b.records)
            record.lang, record.text = self.write_text(type4, record, record.lang, c[2], False)
        elif c[0] == "remove_item":
            record = self.find(c[1])
            if record is not None:
                self.drop(record)
                self.removed.add(c[1])
        elif c[0] == "append":
            self.find(c[1])
            raise Refused("AG4_UNSUPPORTED", "a language has one text")
        elif c[0] == "add_picture":
            raise Refused("AG4_UNSUPPORTED", "user data hold no pictures")
        else:
            raise ValueError("unknown change %r" % (c,))

    def field(self, number, value, slots):
        names = [udta_key(k) for k in self.table[number]]
        chosen = next((n for n in names if self.records_of(n)), names[0])
        if value is None:
            for name in names:
                for record in self.records_of(name):
                    self.drop(record)
            return
        for name in names:
            if name != chosen and self.records_of(name):
                self.message("info:field-other-names")
                for record in self.records_of(name):
                    self.drop(record)
        records = self.records_of(chosen)
        if records:
            for record in records[1:]:
                self.message("info:field-further-values")
                self.drop(record)
            records[0].lang, records[0].text = self.write_text(chosen, records[0], records[0].lang, value, False)
        else:
            self.add_record(chosen, UND, self.checked(value.encode("utf-8")))


def apply_udta_changes(boxes, changes):
    """(the new run of (c) boxes, b"" when nothing is left, message codes).  boxes: the run as read, or None when there is no such tag."""
    parsed = UserData.parse(boxes) if boxes is not None else None
    damaged = boxes is not None and parsed is None
    state, fresh, _ = drive(parsed if parsed is not None else UserData(), boxes is not None, damaged, UserData, changes)
    messages = (state.messages if state is not None else (parsed.messages if parsed is not None else []))
    new = b"" if state is None else (bytes(boxes) if damaged and not fresh else state.bytes())
    return new, finish_messages(boxes, new, messages, fresh)


def finish_messages(old, new, messages, fresh):
    if old is None and not new and fresh:
        messages.append("info:empty-not-written")
    elif old is not None and new == bytes(old):
        messages.append("info:unchanged")
    return messages


# ---- 3GPP boxes (S24 to S27)

TEXT_3GPP = ("titl", "dscp", "cprt", "perf", "auth", "gnre", "coll")
LANGUAGE_OFFSET = {"titl": 0, "dscp": 0, "cprt": 0, "perf": 0, "auth": 0, "gnre": 0, "coll": 0, "albm": 0, "kywd": 0, "loci": 0, "rtng": 8,
                   "clsf": 6, "yrrc": None, "urat": None, "thmb": None}


def c_string_end(raw):
    """The length of the string at the start of raw with its terminator, or None when it has none."""
    if raw[:2] in (b"\xfe\xff", b"\xff\xfe"):
        i = 2
        while i + 1 < len(raw):
            if raw[i:i + 2] == b"\0\0":
                return i + 2
            i += 2
        return None
    i = raw.find(b"\0")
    return None if i < 0 else i + 1


def keywords_of(body):
    """The keyword entries of a kywd body (each with its size byte), or None when they do not fit."""
    if len(body) < 3:
        return None
    out = []
    p = 3
    for _ in range(body[2]):
        if p >= len(body) or p + 1 + body[p] > len(body):
            return None
        out.append(body[p:p + 1 + body[p]])
        p += 1 + body[p]
    return out


def body_reads(key, body):
    """Whether a body (behind version and flags) holds the fixed fields of its box."""
    if key == "kywd":
        return keywords_of(body) is not None
    if key == "loci":
        end = c_string_end(body[2:])
        return end is not None and len(body) >= 2 + end + 13
    return len(body) >= {"rtng": 10, "clsf": 8, "urat": 4, "thmb": 4}.get(key, 2)


class AssetBox:
    def __init__(self, ident, type4, header, payload):
        self.ident, self.type, self.header, self.payload = ident, type4, header, payload

    @property
    def key(self):
        return self.type.decode("latin-1")

    @property
    def opaque(self):
        return self.payload[0] != 0

    @property
    def body(self):
        return self.payload[4:]

    def language(self):
        offset = LANGUAGE_OFFSET[self.key]
        return None if offset is None or self.opaque else u16(self.body, offset)

    def set_body(self, body):
        self.payload = bytes(4) + body if self.opaque else self.payload[:4] + body

    def bytes(self):
        return mp4_box(self.type, self.payload, self.header)


def asset_key(key):
    if key not in LANGUAGE_OFFSET:
        raise Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
    return key.encode("ascii")


def string_bytes(text):
    if "\0" in text:
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "a zero byte inside")
    return text.encode("utf-8") + b"\0"


def keyword_entry(text):
    raw = string_bytes(text)
    if len(raw) > 255:
        raise Refused("AG4_VALUE_TOO_LARGE", "a keyword of %d bytes with its zero byte" % len(raw))
    return bytes([len(raw)]) + raw


def asset_body(key, code, text, old):
    """The body of a box of `key` in the language `code` with the text; old: the body it replaces, or None."""
    if key in ("yrrc", "urat"):
        number = parse_number(text, False, 2 if key == "yrrc" else 1)
        return number if key == "yrrc" else bytes(3) + number
    lang = struct.pack(">H", code)
    if key in TEXT_3GPP:
        return lang + string_bytes(text)
    if key == "kywd":
        return lang + b"\x01" + keyword_entry(text)
    if key == "albm":
        end = c_string_end(old[2:]) if old is not None else None
        track = old[2 + end:] if end is not None else b""   # the track number, and what this version of the format does not define
        return lang + string_bytes(text) + track
    if old is None:
        raise Refused("AG4_UNSUPPORTED", "a new %s needs its bytes" % key)
    if key == "rtng":
        return old[:8] + lang + string_bytes(text)
    if key == "clsf":
        return old[:6] + lang + string_bytes(text)
    assert key == "loci"
    return lang + string_bytes(text) + old[2 + c_string_end(old[2:]):]


class Assets(ItemCodec):
    table = {1: ("titl",), 2: ("perf",), 3: ("albm",), 6: ("gnre",), 9: ("albm",), 7: ("yrrc",), 8: ("yrrc",), 13: ("dscp",), 15: ("cprt",)}

    def __init__(self):
        ItemCodec.__init__(self)
        self.boxes = []

    @staticmethod
    def parse(data):
        top = strict_boxes(data, 0, len(data))
        if top is None or top[1] != len(data):
            return None
        state = Assets()
        for type4, start, header, end in top[0]:
            box = AssetBox(state.ident(), type4, header, bytes(data[start + header:end]))
            if len(box.payload) < 4 or not box.opaque and not body_reads(box.key, box.body):
                return None
            state.boxes.append(box)
        return state

    def bytes(self):
        return b"".join(b.bytes() for b in self.boxes)

    def add_box(self, type4, body):
        self.boxes.append(AssetBox(self.ident(), type4, 8, bytes(4) + body))

    def drop(self, box):
        self.boxes.remove(box)

    def of(self, type4):
        return [b for b in self.boxes if b.type == type4]

    def matches(self, type4, language):
        """(the boxes of the identity, its language or None for a key without one)."""
        key = type4.decode("ascii")
        boxes = self.of(type4)
        if LANGUAGE_OFFSET[key] is None:
            if language is not None:
                raise Refused("AG4_INVALID_ARGUMENT", "%s has no language" % key)
            return boxes, None
        if language is not None:
            if language.startswith("mac:"):
                raise Refused("AG4_INVALID_ARGUMENT", "a 3GPP box has no Macintosh language")
            code = language_code(language)
            return [b for b in boxes if b.language() == code], code
        if not boxes:
            return [], UND
        code = boxes[0].language()
        return [b for b in boxes if b.language() == code], UND if code is None else code

    def write(self, box, code, text):
        box.set_body(asset_body(box.key, code, text, None if box.opaque else box.body))

    def set_text(self, type4, text, language):
        key = type4.decode("ascii")
        if key == "thmb":
            raise Refused("AG4_UNSUPPORTED", "thmb is a picture")
        boxes, code = self.matches(type4, language)
        if len(boxes) > 1:
            self.message("warning:further-values")
        if boxes:
            self.write(boxes[0], code, text)
        else:
            self.add_box(type4, asset_body(key, code, text, None))

    def find(self, ident):
        box = next((b for b in self.boxes if b.ident == ident), None)
        return box if box is not None else self.missing(ident)

    def call(self, c):
        if c[0] == "set":
            self.set_text(asset_key(c[1]), c[3], c[2])
        elif c[0] == "set_bytes":
            type4, body = asset_key(c[1]), bytes(c[2])
            offset = LANGUAGE_OFFSET[c[1]]
            if not body_reads(c[1], body):
                raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "a body too short for its fixed fields")
            code = None if offset is None else u16(body, offset)     # S25: the language is read from the bytes
            boxes = [b for b in self.of(type4) if b.language() == code]
            if len(boxes) > 1:
                self.message("warning:further-values")
            if boxes:
                boxes[0].set_body(body)
            else:
                self.add_box(type4, body)
        elif c[0] == "replace":
            box = self.find(c[1])
            if box is None:
                self.dropped()
            if box.key == "thmb":
                raise Refused("AG4_UNSUPPORTED", "thmb is a picture")
            code = box.language()
            self.write(box, UND if code is None else code, c[2])
        elif c[0] == "append":
            box = self.find(c[1])
            if box is None:
                self.dropped()
            if box.key != "kywd" or box.opaque:
                raise Refused("AG4_UNSUPPORTED", "only kywd takes a further value")
            entries = keywords_of(box.body)
            entry = keyword_entry(c[2])
            if len(entries) >= 255:
                raise Refused("AG4_VALUE_TOO_LARGE", "255 keywords")
            box.set_body(box.body[:2] + bytes([len(entries) + 1]) + b"".join(entries) + entry)
        elif c[0] == "remove_item":
            box = self.find(c[1])
            if box is not None:
                self.drop(box)
                self.removed.add(c[1])
        elif c[0] == "add_picture":
            image = bytes(c[1])
            if c[2] != 0 or c[3] is not None or not image.startswith(b"\xff\xd8\xff"):
                raise Refused("AG4_UNSUPPORTED", "thmb takes a JPEG of the type Other without a description")
            self.add_box(b"thmb", b"jpeg" + image)
        else:
            raise ValueError("unknown change %r" % (c,))

    def album_track(self):
        """The byte behind the title of the first album box that has one (TS 26.244 8.2), or None."""
        for box in self.of(b"albm"):
            end = None if box.opaque else c_string_end(box.body[2:])
            if end is not None and 2 + end < len(box.body):
                return box.body[2 + end]
        return None

    @staticmethod
    def with_track(body, number):
        end = c_string_end(body[2:])
        if end is None:   # the title runs to the end of the box: its terminator is added when a number follows
            return body if number is None else body + b"\0" + bytes([number])
        return body[:2 + end] + (b"" if number is None else bytes([number]) + body[2 + end + 1:])

    def track(self, value):
        """The track number is no text of a language: every album box gets it.  A box that holds neither a title nor a number goes."""
        number = None if value is None else parse_number(value, False, 1)[0]
        boxes = self.of(b"albm")
        if number is not None and all(b.opaque for b in boxes):
            if boxes:
                self.write(boxes[0], UND, "")
            else:
                self.add_box(b"albm", asset_body("albm", UND, "", None))
        for box in [b for b in self.of(b"albm") if not b.opaque]:
            had = c_string_end(box.body[2:]) is not None and 2 + c_string_end(box.body[2:]) < len(box.body)
            new = self.with_track(box.body, number)
            if new != box.body:
                box.set_body(new)
            if had and number is None and decode_c_string(box.body[2:])[0] == "":
                self.drop(box)

    def field(self, number, value, slots):
        if number == 9:
            return self.track(value)
        key = self.table[number][0]
        type4 = key.encode("ascii")
        boxes = self.of(type4)
        track = self.album_track() if number == 3 else None
        if track is not None:   # it stands in the album box and stays
            self.album(boxes, value or "", track)
            return
        if value is None:
            for box in boxes:
                self.drop(box)
            return
        if boxes:
            code = boxes[0].language()
            self.write(boxes[0], UND if code is None else code, value)
            for box in boxes[1:]:
                self.message("info:field-further-values")
                self.drop(box)
        else:
            self.add_box(type4, asset_body(key, UND, value, None))


def _album(self, boxes, title, track):
    code = boxes[0].language()
    self.write(boxes[0], UND if code is None else code, title)
    if self.album_track_of(boxes[0]) is None:
        boxes[0].set_body(self.with_track(boxes[0].body, track))
    for box in boxes[1:]:
        self.message("info:field-further-values")
        self.drop(box)


def _album_track_of(box):
    end = c_string_end(box.body[2:])
    return box.body[2 + end] if 2 + end < len(box.body) else None


Assets.album, Assets.album_track_of = _album, staticmethod(_album_track_of)


def apply_asset_changes(boxes, changes):
    """(the new run of 3GPP boxes, b"" when nothing is left, message codes).  boxes: the run as read, or None when there is no such tag."""
    parsed = Assets.parse(boxes) if boxes is not None else None
    damaged = boxes is not None and parsed is None
    state, fresh, _ = drive(parsed if parsed is not None else Assets(), boxes is not None, damaged, Assets, changes)
    messages = (state.messages if state is not None else (parsed.messages if parsed is not None else []))
    new = b"" if state is None else (bytes(boxes) if damaged and not fresh else state.bytes())
    return new, finish_messages(boxes, new, messages, fresh)


# ---- mdta (S28 to S31)

ARTWORK = "com.apple.quicktime.artwork"
TYPED_KEYS = {"com.apple.quicktime.rating.user": (23, 4), "com.apple.quicktime.location.role": (22, 4)}
QT = "com.apple.quicktime."
FLOAT_WIDTHS = {23: (">f", 4), 24: (">d", 8)}


def key_name(namespace, value):
    """The key as the reader shows it."""
    if namespace == b"mdta":
        return value.decode("utf-8", "replace")
    if namespace == b"udta":
        return value.decode("latin-1")
    return namespace.decode("latin-1") + ":" + value.decode("utf-8", "replace")


def parse_float(text, type_):
    """The bytes of a float of type 23 or 24; refused when the text does not read back as the same number at that width."""
    bad = Refused("AG4_VALUE_NOT_REPRESENTABLE", "number %r" % text)
    if not re.fullmatch(r"-?[0-9]+(\.[0-9]+)?([eE][-+]?[0-9]+)?", text):
        raise bad
    fmt = FLOAT_WIDTHS[type_][0]
    try:
        raw = struct.pack(fmt, float(text))
    except OverflowError:
        raise bad
    value = struct.unpack(fmt, raw)[0]
    # the shortest text that reads back as these bytes
    shortest = next((s for s in ("%.*g" % (p, value) for p in range(1, 18)) if struct.pack(fmt, float(s)) == raw), None)
    if shortest is None or value in (float("inf"), float("-inf")) or decimal.Decimal(shortest) != decimal.Decimal(text):
        raise bad
    return raw


def number_atom(atom):
    if atom.type in INT_TYPES:
        return len(atom.value) in INT_TYPES[atom.type][1]
    return atom.type in FLOAT_WIDTHS and len(atom.value) == FLOAT_WIDTHS[atom.type][1]


def encode_mdta(key, text, existing):
    """(type, value) of a text for the item of `key`; existing: the Atom it replaces, or None."""
    if existing is not None and number_atom(existing):
        if existing.type in FLOAT_WIDTHS:
            return existing.type, parse_float(text, existing.type)
        return existing.type, parse_number(text, INT_TYPES[existing.type][0], len(existing.value))
    if existing is None and key in TYPED_KEYS:
        type_, width = TYPED_KEYS[key]
        return type_, parse_float(text, type_) if type_ in FLOAT_WIDTHS else parse_number(text, False, width)
    return 1, text.encode("utf-8")


class Mdta(ItemCodec):
    table = {1: (QT + "title", "title"), 2: (QT + "artist", "artist"), 3: (QT + "album", "album"), 4: ("album_artist", QT + "album.artist"),
             5: ("composer", QT + "composer"), 6: (QT + "genre", "genre"), 7: (QT + "creationdate", QT + "year", "date"),
             8: (QT + "creationdate", QT + "year", "date"), 9: ("track",), 10: ("track",), 11: ("disc",), 12: ("disc",),
             13: (QT + "comment", "comment"), 15: (QT + "copyright", "copyright"), 16: (QT + "software", "encoder")}

    def __init__(self):
        ItemCodec.__init__(self)
        self.keys_header, self.keys_flags, self.entries, self.keys_tail = 8, bytes(4), [], b""
        self.stored = 0     # the entries of the file
        self.ilst_header, self.items, self.trailing = 8, [], b""
        self.paired = set()

    @staticmethod
    def parse(keys, ilst):
        """The codec of a keys box and an ilst box, or None when one is damaged."""
        top = strict_boxes(keys, 0, len(keys))
        parsed = parse_ilst(ilst)
        if top is None or len(top[0]) != 1 or parsed is None:
            return None
        state = Mdta()
        header = top[0][0][2]
        state.keys_header = header
        if len(keys) < header + 8:
            return None
        state.keys_flags = bytes(keys[header:header + 4])
        p = header + 8
        for _ in range(u32(keys, header + 4)):
            if p + 8 > len(keys):
                return None
            size = u32(keys, p)
            if size < 8 or p + size > len(keys):
                return None
            state.entries.append((bytes(keys[p + 4:p + 8]), bytes(keys[p + 8:p + size])))
            p += size
        state.keys_tail = bytes(keys[p:])
        state.stored = len(state.entries)
        state.ilst_header, state.items, state.trailing = parsed
        for item in state.items:
            if item.type in (b"free", b"skip"):
                continue
            if state.name_of(item) is None:
                item.ident = state.ident()
                for atom in item.atoms:
                    atom.ident = -1
            else:
                for atom in item.atoms:
                    atom.ident = state.ident()
        return state

    def keys_bytes(self):
        while len(self.entries) > self.stored and all(i.type != struct.pack(">I", len(self.entries)) for i in self.items):
            self.entries.pop()     # a key of this set whose items went again
        body = self.keys_flags + struct.pack(">I", len(self.entries))
        body += b"".join(struct.pack(">I4s", 8 + len(v), n) + v for n, v in self.entries)
        return mp4_box(b"keys", body + self.keys_tail, self.keys_header)

    def ilst_bytes(self):
        return mp4_box(b"ilst", b"".join(x.bytes() for x in self.items) + self.trailing, self.ilst_header)

    def name_of(self, item):
        index = u32(item.type, 0)
        return key_name(*self.entries[index - 1]) if 1 <= index <= len(self.entries) else None

    def of(self, key):
        return [i for i in self.items if i.type not in (b"free", b"skip") and self.name_of(i) == key]

    def atoms(self, key):
        return [a for i in self.of(key) for a in i.atoms]

    def index_for(self, key):
        """The index of the entry of the key; a new entry is appended."""
        if key == "" or re.fullmatch(r"#[0-9]+", key):
            raise Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
        for index, entry in enumerate(self.entries, 1):
            if key_name(*entry) == key:
                return index
        index = len(self.entries) + 1
        if any(i.type == struct.pack(">I", index) for i in self.items):
            raise Refused("AG4_UNSUPPORTED", "an item without a key holds the index a new entry would take")
        self.entries.append((b"mdta", key.encode("utf-8")))
        return index

    def new_item(self, key, type_, value):
        index = self.index_for(key)
        atom = Atom(self.ident(), type_, 0, value)
        self.items.append(Item(struct.pack(">I", index), 8, [atom]))

    def add_atom(self, item, type_, value):
        at = max((k for k, x in enumerate(item.kids) if isinstance(x, Atom)), default=len(item.kids) - 1)
        item.kids.insert(at + 1, Atom(self.ident(), type_, 0, value))

    def set_value(self, key, encode):
        if key == "" or re.fullmatch(r"#[0-9]+", key):
            raise Refused("AG4_INVALID_ARGUMENT", "key %r" % key)
        for item in self.of(key):
            if item.atoms:
                item.atoms[0].set(*encode(item.atoms[0]))
                return item, item.atoms[0]
        type_, value = encode(None)
        boxes = self.of(key)
        if boxes:
            self.add_atom(boxes[0], type_, value)
            return boxes[0], boxes[0].atoms[0]
        self.new_item(key, type_, value)
        return self.items[-1], self.items[-1].atoms[0]

    def find(self, ident):
        """(item, atom); atom None for an item without a key."""
        for item in self.items:
            if getattr(item, "ident", None) == ident:
                return item, None
            for atom in item.atoms:
                if atom.ident == ident:
                    return item, atom
        self.missing(ident)
        return None, None

    def drop(self, item, atom=None):
        if atom is not None:
            item.kids.remove(atom)
            if item.atoms:
                return
        self.items.remove(item)

    def call(self, c):
        if c[0] == "set":
            if c[1] == ARTWORK:
                raise Refused("AG4_UNSUPPORTED", "a cover is not set by text")
            if len(self.atoms(c[1])) > 1:
                self.message("warning:further-values")
            self.set_value(c[1], lambda existing: encode_mdta(c[1], c[3], existing))
        elif c[0] == "set_bytes":
            if len(self.atoms(c[1])) > 1:
                self.message("warning:further-values")
            self.set_value(c[1], lambda existing: (existing.type if existing is not None else 0, bytes(c[2])))
        elif c[0] in ("append", "replace", "remove_item"):
            item, atom = self.find(c[1])
            if c[0] == "remove_item":
                if item is not None:
                    self.drop(item, atom)
                    self.removed.add(c[1])
                return
            if item is None:
                self.dropped()
            if atom is None:
                raise Refused("AG4_UNSUPPORTED", "an item without a key can only be removed")
            key = self.name_of(item)
            if c[0] == "replace":
                if key == ARTWORK:
                    raise Refused("AG4_UNSUPPORTED", "a picture is not replaced by text")
                atom.set(*encode_mdta(key, c[2], atom))
            else:
                if key == ARTWORK or atom.type not in (0, 1, 2, 4, 5):
                    raise Refused("AG4_UNSUPPORTED", "only a text item takes a further value")
                self.add_atom(item, 1, c[2].encode("utf-8"))
        elif c[0] == "add_picture":
            image = bytes(c[1])
            if c[2] != 3 or c[3] is not None:
                raise Refused("AG4_UNSUPPORTED", "the artwork has no picture type and no description")
            type_ = cover_type(image)
            if type_ == 0:
                self.message("info:cover-type")
            holders = [i for i in self.of(ARTWORK) if i.atoms]
            if holders:
                self.add_atom(holders[-1], type_, image)
            elif self.of(ARTWORK):
                self.add_atom(self.of(ARTWORK)[0], type_, image)
            else:
                self.new_item(ARTWORK, type_, image)
        else:
            raise ValueError("unknown change %r" % (c,))

    def field(self, number, value, slots):
        names = self.table[number]
        chosen = next((n for n in names if self.atoms(n)), names[0])
        if number in (9, 10, 11, 12):
            if names[0] not in self.paired:
                self.paired.add(names[0])
                totals = {9: 9, 10: 9, 11: 11, 12: 11}
                self.pair(names[0], {n - totals[n]: v for n, v in slots.items() if n in totals and totals[n] == totals[number]})
            return
        if value is None:
            for name in names:
                for item in self.of(name):
                    self.drop(item)
            return
        for name in names:
            if name != chosen and self.of(name):
                self.message("info:field-other-names")
                for item in self.of(name):
                    self.drop(item)
        item, atom = self.set_value(chosen, lambda existing: encode_mdta(chosen, value, existing))
        self.keep_only(chosen, item, atom)

    def field_batch(self, batch):
        self.paired = set()
        ItemCodec.field_batch(self, batch)

    def keep_only(self, key, item, atom):
        for other in self.of(key):
            if other is not item:
                self.message("info:field-further-values")
                self.drop(other)
        for extra in list(item.atoms):
            if extra is not atom:
                self.message("info:field-further-values")
                self.drop(item, extra)

    def pair(self, key, edits):
        """track and disc are the text "n/total"; edits {0: the number's edit, 1: the total's}.  A number "5/12" sets both, "5/" empties the
        total, "5" keeps it; an edited total wins; without a number the text is "/total"; with neither part no item.  The parts are plain text."""
        old = next(iter(self.atoms(key)), None)
        number, _, total = (data_value(key, old.type, old.value) if old is not None else "").partition("/")
        if 0 in edits:
            head, slash, tail = (edits[0] or "").partition("/")
            if "/" in tail:
                raise Refused("AG4_INVALID_ARGUMENT", "a second slash")
            number = head
            if slash:
                total = tail
        if 1 in edits:
            if "/" in (edits[1] or ""):
                raise Refused("AG4_INVALID_ARGUMENT", "a slash in a total")
            total = edits[1] or ""
        if not number and not total:
            for item in self.of(key):
                self.drop(item)
            return
        text = number + "/" + total if total else number
        item, atom = self.set_value(key, lambda existing: encode_mdta(key, text, existing))
        self.keep_only(key, item, atom)


def apply_mdta_changes(keys, ilst, changes):
    """(the new keys box, the new ilst box, message codes).  keys and ilst: the boxes as read, or None when there is no such tag.  A tag that
    goes leaves an empty keys and an empty ilst (S31); a new tag that holds nothing gives (b"", b"")."""
    held = keys is not None or ilst is not None
    empty_keys = mp4_box(b"keys", bytes(8))
    parsed = Mdta.parse(keys if keys is not None else empty_keys, ilst if ilst is not None else mp4_box(b"ilst", b"")) if held else None
    damaged = held and parsed is None
    state, fresh, removed = drive(parsed if parsed is not None else Mdta(), held, damaged, Mdta, changes)
    messages = (state.messages if state is not None else (parsed.messages if parsed is not None else []))
    flags = bytes(4)
    if keys is not None and len(keys) >= 12:
        flags = bytes(keys[8:12])
    gone = mp4_box(b"keys", flags + bytes(4)), mp4_box(b"ilst", b"")
    if state is None:
        new = gone
    elif damaged and not fresh:
        new = bytes(keys), bytes(ilst)
    else:
        if removed:
            state.keys_flags = flags
        new = state.keys_bytes(), state.ilst_bytes()
        if held and has_item(ilst) and not has_item(new[1]):
            new = gone      # S31: taking the last item leaves what removing the tag leaves
    if not held:
        if state is None or not state.items:
            if fresh:
                messages.append("info:empty-not-written")
            new = b"", b""
    elif new == (bytes(keys or b""), bytes(ilst or b"")):
        messages.append("info:unchanged")
    return new[0], new[1], messages


# ---- the tags of a file and the save (S23, S27, S32)

def new_hdlr_of(handler):
    """The hdlr of 33 bytes: zeros but for the handler type (S32, S34)."""
    return mp4_box(b"hdlr", bytes(8) + handler + bytes(13))


class Unit:
    """A tag of the file: its kind, the path of the box it lies in, its number there, and its bytes [start, end)."""
    def __init__(self, kind, path, number, start, end, parent):
        self.kind, self.path, self.number, self.start, self.end, self.parent = kind, path, number, start, end, parent

    @property
    def where(self):
        return "%s#%d" % (self.path, self.number)


def units_of(data, root):
    """The tags the rewrites name: runs of user data and of 3GPP boxes in every udta, mdta (keys to ilst), ilst and ID32 in every meta."""
    out = []
    for node in descend(root):
        if node.type == b"udta":
            counts = {}
            run = None
            for k in node.kids:
                kind = run_kind(k.type)
                if run is not None and run.kind == kind:
                    run.end = k.end
                    continue
                run = None
                if kind is not None:
                    n = counts.get(kind, 0)
                    counts[kind] = n + 1
                    run = Unit(kind, node.path, n, k.start, k.end, node)
                    out.append(run)
        elif node.type == b"meta":
            handler = handler_of(data, node)
            if handler == b"mdta":
                boxes = [k for k in node.kids if k.type in (b"keys", b"ilst")]
                if boxes:
                    out.append(Unit("mdta", node.path, 0, boxes[0].start, boxes[-1].end, node))
            elif handler == b"ID32":
                for n, k in enumerate(x for x in node.kids if x.type == b"ID32"):
                    out.append(Unit("id32", node.path, n, k.start, k.end, node))
            elif child(node, b"ilst") is not None:
                k = child(node, b"ilst")
                out.append(Unit("ilst", node.path, 0, k.start, k.end, node))
    return out


def mdta_boxes(data, unit):
    """(keys or None, ilst or None, the bytes between, keys first) of an mdta unit."""
    keys, ilst = child(unit.parent, b"keys"), child(unit.parent, b"ilst")
    cut = lambda n: None if n is None else bytes(data[n.start:n.end])
    between, keys_first = b"", True
    if keys is not None and ilst is not None:
        first, second = sorted((keys, ilst), key=lambda n: n.start)
        between, keys_first = bytes(data[first.end:second.start]), first is keys
    return cut(keys), cut(ilst), between, keys_first


def is_3gpp_brand(data, root):
    ftyp = root.kids[0] if root.kids and root.kids[0].type == b"ftyp" else None
    if ftyp is None:
        return False
    body = bytes(read(data, ftyp.payload, ftyp.end - ftyp.payload))
    return body[:2] == b"3g" or any(body[i:i + 2] == b"3g" for i in range(8, len(body), 4))


def both_boxes(unit):
    return child(unit.parent, b"keys") is not None and child(unit.parent, b"ilst") is not None


def is_removal(changes):
    return bool(changes) and changes[-1][0] == "remove"


def has_item(ilst):
    """Whether an ilst box holds a box that is not room; a damaged one counts as holding one."""
    top = None if ilst is None else strict_boxes(ilst, 8, len(ilst))
    return ilst is not None and len(ilst) > 8 and (top is None or any(b[0] not in (b"free", b"skip") for b in top[0]))


def empty_mdta(data, unit):
    """keys and ilst with no item: a new tag may take their place, whatever entries the keys hold (S31)."""
    return both_boxes(unit) and not has_item(mdta_boxes(data, unit)[1])


def rewrites_of(data, ops):
    """([(place, new boxes)], messages) of the calls on the tags of a file.  ops: [(kind, where, changes)], where = "<path>#<number>" or "new";
    the changes of a new tag begin with ("add",).  kind: udta, 3gpp, mdta, ilst."""
    root = parse_tree(data)
    units = units_of(data, root)
    rewrites, messages = [], []

    def unit_of(kind, where):
        found = next((u for u in units if u.kind == kind and u.where == where), None)
        if found is None:
            raise Refused("AG4_NOT_FOUND", "%s %s" % (kind, where))
        return found

    removed = {(kind, where) for kind, where, changes in ops if where != "new" and is_removal(changes)}
    places = {}      # the number of a new tag -> the tag whose place it takes
    for number, (kind, where, changes) in enumerate(ops):
        if where != "new":
            continue
        movie = ("moov/meta", "moov/udta/meta") if kind == "mdta" else ("moov/udta/meta",) if kind == "ilst" else ("moov/udta",)
        held = [u for u in units if u.kind == kind and u.path in movie]
        for u in held:
            if (kind, u.where) not in removed and not (kind == "mdta" and not has_item(mdta_boxes(data, u)[1])):
                raise Refused("AG4_UNSUPPORTED", "the movie holds such a tag at %s" % u.path)
        if kind == "mdta":
            # S31: the empty keys and ilst in moov/meta, else in moov/udta/meta, as they are or as this set leaves them
            empty = [u for path in movie for u in held if u.path == path and (both_boxes(u) or (kind, u.where) in removed)]
            if empty:
                places[number] = empty[0]
        else:
            gone = sorted((u for u in held if (kind, u.where) in removed), key=lambda u: u.start)
            if gone:
                places[number] = gone[0]
    taken = {(u.kind, u.where) for u in places.values()}

    for number, (kind, where, changes) in enumerate(ops):
        if where != "new" and (kind, where) in taken:
            continue
        unit = places.get(number) if where == "new" else unit_of(kind, where)
        if where == "new" and unit is not None:
            changes = [("remove",)] + changes
        old = None if unit is None else bytes(data[unit.start:unit.end])
        place = None if unit is None else "%d-%d" % (unit.start, unit.end)
        if kind in ("udta", "3gpp"):
            new, said = (apply_udta_changes if kind == "udta" else apply_asset_changes)(old, changes)
            if unit is None:
                place = "new:udta"
            if where == "new" and new and kind == "3gpp" and not is_3gpp_brand(data, root):
                said = said + ["info:3gpp-brand"]
        elif kind == "ilst":
            new, said = apply_ilst_changes(old, [("set", c[1], c[3]) if c[0] == "set" else c for c in changes])
            new = new or b""
            if unit is None:
                place = "new:ilst"
                if new and is_quicktime(data, root):
                    said = said + ["info:ilst-in-quicktime"]
        else:
            if unit is not None:
                keys, ilst, between, keys_first = mdta_boxes(data, unit)
                new_keys, new_ilst, said = apply_mdta_changes(keys, ilst, changes)
                new = new_keys + between + new_ilst if keys_first else new_ilst + between + new_keys
                written = has_item(new_ilst)
                if where == "new" and not written and (kind, unit.where) not in removed:
                    new, said = old, ["info:empty-not-written"]     # nothing to write: the empty boxes stay as they are
            else:
                new_keys, new_ilst, said = apply_mdta_changes(None, None, changes)
                new = new_hdlr_of(b"mdta") + new_keys + new_ilst if new_keys else b""
                written = bool(new)
                place = "new:meta"
            if where == "new" and written and not is_quicktime(data, root):
                said = said + ["info:mdta-not-quicktime"]
        messages += said
        if new != (old or b""):
            rewrites.append((place, new))
    return rewrites, messages


def save_tags(data, ops, padding, max_padding):
    """(new file, mode, messages, rewrites) of the calls on the tags of a file."""
    rewrites, messages = rewrites_of(data, ops)
    infos = []
    out, mode = plan_mp4_boxes(data, rewrites, padding, max_padding, infos)
    return out, mode, messages + infos, rewrites


def apart_of(data, place):
    """S18, the flag of a place: the boxes on both sides of the run, free and skip not counted, are of one kind."""
    if place.startswith("new:"):
        return False
    start, end = (int(x) for x in place.split("-"))
    parent, first, behind = find_run(parse_tree(data), start, end)
    before = next((k for k in reversed(parent.kids[:first]) if k.type not in ROOM_TYPES), None)
    after = next((k for k in parent.kids[behind:] if k.type not in ROOM_TYPES), None)
    if before is None or after is None:
        return False
    kind = kind_in(parent, before)
    return kind is not None and kind == kind_in(parent, after)


# ---- the check of positions

def mdat_of(root, p):
    """(rank of the mdat that holds p, offset inside it, bytes left in it), or None."""
    rank = 0
    for k in root.kids:
        if k.type == b"mdat":
            if k.start <= p < k.end:
                return rank, p - k.start, k.end - p
            rank += 1
    return None


def check_positions(before, after):
    """Every entry of positions() points at the same bytes (16, fewer at the end of its mdat) as before, and check_fragments: a list of problems."""
    pb, pa = positions(before), positions(after)
    rb, ra = tree_of(before), tree_of(after)
    if [len(v) for _, v in pb] != [len(v) for _, v in pa]:
        return ["tables differ: %r / %r" % ([(n, len(v)) for n, v in pb], [(n, len(v)) for n, v in pa])]
    problems = []
    for (path, old), (_, new) in zip(pb, pa):
        for i, (p, q) in enumerate(zip(old, new)):
            m = mdat_of(rb, p)
            n = min(16, m[2]) if m else 16
            if bytes(before[p:p + n]) != bytes(after[q:q + n]):
                problems.append("%s entry %d: other bytes at %d than at %d" % (path, i, q, p))
            elif m is not None:
                k = mdat_of(ra, q)
                if k is None or k[:2] != m[:2]:
                    problems.append("%s entry %d: not the same place in the mdat" % (path, i))
    return problems + check_fragments(before, after)

# ---------------------------------------------------------------------------------------------------------------------------------------
# The vectors (tests/data/mp4_write/vectors.txt) and their inputs: small files built here, box by box
# ---------------------------------------------------------------------------------------------------------------------------------------

VECTORS_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "mp4_write", "vectors.txt")
BIG = 1 << 20     # a MaxPadding that does not get in the way


def pattern(seed, n):
    """n bytes that differ from place to place, so that a wrong position shows."""
    out = b""
    i = 0
    while len(out) < n:
        out += hashlib.sha256(b"%s %d" % (seed.encode(), i)).digest()
        i += 1
    return out[:n]


def full_box(type4, version, flags, payload):
    return mp4_box(type4, struct.pack(">I", version << 24 | flags) + payload)


def build_trak(number, handler, sizes, offsets, wide=False, external=False, tref=None, saio=None, extra=b"", header="front"):
    """header: whether the tkhd stands in "front", "behind" or is "missing".  A track of len(sizes) chunks of one sample each at `offsets`."""
    entry = {b"soun": b"mp4a", b"vide": b"avc1", b"text": b"text"}[handler]
    stsd = full_box(b"stsd", 0, 0, struct.pack(">I", 1) + mp4_box(entry, bytes(6) + struct.pack(">H", 1) + bytes(8) + struct.pack(">HHHHI", 2, 16, 0, 0, 44100 << 16)))
    if sizes:
        tables = stsd + full_box(b"stts", 0, 0, struct.pack(">III", 1, len(sizes), 1024)) + full_box(b"stsc", 0, 0, struct.pack(">IIII", 1, 1, 1, 1))
    else:       # a track whose samples all stand in fragments
        tables = stsd + full_box(b"stts", 0, 0, bytes(4)) + full_box(b"stsc", 0, 0, bytes(4))
    tables += full_box(b"stsz", 0, 0, struct.pack(">II%dI" % len(sizes), 0, len(sizes), *sizes))
    if wide:
        tables += full_box(b"co64", 0, 0, struct.pack(">I%dQ" % len(offsets), len(offsets), *offsets))
    else:
        tables += full_box(b"stco", 0, 0, struct.pack(">I%dI" % len(offsets), len(offsets), *offsets))
    if saio is not None:
        version, entries = saio
        tables += full_box(b"saio", version, 0, struct.pack(">I%d%s" % (len(entries), "Q" if version else "I"), len(entries), *entries))
    entry = (full_box(external.encode(), 0, 0, struct.pack(">I", 1)) if external in ("imdt", "snim") else full_box(b"url ", 0, 0, b"" if external == "unnamed" else b"file:other\0")
             if external else full_box(b"url ", 0, 1, b""))
    dref = full_box(b"dref", 0, 0, struct.pack(">I", 1) + entry)
    minf = mp4_box(b"minf", mp4_box(b"dinf", dref) + mp4_box(b"stbl", tables))
    mdhd = full_box(b"mdhd", 0, 0, struct.pack(">IIIIHH", 0, 0, 44100, 1024 * len(sizes), 0x55C4, 0))
    hdlr = full_box(b"hdlr", 0, 0, bytes(4) + handler + bytes(12) + b"\0")
    tkhd = full_box(b"tkhd", 0, 3, struct.pack(">IIIII", 0, 0, number, 0, 1024 * len(sizes)) + bytes(60))
    refs = b"" if tref is None else mp4_box(b"tref", mp4_box(b"chap", struct.pack(">I", tref)))
    mdia = mp4_box(b"mdia", mdhd + hdlr + minf)
    return mp4_box(b"trak", {"front": tkhd + refs + mdia, "behind": refs + mdia + tkhd, "missing": refs + mdia}[header] + extra)


def default_items():
    return (ilst_item("©nam", [(1, b"Old title")]) + ilst_item("©ART", [(1, b"Artist")]) + ilst_item("trkn", [(0, pair_value(b"trkn", 3, 12))])
            + ilst_item("©too", [(1, b"Tool 1.0")]) + ilst_item("----:com.apple.iTunes:ISRC", [(1, b"DEA123456789")]))


def meta_box(children, iso=True):
    return mp4_box(b"meta", (bytes(4) if iso else b"") + children)


def qt_text(key, text):
    return mp4_box(key, struct.pack(">HH", len(text), 0) + text)


def free_of(n, type4=b"free"):
    return mp4_box(type4, bytes(n - 8))


def make_iloc(version, items, base_size, offset_size):
    """items = [(construction method, data_reference_index, base, [(extent offset, length)])]."""
    def num(v, n):
        return v.to_bytes(n, "big")
    out = bytes([offset_size << 4 | 4, base_size << 4])
    out += num(len(items), 4 if version == 2 else 2)
    for i, (method, ref, base, extents) in enumerate(items):
        out += num(i + 1, 4 if version == 2 else 2)
        if version:
            out += num(method, 2)
        out += num(ref, 2) + num(base, base_size) + num(len(extents), 2)
        for offset, length in extents:
            out += num(offset, offset_size) + num(length, 4)
    return full_box(b"iloc", version, 0, out)


CHUNK_SIZES = [40, 56, 24]


def build_file(spec):
    """An input of the vectors.  spec: a dict, see LAYOUTS.  The tracks' chunks lie interleaved in the mdat boxes."""
    tracks = spec.get("tracks", [{"handler": b"soun"}])
    mdats = spec.get("mdats", 1)
    chunks = [[pattern("%d.%d" % (t, c), n) for c, n in enumerate(CHUNK_SIZES)] for t in range(len(tracks))]

    def payload_of(m):
        return b"".join(chunks[t][c] for c in range(len(CHUNK_SIZES)) if c % mdats == m for t in range(len(tracks)))

    def assemble(offsets):
        def trak(t):
            d = dict(tracks[t])
            handler = d.pop("handler")
            own = d.pop("offsets", None) or offsets[t]
            saio = d.pop("saio", None)
            if saio is not None:
                saio = (saio, own[:2])
            return build_trak(t + 1, handler, CHUNK_SIZES, own, saio=saio, **d)

        traks = b"".join(trak(t) for t in range(len(tracks)))
        udta = b""
        if spec.get("udta", True):
            kids = spec.get("udta_first", b"")
            if spec.get("meta", True):
                ilst = spec.get("ilst", default_items())
                meta = mp4_box(b"hdlr", bytes(8) + spec.get("handler", b"mdir") + b"appl" + bytes(9)) if spec.get("hdlr", True) else b""
                meta += free_of(spec["ahead"]) if "ahead" in spec else b""
                meta += b"" if ilst is None else mp4_box(b"ilst", ilst)
                meta += spec.get("behind", b"")
                kids += meta_box(meta, spec.get("iso", True))
            udta = mp4_box(b"udta", kids + spec.get("terminator", b""))
        mvhd = full_box(b"mvhd", 0, 0, struct.pack(">IIII", 0, 0, 1000, 70) + bytes(76) + struct.pack(">I", len(tracks) + 1))
        moov_body = mvhd + spec.get("moov_first", b"") + traks + udta + spec.get("moov_last", b"")
        header = spec.get("moov_header", 8)
        if header == 0:
            moov = struct.pack(">I4s", 0, b"moov") + moov_body
        else:
            moov = mp4_box(b"moov", moov_body, header)
        parts = []
        brand = spec.get("brand", b"M4A ")
        if brand is not None:
            parts.append(("x", mp4_box(b"ftyp", brand + bytes(4) + brand + b"isom")))
        for part in spec.get("order", ["moov", "mdat"]):
            if part == "moov":
                parts.append(("x", moov))
            elif part == "mdat":
                parts.extend(("mdat", mp4_box(b"mdat", payload_of(m))) for m in range(mdats))
            elif part == "topmeta":
                parts.append(("x", spec["topmeta"](offsets)))
            else:
                parts.append(("x", part))
        return parts

    offsets = [[0] * len(CHUNK_SIZES) for _ in tracks]
    for _ in range(2):
        parts = assemble(offsets)
        at = 0
        starts = []
        for kind, b in parts:
            if kind == "mdat":
                starts.append(at + 8)
            at += len(b)
        cursor = list(starts)
        offsets = [[0] * len(CHUNK_SIZES) for _ in tracks]
        for c in range(len(CHUNK_SIZES)):
            for t in range(len(tracks)):
                offsets[t][c] = cursor[c % mdats]
                cursor[c % mdats] += CHUNK_SIZES[c]
    return b"".join(b for _, b in assemble(offsets))


def top_meta(version, base_size, offset_size, extra_method=False):
    def make(offsets):
        first = offsets[0]
        if base_size and offset_size:
            items = [(0, 0, first[0], [(0, 40), (first[1] - first[0], 56)])]
        elif base_size:
            items = [(0, 0, first[0], [(0, 40)]), (0, 0, first[1], [(0, 56)])]
        else:
            items = [(0, 0, 0, [(first[0], 40), (first[1], 56)])]
        if extra_method:
            items.append((1, 0, 0, [(4, 8)]))     # in idat: not a file position
        hdlr = full_box(b"hdlr", 0, 0, bytes(4) + b"pict" + bytes(13))
        return full_box(b"meta", 0, 0, hdlr + make_iloc(version, items, base_size, offset_size))
    return make


def in_meco(make):
    return lambda offsets: mp4_box(b"meco", make(offsets))


SOUND_AND_TEXT = [{"handler": b"soun"}, {"handler": b"text"}]
THREE_TRACKS = [{"handler": b"vide", "tref": 3}, {"handler": b"soun", "wide": True, "tref": 3}, {"handler": b"text"}]
UUID_BOX = mp4_box(b"uuid", bytes(range(16)) + b"private")


def layouts():
    """name -> spec.  The layouts of chapter 3 of the design and the cases of S7 to S12."""
    smpb = ilst_item("----:com.apple.iTunes:iTunSMPB", [(1, b" 00000000 00000840 000001CC 0000000000000BF4")])
    mdta = meta_box(mp4_box(b"hdlr", bytes(8) + b"mdta" + bytes(13)) + full_box(b"keys", 0, 0, struct.pack(">II4s", 1, 12, b"mdta") + b"name")
                    + mp4_box(b"ilst", mp4_box(struct.pack(">I", 1), data_atom(1, b"x"))), iso=False)
    frag = {"moov_first": mp4_box(b"mvex", full_box(b"trex", 0, 0, struct.pack(">IIIII", 1, 1, 0, 0, 0))),
            "order": ["moov", mp4_box(b"moof", full_box(b"mfhd", 0, 0, struct.pack(">I", 1))), "mdat", mp4_box(b"mfra", full_box(b"mfro", 0, 0, struct.pack(">I", 24)))]}
    movie_and_track = {"tracks": [{"handler": b"soun", "extra": mp4_box(b"udta", meta_box(
        mp4_box(b"hdlr", bytes(8) + b"mdir" + b"appl" + bytes(9)) + mp4_box(b"ilst", ilst_item("©nam", [(1, b"Track title")])) + free_of(40)))}]}
    return {
        "front_room": {"behind": free_of(200), "order": ["moov", free_of(300), "mdat"]},
        "front_ahead": {"ahead": 120},
        "front_skip_run": {"behind": free_of(40, b"skip") + free_of(24)},
        "front_noroom": {},
        "behind_mdat": {"order": [free_of(8), "mdat", "moov"]},
        "behind_mdat_room": {"behind": free_of(100), "order": ["mdat", "moov"]},
        "room_behind_moov": {"order": ["moov", free_of(120), mp4_box(b"wide", b""), "mdat"]},
        "room_both": {"ahead": 48, "behind": free_of(32), "order": ["moov", free_of(96), "mdat"]},
        "terminator": {"terminator": bytes(4)},
        "no_udta": {"udta": False},
        "no_udta_room_behind": {"udta": False, "order": ["moov", free_of(400), "mdat"]},
        "no_meta": {"meta": False, "udta_first": qt_text(b"\xa9nam", b"User data title"), "terminator": bytes(4)},
        "meta_qt_form": {"iso": False, "behind": free_of(64)},
        "other_handler": {"handler": b"mdta"},
        "qt_udta": {"brand": b"qt  ", "meta": False, "udta_first": qt_text(b"\xa9nam", b"QuickTime title"), "terminator": bytes(4)},
        "qt_mdta": {"brand": b"qt  ", "udta": False, "moov_last": mdta},
        "video_chapters": {"tracks": THREE_TRACKS, "udta_first": full_box(b"chpl", 1, 0, bytes(4) + b"\x01" + bytes(8) + b"\x03One")},
        "video_chapters_behind": {"tracks": THREE_TRACKS, "order": ["mdat", "moov"]},
        "several_mdat": {"tracks": [{"handler": b"soun"}, {"handler": b"vide"}], "mdats": 3, "order": ["moov", UUID_BOX, "mdat", UUID_BOX]},
        "no_ftyp": {"brand": None},
        "iloc_v0": {"topmeta": top_meta(0, 0, 4), "order": ["topmeta", "moov", "mdat"]},
        "iloc_v1": {"topmeta": top_meta(1, 4, 4, True), "order": ["topmeta", "moov", "mdat"]},
        "iloc_v2": {"topmeta": top_meta(2, 8, 0), "order": ["moov", "topmeta", "mdat"]},
        "saio_v0": {"tracks": [{"handler": b"soun", "saio": 0}]},
        "saio_v1": {"tracks": [{"handler": b"soun", "saio": 1}]},
        "external_track": {"tracks": [{"handler": b"soun"}, {"handler": b"soun", "external": True, "offsets": [16, 56, 100000]}]},
        "stale_into_free": {"behind": free_of(64), "aim": (0, "moov/udta/meta", 0)},
        "text_in_free": {"behind": free_of(24) + free_of(300), "tracks": SOUND_AND_TEXT, "aim": (1, "moov/udta/meta", 1)},
        "text_in_free_ahead": {"ahead": 200, "tracks": SOUND_AND_TEXT, "aim": (1, "moov/udta/meta", 0)},
        "text_behind_moov": {"tracks": SOUND_AND_TEXT, "order": ["moov", free_of(200), free_of(300), "mdat"], "aim": (1, "", 1)},
        "text_in_ilst": {"behind": free_of(300), "tracks": SOUND_AND_TEXT, "aim": (1, "moov/udta/meta", None)},
        "unnamed_reference": {"tracks": [{"handler": b"soun"}, {"handler": b"vide", "external": "unnamed"}]},
        "unnamed_reference_of_sound": {"tracks": [{"handler": b"soun", "external": "unnamed"}]},
        "meco": {"topmeta": in_meco(top_meta(1, 0, 4)), "order": ["topmeta", "moov", "mdat"]},
        "trailing_zeros": {"ilst": default_items() + bytes(5), "behind": free_of(200)},
        "no_meta_room_behind": {"meta": False, "udta_first": qt_text(b"\xa9nam", b"User data title"), "order": ["moov", free_of(400), "mdat"]},
        "fragmented_no_udta": dict(frag, udta=False, order=["moov", free_of(400)] + frag["order"][1:]),
        "fragmented": dict(frag, behind=free_of(96)),
        "fragmented_noroom": frag,
        "sidx": {"behind": free_of(96), "order": ["moov", full_box(b"sidx", 0, 0, struct.pack(">IIIIHH", 1, 44100, 0, 0, 0, 0)), "mdat"]},
        "two_moov": {"behind": free_of(96), "order": ["moov", "mdat", mp4_box(b"moov", full_box(b"mvhd", 0, 0, bytes(96)))]},
        "moov_64bit": {"moov_header": 16},
        "moov_to_end": {"moov_header": 0, "order": ["mdat", "moov"]},
        "movie_and_track": movie_and_track,
        "smpb": {"ilst": default_items() + smpb, "behind": free_of(96)},
        "damaged_ilst": {"ilst": struct.pack(">I4s", 400, b"\xa9nam") + bytes(8)},
    }


def input_of(name, without_ilst=False):
    spec = dict(layouts()[name])
    if without_ilst:
        spec["ilst"] = None
    data = build_file(spec)
    if "aim" in spec:     # the first chunk of a track lies in a free box (or in the ilst: None) of the children of `path`
        track, path, number = spec["aim"]
        root = parse_tree(data)
        parent = node_at(root, path) if path else root
        found = [k for k in parent.kids if k.type == (b"ilst" if number is None else b"free")] if parent is not None else []
        stco = [n for n in descend(root) if n.type == b"stco"][track].payload + 8
        if found:
            to = found[number or 0].start + 16
            data = data[:stco] + struct.pack(">I", to) + data[stco + 4:]
            if number is not None:
                data = data[:to] + pattern("aim", 40) + data[to + 40:]
    return data


def quote(v):
    return urllib.parse.quote(v, safe="")


def change_text(changes):
    out = []
    for c in changes:
        parts = [c[0]]
        for i, a in enumerate(c[1:]):
            if a is None:
                parts.append("-")
            elif isinstance(a, bytes):
                parts.append(a.hex())
            elif isinstance(a, int):
                parts.append(str(a))
            else:
                parts.append(quote(a).replace("-", "%2D") if a == "-" else quote(a))
        out.append(":".join(parts))
    return ";".join(out) or "-"


def title(n):
    return [("field", 1, "T" * n)]


def longest_in_place(data, path, padding, max_padding):
    """The length of the longest title that is still saved in place, or None."""
    best = None
    for n in range(0, 1200):
        try:
            if mp4_save(data, path, title(n), padding, max_padding)[1] == "in-place":
                best = n
        except Refused:
            pass
    return best


CHANGES = {
    "text": [("field", 1, "A new title, longer than the old one was")],
    "number": [("field", 9, "7"), ("field", 17, "128")],
    "freeform": [("set", "----:com.example:Mood", "calm")],
    "removal": [("remove",)],
    "shorter": [("field", 1, "T")],
}
CREATION = [("add",), ("field", 1, "Made"), ("field", 9, "1/2")]


def file_cases():
    """(case name, input name, without ilst, ilst path, padding, max_padding, changes)."""
    path = "moov/udta/meta/ilst"
    pad = 64
    for name in layouts():
        p = "moov/trak/udta/meta/ilst" if name == "movie_and_track" else path
        tagged = ilst_of(input_of(name), p) is not None
        for kind, changes in CHANGES.items():
            if not tagged:     # the calls of a tag need a tag: the same calls behind ("add",), and nothing to remove
                if kind == "removal":
                    continue
                changes = [("add",)] + changes
            yield "%s/%s" % (name, kind), name, False, p, pad, BIG, changes
        if p == path:
            yield "%s/creation" % name, name, True, p, pad, BIG, CREATION
        if name in ("damaged_ilst", "other_handler", "qt_udta", "qt_mdta", "no_udta", "no_udta_room_behind", "no_meta", "no_meta_room_behind", "fragmented_no_udta"):
            continue
        n = longest_in_place(input_of(name), p, pad, BIG)
        if n is not None:
            for label, length in (("fit", n), ("one_byte_more", n + 1)):
                yield "%s/%s" % (name, label), name, False, p, pad, BIG, title(length)
            if name in ("front_room", "front_ahead", "room_behind_moov", "room_both", "behind_mdat_room"):
                for rest in (1, 7, 8):
                    yield "%s/rest_%d" % (name, rest), name, False, p, pad, BIG, title(n - rest)
    # S8 and S9 and MaxPadding, S10 and PaddingMp4
    for limit in (8, 64, 250):     # AG4 takes no PaddingMp4 above MaxPadding
        yield "front_room/max_padding_%d" % limit, "front_room", False, path, min(pad, limit), limit, [("field", 1, "T")]
    for padding in (0, 5, 8, 4096):
        yield "front_noroom/padding_%d" % padding, "front_noroom", False, path, padding, BIG, CHANGES["text"]
    for limit in (8, 250):
        yield "front_noroom/remove_max_padding_%d" % limit, "front_noroom", False, path, min(pad, limit), limit, [("remove",)]
        yield "fragmented/remove_max_padding_%d" % limit, "fragmented", False, path, min(pad, limit), limit, [("remove",)]
        yield "fragmented/shorter_max_padding_%d" % limit, "fragmented", False, path, min(pad, limit), limit, CHANGES["shorter"]
    yield "front_noroom/unchanged", "front_noroom", False, path, pad, BIG, [("field", 1, "Old title")]
    yield "front_noroom/remove_add", "front_noroom", False, path, pad, BIG, [("remove",), ("add",), ("field", 1, "Anew")]
    yield "front_noroom/last_item", "front_noroom", False, path, pad, BIG, [("remove_item", i) for i in range(5)]
    yield "front_noroom/add_nothing", "front_noroom", True, path, pad, BIG, [("add",)]
    yield "front_noroom/add_twice", "front_noroom", False, path, pad, BIG, [("add",)]
    yield "front_noroom/no_tag", "front_noroom", True, path, pad, BIG, CHANGES["text"]
    yield "movie_and_track/movie_changed", "movie_and_track", False, path, pad, BIG, CHANGES["text"]
    yield "smpb/remove_smpb", "smpb", False, path, pad, BIG, [("remove_item", 5)]
    png, jpeg, webp = image_file("rgb.png"), image_file("baseline.jpg"), image_file("lossy.webp")
    yield "front_room/cover_add", "front_room", False, path, pad, BIG, [("add_picture", png)]
    yield "front_room/cover_two", "front_room", False, path, pad, BIG, [("add_picture", png), ("add_picture", jpeg)]
    yield "front_noroom/cover_add", "front_noroom", False, path, pad, BIG, [("add_picture", jpeg)]
    yield "front_noroom/cover_untyped", "front_noroom", False, path, pad, BIG, [("add_picture", webp)]
    yield "front_noroom/cover_creation", "front_noroom", True, path, pad, BIG, [("add",), ("add_picture", png)]


def codec_cases():
    """(name, the old ilst box or None, changes): the item codec alone (S1 to S5)."""
    def box(*items):
        return mp4_box(b"ilst", b"".join(items))
    base = box(default_items())
    three = box(ilst_item("©ART", [(1, b"One"), (1, b"Two"), (1, b"Three")]))
    yield "fields_new", None, [("add",)] + [("field", n, v) for n, v in (
        (1, "Title"), (2, "Artist"), (3, "Album"), (4, "Album artist"), (5, "Composer"), (6, "Genre"), (7, "2001"), (13, "Comment"), (14, "Line 1\nLine 2"),
        (15, "© Someone"), (16, "Encoder"), (9, "3/12"), (11, "1"), (12, "2"), (17, "128"), (19, "1"), (18, "DEA123456789"), (21, "-6.20 dB"), (22, "-5.00 dB"))]
    for number in (1, 2, 3, 4, 5, 6, 8, 13, 14, 15, 16, 17, 18, 19, 21, 22):
        yield "field_remove_%d" % number, base, [("field", number, None)]
    yield "rating", base, [("field", 20, "1")]
    yield "rating_remove", base, [("field", 20, None)]
    yield "year_then_date", base, [("field", 7, "1999"), ("field", 8, "2000-01-02")]
    yield "date_then_year", base, [("field", 8, "2000-01-02"), ("field", 7, "1999")]
    yield "empty_text", base, [("field", 1, "")]
    yield "composer_over_com", box(ilst_item("©com", [(1, b"Old")])), [("field", 5, "New")]
    yield "composer_beside_com", box(ilst_item("©com", [(1, b"Old")]), ilst_item("©wrt", [(1, b"Older")])), [("field", 5, "New")]
    yield "encoder_over_enc", box(ilst_item("©enc", [(1, b"Old")])), [("field", 16, "New")]
    gnre = box(ilst_item("gnre", [(0, b"\x00\x12")]), ilst_item("©nam", [(1, b"x")]))
    yield "genre_over_gnre", gnre, [("field", 6, "Jazz")]
    yield "gnre_by_key", gnre, [("set", "gnre", "9")]
    yield "gnre_by_key_text", gnre, [("set", "gnre", "Rock")]
    for label, changes in (("number_only", [("field", 9, "5")]), ("total_only", [("field", 10, "20")]), ("both", [("field", 9, "5/6")]),
                           ("empty_total", [("field", 9, "5/")]), ("total_wins", [("field", 10, "9"), ("field", 9, "5/6")]),
                           ("number_removed", [("field", 9, None)]), ("total_removed", [("field", 10, "")]), ("both_removed", [("field", 9, None), ("field", 10, None)]),
                           ("too_large", [("field", 9, "65536")]), ("largest", [("field", 9, "65535/65535")]), ("not_a_number", [("field", 9, "one")]),
                           ("two_slashes", [("field", 9, "1/2/3")]), ("slash_in_total", [("field", 10, "1/2")]), ("disc", [("field", 11, "2/3")]),
                           ("same", [("field", 9, "3")]), ("by_key", [("set", "trkn", "4")]), ("by_key_both", [("set", "disk", "1/2")]),
                           ("by_key_bad", [("set", "trkn", "4/")])):
        yield "pair_" + label, base, changes
    for label, type_, value in (("text", 1, b"10/120"), ("text_number", 1, b"7\0"), ("text_words", 1, b"ten of 120"), ("integer", 21, b"\0\x07"), ("large_integer", 21, bytes(3) + b"\x03\0\x0c\0\0"),
                                ("binary", 0, b"\0\x03"), ("six_bytes", 0, struct.pack(">HHH", 0, 3, 12))):
        old = box(ilst_item("trkn", [(type_, value)]))
        yield "pair_over_%s" % label, old, [("field", 9, "5")]
        yield "pair_total_over_%s" % label, old, [("field", 10, "20")]
        yield "pair_both_over_%s" % label, old, [("field", 9, "5/20")]
        yield "pair_removed_over_%s" % label, old, [("field", 9, None)]
    yield "disk_of_8_bytes", box(ilst_item("disk", [(0, struct.pack(">HHHH", 0, 1, 2, 0))])), [("field", 11, "2")]
    for key in ("cpil", "pgap", "pcst", "hdvd", "shwm", "stik", "rtng", "akID", "tmpo", "©mvi", "©mvc", "tvsn", "tves", "cnID", "geID", "atID", "sfID",
                "cmID", "plID", "gnre"):
        yield "int_" + quote(key), box(), [("set", key, "1")]
    yield "tmpo_not_a_number", base, [("field", 17, "abc")]
    yield "tmpo_too_large", base, [("set", "tmpo", "65536")]
    yield "tmpo_keeps_width", box(ilst_item("tmpo", [(21, b"\x01")])), [("set", "tmpo", "100")]
    yield "tmpo_width_too_small", box(ilst_item("tmpo", [(21, b"\x01")])), [("set", "tmpo", "300")]
    for type_, value, text in ((0, b"\0\x78", "128"), (22, b"\0\x78", "65535"), (66, b"\0\x78", "-1"), (76, b"\0\x78", "65535"), (76, b"\0\x78", "-1"), (1, b"120", "128")):
        yield "tmpo_of_type_%d_%s" % (type_, text), box(ilst_item("tmpo", [(type_, value)])), [("set", "tmpo", text)]
    yield "integer_of_unknown_key", box(ilst_item("abcd", [(21, b"\0\x05")])), [("set", "abcd", "7")]
    yield "integer_of_unknown_key_text", box(ilst_item("abcd", [(21, b"\0\x05")])), [("set", "abcd", "seven")]
    for label, value in (("byte", b"\x05"), ("three_bytes", b"\0\0\x05"), ("five_bytes", bytes(4) + b"\x05"), ("nothing", b"")):
        yield "stik_without_type_" + label, box(ilst_item("stik", [(0, value)])), [("set", "stik", "6")]
    for label, names in (("upper", ("REPLAYGAIN_TRACK_GAIN",)), ("both", ("Replaygain_Track_Gain", "replaygain_track_gain")), ("twice", ("REPLAYGAIN_TRACK_GAIN",) * 2)):
        old = box(*[ilst_item("----:com.apple.iTunes:" + n, [(1, b"-6.20 dB")]) for n in names], ilst_item("----:com.apple.iTunes:isrc", [(1, b"old")]))
        yield "gain_spelling_" + label, old, [("field", 21, "-1.00 dB")]
        yield "gain_spelling_%s_removed" % label, old, [("field", 21, None), ("field", 18, "new")]
    yield "compilation_two", base, [("field", 19, "2")]
    yield "freeform_colons", base, [("set", "----:a:b:c", "v")]
    yield "freeform_change", base, [("set", "----:com.apple.iTunes:ISRC", "NEW")]
    for key in ("free", "skip", "----", "toolong", "abc", "0x1234", "caf\u00e9", "\u00a9n\tm", "----:mean", "----::name"):
        yield "bad_key_" + quote(key), base, [("set", key, "v")]
    yield "hex_key", base, [("set", "0x00000001", "v")]
    yield "hex_key_names_nam", base, [("set", "0xA96E616D", "Hex")]
    yield "utf16_becomes_utf8", box(ilst_item("©nam", [(2, "Old".encode("utf-16-be"))])), [("field", 1, "New")]
    yield "locale_stays", box(mp4_box(b"\xa9nam", data_atom(1, b"Old", 0x1234))), [("field", 1, "New")]
    yield "set_bytes_keeps_type", base, [("set_bytes", "©nam", b"raw")]
    yield "set_bytes_new", base, [("set_bytes", "abcd", bytes(range(8)))]
    yield "set_first_of_three", three, [("set", "©ART", "First")]
    yield "replace_second_of_three", three, [("replace", 1, "Second")]
    yield "remove_second_of_three", three, [("remove_item", 1)]
    yield "append", three, [("append", 0, "Four")]
    yield "field_over_three", three, [("field", 2, "Only")]
    yield "append_to_number", base, [("append", 2, "5")]
    yield "append_binary", box(ilst_item("abcd", [(0, b"\0\1")])), [("append", 0, "x")]
    yield "replace_removed", base, [("remove_item", 0), ("replace", 0, "x")]
    yield "replace_dropped_by_field", three, [("field", 2, "Only"), ("replace", 2, "x")]
    yield "append_dropped_by_field", three, [("field", 2, "Only"), ("append", 1, "x")]
    yield "remove_dropped_by_field", three, [("field", 2, "Only"), ("remove_item", 2)]
    yield "replace_unknown", base, [("replace", 99, "x")]
    yield "replace_then_replace", base, [("replace", 0, "a"), ("replace", 0, "b")]
    yield "new_then_replace", base, [("set", "©alb", "a"), ("replace", 5, "b")]
    yield "remove_then_set", base, [("remove",), ("set", "©nam", "x")]
    cover = mp4_box(b"name", bytes(4) + b"n")
    yield "other_children_stay", box(mp4_box(b"\xa9nam", data_atom(1, b"Old") + cover)), [("field", 1, "New")]
    yield "free_inside_stays", box(free_of(12), ilst_item("©nam", [(1, b"Old")])), [("field", 1, "New")]
    yield "all_items_gone", box(ilst_item("©nam", [(1, b"Old")])), [("field", 1, None)]
    damaged = box(struct.pack(">I4s", 400, b"\xa9nam"))
    yield "damaged_change", damaged, [("field", 1, "New")]
    yield "damaged_remove", damaged, [("remove",)]
    smpb = box(default_items(), ilst_item("----:com.apple.iTunes:iTunSMPB", [(1, b" 0 840")]))
    yield "smpb_changed", smpb, [("set", "----:com.apple.iTunes:iTunSMPB", " 0 0")]
    yield "smpb_removed", smpb, [("remove",)]
    yield "smpb_made", base, [("set", "----:com.apple.iTunes:iTunSMPB", " 0 0")]
    yield "smpb_untouched", smpb, [("field", 1, "New")]
    png, jpeg, bmp, webp = image_file("rgb.png"), image_file("baseline.jpg"), image_file("rgba.bmp"), image_file("lossy.webp")
    name = ilst_item("\u00a9nam", [(1, b"Old")])
    one = box(name, ilst_item("covr", [(13, jpeg)]))
    two = box(ilst_item("covr", [(13, jpeg), (14, png)]), name)
    ranks = sum(len(x.atoms) for x in parse_ilst(base)[1])
    hollow = mp4_box(b"\xa9cmt", mp4_box(b"mean", bytes(5)))
    yield "hollow_item_field", box(hollow, name), [("field", 13, "New")]
    yield "hollow_item_set", box(hollow, name), [("set", "\u00a9cmt", "New")]
    yield "hollow_item_untouched", box(hollow, name), [("field", 2, "New")]
    yield "hollow_covr", box(mp4_box(b"covr", mp4_box(b"name", bytes(4) + b"front")), name), [("add_picture", png)]
    zeros = mp4_box(b"ilst", name + bytes(7))
    yield "zeros_behind_the_items", zeros, [("field", 2, "New")]
    yield "zeros_behind_the_items_untouched", zeros, [("field", 1, "New")]
    yield "zeros_behind_the_items_cover", zeros, [("add_picture", png)]
    isrc = mp4_box(b"mean", bytes(4) + b"com.apple.iTunes") + mp4_box(b"name", bytes(4) + b"ISRC")
    yield "zeros_behind_the_name", box(mp4_box(b"----", isrc + bytes(4)), name), [("field", 18, "NEW")]
    yield "zeros_behind_a_value", box(mp4_box(b"\xa9nam", data_atom(1, b"Old") + bytes(3))), [("append", 0, "Two"), ("field", 13, "New")]
    yield "zeros_alone_in_an_item", box(mp4_box(b"\xa9cmt", bytes(4)), name), [("field", 13, "New")]
    yield "cover_first", base, [("add_picture", jpeg)]
    yield "cover_second", one, [("add_picture", png)]
    yield "cover_two_in_one_set", base, [("add_picture", bmp), ("add_picture", webp)]
    yield "cover_new_list", None, [("add",), ("add_picture", jpeg), ("field", 1, "Title")]
    yield "cover_remove_first", two, [("remove_item", 0)]
    yield "cover_remove_second", two, [("remove_item", 1)]
    yield "cover_remove_last", one, [("remove_item", 1)]
    yield "cover_remove_only_item", box(ilst_item("covr", [(13, jpeg)])), [("remove_item", 0)]
    yield "cover_add_then_remove", base, [("add_picture", png), ("remove_item", ranks)]
    yield "cover_add_in_new_list_then_remove", None, [("add",), ("add_picture", jpeg), ("remove_item", 0)]
    yield "cover_behind_other_child", box(mp4_box(b"covr", data_atom(13, jpeg) + mp4_box(b"name", bytes(4) + b"front"))), [("add_picture", png)]
    yield "cover_into_empty_covr", box(mp4_box(b"covr", b""), name), [("add_picture", png)]
    yield "cover_into_the_last_covr", box(ilst_item("covr", [(13, jpeg)]), name, ilst_item("covr", [(14, png)])), [("add_picture", bmp)]
    yield "cover_set_bytes_keeps_type", two, [("set_bytes", "covr", png)]
    yield "cover_set_bytes_new", base, [("set_bytes", "covr", png)]
    yield "cover_set_text", one, [("set", "covr", "x")]
    yield "cover_replace_text", one, [("replace", 1, "x")]
    yield "cover_append_text", one, [("append", 1, "x")]


class Sparse:
    """A file of `head` and then `zeros` zero bytes, without the bytes of the zeros."""
    def __init__(self, head, zeros):
        self.head, self.zeros = head, zeros

    def __len__(self):
        return len(self.head) + self.zeros

    def __getitem__(self, s):
        start, stop, _ = s.indices(len(self))
        return self.head[start:stop] + bytes(max(0, stop - max(start, len(self.head))))


def sparse_plan(head, zeros, changes, padding):
    """(new head, mode) of the save of a Sparse file: everything but the zeros."""
    data = Sparse(head, zeros)
    old = ilst_of(data)
    new, _ = apply_ilst_changes(old, changes)
    pieces, mode = plan_mp4_pieces(data, "moov/udta/meta/ilst", new, padding, BIG)
    out = b""
    for p in pieces:
        out += p[1] if p[0] == "bytes" else head[p[1]:min(p[2], len(head))]
    total = sum(map(piece_length, pieces))
    assert total == len(out) + zeros
    return out, mode


def sparse_head(entries, zeros):
    """ftyp, moov with one track per list of entries, and the header of an mdat of `zeros` bytes."""
    def make(values):
        traks = b"".join(build_trak(i + 1, b"soun", [16] * len(v), v) for i, v in enumerate(values))
        meta = meta_box(new_hdlr() + mp4_box(b"ilst", ilst_item("©nam", [(1, b"Old title")])))
        moov = mp4_box(b"moov", full_box(b"mvhd", 0, 0, bytes(96)) + traks + mp4_box(b"udta", meta))
        return mp4_box(b"ftyp", b"M4A " + bytes(4)) + moov + struct.pack(">I4sQ", 1, b"mdat", 16 + zeros)
    return make(entries)


def sparse_cases():
    """(name, head, zeros, changes, padding): entries at the 4 GiB limit (S11)."""
    zeros = 1 << 32
    changes = [("field", 1, "A title that is longer than the old one")]
    padding = 64
    small = sparse_head([[1000], [1000]], zeros)
    growth = len(sparse_plan(sparse_head([[len(small)], [len(small)]], zeros), zeros, changes, padding)[0]) - len(small)
    top = 0xFFFFFFFF - growth
    for name, entries in (("one_table_at_the_limit", [[top]]), ("one_table_one_byte_more", [[top + 1]]),
                          ("first_widening_pushes_the_second", [[top + 1, top + 2], [top - 3]]),
                          ("second_still_fits", [[top + 1, top + 2], [top - 8]]),
                          ("already_wide_enough", [[1000], [2000]])):
        yield name, sparse_head(entries, zeros), zeros, changes, padding


def vector_lines():
    """The lines of the vector file, and what --selftest-write checks again: [(case, input, output, mode)]."""
    lines = [
        "# The vectors of writing MP4 files (step 8a), written by: py -3.11 -I tools/check/mp4_reference.py --vectors",
        "# Do not edit.  Fields are separated by one blank; '-' means none.",
        "#",
        "# input <name> <hex of the file>                 an input of the cases below (names end in '-bare' when the file has no ilst)",
        "# case <name> <input> <ilst path> <PaddingMp4> <MaxPadding> <changes> <new ilst hex> <mode|status> <length> <sha256 of the file> <messages>",
        "#     the save of the whole file.  mode: in-place | rebuild; a refusal gives the status instead and '-' for length and sha256 (and, when",
        "#     the changes are refused, for the new ilst).  '-' as new ilst: the file has no ilst afterwards.",
        "# ilst <name> <old ilst hex> <changes> <new ilst hex|status> <messages>          the item codec alone",
        "# sparse <name> <hex of the head> <zeros> <PaddingMp4> <changes> <mode> <hex of the new head>",
        "#     the file is the head followed by <zeros> zero bytes (the payload of its mdat); the new file is the new head followed by the same",
        "#     zeros.  MaxPadding is 1048576, the ilst path moov/udta/meta/ilst.",
        "#",
        "# ilst path: the boxes from the top, separated by '/', name[n] for the n-th further sibling of a name (n from 1).",
        "# changes: calls separated by ';', their parts by ':', text parts percent-encoded (UTF-8), bytes as hex, '-' for no value:",
        "#     add  remove  field:<AG4_FIELD number>:<value|->  set:<key>:<value>  set_bytes:<key>:<hex>  append:<index>:<value>",
        "#     replace:<index>:<value>  remove_item:<index>      index: the rank of a data atom over all items of the ilst, from 0",
        "#     add_picture:<hex>   a cover behind the last one, its type by its bytes (13 JPEG, 14 PNG, 27 BMP, else 0)",
        "# messages: codes separated by ',': the list in tools/check/mp4_reference.py (info:..., warning:...).",
    ]
    checks = []
    inputs = {}
    cases = []
    for name, source, bare, path, padding, limit, changes in file_cases():
        key = source + ("-bare" if bare else "")
        if key not in inputs:
            inputs[key] = input_of(source, bare)
        data = inputs[key]
        new = None
        try:
            old = ilst_of(data, path)
            new, messages = apply_ilst_changes(old, changes)
            messages = messages + mp4_messages(data, path, new)
            infos = []
            out, mode = (data, "in-place") if new == old else plan_mp4(data, path, new, padding, limit, infos)
            messages = messages + infos
            checks.append((name, data, out, mode))
            result = "%s %d %s %s" % (mode, len(out), hashlib.sha256(out).hexdigest(), ",".join(messages) or "-")
            box = new.hex() if new is not None else "-"
        except Refused as r:
            result = "%s - - -" % r.status
            box = new.hex() if new is not None else "-"
        cases.append("case %s %s %s %d %d %s %s %s" % (name, key, path, padding, limit, change_text(changes), box, result))
    lines += ["input %s %s" % (k, v.hex()) for k, v in inputs.items()]
    lines += cases
    for name, old, changes in codec_cases():
        try:
            new, messages = apply_ilst_changes(old, changes)
            result = "%s %s" % (new.hex() if new is not None else "-", ",".join(messages) or "-")
        except Refused as r:
            result = "%s -" % r.status
        lines.append("ilst %s %s %s %s" % (name, old.hex() if old is not None else "-", change_text(changes), result))
    for name, head, zeros, changes, padding in sparse_cases():
        out, mode = sparse_plan(head, zeros, changes, padding)
        lines.append("sparse %s %s %d %d %s %s %s" % (name, head.hex(), zeros, padding, change_text(changes), mode, out.hex()))
    return lines, checks


def vector_problems(name, before, after, mode):
    """The position check of a case."""
    return check_positions(before, after)


def write_vectors():
    lines, checks = vector_lines()
    problems = ["%s: %s" % (name, p) for name, before, after, mode in checks for p in vector_problems(name, before, after, mode)]
    for p in problems:
        print("FAIL " + p)
    if problems:
        return 1
    with open(VECTORS_PATH, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    kinds = {}
    for line in lines:
        if not line.startswith("#"):
            kinds[line.split(" ")[0]] = kinds.get(line.split(" ")[0], 0) + 1
    print("%s: %d inputs, %d file cases, %d codec cases, %d sparse cases" % (os.path.normpath(VECTORS_PATH), kinds["input"], kinds["case"], kinds["ilst"], kinds["sparse"]))
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------
# The vectors of step 8b (tests/data/mp4_write/vectors_8b.txt)
# ---------------------------------------------------------------------------------------------------------------------------------------

VECTORS_8B_PATH = os.path.join(os.path.dirname(VECTORS_PATH), "vectors_8b.txt")


def rec(language, text):
    """A record of a (c) box: language = "eng", "mac:<n>" or the 16 bits; text = str (UTF-8) or bytes."""
    code = language if isinstance(language, int) else language_code(language)
    raw = text.encode("utf-8") if isinstance(text, str) else text
    return struct.pack(">HH", len(raw), code) + raw


def cbox(key, *records, header=8):
    return mp4_box(udta_key(key), b"".join(records), header)


def asset(key, body, version=0):
    return full_box(key.encode("ascii"), version, 0, body)


def lang16(language):
    return struct.pack(">H", language_code(language))


def text_asset(key, text, language="eng"):
    return asset(key, lang16(language) + text.encode("utf-8") + b"\0")


def keys_box(*names):
    """names: str (namespace mdta) or (namespace, bytes)."""
    out = b""
    for n in names:
        ns, value = (b"mdta", n.encode("utf-8")) if isinstance(n, str) else n
        out += struct.pack(">I4s", 8 + len(value), ns) + value
    return full_box(b"keys", 0, 0, struct.pack(">I", len(names)) + out)


def mdta_item(index, *values, extra=b""):
    """values: (type, bytes) or (type, bytes, locale)."""
    return mp4_box(struct.pack(">I", index), extra + b"".join(data_atom(v[0], v[1], v[2] if len(v) > 2 else 0) for v in values))


def mdta_ilst(*items):
    return mp4_box(b"ilst", b"".join(items))


def mdta_meta(keys, ilst, between=b"", behind=b"", iso=False, ilst_first=False):
    body = ilst + between + keys if ilst_first else keys + between + ilst
    return meta_box(new_hdlr_of(b"mdta") + body + behind, iso)


def plain_mdta():
    return (keys_box("com.apple.quicktime.title", "com.apple.quicktime.artist"),
            mdta_ilst(mdta_item(1, (1, b"Old title")), mdta_item(2, (1, b"Old artist"))))


def udta_run():
    return cbox("©nam", rec("und", "Old title")) + cbox("©ART", rec("und", "Old artist"))


def asset_run():
    return text_asset("titl", "Old title") + text_asset("gnre", "Rock")


def id3_stub(n):
    """An ID3v2.4 tag of n bytes, its body one TIT2 frame and zeros."""
    frame = b"TIT2" + struct.pack(">I", 3) + b"\0\0" + b"\3ab"
    body = frame + bytes(n - 10 - len(frame))
    size = len(body)
    return b"ID3\4\0\0" + bytes([(size >> 21) & 127, (size >> 14) & 127, (size >> 7) & 127, size & 127]) + body


def id32_box(n=60, language="und"):
    return full_box(b"ID32", 0, 0, lang16(language) + id3_stub(n))


def id32_meta_content(box):
    return bytes(4) + new_hdlr_of(b"ID32") + box


def id32_meta(*boxes, behind=b""):
    return mp4_box(b"meta", bytes(4) + new_hdlr_of(b"ID32") + b"".join(boxes) + behind)


# ---- the codec cases

def udta_cases():
    one = udta_run()
    three = cbox("©nam", rec("eng", "English"), rec("deu", "Deutsch"), rec("mac:11", b"\x93\xfa\x96\x7b")) + cbox("©ART", rec("und", "A"))
    yield "new_fields", None, [("add",)] + [("field", n, v) for n, v in ((1, "Title"), (2, "Artist"), (3, "Album"), (5, "Composer"), (6, "Genre"),
                                             (7, "2001"), (13, "Comment"), (15, "Copyright"), (16, "Encoder"), (18, "DEA123456789"))]
    yield "new_nothing", None, [("add",)]
    yield "add_over_tag", one, [("add",)]
    yield "no_tag", None, [("set", "©nam", None, "x")]
    yield "remove", one, [("remove",)]
    yield "remove_add", one, [("remove",), ("add",), ("field", 1, "Anew")]
    yield "unchanged", one, [("set", "©nam", None, "Old title")]
    yield "set_first_record", three, [("set", "©nam", None, "New")]
    yield "focus2_english", three, [("set", "©nam", "eng", "New English")]
    yield "focus2_german", three, [("set", "©nam", "deu", "Neu")]
    yield "new_language", three, [("set", "©nam", "fra", "Francais")]
    yield "new_language_mac", three, [("set", "©nam", "mac:1", "Français")]
    yield "new_key", one, [("set", "©too", None, "Tool")]
    yield "new_key_language", one, [("set", "©too", "deu", "Werkzeug")]
    yield "new_box_position", cbox("©nam", rec("und", "a")) + cbox("©day", rec("und", "1999")), [("set", "©ART", None, "b")]
    yield "empty_text", one, [("set", "©nam", None, "")]
    yield "utf16_becomes_utf8", cbox("©nam", rec("eng", b"\xfe\xff" + "Old".encode("utf-16-be"))), [("set", "©nam", None, "New é")]
    yield "same_language_twice", cbox("©nam", rec("eng", "one"), rec("eng", "two")), [("set", "©nam", "eng", "New")]
    yield "other_languages_no_warning", three, [("set", "©nam", None, "New")]
    yield "64bit_header", cbox("©nam", rec("und", "Old"), header=16), [("set", "©nam", None, "New longer")]
    yield "tail_of_box", mp4_box(b"\xa9nam", rec("und", "Old") + b"\0\0"), [("set", "©nam", "deu", "Neu")]
    yield "hollow_box", mp4_box(b"\xa9cmt", b"") + one, [("set", "©cmt", None, "c")]
    yield "hollow_box_stays_alone", mp4_box(b"\xa9cmt", b"") + cbox("©nam", rec("und", "a")), [("remove_item", 0)]
    mac = cbox("©nam", rec("mac:0", b"Old"))
    yield "mac_roman_euro", mac, [("set", "©nam", None, "€ é Ω")]
    yield "mac_roman_named", mac, [("set", "©nam", "mac:0", "€ é")]
    yield "mac_double_acute_unnamed", mac, [("set", "©nam", None, "Erdős")]
    yield "mac_double_acute_named", mac, [("set", "©nam", "mac:0", "Erdős")]
    japanese = cbox("©nam", rec("mac:11", b"\x93\xfa"))
    yield "mac_japanese_unnamed", japanese, [("set", "©nam", None, "Title")]
    yield "mac_japanese_named", japanese, [("set", "©nam", "mac:11", "Title")]
    yield "mac_japanese_new_named", one, [("set", "©nam", "mac:11", "Title")]
    yield "mac_becomes_und_beside_und", cbox("©nam", rec("mac:0", "a"), rec("und", "b")), [("set", "©nam", None, "ő")]
    yield "mac_becomes_und_field", cbox("©nam", rec("mac:0", "a"), rec("und", "b")), [("field", 1, "ő")]
    yield "replace_mac_japanese", japanese, [("replace", 0, "Title")]
    yield "replace_mac_roman", mac, [("replace", 0, "é")]
    yield "replace_second", three, [("replace", 1, "Zwei")]
    yield "replace_unknown", one, [("replace", 9, "x")]
    yield "remove_second", three, [("remove_item", 1)]
    yield "remove_last_of_box", one, [("remove_item", 1)]
    yield "remove_everything", one, [("remove_item", 0), ("remove_item", 1)]
    yield "new_then_replace", one, [("set", "©alb", None, "a"), ("replace", 2, "b")]
    yield "replace_removed", one, [("remove_item", 0), ("replace", 0, "x")]
    yield "replace_dropped_by_field", three, [("field", 1, "Only"), ("replace", 1, "x")]
    yield "append", one, [("append", 0, "x")]
    yield "append_unknown", one, [("append", 9, "x")]
    yield "picture", one, [("add_picture", image_file("baseline.jpg"), 0, None)]
    yield "bytes_new_record", one, [("set_bytes", "©nam", lang16("deu") + b"Neu")]
    yield "bytes_change", three, [("set_bytes", "©nam", lang16("mac:11") + b"\x82\xa0")]
    yield "bytes_new_box", one, [("set_bytes", "©too", struct.pack(">H", 0) + bytes(range(8)))]
    yield "bytes_language_only", one, [("set_bytes", "©nam", lang16("und"))]
    yield "bytes_one_byte", one, [("set_bytes", "©nam", b"\x55")]
    yield "bytes_empty", one, [("set_bytes", "©nam", b"")]
    yield "bytes_65535", one, [("set_bytes", "©nam", lang16("und") + b"a" * 65535)]
    yield "bytes_65536", one, [("set_bytes", "©nam", lang16("und") + b"a" * 65536)]
    yield "text_65535", one, [("set", "©nam", None, "a" * 65535)]
    yield "text_65536", one, [("set", "©nam", None, "a" * 65536)]
    for key in ("nam", "©na", "©name", "©n\tm", "ABCD", "0x6E616D20", "0xA96E61", ""):
        yield "bad_key_" + (quote(key) or "empty"), one, [("set", key, None, "v")]
    yield "hex_key_names_nam", one, [("set", "0xA96E616D", None, "v")]
    yield "hex_key_new", one, [("set", "0xA9000102", None, "v")]
    for language in ("en", "ENG", "mac:1024", "mac:", "e1g"):
        yield "bad_language_" + quote(language), one, [("set", "©nam", language, "v")]
    both = cbox("©ART", rec("und", "a")) + cbox("©prf", rec("und", "p"))
    yield "field_artist_over_two_names", both, [("field", 2, "New")]
    yield "field_artist_holds_prf", cbox("©prf", rec("deu", "p")), [("field", 2, "New")]
    yield "field_comment_holds_inf", cbox("©inf", rec("und", "i")), [("field", 13, "New")]
    yield "field_over_languages", three, [("field", 1, "Only")]
    yield "field_remove", both + three, [("field", 2, None)]
    yield "field_remove_absent", one, [("field", 13, None)]
    yield "year_then_date", one, [("field", 7, "1999"), ("field", 8, "2000-01-02")]
    yield "date_then_year", one, [("field", 8, "2000-01-02"), ("field", 7, "1999")]
    for number in (4, 9, 10, 11, 12, 14, 17, 19, 20, 21, 22):
        yield "field_%d_has_no_name" % number, one, [("field", number, "1")]
    yield "field_unknown", one, [("field", 99, "1")]
    damaged = mp4_box(b"\xa9nam", struct.pack(">HH", 200, 0x55C4) + b"short")
    yield "damaged_change", damaged, [("set", "©nam", None, "x")]
    yield "damaged_remove", damaged, [("remove",)]


def asset_cases():
    loci_body = lang16("eng") + b"Place\0" + b"\x01" + struct.pack(">iii", 1 << 16, 2 << 16, 3 << 16) + b"Astro\0Notes\0"
    rtng_body = b"ABCDCRIT" + lang16("eng") + b"Rated\0"
    clsf_body = b"ENTY" + struct.pack(">H", 7) + lang16("eng") + b"Class\0"
    kywd_body = lang16("eng") + bytes([2, 4]) + b"one\0" + bytes([4]) + b"two\0"
    albm_body = lang16("eng") + b"Album\0\x07"
    full = (text_asset("titl", "English") + text_asset("titl", "Deutsch", "deu") + text_asset("gnre", "Rock") + asset("albm", albm_body)
            + asset("rtng", rtng_body) + asset("clsf", clsf_body) + asset("kywd", kywd_body) + asset("loci", loci_body)
            + asset("yrrc", struct.pack(">H", 2003)) + asset("urat", bytes(3) + b"\x28"))
    one = asset_run()
    yield "new_texts", None, [("add",)] + [("set", k, None, "Text " + k) for k in ("titl", "dscp", "cprt", "perf", "auth", "gnre", "coll", "albm", "kywd")] + [
        ("set", "yrrc", None, "2024"), ("set", "urat", None, "30")]
    yield "new_fields", None, [("add",)] + [("field", n, v) for n, v in ((1, "Title"), (2, "Artist"), (3, "Album"), (6, "Genre"), (7, "2001"),
                                                                          (13, "Comment"), (15, "Copyright"))]
    yield "new_nothing", None, [("add",)]
    yield "remove", one, [("remove",)]
    yield "unchanged", one, [("set", "titl", None, "Old title")]
    for key in ("titl", "gnre"):
        yield "set_" + key, full, [("set", key, None, "New " + key)]
    yield "set_titl_deu", full, [("set", "titl", "deu", "Neu")]
    yield "set_titl_new_language", full, [("set", "titl", "fra", "Titre")]
    for key in ("albm", "rtng", "clsf", "loci", "kywd"):
        yield "set_" + key, full, [("set", key, None, "New é")]
    yield "set_yrrc", full, [("set", "yrrc", None, "65535")]
    yield "set_yrrc_zero", full, [("set", "yrrc", None, "0")]
    yield "yrrc_too_large", full, [("set", "yrrc", None, "65536")]
    yield "yrrc_not_a_number", full, [("set", "yrrc", None, "about 2000")]
    yield "set_urat", full, [("set", "urat", None, "255")]
    yield "urat_too_large", full, [("set", "urat", None, "256")]
    yield "yrrc_with_language", full, [("set", "yrrc", "eng", "2000")]
    yield "new_rtng_by_text", one, [("set", "rtng", None, "x")]
    yield "new_clsf_by_text", one, [("set", "clsf", None, "x")]
    yield "new_loci_by_text", one, [("set", "loci", None, "x")]
    yield "new_rtng_language_by_text", full, [("set", "rtng", "deu", "x")]
    yield "thmb_by_text", one, [("set", "thmb", None, "x")]
    yield "new_albm", one, [("set", "albm", None, "A")]
    yield "albm_without_track", asset("albm", lang16("eng") + b"Album\0"), [("set", "albm", None, "New")]
    yield "utf16_becomes_utf8", asset("titl", lang16("eng") + b"\xfe\xff" + "Old".encode("utf-16-be") + b"\0\0"), [("set", "titl", None, "New")]
    yield "zero_inside", one, [("set", "titl", None, "a\0b")]
    yield "empty_text", one, [("set", "titl", None, "")]
    yield "two_titles", text_asset("titl", "a") + text_asset("titl", "b"), [("set", "titl", None, "c")]
    yield "bad_key", one, [("set", "abcd", None, "x")]
    yield "bad_language_mac", one, [("set", "titl", "mac:0", "x")]
    yield "bad_language", one, [("set", "titl", "en", "x")]
    yield "kywd_set_254", one, [("set", "kywd", None, "k" * 254)]
    yield "kywd_set_255", one, [("set", "kywd", None, "k" * 255)]
    yield "kywd_append", full, [("append", 6, "three")]
    yield "kywd_append_254", full, [("append", 6, "k" * 254)]
    yield "kywd_append_255_bytes", full, [("append", 6, "k" * 255)]
    many = asset("kywd", lang16("eng") + bytes([254]) + b"\x02k\0" * 254)
    yield "kywd_255th", many, [("append", 0, "last")]
    yield "kywd_256th", many, [("append", 0, "last"), ("append", 0, "more")]
    yield "append_to_titl", one, [("append", 0, "x")]
    yield "replace_titl", full, [("replace", 1, "Zwei")]
    yield "replace_rtng", full, [("replace", 4, "New")]
    yield "replace_urat", full, [("replace", 9, "10")]
    yield "replace_unknown", one, [("replace", 9, "x")]
    yield "remove_item", full, [("remove_item", 1)]
    yield "remove_everything", one, [("remove_item", 0), ("remove_item", 1)]
    for key, body in (("titl", lang16("deu") + b"Bytes\0"), ("titl", lang16("eng") + b"Bytes\0"), ("rtng", rtng_body), ("clsf", clsf_body),
                      ("loci", loci_body), ("kywd", kywd_body), ("albm", albm_body), ("yrrc", struct.pack(">H", 1)), ("urat", bytes(4))):
        yield "bytes_%s_%s" % (key, language_label(u16(body, LANGUAGE_OFFSET[key])) if LANGUAGE_OFFSET[key] is not None else "new"), one, [("set_bytes", key, body)]
    yield "bytes_over_rtng", full, [("set_bytes", "rtng", b"WXYZCRIT" + lang16("eng") + b"Other\0")]
    for key, body in (("titl", b"\x15"), ("albm", b"\x15"), ("rtng", rtng_body[:9]), ("clsf", clsf_body[:7]), ("kywd", kywd_body[:-1]),
                      ("loci", loci_body[:8 + 12]), ("yrrc", b"\0"), ("urat", bytes(3)), ("thmb", b"jpe")):
        yield "bytes_short_" + key, one, [("set_bytes", key, body)]
    jpeg, png = image_file("baseline.jpg"), image_file("rgb.png")
    yield "thmb_jpeg", one, [("add_picture", jpeg, 0, None)]
    yield "thmb_new_tag", None, [("add",), ("add_picture", jpeg, 0, None)]
    yield "thmb_png", one, [("add_picture", png, 0, None)]
    yield "thmb_front_cover", one, [("add_picture", jpeg, 3, None)]
    yield "thmb_description", one, [("add_picture", jpeg, 0, "d")]
    yield "thmb_remove", one + asset("thmb", b"jpeg" + jpeg), [("remove_item", 2)]
    yield "thmb_replace_text", one + asset("thmb", b"jpeg" + jpeg), [("replace", 2, "x")]
    yield "field_over_languages", full, [("field", 1, "Only")]
    yield "field_album_keeps_track", full, [("field", 3, "New album")]
    yield "field_year", full, [("field", 7, "1999")]
    yield "field_date_year_alone", full, [("field", 8, "1999")]
    yield "field_date_with_day", full, [("field", 8, "1999-05-01")]
    yield "field_remove", full, [("field", 1, None)]
    for number in (4, 5, 10, 14, 16, 18, 20):
        yield "field_%d_has_no_name" % number, one, [("field", number, "1")]
    bare = asset("albm", lang16("eng") + b"Album\0")
    wide = asset("albm", lang16("eng") + b"\xfe\xff" + "Album".encode("utf-16-be") + b"\0\0")
    for label, boxes in (("over", full), ("new", one), ("behind_a_title", bare), ("behind_utf16", wide), ("unterminated", asset("albm", lang16("eng") + b"Album")),
                         ("two_languages", bare + asset("albm", lang16("deu") + b"Album DE\0\x02")), ("of_no_title", one + asset("albm", lang16("eng") + b"\0\x05")),
                         ("opaque", asset("albm", lang16("eng") + b"Album\0", version=1) + text_asset("titl", "x")), ("more_bytes", asset("albm", albm_body + b"\x09"))):
        yield "track_%s" % label, boxes, [("field", 9, "255")]
        yield "track_%s_removed" % label, boxes, [("field", 9, None)]
        yield "track_%s_then_album" % label, boxes, [("field", 9, "3"), ("field", 3, "New album")]
        yield "track_%s_album_removed" % label, boxes, [("field", 3, None)]
    for label, value in (("too_large", "256"), ("with_total", "3/12"), ("no_number", "A"), ("empty", ""), ("zero", "0")):
        yield "track_" + label, full, [("field", 9, value)]
    opaque = asset("titl", lang16("eng") + b"Future\0", version=1) + text_asset("gnre", "Rock")
    yield "opaque_stays", opaque, [("set", "gnre", None, "Pop")]
    yield "opaque_remove", opaque, [("remove_item", 0)]
    yield "opaque_set", opaque, [("set", "titl", None, "Now")]
    yield "opaque_set_bytes", one + asset("urat", b"\0\0\0\x05", version=1), [("set_bytes", "urat", b"\0\0\0\x07")]
    damaged = asset("rtng", b"ABCD") + text_asset("titl", "x")
    yield "damaged_change", damaged, [("set", "titl", None, "y")]
    yield "damaged_remove", damaged, [("remove",)]


def mdta_cases():
    """(name, keys or None, ilst or None, changes)."""
    keys, ilst = plain_mdta()
    qt = "com.apple.quicktime."
    yield "new_fields", None, None, [("add",)] + [("field", n, v) for n, v in ((1, "Title"), (2, "Artist"), (3, "Album"), (4, "Album artist"),
        (5, "Composer"), (6, "Genre"), (7, "2001"), (9, "3/12"), (11, "1"), (12, "2"), (13, "Comment"), (15, "Copyright"), (16, "Encoder"))]
    yield "new_nothing", None, None, [("add",)]
    yield "no_tag", None, None, [("set", "title", None, "x")]
    yield "add_over_tag", keys, ilst, [("add",)]
    yield "remove", keys, ilst, [("remove",)]
    yield "remove_add", keys, ilst, [("remove",), ("add",), ("field", 1, "Anew")]
    yield "remove_set", keys, ilst, [("remove",), ("set", "x", None, "y")]
    yield "into_empty", keys_box(), mdta_ilst(), [("set", "title", None, "x")]
    yield "unchanged", keys, ilst, [("set", qt + "title", None, "Old title")]
    yield "change", keys, ilst, [("set", qt + "title", None, "New title é")]
    yield "new_key", keys, ilst, [("set", "album", None, "A")]
    yield "new_keys_two", keys, ilst, [("set", "a", None, "1"), ("set", "b", None, "2")]
    yield "item_goes_key_stays", keys, ilst, [("remove_item", 0)]
    yield "entry_used_again", keys, mdta_ilst(mdta_item(2, (1, b"Old artist"))), [("set", qt + "title", None, "Again")]
    yield "all_items_gone", keys, ilst, [("remove_item", 0), ("remove_item", 1)]
    mixed_keys = keys_box((b"udta", b"\xa9cpy"), "no.item", "com.example.a")
    mixed = mdta_ilst(mdta_item(1, (1, b"Copy")), mdta_item(3, (1, b"first")), mdta_item(3, (1, b"second")), mdta_item(9, (1, b"past")))
    yield "focus4_new_key", mixed_keys, mixed, [("set", "new.key", None, "n")]
    yield "focus4_udta_namespace", mixed_keys, mixed, [("set", "©cpy", None, "Mine")]
    yield "focus4_entry_without_item", mixed_keys, mixed, [("set", "no.item", None, "now")]
    yield "focus4_two_items_one_index", mixed_keys, mixed, [("set", "com.example.a", None, "changed")]
    yield "focus4_field_over_two_items", keys_box("title"), mdta_ilst(mdta_item(1, (1, b"a")), mdta_item(1, (1, b"b"))), [("field", 1, "c")]
    yield "focus4_remove_keyless", mixed_keys, mixed, [("remove_item", 3)]
    yield "focus4_replace_keyless", mixed_keys, mixed, [("replace", 3, "x")]
    yield "focus4_new_key_would_take_orphan", keys_box("a"), mdta_ilst(mdta_item(1, (1, b"a")), mdta_item(2, (1, b"orphan"))), [("set", "b", None, "x")]
    for key in ("#1", "#0", ""):
        yield "bad_key_" + (quote(key) or "empty"), keys, ilst, [("set", key, None, "v")]
    yield "key_with_colon", keys, ilst, [("set", "abcd:x", None, "v")]
    yield "ilst_first", keys, ilst, [("set", "album", None, "A")]
    rating = qt + "rating.user"
    role = qt + "location.role"
    yield "rating_new", keys, ilst, [("set", rating, None, "4.5")]
    yield "rating_new_text", keys, ilst, [("set", rating, None, "abc")]
    rated = keys_box(rating), mdta_ilst(mdta_item(1, (23, struct.pack(">f", 3.0))))
    for text in ("4.5", "0.1", "4.50", "-1.5", "0.123456789", "abc", "inf", "nan", "1e39"):
        yield "rating_" + quote(text), rated[0], rated[1], [("set", rating, None, text)]
    double = keys_box("d"), mdta_ilst(mdta_item(1, (24, struct.pack(">d", 1.0))))
    yield "float64", double[0], double[1], [("set", "d", None, "0.123456789")]
    yield "float64_too_exact", double[0], double[1], [("set", "d", None, "0.1234567890123456789")]
    yield "rating_stored_as_text", keys_box(rating), mdta_ilst(mdta_item(1, (1, b"3"))), [("set", rating, None, "good")]
    yield "role_new", keys, ilst, [("set", role, None, "1")]
    yield "role_new_largest", keys, ilst, [("set", role, None, "4294967295")]
    yield "role_new_too_large", keys, ilst, [("set", role, None, "4294967296")]
    yield "role_new_negative", keys, ilst, [("set", role, None, "-1")]
    for type_, value, text in ((21, b"\x05", "127"), (21, b"\x05", "128"), (21, b"\x05", "-128"), (22, b"\0\x05", "65535"), (22, b"\0\x05", "-1"),
                               (77, b"\0\0\0\x05", "7"), (21, b"\0\x05", "seven")):
        yield "int_%d_%d_%s" % (type_, len(value), text), keys_box("n"), mdta_ilst(mdta_item(1, (type_, value))), [("set", "n", None, text)]
    yield "locale_stays", keys_box("title"), mdta_ilst(mdta_item(1, (1, b"Old", 0x555315C7))), [("set", "title", None, "New")]
    yield "utf16_becomes_utf8", keys_box("title"), mdta_ilst(mdta_item(1, (2, "Old".encode("utf-16-be")))), [("set", "title", None, "New")]
    yield "type0_text", keys_box("title"), mdta_ilst(mdta_item(1, (0, b"Old"))), [("set", "title", None, "New")]
    extras = mp4_box(b"itif", bytes(4) + struct.pack(">I", 7)) + mp4_box(b"name", bytes(4) + b"n")
    yield "itif_and_name_stay", keys_box("title"), mdta_ilst(mdta_item(1, (1, b"Old"), extra=extras)), [("set", "title", None, "New")]
    yield "hollow_item", keys_box("title"), mdta_ilst(mp4_box(struct.pack(">I", 1), extras)), [("set", "title", None, "New")]
    values = keys_box("title"), mdta_ilst(mdta_item(1, (1, b"One", 0x555315C7), (1, b"Two"), (1, b"Three")))
    yield "several_set_first", values[0], values[1], [("set", "title", None, "New")]
    yield "several_replace_second", values[0], values[1], [("replace", 1, "New")]
    yield "several_remove_second", values[0], values[1], [("remove_item", 1)]
    yield "several_append", values[0], values[1], [("append", 0, "Four")]
    yield "several_field", values[0], values[1], [("field", 1, "Only")]
    yield "replace_dropped_by_field", values[0], values[1], [("field", 1, "Only"), ("replace", 2, "x")]
    yield "replace_removed", keys, ilst, [("remove_item", 0), ("replace", 0, "x")]
    yield "replace_unknown", keys, ilst, [("replace", 9, "x")]
    yield "append_to_number", rated[0], rated[1], [("append", 0, "1")]
    yield "set_bytes_keeps_type", rated[0], rated[1], [("set_bytes", rating, struct.pack(">f", 2.0))]
    yield "set_bytes_new", keys, ilst, [("set_bytes", "blob", bytes(range(8)))]
    yield "set_and_removed", keys, ilst, [("set", "blob", None, "x"), ("remove_item", 2)]
    yield "set_and_first_removed", keys, ilst, [("set", "blob", None, "x"), ("set", "last", None, "y"), ("remove_item", 2)]
    names = keys_box("title", qt + "title"), mdta_ilst(mdta_item(1, (1, b"bare")), mdta_item(2, (1, b"apple")))
    yield "field_title_over_two_names", names[0], names[1], [("field", 1, "New")]
    yield "field_title_holds_bare", keys_box("title"), mdta_ilst(mdta_item(1, (1, b"bare"))), [("field", 1, "New")]
    yield "field_remove", names[0], names[1], [("field", 1, None)]
    yield "field_date", keys_box("date"), mdta_ilst(mdta_item(1, (1, b"1990"))), [("field", 7, "1999"), ("field", 8, "2000-01-02")]
    yield "field_year_new", keys, ilst, [("field", 7, "1999")]
    for number in (14, 17, 18, 19, 20, 21, 22):
        yield "field_%d_has_no_name" % number, keys, ilst, [("field", number, "1")]
    pair = keys_box("track"), mdta_ilst(mdta_item(1, (1, b"3/9")))
    for label, changes in (("number", [("field", 9, "5")]), ("total", [("field", 10, "20")]), ("both", [("field", 9, "5/6")]),
                           ("empty_total", [("field", 9, "5/")]), ("total_wins", [("field", 10, "8"), ("field", 9, "5/6")]),
                           ("number_removed", [("field", 9, None)]), ("total_removed", [("field", 10, "")]),
                           ("both_removed", [("field", 9, None), ("field", 10, None)]), ("not_a_number", [("field", 9, "one")]),
                           ("too_large", [("field", 9, "65536")]), ("slash_in_total", [("field", 10, "1/2")]), ("same", [("field", 9, "3")]),
                           ("two_slashes", [("field", 9, "1/2/3")]), ("words_in_total", [("field", 10, "of nine")])):
        yield "pair_" + label, pair[0], pair[1], changes
    yield "pair_total_alone", keys, ilst, [("field", 12, "2")]
    jpeg, png, webp = image_file("baseline.jpg"), image_file("rgb.png"), image_file("lossy.webp")
    art = keys_box(ARTWORK), mdta_ilst(mdta_item(1, (13, jpeg)))
    yield "artwork_new", keys, ilst, [("add_picture", jpeg, 3, None)]
    yield "artwork_second", art[0], art[1], [("add_picture", png, 3, None)]
    yield "artwork_untyped", keys, ilst, [("add_picture", webp, 3, None)]
    yield "artwork_other_type", keys, ilst, [("add_picture", jpeg, 0, None)]
    yield "artwork_description", keys, ilst, [("add_picture", jpeg, 3, "d")]
    yield "artwork_remove", art[0], art[1], [("remove_item", 0)]
    yield "artwork_set_text", art[0], art[1], [("set", ARTWORK, None, "x")]
    yield "artwork_replace_text", art[0], art[1], [("replace", 0, "x")]
    yield "artwork_append_text", art[0], art[1], [("append", 0, "x")]
    cut = full_box(b"keys", 0, 0, struct.pack(">II", 2, 100))
    yield "damaged_change", cut, ilst, [("set", "title", None, "x")]
    yield "damaged_remove", cut, ilst, [("remove",)]


# ---- the files

def file_of(udta=None, order=("moov", "mdat"), track=None, moov_last=b"", brand=b"M4A ", terminator=b"", ends_in_track=False, **more):
    """An input: udta = the children of moov/udta (None: no udta), track = further boxes of the track."""
    spec = {"meta": False, "udta": udta is not None, "udta_first": udta or b"", "order": list(order), "moov_last": moov_last, "brand": brand,
            "terminator": terminator}
    if track is not None:
        spec["tracks"] = [{"handler": b"soun", "extra": track}]
    spec.update(more)
    return build_file(spec)


def layout_cases():
    """(name, input, PaddingMp4, MaxPadding, ops or None, rewrites or None): ops = [(kind, where, changes)]; rewrites alone: the layout only."""
    pad, big = 64, BIG
    free300 = ["moov", free_of(300), "mdat"]
    keys, ilst = plain_mdta()
    longer = "A much longer title than the one that was there"
    change = {"udta": [("set", "©nam", None, longer)], "3gpp": [("set", "titl", None, longer)],
              "mdta": [("set", "com.apple.quicktime.title", None, longer)]}
    shorter = {"udta": [("set", "©nam", None, "T")], "3gpp": [("set", "titl", None, "T")], "mdta": [("set", "com.apple.quicktime.title", None, "T")]}
    run = {"udta": udta_run(), "3gpp": asset_run()}

    # each place of the tag, each of change, removal and (in the movie) creation, in place, by S9 and as a rebuild
    for kind in ("udta", "3gpp", "mdta"):
        if kind == "mdta":
            box = lambda behind=b"": mdta_meta(keys, ilst, behind=behind)
            movie = {"room": file_of(moov_last=box(free_of(200))), "s9": file_of(moov_last=box(), order=free300),
                     "noroom": file_of(moov_last=box()), "behind": file_of(moov_last=box(), order=["mdat", "moov"])}
            movie_where = "moov/meta#0"
        else:
            movie = {"room": file_of(run[kind] + free_of(200), order=free300), "s9": file_of(run[kind], order=free300),
                     "noroom": file_of(run[kind]), "behind": file_of(run[kind], order=["mdat", "moov"])}
            movie_where = "moov/udta#0"
            box = lambda behind=b"": mp4_box(b"udta", run[kind] + behind)
        track = {"room": file_of(track=box(free_of(200))), "noroom": file_of(track=box(), order=free300),
                 "ends_moov": file_of(track=box(), order=free300)}
        track_where = ("moov/trak/meta#0" if kind == "mdta" else "moov/trak/udta#0")
        # "ends_moov": nothing of the movie stands behind the track (no udta, no meta), so S9 applies
        track["noroom"] = file_of(udta=b"", track=box(), order=free300)
        top = {"room": file_of(order=["moov", box(free_of(200)), "mdat"]), "noroom": file_of(order=["moov", box(), "mdat"]),
               "last": file_of(order=["moov", "mdat", box()])}
        top_where = ("meta#0" if kind == "mdta" else "udta#0")
        for place, inputs, where in (("movie", movie, movie_where), ("track", track, track_where), ("file", top, top_where)):
            for label, data in inputs.items():
                yield "%s_%s_%s/change" % (kind, place, label), data, pad, big, [(kind, where, change[kind])], None
                yield "%s_%s_%s/shorter" % (kind, place, label), data, pad, big, [(kind, where, shorter[kind])], None
                yield "%s_%s_%s/removal" % (kind, place, label), data, pad, big, [(kind, where, [("remove",)])], None
                yield "%s_%s_%s/removal_max_padding_0" % (kind, place, label), data, 0, 0, [(kind, where, [("remove",)])], None
        if kind == "mdta":
            bare = {"s9": file_of(order=free300), "noroom": file_of(), "behind": file_of(order=["mdat", "moov"]), "qt": file_of(brand=b"qt  ", order=free300)}
            new = [("add",), ("field", 1, "Made")]
        else:
            bare = {"room": file_of(free_of(200)), "room_free_skip": file_of(free_of(60) + free_of(60, b"skip")),
                    "room_zeros": file_of(free_of(200), terminator=bytes(4)), "s9": file_of(b"", order=free300), "noroom": file_of(b""),
                    "no_udta_s9": file_of(order=free300), "no_udta": file_of(), "zeros": file_of(b"", terminator=bytes(4), order=free300),
                    "3gp_brand": file_of(free_of(200), brand=b"3gp5")}
            new = [("add",), ("field", 1, "Made"), ("field", 2, "Someone")]
        for label, data in bare.items():
            yield "%s_bare_%s/creation" % (kind, label), data, pad, big, [(kind, "new", new)], None
        for padding in (0, 5):
            yield "%s_movie_noroom/padding_%d" % (kind, padding), movie["noroom"], padding, big, [(kind, movie_where, change[kind])], None

    # the rest of 0, 1, 7 and 8 bytes in a room, for user data
    base = file_of(udta_run() + free_of(40))
    for rest in (0, 1, 7, 8, 9):
        grow = 40 - rest
        yield "udta_rest_%d" % rest, base, pad, big, [("udta", "moov/udta#0", [("set", "©nam", None, "Old title" + "x" * grow)])], None
    yield "udta_max_padding_8", base, 0, 8, [("udta", "moov/udta#0", [("set", "©nam", None, "T")])], None
    yield "udta_two_languages", file_of(cbox("©nam", rec("eng", "a"), rec("deu", "b")) + free_of(64)), pad, big, \
        [("udta", "moov/udta#0", [("set", "©nam", "fra", "c")])], None

    # S18: runs of one kind never come to touch
    x, y = cbox("©nam", rec("und", "first")), cbox("©cmt", rec("und", "second"))
    t = text_asset("titl", "between")
    for label, middle in (("removal", t), ("removal_free_between", free_of(16) + t)):
        data = file_of(x + middle + y)
        yield "s18_%s/rebuild" % label, data, pad, 0, [("3gpp", "moov/udta#0", [("remove",)])], None
        yield "s18_%s/rebuild_padding_0" % label, data, 0, 0, [("3gpp", "moov/udta#0", [("remove",)])], None
        yield "s18_%s/in_place" % label, data, pad, big, [("3gpp", "moov/udta#0", [("remove",)])], None
    yield "s18_removal_both_kinds_gone", file_of(x + t + y), 0, 0, \
        [("3gpp", "moov/udta#0", [("remove",)]), ("udta", "moov/udta#1", [("remove",)])], None
    meta = meta_box(new_hdlr() + mp4_box(b"ilst", ilst_item("©nam", [(1, b"x")])))
    yield "s18_meta_between/removal_3gpp", file_of(x + meta + t + y), 0, 0, [("3gpp", "moov/udta#0", [("remove",)])], None
    # the run behind grows: with a box of its kind in front of the free it must not move into the free
    grown = [("udta", "moov/udta#1", [("set", "©cmt", None, "second, grown by some")])]
    yield "s18_front/its_kind", file_of(x + free_of(60) + y), pad, big, grown, None
    yield "s18_front/its_kind_room_behind_moov", file_of(x + free_of(60) + y, order=free300), pad, big, grown, None
    yield "s18_front/other_kind", file_of(t + free_of(60) + y), pad, big, [("udta", "moov/udta#0", [("set", "©cmt", None, "second, grown by some")])], None
    # a box of its kind behind the room: never filled to the last byte
    front = file_of(x + free_of(40) + y)
    for label, grow in (("fills", 40), ("eight_stay", 32), ("seven_stay", 33)):
        yield "s18_behind/%s" % label, front, pad, big, [("udta", "moov/udta#0", [("set", "©nam", None, "first" + "x" * grow)])], None
    yield "s18_behind/fills_padding_0", front, 0, big, [("udta", "moov/udta#0", [("set", "©nam", None, "first" + "x" * 40)])], None
    yield "s18_behind/rebuild_padding_0", file_of(x + y), 0, big, [("udta", "moov/udta#0", [("set", "©nam", None, "first, longer")])], None
    other = file_of(x + free_of(40) + t)
    yield "s18_behind/other_kind_fills", other, pad, big, [("udta", "moov/udta#0", [("set", "©nam", None, "first" + "x" * 40)])], None

    # Focus 3: two tags changed in one save beside one free, in both orders of the calls
    for label, data in (("one_free", file_of(x + free_of(40) + t)), ("one_free_room_behind_moov", file_of(x + free_of(40) + t, order=free300)),
                        ("two_frees", file_of(x + free_of(40) + t + free_of(40))), ("touching", file_of(x + t + free_of(40))),
                        ("free_in_front", file_of(free_of(40) + x + t)), ("free_in_front_room_behind_moov", file_of(free_of(40) + x + t, order=free300))):
        ops = [("udta", "moov/udta#0", [("set", "©nam", None, "first, grown by 20 byte")]), ("3gpp", "moov/udta#0", [("set", "titl", None, "between, grown by 20")])]
        yield "focus3_%s/order_a" % label, data, pad, big, ops, None
        yield "focus3_%s/order_b" % label, data, pad, big, ops[::-1], None
        yield "focus3_%s/one_shorter" % label, data, pad, big, [("udta", "moov/udta#0", [("set", "©nam", None, "f")]), ops[1]], None
        yield "focus3_%s/both_removed" % label, data, pad, big, [("udta", "moov/udta#0", [("remove",)]), ("3gpp", "moov/udta#0", [("remove",)])], None

    # Focus 5: user data in the movie and in the track, two runs with a meta between them
    track = mp4_box(b"udta", cbox("©nam", rec("und", "of the track")))
    two = file_of(x + meta + y + free_of(32), track=track)
    edits = {"movie_first": ("udta", "moov/udta#0", [("set", "©nam", None, "first, changed")]),
             "movie_second": ("udta", "moov/udta#1", [("set", "©cmt", None, "second, changed")]),
             "track": ("udta", "moov/trak/udta#0", [("set", "©nam", None, "of the track, changed")])}
    for label, op in edits.items():
        yield "focus5/%s" % label, two, pad, big, [op], None
    yield "focus5/all", two, pad, big, list(edits.values()), None
    yield "focus5/all_noroom", file_of(x + meta + y, track=track), pad, big, list(edits.values()), None

    # S19: several new things in one save
    new_u = ("udta", "new", [("add",), ("field", 1, "U")])
    new_a = ("3gpp", "new", [("add",), ("field", 1, "A")])
    new_i = ("ilst", "new", [("add",), ("field", 1, "I")])
    new_m = ("mdta", "new", [("add",), ("field", 1, "M")])
    everything = [new_i, new_a, new_u, new_m]
    for label, data in (("no_udta", file_of()), ("no_udta_s9", file_of(order=["moov", free_of(600), "mdat"])), ("empty_udta", file_of(b"")),
                        ("empty_udta_s9", file_of(b"", order=["moov", free_of(600), "mdat"])), ("udta_free", file_of(free_of(300))),
                        ("udta_free_room_behind", file_of(free_of(300), order=["moov", free_of(600), "mdat"])),
                        ("udta_zeros_s9", file_of(b"", terminator=bytes(4), order=["moov", free_of(600), "mdat"]))):
        yield "s19_%s/all" % label, data, pad, big, everything, None
        yield "s19_%s/user_data" % label, data, pad, big, [new_a, new_u], None
        yield "s19_%s/user_data_and_ilst" % label, data, pad, big, [new_u, new_a, new_i], None
        yield "s19_%s/udta_and_mdta" % label, data, pad, big, [new_u, new_m], None
        yield "s19_%s/ilst_and_udta" % label, data, pad, big, [new_i, new_u], None
    yield "s19_meta_there", file_of(meta_box(new_hdlr() + mp4_box(b"ilst", b"") + free_of(100))), pad, big, \
        [new_u, ("ilst", "moov/udta/meta#0", [("field", 1, "I")])], None

    # S23, S27, S32: the new tags that are refused, and those that take a place
    held = file_of(udta_run() + asset_run(), order=free300)
    yield "new_udta_over_udta", held, pad, big, [new_u], None
    yield "new_3gpp_over_3gpp", held, pad, big, [new_a], None
    yield "new_udta_beside_track_udta", file_of(b"", track=track, order=free300), pad, big, [new_u], None
    yield "remove_and_new_udta", held, pad, big, [("udta", "moov/udta#0", [("remove",)]), new_u], None
    yield "remove_and_new_udta_noroom", file_of(udta_run()), pad, big, [("udta", "moov/udta#0", [("remove",)]), new_u], None
    moov_mdta = file_of(moov_last=mdta_meta(keys, ilst, behind=free_of(64)))
    ffmpeg_mdta = file_of(mdta_meta(keys, ilst, iso=True), order=free300)
    yield "new_mdta_over_mdta", moov_mdta, pad, big, [new_m], None
    yield "new_mdta_over_udta_mdta", ffmpeg_mdta, pad, big, [new_m], None
    yield "remove_and_new_mdta", moov_mdta, pad, big, [("mdta", "moov/meta#0", [("remove",)]), new_m], None
    yield "remove_and_new_mdta_elsewhere", ffmpeg_mdta, pad, big, [("mdta", "moov/udta/meta#0", [("remove",)]), new_m], None
    emptied = file_of(moov_last=mdta_meta(keys_box(), mdta_ilst(), behind=free_of(120)))
    yield "new_mdta_into_empty", emptied, pad, big, [new_m], None
    yield "new_mdta_into_hdlr_alone", file_of(moov_last=meta_box(new_hdlr_of(b"mdta") + free_of(200), False)), pad, big, [new_m], None
    yield "new_mdta_beside_keys_alone", file_of(moov_last=meta_box(new_hdlr_of(b"mdta") + keys_box(), False)), pad, big, [new_m], None
    yield "new_mdta_other_handler", file_of(moov_last=meta_box(new_hdlr_of(b"mp7t")), order=free300), pad, big, [new_m], None
    yield "new_ilst_other_handler", file_of(meta_box(new_hdlr_of(b"mdta"))), pad, big, [new_i], None
    # an emptied meta of another handler gives its place
    remove_m = ("mdta", "moov/udta/meta#0", [("remove",)])
    yield "new_mdta_for_unknown_content", file_of(moov_last=meta_box(new_hdlr_of(b"mp7t") + full_box(b"xml ", 0, 0, b"<a/>")), order=free300), pad, big, [new_m], None
    yield "new_mdta_for_id32_room", file_of(moov_last=meta_box(new_hdlr_of(b"ID32") + free_of(200))), pad, big, [new_m], None
    yield "new_mdta_for_id32_noroom", file_of(moov_last=meta_box(new_hdlr_of(b"ID32"))), pad, big, [new_m], None
    yield "new_ilst_for_mdta", file_of(mdta_meta(keys_box(), mdta_ilst(), iso=True, behind=free_of(120))), pad, big, [new_i], None
    yield "remove_mdta_and_new_ilst", ffmpeg_mdta, pad, big, [remove_m, new_i], None
    yield "remove_mdta_and_new_ilst_noroom", file_of(mdta_meta(keys, ilst, iso=True)), pad, big, [remove_m, ("ilst", "new", [("add",), ("field", 1, "I" * 300)])], None
    yield "new_ilst_quicktime", file_of(b"", brand=b"qt  ", order=free300), pad, big, [new_i], None

    # S23: what is removed and made anew takes the place of the first run that goes
    runs = x + free_of(16) + t + y + free_of(200)
    two_runs = file_of(runs, order=free300)
    both = [("udta", "moov/udta#0", [("remove",)]), ("udta", "moov/udta#1", [("remove",)]), new_u]
    yield "s23_udta_two_runs", two_runs, pad, big, both, None
    yield "s23_udta_second_run_only", file_of(x + meta + y + free_of(200)), pad, big, [("udta", "moov/udta#1", [("remove",)]),
                                                                                     ("udta", "moov/udta#0", [("remove",)]), new_u], None
    yield "s23_3gpp", two_runs, pad, big, [("3gpp", "moov/udta#0", [("remove",)]), new_a], None
    yield "s23_both_kinds", two_runs, pad, big, [("3gpp", "moov/udta#0", [("remove",)])] + both[:2] + [new_a, new_u], None
    yield "s23_udta_noroom", file_of(udta_run() + asset_run()), pad, big, [("udta", "moov/udta#0", [("remove",)]), new_u], None
    yield "s23_damaged", file_of(mp4_box(b"\xa9nam", struct.pack(">HH", 200, 0x55C4) + b"short") + free_of(64)), pad, big, \
        [("udta", "moov/udta#0", [("remove",)]), new_u], None
    yield "s23_ilst", file_of(meta_box(new_hdlr() + mp4_box(b"ilst", ilst_item("©nam", [(1, b"Old")])) + free_of(100))), pad, big, \
        [("ilst", "moov/udta/meta#0", [("remove",)]), new_i], None

    # S31, S32: the empty keys and ilst take a new tag, in moov/meta first, then in moov/udta/meta
    empty_udta_meta = mdta_meta(keys_box(), mdta_ilst(), behind=free_of(120), iso=True)
    emptied_meta = mdta_meta(keys_box(), mdta_ilst(), behind=free_of(120))
    yield "s31_new_into_emptied_udta_meta", file_of(empty_udta_meta, order=free300), pad, big, [new_m], None
    yield "s31_new_into_emptied_udta_meta_noroom", file_of(mdta_meta(keys_box(), mdta_ilst(), iso=True)), pad, big, [new_m], None
    yield "s31_both_emptied_moov_first", file_of(empty_udta_meta, moov_last=emptied_meta), pad, big, [new_m], None
    yield "s31_nothing_into_emptied", file_of(empty_udta_meta), pad, big, [("mdta", "new", [("add",)])], None
    yield "s31_emptied_beside_other_moov_meta", file_of(empty_udta_meta, moov_last=meta_box(new_hdlr_of(b"mp7t")), order=free300), pad, big, \
        [new_m], None
    yield "s31_emptied_qt", file_of(mdta_meta(keys_box(), mdta_ilst()), brand=b"qt  ", order=free300), pad, big, [new_m], None
    yield "s31_remove_udta_into_emptied_moov", file_of(mdta_meta(keys, ilst, iso=True), moov_last=emptied_meta), pad, big, \
        [("mdta", "moov/udta/meta#0", [("remove",)]), new_m], None

    # S31: the last item goes (by ID, by fields), and a new tag takes the boxes in the next save
    gone_calls = [("mdta", "moov/udta/meta#0", [("remove_item", 0), ("remove_item", 1)])]
    for label, calls, source in (
            ("by_id_udta_meta", gone_calls, file_of(mdta_meta(keys, ilst, behind=free_of(100), iso=True))),
            ("by_field_moov_meta", [("mdta", "moov/meta#0", [("field", 1, None), ("field", 2, None)])],
             file_of(b"", moov_last=mdta_meta(keys, free_of(12) + ilst), order=free300))):
        yield "s31_last_item_goes/" + label, source, pad, big, calls, None
        yield "s31_new_after_last_item_went/" + label, save_tags(source, calls, pad, big)[0], pad, big, [new_m], None
    # the entries of a keys box name nothing when the ilst holds no item
    orphans = mdta_meta(keys, free_of(12) + mdta_ilst())
    yield "s31_keys_with_entries/moov_meta", file_of(b"", moov_last=orphans, order=free300), pad, big, [new_m], None
    yield "s31_keys_with_entries/udta_meta", file_of(mdta_meta(keys, mdta_ilst(), behind=free_of(100), iso=True)), pad, big, [new_m], None
    yield "s31_keys_with_entries/nothing_written", file_of(b"", moov_last=orphans), pad, big, [("mdta", "new", [("add",)])], None

    # S19: a rewrite that does not fit is laid out as in a rebuild, the ones that fit stay in place, the last may use the boxes behind moov
    wide = [("udta", "moov/udta#0", [("set", "©nam", None, "first, grown by more than the room")]),
            ("3gpp", "moov/udta#0", [("set", "titl", None, "between, grown by 20")])]
    yield "s19_order/first_rebuilt_last_by_s9", file_of(x + meta + t, order=free300), pad, big, wide, None
    three = x + free_of(60) + meta + t + meta + y
    calls = [("udta", "moov/udta#0", [("set", "©nam", None, "first, in its room")]), wide[1],
             ("udta", "moov/udta#1", [("set", "©cmt", None, "second, grown")])]
    yield "s19_order/fit_rebuild_s9", file_of(three, order=free300), pad, big, calls, None
    yield "s19_order/fit_rebuild_rebuild", file_of(three), pad, big, calls, None
    yield "s19_order/fit_removal_in_place_rebuild", file_of(x + meta + t + meta + y), pad, big, \
        [("3gpp", "moov/udta#0", [("remove",)]), ("udta", "moov/udta#1", [("set", "©cmt", None, "second, grown")])], None

    # S20: damaged tags
    damaged = file_of(mp4_box(b"\xa9nam", struct.pack(">HH", 200, 0x55C4) + b"short") + free_of(64))
    yield "damaged_udta/remove", damaged, pad, big, [("udta", "moov/udta#0", [("remove",)])], None
    yield "damaged_udta/change", damaged, pad, big, [("udta", "moov/udta#0", [("set", "©nam", None, "x")])], None

    # fragmented files (PaddingMp4 = MaxPadding = 8): the room, one byte more, and a removal that leaves more than MaxPadding
    frag = {"moov_first": mp4_box(b"mvex", full_box(b"trex", 0, 0, struct.pack(">IIIII", 1, 1, 0, 0, 0)))}
    fragmented = file_of(udta_run() + free_of(40), order=["moov", mp4_box(b"moof", full_box(b"mfhd", 0, 0, struct.pack(">I", 1))), "mdat"], **frag)
    for label, grow in (("fits", 40), ("one_byte_more", 41)):
        yield "fragmented/%s" % label, fragmented, 8, 8, [("udta", "moov/udta#0", [("set", "©nam", None, "Old title" + "x" * grow)])], None
    yield "fragmented/removal_over_max_padding", fragmented, 8, 8, [("udta", "moov/udta#0", [("remove",)])], None

    # positions of every kind move with a rebuild
    yield "video_chapters/udta_rebuild", file_of(udta_run(), tracks=THREE_TRACKS), pad, big, [("udta", "moov/udta#0", change["udta"])], None
    yield "moov_64bit/udta_rebuild", file_of(udta_run(), moov_header=16), pad, big, [("udta", "moov/udta#0", change["udta"])], None
    yield "moov_to_end/udta_rebuild", file_of(udta_run(), moov_header=0, order=["mdat", "moov"]), pad, big, [("udta", "moov/udta#0", change["udta"])], None


def rewrite_cases():
    """The same for the layout alone (ID32, whose codec is the ID3v2 codec)."""
    pad, big = 64, BIG
    free300 = ["moov", free_of(300), "mdat"]
    box = id32_box(60)
    bigger, smaller = id32_box(140), id32_box(30)

    def place(data, path, number=0):
        unit = [u for u in units_of(data, parse_tree(data)) if u.kind == "id32" and u.path == path][number]
        return "%d-%d" % (unit.start, unit.end)

    def top(offsets):
        first = offsets[0]
        return mp4_box(b"meta", bytes(4) + new_hdlr_of(b"ID32") + box + make_iloc(0, [(0, 0, 0, [(first[0], 40)])], 0, 4))

    inputs = {"movie_room": (file_of(moov_last=id32_meta(box, behind=free_of(200))), "moov/meta"),
              "movie_s9": (file_of(moov_last=id32_meta(box), order=free300), "moov/meta"),
              "movie_noroom": (file_of(moov_last=id32_meta(box)), "moov/meta"),
              "track_room": (file_of(track=id32_meta(box, behind=free_of(200))), "moov/trak/meta"),
              "track_noroom": (file_of(b"", track=id32_meta(box), order=free300), "moov/trak/meta"),
              "file_room": (file_of(order=["moov", id32_meta(box, behind=free_of(200)), "mdat"]), "meta"),
              "file_noroom": (file_of(order=["moov", id32_meta(box), "mdat"]), "meta"),
              "file_iloc": (file_of(order=["topmeta", "moov", "mdat"], topmeta=top), "meta")}
    for label, (data, path) in inputs.items():
        at = place(data, path)
        for what, content in (("change", bigger), ("shorter", smaller), ("removal", b"")):
            yield "id32_%s/%s" % (label, what), data, pad, big, [(at, content)]
        yield "id32_%s/removal_max_padding_0" % label, data, 0, 0, [(at, b"")]
    two = file_of(moov_last=id32_meta(id32_box(60, "eng"), id32_box(50, "deu"), behind=free_of(100)))
    yield "id32_two/second_changed", two, pad, big, [(place(two, "moov/meta", 1), id32_box(100, "deu"))]
    yield "id32_two/first_changed", two, pad, big, [(place(two, "moov/meta", 0), id32_box(100, "eng"))]
    new = id32_meta_content(box)
    for label, data in (("s9", file_of(order=free300)), ("noroom", file_of()), ("behind", file_of(order=["mdat", "moov"])),
                        ("udta_there", file_of(free_of(300), order=free300)), ("no_id32_box", file_of(moov_last=id32_meta(behind=free_of(200)))),
                        ("id32_there", file_of(moov_last=id32_meta(box))), ("other_handler", file_of(moov_last=meta_box(new_hdlr_of(b"mdta"), False)))):
        yield "id32_new_%s" % label, data, pad, big, [("new:meta", new)]
    for padding in (0, 5):
        yield "id32_new_noroom/padding_%d" % padding, file_of(), padding, big, [("new:meta", new)]
    udta = cbox("©nam", rec("und", "n"))
    for label, data in (("s9", file_of(order=["moov", free_of(600), "mdat"])), ("udta_there", file_of(b"", order=["moov", free_of(600), "mdat"])),
                        ("udta_free", file_of(free_of(100), order=["moov", free_of(600), "mdat"])), ("noroom", file_of())):
        yield "s19_id32_and_udta_%s" % label, data, pad, big, [("new:udta", udta), ("new:meta", new)]


def rewrite_text(data, rewrites):
    return "|".join("%s,%d,%s" % (place, apart_of(data, place), content.hex() or "-") for place, content in rewrites) or "-"


def tag_text(ops):
    return "|".join("%s,%s,%s" % (kind, where, change_text(changes)) for kind, where, changes in ops)


def file_case_lines(everything):
    """The `input` and `case` lines of [(name, input, PaddingMp4, MaxPadding, ops or None, rewrites or None)], and [(case, input, output, mode)]."""
    checks = []
    inputs = {}
    names = {}
    cases = []
    for name, data, padding, limit, ops, rewrites in everything:
        if data not in names:
            names[data] = "f%03d" % len(names)
            inputs[names[data]] = data
        messages = []
        try:
            if ops is not None:
                rewrites, messages = rewrites_of(data, ops)
            text = rewrite_text(data, rewrites)
            infos = []
            out, mode = plan_mp4_boxes(data, rewrites, padding, limit, infos)
            messages = messages + infos
            checks.append((name, data, out, mode))
            result = "%s %d %s %s" % (mode, len(out), hashlib.sha256(out).hexdigest(), ",".join(messages) or "-")
        except Refused as r:
            text = "-" if rewrites is None else rewrite_text(data, rewrites)
            result = "%s - - -" % r.status
        cases.append("case %s %s %d %d %s %s %s" % (name, names[data], padding, limit, tag_text(ops) if ops is not None else "-", text, result))
    assert len({c.split(" ")[1] for c in cases}) == len(cases), "two cases of one name"
    return ["input %s %s" % (k, v.hex()) for k, v in inputs.items()] + cases, checks


def vector_lines_8b():
    """The lines of vectors_8b.txt and what --selftest-write checks again: [(case, input, output, mode)]."""
    everything = [(n, d, p, m, ops, None) for n, d, p, m, ops, _ in layout_cases()]
    everything += [(n, d, p, m, None, r) for n, d, p, m, r in rewrite_cases()]
    case_lines, checks = file_case_lines(everything)
    lines = VECTORS_8B_HEAD + case_lines
    for kind, source, apply in (("udta", udta_cases, apply_udta_changes), ("3gpp", asset_cases, apply_asset_changes)):
        seen = set()
        for name, old, changes in source():
            assert name not in seen, name
            seen.add(name)
            try:
                new, messages = apply(old, changes)
                result = "%s %s" % (new.hex() or "-", ",".join(messages) or "-")
            except Refused as r:
                result = "%s -" % r.status
            lines.append("%s %s %s %s %s" % (kind, name, old.hex() if old is not None else "-", change_text(changes), result))
    seen = set()
    for name, keys, ilst, changes in mdta_cases():
        if name == "ilst_first":
            pass
        assert name not in seen, name
        seen.add(name)
        try:
            new_keys, new_ilst, messages = apply_mdta_changes(keys, ilst, changes)
            result = "%s %s %s" % (new_keys.hex() or "-", new_ilst.hex() or "-", ",".join(messages) or "-")
        except Refused as r:
            result = "%s - -" % r.status
        lines.append("mdta %s %s %s %s %s" % (name, keys.hex() if keys is not None else "-", ilst.hex() if ilst is not None else "-",
                                              change_text(changes), result))
    return lines, checks


VECTORS_8B_HEAD = [
    "# The vectors of writing the other metadata of MP4 files (step 8b), written by: py -3.11 -I tools/check/mp4_reference.py --vectors",
    "# Do not edit.  Fields are separated by one blank; '-' means none.  Lines that begin with '#' are comments.",
    "#",
    "# input <name> <hex of the file>                 an input of the cases below",
    "# case <name> <input> <PaddingMp4> <MaxPadding> <tags> <rewrites> <mode|status> <length> <sha256 of the file> <messages>",
    "#     one save.  mode: in-place | rebuild; a refusal gives the status instead and '-' for length, sha256 and messages.",
    "#     tags: the calls through the API, tags separated by '|', each <kind>,<where>,<changes>; '-': a case of the layout alone (ID32).",
    "#       kind: udta | 3gpp | mdta | ilst.",
    "#       where: 'new' for a tag the changes add (they begin with 'add'), else <path of the box that holds it>#<n>: n counts, from 0, the runs",
    "#       of adjacent boxes of this kind among the children of that udta (mdta and ilst: the meta, n = 0).",
    "#     rewrites: what the layout does, rewrites separated by '|', each <place>,<apart>,<hex of the new boxes|->:",
    "#       place: <start>-<end> (bytes of the input, adjacent whole boxes) | new:ilst | new:udta | new:meta (the hex is then the payload of the",
    "#       meta, hdlr included); apart: 1 when the boxes on both sides of the place (free and skip not counted) are of one kind, else 0;",
    "#       '-' as hex: the boxes go.  '-' for the whole field: nothing is written, or the call was refused before the layout.",
    "#       The order of the rewrites is the order of the calls; the layout places them in file order.",
    "# udta <name> <old boxes|-> <changes> <new boxes|status|-> <messages>      the codec of the user data: a run of (c) boxes",
    "# 3gpp <name> <old boxes|-> <changes> <new boxes|status|-> <messages>      the codec of the 3GPP boxes: a run of them",
    "#     '-' as old: there is no such tag.  '-' as new: nothing is left (no tag, or no box).",
    "# mdta <name> <old keys|-> <old ilst|-> <changes> <new keys|status|-> <new ilst|-> <messages>      the codec of mdta",
    "#     a tag that goes, or loses its last item, leaves an empty keys and an empty ilst; a new tag that holds nothing gives '- -'.",
    "#",
    "# changes: calls separated by ';', their parts by ':', text parts percent-encoded (UTF-8), bytes as hex, '-' for no value:",
    "#     add  remove  field:<AG4_FIELD number>:<value|->",
    "#     set:<key>:<language|->:<value>          ag4_set_item_text; '-': no language is named (mdta and ilst have none)",
    "#     set_bytes:<key>:<hex>                   ag4_set_item_bytes; user data: the 2 bytes of the language, then the text",
    "#     append:<index>:<value>  replace:<index>:<value>  remove_item:<index>",
    "#     add_picture:<hex>:<AG4_PICTURE type>:<description|->      (kind ilst: add_picture:<hex>, as in vectors.txt)",
    "#   index: the rank of an item as read, from 0 (user data: the records over the boxes of the run; 3GPP: the boxes; mdta: the data atoms of",
    "#   the items of the ilst, an item without a key counting as one); an item made by a call takes the next number.",
    "# messages: codes separated by ',', in the order the calls give them: the lists in tools/check/mp4_reference.py (info:..., warning:...).",
]


def write_vectors_8b():
    lines, checks = vector_lines_8b()
    problems = ["%s: %s" % (name, p) for name, before, after, mode in checks for p in vector_problems(name, before, after, mode)]
    for p in problems:
        print("FAIL " + p)
    if problems:
        return 1
    with open(VECTORS_8B_PATH, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    kinds = {}
    for line in lines:
        if not line.startswith("#"):
            kinds[line.split(" ")[0]] = kinds.get(line.split(" ")[0], 0) + 1
    print("%s: %s" % (os.path.normpath(VECTORS_8B_PATH), ", ".join("%s %d" % kv for kv in kinds.items())))
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------
# The vectors of step 8c (tests/data/mp4_write/vectors_8c.txt): fragmented files
# ---------------------------------------------------------------------------------------------------------------------------------------

VECTORS_8C_PATH = os.path.join(os.path.dirname(VECTORS_PATH), "vectors_8c.txt")


def assemble_parts(parts):
    """The file of [(label, make)]: make(at) gives the bytes of a part, at[label] and at[label + ".end"] where the parts stand."""
    at = collections.defaultdict(int)
    before = None
    for _ in range(6):
        out, found = b"", collections.defaultdict(int)
        for label, make in parts:
            found[label] = len(out)
            out += make(at)
            found[label + ".end"] = len(out)
        if out == before:
            return out
        before, at = out, found
    raise ValueError("the parts do not settle")


def tfhd_box(track=1, base=None, moof=False, description=None):
    flags = (0 if base is None else 1) | (0 if description is None else 2) | (0x20000 if moof else 0)
    out = struct.pack(">I", track)
    out += b"" if base is None else struct.pack(">Q", base % (1 << 64))     # (negative while the parts settle)
    out += b"" if description is None else struct.pack(">I", description)
    return full_box(b"tfhd", 0, flags, out)


def trun_box(sizes, offset=None):
    flags = 0x200 | (0 if offset is None else 1)
    out = struct.pack(">I", len(sizes)) + (b"" if offset is None else struct.pack(">i", offset))
    return full_box(b"trun", 0, flags, out + struct.pack(">%dI" % len(sizes), *sizes))


def saio_box(entries, version=0):
    return full_box(b"saio", version, 0, struct.pack(">I%d%s" % (len(entries), "Q" if version else "I"), len(entries), *entries))


def moof_box(*trafs, extra=b""):
    return mp4_box(b"moof", full_box(b"mfhd", 0, 0, struct.pack(">I", 1)) + b"".join(mp4_box(b"traf", t) for t in trafs) + extra)


def tfra_box(entries, version=0, track=1, lengths=0, count=None):
    out = struct.pack(">III", track, lengths, len(entries) if count is None else count)
    numbers = sum((lengths >> shift & 3) + 1 for shift in (4, 2, 0))
    for time, offset in entries:
        out += struct.pack(">QQ" if version else ">II", time, offset) + bytes([1]) * numbers
    return full_box(b"tfra", version, 0, out)


def mfra_box(*tfras):
    body = b"".join(tfras)
    return mp4_box(b"mfra", body + full_box(b"mfro", 0, 0, struct.pack(">I", 8 + len(body) + 16)))


def sidx_box(first_offset, sizes, version=0, types=None, count=None):
    out = struct.pack(">II", 1, 44100) + struct.pack(">QQ" if version else ">II", 0, first_offset)
    out += struct.pack(">HH", 0, len(sizes) if count is None else count)
    for i, size in enumerate(sizes):
        out += struct.pack(">III", size % (1 << 31) | (types[i] << 31 if types else 0), 1024, 0x90000000)     # (negative while the parts settle)
    return full_box(b"sidx", version, 0, out)


def media(seed, *sizes):
    return mp4_box(b"mdat", pattern(seed, sum(sizes)))


def top_ilst_meta():
    return meta_box(new_hdlr() + mp4_box(b"ilst", ilst_item("©nam", [(1, b"T" * 40)])))


def frag_moov(at, tagged=True, room=0, tracks=({},), tail=b""):
    """moov of a fragmented file.  tracks: per track {"handler", "external", "sizes", "part"}: `sizes` = samples of moov, one chunk
    each, from the start of the payload of the part `part` on."""
    traks, trex = b"", b""
    for number, t in enumerate(tracks, 1):
        sizes = t.get("sizes", [])
        offsets = [at[t["part"]] + 8 + sum(sizes[:i]) for i in range(len(sizes))] if sizes else []
        traks += build_trak(number, t.get("handler", b"soun"), sizes, offsets, external=t.get("external", False), header=t.get("header", "front"))
        trex += full_box(b"trex", 0, 0, struct.pack(">IIIII", number, 1, 1024, 0, 0))
    udta = mp4_box(b"udta", meta_box(new_hdlr() + mp4_box(b"ilst", ilst_item("©nam", [(1, b"T" * 80)])) + (free_of(room) if room else b""))) if tagged else b""
    mvhd = full_box(b"mvhd", 0, 0, struct.pack(">IIII", 0, 0, 1000, 70) + bytes(76) + struct.pack(">I", len(tracks) + 1))
    return mp4_box(b"moov", mvhd + traks + mp4_box(b"mvex", trex) + udta + tail)


FTYP = ("ftyp", lambda at: mp4_box(b"ftyp", b"isom" + bytes(4) + b"isom" + b"iso6"))


def part(label, value):
    return label, value if callable(value) else lambda at: value


def fragment_layouts():
    """{name: function(moov arguments) -> the file}.  The labels: moofN, mdatN, and so on."""
    layouts8c = {}

    def layout(name, *parts, **moov_args):
        def make(**more):
            args = dict(moov_args, **more)
            tail = args.pop("tail", None)
            moov = ("moov", lambda at: frag_moov(at, tail=tail(at) if tail else b"", **args))
            return assemble_parts([FTYP] + [moov if x == "moov" else x for x in parts])
        layouts8c[name] = make

    two = ({}, {"handler": b"vide"})
    # a recording of a phone or a browser (Focus 1): explicit base, sound and video in one moof, mfra at the end
    def both(n):
        return lambda at: moof_box(
            tfhd_box(1, base=at["moof%d" % n]) + trun_box([24, 16], at["mdat%d" % n] + 8 - at["moof%d" % n]),
            tfhd_box(2, base=at["moof%d" % n]) + trun_box([32], at["mdat%d" % n] + 48 - at["moof%d" % n]))
    index = lambda at: mfra_box(tfra_box([(0, at["moof0"]), (1024, at["moof1"])]), tfra_box([(0, at["moof0"])], version=1, track=2, lengths=0x15))
    layout("explicit", "moov", part("moof0", both(0)), part("mdat0", media("a", 72)), part("moof1", both(1)), part("mdat1", media("b", 72)),
           part("mfra", index), tracks=two)
    # default-base-is-moof, two runs of one traf, the second without data_offset
    def relative(n):
        return lambda at: moof_box(tfhd_box(moof=True) + trun_box([24], at["mdat%d" % n] + 8 - at["moof%d" % n]) + trun_box([16, 8]))
    one_index = lambda at: mfra_box(tfra_box([(0, at["moof0"]), (1024, at["moof1"])]))
    layout("moof_base", "moov", part("moof0", relative(0)), part("mdat0", media("a", 48)), part("moof1", relative(1)), part("mdat1", media("b", 48)),
           part("mfra", one_index))
    # no base at all: the second traf continues behind the first
    layout("implicit", "moov", part("moof0", lambda at: moof_box(tfhd_box(1) + trun_box([24], at["mdat0"] + 8 - at["moof0"]),
                                                                  tfhd_box(2) + trun_box([32]))),
           part("mdat0", media("a", 56)), part("mfra", one_index_of_first()), tracks=two)
    # base 0 and the whole position in data_offset: a file that gets shorter keeps the base
    zero = lambda n: lambda at: moof_box(tfhd_box(base=0) + trun_box([24, 16], at["mdat%d" % n] + 8))
    layout("base_zero", "moov", part("moof0", zero(0)), part("mdat0", media("a", 40)), part("moof1", zero(1)), part("mdat1", media("b", 40)),
           part("mfra", one_index))
    layout("base_no_offset", "moov", part("moof0", lambda at: moof_box(tfhd_box(base=at["mdat0"] + 8) + trun_box([24, 16]))),
           part("mdat0", media("a", 40)))
    # Focus 2: base 0, two runs of one traf, one in front of moov and one behind
    for name, order in (("two_sides_front_first", (0, 1)), ("two_sides_behind_first", (1, 0))):
        runs = lambda at, order=order: moof_box(tfhd_box(base=0) + b"".join(trun_box([24, 16], at["mdat%d" % n] + 8) for n in order))
        layout(name, part("mdat0", media("a", 40)), "moov", part("moof", runs), part("mdat1", media("b", 40)))
    # Focus 3: samples in moov and in fragments
    layout("moov_samples", "moov", part("mdat0", media("a", 120)), part("moof0", lambda at: moof_box(
        tfhd_box(moof=True) + trun_box([24], at["mdat1"] + 8 - at["moof0"]) + trun_box([16, 8]))), part("mdat1", media("b", 48)),
           part("mfra", lambda at: mfra_box(tfra_box([(0, at["moof0"])]))), tracks=({"sizes": [40, 56, 24], "part": "mdat0"},))
    # S40: the data stand in front of moov, the base is the moof
    layout("data_in_front", part("mdat0", media("a", 40)), "moov", part("moof0", lambda at: moof_box(
        tfhd_box(moof=True) + trun_box([24, 16], at["mdat0"] + 8 - at["moof0"]))), part("mfra", one_index_of_first()))
    # runs without samples: the base moves as any position
    layout("empty_runs", "moov", part("moof0", lambda at: moof_box(tfhd_box(base=at["mdat0"] + 8) + trun_box([], 16) + trun_box([0, 0], 8))),
           part("mdat0", media("a", 40)))
    # S41: saio in a traf, the data inside the moof
    for version in (0, 1):
        def encrypted(at, version=version):
            def make(entry):
                return moof_box(tfhd_box(moof=True) + trun_box([24], at["mdat0"] + 8 - at["moof0"]) + saio_box([entry, entry + 8], version)
                                + mp4_box(b"senc", pattern("senc", 24)))
            return make(make(0).index(b"senc") + 4)
        layout("saio_v%d" % version, "moov", part("moof0", encrypted), part("mdat0", media("a", 24)), part("mfra", one_index_of_first()))
    # saio whose target moves apart from the base: base and first run stand in front of moov, the target behind it
    layout("saio_apart", part("mdat0", media("a", 40)), "moov", part("moof0", lambda at: moof_box(
        tfhd_box(base=at["mdat0"] + 8) + trun_box([40], 0) + saio_box([at["mdat1"] + 8 - at["mdat0"] - 8]))), part("mdat1", media("b", 16)))
    # the other way round: the base follows a run behind moov, the target stands in front: a longer moov does not fit the unsigned entry
    layout("saio_negative", part("mdat0", media("a", 208)), "moov", part("moof0", lambda at: moof_box(
        tfhd_box(base=at["mdat0"] + 200) + trun_box([40], at["mdat1"] + 8 - at["mdat0"] - 200) + saio_box([0]))), part("mdat1", media("b", 40)))
    # S43: sidx in front of moov and behind it, both versions
    def sidx_of(first_label, sizes_of, version=0, label="sidx", **more):
        return part(label, lambda at: sidx_box(at[first_label] - at[label + ".end"], sizes_of(at), version, **more))
    spans = lambda at: [at["mdat0.end"] - at["moof0"], at["mdat1.end"] - at["moof1"]]
    fragments = (part("moof0", relative(0)), part("mdat0", media("a", 48)), part("moof1", relative(1)), part("mdat1", media("b", 48)))
    layout("sidx_front", sidx_of("moof0", spans), "moov", *fragments)
    layout("sidx_front_v1", sidx_of("moof0", spans, 1), "moov", *fragments)
    layout("sidx_behind", "moov", sidx_of("moof0", spans), *fragments, part("mfra", one_index))
    layout("sidx_behind_v1", "moov", sidx_of("moof0", spans, 1), *fragments)
    # references to further sidx boxes
    layout("sidx_chain", sidx_of("sidx1", lambda at: [at["mdat0.end"] - at["sidx1"], at["mdat1.end"] - at["sidx2"]], label="sidx0", types=[1, 1]),
           "moov", sidx_of("moof0", lambda at: spans(at)[:1], label="sidx1"), *fragments[:2],
           sidx_of("moof1", lambda at: spans(at)[1:], label="sidx2"), *fragments[2:])
    # a meta between fragments lies inside a referenced range
    around_meta = lambda at: [at["meta.end"] - at["moof0"], at["mdat1.end"] - at["moof1"]]
    with_meta = fragments[:2] + (part("meta", top_ilst_meta()),) + fragments[2:]
    layout("meta_between", "moov", sidx_of("moof0", around_meta), *with_meta, part("mfra", one_index))
    # S44: ssix behind the sidx
    ssix = part("ssix", full_box(b"ssix", 0, 0, struct.pack(">III", 1, 1, 1 << 24 | 40)))
    layout("ssix", "moov", sidx_of("moof0", around_meta), ssix, *with_meta)
    # S44: a moof that holds a meta with an iloc, behind moov and in front of it
    inside = meta_box(full_box(b"hdlr", 0, 0, bytes(4) + b"pict" + bytes(13)) + make_iloc(0, [(0, 0, 0, [(0, 8)])], 0, 4))
    located = lambda at: moof_box(tfhd_box(moof=True) + trun_box([24], at["mdat0"] + 8 - at["moof0"]), extra=inside)
    layout("moof_iloc", "moov", part("moof0", located), part("mdat0", media("a", 24)))
    layout("moof_iloc_in_front", part("moof0", located), part("mdat0", media("a", 24)), "moov")
    # S45: a track whose data lie in another file keeps its numbers
    away = ({}, {"handler": b"vide", "external": True})
    for name, other in (("external_explicit", lambda at: tfhd_box(2, base=4096) + trun_box([32], 16) + saio_box([8])),
                        ("external_relative", lambda at: tfhd_box(2, moof=True) + trun_box([32], 16))):
        layout(name, "moov", part("moof0", lambda at, other=other: moof_box(
            tfhd_box(1, base=at["moof0"]) + trun_box([24], at["mdat0"] + 8 - at["moof0"]), other(at))), part("mdat0", media("a", 24)), tracks=away)
    # a file that was cut: the last mdat declares more than there is, the last reference runs past the end
    cut = lambda at: struct.pack(">I4s", 8 + 148, b"mdat") + pattern("b", 48)
    layout("cut", "moov", sidx_of("moof0", lambda at: [at["meta.end"] - at["moof0"], at["mdat1.end"] - at["moof1"] + 100]),
           *with_meta[:-1], part("mdat1", cut))
    # the same in the samples: the picture behind the sound broke off, or never came
    short = lambda n: lambda at: struct.pack(">I4s", 8 + 72, b"mdat") + pattern("b", n)
    layout("cut_run", "moov", part("moof0", both(0)), part("mdat0", media("a", 72)), part("moof1", both(1)), part("mdat1", short(60)), tracks=two)
    layout("cut_run_missing", "moov", part("moof0", both(0)), part("mdat0", media("a", 72)), part("moof1", both(1)), part("mdat1", short(40)), tracks=two)
    # S43: a reference just below 31 bits that runs past the end; the meta inside it may not grow
    layout("size_31_bits", "moov", sidx_of("moof0", lambda at: [0x7FFFFFF0, at["mdat1.end"] - at["moof1"]]), *with_meta)
    # O6: indexes that were wrong before
    layout("wrong_tfra", "moov", *fragments, part("mfra", lambda at: mfra_box(tfra_box([(0, at["moof0"] + 4), (1024, at["moof1"])]))))
    layout("wrong_tfra_v1", "moov", *fragments, part("mfra", lambda at: mfra_box(tfra_box([(0, at["mdat0"]), (1024, 12)], version=1))))
    layout("wrong_sidx", sidx_of("moof0", lambda at: spans(at), label="sidx"), "moov", part("moof0", relative(0)), *fragments[1:])
    layouts8c["wrong_sidx"] = shifted_first(layouts8c["wrong_sidx"])
    # a boundary inside the ilst of the meta, which a change of that ilst replaces
    layout("wrong_sidx_boundary", "moov", sidx_of("moof0", lambda at: [at["meta"] + 60 - at["moof0"], at["mdat1.end"] - at["meta"] - 60]), *with_meta)
    # what cannot be read
    layout("sidx_version", "moov", part("sidx", lambda at: full_box(b"sidx", 2, 0, bytes(24))), *fragments)
    layout("sidx_count", "moov", sidx_of("moof0", lambda at: spans(at)[:1], count=5), *fragments)
    layout("tfra_version", "moov", *fragments, part("mfra", lambda at: mfra_box(tfra_box([(0, at["moof0"])], version=2))))
    layout("tfra_count", "moov", *fragments, part("mfra", lambda at: mfra_box(tfra_box([(0, at["moof0"])], count=9))))
    layout("saio_version", "moov", part("moof0", lambda at: moof_box(tfhd_box(moof=True) + trun_box([24], at["mdat0"] + 8 - at["moof0"])
                                                                   + saio_box([8], 2))), part("mdat0", media("a", 24)))
    # S37a: samples of the picture in the `free` behind moov, named by a fragment that cannot be read: that room is not free
    def in_free(second, extra=b""):
        return lambda at: moof_box(tfhd_box(1, base=at["moof0"]) + trun_box([24, 16], at["mdat0"] + 8 - at["moof0"]), second(at), extra=extra)
    video = lambda at: tfhd_box(2, base=at["free"] + 8)
    pictures = trun_box([300, 300], 0)
    for name, second in (("read", lambda at: video(at) + pictures),
                         ("tfhd_version", lambda at: video(at)[:8] + b"\1" + video(at)[9:] + pictures),
                         ("trun_version", lambda at: video(at) + pictures[:8] + b"\2" + pictures[9:]),
                         ("trun_count", lambda at: video(at) + pictures[:12] + struct.pack(">I", 3) + pictures[16:]),
                         ("junk_behind", lambda at: video(at) + pictures + b"junk"),
                         ("junk_in_front", lambda at: b"\0\0\0\1junk" + video(at) + pictures)):
        layout("free_" + name, "moov", part("free", mp4_box(b"free", pattern("v", 600))), part("moof0", in_free(second)), part("mdat0", media("a", 40)), tracks=two)
    # S45a: data in an `imda` box: it is not known here from where their positions count
    for kind in ("imdt", "snim"):
        layout("imda_" + kind, "moov", part("moof0", lambda at: moof_box(tfhd_box(1, base=at["moof0"]) + trun_box([24], at["mdat0"] + 8 - at["moof0"]),
                                                                         tfhd_box(2, moof=True) + trun_box([32], 0))),
               part("mdat0", media("a", 24)), part("imda", mp4_box(b"imda", struct.pack(">I", 1) + pattern("v", 32))), tracks=({}, {"handler": b"vide", "external": kind}))
    # an index without a reference still says where the fragments begin
    layout("sidx_empty", sidx_of("moof0", lambda at: []), "moov", *fragments)
    # an entry of a dref that is longer than the dref: it is not known in which file the data lie
    layout("dref_too_long", "moov", part("moof0", lambda at: moof_box(tfhd_box(1, base=at["moof0"]) + trun_box([24], at["mdat0"] + 8 - at["moof0"]),
                                                                      tfhd_box(2, moof=True) + trun_box([32], at["mdat0"] + 32 - at["moof0"]))),
           part("mdat0", media("a", 56)), tracks=away)
    layouts8c["dref_too_long"] = longer_reference(layouts8c["dref_too_long"])
    # S43: a reference over the last box, which alone gets another length
    layout("sidx_over_last_meta", "moov", sidx_of("moof0", lambda at: [at["meta.end"] - at["moof0"]]), part("moof0", relative(0)), part("mdat0", media("a", 48)),
           part("meta", top_ilst_meta()))
    in_front = lambda at: moof_box(tfhd_box(base=0) + trun_box([24, 16], at["mdat0"] + 8))
    layout("sidx_over_last_moov", sidx_of("moof0", lambda at: [at["moov.end"] - at["moof0"]]), part("moof0", in_front), part("mdat0", media("a", 40)), "moov")
    # an index in front of the box that broke off with the file
    layout("sidx_to_cut_box", "moov", sidx_of("mdat0", lambda at: [148, 60]), part("moof0", relative(0)), part("mdat0", lambda at: struct.pack(">I4s", 8 + 148, b"mdat") + pattern("a", 48)))
    # S45: the ID of a track stands behind its descriptions, or nowhere
    for header in ("behind", "missing"):
        layout("tkhd_" + header, "moov", part("moof0", lambda at: moof_box(tfhd_box(1, base=at["moof0"]) + trun_box([24], at["mdat0"] + 8 - at["moof0"]))),
               part("mdat0", media("a", 24)), tracks=({}, {"handler": b"vide", "external": True, "header": header}))
    # S47a: a base without samples in the part of the last box that never came, and behind it
    for behind in (0, 1, 60, 5000):
        layout("cut_idle_base_%d" % behind, "moov", part("moof0", lambda at, behind=behind: moof_box(
            tfhd_box(1, base=at["moof0"]) + trun_box([24, 16], at["mdat0"] + 8 - at["moof0"]), tfhd_box(2, base=at["mdat0"] + 8 + 48 + behind))),
               part("mdat0", lambda at: struct.pack(">I4s", 8 + 148, b"mdat") + pattern("a", 48)), tracks=two)
    # a chunk of the picture that stands in a base this save writes
    layout("stco_into_base", part("mdat0", media("a", 40)), "moov", part("moof0", lambda at: moof_box(tfhd_box(base=at["mdat1"] + 8) + trun_box([24, 16], 0))),
           part("mdat1", media("b", 40)), tracks=({}, {"handler": b"vide", "sizes": [40, 4], "part": "moof0"}))     # the second chunk: the 8 bytes of the base
    # S40a: a run of the sound without bytes, whose place falls in front of the file when the boxes move towards the start
    for name, sizes in (("no_samples", []), ("empty_samples", [0, 0])):
        layout("nothing_" + name, "moov", part("moof0", lambda at, sizes=sizes: moof_box(
            tfhd_box(moof=True) + trun_box(sizes, 8 - at["moof0"]) + trun_box([24, 16], at["mdat0"] + 8 - at["moof0"]))), part("mdat0", media("a", 40)))
    # S47: several moov
    layout("two_moov", "moov", *fragments, part("moov2", mp4_box(b"moov", full_box(b"mvhd", 0, 0, bytes(96)))))
    # S40: a run without data_offset that no longer follows: the first run ends moov, new boxes go in between
    layout("no_offset_apart", "moov", part("moof0", lambda at: moof_box(tfhd_box(base=at["moov.end"] - 16) + trun_box([16], 0) + trun_box([24]))),
           part("mdat0", media("a", 32)), tail=lambda at: free_of(24))
    # a run whose first and last byte move apart
    layout("run_split", "moov", part("moof0", lambda at: moof_box(tfhd_box(base=at["moov.end"] - 16) + trun_box([40], 0))),
           part("mdat0", media("a", 32)), tail=lambda at: free_of(24))
    layout("run_outside", "moov", part("moof0", lambda at: moof_box(tfhd_box(moof=True) + trun_box([24], 4000))), part("mdat0", media("a", 24)))
    # data_offset at the end of its 32 bits: the base follows the run behind moov, the run in front stays
    def far(at):
        base = at["mdat0"] + 8 + (1 << 31)
        return moof_box(tfhd_box(base=base) + trun_box([24], at["mdat1"] + 8 - base) + trun_box([24], -(1 << 31)))
    layout("offset_overflow", part("mdat0", media("a", 24)), "moov", part("moof0", far), part("mdat1", media("b", 24)))
    return layouts8c


def one_index_of_first():
    return lambda at: mfra_box(tfra_box([(0, at["moof0"])]))


def longer_reference(make):
    """The file with a size of the entry that names another file which reaches behind its dref."""
    def made(**more):
        data = make(**more)
        at = data.index(b"file:other") - 12
        return data[:at] + struct.pack(">I", u32(data, at) + 100) + data[at + 4:]
    return made


def shifted_first(make):
    """The file with the first_offset of its first sidx 4 bytes too large."""
    def made(**more):
        data = make(**more)
        at = data.index(b"sidx") + 4 + 16
        return data[:at] + struct.pack(">I", u32(data, at) + 4) + data[at + 4:]
    return made


def fragment_cases():
    """(name, input, PaddingMp4, MaxPadding, ops, None)."""
    longer, shorter = [("field", 1, "L" * 200)], [("field", 1, "S")]
    for name, make in fragment_layouts().items():
        data = make()
        yield "%s/grow" % name, data, 64, BIG, [("ilst", "moov/udta/meta#0", longer)], None
        yield "%s/shrink" % name, data, 0, 0, [("ilst", "moov/udta/meta#0", shorter)], None
        yield "%s/remove" % name, data, 0, 0, [("ilst", "moov/udta/meta#0", [("remove",)])], None
        yield "%s/new_tag" % name, make(tagged=False), 64, BIG, [("ilst", "new", [("add",), ("field", 1, "Made")])], None
        if name in ("meta_between", "ssix", "cut", "wrong_sidx_boundary", "size_31_bits", "sidx_over_last_meta"):
            yield "%s/meta_grow" % name, data, 64, BIG, [("ilst", "meta#0", longer)], None
            yield "%s/meta_shrink" % name, data, 0, 0, [("ilst", "meta#0", shorter)], None
            yield "%s/meta_remove" % name, data, 0, 0, [("ilst", "meta#0", [("remove",)])], None
        # S37, S44: in place such a file is written as every other
        if name in ("explicit", "sidx_front", "tfra_version", "sidx_version", "moof_iloc", "two_moov"):
            yield "%s/in_place" % name, make(room=240), 64, BIG, [("ilst", "moov/udta/meta#0", longer)], None


VECTORS_8C_HEAD = [
    "# The vectors of writing fragmented MP4 files (step 8c), written by: py -3.11 -I tools/check/mp4_reference.py --vectors",
    "# Do not edit.  Fields are separated by one blank; '-' means none.  Lines that begin with '#' are comments.",
    "#",
    "# The lines `input` and `case` of vectors_8b.txt (its head explains them).  A case is named <layout of the input>/<what is done>.",
    "# messages of the positions that move:",
] + ["#     %s = %s" % (code, text) for code, text in TEXTS_8C.items()]


def vector_lines_8c():
    case_lines, checks = file_case_lines(fragment_cases())
    return VECTORS_8C_HEAD + case_lines, checks


def write_vectors_8c():
    lines, checks = vector_lines_8c()
    problems = ["%s: %s" % (name, p) for name, before, after, mode in checks for p in vector_problems(name, before, after, mode)]
    for p in problems:
        print("FAIL " + p)
    if problems:
        return 1
    with open(VECTORS_8C_PATH, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("%s: %d inputs, %d file cases" % (os.path.normpath(VECTORS_8C_PATH), sum(l.startswith("input ") for l in lines), sum(l.startswith("case ") for l in lines)))
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------
# The self test of writing: FFmpeg's files, read back with mutagen, ffprobe and FFmpeg
# ---------------------------------------------------------------------------------------------------------------------------------------

def run(args):
    r = subprocess.run(args, capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def make_sources(directory):
    """The files FFmpeg makes: name -> path."""
    chapters = os.path.join(directory, "chapters.txt")
    with open(chapters, "w", encoding="utf-8", newline="\n") as f:
        f.write(";FFMETADATA1\n" + "".join("[CHAPTER]\nTIMEBASE=1/1000\nSTART=%d\nEND=%d\ntitle=Chapter %d\n" % (i * 700, i * 700 + 700, i + 1) for i in range(3)))
    sine = ["-f", "lavfi", "-i", "sine=frequency=440:duration=2.1:sample_rate=44100"]
    video = ["-f", "lavfi", "-i", "testsrc=duration=2.1:size=64x48:rate=10"]
    tags = ["-metadata", "title=Source title", "-metadata", "artist=Source artist", "-metadata", "comment=Source comment"]
    sources = {
        "aac.m4a": sine + tags + ["-c:a", "aac"],
        "aac_faststart.m4a": sine + tags + ["-c:a", "aac", "-movflags", "+faststart"],
        "aac_moov_size.m4a": sine + tags + ["-c:a", "aac", "-moov_size", "6000"],
        "aac_untagged.m4a": sine + ["-c:a", "aac", "-fflags", "+bitexact", "-movflags", "+faststart"],
        "audio.mov": sine + ["-c:a", "aac"],
        "audio_faststart.mov": sine + ["-c:a", "pcm_s16le", "-movflags", "+faststart"],
        "audio.3gp": sine + ["-c:a", "aac"],
        "video_chapters.mp4": video + sine + ["-i", chapters, "-map", "0:v", "-map", "1:a", "-map_chapters", "2", "-c:v", "mpeg4", "-c:a", "aac"] + tags,
        "video_chapters_faststart.mp4": video + sine + ["-i", chapters, "-map", "0:v", "-map", "1:a", "-map_chapters", "2", "-c:v", "mpeg4", "-c:a", "aac",
                                                        "-movflags", "+faststart"] + tags,
        "alac.m4a": sine + tags + ["-c:a", "alac", "-movflags", "+faststart"],
        "opus.mp4": sine + tags + ["-c:a", "libopus", "-movflags", "+faststart"],
        "fragmented.mp4": sine + tags + ["-c:a", "aac", "-movflags", "+frag_keyframe+empty_moov"],
    }
    out = {}
    for name, args in sources.items():
        path = os.path.join(directory, name)
        code, _, err = run(["ffmpeg", "-v", "error", "-y"] + args + [path])
        if code:
            raise RuntimeError("ffmpeg cannot make %s: %s" % (name, err))
        out[name] = path
    return out


def stream_hashes(path):
    code, out, err = run(["ffmpeg", "-v", "error", "-i", path, "-map", "0", "-c", "copy", "-f", "streamhash", "-"])
    if code:
        raise RuntimeError("streamhash of %s: %s" % (path, err))
    return sorted(out.split())


def decode_errors(path):
    code, _, err = run(["ffmpeg", "-v", "error", "-xerror", "-i", path, "-map", "0:v?", "-map", "0:a?", "-f", "null", "-"])
    return err.strip() if code or err.strip() else ""


def atoms_of(box):
    """[(key, data_value)] of the data atoms of an ilst box, in order: the ranks the changes name."""
    out = []
    if box is None:
        return out
    for item in parse_ilst(box)[1]:
        for atom in item.atoms:
            key = fourcc_text(item.type)
            if item.type == b"----":
                key = "----:%s:%s" % (item.mean.decode("utf-8"), item.name.decode("utf-8"))
            out.append((key, data_value(key, atom.type, atom.value)))
    return out


def rank(atoms, key):
    return next(i for i, (k, _) in enumerate(atoms) if k == key)


def change_sets():
    """(name, needs a prepared ilst, changes(atoms), wanted {key: [values] or None for gone})."""
    every = [(1, "All title"), (2, "All artist"), (3, "All album"), (4, "All album artist"), (5, "All composer"), (6, "Jazz"), (7, "2003"), (13, "All comment"),
             (14, "All lyrics"), (15, "All copyright"), (16, "All encoder"), (9, "4/9"), (11, "1/2"), (17, "128"), (19, "1"), (18, "DEA123456789"),
             (21, "-6.20 dB"), (22, "-5.00 dB")]
    return [
        ("title", False, lambda a: [("field", 1, "New title")], {"©nam": ["New title"]}),
        ("long_title", False, lambda a: [("field", 1, "x" * 8000)], {"©nam": ["x" * 8000]}),
        ("track_disc", False, lambda a: [("field", 9, "3/12"), ("field", 11, "1"), ("field", 12, "2")], {"trkn": ["3/12"], "disk": ["1/2"]}),
        ("freeform", False, lambda a: [("set", "----:com.example:Mood", "calm")], {"----:com.example:Mood": ["calm"]}),
        ("every_field", False, lambda a: [("field", n, v) for n, v in every],
         {"©nam": ["All title"], "©ART": ["All artist"], "©alb": ["All album"], "aART": ["All album artist"], "©wrt": ["All composer"], "©gen": ["Jazz"],
          "©day": ["2003"], "©cmt": ["All comment"], "©lyr": ["All lyrics"], "cprt": ["All copyright"], "©too": ["All encoder"], "trkn": ["4/9"],
          "disk": ["1/2"], "tmpo": ["128"], "cpil": ["1"], "----:com.apple.iTunes:ISRC": ["DEA123456789"],
          "----:com.apple.iTunes:replaygain_track_gain": ["-6.20 dB"], "----:com.apple.iTunes:replaygain_album_gain": ["-5.00 dB"]}),
        ("remove_tag", True, lambda a: [("remove",)], {"©nam": None, "©ART": None, "trkn": None}),
        ("remove_field", True, lambda a: [("field", 1, None)], {"©nam": None, "©ART": ["Prepared artist"]}),
        ("append", True, lambda a: [("append", rank(a, "©nam"), "Second title")], {"©nam": ["Prepared title", "Second title"]}),
        ("set_bytes", True, lambda a: [("set_bytes", "----:com.example:Blob", bytes(range(20)))], {"----:com.example:Blob": ["hex:" + bytes(range(20)).hex().upper()]}),
        ("by_id", True, lambda a: [("replace", rank(a, "©nam"), "Replaced"), ("remove_item", rank(a, "©ART"))], {"©nam": ["Replaced"], "©ART": None}),
        ("renew", True, lambda a: [("remove",), ("add",), ("field", 1, "After")], {"©nam": ["After"], "©ART": None, "trkn": None}),
        ("integers", True, lambda a: [("field", 6, None), ("set", "tmpo", "99"), ("set", "stik", "1"), ("set", "cnID", "123456"), ("set", "gnre", "18")],
         {"tmpo": ["99"], "stik": ["1"], "cnID": ["123456"], "gnre": ["18"]}),
    ]


def read_mutagen(path):
    """{key: [text]} of what mutagen reads in moov/udta/meta/ilst, in the form of data_value."""
    from mutagen import mp4
    out = {}
    tags = mp4.MP4(path).tags
    for key, value in (tags or {}).items():
        values = value if isinstance(value, list) else [value]
        if key in ("trkn", "disk"):
            out[key] = ["%d/%d" % tuple(v) for v in values]
        elif key.startswith("----:"):
            out[key] = [bytes(v).decode("utf-8") if getattr(v, "dataformat", 1) == 1 else "hex:" + bytes(v).hex().upper() for v in values]
        elif key == "covr":
            continue
        else:
            out[key] = [str(int(v)) if isinstance(v, (bool, int)) else str(v) for v in values]
    return out


def check_tags(path, wanted):
    from mutagen._constants import GENRES
    problems = []
    got = read_mutagen(path)
    probe, log = run_ffprobe(path)
    tags = {}
    for source in [probe["format"]] + probe["streams"]:
        for k, v in source.get("tags", {}).items():
            tags.setdefault(k.lower(), v)
    for key, values in wanted.items():
        if key == "gnre":      # mutagen turns the stored number into the genre's name
            key, values = "©gen", [GENRES[int(values[0]) - 1]]
        if got.get(key) != values:
            problems.append("mutagen %s %r != %r" % (key, got.get(key), values))
        name = FFPROBE_KEYS.get(key)
        if name is not None and values is not None and len(values) == 1:
            if tags.get(name) != values[0]:
                problems.append("ffprobe %s %r != %r" % (name, (tags.get(name) or "")[:60], values[0][:60]))
    return problems


def untouched_items(old, new, changes):
    """The item boxes of keys no change names stand byte for byte in the new ilst."""
    if old is None or new is None or any(c[0] == "remove" for c in changes):
        return []
    named = set()
    atoms = atoms_of(old)
    for c in changes:
        if c[0] == "field":
            named.update(FIELD_KEYS.get(c[1], ()))
            if c[1] in PAIR_FIELDS:
                named.add(fourcc_text(PAIR_FIELDS[c[1]][0]))
        elif c[0] in ("set", "set_bytes"):
            named.add(c[1])
        else:
            named.add(atoms[c[1]][0])
    problems = []
    for item in parse_ilst(old)[1]:
        key = fourcc_text(item.type)
        if item.type == b"----":
            key = "----:%s:%s" % (item.mean.decode("utf-8"), item.name.decode("utf-8"))
        if key not in named and item.bytes() not in new:
            problems.append("the item %s was not named and changed" % key)
    return problems


def check_covers(path, images, types):
    """mutagen reads the covers as the images given, in order; the type numbers are those of the atoms (mutagen's imageformat knows JPEG and PNG)."""
    from mutagen import mp4
    with open(path, "rb") as f:
        got = [bytes(c) for c in (mp4.MP4Tags(mp4.Atoms(f), f).get("covr") or [])]
    with open(path, "rb") as f:
        box = ilst_of(f.read())
    atoms = [a for i in (parse_ilst(box)[1] if box else []) if i.type == b"covr" for a in i.atoms]
    problems = [] if got == images else ["mutagen covr: %d covers %r != %d %r" % (len(got), [len(c) for c in got], len(images), [len(c) for c in images])]
    if [a.type for a in atoms] != types:
        problems.append("the type numbers %r != %r" % ([a.type for a in atoms], types))
    return problems


def planted_faults(before, after):
    """The two controls of the position check on a rebuild that moved the data: (label, what the check says)."""
    root = parse_tree(after)
    tables = tables_of(after, root)
    t = tables[0]
    at = t.node.payload + 8
    width = 8 if t.kind == b"co64" else 4
    one = after[:at] + (int.from_bytes(after[at:at + width], "big") + 1).to_bytes(width, "big") + after[at + width:]
    old = tables_of(before, parse_tree(before))[0]
    size = old.node.end - old.node.start
    assert t.node.end - t.node.start == size
    left = after[:t.node.start] + before[old.node.start:old.node.end] + after[t.node.end:]
    return [("one entry raised by 1", check_positions(before, one)), ("one table left unchanged", check_positions(before, left))]


# the layouts whose inputs mutagen itself cannot read; the selftest asserts that it still cannot, and checks their outputs without it
MUTAGEN_CANNOT = {
    "terminator": "mutagen rejects the four zero bytes that end a user data list",
    "no_meta": "mutagen rejects the four zero bytes that end a user data list",
    "qt_udta": "mutagen rejects the four zero bytes that end a user data list",
    "trailing_zeros": "mutagen rejects the zero bytes that end a list",
    "meta_qt_form": "mutagen reads every meta in the ISO form (digest 6.2)",
    "qt_mdta": "mutagen reads every meta in the ISO form (digest 6.2), so the QuickTime meta of the input swallows the udta behind it",
}


def mutagen_tags(path):
    """None, or what mutagen says when it cannot load the tags (the tags alone: the sample entries of the vector inputs are no real codec configurations)."""
    from mutagen import mp4
    try:
        with open(path, "rb") as f:
            mp4.MP4Tags(mp4.Atoms(f), f)
    except Exception as ex:
        return "%s: %s" % (type(ex).__name__, ex)
    return None


# the file cases with covers: (the images, their type numbers)
VECTOR_COVERS = {"front_room/cover_add": (["rgb.png"], [14]), "front_room/cover_two": (["rgb.png", "baseline.jpg"], [14, 13]),
                 "front_noroom/cover_add": (["baseline.jpg"], [13]), "front_noroom/cover_untyped": (["lossy.webp"], [0]),
                 "front_noroom/cover_creation": (["rgb.png"], [14])}


def selftest_write(directory):
    import mutagen
    os.makedirs(directory, exist_ok=True)
    print(run(["ffmpeg", "-version"])[1].splitlines()[0])
    print("mutagen %s" % mutagen.version_string)
    sources = make_sources(directory)
    failures = []
    count = {"files": len(sources), "sets": 0, "saves": 0, "in-place": 0, "rebuild": 0, "refused": 0, "checks": 0}
    control_done = False
    lock = threading.Lock()     # the files are checked side by side

    def add(what):
        with lock:
            count[what] += 1

    def check(label, problems):
        add("checks")
        failures.extend("%s: %s" % (label, p) for p in problems)

    def save(label, source, changes, wanted, padding):
        with open(source, "rb") as f:
            data = f.read()
        path = "moov/udta/meta/ilst"
        old = ilst_of(data, path)
        if old is None and changes[0][0] != "add":
            changes = [("add",)] + changes
        try:
            out, mode, messages, new = mp4_save(data, path, changes, padding, BIG)
        except Refused as r:
            add("refused")
            failures.append("%s: refused: %s" % (label, r))
            return None
        result = os.path.join(directory, "out_" + label + os.path.splitext(source)[1])
        with open(result, "wb") as f:
            f.write(out)
        add("saves")
        add(mode)
        check(label + " positions", check_positions(data, out))
        a, b = stream_hashes(source), stream_hashes(result)
        check(label + " streamhash", [] if a == b else ["%r != %r" % (a, b)])
        errors = decode_errors(result)
        check(label + " decode", [errors] if errors else [])
        check(label + " tags", check_tags(result, wanted))
        check(label + " untouched items", untouched_items(old, new, changes))
        ref_before = analyze(source)["problems"]
        check(label + " reference", [p for p in analyze(result)["problems"] if p not in ref_before])
        return result, mode, data, out

    prepare = [("field", 1, "Prepared title"), ("field", 2, "Prepared artist"), ("field", 9, "1/5")]
    modes = {}
    def check_source(name, source):
        nonlocal control_done
        stem = os.path.splitext(name)[0] + "_" + os.path.splitext(name)[1][1:]
        prepared = save(stem + "_prepared", source, prepare, {"©nam": ["Prepared title"], "©ART": ["Prepared artist"], "trkn": ["1/5"]}, 4096)
        for set_name, needs, changes, wanted in change_sets():
            add("sets")
            label = stem + "_" + set_name
            base = source
            if needs:
                if prepared is None:
                    add("refused")
                    continue
                base = prepared[0]
            with open(base, "rb") as f:
                atoms = atoms_of(ilst_of(f.read()))
            done = save(label, base, changes(atoms), wanted, 4096)
            if done is None:
                continue
            modes.setdefault(name, []).append(done[1])
            if name == "aac_faststart.m4a" and done[1] == "rebuild" and not control_done and done[2].find(b"mdat") >= 0:
                before_positions = positions(done[2])
                if before_positions and before_positions != positions(done[3]):
                    control_done = True
                    for what, problems in planted_faults(done[2], done[3]):
                        add("checks")
                        print("control (%s, %s): %s" % (label, what, ("reported: %d problem(s), first: %s" % (len(problems), problems[0])) if problems else "NOT REPORTED"))
                        if not problems:
                            failures.append("control %s not reported" % what)
        if name in ("aac_faststart.m4a", "alac.m4a", "video_chapters.mp4"):
            add("sets")
            with open(source, "rb") as f:
                data = f.read()
            images = [image_file("baseline.jpg"), image_file("rgb.png")]
            out, mode, _, _ = mp4_save(data, "moov/udta/meta/ilst", [("add_picture", i) for i in images], 4096, BIG)
            result = os.path.join(directory, "out_" + stem + "_covers" + os.path.splitext(source)[1])
            with open(result, "wb") as f:
                f.write(out)
            add("saves")
            add(mode)
            check(stem + " covers positions", check_positions(data, out))
            before, after = [h.split("=")[1] for h in stream_hashes(source)], [h.split("=")[1] for h in stream_hashes(result)]
            check(stem + " covers streamhash", [] if not set(before) - set(after) else ["a stream of the source changed: %r != %r" % (before, after)])
            errors = decode_errors(result)
            check(stem + " covers decode", [errors] if errors else [])
            check(stem + " covers mutagen", check_covers(result, images, [13, 14]))
            attached = [x for x in run_ffprobe(result)[0]["streams"] if x.get("disposition", {}).get("attached_pic")]
            check(stem + " covers ffprobe", [] if len(attached) == 2 else ["%d attached pictures" % len(attached)])
        # a second save into the room a rebuild left
        if prepared is not None and prepared[1] == "rebuild":
            again = save(stem + "_again", prepared[0], [("field", 1, "Prepared title, again and longer")], {"©nam": ["Prepared title, again and longer"]}, 4096)
            check(stem + " second save in place", [] if again is not None and again[1] == "in-place" else ["not in place"])
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        for f in [pool.submit(check_source, name, source) for name, source in sources.items()]:
            f.result()
    # S37: in place when the change fits, a fragmented file like every other
    same = save("fragmented_same_length", sources["fragmented.mp4"], [("field", 1, "Source TITLE")], {"©nam": ["Source TITLE"]}, 4096)
    check("fragmented in place", [] if same is not None and same[1] == "in-place" else ["not saved in place"])
    print("streams hashed per file: " + ", ".join("%s %d" % (n, len(stream_hashes(p))) for n, p in sources.items()))
    for name, m in sorted(modes.items()):
        print("%-32s in-place %2d, rebuild %2d" % (name, m.count("in-place"), m.count("rebuild")))
    if not control_done:
        failures.append("no rebuild that moved the data: the controls did not run")

    # the vectors: the positions again, mutagen opens every output, and the file on disk is what the reference writes
    lines, checks = vector_lines()
    scratch = os.path.join(directory, "vector.mp4")
    for name, before, after, mode in checks:
        check("vector " + name, vector_problems(name, before, after, mode))
        with open(scratch, "wb") as f:
            f.write(after)
        layout = name.split("/")[0]
        if layout in MUTAGEN_CANNOT or layout in ("damaged_ilst", "other_handler"):
            continue
        said = mutagen_tags(scratch)
        if said is not None and not (said.startswith("MP4MetadataError") and ilst_of(after) is None):
            check("vector %s mutagen" % name, [said])
        if name in VECTOR_COVERS:
            images, types = VECTOR_COVERS[name]
            check("vector %s covers" % name, check_covers(scratch, [image_file(i) for i in images], types))
    for layout, why in MUTAGEN_CANNOT.items():
        with open(scratch, "wb") as f:
            f.write(input_of(layout))
        said = mutagen_tags(scratch)
        check("mutagen on the input " + layout, [] if said is not None else ["reads it now: remove it from MUTAGEN_CANNOT"])
        print("mutagen not asked about the vectors of %-13s %s (on the input: %s)" % (layout + ":", why, said))
    with open(VECTORS_PATH, encoding="ascii") as f:
        check("vectors.txt up to date", [] if f.read() == "\n".join(lines) + "\n" else ["differs: run --vectors"])
    # stco to co64 at the 4 GiB limit: every entry moves by as much as the head grows
    for name, head, zeros, changes, padding in sparse_cases():
        out, mode = sparse_plan(head, zeros, changes, padding)
        old, new = positions(Sparse(head, zeros)), positions(Sparse(out, zeros))
        shift = len(out) - len(head)
        wide = [p.rsplit("/", 1)[1] for p, _ in new]
        print("sparse %-34s grows by %3d, tables %s" % (name, shift, "+".join(wide)))
        check("sparse " + name, [] if [[p + shift for p in v] for _, v in old] == [v for _, v in new] else ["positions %r -> %r" % (old, new)])
        check("sparse " + name + " widths", [] if all((t == "co64") == any(p > 0xFFFFFFFF for p in v) for t, (_, v) in zip(wide, new)) else ["wrong table type"])

    saves_8b, in_place_8b = selftest_write_8b(directory, check)
    check_vectors_8b(directory, check)
    print("step 8b: files 3, change sets 24, saves %d (in-place %d, rebuild %d)" % (saves_8b, in_place_8b, saves_8b - in_place_8b))
    files_8c, saves_8c = selftest_write_8c(directory, check)
    print("step 8c: fragmented files %d, saves compared %d" % (files_8c, saves_8c))

    for f in failures[:60]:
        print("FAIL " + f)
    print("files %d, change sets %d, saves %d (in-place %d, rebuild %d), refused %d, checks %d, failures %d"
          % (count["files"], count["sets"], count["saves"], count["in-place"], count["rebuild"], count["refused"], count["checks"], len(failures)))
    return 1 if failures else 0


# ---- the self test of step 8b: FFmpeg's files with user data, 3GPP boxes and mdta, read back with ffprobe, ExifTool and mutagen

def make_sources_8b(directory):
    sine = ["-f", "lavfi", "-i", "sine=frequency=440:duration=2.1:sample_rate=44100"]
    tags = []
    for k, v in (("title", "Source title"), ("artist", "Source artist"), ("album", "Source album"), ("comment", "Source comment"),
                 ("genre", "Rock"), ("date", "2001"), ("copyright", "Source copyright")):
        tags += ["-metadata", "%s=%s" % (k, v)]
    out = {}
    for name, extra in (("udta.mov", []), ("assets.3gp", ["-movflags", "+faststart"]),
                        ("mdta.mp4", ["-movflags", "+use_metadata_tags+faststart"])):
        path = os.path.join(directory, name)
        code, _, err = run(["ffmpeg", "-v", "error", "-y"] + sine + tags + ["-c:a", "aac"] + extra + [path])
        if code:
            raise RuntimeError("ffmpeg cannot make %s: %s" % (name, err))
        out[name] = path
    return out


def exiftool_there():
    try:
        return run(["wsl.exe", "-e", "exiftool", "-ver"])[0] == 0
    except OSError:
        return False


def wsl_path(path):
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    return "/mnt/" + drive[0].lower() + rest.replace("\\", "/")


def exiftool_bytes(path, name):
    """The bytes of the value "Group:Name" as ExifTool gives them with -b."""
    r = subprocess.run(["wsl.exe", "-e", "exiftool", "-b", "-" + name, wsl_path(path)], capture_output=True)
    return r.stdout


def run_exiftool(path):
    """{"Group:Name": [values]} of what ExifTool reads."""
    code, out, err = run(["wsl.exe", "-e", "exiftool", "-s", "-G1", "-a", wsl_path(path)])
    if code:
        raise RuntimeError("exiftool %s: %s" % (path, err))
    got = {}
    for line in out.splitlines():
        m = re.match(r"\[(.+?)\]\s+(\S+)\s*: (.*)$", line)
        if m:
            got.setdefault("%s:%s" % (m.group(1), m.group(2)), []).append(m.group(3))
    return got


def ffprobe_tags(path):
    return {k.lower(): v for k, v in run_ffprobe(path)[0]["format"].get("tags", {}).items()}


def check_wanted(path, probe, exif, with_exif):
    """probe, exif: {name: value, or None for gone}; a value of exif in bytes is compared with what exiftool -b gives."""
    problems = []
    if probe:
        got = ffprobe_tags(path)
        problems += ["ffprobe %s %r != %r" % (k, (got.get(k) or "")[:60], v and v[:60]) for k, v in probe.items() if got.get(k) != v]
    if exif and with_exif:
        got = run_exiftool(path)
        for k, v in exif.items():
            if isinstance(v, bytes):
                raw = exiftool_bytes(path, k)
                if raw != v:
                    problems.append("ExifTool -b %s: %d bytes %r != %d bytes %r" % (k, len(raw), raw[:40], len(v), v[:40]))
                continue
            values = got.get(k)
            if (values is not None) if v is None else (values is None or v not in values):
                problems.append("ExifTool %s %r != %r" % (k, values and [x[:60] for x in values], v and v[:60]))
    return problems


def id3_bytes(title):
    """An ID3v2.4 tag without padding, written by mutagen."""
    from mutagen.id3 import ID3, TIT2
    tags = ID3()
    tags.add(TIT2(encoding=3, text=[title]))
    target = io.BytesIO()
    tags.save(target, v1=0, padding=lambda info: 0)
    return target.getvalue()


def read_id32_title(path):
    """What mutagen reads in the tag cut out of the ID32 box of the movie."""
    from mutagen.id3 import ID3
    with open(path, "rb") as f:
        data = f.read()
    boxes = [u for u in units_of(data, parse_tree(data)) if u.kind == "id32"]
    if len(boxes) != 1:
        return "%d ID32 boxes" % len(boxes)
    return str(ID3(io.BytesIO(data[boxes[0].start + 14:boxes[0].end]))["TIT2"])


def change_sets_8b():
    """{file: [(name, ops or "id32", ffprobe, ExifTool)]}, 8 sets per file."""
    long_text = "x" * 8000
    qt = "com.apple.quicktime."
    png, jpeg = image_file("rgb.png"), image_file("baseline.jpg")
    udta = lambda *c: [("udta", "moov/udta#0", list(c))]
    gpp = lambda *c: [("3gpp", "moov/udta#0", list(c))]
    mdta = lambda *c: [("mdta", "moov/udta/meta#0", list(c))]
    new = lambda kind, *c: (kind, "new", [("add",)] + list(c))
    mov = [
        ("title", udta(("field", 1, "New title")), {"title": "New title", "artist": "Source artist"}, {"UserData:Title": "New title"}),
        ("long_title", udta(("field", 1, long_text)), {"title": long_text}, {"UserData:Title": long_text}),
        ("language", udta(("set", "©nam", "deu", "Neuer Titel")), {"title": "Source title"},     # ffprobe shows the first language
         {"UserData:Title": "Source title", "UserData:Title-deu": "Neuer Titel"}),
        ("fields", udta(("field", 2, "A"), ("field", 3, "B"), ("field", 6, "Jazz"), ("field", 7, "2003"), ("field", 13, "C"), ("field", 15, "D")),
         {"artist": "A", "album": "B", "genre": "Jazz", "date": "2003", "comment": "C", "copyright": "D", "title": "Source title"},
         {"UserData:Artist": "A", "UserData:Album": "B", "UserData:Genre": "Jazz", "UserData:ContentCreateDate": "2003",
          "UserData:Copyright": "D"}),
        ("remove", udta(("remove",)), {"title": None, "artist": None}, {"UserData:Title": None, "UserData:Artist": None}),
        ("new_mdta", [new("mdta", ("field", 1, "Key title"), ("field", 2, "Key artist"))], {},
         {"Keys:Title": "Key title", "Keys:Artist": "Key artist", "UserData:Title": "Source title"}),
        ("new_id32", "id32", {"title": "Source title"}, {"UserData:Title": "Source title"}),
        ("several_new", udta(("remove",)) + [new("ilst", ("field", 1, "List title")), new("3gpp", ("field", 2, "Performer")),
                                             new("mdta", ("field", 3, "Key album"))], {},
         {"ItemList:Title": "List title", "UserData:Performer": "Performer", "Keys:Album": "Key album"}),
    ]
    threegp = [
        ("title", gpp(("field", 1, "New title")), {}, {"UserData:Title": "New title", "UserData:Performer": "Source artist"}),
        ("long_title", gpp(("field", 1, long_text)), {}, {"UserData:Title": long_text}),
        ("language", gpp(("set", "titl", "deu", "Neuer Titel")), {}, {"UserData:Title": "Source title", "UserData:Title-deu": "Neuer Titel"}),
        ("fields", gpp(("field", 2, "A"), ("field", 3, "B"), ("field", 6, "Jazz"), ("field", 7, "2003"), ("field", 13, "C"), ("field", 15, "D")),
         {}, {"UserData:Performer": "A", "UserData:Album": "B", "UserData:Genre": "Jazz", "UserData:Year": "2003", "UserData:Description": "C",
              "UserData:Copyright": "D"}),
        ("keywords", gpp(("set", "kywd", None, "one"), ("set", "auth", None, "Author"), ("set", "coll", None, "Collection"),
                         ("set", "urat", None, "77"), ("field", 7, "2004")), {},
         {"UserData:Author": "Author", "UserData:CollectionName": "Collection", "UserData:Keywords": "one", "UserData:UserRating": "77",
          "UserData:Year": "2004"}),
        # ExifTool shows the track number of albm only as the byte behind the string: -b gives the body behind the language
        ("bytes", gpp(("set_bytes", "rtng", b"ABCDCRIT\x15\xc7Rated\0"), ("set_bytes", "clsf", b"EFGH\0\x07\x15\xc7Classified\0"),
                      ("set_bytes", "loci", b"\x15\xc7Place\0\x01" + bytes(4) + b"\0\x01\0\0" + bytes(4) + b"earth\0notes\0"),
                      ("set_bytes", "albm", b"\x15\xc7Record\0\x07")),
         {}, {"UserData:Title": "Source title", "UserData:Rating": "Entity=ABCD Criteria=CRIT Rated",
              "UserData:Classification": "Entity=EFGH Index=7 Classified",
              "UserData:LocationInformation": "Place Role=real Lat=1.00000 Lon=0.00000 Alt=0.00 Body=earth Notes=notes",
              "UserData:Album": b"Record\0\x07"}),
        ("thumbnail", gpp(("add_picture", jpeg, 0, None)), {}, {"UserData:Title": "Source title", "UserData:ThumbnailImage": jpeg}),
        ("remove", gpp(("remove",)), {}, {"UserData:Title": None, "UserData:Performer": None}),
    ]
    keys = [
        ("title", mdta(("field", 1, "New title")), {"title": "New title", "artist": "Source artist"}, {"Keys:Title": "New title"}),
        ("long_title", mdta(("field", 1, long_text)), {"title": long_text}, {"Keys:Title": long_text}),
        ("new_keys", mdta(("set", qt + "description", None, "About"), ("set", qt + "rating.user", None, "4.5")),
         {qt + "description": "About", "title": "Source title"}, {"Keys:Description": "About", "Keys:UserRating": "4.5"}),
        ("fields", mdta(("field", 2, "A"), ("field", 3, "B"), ("field", 9, "3/9"), ("field", 6, "Jazz")),
         {"artist": "A", "album": "B", "track": "3/9", "genre": "Jazz"}, {"Keys:Artist": "A", "Keys:Album": "B", "Keys:Genre": "Jazz"}),
        ("artwork", mdta(("add_picture", png, 3, None)), {"title": "Source title"}, {"Keys:Title": "Source title", "Keys:Artwork": png}),
        ("remove_field", mdta(("field", 1, None)), {"title": None, "artist": "Source artist"}, {"Keys:Title": None, "Keys:Artist": "Source artist"}),
        ("remove", mdta(("remove",)), {"title": None, "artist": None}, {"Keys:Title": None, "Keys:Artist": None}),
        # the new tag takes the emptied keys and ilst in moov/udta/meta (S31)
        ("renew", mdta(("remove",)) + [new("mdta", ("field", 1, "After"))], {qt + "title": "After", "title": None, "artist": None},
         {"Keys:Title": "After", "Keys:Artist": None}),
    ]
    return {"udta.mov": mov, "assets.3gp": threegp, "mdta.mp4": keys}


def selftest_write_8b(directory, check):
    """check(label, problems): counts a check.  Returns the number of saves and of in-place ones."""
    sources = make_sources_8b(directory)
    with_exif = exiftool_there()
    if not with_exif:
        print("SKIP ExifTool in WSL: the 3GPP boxes, the user data and mdta are not read by a second reader")
    saves = in_place = 0
    planted = False
    qt_title = "com.apple.quicktime.title"
    for name, sets in change_sets_8b().items():
        source = sources[name]
        with open(source, "rb") as f:
            data = f.read()
        stem = name.replace(".", "_")
        check(name + " sets", [] if len(sets) == 8 else ["%d change sets" % len(sets)])
        base_hashes = stream_hashes(source)
        base_problems = analyze(source)["problems"]
        for set_name, ops, probe, exif in sets:
            label = "%s_%s" % (stem, set_name)
            try:
                if ops == "id32":
                    box = full_box(b"ID32", 0, 0, lang16("und") + id3_bytes("Id32 title"))
                    out, mode = plan_mp4_boxes(data, [("new:meta", id32_meta_content(box))], 4096, BIG)
                else:
                    out, mode, _, _ = save_tags(data, ops, 4096, BIG)
            except Refused as r:
                check(label, ["refused: %s" % r])
                continue
            result = os.path.join(directory, "out_" + label + os.path.splitext(name)[1])
            with open(result, "wb") as f:
                f.write(out)
            saves += 1
            in_place += mode == "in-place"
            check(label + " positions", check_positions(data, out))
            hashes = stream_hashes(result)
            # FFmpeg reads the artwork as a picture stream of its own: the streams of the source must all be there, unchanged
            added = [h.split("=")[1] for h in hashes]
            same = hashes == base_hashes or set_name == "artwork" and not {h.split("=")[1] for h in base_hashes} - set(added)
            check(label + " streamhash", [] if same else ["%r != %r" % (base_hashes, hashes)])
            errors = decode_errors(result)
            check(label + " decode", [errors] if errors else [])
            check(label + " tags", check_wanted(result, probe, exif, with_exif))
            check(label + " reference", [p for p in analyze(result)["problems"] if p not in base_problems])
            if name == "mdta.mp4" and set_name == "remove":
                # the same in two saves: the file comes with the emptied boxes
                again, _, _, _ = save_tags(out, [("mdta", "new", [("add",), ("field", 1, "Later")])], 4096, BIG)
                later = os.path.join(directory, "out_" + stem + "_later.mp4")
                with open(later, "wb") as f:
                    f.write(again)
                check(label + " later positions", check_positions(out, again))
                check(label + " later tags", check_wanted(later, {qt_title: "Later"}, {"Keys:Title": "Later"}, with_exif))
            if ops == "id32":
                title = read_id32_title(result)
                check(label + " mutagen", [] if title == "Id32 title" else ["mutagen reads %r" % title])
            if name == "mdta.mp4" and set_name == "title":
                # the control: the first item of the mdta ilst gets the index of another key
                unit = next(u for u in units_of(out, parse_tree(out)) if u.kind == "mdta")
                ilst = child(unit.parent, b"ilst")
                at = ilst.payload + 4
                wrong = out[:at] + struct.pack(">I", 2 if u32(out, at) == 1 else 1) + out[at + 4:]
                broken = os.path.join(directory, "planted.mp4")
                with open(broken, "wb") as f:
                    f.write(wrong)
                problems = check_wanted(broken, probe, exif, with_exif)
                planted = True
                print("control (%s, wrong key index): %s" % (label, ("reported: %d problem(s), first: %s" % (len(problems), problems[0][:90]))
                                                            if problems else "NOT REPORTED"))
                check("control wrong key index", [] if problems else ["not reported"])
    if with_exif:
        # the control of the comparison of bytes: another picture than the one written must be reported
        problems = check_wanted(os.path.join(directory, "out_mdta_mp4_artwork.mp4"), {}, {"Keys:Artwork": image_file("baseline.jpg")}, True)
        check("control wrong artwork bytes", [] if problems else ["not reported"])
    check("control wrong key index ran", [] if planted else ["it did not run"])
    return saves, in_place


def check_vectors_8b(directory, check):
    lines, checks = vector_lines_8b()
    for name, before, after, mode in checks:
        check("vector 8b " + name, vector_problems(name, before, after, mode))
    with open(VECTORS_8B_PATH, encoding="ascii") as f:
        check("vectors_8b.txt up to date", [] if f.read() == "\n".join(lines) + "\n" else ["differs: run --vectors"])


# ---- the self test of step 8c: FFmpeg's fragmented files; the hash of every stream from the start and after a seek, with and without mfra

CENC_KEY = "00112233445566778899aabbccddeeff"


def make_sources_8c(directory):
    """name -> (path, the decryption key or None)."""
    sine = ["-f", "lavfi", "-i", "sine=frequency=440:duration=8:sample_rate=44100"]
    video = ["-f", "lavfi", "-i", "testsrc=duration=8:size=64x48:rate=10"]
    tags = ["-metadata", "title=Source title", "-metadata", "artist=Source artist"]
    audio = sine + tags + ["-c:a", "aac", "-frag_duration", "1000000"]
    frag = "+frag_keyframe+empty_moov"
    cenc = ["-encryption_scheme", "cenc-aes-ctr", "-encryption_key", CENC_KEY, "-encryption_kid", CENC_KEY]
    both = video + sine + tags + ["-c:v", "mpeg4", "-g", "10", "-c:a", "aac"]
    sources = {
        "explicit_base.mp4": audio + ["-movflags", frag],
        "moof_base.mp4": audio + ["-movflags", frag + "+default_base_moof"],
        "implicit_base.mp4": audio + ["-movflags", frag + "+omit_tfhd_offset"],
        "moov_samples.mp4": audio + ["-movflags", "+frag_keyframe"],
        # with an explicit base FFmpeg 8.1 writes a broken file here: the bases do not count the sidx it puts in front of the fragments
        "global_sidx.mp4": audio + ["-movflags", frag + "+global_sidx+default_base_moof"],
        "dash.mp4": audio + ["-movflags", "+dash"],
        "every_frame.mp4": sine + tags + ["-c:a", "aac", "-movflags", "+frag_every_frame+empty_moov"],
        "sound_video.mp4": both + ["-movflags", frag],
        "sound_video_moof_base.mp4": both + ["-movflags", frag + "+default_base_moof"],
        "sound_video_dash.mp4": both + ["-movflags", "+dash"],
        "smooth.ismv": audio + ["-f", "ismv"],
        "cenc.mp4": audio + ["-movflags", frag] + cenc,
        "cenc_moof_base.mp4": audio + ["-movflags", frag + "+default_base_moof"] + cenc,
    }
    out = {}
    for name, args in sources.items():
        path = os.path.join(directory, "frag_" + name)
        code, _, err = run(["ffmpeg", "-v", "error", "-y"] + args + [path])
        if code:
            raise RuntimeError("ffmpeg cannot make %s: %s" % (name, err))
        out[name] = (path, CENC_KEY if name.startswith("cenc") else None)
    return out


def fragment_hashes(path, key):
    """The stream hashes from the start, after a seek, and after a seek through the mfra."""
    with open(path, "rb") as f:
        skip = front_length(f.read())      # FFmpeg finds no moov behind an ID3v2 tag unless told; the positions stay those of the file
    out = []
    for options in ([], ["-ss", "4.5"], ["-use_mfra_for", "pts", "-ss", "4.5"]):
        options = options + (["-decryption_key", key] if key else []) + (["-skip_initial_bytes", str(skip)] if skip else [])
        code, text, err = run(["ffmpeg", "-v", "error"] + options + ["-i", path, "-map", "0:v?", "-map", "0:a?", "-c", "copy", "-f", "streamhash", "-"])
        if code or err.strip():
            out.append("error: " + err.strip()[:200])
        else:
            out.append(sorted(text.split()))
    return out


def check_sidx(before, after):
    """FFmpeg does not notice a wrong sidx: every reference begins at a moof or a sidx, and the last ends at the boundary it ended at."""
    problems = []
    rb, ra = tree_of(before), tree_of(after)
    old, new = [k for k in rb.kids if k.type == b"sidx"], [k for k in ra.kids if k.type == b"sidx"]
    if len(old) != len(new):
        return ["%d sidx boxes, before %d" % (len(new), len(old))]
    begins = {k.start for k in ra.kids if k.type in (b"moof", b"sidx")}
    for a, b in zip(old, new):
        _, _, first, references = read_sidx(before, a)
        _, _, first2, references2 = read_sidx(after, b)
        bounds = sidx_bounds(b, first2, references2)
        problems += ["%s: reference %d begins at %d, at no moof or sidx" % (b.path, i, p) for i, p in enumerate(bounds[:-1]) if p not in begins]
        was = edge(rb, sidx_bounds(a, first, references)[-1])
        if edge(ra, bounds[-1]) != was:
            problems.append("%s: the last reference ends at %r, before at %r" % (b.path, edge(ra, bounds[-1]), was))
    return problems


def planted_fragment_faults(before, after, kinds):
    """The controls: [(kind, what the checks say about one wrong number of that kind in `after`)]; kinds of "tfhd", "tfra", "sidx"."""
    root = tree_of(after)
    boxes = [n for k in root.kids if k.type in (b"moof", b"mfra") for n in [k] + inner(after, k)]
    boxes += [m for n in boxes if n.type == b"traf" for m in inner(after, n)]

    def raised(position, length):
        return after[:position] + (int.from_bytes(after[position:position + length], "big") + 4).to_bytes(length, "big") + after[position + length:]

    out = []
    for kind in kinds:
        if kind == "tfhd":
            tfhd = [n for n in boxes if n.type == b"tfhd" and after[n.payload + 3] & 1][-1]
            wrong = raised(tfhd.payload + 8, 8)
        elif kind == "tfra":
            tfra = next(n for n in boxes if n.type == b"tfra")
            half = 8 if after[tfra.payload] else 4
            wrong = raised(tfra.payload + read_tfra(after, tfra)[2][-1][0] + half, half)
        else:
            sidx = next(k for k in root.kids if k.type == b"sidx")
            width, at, _, _ = read_sidx(after, sidx)
            wrong = raised(sidx.payload + at, width)
        out.append((kind, check_fragments(before, wrong) + check_sidx(before, wrong)))
    return out


class SparseTail:
    """A file of `head`, `zeros` zero bytes and `tail`, without the bytes of the zeros."""
    def __init__(self, head, zeros, tail):
        self.head, self.zeros, self.tail = head, zeros, tail

    def __len__(self):
        return len(self.head) + self.zeros + len(self.tail)

    def __getitem__(self, s):
        if not isinstance(s, slice):
            return self[s:s + 1][0]
        start, stop, _ = s.indices(len(self))
        middle, end = len(self.head), len(self.head) + self.zeros
        return (self.head[start:stop] + bytes(max(0, min(stop, end) - max(start, middle)))
                + self.tail[max(0, start - end):max(0, stop - end)])


def check_wide_tfra(check):
    """S42: a moof just below 4 GiB behind the mfra that names it: the tfra becomes version 1 and everything behind it moves again."""
    ftyp = FTYP[1](None)
    moov = frag_moov(None)
    wanted = 0xFFFFFFFF - 50

    def make(zeros):
        mfra = lambda moof: mfra_box(tfra_box([(0, moof), (1024, moof)]))
        head = ftyp + moov + mfra(0)
        moof_at = len(head) + 16 + zeros
        head = ftyp + moov + mfra(moof_at) + struct.pack(">I4sQ", 1, b"mdat", 16 + zeros)
        traf = lambda offset: moof_box(tfhd_box(base=moof_at) + trun_box([24], offset))
        return SparseTail(head, zeros, traf(len(traf(0)) + 8) + media("a", 24))

    data = make(wanted - len(make(0).head))
    rewrites, _ = rewrites_of(data, [("ilst", "moov/udta/meta#0", [("field", 1, "L" * 200)])])
    pieces, mode = plan_box_pieces(data, rewrites, 64, BIG)
    head, tail, zeros = b"", b"", None
    for piece in pieces:
        if piece[0] == "copy" and piece[2] - piece[1] > 1 << 30:
            start = next(k for k in tree_of(data).kids if k.type == b"mdat").start
            assert piece[1] == start
            head += bytes(data[start:start + 16])
            zeros = piece[2] - piece[1] - 16
            continue
        said = piece[1] if piece[0] == "bytes" else bytes(data[piece[1]:piece[2]])
        if zeros is None:
            head += said
        else:
            tail += said
    out = SparseTail(head, zeros, tail)
    root = tree_of(out)
    tfra = inner(out, next(k for k in root.kids if k.type == b"mfra"))[0]
    version, _, entries, _ = read_tfra(out, tfra)
    moof = next(k for k in root.kids if k.type == b"moof").start
    print("tfra at the 4 GiB limit: %s, version %d, moof at %d, before at %d" % (mode, version, moof, wanted))
    check("wide tfra version", [] if version == 1 and moof > 0xFFFFFFFF else ["version %d, moof at %d" % (version, moof)])
    check("wide tfra entries", [] if [e[1] for e in entries] == [moof, moof] else ["%r != %d" % (entries, moof)])
    check("wide tfra positions", check_positions(data, out))


def selftest_write_8c(directory, check):
    """check(label, problems): counts a check.  Returns (files, saves compared)."""
    sources = make_sources_8c(directory)
    saves = []
    controls = {}
    tag = id3_bytes("In front " * 60)

    def check_source(name, source, key):
        stem = "frag_" + name.replace(".", "_")
        with open(source, "rb") as f:
            original = f.read()
        hashes = fragment_hashes(source, key)
        check(stem + " hashes of the source", [h for h in hashes if isinstance(h, str) or not h])
        counts = collections.Counter(k.type.decode("latin-1") for k in tree_of(original).kids)
        base_problems = analyze(source)["problems"]
        print("%-28s %s" % (name, " ".join("%s %d" % (t, counts[t]) for t in ("moof", "sidx", "mfra") if counts[t])))

        def done(label, before, after, mode):
            result = os.path.join(directory, "out_%s_%s%s" % (stem, label, os.path.splitext(name)[1]))
            with open(result, "wb") as f:
                f.write(after)
            saves.append((name, label, mode))
            label = "%s %s" % (stem, label)
            check(label + " positions", check_positions(before, after))
            check(label + " sidx", check_sidx(before, after))
            now = fragment_hashes(result, key)
            for what, a, b in zip(("from the start", "-ss", "mfra -ss"), hashes, now):
                check("%s streamhash %s" % (label, what), [] if a == b else ["%r != %r" % (a, b)])
            if not front_length(after):
                check(label + " reference", [p for p in analyze(result)["problems"] if p not in base_problems])

        def save(label, before, changes, max_padding, title):
            if ilst_of(before) is None and changes[0][0] != "add":
                changes = [("add",)] + changes
            padding = 0 if max_padding == 0 else 64
            after, mode, messages, _ = mp4_save(before, "moov/udta/meta/ilst", changes, padding, max_padding)
            done(label, before, after, mode)
            check("%s %s rebuild" % (stem, label), [] if mode == "rebuild" else [mode])
            check("%s %s infos" % (stem, label), [] if (INFO_MANIFEST in messages) == bool(counts["sidx"]) and INFO_INDEX not in messages
                  else ["%r" % messages])
            path = os.path.join(directory, "out_%s_%s%s" % (stem, label, os.path.splitext(name)[1]))
            got = run_ffprobe(path)[0]["format"].get("tags", {}).get("title")
            check("%s %s title" % (stem, label), [] if got == title else ["%r" % (got and got[:40])])
            return after

        grown = save("grow", original, [("field", 1, "x" * 8000)], BIG, "x" * 8000)
        save("shrink", grown, [("field", 1, "T")], 0, "T")
        removed = save("remove", grown, [("remove",)], 0, None)
        save("new_tag", removed, [("add",), ("field", 1, "y" * 9000)], BIG, "y" * 9000)     # longer than any room the saves before left
        front = with_front(original, tag)
        done("front_add", original, front, "rebuild")
        back = with_front(front, b"")
        done("front_remove", front, back, "rebuild")
        check(stem + " front tag removed again", [] if back == original else ["not the original"])
        kinds = {"explicit_base.mp4": ["tfhd", "tfra"], "global_sidx.mp4": ["sidx"]}.get(name)
        if kinds:
            controls.update(planted_fragment_faults(original, grown, kinds))

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        for f in [pool.submit(check_source, name, source, key) for name, (source, key) in sources.items()]:
            f.result()
    for kind in ("tfhd", "tfra", "sidx"):
        what, problems = "one " + kind, controls.get(kind)
        print("control (%s wrong): %s" % (what, ("reported: %d problem(s), first: %s" % (len(problems), problems[0][:110])) if problems else "NOT REPORTED"))
        check("control %s wrong" % what, [] if problems else ["not reported"])
    check_wide_tfra(check)
    lines, checks = vector_lines_8c()
    for name, before, after, mode in checks:
        check("vector 8c " + name, vector_problems(name, before, after, mode))
    with open(VECTORS_8C_PATH, encoding="ascii") as f:
        check("vectors_8c.txt up to date", [] if f.read() == "\n".join(lines) + "\n" else ["differs: run --vectors"])
    return len(sources), len(saves)


def main(argv):
    sys.stdout.reconfigure(errors="replace")   # tags may hold characters the console code page cannot show
    if len(argv) == 3 and argv[1] == "--selftest":
        return selftest(argv[2])
    if len(argv) == 3 and argv[1] == "--selftest-write":
        return selftest_write(argv[2])
    if len(argv) == 2 and argv[1] == "--vectors":
        return write_vectors() or write_vectors_8b() or write_vectors_8c()
    if len(argv) == 3 and argv[1] == "--analyze":
        print(json.dumps(analyze(argv[2]), default=str, ensure_ascii=False, indent=1))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
