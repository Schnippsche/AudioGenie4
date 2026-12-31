"""An independent reader of ASF / WMA files, written from the digest of the Microsoft ASF specification, revision 01.20.03
(docs/formats/asf-sources.md) and nothing else - not from src/, not from AG3.  It exists to check the test builder
(tests/support/asf_builder.hpp, later) and the library: "a valid file" must not be defined by the library alone (lesson L10).

  python -I tools/check/asf_reference.py --analyze <file>        the analysis as JSON
  python -I tools/check/asf_reference.py --selftest <dir|file>   every ASF file against ffprobe, ffmpeg and mutagen (those that are
                                                                 installed); a <name>.json next to a file is a manifest of expected values
                                                                 (keys of analyze(), compared for equality, "tags" as a subset)

analyze(path) returns a dict:
  file_size, problems (a list of strings), header {size, count, reserved1, reserved2}, objects (the top level: guid name, offset, size),
  file_properties {...}, streams [{number, type, codec_tag, channels, rate, avg_bytes, block_align, bits, extra_size, wma {...}, ...}],
  tags [{kind, key, type, value, stream, lang}], pictures [{kind, type, mime, description, size, md5}], codecs [...], header_extension
  [{guid name, size}], padding [sizes], data {offset, size, header_size 50, file_id, packets, ...}, digest_md5 (the Data Object after its
  50 header bytes), per-stream packet statistics (payload bytes, media objects, md5 of the media objects in order), indexes.
"""
import hashlib
import json
import os
import struct
import subprocess
import sys
import uuid

ASF_GUIDS = {
    "75B22630-668E-11CF-A6D9-00AA0062CE6C": "Header",
    "75B22636-668E-11CF-A6D9-00AA0062CE6C": "Data",
    "33000890-E5B1-11CF-89F4-00A0C90349CB": "SimpleIndex",
    "D6E229D3-35DA-11D1-9034-00A0C90349BE": "Index",
    "FEB103F8-12AD-4C64-840F-2A1D2F7AD48C": "MediaObjectIndex",
    "3CB73FD0-0C4A-4803-953D-EDF7B6228F0C": "TimecodeIndex",
    "8CABDCA1-A947-11CF-8EE4-00C00C205365": "FileProperties",
    "B7DC0791-A9B7-11CF-8EE6-00C00C205365": "StreamProperties",
    "5FBF03B5-A92E-11CF-8EE3-00C00C205365": "HeaderExtension",
    "86D15240-311D-11D0-A3A4-00A0C90348F6": "CodecList",
    "1EFB1A30-0B62-11D0-A39B-00A0C90348F6": "ScriptCommand",
    "F487CD01-A951-11CF-8EE6-00C00C205365": "Marker",
    "D6E229DC-35DA-11D1-9034-00A0C90349BE": "BitrateMutualExclusion",
    "75B22635-668E-11CF-A6D9-00AA0062CE6C": "ErrorCorrection",
    "75B22633-668E-11CF-A6D9-00AA0062CE6C": "ContentDescription",
    "D2D0A440-E307-11D2-97F0-00A0C95EA850": "ExtendedContentDescription",
    "2211B3FA-BD23-11D2-B4B7-00A0C955FC6E": "ContentBranding",
    "7BF875CE-468D-11D1-8D82-006097C9A2B2": "StreamBitrateProperties",
    "2211B3FB-BD23-11D2-B4B7-00A0C955FC6E": "ContentEncryption",
    "298AE614-2622-4C17-B935-DAE07EE9289C": "ExtendedContentEncryption",
    "2211B3FC-BD23-11D2-B4B7-00A0C955FC6E": "DigitalSignature",
    "1806D474-CADF-4509-A4BA-9AABCB96AAE8": "Padding",
    "14E6A5CB-C672-4332-8399-A96952065B5A": "ExtendedStreamProperties",
    "A08649CF-4775-4670-8A16-6E35357566CD": "AdvancedMutualExclusion",
    "D1465A40-5A79-4338-B71B-E36B8FD6C249": "GroupMutualExclusion",
    "D4FED15B-88D3-454F-81F0-ED5C45999E24": "StreamPrioritization",
    "A69609E6-517B-11D2-B6AF-00C04FD908E9": "BandwidthSharing",
    "7C4346A9-EFE0-4BFC-B229-393EDE415C85": "LanguageList",
    "C5F8CBEA-5BAF-4877-8467-AA8C44FA4CCA": "Metadata",
    "44231C94-9498-49D1-A141-1D134E457054": "MetadataLibrary",
    "D6E229DF-35DA-11D1-9034-00A0C90349BE": "IndexParameters",
    "6B203BAD-3F11-48E4-ACA8-D7613DE2CFA7": "MediaObjectIndexParameters",
    "F55E496D-9797-4B5D-8C8B-604DFE9BFB24": "TimecodeIndexParameters",
    "43058533-6981-49E6-9B74-AD12CB86D58C": "AdvancedContentEncryption",
    "26F18B5D-4584-47EC-9F5F-0E651F0452C9": "Compatibility",   # not the spec's table (it prints the Header GUID): seen in real files before 4.12's layout
}
NAME_TO_GUID = {v: k for k, v in ASF_GUIDS.items()}
STREAM_TYPES = {
    "F8699E40-5B4D-11CF-A8FD-00805F5C442B": "audio",
    "BC19EFC0-5B4D-11CF-A8FD-00805F5C442B": "video",
    "59DACFC0-59E6-11D0-A3AC-00A0C90348F6": "command",
    "B61BE100-5B4E-11CF-A8FD-00805F5C442B": "jfif",
    "35907DE0-E415-11CF-A917-00805F5C442B": "degradable-jpeg",
    "91BD222C-F21C-497A-8B6D-5AA86BFC0185": "file-transfer",
    "3AFB65E2-47EF-40F2-AC2C-70A90D71D343": "binary",
}
ERROR_CORRECTION = {
    "20FB5700-5B55-11CF-A8FD-00805F5C442B": "none",
    "BFC3CD50-618F-11CF-8BB2-00AA00B4E220": "audio-spread",
}
RESERVED_1 = "ABD3D211-A9BA-11CF-8EE6-00C00C205365"
RESERVED_2 = "86D15241-311D-11D0-A3A4-00A0C90348F6"
TYPE_NAMES = {0: "string", 1: "bytes", 2: "bool", 3: "dword", 4: "qword", 5: "word", 6: "guid"}
LEN_SIZES = (0, 1, 2, 4)   # the "length type" fields of the packet headers: 00 absent, 01 BYTE, 10 WORD, 11 DWORD
HEADER_SIZE = 30
DATA_HEADER_SIZE = 50
OBJECT_HEADER = 24


def guid_text(b):
    return str(uuid.UUID(bytes_le=bytes(b))).upper()


def guid_name(g):
    return ASF_GUIDS.get(g, "unknown")


def u8(d, p):
    return d[p]


def u16(d, p):
    return struct.unpack_from("<H", d, p)[0]


def u32(d, p):
    return struct.unpack_from("<I", d, p)[0]


def u64(d, p):
    return struct.unpack_from("<Q", d, p)[0]


def md5(b):
    return hashlib.md5(bytes(b)).hexdigest()


def wstr(raw, problems, what):
    """UTF-16LE up to the end of raw; trailing NULs dropped (the NUL is recommended, not required)."""
    if len(raw) % 2:
        problems.append("%s: odd number of bytes in a UTF-16 string" % what)
        raw = raw[:-1]
    try:
        s = bytes(raw).decode("utf-16-le")
    except UnicodeDecodeError:
        problems.append("%s: invalid UTF-16" % what)
        s = bytes(raw).decode("utf-16-le", "replace")
    return s.rstrip("\x00")


class Reader:
    """A cursor over data[pos:end] that records a problem instead of raising when a field does not fit."""

    def __init__(self, data, pos, end, problems, what):
        self.d, self.p, self.end, self.problems, self.what = data, pos, end, problems, what
        self.ok = True

    def left(self):
        return self.end - self.p

    def take(self, n):
        if n < 0 or n > self.left():
            if self.ok:
                self.problems.append("%s: truncated (%d bytes wanted, %d left)" % (self.what, n, self.left()))
            self.ok = False
            r = bytes(self.d[self.p:self.end])
            self.p = self.end
            return r
        r = bytes(self.d[self.p:self.p + n])
        self.p += n
        return r

    def num(self, fmt):
        n = struct.calcsize(fmt)
        r = self.take(n)
        if len(r) < n:
            return 0
        return struct.unpack("<" + fmt, r)[0]

    def u8(self):
        return self.num("B")

    def u16(self):
        return self.num("H")

    def u32(self):
        return self.num("I")

    def u64(self):
        return self.num("Q")

    def guid(self):
        r = self.take(16)
        return guid_text(r) if len(r) == 16 else "00000000-0000-0000-0000-000000000000"


# ---------------------------------------------------------------------------------------------------------------------------------------
# Objects (digest 1)
# ---------------------------------------------------------------------------------------------------------------------------------------

def walk_objects(data, start, end, problems, what):
    """The objects in data[start:end]: (guid, offset, size); stops at the first one that does not fit."""
    out = []
    p = start
    while p < end:
        if end - p < OBJECT_HEADER:
            problems.append("%s: %d stray bytes at %d" % (what, end - p, p))
            break
        g = guid_text(data[p:p + 16])
        size = u64(data, p + 16)
        out.append((g, p, size))
        if size < OBJECT_HEADER or p + size > end:
            problems.append("%s: object %s at %d has size %d (does not fit, %d left)" % (what, guid_name(g), p, size, end - p))
            out[-1] = (g, p, min(max(size, OBJECT_HEADER), end - p) if size >= OBJECT_HEADER else OBJECT_HEADER)
            if size < OBJECT_HEADER:
                break
            p = end
            continue
        p += size
    return out


def parse_waveformatex(raw, problems, what):
    if len(raw) < 18:
        problems.append("%s: audio type-specific data of %d bytes (WAVEFORMATEX needs 18)" % (what, len(raw)))
        if len(raw) < 16:
            return {}
    tag, ch, rate, avg, align, bits = struct.unpack_from("<HHIIHH", raw, 0)
    cb = u16(raw, 16) if len(raw) >= 18 else 0
    info = {"codec_tag": tag, "channels": ch, "rate": rate, "avg_bytes": avg, "block_align": align, "bits": bits, "extra_size": cb}
    if len(raw) >= 18 and 18 + cb != len(raw):
        problems.append("%s: cbSize %d does not match the %d bytes after the WAVEFORMATEX" % (what, cb, len(raw) - 18))
    extra = raw[18:18 + cb]
    if tag in (0x0161, 0x0162, 0x0163) and len(extra) >= 10:
        # WMA_TYPE_SPECIFIC_DATA after the WAVEFORMATEX: dwSamplesPerBlock, wEncodeOptions, dwSuperBlockAlign
        info["wma"] = {"samples_per_block": u32(extra, 0), "encode_options": u16(extra, 4), "super_block_align": u32(extra, 6),
                       "extra_hex": bytes(extra).hex()}
    elif extra:
        info["extra_hex"] = bytes(extra).hex()
    return info


def parse_stream_properties(data, off, size, problems, what):
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
    stype = r.guid()
    ec_type = r.guid()
    time_offset = r.u64()
    ts_len = r.u32()
    ec_len = r.u32()
    flags = r.u16()
    r.u32()
    ts = r.take(ts_len)
    ec = r.take(ec_len)
    s = {"number": flags & 0x7F, "encrypted": bool(flags & 0x8000), "type": STREAM_TYPES.get(stype, "unknown"), "type_guid": stype,
         "error_correction": ERROR_CORRECTION.get(ec_type, ec_type), "time_offset": time_offset, "type_specific_size": ts_len}
    if size < 78:
        problems.append("%s: Stream Properties Object of %d bytes (at least 78)" % (what, size))
    if s["number"] == 0:
        problems.append("%s: stream number 0" % what)
    if s["type"] == "audio":
        s.update(parse_waveformatex(ts, problems, what))
    if ec_type.upper() == "BFC3CD50-618F-11CF-8BB2-00AA00B4E220" and len(ec) >= 7:
        span, vpl, vcl, sdl = struct.unpack_from("<BHHH", ec, 0)
        s["spread"] = {"span": span, "virtual_packet_length": vpl, "virtual_chunk_length": vcl, "silence_length": sdl}
    return s


def parse_value(kind, typ, raw, problems, what):
    """The value of an attribute as Python data: str, int, bool, a dict for bytes/guid.  BOOL is 4 bytes in the Extended Content
    Description Object and 2 bytes in the Metadata and Metadata Library Objects."""
    if typ == 0:
        return wstr(raw, problems, what)
    if typ == 1:
        return {"bytes": len(raw), "md5": md5(raw)}
    if typ == 2:
        want = 4 if kind == "extended" else 2
        if len(raw) != want:
            problems.append("%s: BOOL of %d bytes in a %s object (expected %d)" % (what, len(raw), kind, want))
        return bool(int.from_bytes(raw, "little")) if raw else False
    if typ in (3, 4, 5):
        want = {3: 4, 4: 8, 5: 2}[typ]
        if len(raw) != want:
            problems.append("%s: %s of %d bytes (expected %d)" % (what, TYPE_NAMES[typ], len(raw), want))
            return 0
        return int.from_bytes(raw, "little")
    if typ == 6:
        if len(raw) != 16:
            problems.append("%s: GUID of %d bytes" % (what, len(raw)))
            return None
        return guid_text(raw)
    problems.append("%s: unknown value type %d" % (what, typ))
    return {"bytes": len(raw), "md5": md5(raw)}


def parse_picture(raw, problems, what):
    """WM/Picture: type u8, size u32, MIME (UTF-16LE NUL), description (UTF-16LE NUL), data.  [D] layout, see asf-sources.md 6."""
    if len(raw) < 1 + 4 + 2 + 2:
        problems.append("%s: WM/Picture of %d bytes" % (what, len(raw)))
        return None

    def cstr(p):
        q = p
        while q + 1 < len(raw) and raw[q:q + 2] != b"\x00\x00":
            q += 2
        if q + 1 >= len(raw):
            return None, len(raw)
        return wstr(raw[p:q], problems, what), q + 2

    ptype = raw[0]
    size = u32(raw, 1)
    mime, p = cstr(5)
    desc, p = cstr(p) if mime is not None else (None, 5)
    if mime is None or desc is None:
        problems.append("%s: WM/Picture strings are not terminated" % what)
        return None
    data = raw[p:]
    if len(data) != size:
        problems.append("%s: WM/Picture says %d bytes of picture data, %d are there" % (what, size, len(data)))
    return {"type": ptype, "mime": mime, "description": desc, "size": len(data), "md5": md5(data)}


def parse_content_description(data, off, size, problems, tags):
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, "ContentDescription")
    lens = [r.u16() for _ in range(5)]
    for name, n in zip(("Title", "Author", "Copyright", "Description", "Rating"), lens):
        raw = r.take(n)
        tags.append({"kind": "content", "key": name, "type": "string", "value": wstr(raw, problems, "ContentDescription " + name),
                     "stream": 0, "lang": None, "bytes": n})
    if r.left():
        problems.append("ContentDescription: %d bytes after the five strings" % r.left())


def parse_extended_content(data, off, size, problems, tags, pics):
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, "ExtendedContentDescription")
    count = r.u16()
    for i in range(count):
        if not r.ok:
            break
        nlen = r.u16()
        name = wstr(r.take(nlen), problems, "ExtendedContentDescription name")
        typ = r.u16()
        vlen = r.u16()
        raw = r.take(vlen)
        add_attribute(tags, pics, "extended", name, typ, raw, 0, None, problems)
    if r.left():
        problems.append("ExtendedContentDescription: %d bytes after %d descriptors" % (r.left(), count))


def add_attribute(tags, pics, kind, name, typ, raw, stream, lang, problems):
    what = "%s '%s'" % (kind, name)
    if name == "WM/Picture" and typ == 1:
        pic = parse_picture(raw, problems, what)
        if pic:
            pic["kind"] = kind
            pic["stream"] = stream
            pics.append(pic)
        return
    tags.append({"kind": kind, "key": name, "type": TYPE_NAMES.get(typ, "type%d" % typ), "value": parse_value(kind, typ, raw, problems, what),
                 "stream": stream, "lang": lang})


def parse_metadata(data, off, size, problems, tags, pics, library):
    kind = "library" if library else "metadata"
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, kind)
    count = r.u16()
    for i in range(count):
        if not r.ok:
            break
        first = r.u16()   # reserved (Metadata) or the language list index (Metadata Library)
        stream = r.u16()
        nlen = r.u16()
        typ = r.u16()
        dlen = r.u32()
        name = wstr(r.take(nlen), problems, kind + " name")
        raw = r.take(dlen)
        if not library and first != 0:
            problems.append("Metadata '%s': reserved field is %d" % (name, first))
        if not library and dlen >= 65536:
            problems.append("Metadata '%s': data length %d (valid: below 65536)" % (name, dlen))
        if stream > 127:
            problems.append("%s '%s': stream number %d" % (kind, name, stream))
        add_attribute(tags, pics, kind, name, typ, raw, stream, first if library else None, problems)
    if r.left():
        problems.append("%s: %d bytes after %d records" % (kind, r.left(), count))


def parse_codec_list(data, off, size, problems):
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, "CodecList")
    if r.guid() != RESERVED_2:
        problems.append("CodecList: reserved GUID is not ASF_Reserved_2")
    count = r.u32()
    out = []
    for _ in range(count):
        if not r.ok:
            break
        typ = r.u16()
        name = wstr(r.take(2 * r.u16()), problems, "CodecList name")
        desc = wstr(r.take(2 * r.u16()), problems, "CodecList description")
        info = r.take(r.u16())
        out.append({"type": {1: "video", 2: "audio"}.get(typ, "unknown"), "name": name, "description": desc, "info_bytes": len(info)})
    return out


def parse_extended_stream(data, off, size, problems):
    r = Reader(data, off + OBJECT_HEADER, off + size, problems, "ExtendedStreamProperties")
    start, end = r.u64(), r.u64()
    bitrate, bufsize, fullness, abitrate, abuf, afull, maxobj = (r.u32() for _ in range(7))
    flags = r.u32()
    number = r.u16()
    lang = r.u16()
    avg_frame = r.u64()
    n_names = r.u16()
    n_ext = r.u16()
    names = []
    for _ in range(n_names):
        li = r.u16()
        names.append({"lang": li, "name": wstr(r.take(r.u16()), problems, "ExtendedStreamProperties name")})
    ext = []
    for _ in range(n_ext):
        eg = r.guid()
        esize = r.u16()
        info = r.take(r.u32())
        ext.append({"guid": eg, "data_size": esize, "info_bytes": len(info)})
    out = {"number": number, "start_ms": start, "end_ms": end, "bitrate": bitrate, "buffer_ms": bufsize, "max_object_size": maxobj,
           "flags": flags, "lang_index": lang, "avg_time_per_frame": avg_frame, "names": names, "payload_extensions": ext}
    if r.left() >= OBJECT_HEADER:
        g = guid_text(data[r.p:r.p + 16])
        sz = u64(data, r.p + 16)
        if g == NAME_TO_GUID["StreamProperties"] and r.p + sz <= r.end:
            out["stream"] = parse_stream_properties(data, r.p, sz, problems, "embedded stream properties")
    if size < 88:
        problems.append("ExtendedStreamProperties of %d bytes (at least 88)" % size)
    return out


def parse_header_children(data, objs, problems, a, depth=0):
    """Fills the analysis from the header's child objects (also those found inside the Header Extension Object)."""
    for g, off, size in objs:
        name = guid_name(g)
        what = name
        if name == "FileProperties":
            if "file_properties" in a:
                problems.append("more than one File Properties Object")
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            fid = r.guid()
            fsize, created, packets, play, send, preroll = (r.u64() for _ in range(6))
            flags = r.u32()
            mn, mx, maxbr = r.u32(), r.u32(), r.u32()
            if size < 104:
                problems.append("File Properties Object of %d bytes (at least 104)" % size)
            a["file_properties"] = {"file_id": fid, "file_size": fsize, "creation_100ns": created, "packets": packets,
                                    "play_duration_100ns": play, "send_duration_100ns": send, "preroll_ms": preroll,
                                    "broadcast": bool(flags & 1), "seekable": bool(flags & 2), "flags": flags,
                                    "min_packet": mn, "max_packet": mx, "max_bitrate": maxbr}
            if flags >> 2:
                problems.append("File Properties: reserved flag bits set (0x%X)" % flags)
        elif name == "StreamProperties":
            a["streams"].append(parse_stream_properties(data, off, size, problems, "stream properties #%d" % (len(a["streams"]) + 1)))
        elif name == "HeaderExtension":
            if depth:
                problems.append("Header Extension Object inside a Header Extension Object")
                continue
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            if r.guid() != RESERVED_1:
                problems.append("HeaderExtension: reserved field 1 is not ASF_Reserved_1")
            r2 = r.u16()
            if r2 != 6:
                problems.append("HeaderExtension: reserved field 2 is %d (6 expected)" % r2)
            dsize = r.u32()
            if size < 46:
                problems.append("HeaderExtension of %d bytes (at least 46)" % size)
            if dsize != size - 46:
                problems.append("HeaderExtension: data size %d, object size - 46 is %d" % (dsize, size - 46))
            end = min(off + size, off + 46 + dsize)
            kids = walk_objects(data, off + 46, end, problems, "header extension")
            if kids and kids[-1][1] + kids[-1][2] != end:
                problems.append("HeaderExtension: children do not fill the data")
            a["header_extension"] = [{"guid": guid_name(g2), "size": s2} for g2, o2, s2 in kids]
            parse_header_children(data, kids, problems, a, depth + 1)
        elif name == "ContentDescription":
            parse_content_description(data, off, size, problems, a["tags"])
        elif name == "ExtendedContentDescription":
            parse_extended_content(data, off, size, problems, a["tags"], a["pictures"])
        elif name == "Metadata":
            parse_metadata(data, off, size, problems, a["tags"], a["pictures"], False)
        elif name == "MetadataLibrary":
            parse_metadata(data, off, size, problems, a["tags"], a["pictures"], True)
        elif name == "CodecList":
            a["codecs"] = parse_codec_list(data, off, size, problems)
        elif name == "ExtendedStreamProperties":
            a["extended_streams"].append(parse_extended_stream(data, off, size, problems))
        elif name == "Padding":
            a["padding"].append(size - OBJECT_HEADER)
        elif name == "LanguageList":
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            langs = []
            for _ in range(r.u16()):
                langs.append(wstr(r.take(r.u8()), problems, "language id"))
            a["languages"] = langs
        elif name == "StreamBitrateProperties":
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            recs = []
            for _ in range(r.u16()):
                fl = r.u16()
                recs.append({"stream": fl & 0x7F, "avg_bitrate": r.u32()})
            a["stream_bitrates"] = recs
        elif name == "ContentBranding":
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            typ = r.u32()
            img = r.take(r.u32())
            url = r.take(r.u32())
            cr = r.take(r.u32())
            a["branding"] = {"image_type": typ, "image_bytes": len(img), "image_md5": md5(img), "image_url": url.decode("latin-1").rstrip("\x00"),
                             "copyright_url": cr.decode("latin-1").rstrip("\x00")}
        elif name == "Marker":
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            r.guid()
            count = r.u32()
            r.u16()
            mname = wstr(r.take(r.u16()), problems, "marker name")
            marks = []
            for _ in range(count):
                if not r.ok:
                    break
                moff = r.u64()
                pt = r.u64()
                elen = r.u16()
                send = r.u32()
                fl = r.u32()
                dl = r.u32()
                desc = wstr(r.take(2 * dl), problems, "marker description")
                if elen != 12 + 2 * dl:
                    problems.append("Marker: entry length %d, expected %d" % (elen, 12 + 2 * dl))
                marks.append({"offset": moff, "time_100ns": pt, "send_ms": send, "description": desc})
            a["markers"] = {"name": mname, "entries": marks}
        elif name == "ScriptCommand":
            r = Reader(data, off + OBJECT_HEADER, off + size, problems, what)
            r.guid()
            a["script_commands"] = r.u16()
        elif name in ("ContentEncryption", "ExtendedContentEncryption", "AdvancedContentEncryption"):
            a["protected"] = True
        elif name == "DigitalSignature":
            a["signed"] = True
        elif name == "ErrorCorrection":
            a["error_correction_object"] = True
        elif name == "unknown":
            a["unknown_header_objects"].append({"guid": g, "size": size})


# ---------------------------------------------------------------------------------------------------------------------------------------
# Data packets (digest 7)
# ---------------------------------------------------------------------------------------------------------------------------------------

class Stream:
    """The reassembly of the media objects of one stream: fragments that follow each other (offset 0 starts a new object)."""

    def __init__(self):
        self.payload_bytes = 0
        self.fragments = 0
        self.objects = []        # completed media objects in order
        self.object_bytes = 0
        self.keyframes = 0
        self.cur = None          # [objnum, size, bytearray]
        self.problems = []
        self.times = []

    def finish(self):
        if self.cur is not None:
            self.problems.append("media object %d is incomplete (%d of %d bytes)" % (self.cur[0], len(self.cur[2]), self.cur[1]))
            self.cur = None

    def add(self, objnum, offset, objsize, data, key, ptime, whole=False):
        self.payload_bytes += len(data)
        self.fragments += 1
        if key:
            self.keyframes += 1
        if whole:
            self.finish()
            self.objects.append(bytes(data))
            self.object_bytes += len(data)
            self.times.append(ptime)
            return
        if offset == 0:
            self.finish()
            self.cur = [objnum, objsize, bytearray()]
            self.times.append(ptime)
        if self.cur is None or self.cur[0] != objnum or len(self.cur[2]) != offset or objsize != self.cur[1]:
            self.problems.append("media object %d: fragment at offset %d does not continue the object" % (objnum, offset))
            self.cur = None
            return
        self.cur[2] += data
        if len(self.cur[2]) == self.cur[1]:
            self.objects.append(bytes(self.cur[2]))
            self.object_bytes += len(self.cur[2])
            self.cur = None
        elif len(self.cur[2]) > self.cur[1]:
            self.problems.append("media object %d is longer than its size %d" % (objnum, self.cur[1]))
            self.cur = None


def parse_packet(data, pos, size, streams, st, problems, index):
    """One data packet at pos; size is the fixed packet size (the File Properties value).  Updates st (per-stream state) and returns
    a summary dict."""
    end = pos + size
    p = pos
    info = {"index": index}
    what = "packet %d" % index
    if end > len(data):
        problems.append("%s: runs past the end of the file" % what)
        return None
    b = data[p]
    if b & 0x80:
        if (b >> 5) & 3:
            problems.append("%s: error correction length type %d" % (what, (b >> 5) & 3))
            return None
        ec_len = b & 0x0F
        info["error_correction"] = bytes(data[p + 1:p + 1 + ec_len]).hex()
        p += 1 + ec_len
    ltf, pf = data[p], data[p + 1]
    p += 2
    multiple = ltf & 1
    seq_t, pad_t, plen_t = (ltf >> 1) & 3, (ltf >> 3) & 3, (ltf >> 5) & 3
    rd_t, off_t, mo_t, sn_t = pf & 3, (pf >> 2) & 3, (pf >> 4) & 3, (pf >> 6) & 3
    if sn_t != 1:
        problems.append("%s: stream number length type %d (1 expected)" % (what, sn_t))
    r = Reader(data, p, end, problems, what)

    def var(t):
        n = LEN_SIZES[t]
        return int.from_bytes(r.take(n), "little") if n else None

    plen = var(plen_t)
    var(seq_t)
    padlen = var(pad_t)
    send = r.u32()
    dur = r.u16()
    info.update({"multiple": bool(multiple), "send_ms": send, "duration_ms": dur, "length_types": [plen_t, seq_t, pad_t, rd_t, off_t, mo_t]})
    pend = end
    if plen is not None:
        if plen > size:
            problems.append("%s: packet length %d is larger than the packet size %d" % (what, plen, size))
        else:
            pend = pos + plen
    payloads = []

    def payload_header(first_in_packet):
        sn = r.u8() if sn_t else 0
        key = bool(sn & 0x80)
        sn &= 0x7F
        mo = var(mo_t) or 0
        off = var(off_t) or 0
        rdl = var(rd_t) or 0
        rd = r.take(rdl) if rdl != 1 else r.take(1)
        return sn, key, mo, off, rdl, rd

    def emit(sn, key, mo, off, rdl, rd, body):
        s = st.setdefault(sn, Stream())
        if sn not in streams:
            problems.append("%s: payload for undeclared stream %d" % (what, sn))
        if rdl == 1:
            # compressed payload: off is the presentation time, rd[0] the delta, body is a list of [len u8][data]
            delta = rd[0] if rd else 0
            q, i = 0, 0
            while q < len(body):
                n = body[q]
                if q + 1 + n > len(body):
                    problems.append("%s: sub-payload of %d bytes does not fit" % (what, n))
                    break
                s.add(mo + i, 0, n, body[q + 1:q + 1 + n], key, off + delta * i, whole=True)
                q += 1 + n
                i += 1
            payloads.append({"stream": sn, "compressed": True, "sub_payloads": i})
        else:
            objsize = u32(rd, 0) if len(rd) >= 8 else len(body)
            ptime = u32(rd, 4) if len(rd) >= 8 else 0
            if rdl not in (0,) and rdl < 8:
                problems.append("%s: replicated data length %d (0, 1 or at least 8 are valid)" % (what, rdl))
            s.add(mo, off, objsize, body, key, ptime)
            payloads.append({"stream": sn, "object": mo, "offset": off, "size": len(body)})

    if not multiple:
        sn, key, mo, off, rdl, rd = payload_header(True)
        body_end = pend - (padlen or 0)
        if padlen is not None and body_end < r.p:
            problems.append("%s: padding length %d leaves no room for the payload" % (what, padlen))
            body_end = r.p
        body = r.take(max(0, body_end - r.p))
        emit(sn, key, mo, off, rdl, rd, body)
        pad = pend - r.p if r.ok else 0
    else:
        pfl = r.u8()
        n = pfl & 0x3F
        pl_t = pfl >> 6
        if n == 0:
            problems.append("%s: multiple payloads flag with 0 payloads" % what)
        if pl_t == 0:
            problems.append("%s: payload length type 0" % what)
        for i in range(n):
            if not r.ok:
                break
            sn, key, mo, off, rdl, rd = payload_header(False)
            ln = int.from_bytes(r.take(LEN_SIZES[pl_t]), "little") if pl_t else 0
            if ln == 0:
                problems.append("%s: payload of length 0" % what)
            if r.p + ln > pend:
                problems.append("%s: payload of %d bytes does not fit in the packet" % (what, ln))
                break
            body = r.take(ln)
            emit(sn, key, mo, off, rdl, rd, body)
        pad = pend - r.p
    if padlen is not None and pad != padlen and not (padlen == 0 and multiple):
        problems.append("%s: padding length field %d, actual %d" % (what, padlen, pad))
    info["padding"] = pad + (end - pend)
    info["payloads"] = payloads
    return info


def analyze(path):
    with open(path, "rb") as f:
        data = f.read()
    problems = []
    a = {"file_size": len(data), "problems": problems, "streams": [], "tags": [], "pictures": [], "extended_streams": [], "padding": [],
         "unknown_header_objects": [], "objects": []}
    if len(data) < HEADER_SIZE or guid_text(data[:16]) != NAME_TO_GUID["Header"]:
        problems.append("not an ASF file (no Header Object GUID)")
        a["valid"] = False
        return a
    hsize = u64(data, 16)
    count = u32(data, 24)
    r1, r2 = data[28], data[29]
    a["header"] = {"size": hsize, "count": count, "reserved1": r1, "reserved2": r2}
    if r2 != 2:
        problems.append("Header Object: reserved2 is %d (2 expected)" % r2)
    if hsize < HEADER_SIZE or hsize > len(data):
        problems.append("Header Object size %d does not fit the file (%d bytes)" % (hsize, len(data)))
        hsize = min(max(hsize, HEADER_SIZE), len(data))
    kids = walk_objects(data, HEADER_SIZE, hsize, problems, "header")
    if len(kids) != count:
        problems.append("Header Object counts %d objects, %d found" % (count, len(kids)))
    a["header_children"] = [{"guid": guid_name(g), "offset": o, "size": s} for g, o, s in kids]
    parse_header_children(data, kids, problems, a)
    if "file_properties" not in a:
        problems.append("no File Properties Object")
    if not any(g == NAME_TO_GUID["HeaderExtension"] for g, o, s in kids):
        problems.append("no Header Extension Object")
    if not a["streams"]:
        problems.append("no Stream Properties Object")
    nums = [s["number"] for s in a["streams"]]
    if len(set(nums)) != len(nums):
        problems.append("duplicate stream numbers %s" % nums)

    # the top level after the header: the Data Object, other objects, the indexes
    p = hsize
    top = []
    while p < len(data):
        if len(data) - p < OBJECT_HEADER:
            problems.append("top level: %d stray bytes at %d" % (len(data) - p, p))
            break
        g = guid_text(data[p:p + 16])
        size = u64(data, p + 16)
        name = guid_name(g)
        broadcast = bool(a.get("file_properties", {}).get("broadcast"))
        if name == "Data" and (size == 0 or (broadcast and size == DATA_HEADER_SIZE and p + size < len(data))):
            # an unfinished recording: the size was never written (0, valid with the Broadcast flag) or still is that of the bare
            # header (50); the packets run to the end of the file
            problems.append("Data Object size %d%s: taken to extend to the end of the file" %
                            (size, " with the Broadcast flag" if broadcast else " without the Broadcast flag"))
            size = len(data) - p
        if size < OBJECT_HEADER or p + size > len(data):
            problems.append("top level: %s at %d has size %d (%d bytes left)" % (name, p, size, len(data) - p))
            size = len(data) - p if size >= OBJECT_HEADER else OBJECT_HEADER
        top.append({"guid": name, "offset": p, "size": size})
        p += size
    a["objects"] = [{"guid": "Header", "offset": 0, "size": hsize}] + top
    datas = [o for o in top if o["guid"] == "Data"]
    if len(datas) != 1:
        problems.append("%d Data Objects" % len(datas))
    names = [o["guid"] for o in top]
    if names and names[0] != "Data":
        problems.append("the Data Object does not follow the Header Object")
    idx_started = False
    for n in names:
        if n in ("SimpleIndex", "Index", "MediaObjectIndex", "TimecodeIndex"):
            idx_started = True
        elif idx_started:
            problems.append("object %s after an index object (index objects must be last)" % n)
    fp = a.get("file_properties")
    if fp:
        if not fp["broadcast"] and fp["file_size"] != len(data):
            problems.append("File Properties: file size %d, the file has %d bytes" % (fp["file_size"], len(data)))
        if fp["min_packet"] != fp["max_packet"]:
            problems.append("File Properties: minimum packet size %d differs from the maximum %d" % (fp["min_packet"], fp["max_packet"]))
        play = fp["play_duration_100ns"] / 1e7 - fp["preroll_ms"] / 1000.0
        a["duration_seconds"] = max(play, 0.0)
    if datas:
        d = datas[0]
        off, size = d["offset"], d["size"]
        dd = {"offset": off, "size": size, "header_size": DATA_HEADER_SIZE}
        if size < DATA_HEADER_SIZE:
            problems.append("Data Object of %d bytes (at least 50)" % size)
        else:
            dd["file_id"] = guid_text(data[off + 24:off + 40])
            dd["total_packets"] = u64(data, off + 40)
            dd["reserved"] = u16(data, off + 48)
            if dd["reserved"] != 0x0101:
                problems.append("Data Object: reserved field is 0x%04X (0x0101 expected)" % dd["reserved"])
            if fp and dd["file_id"] != fp["file_id"]:
                problems.append("Data Object file ID differs from the File Properties file ID")
            if fp and not fp["broadcast"] and dd["total_packets"] != fp["packets"]:
                problems.append("Data Object counts %d packets, File Properties %d" % (dd["total_packets"], fp["packets"]))
            a["digest_md5"] = md5(data[off + DATA_HEADER_SIZE:off + size])
            a["digest_bytes"] = size - DATA_HEADER_SIZE
            psize = fp["max_packet"] if fp else 0
            stream_numbers = {s["number"] for s in a["streams"]}
            st = {}
            packets = []
            if psize:
                body = size - DATA_HEADER_SIZE
                dd["packets_found"] = body // psize
                if body % psize:
                    problems.append("Data Object: %d bytes after the last whole packet of %d bytes" % (body % psize, psize))
                for i in range(body // psize):
                    pk = parse_packet(data, off + DATA_HEADER_SIZE + i * psize, psize, stream_numbers, st, problems, i)
                    if pk:
                        packets.append(pk)
            else:
                problems.append("packet size 0: the packets are not walked")
            for s in st.values():
                s.finish()
            dd["padding_bytes"] = sum(pk["padding"] for pk in packets)
            dd["multiple_payload_packets"] = sum(1 for pk in packets if pk["multiple"])
            dd["length_type_combinations"] = sorted({tuple(pk["length_types"]) for pk in packets})
            if packets:
                dd["send_ms_first"] = packets[0]["send_ms"]
                dd["send_ms_last"] = packets[-1]["send_ms"]
            a["data"] = dd
            a["stream_data"] = {}
            for sn, s in sorted(st.items()):
                s.finish()
                problems.extend("stream %d: %s" % (sn, x) for x in s.problems)
                a["stream_data"][str(sn)] = {"payload_bytes": s.payload_bytes, "fragments": s.fragments, "media_objects": len(s.objects),
                                             "media_bytes": s.object_bytes, "keyframes": s.keyframes,
                                             "media_md5": md5(b"".join(s.objects)),
                                             "first_ms": s.times[0] if s.times else None, "last_ms": s.times[-1] if s.times else None}
    # the indexes
    a["indexes"] = []
    for o in top:
        if o["guid"] == "SimpleIndex":
            r = Reader(data, o["offset"] + OBJECT_HEADER, o["offset"] + o["size"], problems, "SimpleIndex")
            r.guid()
            interval = r.u64()
            maxp = r.u32()
            n = r.u32()
            if o["size"] < 56:
                problems.append("SimpleIndex of %d bytes (at least 56)" % o["size"])
            if o["size"] != 56 + 6 * n:
                problems.append("SimpleIndex: %d entries do not match the size %d" % (n, o["size"]))
            a["indexes"].append({"type": "SimpleIndex", "interval_100ns": interval, "entries": n, "max_packet_count": maxp})
        elif o["guid"] in ("Index", "MediaObjectIndex", "TimecodeIndex"):
            a["indexes"].append({"type": o["guid"], "size": o["size"]})
    a["valid"] = not problems
    return a


# ---------------------------------------------------------------------------------------------------------------------------------------
# Comparison with the tools
# ---------------------------------------------------------------------------------------------------------------------------------------

def tool_available(name):
    from shutil import which
    return which(name) is not None


def run_ffprobe(path):
    p = subprocess.run(["ffprobe", "-v", "error", "-show_format", "-show_streams", "-of", "json", path], capture_output=True, timeout=60)
    if p.returncode != 0:
        return None
    return json.loads(p.stdout.decode("utf-8", "replace"))


def ffmpeg_copy_md5(path, index):
    p = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:%d" % index, "-c", "copy", "-f", "md5", "-"], capture_output=True,
                       timeout=120)
    if p.returncode != 0:
        return None
    line = p.stdout.decode().strip()
    return line[4:] if line.startswith("MD5=") else None


FFPROBE_TAG = {"Title": "title", "Author": "artist", "Copyright": "copyright", "Description": "comment", "Rating": "rating",
               "WM/AlbumTitle": "album", "WM/Genre": "genre", "WM/Year": "date", "WM/Composer": "composer", "WM/AlbumArtist": "album_artist",
               "WM/Publisher": "publisher", "WM/Track": "track", "WM/TrackNumber": "track"}


def compare_ffprobe(path, ref, notes, problems):
    j = run_ffprobe(path)
    if j is None:
        problems.append("ffprobe could not read the file")
        return
    # ffprobe shows a WM/Picture as an extra video stream (disposition attached_pic); the reference lists it as a picture
    all_streams = j.get("streams", [])
    pairs = [(i, fs) for i, fs in enumerate(all_streams) if not fs.get("disposition", {}).get("attached_pic")]
    ref_streams = ref["streams"]
    if len(pairs) != len(ref_streams):
        problems.append("ffprobe: %d streams, reference %d" % (len(pairs), len(ref_streams)))
    if len(all_streams) - len(pairs) != len(ref["pictures"]) and not any(rs["type"] == "video" for rs in ref_streams):
        notes.append("ffprobe shows %d attached pictures, the reference %d WM/Picture attributes" % (len(all_streams) - len(pairs),
                                                                                                      len(ref["pictures"])))
    fp_tags = {k.lower(): v for k, v in j.get("format", {}).get("tags", {}).items()}
    for rs, (i, fs) in zip(ref_streams, pairs):
        if rs["type"] == "audio":
            if fs.get("codec_type") != "audio":
                problems.append("ffprobe: stream %d is %s, reference audio" % (rs["number"], fs.get("codec_type")))
                continue
            if int(fs.get("sample_rate", 0)) != rs.get("rate"):
                problems.append("ffprobe: stream %d rate %s, reference %s" % (rs["number"], fs.get("sample_rate"), rs.get("rate")))
            if int(fs.get("channels", 0)) != rs.get("channels"):
                problems.append("ffprobe: stream %d channels %s, reference %s" % (rs["number"], fs.get("channels"), rs.get("channels")))
            if int(fs.get("codec_tag", "0"), 16) != rs.get("codec_tag"):
                problems.append("ffprobe: stream %d codec tag %s, reference 0x%04X" % (rs["number"], fs.get("codec_tag"), rs.get("codec_tag", 0)))
    # the play duration is that of the longest stream; ffprobe's format duration also counts a picture stream's late timestamp, so the
    # audio stream's duration is the yardstick when there is one
    dur = j.get("format", {}).get("duration")
    for i, fs in pairs:
        if fs.get("codec_type") == "audio" and fs.get("duration") is not None:
            dur = fs["duration"]
            break
    if dur is not None and "duration_seconds" in ref and abs(float(dur) - ref["duration_seconds"]) > 0.05:
        # FFmpeg estimates the duration itself when the file does not agree with its header (a stale File Size): only a note then
        (notes if ref["problems"] else problems).append("ffprobe: duration %s, reference %.3f" % (dur, ref["duration_seconds"]))
    # ffprobe's format tags are the string tags of the Content Description and the Extended Content Description Objects (lower-cased)
    for t in ref["tags"]:
        if t["kind"] in ("content", "extended") and t["type"] == "string" and t["value"] != "":
            key = FFPROBE_TAG.get(t["key"], t["key"].lower())
            got = fp_tags.get(key)
            if got is None:
                notes.append("ffprobe has no tag '%s' for %s" % (key, t["key"]))
            elif got != t["value"] and not (t["key"] == "WM/TrackNumber" and got.isdigit()):
                problems.append("ffprobe: tag %s is %r, reference %r" % (key, got, t["value"]))
    for rs, (i, fs) in zip(ref_streams, pairs):
        sd = ref.get("stream_data", {}).get(str(rs["number"]))
        if sd and rs["type"] == "audio":
            got = ffmpeg_copy_md5(path, i)
            if got is None:
                notes.append("ffmpeg could not copy stream %d" % i)
            elif got != sd["media_md5"]:
                notes.append("ffmpeg packets of stream %d differ from the reassembled media objects (FFmpeg splits or joins them)" % i)


def compare_mutagen(path, ref, notes, problems):
    import mutagen.asf as masf
    try:
        f = masf.ASF(path)
    except Exception as e:   # noqa: BLE001 - any parse failure is a finding
        problems.append("mutagen could not read the file: %s" % e)
        return
    # mutagen merges the four attribute objects into one name -> values mapping (all kinds, in file order per name)
    mine = {}
    for t in ref["tags"]:
        if t["kind"] == "content" and t["value"] == "":
            continue
        v = t["value"]
        if t["type"] == "bytes":
            v = "md5:" + v["md5"]
        elif t["type"] == "guid":
            continue
        mine.setdefault(t["key"], []).append(str(v))
    theirs = {}
    for k, vs in (f.tags or {}).items():
        for v in vs:
            val = getattr(v, "value", v)
            if type(v).__name__ == "ASFGUIDAttribute":
                continue
            if isinstance(val, bytes):
                if k == "WM/Picture":
                    continue
                val = "md5:" + __import__("hashlib").md5(val).hexdigest()
            elif isinstance(val, bool):
                val = bool(val)
            theirs.setdefault(k, []).append(str(val))
    for k, vs in mine.items():
        got = theirs.get(k)
        if got is None:
            problems.append("mutagen has no tag %s" % k)
        elif sorted(got) != sorted(vs):
            problems.append("mutagen: tag %s is %r, reference %r" % (k, got, vs))
    for k in theirs:
        if k not in mine:
            notes.append("mutagen has tag %s that the reference does not list" % k)


def compare_manifest(ref, manifest, problems):
    for k, want in manifest.items():
        if k == "expect_problems":
            continue
        derived = {"packets": lambda: ref.get("data", {}).get("packets_found"),
                   "media_objects": lambda: next(iter(ref.get("stream_data", {}).values()), {}).get("media_objects"),
                   "pictures": lambda: len(ref["pictures"]),
                   "stream_count": lambda: len(ref["streams"])}
        if k in derived:
            if derived[k]() != want:
                problems.append("manifest: %s is %r, expected %r" % (k, derived[k](), want))
            continue
        if k == "tags":
            have = {(t["kind"], t["key"], json.dumps(t["value"], sort_keys=True)) for t in ref["tags"]}
            for t in want:
                key = (t["kind"], t["key"], json.dumps(t["value"], sort_keys=True))
                if key not in have:
                    problems.append("manifest: tag %s missing or different" % (key,))
        elif ref.get(k) != want:
            problems.append("manifest: %s is %r, expected %r" % (k, ref.get(k), want))


def selftest(target):
    files = []
    if os.path.isdir(target):
        for n in sorted(os.listdir(target)):
            if n.lower().endswith((".wma", ".wmv", ".asf")):
                files.append(os.path.join(target, n))
    else:
        files.append(target)
    have_probe, have_mpeg, have_mutagen = tool_available("ffprobe"), tool_available("ffmpeg"), True
    try:
        import mutagen.asf  # noqa: F401
    except ImportError:
        have_mutagen = False
    if not have_probe:
        print("SKIP ffprobe/ffmpeg not on the PATH")
    if not have_mutagen:
        print("SKIP mutagen not installed")
    bad = 0
    for path in files:
        ref = analyze(path)
        problems, notes = [], []
        mf = os.path.splitext(path)[0] + ".json"
        manifest = None
        if os.path.exists(mf):
            with open(mf, encoding="utf-8") as f:
                manifest = json.load(f)
            compare_manifest(ref, manifest, problems)
        if manifest is None or not manifest.get("expect_problems"):
            problems.extend("reference: " + x for x in ref["problems"])
        if have_probe:
            compare_ffprobe(path, ref, notes, problems)
        if have_mutagen:
            compare_mutagen(path, ref, notes, problems)
        status = "PASS" if not problems else "FAIL"
        bad += bool(problems)
        print("%s %s (%d bytes, %d tags, %d pictures, %d streams)" % (status, os.path.basename(path), ref["file_size"], len(ref["tags"]),
                                                                       len(ref["pictures"]), len(ref["streams"])))
        for x in problems:
            print("    - " + x)
        for x in notes:
            print("    . " + x)
    print("%d files, %d failed" % (len(files), bad))
    return 1 if bad else 0


def main(argv):
    if len(argv) == 3 and argv[1] == "--analyze":
        print(json.dumps(analyze(argv[2]), indent=1, ensure_ascii=False))
        return 0
    if len(argv) == 3 and argv[1] == "--selftest":
        return selftest(argv[2])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
