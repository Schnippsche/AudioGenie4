# SPDX-License-Identifier: LGPL-2.1-or-later
"""References for the RIFF/WAVE, RIFX, RF64, BW64 and AIFF/AIFF-C readers (plan M2.6a).

Written from the published documents (IBM/Microsoft RIFF 1991 and 1994, EBU Tech 3306, ITU-R BS.2088, Apple AIFF 1.3 and AIFF-C 1991), sharing
no code with the C++ library or the C++ test builder.

--selftest <dir>
    Proves the synthetic file builder of the tests (tests/support/riff_builder.hpp): <dir> holds the files and manifest.json written by
    `ag4_tests "[.riff-builder-export]"` (environment variable AG4_EXPORT_DIR).  Every file is read with ffprobe, and the sample rate, the number
    of channels, the bits per sample, the duration in samples and the text tags must be what the builder meant; analyze() (this file) must
    agree with the manifest as well, also for the files no external reader reads.  A difference is a builder bug (lesson L10).

--selftest-write <ag4.dll> [--keep <dir>]
    (--keep copies every file of the run, the sources and the saved files, into <dir> for a byte comparison of two builds)
    Saves copies of WAV files built here (RIFF, RIFX, RF64, BW64, an id3 chunk made by mutagen) through the C API of the DLL (Title, Artist,
    Comment, Track, Year/Date; in place and rebuild) and checks each result: the INFO list against info_list(), the form sizes, ffprobe
    (stream and tags), mutagen (the id3 chunk) and the data payload.  Then the saves of the decisions F1 to F3, G2, G3 and of I3 (wav_decision_scenarios): what the
    file reads through the C API, the warnings, mutagen (the front tag, the id3 chunk, the APE tag), the form sizes, the data payload and ffprobe's stream.

    Then the AIFF and AIFF-C saves (selftest_write_aiff): files built here from AIFF 1.3, AIFF-C 1991 and EA IFF 85, saved through the C API (text
    chunks, COMT, the filler and JUNK as room, the ID3 chunk, SecondaryTags, a tag in front and an ID3v1 tag behind), each checked against
    apply_aiff_text_edits (the rules A1 to A13, C1 to C5 and E1 to E4, written here; F1 to F3 and I3 as scenarios), the form-size definition (size field = length - 8, the chunks end exactly
    there), SSND and every chunk the writer does not own byte for byte, ffprobe (stream, text), mutagen (the ID3 chunk) and the infos and warnings.

    Since Task 10a also files with an ID3v2 tag in front of the form and an ID3v1 tag behind it (K1): the front tag is decoded here from the
    ID3v2.3 layout and by mutagen, the ID3v1 tag from the 128-byte layout of id3.org, the form (cut out of the file) by form_sizes(), ffprobe
    and the INFO checks; the form behind the tag keeps its size fields when it is copied.

--analyze <file>
    Prints analyze(file) as JSON.

--ext80 <hex>
    Prints the exact sample rate of an 80-bit extended number given as 20 hex digits.
"""
import json
import os
import struct
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from fractions import Fraction

# ---- the 80-bit IEEE 754 extended number of AIFF (sign 1 bit, exponent 15 bits biased by 16383, 64-bit mantissa with an explicit integer bit)


def ext80_to_rate(raw):
    """The exact value of 10 bytes of IEEE 754 extended precision, big endian, as a Fraction."""
    assert len(raw) == 10
    sign_exponent = (raw[0] << 8) | raw[1]
    mantissa = int.from_bytes(raw[2:], "big")
    exponent = sign_exponent & 0x7FFF
    if exponent == 0 and mantissa == 0:
        return Fraction(0)
    value = Fraction(mantissa) * Fraction(2) ** (exponent - 16383 - 63)
    return -value if sign_exponent & 0x8000 else value


# ---- the chunk walker: ID, size, payload, pad byte behind an odd payload

RIFF_FORMS = {b"RIFF": "RIFF", b"RIFX": "RIFX", b"RF64": "RF64", b"BW64": "BW64"}
PCM_LIKE_TAGS = {1, 3, 6, 7}   # PCM, IEEE float, A-law, mu-law: the duration is bytes / nBlockAlign (plan Decision 7)

# the INFO subchunks and the AIFF text chunks as ffprobe names them (FFmpeg riff.c ff_riff_info_conv, aiff aiff_data_tags)
INFO_TAGS = {"INAM": "title", "IART": "artist", "IPRD": "album", "ICRD": "date", "IGNR": "genre", "ICMT": "comment", "ICOP": "copyright",
             "ISFT": "encoder"}
AIFF_TAGS = {"NAME": "title", "AUTH": "author", "(c) ": "copyright", "ANNO": "comment"}


def walk(data, start, end, big_endian):
    """[(id, header_offset, payload_offset, size)] of the chunks in data[start:end]; the walk stops at a chunk that does not fit."""
    chunks = []
    pos = start
    fmt = ">I" if big_endian else "<I"
    while pos + 8 <= end:
        cid = data[pos:pos + 4].decode("latin-1")
        size = struct.unpack(fmt, data[pos + 4:pos + 8])[0]
        chunks.append((cid, pos, pos + 8, size))
        pos += 8 + size + (size & 1)
    return chunks


def zstr(raw):
    return raw.split(b"\0", 1)[0].decode("latin-1")


def analyze(path):
    """form, chunks, rate, channels, bits, sample frames, audio ranges (offset, length) and the tags (ffprobe names) of a file."""
    with open(path, "rb") as f:
        return analyze_data(f.read())


def analyze_data(data):
    """analyze() of the bytes of a file (the comparison tools hand in the bytes behind a leading ID3v2 tag)."""
    out = {"form": None, "chunks": [], "rate": None, "channels": None, "bits": None, "frames": None, "audio_ranges": [], "tags": {}}
    head = data[0:4]
    if head in RIFF_FORMS:
        return analyze_riff(data, head, out)
    if head == b"FORM":
        return analyze_aiff(data, out)
    return out


def analyze_riff(data, head, out):
    big = head == b"RIFX"
    u32, u16, u64 = (">I", ">H", ">Q") if big else ("<I", "<H", "<Q")
    out["form"] = RIFF_FORMS[head]
    form_size = struct.unpack(u32, data[4:8])[0]
    assert data[8:12] == b"WAVE"
    ds64 = None
    end = len(data)
    if form_size != 0xFFFFFFFF:
        end = min(end, 8 + form_size)
    chunks = walk(data, 12, end, big)
    if head in (b"RF64", b"BW64"):
        # ds64 is the first chunk: riffSize, dataSize, sampleCount (dummy in BW64), tableLength, table
        assert chunks and chunks[0][0] == "ds64"
        o = chunks[0][2]
        ds64 = {"riff": struct.unpack(u64, data[o:o + 8])[0], "data": struct.unpack(u64, data[o + 8:o + 16])[0],
                "samples": struct.unpack(u64, data[o + 16:o + 24])[0]}
        if form_size == 0xFFFFFFFF:
            end = min(len(data), 8 + ds64["riff"])
    out["chunks"] = [c[0] for c in chunks]
    fmt = None
    fact = None
    audio = []          # (offset, length) of every data chunk
    silence = 0
    for cid, header, payload, size in chunks:
        if cid == "data":
            if size == 0xFFFFFFFF and ds64:
                size = ds64["data"]
            audio.append((payload, size))
        elif cid == "fmt " and fmt is None:
            tag, channels, rate, avg, align, bits = struct.unpack("<HHIIHH" if not big else ">HHIIHH", data[payload:payload + 16])
            fmt = {"tag": tag, "channels": channels, "rate": rate, "align": align, "bits": bits}
            if tag == 0xFFFE:   # WAVEFORMATEXTENSIBLE: cbSize 22, valid bits, channel mask, the sub-format GUID (its first 2 bytes are the tag)
                sub = struct.unpack("<H", data[payload + 24:payload + 26])[0]
                fmt["subtag"] = sub
                fmt["valid_bits"] = struct.unpack("<H", data[payload + 18:payload + 20])[0]
        elif cid == "fact" and fact is None:
            fact = struct.unpack(u32, data[payload:payload + 4])[0]
            if fact == 0xFFFFFFFF and ds64:
                fact = ds64["samples"]
        elif cid == "bext":
            # EBU Tech 3285: Description 256, Originator 32, OriginatorReference 32, OriginationDate 10, OriginationTime 8, TimeReference 2 x DWORD,
            # Version, UMID 64, loudness 5 x WORD, reserved 180 (= 602 bytes), CodingHistory (the rest); names as ffprobe prints them
            b = data[payload:payload + size]
            low, high = struct.unpack("<II", b[338:346])
            out["tags"].update({"comment": zstr(b[0:256]), "encoded_by": zstr(b[256:288]), "originator_reference": zstr(b[288:320]),
                                "time_reference": str(low | (high << 32)), "coding_history": b[602:].decode("latin-1")})
        elif cid == "LIST" and data[payload:payload + 4] == b"INFO":
            for sid, _, spayload, ssize in walk(data, payload + 4, payload + size, big):
                if sid in INFO_TAGS:
                    out["tags"][INFO_TAGS[sid]] = zstr(data[spayload:spayload + ssize])
        elif cid == "LIST" and data[payload:payload + 4] == b"wavl":
            for sid, _, spayload, ssize in walk(data, payload + 4, payload + size, big):
                if sid == "data":
                    audio.append((spayload, ssize))
                elif sid == "slnt":
                    silence += struct.unpack(u32, data[spayload:spayload + 4])[0]
    out["audio_ranges"] = audio
    if fmt:
        out["rate"], out["channels"], out["bits"] = fmt["rate"], fmt["channels"], fmt["bits"]
        tag = fmt.get("subtag", fmt["tag"])
        if tag in PCM_LIKE_TAGS and fmt["align"]:
            out["frames"] = sum(n for _, n in audio) // fmt["align"] + silence
        else:
            out["frames"] = fact
    return out


def analyze_aiff(data, out):
    form_size = struct.unpack(">I", data[4:8])[0]
    kind = data[8:12]
    out["form"] = "AIFC" if kind == b"AIFC" else "AIFF"
    chunks = walk(data, 12, min(len(data), 8 + form_size), True)
    out["chunks"] = [c[0] for c in chunks]
    for cid, _, payload, size in chunks:
        if cid == "COMM":
            channels, frames, bits = struct.unpack(">HIH", data[payload:payload + 8])
            rate = ext80_to_rate(data[payload + 8:payload + 18])
            out["channels"], out["frames"], out["bits"] = channels, frames, bits
            out["rate"] = int(rate) if rate.denominator == 1 else rate
        elif cid == "SSND":
            offset = struct.unpack(">I", data[payload:payload + 4])[0]
            out["audio_ranges"].append((payload + 8 + offset, size - 8 - offset))   # from `offset` on, to the end of the chunk
        elif cid in AIFF_TAGS and AIFF_TAGS[cid] not in out["tags"]:
            out["tags"][AIFF_TAGS[cid]] = zstr(data[payload:payload + size])   # the text ends at the first NUL (A2)
    return out


# ---- the INFO list and the form sizes (written from RIFF 1.0 and EBU Tech 3306, for the write path of M4)


def chunk_bytes(cid, payload, big_endian=False):
    """One chunk: ID, 32-bit size of the payload, the payload, a pad byte behind an odd size (RIFF 1.0)."""
    if isinstance(cid, str):
        cid = cid.encode("ascii")
    return cid + struct.pack(">I" if big_endian else "<I", len(payload)) + payload + (b"\0" if len(payload) & 1 else b"")


def info_list(fields, big_endian=False):
    """The LIST chunk of type INFO for [(id, value bytes)]: every subchunk is the ID, the size and a ZSTR (the value and one NUL), with a pad byte
    behind an odd size.  The size of the LIST chunk counts the type 'INFO' and the subchunks; the sizes are big endian in a RIFX file."""
    body = b"INFO" + b"".join(chunk_bytes(i, v + b"\0", big_endian) for i, v in fields)
    return chunk_bytes(b"LIST", body, big_endian)


def form_sizes(data):
    """The sizes of the form: the declared size of the RIFF/RIFX/RF64/BW64 header, the riffSize of ds64 (None without), the real length of the data,
    the chunks (ID, offset, size) and whether they lie inside the form, the last one ends exactly at its end and the declared sizes say the length."""
    big = data[0:4] == b"RIFX"
    u32, u64 = (">I", ">Q") if big else ("<I", "<Q")
    declared = struct.unpack(u32, data[4:8])[0]
    ds64_riff = None
    if data[0:4] in (b"RF64", b"BW64") and data[12:16] == b"ds64":
        ds64_riff = struct.unpack(u64, data[20:28])[0]
    if declared == 0xFFFFFFFF:
        form_end = 8 + ds64_riff if ds64_riff is not None else len(data)
    else:
        form_end = 8 + declared
    chunks = []
    pos = 12
    inside = form_end <= len(data)
    while inside and pos + 8 <= form_end:
        size = struct.unpack(u32, data[pos + 4:pos + 8])[0]
        end = pos + 8 + size + (size & 1)
        if end > form_end:
            inside = False
            break
        chunks.append((data[pos:pos + 4].decode("latin-1"), pos, size))
        pos = end
    ends_at_form_end = inside and pos == form_end
    right = ends_at_form_end and form_end == len(data)
    if ds64_riff is not None:
        right = right and ds64_riff == len(data) - 8
    return {"declared": declared, "ds64_riff": ds64_riff, "length": len(data), "inside": inside, "ends_at_form_end": ends_at_form_end,
            "right": right, "chunks": chunks}


# ---- the self test against ffprobe

def ffprobe(path):
    result = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", path], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        return None, result.stderr.strip()
    return json.loads(result.stdout), ""


def samples_of(stream, fmt, rate):
    """The duration in samples: duration_ts when the time base is 1/rate, else duration x rate, else the format duration."""
    if "duration_ts" in stream and stream.get("time_base"):
        num, den = (int(x) for x in stream["time_base"].split("/"))
        return round(Fraction(stream["duration_ts"] * num, den) * rate)
    seconds = stream.get("duration") or fmt.get("duration")
    return round(Fraction(seconds) * rate) if seconds else None


def selftest(directory):
    with open(os.path.join(directory, "manifest.json"), encoding="utf-8") as f:
        manifest = json.load(f)["files"]
    rows = []
    failures = 0
    for m in manifest:
        path = os.path.join(directory, m["name"])
        problems = []
        # the Python reference against the manifest (every file)
        a = analyze(path)
        for key, want in (("form", m["form"]), ("rate", m["rate"]), ("channels", m["channels"]), ("frames", m["frames"]), ("chunks", m["chunks"])):
            if a[key] != want:
                problems.append("analyze %s %r != %r" % (key, a[key], want))
        if m["bits"] and a["bits"] != m["bits"]:
            problems.append("analyze bits %r != %r" % (a["bits"], m["bits"]))
        if m["audio_bytes"] and a["form"] and sum(n for _, n in a["audio_ranges"]) != m["audio_bytes"]:
            problems.append("analyze audio bytes %d != %d" % (sum(n for _, n in a["audio_ranges"]), m["audio_bytes"]))
        for key, want in m["tags"].items():
            if a["tags"].get(key) != want:
                problems.append("analyze tag %s %r != %r" % (key, a["tags"].get(key), want))
        # ffprobe
        reader = "ffprobe" if m["external_reader"] else "python only"
        if m["external_reader"]:
            probe, error = ffprobe(path)
            if probe is None:
                problems.append("ffprobe cannot read it: " + error.splitlines()[-1] if error else "ffprobe failed")
            else:
                stream = probe["streams"][0]
                fmt = probe["format"]
                rate = int(stream["sample_rate"])
                if rate != m["rate"]:
                    problems.append("ffprobe rate %d != %d" % (rate, m["rate"]))
                if int(stream["channels"]) != m["channels"]:
                    problems.append("ffprobe channels %s != %d" % (stream["channels"], m["channels"]))
                if m["bits"]:
                    bits = int(stream.get("bits_per_sample") or 0) or int(stream.get("bits_per_raw_sample") or 0)
                    if bits != m["bits"]:
                        problems.append("ffprobe bits %d != %d" % (bits, m["bits"]))
                got = samples_of(stream, fmt, rate)
                if got != m["frames"]:
                    problems.append("ffprobe samples %s != %d" % (got, m["frames"]))
                tags = {k.lower(): v for k, v in list(fmt.get("tags", {}).items()) + list(stream.get("tags", {}).items())}
                for key, want in m["tags"].items():
                    if tags.get(key) != want:
                        problems.append("ffprobe tag %s %r != %r" % (key, tags.get(key), want))
        failures += 1 if problems else 0
        rows.append((m["name"], m["form"], reader, "FAIL" if problems else "PASS", problems))
    print("%-4s %-34s %-5s %-12s %s" % ("", "file", "form", "reader", "note"))
    for name, form, reader, result, problems in rows:
        print("%-4s %-34s %-5s %-12s %s" % (result, name, form, reader, "; ".join(problems)))
    print("%s" % ("all %d files agree" % len(rows) if failures == 0 else "%d of %d files differ" % (failures, len(rows))))
    return 0 if failures == 0 else 1


# ---- --selftest-write: WAV files saved through the C API against the reference, ffprobe and mutagen

INFO_ID_OF_FIELD = {1: "INAM", 2: "IART", 3: "IPRD", 6: "IGNR", 7: "ICRD", 8: "ICRD", 9: "IPRT", 10: "IPRT", 13: "ICMT", 15: "ICOP", 16: "ISFT"}
FIELD_TITLE, FIELD_ARTIST, FIELD_YEAR, FIELD_DATE, FIELD_TRACK, FIELD_COMMENT = 1, 2, 7, 8, 9, 13
OPT_WRITE, OPT_SECONDARY, OPT_PADDING_RIFF = 400, 401, 416
WRITE_REBUILD, WRITE_IN_PLACE_ONLY = 2, 3
SECONDARY_LEAVE, SECONDARY_REMOVE = 2, 3
OPT_ID3V2_ENCODING, ID3V2_LATIN1 = 403, 1
FIELD_COMPOSER, FIELD_TRACK_TOTAL, FIELD_DISC, FIELD_DISC_TOTAL = 5, 10, 11, 12
FRAMES = 800


def pcm_data(big):
    """1600 bytes of a deterministic ramp: 800 frames of 16-bit mono."""
    return b"".join(struct.pack(">h" if big else "<h", (i * 37) % 2000 - 1000) for i in range(FRAMES))


def build_wav(form, info=None, junk=None):
    """A mono 16-bit 8000 Hz file of the form RIFF, RIFX, RF64, BW64 (RF64R = RF64 with the real size in its 32-bit field):
    [ds64] fmt [LIST INFO] [JUNK of the payload size junk] data."""
    big = form == "RIFX"
    real_size_in_rf64 = form == "RF64R"
    form = "RF64" if real_size_in_rf64 else form
    e = ">" if big else "<"
    body = []
    if form in ("RF64", "BW64"):
        body.append(b"ds64" + struct.pack("<I", 28) + bytes(28))   # riffSize patched below
    body.append(chunk_bytes(b"fmt ", struct.pack(e + "HHIIHH", 1, 1, 8000, 16000, 2, 16), big))
    if info is not None:
        body.append(info_list(info, big))
    if junk is not None:
        body.append(chunk_bytes(b"JUNK", bytes(junk), big))
    body.append(chunk_bytes(b"data", pcm_data(big), big))
    content = b"WAVE" + b"".join(body)
    size = len(content)
    if form in ("RF64", "BW64"):
        placeholder = b"ds64" + struct.pack("<I", 28) + bytes(28)
        ds64 = b"ds64" + struct.pack("<I", 28) + struct.pack("<QQQI", size, 2 * FRAMES, FRAMES if form == "RF64" else 0, 0)
        content = content.replace(placeholder, ds64, 1)
        return form.encode() + struct.pack("<I", size if real_size_in_rf64 else 0xFFFFFFFF) + content
    return form.encode() + struct.pack(">I" if big else "<I", size) + content


def synchsafe(n):
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def id3v2_front(total, title, artist):
    """An ID3v2.3 tag of `total` bytes by the layout of id3.org: the 10-byte header, TIT2 and TPE1 (Latin-1 text frames), zero padding."""
    frames = b"".join(i.encode() + struct.pack(">I", 1 + len(t)) + b"\0\0" + b"\0" + t for i, t in (("TIT2", title), ("TPE1", artist)))
    return b"ID3" + bytes([3, 0, 0]) + synchsafe(total - 10) + frames + bytes(total - 10 - len(frames))


def parse_id3v2_3(tag):
    """{frame ID: text} of the text and comment frames of an ID3v2.3 tag (Latin-1 or UTF-16 with a BOM; COMM: the text after the language and the
    empty description), and the number of zero bytes of padding behind the last frame."""
    out = {}
    pos, end = 10, len(tag)
    while pos + 10 <= end and tag[pos] != 0:
        fid = tag[pos:pos + 4].decode("latin-1")
        n = struct.unpack(">I", tag[pos + 4:pos + 8])[0]
        body = tag[pos + 10:pos + 10 + n]
        enc = body[0]
        text = body[4:] if fid == "COMM" else body[1:]
        if fid == "COMM":   # encoding, language (3), description (terminated), text
            term = b"\0\0" if enc == 1 else b"\0"
            k = body.find(term, 4)
            text = body[k + len(term):]
        if enc == 0:
            value = text.decode("latin-1")
        elif enc == 1:
            value = text.decode("utf-16")
        else:
            value = text.decode("utf-8")
        out[fid] = value.rstrip("\0")
        pos += 10 + n
    return out, end - pos


def id3v1_tag(title, artist):
    """An ID3v1.1 tag: TAG, title 30, artist 30, album 30, year 4, comment 28, 0, track, genre."""
    def field(v, n):
        return v + bytes(n - len(v))
    return b"TAG" + field(title, 30) + field(artist, 30) + field(b"Old Album", 30) + b"1999" + field(b"Old comment", 28) + b"\0" + bytes([3, 17])


def decode_id3v1(tag):
    """The fields of a 128-byte ID3v1 tag by the layout of id3.org (text up to the first NUL, trailing blanks cut); None if it is no tag."""
    if len(tag) != 128 or tag[0:3] != b"TAG":
        return None
    def text(a, b):
        raw = tag[a:b].split(b"\0")[0]
        return raw.decode("latin-1").rstrip(" ")
    return {"title": text(3, 33), "artist": text(33, 63), "album": text(63, 93), "year": text(93, 97), "comment": text(97, 125), "track": tag[126], "genre": tag[127]}


def form_start(data):
    """Where the RIFF form starts: behind the ID3v2 tag at the start of the file (its synchsafe size), else 0."""
    if data[0:3] != b"ID3":
        return 0
    return 10 + ((data[6] << 21) | (data[7] << 14) | (data[8] << 7) | data[9])


def split_file(data, front, v1):
    """(the tag in front, the form, the bytes behind the form) of a RIFF file: the form ends where its declared size says."""
    start = form_start(data) if front else 0
    end = start + 8 + struct.unpack("<I", data[start + 4:start + 8])[0] if v1 else len(data)
    return data[:start], data[start:end], data[end:]


OLD = [("INAM", b"Old Title"), ("IART", b"Old Artist")]
OLD2 = [("INAM", b"Old Title"), ("IART", b"Old Artist"), ("ICRD", b"2001-05-06"), ("ICMT", b"Old comment")]
LONG = "L" * 600

# name, source, config, edits [(field, value or None)], expectation: status "refused" or strategy (1 in place, 2 rebuild, 0 none, None open), ids (the
# chunk IDs of the form), junk (the payload of the JUNK behind a new INFO list), id3 (the frames mutagen must read), info_unchanged
SCENARIOS = [
    ("riff-short", "riff_info", {}, [(FIELD_TITLE, "New"), (FIELD_ARTIST, "Art")], dict(strategy=1)),
    ("riff-long", "riff_info", {}, [(FIELD_COMMENT, LONG)], dict(strategy=2)),
    ("riff-remove", "riff_info", {}, [(FIELD_ARTIST, None)], dict(strategy=1)),
    ("riff-rebuild", "riff_info", {OPT_WRITE: WRITE_REBUILD}, [(FIELD_TITLE, "Rebuilt")], dict(strategy=2)),
    ("riff-only-ok", "riff_info", {OPT_WRITE: WRITE_IN_PLACE_ONLY}, [(FIELD_TITLE, "Short")], dict(strategy=1)),
    ("riff-only-refused", "riff_info", {OPT_WRITE: WRITE_IN_PLACE_ONLY}, [(FIELD_COMMENT, LONG)], dict(status="refused")),
    ("riff-year", "riff_info2", {}, [(FIELD_YEAR, "1999")], dict(strategy=1)),
    ("riff-date", "riff_info2", {}, [(FIELD_DATE, "2020-02-03"), (FIELD_YEAR, "1999")], dict(strategy=1)),
    ("riff-track", "riff_info", {}, [(FIELD_TRACK, "5/12")], dict(strategy=1)),
    ("riff-disc", "riff_info", {}, [(FIELD_DISC, "5")],
     dict(strategy=2, id3={"TPOS": "5", "TIT2": "Old Title", "TPE1": "Old Artist"}, ids=["fmt ", "LIST", "JUNK", "id3 ", "data"], info_unchanged=True)),
    ("riff-nonlatin", "riff_info", {}, [(FIELD_TITLE, "Ωmega")], dict(strategy=1)),   # no CSET: UTF-8
    ("plain-fields", "riff_plain", {}, [(FIELD_TITLE, "Plain"), (FIELD_ARTIST, "Band"), (FIELD_COMMENT, "A note")],
     dict(strategy=2, ids=["fmt ", "LIST", "JUNK", "data"], junk=4096)),
    ("plain-nopad", "riff_plain", {OPT_PADDING_RIFF: 0}, [(FIELD_TITLE, "Plain")], dict(strategy=2, ids=["fmt ", "LIST", "data"], junk=None)),
    ("plain-track", "riff_plain", {}, [(FIELD_TRACK, "3")], dict(strategy=2, ids=["fmt ", "LIST", "JUNK", "data"], junk=4096)),
    ("plain-disc", "riff_plain", {}, [(FIELD_DISC, "3")], dict(strategy=2, id3={"TPOS": "3"}, ids=["fmt ", "id3 ", "data"], no_info=True)),
    ("plain-remove", "riff_plain", {}, [(FIELD_TITLE, None)], dict(strategy=0, same=True)),
    ("rifx-short", "rifx_info", {}, [(FIELD_TITLE, "New"), (FIELD_ARTIST, "Art")], dict(strategy=1)),
    ("rifx-long", "rifx_info", {}, [(FIELD_COMMENT, LONG)], dict(strategy=2)),
    ("rf64-short", "rf64_info", {}, [(FIELD_TITLE, "New")], dict(strategy=1)),
    ("rf64-long", "rf64_info", {}, [(FIELD_COMMENT, LONG)], dict(strategy=2)),
    ("rf64real-long", "rf64r_info", {}, [(FIELD_COMMENT, LONG)], dict(strategy=2)),
    ("bw64-short", "bw64_info", {}, [(FIELD_TITLE, "New")], dict(strategy=1)),
    ("bw64-long", "bw64_info", {}, [(FIELD_COMMENT, LONG)], dict(strategy=2)),
    ("id3-title", "riff_id3", {}, [(FIELD_TITLE, "Short"), (FIELD_TRACK, "7")], dict(strategy=None, id3={"TIT2": "Short", "TRCK": "7"})),
    ("id3-long", "riff_id3", {}, [(FIELD_COMMENT, LONG)], dict(strategy=None, id3={"TIT2": "Id3 Title"}, id3_comment=LONG)),
    # K1: the ID3v2 tag in front of the form (front), the ID3v1 tag behind it (v1)
    ("front-short", "front_info", {}, [(FIELD_TITLE, "New"), (FIELD_ARTIST, "Art")],
     dict(strategy=1, front=True, front_frames={"TIT2": "New", "TPE1": "Art"}, front_len="same")),
    ("front-long", "front_info", {}, [(FIELD_COMMENT, LONG)],
     dict(strategy=2, front=True, front_frames={"TIT2": "Old Title", "TPE1": "Old Artist", "COMM": LONG}, front_len="grown")),
    ("front-track", "front_info", {}, [(FIELD_TRACK, "5")],
     dict(strategy=1, front=True, front_frames={"TRCK": "5", "TIT2": "Old Title"}, front_len="same", ids=["fmt ", "LIST", "JUNK", "data"])),
    ("front-only-refused", "front_info", {OPT_WRITE: WRITE_IN_PLACE_ONLY}, [(FIELD_COMMENT, LONG)], dict(status="refused", front=True)),
    ("front-leave", "front_info_v1", {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, "New")],
     dict(strategy=1, front=True, v1="same", front_frames={"TIT2": "New"}, front_len="same", info_unchanged=True)),
    ("front-remove", "front_info_v1", {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")],
     dict(strategy=2, front=True, v1="gone", front_frames={"TIT2": "New"}, front_len="same", no_info=True)),
    ("front-v1-sync", "front_info_v1", {}, [(FIELD_TITLE, "New")],
     dict(strategy=1, front=True, v1={"title": "New", "artist": "Old Artist", "album": "Old Album", "year": "1999", "comment": "Old comment", "track": 3, "genre": 17},
          front_frames={"TIT2": "New"}, front_len="same")),
    ("front-v1-long", "front_info_v1", {}, [(FIELD_COMMENT, LONG)],
     dict(strategy=2, front=True, v1={"comment": LONG[:28], "title": "Old Title"}, front_frames={"COMM": LONG}, front_len="grown")),
    ("riff-v1-sync", "riff_info_v1", {}, [(FIELD_TITLE, "New"), (FIELD_ARTIST, "Art")],
     dict(strategy=1, v1={"title": "New", "artist": "Art", "album": "Old Album", "year": "1999", "comment": "Old comment", "track": 3, "genre": 17})),
    ("riff-v1-leave", "riff_info_v1", {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, "New")], dict(strategy=1, v1="same")),
    ("riff-refused-v1-remove", "riff_info_v1", {OPT_SECONDARY: SECONDARY_REMOVE, OPT_WRITE: WRITE_IN_PLACE_ONLY}, [(FIELD_TITLE, "New")], dict(status="refused", v1="same")),
    # R2: with Remove the primary takes the INFO-only fields (here the comment) before the INFO list goes
    ("front-remove-moves", "front_info2", {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")],
     dict(front=True, front_frames={"TIT2": "New", "TPE1": "Old Artist", "COMM": "Old comment"}, no_info=True)),
    ("id3-remove-moves", "riff_id3_info", {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")],
     dict(id3={"TIT2": "New"}, id3_comment="Old comment", no_info=True)),
    # E1: the ID3v1 tag goes, and the fields only it holds read on: INFO cannot hold its track, so a new id3 chunk is the primary and takes them all
    ("riff-v1-remove", "riff_info_v1", {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")],
     dict(strategy=2, v1="gone", window_kept=True, ids=["fmt ", "LIST", "JUNK", "data"],
          moved=[(3, "Old Album"), (6, "Rock"), (FIELD_DATE, "1999"), (FIELD_TRACK, "3"), (FIELD_COMMENT, "Old comment")])),
]


def make_write_sources(work):
    """The source files, built by the reference (and, for the id3 chunk, by mutagen); returns {name: path}."""
    sources = {}
    specs = {"riff_info": ("RIFF", OLD, 200), "riff_info2": ("RIFF", OLD2, 200), "riff_plain": ("RIFF", None, None), "rifx_info": ("RIFX", OLD, 200),
             "rf64_info": ("RF64", OLD, 200), "rf64r_info": ("RF64R", OLD, 200), "bw64_info": ("BW64", OLD, 200)}
    for name, (form, info, junk) in specs.items():
        path = os.path.join(work, name + ".wav")
        with open(path, "wb") as f:
            f.write(build_wav(form, info, junk))
        sources[name] = path
    form = build_wav("RIFF", OLD, 200)
    v1 = id3v1_tag(b"Old Title", b"Old Artist")
    for name, content in (("front_info", id3v2_front(400, b"Old Title", b"Old Artist") + form),
                          ("front_info_v1", id3v2_front(400, b"Old Title", b"Old Artist") + form + v1), ("riff_info_v1", form + v1)):
        path = os.path.join(work, name + ".wav")
        with open(path, "wb") as f:
            f.write(content)
        sources[name] = path
    path = os.path.join(work, "front_info2.wav")
    with open(path, "wb") as f:
        f.write(id3v2_front(400, b"Old Title", b"Old Artist") + build_wav("RIFF", OLD2, 200))
    sources["front_info2"] = path
    for name, info, title, artist in (("riff_id3", None, "Id3 Title", "Id3 Artist"), ("riff_id3_info", OLD2, "Id3 Title", None)):
        path = os.path.join(work, name + ".wav")
        with open(path, "wb") as f:
            f.write(build_wav("RIFF", info, 200 if info else None))
        try:
            from mutagen.id3 import TIT2, TPE1
            from mutagen.wave import WAVE
            wave = WAVE(path)
            wave.add_tags()
            wave.tags.add(TIT2(encoding=3, text=[title]))
            if artist:
                wave.tags.add(TPE1(encoding=3, text=[artist]))
            wave.save()
            sources[name] = path
        except ImportError:
            os.remove(path)
    return sources


def undeclared_bytes(text):
    """A text of an INFO list without CSET (audit of 2026-12-26, B2): ISO 8859-1 where that holds it and is not valid UTF-8 beyond ASCII itself, else UTF-8."""
    try:
        single = text.encode("latin-1")
    except UnicodeEncodeError:
        return text.encode("utf-8")
    if single.isascii():
        return single
    try:
        single.decode("utf-8")
    except UnicodeDecodeError:
        return single
    return text.encode("utf-8")


def info_track_after(fields, number, total, iprt, itrk):
    """(ID written, ID dropped, value or None) of the track (B1): of IPRT and ITRK the first with a value, else the first there, else IPRT; `number` and `total` are
    (edited, value or None): "n/t" of the number sets both parts, a part that is not edited stays; None: nothing is left and no part was set."""
    held = {i: [v for k, v in fields if k == i] for i in (iprt, itrk)}
    first = {i: next((v for v in held[i] if v), b"") for i in held}
    use = next((i for i in (iprt, itrk) if first[i]), next((i for i in (iprt, itrk) if held[i]), iprt))
    n, _, t = first[use].partition(b"/")
    if number[0]:
        n, slash, tail = (number[1] or b"").partition(b"/")
        t = tail if slash else t
    if total[0]:
        t = total[1] or b""
    value = n + (b"/" + t if t else b"")
    return use, (itrk if use == iprt else iprt), None if not value and number[1] is None and total[1] is None else value


def apply_info_edits(fields, edits):
    """The model of the INFO edits: replace the first subchunk of the ID where it stands and drop the others, append what is new, drop what is
    removed; Date wins over Year, a Year alone replaces the first four characters of an ICRD that begins with four digits."""
    fields = list(fields)
    edits = dict(edits)
    if edits.get(FIELD_DATE) is not None:
        edits.pop(FIELD_YEAR, None)
    track_done = False
    for number, value in edits.items():
        cid = INFO_ID_OF_FIELD[number]
        raw = None if value is None else undeclared_bytes(value)
        if number in (FIELD_TRACK, FIELD_TRACK_TOTAL):
            if track_done:
                continue
            track_done = True
            part = lambda f: (f in edits, None if edits.get(f) is None else undeclared_bytes(edits[f]))   # noqa: E731
            cid, other, raw = info_track_after(fields, part(FIELD_TRACK), part(FIELD_TRACK_TOTAL), "IPRT", "ITRK")
            fields = [f for f in fields if f[0] != other]
        if number == FIELD_YEAR and raw is not None:
            old = next((v for i, v in fields if i == cid), None)
            if old is not None and old[:4].isdigit():
                raw = raw + old[4:]
        positions = [k for k, (i, _) in enumerate(fields) if i == cid]
        if raw is None:
            fields = [f for f in fields if f[0] != cid]
        elif positions:
            fields[positions[0]] = (cid, raw)
            fields = [f for k, f in enumerate(fields) if f[0] != cid or k == positions[0]]
        else:
            fields.append((cid, raw))
    return fields


def parse_info(data):
    """([(id, value bytes)], the bytes of the chunk with its pad byte) of the first LIST INFO chunk of a file, or (None, None)."""
    big = data[0:4] == b"RIFX"
    for cid, pos, size in form_sizes(data)["chunks"]:
        if cid == "LIST" and data[pos + 8:pos + 12] == b"INFO":
            fields = []
            p, end = pos + 12, pos + 8 + size
            while p + 8 <= end:
                n = struct.unpack(">I" if big else "<I", data[p + 4:p + 8])[0]
                fields.append((data[p:p + 4].decode("latin-1"), zstr(data[p + 8:p + 8 + n]).encode("latin-1")))
                p += 8 + n + (n & 1)
            return fields, data[pos:pos + 8 + size + (size & 1)]
    return None, None


def data_payload(data):
    for cid, pos, size in form_sizes(data)["chunks"]:
        if cid == "data":
            return data[pos + 8:pos + 8 + size]
    return None


def window_after_info(data):
    """The bytes of the INFO chunk and of the JUNK chunk directly behind it, and the payload size of that JUNK (None without)."""
    chunks = form_sizes(data)["chunks"]
    k = next((i for i, c in enumerate(chunks) if c[0] == "LIST" and data[c[1] + 8:c[1] + 12] == b"INFO"), None)
    if k is None:
        return None, None
    total = 8 + chunks[k][2] + (chunks[k][2] & 1)
    junk = None
    if k + 1 < len(chunks) and chunks[k + 1][0] == "JUNK":
        junk = chunks[k + 1][2]
        total += 8 + junk + (junk & 1)
    return total, junk


def stream_of(path):
    probe, error = ffprobe(path)
    if probe is None:
        return None, error
    s = probe["streams"][0]
    return (s.get("sample_rate"), s.get("channels"), s.get("duration_ts"), s.get("duration"), s.get("codec_name")), probe


def selftest_write(dll, keep=None):
    import shutil
    import tempfile
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import ag4_api
    from ctypes import byref, c_void_p, sizeof
    api = ag4_api.Ag4(dll)
    work = tempfile.mkdtemp(prefix="ag4-wav-write-")
    try:
        sources = make_write_sources(work)
        try:
            from mutagen.wave import WAVE
        except ImportError:
            WAVE = None
            print("SKIP mutagen: not installed for this interpreter")
        rows, failures = [], 0
        forms = os.path.join(work, "forms")
        os.mkdir(forms)
        for name, source, config, edits, want in SCENARIOS:
            problems = []
            if source not in sources:
                rows.append((name, "SKIP", [], "no source (mutagen missing)"))
                continue
            target = os.path.join(work, name + ".wav")
            shutil.copyfile(sources[source], target)
            before = open(target, "rb").read()
            big = before[0:4] == b"RIFX"
            has_id3 = "id3" in source
            front, v1 = want.get("front", False), want.get("v1") is not None
            probe_target = target   # ffprobe reads the form alone when the file has tags around it
            if front or v1:
                probe_target = os.path.join(forms, name + ".wav")
                with open(probe_target, "wb") as f:
                    f.write(split_file(before, front, v1)[1])
            before_stream, before_probe = stream_of(probe_target)
            if before_stream is None:
                problems.append("ffprobe cannot read the source: " + (before_probe.splitlines()[-1] if before_probe else "failed"))
            cfg = api.config_with(config) if config else None
            opts = ag4_api.CallOptions(struct_size=sizeof(ag4_api.CallOptions), reserved=0, config=cfg.value if cfg else None)
            handle = c_void_p()
            status = api.open(target.encode("utf-8"), byref(opts), byref(handle), None)
            if status not in (0, 1):
                rows.append((name, "FAIL", ["ag4_open %d" % status], ""))
                failures += 1
                continue
            for number, value in edits:
                err = c_void_p()
                s = api.remove_field(handle, number, byref(err)) if value is None else api.set_field(handle, number, value.encode("utf-8"), byref(err))
                if s != 0:
                    problems.append("field %d: status %d %s" % (number, s, api.error_text(err)))
            report = ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))
            err = c_void_p()
            save = api.save_changes(handle, None, byref(report), byref(err))
            message = api.error_text(err) if save not in (0, 1) else ""
            api.close(handle)
            after = open(target, "rb").read()
            raw_before, raw_after = before, after
            leftovers = sorted(f for f in os.listdir(work) if f.startswith(name) and f != name + ".wav")
            if leftovers:
                problems.append("files left behind: %r" % leftovers)
            if want.get("status") == "refused":
                if save != -109:
                    problems.append("the save gave %d, AG4_UNSUPPORTED (-109) was expected" % save)
                if raw_after != raw_before:
                    problems.append("the refused save changed the file")
                rows.append((name, "FAIL" if problems else "PASS", problems, "refused (%d)" % save))
                failures += 1 if problems else 0
                continue
            if save not in (0, 1):
                problems.append("the save failed: %d %s" % (save, message.strip()))
                rows.append((name, "FAIL", problems, ""))
                failures += 1
                continue
            if want.get("strategy") is not None and report.strategy != want["strategy"]:
                problems.append("strategy %d, %d expected" % (report.strategy, want["strategy"]))
            if want.get("same") and raw_after != raw_before:
                problems.append("the file changed, nothing was to be written")
            # the tags around the form (K1): the form is cut out, the tags are checked by the layouts of id3.org
            front_before, before, back_before = split_file(raw_before, front, v1)
            front_after, after, back_after = split_file(raw_after, front, v1)
            if front or v1:
                with open(probe_target, "wb") as f:
                    f.write(after)
            if front:
                frames, padding = parse_id3v2_3(front_after)
                for frame, text in (want.get("front_frames") or {}).items():
                    if frames.get(frame) != text:
                        problems.append("front tag %s %r != %r" % (frame, frames.get(frame), text[:20]))
                if want.get("front_len") == "same" and len(front_after) != len(front_before):
                    problems.append("the front tag changed its length: %d -> %d" % (len(front_before), len(front_after)))
                if want.get("front_len") == "grown" and len(front_after) <= len(front_before):
                    problems.append("the front tag did not grow: %d -> %d" % (len(front_before), len(front_after)))
                if form_start(front_after) != len(front_after) or front_after[0:3] != b"ID3":
                    problems.append("the front tag is not an ID3v2 tag of its own size")
                if WAVE is not None:
                    try:
                        from mutagen.id3 import ID3
                        tag = ID3(target)
                        for frame, text in (want.get("front_frames") or {}).items():
                            got = tag.get(frame) if frame != "COMM" else None
                            if frame == "COMM":
                                comms = [str(c.text[0]) for c in tag.getall("COMM")]
                                if text not in comms:
                                    problems.append("mutagen COMM lacks the comment")
                            elif got is None or str(got.text[0]) != text:
                                problems.append("mutagen %s %r != %r" % (frame, None if got is None else str(got.text[0]), text))
                    except Exception as exc:  # noqa: BLE001
                        problems.append("mutagen (front tag): %s" % exc)
            if v1:
                expect = want["v1"]
                if expect == "same":
                    if back_after != back_before:
                        problems.append("the ID3v1 tag changed")
                elif expect == "gone":
                    if back_after != b"":
                        problems.append("%d bytes behind the form, the ID3v1 tag was to go" % len(back_after))
                else:
                    got = decode_id3v1(back_after)
                    if got is None:
                        problems.append("no ID3v1 tag behind the form: %d bytes" % len(back_after))
                    else:
                        for key, value in expect.items():
                            if got[key] != value:
                                problems.append("ID3v1 %s %r != %r" % (key, got[key], value))
            # the form: sizes, chunk order, the data
            sizes = form_sizes(after)
            if not sizes["right"]:
                problems.append("form sizes wrong: declared %#x, ds64 riff %r, length %d, inside %s, ends at the end %s"
                                % (sizes["declared"], sizes["ds64_riff"], sizes["length"], sizes["inside"], sizes["ends_at_form_end"]))
            was = struct.unpack("<I", before[4:8])[0]
            if before[0:4] == b"RF64" and was != 0xFFFFFFFF and sizes["declared"] != len(after) - 8:
                problems.append("the 32-bit size of the RF64 file was not patched: %#x" % sizes["declared"])
            if before[0:4] in (b"RF64", b"BW64") and was == 0xFFFFFFFF and sizes["declared"] != 0xFFFFFFFF:
                problems.append("the 32-bit size became %#x, 0xFFFFFFFF kept was expected" % sizes["declared"])
            ids = [c[0] for c in sizes["chunks"]]
            if "ids" in want and ids != want["ids"]:
                problems.append("chunks %r != %r" % (ids, want["ids"]))
            if data_payload(after) != data_payload(before):
                problems.append("the data payload changed")
            # the INFO list against info_list() of the expected fields
            old_fields, old_bytes = parse_info(before)
            new_fields, new_bytes = parse_info(after)
            if want.get("no_info"):
                expected = None
            elif has_id3 or want.get("same"):
                expected = None if old_bytes is None else old_bytes
            elif want.get("info_unchanged"):
                expected = info_list(old_fields, big)
            else:
                fields = apply_info_edits(old_fields or [], list(edits) + want.get("moved", []))
                expected = info_list(fields, big) if fields else None
            if expected is None:
                if new_bytes is not None:
                    problems.append("an INFO list was found, none was expected")
            elif new_bytes != expected:
                problems.append("INFO bytes differ from info_list(): %d bytes against %d, fields %r" % (len(new_bytes or b""), len(expected), new_fields))
            # the JUNK behind the INFO list: PaddingRiff on a rebuild, the rest of the window in place
            if new_bytes is not None and not has_id3 and not want.get("info_unchanged") and not want.get("same"):
                total, junk = window_after_info(after)
                if report.strategy == 2 and not want.get("window_kept"):
                    padding = config.get(OPT_PADDING_RIFF, 4096)
                    if junk != (padding or None):
                        problems.append("JUNK behind the INFO list: %r, PaddingRiff %d" % (junk, padding))
                elif report.strategy in (1, 2):
                    old_total, _ = window_after_info(before)
                    if total != old_total:
                        problems.append("in place: the INFO list and the JUNK take %d bytes, the window was %d" % (total, old_total))
            # ffprobe: the stream as before, the INFO tags as set
            if before_stream is not None:
                after_stream, probe = stream_of(probe_target)
                if after_stream is None:
                    problems.append("ffprobe cannot read the saved file: " + probe.splitlines()[-1])
                else:
                    if after_stream != before_stream:
                        problems.append("ffprobe stream %r != %r" % (after_stream, before_stream))
                    tags = {k.lower(): v for k, v in probe["format"].get("tags", {}).items()}
                    if not has_id3 and not big and want.get("id3") is None and new_fields is not None:   # FFmpeg reads no INFO tags of a RIFX file
                        for key, cid in (("title", "INAM"), ("artist", "IART"), ("comment", "ICMT"), ("track", "IPRT")):
                            wanted = next((v.decode("utf-8") for i, v in new_fields if i == cid), None)   # FFmpeg reads INFO as UTF-8
                            if tags.get(key) != wanted:
                                problems.append("ffprobe %s %r != %r" % (key, tags.get(key), wanted))
            # mutagen: the id3 chunk (it cannot read RIFX or INFO)
            if (want.get("id3") is not None or has_id3) and WAVE is not None:
                try:
                    tag = WAVE(target).tags
                    for frame, text in (want.get("id3") or {}).items():
                        got = tag.get(frame) if tag is not None else None
                        if got is None or str(got.text[0]) != text:
                            problems.append("mutagen %s %r != %r" % (frame, None if got is None else str(got.text[0]), text))
                    if "id3_comment" in want:
                        comms = [str(c.text[0]) for c in tag.getall("COMM")] if tag is not None else []
                        if want["id3_comment"] not in comms:
                            problems.append("mutagen COMM lacks the comment, has %r" % [c[:20] for c in comms])
                except Exception as exc:  # noqa: BLE001
                    problems.append("mutagen: %s" % exc)
            note = "%s, %d -> %d bytes, chunks %s" % ({0: "none", 1: "in place", 2: "rebuild"}.get(report.strategy), len(raw_before), len(raw_after), ",".join(ids))
            rows.append((name, "FAIL" if problems else "PASS", problems, note))
            failures += 1 if problems else 0
        decision_rows, decision_failures = selftest_write_wav_decisions(api, ag4_api, work)
        rows += decision_rows
        failures += decision_failures
        print("%-4s %-18s %s" % ("", "scenario", "note"))
        for name, result, problems, note in rows:
            print("%-4s %-18s %s%s" % (result, name, note, ("  !! " + "; ".join(problems)) if problems else ""))
        print("all %d saved files agree" % len(rows) if failures == 0 else "%d of %d saved files differ" % (failures, len(rows)))
        aiff_rows, aiff_failures = selftest_write_aiff(api, ag4_api, work)
        print()
        print("%-4s %-22s %s" % ("", "AIFF scenario", "note"))
        for name, result, problems, note in aiff_rows:
            print("%-4s %-22s %s%s" % (result, name, note, ("  !! " + "; ".join(problems)) if problems else ""))
        print("AIFF: all %d saved files agree" % len(aiff_rows) if aiff_failures == 0 else "AIFF: %d of %d saved files differ" % (aiff_failures, len(aiff_rows)))
        return 0 if failures == 0 and aiff_failures == 0 else 1
    finally:
        if keep:   # every file of the run (sources and saved files), for a byte comparison of two builds
            shutil.copytree(work, keep, dirs_exist_ok=True)
        shutil.rmtree(work, ignore_errors=True)


# ---- AIFF: the chunks and the text edits, written from Apple AIFF 1.3, AIFF-C 1991 and EA IFF 85 and from the rules of the AIFF write slice
# (A1 to A13, C1 to C5, E1 to E4, F1 to F3, G2, G3 of docs/formats/aiff-write.md), for the write mode of M4.  It shares no code with src/.

FIELD_ALBUM, FIELD_COPYRIGHT = 3, 15
AIFF_TEXT_OF_FIELD = {FIELD_TITLE: "NAME", FIELD_ARTIST: "AUTH", FIELD_COPYRIGHT: "(c) ", FIELD_COMMENT: "ANNO"}
AIFF_TEXT_CHUNKS = ("NAME", "AUTH", "(c) ", "ANNO", "COMT")
AIFF_ROOM = ("JUNK", "    ")   # A9: the room behind rewritten text; IFF 85 names the filler "    ", RIFF the JUNK chunk


def aiff_chunk(cid, payload):
    """One chunk: ID, ckSize (big endian, without header and pad byte), the payload, a zero pad byte behind an odd size (AIFF 1.3 'Chunks')."""
    if isinstance(cid, str):
        cid = cid.encode("latin-1")
    return cid + struct.pack(">I", len(payload)) + payload + (b"\0" if len(payload) & 1 else b"")


def aiff_text(cid, value):
    """A text chunk (NAME, AUTH, '(c) ', ANNO): the characters alone, no pstring, no terminator; the size says how many (AIFF 1.3 'Name Chunk')."""
    if isinstance(value, str):
        value = value.encode("ascii")
    return aiff_chunk(cid, value)


def aiff_comt_payload(comments):
    """The payload of a COMT chunk for [(time stamp, marker id, text bytes)]: numComments, then per comment the stamp (4), the marker (2), count (2),
    the text and a pad byte for an odd count that count does not include (AIFF 1.3 'Comments Chunk')."""
    out = struct.pack(">H", len(comments))
    for stamp, marker, text in comments:
        out += struct.pack(">IHH", stamp, marker, len(text)) + text + (b"\0" if len(text) & 1 else b"")
    return out


def aiff_comt(comments):
    return aiff_chunk("COMT", aiff_comt_payload(comments))


def parse_comt(payload):
    """[(time stamp, marker id, raw text bytes)] of a COMT payload (the walk stops at a comment that does not fit)."""
    if len(payload) < 2:
        return []
    count = struct.unpack(">H", payload[0:2])[0]
    pos, out = 2, []
    for _ in range(count):
        if pos + 8 > len(payload):
            break
        stamp, marker, n = struct.unpack(">IHH", payload[pos:pos + 8])
        if pos + 8 + n > len(payload):
            break
        out.append((stamp, marker, payload[pos + 8:pos + 8 + n]))
        pos += 8 + n + (n & 1)
    return out


def build_aiff(chunks, form="AIFF", nopad_last=False):
    """A FORM of type AIFF or AIFC from [(ID, payload)]: FORM, the size of the form type and the chunks, the type, the chunks.  `nopad_last` leaves out
    the pad byte of an odd last chunk (the file of the D1 rule: the form ends on the odd chunk's last byte)."""
    body = b"".join(aiff_chunk(cid, payload) for cid, payload in chunks)
    if nopad_last and chunks and len(chunks[-1][1]) & 1:
        body = body[:-1]
    content = form.encode("ascii") + body
    return b"FORM" + struct.pack(">I", len(content)) + content


def ext80_of_int(n):
    """The 80-bit IEEE 754 extended number of a positive integer (IEEE 754: sign, 15-bit exponent biased by 16383, 64-bit mantissa with the integer bit)."""
    e = n.bit_length() - 1
    return struct.pack(">H", 16383 + e) + (n << (63 - e)).to_bytes(8, "big")


def aiff_comm(form="AIFF", frames=FRAMES):
    """COMM of `frames` frames (FRAMES by default), mono, 16 bit, 8000 Hz; AIFF-C adds the compression type NONE and its pstring name (AIFF-C 1991)."""
    payload = struct.pack(">hIh", 1, frames, 16) + ext80_of_int(8000)
    if form == "AIFC":
        payload += b"NONE" + bytes([14]) + b"not compressed" + b"\0"
    return ("COMM", payload)


def aiff_ssnd():
    return ("SSND", struct.pack(">II", 0, 0) + pcm_data(True))


def aiff_fver():
    return ("FVER", struct.pack(">I", 0xA2805140))


def parse_aiff(data):
    """The FORM at the start of data: {form, kind, declared (the size field), chunks [(ID, payload)], offsets, tiles (the chunks end exactly at the end
    of the form), texts [(ID, value cut at the first NUL)] (A2), comts [[(stamp, marker, text cut at the first NUL)] per COMT]}."""
    declared = struct.unpack(">I", data[4:8])[0]
    end = 8 + declared
    chunks, offsets, pos = [], [], 12
    while pos + 8 <= end:
        cid = data[pos:pos + 4].decode("latin-1")
        size = struct.unpack(">I", data[pos + 4:pos + 8])[0]
        if pos + 8 + size > end:
            break
        chunks.append((cid, data[pos + 8:pos + 8 + size]))
        offsets.append(pos)
        pos += 8 + size + (size & 1)
    cut = lambda raw: raw.split(b"\0", 1)[0].decode("latin-1")   # noqa: E731
    return {"form": data[0:4], "kind": data[8:12].decode("latin-1"), "declared": declared, "chunks": chunks, "offsets": offsets,
            "tiles": pos == end and end <= len(data),
            "texts": [(cid, cut(p)) for cid, p in chunks if cid in ("NAME", "AUTH", "(c) ", "ANNO")],
            "comts": [[(s, m, cut(t)) for s, m, t in parse_comt(p)] for cid, p in chunks if cid == "COMT"]}


def aiff_values(parsed):
    """The general fields the text chunks hold: Title, Artist, Copyright the first chunk of the ID (A8); the Comment by C1: the first comment of the
    first COMT that has one, else the first ANNO that is not empty.  {field: text}."""
    values = {}
    for field, cid in ((FIELD_TITLE, "NAME"), (FIELD_ARTIST, "AUTH"), (FIELD_COPYRIGHT, "(c) ")):
        found = [v for i, v in parsed["texts"] if i == cid]
        if found:
            values[field] = found[0]
    comment = next((c[0][2] for c in parsed["comts"] if c), None)
    if comment is None:
        comment = next((v for i, v in parsed["texts"] if i == "ANNO" and v), None)
    if comment is not None:
        values[FIELD_COMMENT] = comment
    return values


def aiff_ffprobe_tags(parsed):
    """What ffprobe shows (tested with minimal files, see the report): the last NAME, AUTH, '(c) ' and ANNO; COMT is not shown."""
    names = {"NAME": "title", "AUTH": "author", "(c) ": "copyright", "ANNO": "comment"}
    return {names[i]: v for i, v in parsed["texts"]}


def aiff_runs(chunks):
    """(runs, further): a run is a maximal sequence of adjacent text chunks; a second NAME, AUTH, '(c) ' or COMT of the file, in whatever run the first
    stands, ends the run and is a further chunk that belongs to no run.  Indices into chunks."""
    runs, further, cur, seen = [], set(), [], set()
    for i, (cid, _) in enumerate(chunks):
        if cid in AIFF_TEXT_CHUNKS:
            if cid != "ANNO" and cid in seen:
                further.add(i)
                if cur:
                    runs.append(cur)
                cur = []
            else:
                cur.append(i)
                seen.add(cid)
        else:
            if cur:
                runs.append(cur)
            cur = []
    if cur:
        runs.append(cur)
    return runs, further


def aiff_text_holds(value):
    """A5: only the bytes 0x01 to 0x7F are written to a text chunk."""
    return all(1 <= ord(ch) <= 0x7F for ch in value)


def aiff_chunk_size(chunk):
    return 8 + len(chunk[1]) + (len(chunk[1]) & 1)


def apply_aiff_text_edits(chunks, edits, padding=4096, max_padding=16 << 20, always_rebuild=False, secondary=False, drop_all=False, new_primary=False):
    """The chunks after the edits {field: value or None} when the text chunks take them (rules A5 to A9, A13, C1), as {chunks, infos, in_place}.

    Title, Artist, Copyright: the first chunk of the ID takes the value (or goes), further chunks of the ID go with an info (A8); a field without a
    chunk gets a new one at the end of the first run.  Comment set: further COMT (every one behind the first) go with an info (A13); the first comment of
    the first COMT changes (stamp and marker stay) when it has one; else the first non-empty ANNO changes, and an empty ANNO stays; else a new ANNO (A6).
    A first COMT without a comment stays.  Comment removed: every COMT and ANNO go (A7).  A value of "" acts as a removal: no empty chunk is written (E2).
    Window of a run: the run and the JUNK/filler chunks directly behind it; in place when what is left of the window is 0, or even, at least 8 and
    within max_padding: the new run and one JUNK; else the new run and a JUNK of `padding` bytes (none for 0).  A run without chunks left and a
    further chunk are removed alone, the room behind stays (P2).  New text without any run goes in front of SSND with its JUNK.  `secondary`: a value
    the text cannot hold is skipped (A5) and a form without any text chunk is left alone next to an ID3v2 tag that exists (SyncExisting creates none);
    `new_primary` with `secondary`: the ID3 chunk is new as well, so a form without any text chunk gets the new text chunks next to it (A4);
    `drop_all`: SecondaryTags Remove drops every text chunk (B2)."""
    chunks = list(chunks)
    n = len(chunks)
    action = [None] * n   # None unchanged, "drop", or new payload bytes
    appended = []
    edits = {f: (v or None) for f, v in edits.items() if f in AIFF_TEXT_OF_FIELD}   # E2: "" is a removal
    if secondary:
        edits = {f: v for f, v in edits.items() if v is None or aiff_text_holds(v)}
    runs, further = aiff_runs(chunks)
    # one info per repeated NAME, AUTH, "(c) " or COMT that goes, also when the repeat stands in another run than the first of its ID (A8, A13, B2)
    seen_ids, repeats = set(), set()
    for i, c in enumerate(chunks):
        if c[0] in AIFF_TEXT_CHUNKS and c[0] != "ANNO":
            if c[0] in seen_ids:
                repeats.add(i)
            seen_ids.add(c[0])
    if secondary and not new_primary and not any(c[0] in AIFF_TEXT_CHUNKS for c in chunks):
        # SyncExisting keeps the tags that exist in the file: a form without any text chunk gets none next to an ID3v2 primary that exists
        return {"chunks": chunks, "infos": 0, "in_place": True}
    if drop_all:   # B2: every text chunk goes, with one info per repeated chunk
        kept = [c for c in chunks if c[0] not in AIFF_TEXT_CHUNKS]
        return {"chunks": kept, "infos": len(repeats), "in_place": False}
    for field, cid in ((FIELD_TITLE, "NAME"), (FIELD_ARTIST, "AUTH"), (FIELD_COPYRIGHT, "(c) ")):
        if field not in edits:
            continue
        idx = [i for i, c in enumerate(chunks) if c[0] == cid]
        value = edits[field]
        if value is None:
            for i in idx:
                action[i] = "drop"
        elif idx:
            action[idx[0]] = value.encode("ascii")
            for i in idx[1:]:
                action[i] = "drop"
        else:
            appended.append((cid, value.encode("ascii")))
    if FIELD_COMMENT in edits:
        value = edits[FIELD_COMMENT]
        comts = [i for i, c in enumerate(chunks) if c[0] == "COMT"]
        if value is None:
            for i, c in enumerate(chunks):
                if c[0] in ("COMT", "ANNO"):
                    action[i] = "drop"
        else:
            # only the first COMT is a member of a run; every other one is a further chunk and goes (A13), also when the first holds no comment.  A first
            # COMT without a comment holds no target and stays as it is.
            for i in comts[1:]:
                action[i] = "drop"
            comments = parse_comt(chunks[comts[0]][1]) if comts else []
            if comments:
                comments[0] = (comments[0][0], comments[0][1], value.encode("ascii"))
                action[comts[0]] = aiff_comt_payload(comments)
            else:
                anno = next((i for i, c in enumerate(chunks) if c[0] == "ANNO" and c[1].split(b"\0", 1)[0]), None)
                if anno is not None:
                    action[anno] = value.encode("ascii")
                else:
                    appended.append(("ANNO", value.encode("ascii")))
    infos = sum(1 for i in repeats if action[i] == "drop")   # A8, A13: an info for each repeated chunk that goes
    run_start = {r[0]: r for r in runs}
    out, in_place, i = [], not always_rebuild, 0
    placed_new = False
    while i < n:
        if i in run_start:
            run = run_start[i]
            j = run[-1] + 1
            room = []
            while j < n and chunks[j][0] in AIFF_ROOM:
                room.append(j)
                j += 1
            first = run is runs[0]
            changed = any(action[k] is not None for k in run) or (first and appended)
            if not changed:
                out.extend(chunks[k] for k in run + room)
            else:
                survivors = [(chunks[k][0], chunks[k][1] if action[k] is None else action[k]) for k in run if action[k] != "drop"]
                if first:
                    survivors += appended
                    placed_new = True
                if not survivors:
                    out.extend(chunks[k] for k in room)
                    in_place = False
                else:
                    window = sum(aiff_chunk_size(chunks[k]) for k in run + room)
                    new = sum(aiff_chunk_size(c) for c in survivors)
                    rest = window - new
                    fits = rest == 0 or (rest >= 8 and rest % 2 == 0 and rest - 8 <= max_padding)
                    if fits and not always_rebuild:
                        out.extend(survivors)
                        if rest:
                            out.append(("JUNK", bytes(rest - 8)))
                    else:
                        in_place = False
                        out.extend(survivors)
                        if padding:
                            out.append(("JUNK", bytes(padding)))
            i = j
        elif i in further:
            if action[i] == "drop":
                in_place = False
            else:
                out.append(chunks[i])
            i += 1
        else:
            out.append(chunks[i])
            i += 1
    if appended and not placed_new:   # no run at all: new chunks directly in front of the first SSND, else at the end (A10)
        block = list(appended) + ([("JUNK", bytes(padding))] if padding else [])
        at = next((k for k, c in enumerate(out) if c[0] == "SSND"), len(out))
        out[at:at] = block
        in_place = False
    return {"chunks": out, "infos": infos, "in_place": in_place}


def id3v2_3_tag(frames, total):
    """An ID3v2.3 tag of `total` bytes from [(frame ID, Latin-1 text bytes)] by id3.org: COMM is encoding, 'eng', an empty description, the text."""
    body = b""
    for fid, text in frames:
        data = (b"\0eng\0" if fid == "COMM" else b"\0") + text
        body += fid.encode() + struct.pack(">I", len(data)) + b"\0\0" + data
    return b"ID3" + bytes([3, 0, 0]) + synchsafe(total - 10) + body + bytes(total - 10 - len(body))


def split_aiff(data, front, v1):
    """(the tag in front, the FORM, the tag behind it)."""
    start = form_start(data) if front else 0
    behind = (len(v1) if isinstance(v1, bytes) else 128) if v1 else 0   # the ID3v1 tag has 128 bytes: not the size field of the form, which a check must not take on trust
    return data[:start], data[start:len(data) - behind], data[len(data) - behind:]


def ape_tag(items):
    """An APEv2 tag with a footer from {key: text} (the layout of the APE specification, shared with no code): per item the size and flags as 32-bit little-endian numbers,
    the key with a NUL, the value; the footer is APETAGEX, version 2000, the size of items and footer, the count, flags 0, 8 zero bytes."""
    body = b"".join(struct.pack("<II", len(v.encode()), 0) + k.encode() + b"\0" + v.encode() for k, v in items.items())
    return body + b"APETAGEX" + struct.pack("<IIII", 2000, len(body) + 32, len(items), 0) + bytes(8)


def id3v2_3_raw(frames, total):
    """An ID3v2.3 tag of `total` bytes from [(frame ID, the frame's data)]."""
    body = b"".join(fid + struct.pack(">I", len(data)) + b"\0\0" + data for fid, data in frames)
    return b"ID3" + bytes([3, 0, 0]) + synchsafe(total - 10) + body + bytes(total - 10 - len(body))


CJK = "\u65e5\u672c"
TALB_CJK = (b"TALB", b"\x01\xff\xfe\xe5\x65\x2c\x67")   # UTF-16 with a byte order mark, little endian: U+65E5 U+672C


def aiff_scenarios():
    """The saves of the AIFF write mode.  Each: name, form kind, source chunks [(ID, payload)], front tag?, ID3v1 tag behind?, config, edits
    [(field, value or None)], expectations: strategy (1 in place, 2 rebuild; None = from apply_aiff_text_edits), text ('func' the text chunks as
    apply_aiff_text_edits says, 'func-sec' the same as a secondary that skips what it cannot hold, 'func-new' the same next to a new ID3 chunk, 'unchanged', 'dropped' (SecondaryTags Remove)),
    full (the whole form must equal build_aiff of the expected chunks), ids (the chunk IDs of the form), id3 (frames of the first ID3 chunk, mutagen),
    id3_comment, front_frames, front_len, v1, warn (words each warning must hold), infos (exactly; for 'full' func scenarios the reference's count), status 'refused', readback,
    text_edits (the edits the reference applies to the text, when E1 adds to the scenario's edits), reads {field: value through the C API after the save}, v1_gone (SecondaryTags Remove dropped it),
    tail_same (the bytes behind the form are the tag given as v1, unchanged), ape {key: value mutagen reads from the APE tag}, front_absent (frames the front tag must not hold), chunk_has (bytes the first ID3 chunk must hold),
    warn_count {word: warnings holding it}, refused_status (the status of a refusal, AG4_UNSUPPORTED without),
    warn_once (a word exactly one warning holds), no_warn (a word no warning holds), info_has (a word an info holds), twice_same (a second save leaves the file as it is), form_same (the form is byte-identical),
    tag_layout ((first, last), changes): the form must equal, byte for byte, plan_aiff_tags of the run first..last after apply_aiff_text_changes, the layout that keeps the runs apart,
    no_ffprobe_text (text behind an APPL, which FFmpeg does not read), chunk_lacks (bytes the first ID3 chunk must not hold; mutagen fills a missing frame from an ID3v1 tag behind the form, so id3_absent cannot say).  The front tag or the ID3v1 tag can be given as bytes."""
    C, C2, S, F = aiff_comm(), aiff_comm("AIFC"), aiff_ssnd(), aiff_fver()
    J = lambda n: ("JUNK", bytes(n))   # noqa: E731
    P = lambda n: ("    ", bytes(n))   # noqa: E731
    name = lambda v: ("NAME", v)       # noqa: E731
    OLDT, OLDA = name(b"Old Title"), ("AUTH", b"Old Artist")
    COMT = lambda *c: ("COMT", aiff_comt_payload([(i, 0, t) for i, t in enumerate(c)]))   # noqa: E731
    tag = lambda frames: ("ID3 ", id3v2_3_tag(frames, 200))   # noqa: E731
    rebuild_cfg = {OPT_WRITE: WRITE_REBUILD}
    out = []
    add = lambda *a, **k: out.append((a[0], a[1], a[2], k.pop("front", False), k.pop("v1", False), a[3], a[4], k))   # noqa: E731
    base = [C, OLDT, OLDA, J(200), S]
    # A5/A9: in place, a rebuild, the text edits of a file that has text
    add("title-inplace", "AIFF", base, {}, [(FIELD_TITLE, "New Title")], strategy=1, text="func", full=True, readback=True)
    add("title-shorter", "AIFF", base, {}, [(FIELD_TITLE, "New"), (FIELD_ARTIST, "Art")], strategy=1, text="func", full=True, readback=True)
    add("title-always-rebuild", "AIFF", base, rebuild_cfg, [(FIELD_TITLE, "Rebuilt")], strategy=2, text="func", full=True, readback=True)
    add("grow-rebuild", "AIFF", [C, name(b"Old"), S], {}, [(FIELD_TITLE, "A longer title than before")], strategy=2, text="func", full=True)
    add("grow-rebuild-nopad", "AIFF", [C, name(b"Old"), S], {OPT_PADDING_RIFF: 0}, [(FIELD_TITLE, "A longer title than before")], strategy=2,
        text="func", full=True)
    add("copyright", "AIFF", [C, name(b"Old"), J(64), S], {}, [(FIELD_COPYRIGHT, "(c) 2026 Me"), (FIELD_TITLE, None)], text="func", full=True, readback=True)
    # A4: no tags: new text chunks, a field the text lacks a new ID3 chunk
    add("new-text", "AIFF", [C, S], {}, [(FIELD_TITLE, "Fresh"), (FIELD_ARTIST, "Band"), (FIELD_COMMENT, "A note")], strategy=2, text="func", full=True,
        readback=True)
    add("new-album", "AIFF", [C, S], {}, [(FIELD_ALBUM, "The Album")], strategy=2, ids=["COMM", "ID3 ", "SSND"], id3={"TALB": "The Album"})
    # A5: only ASCII goes into the text; "Müller" into a new ID3 chunk that takes the unedited text values (P1)
    add("mueller", "AIFF", base, {}, [(FIELD_ARTIST, "Müller")], strategy=2, text="unchanged", ids=["COMM", "NAME", "AUTH", "JUNK", "ID3 ", "SSND"],
        id3={"TPE1": "Müller", "TIT2": "Old Title"})
    # A6/A7: the Comment: into COMT, into ANNO, as a new ANNO; removed
    add("comment-comt", "AIFF", [C, COMT(b"old", b"second"), J(100), S], {}, [(FIELD_COMMENT, "new comment")], text="func", full=True, readback=True)
    add("comment-anno", "AIFF", [C, ("ANNO", b"old note"), J(100), S], {}, [(FIELD_COMMENT, "new note, longer")], text="func", full=True, readback=True)
    add("comment-new-anno", "AIFF", [C, name(b"T"), J(100), S], {}, [(FIELD_COMMENT, "hello")], text="func", full=True, readback=True)
    add("comment-comt-wins", "AIFF", [C, ("ANNO", b"anno text"), COMT(b"comt text"), J(60), S], {}, [(FIELD_COMMENT, "changed")], text="func", full=True,
        readback=True)
    add("comment-remove", "AIFF", [C, name(b"T"), ("ANNO", b"x"), COMT(b"c1", b"c2"), J(64), S], {}, [(FIELD_COMMENT, None)], text="func", full=True,
        readback=True)
    add("comment-remove-split", "AIFF", [C, ("ANNO", b"one"), name(b"T"), P(8), COMT(b"c"), ("ANNO", b"two"), S], {}, [(FIELD_COMMENT, None)],
        text="func", full=True, readback=True)
    # A8/A13: further chunks of an ID go with an info
    add("further-name", "AIFF", [C, name(b"One"), name(b"Two"), J(100), S], {}, [(FIELD_TITLE, "New")], strategy=2, text="func", full=True, infos=1,
        readback=True)
    add("further-comt", "AIFF", [C, COMT(b"first"), COMT(b"second"), J(100), S], {}, [(FIELD_COMMENT, "edited")], strategy=2, text="func", full=True,
        infos=1, readback=True)
    add("further-anno-stays", "AIFF", [C, ("ANNO", b"a1"), ("ANNO", b"a2"), J(100), S], {}, [(FIELD_COMMENT, "edited")], text="func", full=True, infos=0,
        readback=True)
    # C1: runs that grow together
    add("grown-comment", "AIFF", [C, ("ANNO", b"abcd"), J(0), COMT(b"c"), S], {}, [(FIELD_COMMENT, "abcdefghijkl")], text="func", full=True, readback=True)
    add("grown-title", "AIFF", [C, ("ANNO", b"abcd"), name(b"One"), name(b"Two"), COMT(b"c"), S], {}, [(FIELD_TITLE, "New")], strategy=2, text="func",
        full=True, infos=1, readback=True)
    # step 6d (owner decision N6 of 2026-11-14): the new NAME fills the window exactly and would join the COMT run behind it; the runs are kept apart by an
    # empty JUNK, in a rebuild that keeps the window's in-place layout (before 6d: in place, one run, "COMM ANNO NAME COMT SSND")
    add("grown-title-room", "AIFF", [C, ("ANNO", b"abcd"), J(4), COMT(b"c"), S], {}, [(FIELD_TITLE, "New")], strategy=2, text="func",
        ids=["COMM", "ANNO", "NAME", "JUNK", "COMT", "SSND"], readback=True, tag_layout=((1, 1), [("field", "Title", b"New")]))
    # A8: the repeat stands in another run than the first NAME: one info all the same
    add("further-name-other-run", "AIFF", [C, name(b"One"), ("APPL", b"xy"), name(b"Two"), J(100), S], {}, [(FIELD_TITLE, "New")], strategy=2,
        text="func", full=True, infos=1, readback=True)
    # SyncExisting next to an ID3v2 primary creates no text chunk in a form that has none
    add("id3-sync-no-text", "AIFF", [C, tag([("TIT2", b"Id3 Title")]), S], {}, [(FIELD_TITLE, "New")], strategy=1, text="func-sec", infos=0,
        ids=["COMM", "ID3 ", "SSND"], id3={"TIT2": "New"})
    # A4: a form without any tag: Title goes into a new NAME and, as Album needs an ID3 chunk, into the new ID3 chunk as well (both are new)
    add("new-text-and-id3", "AIFF", [C, S], {}, [(FIELD_TITLE, "Fresh"), (FIELD_ALBUM, "The Album")], strategy=2, text="func-new", infos=0,
        ids=["COMM", "NAME", "JUNK", "ID3 ", "SSND"], id3={"TIT2": "Fresh", "TALB": "The Album"})
    # C1: an ANNO that reads empty holds no Comment; a COMT without a comment holds no target and stays; A13: a further COMT goes all the same
    add("anno-empty-then-text", "AIFF", [C, ("ANNO", b""), ("ANNO", b"b"), J(100), S], {}, [(FIELD_COMMENT, "x")], strategy=1, text="func", full=True, infos=0,
        readback=True, ids=["COMM", "ANNO", "ANNO", "JUNK", "SSND"])
    add("anno-empty-alone", "AIFF", [C, ("ANNO", b""), S], {}, [(FIELD_COMMENT, "x")], strategy=2, text="func", full=True, infos=0, readback=True,
        ids=["COMM", "ANNO", "ANNO", "JUNK", "SSND"])
    add("comt-none", "AIFF", [C, COMT(), S], {}, [(FIELD_COMMENT, "x")], strategy=2, text="func", full=True, infos=0, readback=True,
        ids=["COMM", "COMT", "ANNO", "JUNK", "SSND"])
    add("comt-none-further", "AIFF", [C, COMT(), ("APPL", b"ab"), COMT(b"c"), S], {}, [(FIELD_COMMENT, "x")], strategy=2, text="func", full=True, infos=1, readback=True,
        ids=["COMM", "COMT", "ANNO", "JUNK", "APPL", "SSND"])
    # A9: the filler as room; A1: a filler in front of COMM; A2: a NUL inside the size
    add("filler-room", "AIFF", [C, name(b"Old Title"), P(200), S], {}, [(FIELD_TITLE, "A somewhat longer title")], strategy=1, text="func", full=True,
        readback=True)
    add("filler-front", "AIFF", [P(8), C, name(b"Old"), J(100), S], {}, [(FIELD_TITLE, "Newer")], strategy=1, text="func", full=True, readback=True,
        ids=["    ", "COMM", "NAME", "JUNK", "SSND"], no_mutagen=True)
    add("nul-kept", "AIFF", [C, name(b"Old\0Zq"), J(100), S], {}, [(FIELD_ARTIST, "Art")], text="func", full=True, readback=True)
    add("nul-replaced", "AIFF", [C, name(b"Old\0Zq"), J(100), S], {}, [(FIELD_TITLE, "Zed")], text="func", full=True, readback=True)
    # A10/A3: new chunks in front of SSND, unknown chunks (odd, with a pad byte) copied
    add("new-before-ssnd", "AIFF", [C, ("APPL", b"xyz12"), S, ("MARK", bytes(2))], {}, [(FIELD_TITLE, "Fresh")], strategy=2, text="func", full=True,
        readback=True)
    add("aifc-fver", "AIFC", [F, C2, OLDT, J(100), S], {}, [(FIELD_TITLE, "AIFC title")], text="func", full=True, readback=True)
    add("aifc-new-text", "AIFC", [F, C2, S], {}, [(FIELD_ARTIST, "Band")], strategy=2, text="func", full=True, readback=True)
    add("in-place-only-refused", "AIFF", [C, name(b"Old"), S], {OPT_WRITE: WRITE_IN_PLACE_ONLY}, [(FIELD_TITLE, "A longer title than before")],
        status="refused")
    # SecondaryTags next to an ID3 chunk (R2, B2), the text secondary
    src = [C, name(b"Text Title"), ("AUTH", b"Text Artist"), ("ANNO", b"Text note"), J(50), tag([("TIT2", b"Id3 Title")]), S]
    add("id3-sync", "AIFF", src, {}, [(FIELD_TITLE, "New")], text="func-sec", infos=0, ids=["COMM", "NAME", "AUTH", "ANNO", "JUNK", "ID3 ", "SSND"],
        id3={"TIT2": "New"})
    add("id3-leave", "AIFF", src, {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, "New")], text="unchanged", infos=0, id3={"TIT2": "New"})
    add("id3-remove", "AIFF", src, {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")], text="dropped", ids=["COMM", "JUNK", "ID3 ", "SSND"],
        id3={"TIT2": "New", "TPE1": "Text Artist"}, id3_comment="Text note", infos=0)
    add("id3-remove-further", "AIFF", [C, name(b"Text Title"), ("AUTH", b"Text Artist"), name(b"Further"), J(50), tag([("TIT2", b"Id3 Title")]), S],
        {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")], text="dropped", ids=["COMM", "JUNK", "ID3 ", "SSND"], id3={"TIT2": "New", "TPE1": "Text Artist"},
        infos=1)
    # C4: a second ID3 chunk is copied; a removal of a field it still holds gives a warning naming the field
    add("id3-second", "AIFF", [C, tag([("TIT2", b"First")]), tag([("TPE1", b"Second Artist")]), S], {},
        [(FIELD_TITLE, "New"), (FIELD_ARTIST, None)], ids=["COMM", "ID3 ", "ID3 ", "SSND"], id3={"TIT2": "New"}, warn=["artist"], infos=1, second_id3_same=True)
    # C5: Leave keeps what a new ID3 chunk made secondary: a warning naming the removed field
    add("leave-removal", "AIFF", [C, OLDT, OLDA, J(50), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_ALBUM, "Alb"), (FIELD_ARTIST, None)],
        text="unchanged", ids=["COMM", "NAME", "AUTH", "JUNK", "ID3 ", "SSND"], id3={"TALB": "Alb", "TIT2": "Old Title"}, id3_absent=["TPE1"],
        warn=["artist"])
    # A11: a front tag and an ID3v1 tag behind the form; A5 as a secondary
    add("front-v1-sync", "AIFF", base, {}, [(FIELD_TITLE, "New Title"), (FIELD_ARTIST, "Art")], front=True, v1=True, text="func-sec", full=True,
        front_frames={"TIT2": "New Title", "TPE1": "Art"}, front_len="same",
        v1_expect={"title": "New Title", "artist": "Art", "album": "Old Album", "year": "1999", "comment": "Old comment", "track": 3, "genre": 17})
    add("front-nonlatin", "AIFF", base, {}, [(FIELD_TITLE, "Müller")], front=True, text="func-sec", full=True, front_frames={"TIT2": "Müller"},
        front_len="same", warn=["title"])
    add("front-grow", "AIFF", [C, OLDT, ("ANNO", b"Old note"), S], {}, [(FIELD_COMMENT, "L" * 600)], front=True, text="func-sec", front_frames={"COMM": "L" * 600},
        front_len="grown")
    # The runs: seen IDs hold for the file, not for a run: a second NAME behind an APPL is no member of a run, also next to an ANNO that is one
    add("further-name-beside-a-run", "AIFF", [C, name(b"One"), ("APPL", b"xy"), name(b"Two"), ("ANNO", b"n"), J(100), S], {}, [(FIELD_TITLE, "New")], strategy=2, text="func", full=True,
        infos=1, ids=["COMM", "NAME", "APPL", "ANNO", "JUNK", "SSND"], readback=True, no_ffprobe_text=True)
    add("further-name-other-field", "AIFF", [C, name(b"One"), ("APPL", b"xy"), name(b"Two"), J(100), S], {}, [(FIELD_ARTIST, "Art")], strategy=2, text="func", full=True, infos=0,
        ids=["COMM", "NAME", "AUTH", "JUNK", "APPL", "NAME", "JUNK", "SSND"], readback=True, no_ffprobe_text=True)
    # E1: under Remove the primary takes every unedited field it does not hold, the value the reader shows now, from any tag; a field nobody edited does not change
    front_artist = id3v2_3_tag([("TPE1", b"Front")], 300)
    v1_title = id3v1_tag(b"V1 Title", b"")[:63] + bytes(30 + 4 + 28) + bytes([0, 0, 255])
    add("e1-front-chunk-text", "AIFF", [C, name(b"Text"), tag([("TIT2", b"Chunk Title")]), S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_ALBUM, "L")], front=front_artist, text="dropped", infos=0,
        ids=["COMM", "SSND"], front_frames={"TIT2": "Chunk Title", "TPE1": "Front", "TALB": "L"}, reads={FIELD_TITLE: "Chunk Title", FIELD_ARTIST: "Front", FIELD_ALBUM: "L"})
    add("e1-v1-into-chunk", "AIFF", [C, tag([("TPE1", b"A")]), S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_ALBUM, "L")], v1=v1_title, v1_gone=True, ids=["COMM", "ID3 ", "SSND"],
        id3={"TALB": "L", "TIT2": "V1 Title", "TPE1": "A"}, reads={FIELD_TITLE: "V1 Title", FIELD_ARTIST: "A"})
    add("e1-v1-into-front", "AIFF", [C, S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_ALBUM, "L")], front=front_artist, v1=v1_title, v1_gone=True, ids=["COMM", "SSND"],
        front_frames={"TIT2": "V1 Title", "TPE1": "Front", "TALB": "L"}, reads={FIELD_TITLE: "V1 Title"})
    add("e1-v1-into-text", "AIFF", [C, ("AUTH", b"a"), J(100), S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_ARTIST, "b")], v1=v1_title, v1_gone=True, strategy=2, text="func", full=True,
        text_edits={FIELD_ARTIST: "b", FIELD_TITLE: "V1 Title"}, ids=["COMM", "AUTH", "NAME", "JUNK", "SSND"], reads={FIELD_TITLE: "V1 Title", FIELD_ARTIST: "b"})
    add("e1-v1-beyond-text", "AIFF", [C, name(b"n"), J(100), S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, "New")], v1=id3v1_tag(b"", b""), v1_gone=True, text="dropped",
        ids=["COMM", "JUNK", "ID3 ", "SSND"], id3={"TIT2": "New", "TALB": "Old Album"}, id3_comment="Old comment", reads={FIELD_TITLE: "New", FIELD_ALBUM: "Old Album", FIELD_COMMENT: "Old comment"})
    add("e1-removal-keeps-others", "AIFF", [C, S], {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_ARTIST, None)], v1=v1_title, v1_gone=True, ids=["COMM", "NAME", "JUNK", "SSND"],
        reads={FIELD_TITLE: "V1 Title", FIELD_ARTIST: ""})
    add("e1-second-chunk-stays", "AIFF", [C, name(b"nameZ9"), ("ANNO", b"note"), ("id3 ", id3v2_3_tag([("TPE1", b"id3artist")], 200)), tag([("TIT2", b"id3title")]), S], {OPT_SECONDARY: SECONDARY_REMOVE},
        [(FIELD_ALBUM, "L")], text="dropped", ids=["COMM", "id3 ", "ID3 ", "SSND"], second_id3_same=True, info_has=["second ID3"], reads={FIELD_TITLE: "id3title", FIELD_ARTIST: "id3artist", FIELD_COMMENT: "note", FIELD_ALBUM: "L"})
    add("e1-leave-moves-nothing", "AIFF", [C, tag([("TPE1", b"A")]), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_ALBUM, "L")], v1=v1_title, ids=["COMM", "ID3 ", "SSND"], id3={"TALB": "L", "TPE1": "A"},
        chunk_lacks=[b"TIT2"], reads={FIELD_TITLE: "V1 Title"})
    add("e1-sync-moves-nothing", "AIFF", [C, tag([("TPE1", b"A")]), S], {}, [(FIELD_ALBUM, "L")], v1=v1_title, ids=["COMM", "ID3 ", "SSND"], id3={"TALB": "L", "TPE1": "A"}, chunk_lacks=[b"TIT2"],
        reads={FIELD_TITLE: "V1 Title"})
    # E2: "" in the text chunks acts as a removal: no empty chunk, the field reads empty, as the primary and as a secondary
    add("e2-comment-both", "AIFF", [C, COMT(b"c"), ("ANNO", b"a"), S], {}, [(FIELD_COMMENT, "")], text="func", full=True, ids=["COMM", "SSND"], readback=True, reads={FIELD_COMMENT: ""}, twice_same=True)
    add("e2-two-anno", "AIFF", [C, ("ANNO", b"a"), ("ANNO", b"b"), S], {}, [(FIELD_COMMENT, "")], text="func", full=True, ids=["COMM", "SSND"], reads={FIELD_COMMENT: ""})
    add("e2-empty-anno", "AIFF", [C, ("ANNO", b""), S], {}, [(FIELD_COMMENT, "")], text="func", full=True, ids=["COMM", "SSND"], reads={FIELD_COMMENT: ""}, twice_same=True)
    add("e2-title-further", "AIFF", [C, name(b"One"), name(b"Two"), ("AUTH", b"a"), S], {}, [(FIELD_TITLE, "")], text="func", full=True, infos=1, reads={FIELD_TITLE: "", FIELD_ARTIST: "a"}, twice_same=True)
    add("e2-further-run", "AIFF", [C, name(b"One"), ("APPL", b"xy"), name(b"Two"), ("ANNO", b"n"), S], {}, [(FIELD_TITLE, "")], text="func", full=True, infos=1, ids=["COMM", "APPL", "ANNO", "SSND"],
        reads={FIELD_TITLE: "", FIELD_COMMENT: "n"}, no_ffprobe_text=True)
    add("e2-no-tags", "AIFF", [C, S], {}, [(FIELD_TITLE, "")], text="unchanged", infos=1, info_has=["nothing to remove"], ids=["COMM", "SSND"], reads={FIELD_TITLE: ""})
    add("e2-beside-a-value", "AIFF", [C, S], {}, [(FIELD_TITLE, ""), (FIELD_ARTIST, "a")], text="func", full=True, ids=["COMM", "AUTH", "JUNK", "SSND"], reads={FIELD_TITLE: "", FIELD_ARTIST: "a"})
    add("e2-secondary", "AIFF", [C, name(b"x"), ("ANNO", b"a"), J(40), tag([("TIT2", b"Id3"), ("TALB", b"Alb")]), S], {}, [(FIELD_COMMENT, "")], text="func-sec", infos=0, id3={"TIT2": "Id3", "TALB": "Alb"},
        reads={FIELD_COMMENT: "", FIELD_TITLE: "Id3"})
    add("e2-id3-primary-as-before", "AIFF", [C, name(b"x"), tag([("TIT2", b"Id3")]), S], {}, [(FIELD_TITLE, "")], text="func-sec", infos=0, ids=["COMM", "ID3 ", "SSND"], reads={FIELD_TITLE: ""})
    # E3: a removed field that still reads gives one warning naming it; it does not fire when the field reads empty
    src = [C, name(b"x"), J(50), tag([("TIT2", b"Tag")]), S]
    add("e3-leave-existing-primary", "AIFF", src, {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, None)], text="unchanged", id3={}, id3_absent=["TIT2"], warn_once="title", reads={FIELD_TITLE: "x"})
    add("e3-sync-reads-empty", "AIFF", src, {}, [(FIELD_TITLE, None)], text="func-sec", id3={}, id3_absent=["TIT2"], no_warn="still", reads={FIELD_TITLE: ""})
    add("e3-remove-reads-empty", "AIFF", src, {OPT_SECONDARY: SECONDARY_REMOVE}, [(FIELD_TITLE, None)], text="dropped", id3={}, id3_absent=["TIT2"], no_warn="still", reads={FIELD_TITLE: ""})
    add("e3-v1-leave", "AIFF", [C, name(b"x"), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, None)], v1=v1_title, text="func", full=True, warn_once="title", reads={FIELD_TITLE: "V1 Title"})
    add("e3-v1-sync", "AIFF", [C, name(b"x"), S], {}, [(FIELD_TITLE, None)], v1=v1_title, text="func", full=True, no_warn="still", reads={FIELD_TITLE: ""})
    add("e3-once-with-two-holders", "AIFF", [C, name(b"x"), tag([("TIT2", b"Tag")]), tag([("TIT2", b"Second")]), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, None)], text="unchanged", warn_once="title",
        second_id3_same=True)
    add("e3-empty-text-primary-v1-leave", "AIFF", [C, name(b"x"), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_TITLE, "")], v1=v1_title, text="func", full=True, warn_once="title", reads={FIELD_TITLE: "V1 Title"})
    # E4: an info with the count when a rewrite of an ID3 chunk loses bytes behind the tag and any of them is not zero; zero bytes stay silent
    plain = id3v2_3_tag([("TIT2", b"Old")], 200)
    add("e4-behind", "AIFF", [C, ("ID3 ", plain + b"KEEPME!!"), S], {}, [(FIELD_TITLE, "New")], infos=1, info_has=["8 bytes"], id3={"TIT2": "New"}, ids=["COMM", "ID3 ", "SSND"])
    add("e4-zeros", "AIFF", [C, ("ID3 ", plain + bytes(8)), S], {}, [(FIELD_TITLE, "New")], infos=0, id3={"TIT2": "New"}, ids=["COMM", "ID3 ", "SSND"])
    add("e4-not-rewritten", "AIFF", [C, ("ID3 ", plain + b"KEEPME!!"), S], {OPT_SECONDARY: SECONDARY_LEAVE}, [(FIELD_ALBUM, "L")], front=True, infos=0, front_frames={"TALB": "L"}, ids=["COMM", "ID3 ", "SSND"], form_same=True)
    # F1: a value is taken only from a tag the save drops; a field read from a tag that stays is left alone (the tag the reader reads from: its own precedence)
    remove = {OPT_SECONDARY: SECONDARY_REMOVE}
    add("f1-ape-album", "AIFF", [C, name(b"Old"), J(100), S], remove, [(FIELD_TITLE, "New")], v1=ape_tag({"Album": "Ape album"}), tail_same=True, strategy=1, text="func", full=True,
        ids=["COMM", "NAME", "JUNK", "SSND"], ape={"Album": "Ape album"}, reads={FIELD_TITLE: "New", FIELD_ALBUM: "Ape album"})
    add("f1-ape-track", "AIFF", [C, name(b"Old"), J(100), S], remove, [(FIELD_TITLE, "New")], v1=ape_tag({"Track": "1/2/3"}), tail_same=True, strategy=1, text="func", full=True,
        ids=["COMM", "NAME", "JUNK", "SSND"], ape={"Track": "1/2/3"}, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "2/3"})
    add("f1-second-chunk-trck", "AIFF", [C, tag([("TIT2", b"Old")]), tag([("TRCK", b"1/2/3")]), S], remove, [(FIELD_TITLE, "New")], ids=["COMM", "ID3 ", "ID3 ", "SSND"], id3={"TIT2": "New"}, chunk_lacks=[b"TRCK"],
        second_id3_same=True, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "2/3"})
    v1_two = id3v1_tag(b"V1 Title", b"V1 Artist")[:63] + bytes(30 + 4 + 28) + bytes([0, 0, 255])
    add("f1-v1-still-moves", "AIFF", [C, S], remove, [(FIELD_ALBUM, None)], v1=v1_two, v1_gone=True, ids=["COMM", "NAME", "AUTH", "JUNK", "SSND"], reads={FIELD_TITLE: "V1 Title", FIELD_ARTIST: "V1 Artist"})
    # F2: an unedited value the primary cannot take is left out with a warning naming the field; a value that is set keeps refusing
    add("f2-trck-three-parts", "AIFF", [C, tag([("TRCK", b"1/2/3"), ("TPOS", b"4/5/6")]), S], remove, [(FIELD_ALBUM, "L")], front=front_artist, ids=["COMM", "SSND"], front_frames={"TRCK": "1", "TPOS": "4", "TALB": "L"},
        warn_count={"tracktotal": 1, "disctotal": 1}, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "", FIELD_DISC: "4", FIELD_DISC_TOTAL: ""})
    latin1 = {OPT_SECONDARY: SECONDARY_REMOVE, OPT_ID3V2_ENCODING: ID3V2_LATIN1}
    cjk_chunk = ("ID3 ", id3v2_3_raw([(b"TIT2", b"\0x"), TALB_CJK], 200))
    add("f2-latin1-cjk", "AIFF", [C, cjk_chunk, S], latin1, [(FIELD_COMPOSER, "L")], front=front_artist, ids=["COMM", "SSND"], front_frames={"TIT2": "x", "TCOM": "L", "TPE1": "Front"}, front_absent=["TALB"],
        warn_count={"album": 1}, reads={FIELD_ALBUM: "", FIELD_TITLE: "x"})
    add("f2-set-value-refused", "AIFF", [C, cjk_chunk, S], latin1, [(FIELD_ALBUM, CJK)], front=front_artist, status="refused", refused_status=-211)
    add("f2-set-total-refused", "AIFF", [C, cjk_chunk, S], remove, [(FIELD_TRACK_TOTAL, "2/3")], front=front_artist, status="refused", refused_status=-300)
    # F3: "" that still reads gives one warning; no new ID3 chunk only for "", a new chunk holds no empty frames, an existing chunk keeps the empty frame
    leave = {OPT_SECONDARY: SECONDARY_LEAVE}
    add("f3-leave-new-chunk", "AIFF", [C, name(b"One"), ("AUTH", b"a"), S], leave, [(FIELD_TITLE, ""), (FIELD_ALBUM, "x")], text="unchanged", ids=["COMM", "NAME", "AUTH", "ID3 ", "SSND"], id3={"TALB": "x", "TPE1": "a"}, id3_absent=["TIT2"],
        warn_once="title", reads={FIELD_TITLE: "One", FIELD_ALBUM: "x"})
    add("f3-leave-existing-chunk", "AIFF", [C, name(b"One"), J(50), tag([("TIT2", b"Id3")]), S], leave, [(FIELD_TITLE, "")], text="unchanged", chunk_has=[b"TIT2"], warn_once="title", reads={FIELD_TITLE: "One"})
    add("f3-bare-file", "AIFF", [C, S], {}, [(FIELD_TITLE, ""), (FIELD_ALBUM, "")], text="unchanged", ids=["COMM", "SSND"], form_same=True, infos=1, info_has=["nothing to remove"], no_warn="still", strategy=0, reads={FIELD_TITLE: "", FIELD_ALBUM: ""})
    add("f3-new-chunk-no-empty-frame", "AIFF", [C, S], remove, [(FIELD_TITLE, "")], v1=id3v1_tag(b"V1 Title", b""), v1_gone=True, ids=["COMM", "ID3 ", "SSND"], id3={"TALB": "Old Album"}, chunk_lacks=[b"TIT2"], reads={FIELD_TITLE: "", FIELD_ALBUM: "Old Album"})
    add("f3-existing-chunk-keeps-frame", "AIFF", [C, tag([("TPE1", b"a")]), S], {}, [(FIELD_TITLE, "")], ids=["COMM", "ID3 ", "SSND"], chunk_has=[b"TIT2"], reads={FIELD_TITLE: "", FIELD_ARTIST: "a"})
    # G2: "" on a field the primary holds in more frames: one warning naming the field, the field reads the other frame, the first frame is empty
    two_comm = ("ID3 ", id3v2_3_raw([(b"COMM", b"\0eng\0Main"), (b"COMM", b"\0deu\0Other")], 200))
    two_title = ("ID3 ", id3v2_3_raw([(b"TIT2", b"\0First"), (b"TIT2", b"\0Second")], 200))
    add("g2-title", "AIFF", [C, two_title, S], {}, [(FIELD_TITLE, "")], ids=["COMM", "ID3 ", "SSND"], warn_count={"title": 1}, reads={FIELD_TITLE: "Second"})
    add("g2-comment-leave", "AIFF", [C, two_comm, S], leave, [(FIELD_COMMENT, "")], ids=["COMM", "ID3 ", "SSND"], warn_count={"comment": 1}, reads={FIELD_COMMENT: "Other"})
    add("g2-title-front", "AIFF", [C, S], remove, [(FIELD_TITLE, "")], front=id3v2_3_raw([(b"TIT2", b"\0First"), (b"TIT2", b"\0Second")], 300), ids=["COMM", "SSND"],
        warn_count={"title": 1}, reads={FIELD_TITLE: "Second"})
    # G3: Year "" on a full TDRC empties the frame: Year and Date read empty (the tag is ID3v2.4, the frame size below 128 is its synchsafe size too)
    tdrc = bytearray(id3v2_3_raw([(b"TDRC", b"\x032001-02-03")], 200))
    tdrc[3] = 4
    add("g3-year-empty", "AIFF", [C, ("ID3 ", bytes(tdrc)), S], {}, [(FIELD_YEAR, "")], ids=["COMM", "ID3 ", "SSND"], reads={FIELD_YEAR: "", FIELD_DATE: ""})
    add("g3-year-set", "AIFF", [C, ("ID3 ", bytes(tdrc)), S], {}, [(FIELD_YEAR, "1999")], ids=["COMM", "ID3 ", "SSND"], reads={FIELD_YEAR: "1999", FIELD_DATE: "1999-02-03"})
    # I3: a set number with a slash reads as set: the total of a dropped tag is not taken
    numbers = [C, tag([("TRCK", b"3/9"), ("TPOS", b"1/3")]), S]
    add("i3-track", "AIFF", numbers, remove, [(FIELD_TRACK, "5/12")], front=front_artist, front_frames={"TRCK": "5/12", "TPOS": "1/3"}, reads={FIELD_TRACK: "5", FIELD_TRACK_TOTAL: "12"})
    add("i3-track-no-total", "AIFF", numbers, remove, [(FIELD_TRACK, "5/")], front=front_artist, front_frames={"TRCK": "5"}, reads={FIELD_TRACK: "5", FIELD_TRACK_TOTAL: ""})
    add("i3-disc", "AIFF", numbers, remove, [(FIELD_DISC, "2/7")], front=front_artist, front_frames={"TRCK": "3/9", "TPOS": "2/7"}, reads={FIELD_DISC: "2", FIELD_DISC_TOTAL: "7"})
    return out


def aiff_split_check(form, name):
    """Problems with the sizes of a FORM: the size field says 'file length - 8' (the tags around it cut away) and the chunks end exactly there."""
    problems = []
    parsed = parse_aiff(form)
    if parsed["declared"] != len(form) - 8:
        problems.append("form size %d, %d expected (length %d - 8)" % (parsed["declared"], len(form) - 8, len(form)))
    if not parsed["tiles"]:
        problems.append("the chunks do not end exactly at the end of the form")
    return problems


def selftest_write_aiff(api, ag4_api, work):
    """The AIFF saves: sources built here, saved through the C API on copies, checked against apply_aiff_text_edits, the form-size definition, ffprobe
    and mutagen.  Returns (rows, failures)."""
    import shutil
    from ctypes import byref, c_void_p, sizeof
    try:
        from mutagen.aiff import AIFF
        from mutagen.id3 import ID3
    except ImportError:
        AIFF = ID3 = None
        print("FAIL mutagen (AIFF): not installed for this interpreter (the ID3 chunk checks need it)")
        return [("mutagen", "FAIL", ["mutagen is not installed for this interpreter"], "")], 1
    forms = os.path.join(work, "aiff-forms")
    os.mkdir(forms)
    rows, failures = [], 0
    v1_tag = id3v1_tag(b"Old Title", b"Old Artist")
    # the rule of the runs itself: the NAME behind the APPL is further, also with another field edited
    runs, further = aiff_runs([("COMM", b""), ("NAME", b"a"), ("APPL", b"xy"), ("NAME", b"b"), ("ANNO", b"n")])
    if runs != [[1], [4]] or further != {3}:
        rows.append(("aiff-runs", "FAIL", ["runs %r, further %r" % (runs, further)], ""))
        failures += 1

    def read_fields(path, numbers):
        handle = c_void_p()
        if api.open(path.encode("utf-8"), None, byref(handle), None) not in (0, 1):
            return None
        values = {n: api._string(api.field, handle, n) or "" for n in numbers}
        api.close(handle)
        return values

    for name, kind, chunks, front, v1, config, edits, want in aiff_scenarios():
        problems = []
        target = os.path.join(work, name + ".aiff")
        form_before = build_aiff(chunks, kind)
        front_bytes = front if isinstance(front, bytes) else (id3v2_front(400, b"Old Title", b"Old Artist") if front else b"")
        back_bytes = v1 if isinstance(v1, bytes) else (v1_tag if v1 else b"")
        raw_before = front_bytes + form_before + back_bytes
        with open(target, "wb") as f:
            f.write(raw_before)
        probe_target = target
        if front or v1:
            probe_target = os.path.join(forms, name + ".aiff")
            with open(probe_target, "wb") as f:
                f.write(form_before)
        before_stream, before_probe = stream_of(probe_target)
        if before_stream is None:
            problems.append("ffprobe cannot read the source: " + (before_probe.splitlines()[-1] if before_probe else "failed"))
        listing = set(os.listdir(work))   # the files that exist before the save; anything new afterwards is left behind
        cfg = api.config_with(config) if config else None
        opts = ag4_api.CallOptions(struct_size=sizeof(ag4_api.CallOptions), reserved=0, config=cfg.value if cfg else None)
        handle = c_void_p()
        status = api.open(target.encode("utf-8"), byref(opts), byref(handle), None)
        if status not in (0, 1):
            rows.append((name, "FAIL", ["ag4_open %d" % status], ""))
            failures += 1
            continue
        for number, value in edits:
            err = c_void_p()
            s = api.remove_field(handle, number, byref(err)) if value is None else api.set_field(handle, number, value.encode("utf-8"), byref(err))
            if s != 0:
                problems.append("field %d: status %d %s" % (number, s, api.error_text(err)))
        report = ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))
        err = c_void_p()
        save = api.save_changes(handle, None, byref(report), byref(err))
        message = api.error_text(err) if save not in (0, 1) else ""
        messages = (api._string(api.save_messages, handle) or "").splitlines()
        api.close(handle)
        raw_after = open(target, "rb").read()
        leftovers = sorted(set(os.listdir(work)) - listing)
        if leftovers:
            problems.append("files left behind: %r" % leftovers)
        if want.get("status") == "refused":
            if save != want.get("refused_status", -109):
                problems.append("the save gave %d, %d was expected" % (save, want.get("refused_status", -109)))
            if raw_after != raw_before:
                problems.append("the refused save changed the file")
            rows.append((name, "FAIL" if problems else "PASS", problems, "refused (%d)" % save))
            failures += 1 if problems else 0
            continue
        if save not in (0, 1):
            problems.append("the save failed: %d %s" % (save, message.strip()))
            rows.append((name, "FAIL", problems, ""))
            failures += 1
            continue
        front_b, form_b, back_b = split_aiff(raw_before, front, v1)
        front_a, form_a, back_a = split_aiff(raw_after, front, False if want.get("v1_gone") else v1)
        pb, pa = parse_aiff(form_b), parse_aiff(form_a)
        problems += aiff_split_check(form_a, name)
        if front:
            if len(front_a) + len(form_a) + len(back_a) != len(raw_after):
                problems.append("tags and form do not make up the file")
        if front or v1:
            with open(probe_target, "wb") as f:
                f.write(form_a)
        # what the text chunks must be: the reference (A5 to A13, C1)
        padding = config.get(OPT_PADDING_RIFF, 4096)
        edit_map = want.get("text_edits") or dict(edits)
        mode = want.get("text")
        expected = None
        if mode in ("func", "func-sec", "func-new"):
            expected = apply_aiff_text_edits(pb["chunks"], edit_map, padding=padding, always_rebuild=config.get(OPT_WRITE) == WRITE_REBUILD,
                                             secondary=mode != "func", new_primary=mode == "func-new")
            expected_chunks = expected["chunks"]
            strategy = want.get("strategy") or (1 if expected["in_place"] else 2)
        elif mode == "unchanged":
            expected_chunks = [c for c in pb["chunks"] if c[0] in AIFF_TEXT_CHUNKS]
            strategy = want.get("strategy")
        elif mode == "dropped":
            expected = apply_aiff_text_edits(pb["chunks"], edit_map, drop_all=True)
            expected_chunks = expected["chunks"]
            strategy = want.get("strategy")
        else:
            expected_chunks, strategy = None, want.get("strategy")
        if strategy is not None and report.strategy != strategy:
            problems.append("strategy %d, %d expected" % (report.strategy, strategy))
        if want.get("full"):
            if form_a != build_aiff(expected_chunks, kind):
                problems.append("chunks %r differ from the reference %r" % ([(c, len(p)) for c, p in pa["chunks"]], [(c, len(p)) for c, p in expected_chunks]))
        elif mode in ("func", "func-sec", "func-new", "unchanged", "dropped"):
            got = [c for c in pa["chunks"] if c[0] in AIFF_TEXT_CHUNKS]
            wanted = [c for c in expected_chunks if c[0] in AIFF_TEXT_CHUNKS]
            if got != wanted:
                problems.append("text chunks %r != %r" % ([(c, p[:12]) for c, p in got], [(c, p[:12]) for c, p in wanted]))
        if "tag_layout" in want:
            (first, last), changes = want["tag_layout"]
            run, _unchanged = apply_aiff_text_changes(pb["chunks"][first:last + 1], changes, 0)
            planned = plan_aiff_tags(build_aiff(pb["chunks"], kind), [((first, last), aiff_run_bytes(run))], padding=padding, window_p5=False)
            if form_a != planned:
                problems.append("the form (%d bytes) differs from plan_aiff_tags (%d bytes)" % (len(form_a), len(planned)))
        if "ids" in want and [c for c, _ in pa["chunks"]] != want["ids"]:
            problems.append("chunks %r != %r" % ([c for c, _ in pa["chunks"]], want["ids"]))
        # the chunks the writer does not own (SSND, COMM, FVER, MARK, APPL, a filler in front ...) are copied byte for byte; JUNK and the filler may change
        owned = AIFF_TEXT_CHUNKS + ("ID3 ", "id3 ") + AIFF_ROOM
        un_b = [c for c in pb["chunks"] if c[0] not in owned]
        un_a = [c for c in pa["chunks"] if c[0] not in owned]
        if un_a != un_b:
            problems.append("a chunk the writer does not own changed: %r != %r" % ([c for c, _ in un_a], [c for c, _ in un_b]))
        ssnd_b = [p for c, p in pb["chunks"] if c == "SSND"]
        ssnd_a = [p for c, p in pa["chunks"] if c == "SSND"]
        if ssnd_a != ssnd_b or not ssnd_a:
            problems.append("SSND is not byte-identical")
        if pa["kind"] != kind:
            problems.append("form type %s, %s expected" % (pa["kind"], kind))
        # tags around the form (A11, K1)
        if front:
            frames, _ = parse_id3v2_3(front_a)
            for frame, text in (want.get("front_frames") or {}).items():
                if frames.get(frame) != text:
                    problems.append("front tag %s %r != %r" % (frame, frames.get(frame), text[:20]))
            for frame in want.get("front_absent", []):
                if frame in frames:
                    problems.append("the front tag holds %s" % frame)
            if want.get("front_len") == "same" and len(front_a) != len(front_b):
                problems.append("the front tag changed its length: %d -> %d" % (len(front_b), len(front_a)))
            if want.get("front_len") == "grown" and len(front_a) <= len(front_b):
                problems.append("the front tag did not grow: %d -> %d" % (len(front_b), len(front_a)))
            if front_a[0:3] != b"ID3" or form_start(front_a) != len(front_a):
                problems.append("the front tag is not an ID3v2 tag of its own size")
            if ID3 is not None:
                try:
                    tag = ID3(target)
                    for frame, text in (want.get("front_frames") or {}).items():
                        if frame == "COMM":
                            if text not in [str(c.text[0]) for c in tag.getall("COMM")]:
                                problems.append("mutagen COMM lacks the comment")
                        elif tag.get(frame) is None or str(tag.get(frame).text[0]) != text:
                            problems.append("mutagen %s %r != %r" % (frame, None if tag.get(frame) is None else str(tag.get(frame).text[0]), text))
                except Exception as exc:  # noqa: BLE001
                    problems.append("mutagen (front tag): %s" % exc)
        if want.get("form_same") and form_a != form_b:
            problems.append("the form was changed")
        if v1 and want.get("v1_gone"):
            if back_a or b"TAG" == raw_after[-128:-125]:
                problems.append("the ID3v1 tag is still behind the form")
        elif want.get("tail_same"):
            if back_a != back_b:
                problems.append("the tag behind the form changed")
            if "ape" in want:
                from mutagen.apev2 import APEv2
                got = {k: str(v) for k, v in APEv2(target).items()}
                if got != want["ape"]:
                    problems.append("mutagen APE %r != %r" % (got, want["ape"]))
        elif v1:
            got = decode_id3v1(back_a)
            if got is None:
                problems.append("no ID3v1 tag behind the form: %d bytes" % len(back_a))
            else:
                for key, value in (want.get("v1_expect") or {}).items():
                    if got[key] != value:
                        problems.append("ID3v1 %s %r != %r" % (key, got[key], value))
        # the ID3 chunk: the frames mutagen reads, the second chunk copied
        id3_chunks = [(i, p) for i, (c, p) in enumerate(pa["chunks"]) if c in ("ID3 ", "id3 ")]
        if want.get("second_id3_same"):
            old_second = [p for c, p in pb["chunks"] if c in ("ID3 ", "id3 ")][1:]
            new_second = [p for c, p in pa["chunks"] if c in ("ID3 ", "id3 ")][1:]
            if old_second != new_second:
                problems.append("the second ID3 chunk was changed")
        for word in want.get("chunk_lacks", []):
            if id3_chunks and word in id3_chunks[0][1]:
                problems.append("the first ID3 chunk holds %r" % word)
        for word in want.get("chunk_has", []):
            if not id3_chunks or word not in id3_chunks[0][1]:
                problems.append("the first ID3 chunk lacks %r" % word)
        if want.get("id3") is not None or want.get("id3_comment") is not None:
            if not id3_chunks:
                problems.append("no ID3 chunk in the saved file")
            else:
                if AIFF is not None:
                    try:
                        tags = AIFF(target).tags
                        for frame, text in (want.get("id3") or {}).items():
                            got = tags.get(frame) if tags is not None else None
                            if got is None or str(got.text[0]) != text:
                                problems.append("mutagen %s %r != %r" % (frame, None if got is None else str(got.text[0]), text))
                        for frame in want.get("id3_absent", []):
                            if tags is not None and tags.get(frame) is not None:
                                problems.append("mutagen has %s, which must not be there" % frame)
                        if want.get("id3_comment") is not None:
                            comms = [str(c.text[0]) for c in tags.getall("COMM")] if tags is not None else []
                            if want["id3_comment"] not in comms:
                                problems.append("mutagen COMM lacks the comment, has %r" % comms)
                    except Exception as exc:  # noqa: BLE001
                        problems.append("mutagen: %s" % exc)
        # ffprobe: the stream as before; the text where no ID3 chunk and no tag around the form holds it (it shows the last NAME/ANNO, not COMT)
        if before_stream is not None:
            after_stream, probe = stream_of(probe_target)
            if after_stream is None:
                problems.append("ffprobe cannot read the saved file: " + probe.splitlines()[-1])
            else:
                if after_stream != before_stream:
                    problems.append("ffprobe stream %r != %r" % (after_stream, before_stream))
                if not id3_chunks and not want.get("no_ffprobe_text"):
                    tags = {k.lower(): v for k, v in probe["format"].get("tags", {}).items()}
                    for key, value in aiff_ffprobe_tags(pa).items():
                        if tags.get(key) != value:
                            problems.append("ffprobe %s %r != %r" % (key, tags.get(key), value))
                    for key in ("title", "author", "copyright", "comment"):
                        if key in tags and key not in aiff_ffprobe_tags(pa):
                            problems.append("ffprobe shows %s %r, no chunk holds it" % (key, tags[key]))
        # mutagen can open the file (it fails on a filler in front of COMM: tested, a tool limit)
        if AIFF is not None and not want.get("no_mutagen"):
            try:
                AIFF(probe_target)
            except Exception as exc:  # noqa: BLE001
                problems.append("mutagen cannot open it: %s" % exc)
        # a written value is the value read back (spec 4.1), against the reference's own reading of the saved chunks
        if want.get("readback"):
            handle = c_void_p()
            if api.open(target.encode("utf-8"), None, byref(handle), None) in (0, 1):
                reference = aiff_values(pa)
                for number in (FIELD_TITLE, FIELD_ARTIST, FIELD_COPYRIGHT, FIELD_COMMENT):
                    got = api._string(api.field, handle, number) or ""
                    if got != reference.get(number, ""):
                        problems.append("read back field %d %r != the reference %r" % (number, got, reference.get(number, "")))
                api.close(handle)
            else:
                problems.append("the saved file cannot be opened")
        # what the file reads through the C API; a second save of the same edits changes nothing (E1, E2)
        if want.get("reads"):
            values = read_fields(target, list(want["reads"]))
            if values != want["reads"]:
                problems.append("read %r != %r" % (values, want["reads"]))
        if want.get("twice_same"):
            handle = c_void_p()
            api.open(target.encode("utf-8"), byref(opts), byref(handle), None)
            for number, value in edits:
                err = c_void_p()
                s = api.remove_field(handle, number, byref(err)) if value is None else api.set_field(handle, number, value.encode("utf-8"), byref(err))
            err = c_void_p()
            api.save_changes(handle, None, byref(ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))), byref(err))
            api.close(handle)
            if open(target, "rb").read() != raw_after:
                problems.append("a second save changed the file")
        # the messages (A8, A13, B2: infos; E3, A5: warnings that name the field; E4: an info with the count)
        infos = [m for m in messages if m.startswith("info")]
        warnings = [m for m in messages if m.startswith("warning")]
        if "infos" in want:
            wanted_infos = want["infos"]
            if expected is not None and mode in ("func", "func-sec", "func-new", "dropped") and expected["infos"] != wanted_infos:
                problems.append("the reference gives %d infos, the scenario pins %d" % (expected["infos"], wanted_infos))
        elif expected is not None and mode == "func" and want.get("full"):
            wanted_infos = expected["infos"] + (1 if want.get("tail_same") else 0)   # the reference alone says how many; a tag behind the form gets "the APE tag was not changed"
        else:
            wanted_infos = None
        if wanted_infos is not None and len(infos) != wanted_infos:
            problems.append("%d infos, exactly %d expected: %r" % (len(infos), wanted_infos, messages))
        for word in want.get("warn", []):
            if not any(word in w.lower() for w in warnings):
                problems.append("no warning names %r: %r" % (word, messages))
        if "warn_once" in want and sum(1 for w in warnings if "still holds " + want["warn_once"] in w.lower()) != 1:
            problems.append("not exactly one warning names %r: %r" % (want["warn_once"], messages))
        if "no_warn" in want and any(want["no_warn"] in w.lower() for w in warnings):
            problems.append("a warning holds %r: %r" % (want["no_warn"], messages))
        for word, count in want.get("warn_count", {}).items():
            if sum(1 for w in warnings if word in w.lower()) != count:
                problems.append("not %d warnings name %r: %r" % (count, word, messages))
        for word in want.get("info_has", []):
            if not any(word in i for i in infos):
                problems.append("no info holds %r: %r" % (word, messages))
        note = "%s, %d -> %d bytes, chunks %s" % ({0: "none", 1: "in place", 2: "rebuild"}.get(report.strategy), len(raw_before), len(raw_after),
                                                  ",".join(c.strip() for c, _ in pa["chunks"]))
        rows.append((name, "FAIL" if problems else "PASS", problems, note))
        failures += 1 if problems else 0
    return rows, failures


def wav_decision_scenarios():
    """The WAV saves of F1 to F3, G2, G3 and of I3.  Each: name, file bytes, has a front tag, config, edits, expectations: ids (the chunks of the form), reads {field: value through the C API}, same_size, front_frames, front_absent,
    id3 {frame: text mutagen reads from the first id3 chunk}, chunk_lacks, chunk_has (bytes of the first id3 chunk), second_id3_same, ape {key: value mutagen reads}, warn_once (the word behind "still holds"), warn_count {word: warnings holding it},
    refused_status."""
    fmt = chunk_bytes(b"fmt ", struct.pack("<HHIIHH", 1, 1, 8000, 16000, 2, 16))
    data = chunk_bytes(b"data", pcm_data(False))
    def form(*chunks):
        content = b"WAVE" + b"".join(chunks)
        return b"RIFF" + struct.pack("<I", len(content)) + content
    id3 = lambda frames: chunk_bytes(b"id3 ", id3v2_3_tag(frames, 200))   # noqa: E731
    remove, leave = {OPT_SECONDARY: SECONDARY_REMOVE}, {OPT_SECONDARY: SECONDARY_LEAVE}
    latin1 = {OPT_SECONDARY: SECONDARY_REMOVE, OPT_ID3V2_ENCODING: ID3V2_LATIN1}
    front_artist = id3v2_3_tag([("TPE1", b"Front")], 300)
    title_info = build_wav("RIFF", [("INAM", b"Old")], 200)
    ids = ["fmt ", "LIST", "JUNK", "data"]
    cjk = chunk_bytes(b"id3 ", id3v2_3_raw([(b"TIT2", b"\0x"), TALB_CJK], 200))
    numbers = form(fmt, id3([("TRCK", b"3/9"), ("TPOS", b"1/3")]), data)
    g3_tag = bytearray(id3v2_3_raw([(b"TDRC", b"\x032001-02-03")], 200))
    g3_tag[3] = 4   # ID3v2.4: the frame size below 128 is its synchsafe size too
    g3_tag = bytes(g3_tag)
    return [
        # F1
        ("wav-f1-ape-album", title_info + ape_tag({"Album": "Ape album"}), False, remove, [(FIELD_TITLE, "New")], dict(ids=ids, same_size=True, ape={"Album": "Ape album"}, reads={FIELD_TITLE: "New", FIELD_ALBUM: "Ape album"})),
        ("wav-f1-ape-composer", title_info + ape_tag({"Composer": "Ape c"}), False, remove, [(FIELD_TITLE, "New")], dict(ids=ids, same_size=True, ape={"Composer": "Ape c"}, reads={FIELD_COMPOSER: "Ape c"})),
        ("wav-f1-ape-track", title_info + ape_tag({"Track": "1/2/3"}), False, remove, [(FIELD_TITLE, "New")], dict(ids=ids, same_size=True, ape={"Track": "1/2/3"}, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "2/3"})),
        ("wav-f1-second-id3", form(fmt, id3([("TIT2", b"Old")]), id3([("TRCK", b"1/2/3")]), data), False, remove, [(FIELD_TITLE, "New")],
         dict(ids=["fmt ", "id3 ", "id3 ", "data"], id3={"TIT2": "New"}, chunk_lacks=[b"TRCK"], second_id3_same=True, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "2/3"})),
        # F2
        ("wav-f2-trck-three", front_artist + form(fmt, id3([("TRCK", b"1/2/3"), ("TPOS", b"4/5/6")]), data), True, remove, [(FIELD_ALBUM, "L")],
         dict(ids=["fmt ", "data"], front_frames={"TRCK": "1", "TPOS": "4", "TALB": "L"}, warn_count={"tracktotal": 1, "disctotal": 1}, reads={FIELD_TRACK: "1", FIELD_TRACK_TOTAL: "", FIELD_DISC: "4", FIELD_DISC_TOTAL: ""})),
        ("wav-f2-latin1-cjk", front_artist + form(fmt, cjk, data), True, latin1, [(FIELD_COMPOSER, "L")],
         dict(ids=["fmt ", "data"], front_frames={"TIT2": "x", "TCOM": "L"}, front_absent=["TALB"], warn_count={"album": 1}, reads={FIELD_ALBUM: "", FIELD_TITLE: "x"})),
        ("wav-f2-set-refused", front_artist + form(fmt, cjk, data), True, latin1, [(FIELD_ALBUM, CJK)], dict(refused_status=-211)),
        # F3 (the warning; WAV's creation of a chunk is not changed)
        ("wav-f3-leave-new", form(fmt, info_list([("INAM", b"One")]), data), False, leave, [(FIELD_TITLE, ""), (FIELD_COMPOSER, "x")], dict(warn_once="title", id3={"TCOM": "x"}, reads={FIELD_TITLE: "One", FIELD_COMPOSER: "x"})),
        ("wav-f3-leave-existing", form(fmt, info_list([("INAM", b"One")]), id3([("TIT2", b"Id3")]), data), False, leave, [(FIELD_TITLE, "")], dict(warn_once="title", chunk_has=[b"TIT2"], reads={FIELD_TITLE: "One"})),
        ("wav-f3-chunk-as-ever", form(fmt, data), False, leave, [(FIELD_TITLE, ""), (FIELD_COMPOSER, "")], dict(ids=["fmt ", "id3 ", "data"], chunk_has=[b"TIT2", b"TCOM"], reads={FIELD_TITLE: "", FIELD_COMPOSER: ""})),
        # G2
        ("wav-g2-title", form(fmt, id3([("TIT2", b"First"), ("TIT2", b"Second")]), data), False, {}, [(FIELD_TITLE, "")], dict(ids=["fmt ", "id3 ", "data"], warn_count={"title": 1}, reads={FIELD_TITLE: "Second"})),
        ("wav-g2-comment-leave", form(fmt, chunk_bytes(b"id3 ", id3v2_3_raw([(b"COMM", b"\0eng\0Main"), (b"COMM", b"\0deu\0Other")], 200)), data), False, leave, [(FIELD_COMMENT, "")],
         dict(ids=["fmt ", "id3 ", "data"], warn_count={"comment": 1}, reads={FIELD_COMMENT: "Other"})),
        ("wav-g2-title-front", id3v2_3_raw([(b"TIT2", b"\0First"), (b"TIT2", b"\0Second")], 300) + form(fmt, data), True, remove, [(FIELD_TITLE, "")],
         dict(ids=["fmt ", "data"], warn_count={"title": 1}, reads={FIELD_TITLE: "Second"})),
        # G3
        ("wav-g3-year-empty", form(fmt, chunk_bytes(b"id3 ", g3_tag), data), False, {}, [(FIELD_YEAR, "")], dict(ids=["fmt ", "id3 ", "data"], reads={FIELD_YEAR: "", FIELD_DATE: ""})),
        ("wav-g3-year-set", form(fmt, chunk_bytes(b"id3 ", g3_tag), data), False, {}, [(FIELD_YEAR, "1999")], dict(ids=["fmt ", "id3 ", "data"], reads={FIELD_YEAR: "1999", FIELD_DATE: "1999-02-03"})),
        # I3
        ("wav-i3-track", front_artist + numbers, True, remove, [(FIELD_TRACK, "5/12")], dict(front_frames={"TRCK": "5/12", "TPOS": "1/3"}, reads={FIELD_TRACK: "5", FIELD_TRACK_TOTAL: "12"})),
        ("wav-i3-no-total", front_artist + numbers, True, remove, [(FIELD_TRACK, "5/")], dict(front_frames={"TRCK": "5"}, reads={FIELD_TRACK: "5", FIELD_TRACK_TOTAL: ""})),
        ("wav-i3-disc", front_artist + numbers, True, remove, [(FIELD_DISC, "2/7")], dict(front_frames={"TRCK": "3/9", "TPOS": "2/7"}, reads={FIELD_DISC: "2", FIELD_DISC_TOTAL: "7"})),
    ]


def selftest_write_wav_decisions(api, ag4_api, work):
    """The saves of wav_decision_scenarios on files built here, through the C API.  Returns (rows, failures)."""
    from ctypes import byref, c_void_p, sizeof
    from mutagen.apev2 import APEv2
    from mutagen.id3 import ID3
    from mutagen.wave import WAVE
    forms = os.path.join(work, "wav-decision-forms")
    os.mkdir(forms)
    rows, failures = [], 0
    for name, raw_before, front, config, edits, want in wav_decision_scenarios():
        problems = []
        target = os.path.join(work, name + ".wav")
        with open(target, "wb") as f:
            f.write(raw_before)
        probe_target = os.path.join(forms, name + ".wav")
        _, form_before, back_before = split_file(raw_before, front, True)
        with open(probe_target, "wb") as f:
            f.write(form_before)
        before_stream, _ = stream_of(probe_target)
        cfg = api.config_with(config)
        opts = ag4_api.CallOptions(struct_size=sizeof(ag4_api.CallOptions), reserved=0, config=cfg.value)
        handle = c_void_p()
        status = api.open(target.encode("utf-8"), byref(opts), byref(handle), None)
        if status not in (0, 1):
            rows.append((name, "FAIL", ["ag4_open %d" % status], ""))
            failures += 1
            continue
        for number, value in edits:
            err = c_void_p()
            s = api.remove_field(handle, number, byref(err)) if value is None else api.set_field(handle, number, value.encode("utf-8"), byref(err))
            if s != 0:
                problems.append("field %d: status %d %s" % (number, s, api.error_text(err)))
        report = ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))
        err = c_void_p()
        save = api.save_changes(handle, None, byref(report), byref(err))
        message = api.error_text(err) if save not in (0, 1) else ""
        messages = (api._string(api.save_messages, handle) or "").splitlines()
        api.close(handle)
        raw_after = open(target, "rb").read()
        if "refused_status" in want:
            if save != want["refused_status"]:
                problems.append("the save gave %d, %d was expected" % (save, want["refused_status"]))
            if raw_after != raw_before:
                problems.append("the refused save changed the file")
            rows.append((name, "FAIL" if problems else "PASS", problems, "refused (%d)" % save))
            failures += 1 if problems else 0
            continue
        if save not in (0, 1):
            rows.append((name, "FAIL", problems + ["the save failed: %d %s" % (save, message.strip())], ""))
            failures += 1
            continue
        front_after, form_after, back_after = split_file(raw_after, front, True)
        with open(probe_target, "wb") as f:
            f.write(form_after)
        sizes = form_sizes(form_after)
        if not sizes["right"]:
            problems.append("form sizes wrong: declared %#x, length %d" % (sizes["declared"], sizes["length"]))
        chunk_ids = [c[0] for c in sizes["chunks"]]
        if "ids" in want and chunk_ids != want["ids"]:
            problems.append("chunks %r != %r" % (chunk_ids, want["ids"]))
        if data_payload(form_after) != data_payload(form_before):
            problems.append("the data payload changed")
        if back_after != back_before and "ape" in want:
            problems.append("the APE tag changed")
        if want.get("same_size") and len(raw_after) != len(raw_before):
            problems.append("the file went from %d to %d bytes" % (len(raw_before), len(raw_after)))
        after_stream, _ = stream_of(probe_target)
        if after_stream != before_stream or after_stream is None:
            problems.append("ffprobe stream %r != %r" % (after_stream, before_stream))
        if front:
            frames, _ = parse_id3v2_3(front_after)
            tag = ID3(target)
            for frame, text in (want.get("front_frames") or {}).items():
                if frames.get(frame) != text:
                    problems.append("front tag %s %r != %r" % (frame, frames.get(frame), text))
                if tag.get(frame) is None or str(tag.get(frame).text[0]) != text:
                    problems.append("mutagen %s != %r" % (frame, text))
            for frame in want.get("front_absent", []):
                if frame in frames or tag.get(frame) is not None:
                    problems.append("the front tag holds %s" % frame)
        chunks_of = lambda data: [data[pos + 8:pos + 8 + size] for cid, pos, size in form_sizes(data)["chunks"] if cid == "id3 "]   # noqa: E731
        id3_payloads = chunks_of(form_after)
        for word in want.get("chunk_lacks", []):
            if id3_payloads and word in id3_payloads[0]:
                problems.append("the first id3 chunk holds %r" % word)
        for word in want.get("chunk_has", []):
            if not id3_payloads or word not in id3_payloads[0]:
                problems.append("the first id3 chunk lacks %r" % word)
        if want.get("second_id3_same") and chunks_of(form_before)[1:] != id3_payloads[1:]:
            problems.append("the second id3 chunk was changed")
        if "id3" in want:
            tags = WAVE(probe_target).tags
            for frame, text in want["id3"].items():
                got = tags.get(frame) if tags is not None else None
                if got is None or str(got.text[0]) != text:
                    problems.append("mutagen %s %r != %r" % (frame, None if got is None else str(got.text[0]), text))
        if "ape" in want:
            got = {k: str(v) for k, v in APEv2(target).items()}
            if got != want["ape"]:
                problems.append("mutagen APE %r != %r" % (got, want["ape"]))
        handle = c_void_p()
        if api.open(target.encode("utf-8"), None, byref(handle), None) in (0, 1):
            values = {n: api._string(api.field, handle, n) or "" for n in want.get("reads", {})}
            api.close(handle)
            if values != want.get("reads", {}):
                problems.append("read %r != %r" % (values, want.get("reads", {})))
        else:
            problems.append("the saved file cannot be opened")
        warnings = [m for m in messages if m.startswith("warning")]
        if "warn_once" in want and sum(1 for w in warnings if "still holds " + want["warn_once"] in w.lower()) != 1:
            problems.append("not exactly one warning names %r: %r" % (want["warn_once"], messages))
        for word, count in want.get("warn_count", {}).items():
            if sum(1 for w in warnings if word in w.lower()) != count:
                problems.append("not %d warnings name %r: %r" % (count, word, messages))
        rows.append((name, "FAIL" if problems else "PASS", problems, "%s, %d -> %d bytes, chunks %s" % ({0: "none", 1: "in place", 2: "rebuild"}.get(report.strategy), len(raw_before), len(raw_after), ",".join(chunk_ids))))
        failures += 1 if problems else 0
    return rows, failures


# ---- writing per tag in WAV files (step 4b): the changes of an INFO list and the layout of a form with several windows, removals and insertions
#
# Written from RIFF 1.0 (chunk, pad byte, INFO, ZSTR, JUNK), EBU Tech 3306 (the RF64 placeholder, ds64) and the design 2026-11-07 (Q7, Q11, Q15) with the plan
# 2026-11-11-tag-level-wav.md (P1, P2, P3, P6, P7, P9, P15); it shares no code with the C++ library.

INFO_ID_OF_NAME = {"Title": b"INAM", "Artist": b"IART", "Album": b"IPRD", "Year": b"ICRD", "Date": b"ICRD", "Genre": b"IGNR", "Comment": b"ICMT",
                   "Copyright": b"ICOP", "Encoder": b"ISFT", "Track": b"IPRT", "TrackTotal": b"IPRT"}


class InfoChangeError(ValueError):
    """A change that the codec refuses at the save: Unsupported (P3, an unknown field) or an index that names no subchunk."""


def _as_bytes(value, encoding):
    if not isinstance(value, str):
        return value
    return undeclared_bytes(value) if encoding is None else value.encode(encoding)


def _year_into(old, year):
    """P1: Year replaces the first four characters of an ICRD that begins with four ASCII digits when the value is four ASCII digits, else it is the whole value."""
    four = len(year) == 4 and year.isdigit() and year.isascii()
    if old is not None and four and len(old) >= 4 and old[:4].isdigit() and old[:4].isascii():
        return year + old[4:]
    return year


def apply_info_changes(items, changes, encoding=None):
    """items: list of (id: bytes (4), value: bytes (without the NUL)) as stored.  changes, in call order:
    ("field", name, value or None)  name in Title Artist Album Year Date Genre Comment Copyright Encoder; first subchunk of the ID takes the value where it
        stands, the others of the ID go, none: a new one at the end; None removes every subchunk of the ID; Year and Date share ICRD and apply to its
        value in order (Track and TrackTotal share IPRT or ITRK: info_track_after; Date: whole value; Year: replaces the first four characters when ICRD starts with four ASCII digits and the value is four digits,
        else the whole value) (P1)
    ("set", id, value)   first subchunk of the ID byte for byte takes the value, none: a new one at the end (P2)
    ("replace", index, value)   the subchunk at that index of the items as read, in place
    ("remove", index)           that subchunk goes
    Returns the items after the changes.

    The subchunks a field change dropped are named by their index: ("replace", index, ...) of one is refused (InfoChangeError, P3), ("remove", index) of
    one changes nothing; a subchunk the set itself removed is gone for both (a replace is an InfoChangeError, a remove changes nothing)."""
    live = [[i, v, k] for k, (i, v) in enumerate(items)]   # [id, value, index as read (None: made by this set)]
    gone = set()                                           # the indexes as read of subchunks that are no longer there
    dropped = set()                                        # the part of them that a field change dropped
    for change in changes:
        kind = change[0]
        if kind == "field":
            _, name, value = change
            if name not in INFO_ID_OF_NAME:
                raise InfoChangeError("the field %s cannot be written to an INFO list" % name)
            cid = INFO_ID_OF_NAME[name]
            value = None if value is None else _as_bytes(value, encoding)
            if name in ("Track", "TrackTotal"):
                edit, rest = (True, value), (False, None)
                cid, other, value = info_track_after([(e[0], e[1]) for e in live], edit if name == "Track" else rest, rest if name == "Track" else edit, b"IPRT", b"ITRK")
                for e in live:
                    if e[0] == other and e[2] is not None:
                        gone.add(e[2])
                        dropped.add(e[2])
                live = [e for e in live if e[0] != other]
            mine = [e for e in live if e[0] == cid]
            if value is None:
                for e in mine:
                    if e[2] is not None:
                        gone.add(e[2])
                        dropped.add(e[2])
                live = [e for e in live if e[0] != cid]
                continue
            if name == "Year":
                value = _year_into(mine[0][1] if mine else None, value)
            if mine:
                mine[0][1] = value
                for e in mine[1:]:
                    if e[2] is not None:
                        gone.add(e[2])
                        dropped.add(e[2])
                live = [e for e in live if e[0] != cid or e is mine[0]]
            else:
                live.append([cid, value, None])
        elif kind == "set":
            _, cid, value = change
            value = _as_bytes(value, encoding)
            first = next((e for e in live if e[0] == cid), None)
            if first is not None:
                first[1] = value
            else:
                live.append([cid, value, None])
        elif kind == "replace":
            _, index, value = change
            if index in dropped:
                raise InfoChangeError("the subchunk %d was removed by a field change in this set of changes" % index)
            target = next((e for e in live if e[2] == index), None)
            if target is None:
                raise InfoChangeError("no subchunk %d" % index)
            target[1] = _as_bytes(value, encoding)
        elif kind == "remove":
            _, index = change
            if index in gone:
                continue
            target = next((e for e in live if e[2] == index), None)
            if target is None:
                raise InfoChangeError("no subchunk %d" % index)
            live.remove(target)
            gone.add(index)
        else:
            raise InfoChangeError("unknown change %r" % (kind,))
    return [(e[0], e[1]) for e in live]


def _riff_head(data):
    """(big endian, form id, chunks as [(id, start, total length incl. header and pad, size)], the end of the form) of a WAV file the reference built."""
    big = data[0:4] == b"RIFX"
    sizes = form_sizes(data)
    assert sizes["inside"] and sizes["ends_at_form_end"], "the input is no complete form"
    chunks = [(cid, pos, 8 + size + (size & 1), size) for cid, pos, size in sizes["chunks"]]
    form_end = chunks[-1][1] + chunks[-1][2] if chunks else 12
    return big, data[0:4], chunks, form_end


def _is_room(head, chunks, j):
    """JUNK and 'PAD ' behind a chunk are its room; the RF64 placeholder (the first chunk of a RIFF/RIFX form, JUNK with exactly 28 bytes, EBU Tech 3306) and ds64
    are never room."""
    cid, _, _, size = chunks[j]
    if cid not in ("JUNK", "PAD "):
        return False
    return not (j == 0 and head in (b"RIFF", b"RIFX") and cid == "JUNK" and size == 28)


def wav_windows(data, rewrites):
    """[(first chunk index, last chunk index)] of the windows of the rewrites: the chunk plus the run of room chunks behind it."""
    big, head, chunks, form_end = _riff_head(data)
    out = []
    for index, _ in rewrites:
        last = index
        while last + 1 < len(chunks) and _is_room(head, chunks, last + 1):
            last += 1
        out.append((index, last))
    for (a, b), (c, d) in zip(out, out[1:]):
        assert b < c, "windows overlap or are not in chunk order"
    return out


def _junk(payload, big):
    return chunk_bytes(b"JUNK", bytes(payload), big)


def plan_wav_tags(data, rewrites, rebuild=False, padding=4096, max_padding=0xFFFFFFFF, inserts=()):
    """The file after the rewrites of the chunks of its form: rewrites = [(chunk_index, new_chunk_bytes or None)] in chunk order (chunk indexes of the
    form's children as walked by `walk`); inserts = [chunk_bytes] placed in front of the first data chunk.  Each window is the chunk plus the run of
    JUNK / 'PAD ' chunks behind it, never the RF64 placeholder.  In place (not rebuild, no inserts): the new chunk C (None: C is 0) and the window W:
    C == W, or W - C even, at least 8 and (W - C - 8) <= max_padding: the window becomes C and one JUNK chunk of W - C bytes (P7: a removal is one JUNK of W
    bytes).  Otherwise (P6, P7): a replaced chunk and a JUNK of `padding` payload bytes behind it (none for 0); a removed chunk goes and the room behind it
    stays.  The form size is recomputed by the independent definition of `form_sizes` (RIFF/RIFX at offset 4; RF64/BW64 ds64 riffSize and the 32-bit
    field when it was not 0xFFFFFFFF).

    Settled here where the docstring above is silent: the save is in place only when every window has its in-place layout and nothing is inserted; in a
    rebuild a window that has its in-place layout keeps it unless `rebuild` is true (P6), the others get the rebuilt layout.  An insert is followed by a
    JUNK of `padding` payload bytes (none for 0; P9), except an insert that is an `id3 ` / `ID3 ` chunk, which carries its own room inside its tag.  The
    bytes behind the form are kept as they are.  Chunks are always whole chunks with their pad byte."""
    big, head, chunks, form_end = _riff_head(data)
    windows = wav_windows(data, rewrites)
    layouts = []   # per window: (in-place bytes or None, rebuilt bytes)
    for (first, last), (_, new) in zip(windows, rewrites):
        start = chunks[first][1]
        end = chunks[last][1] + chunks[last][2]
        w = end - start
        c = len(new) if new is not None else 0
        assert c % 2 == 0, "a chunk has its pad byte"
        in_place = None
        if c == w:
            in_place = new
        elif w - c >= 8 and (w - c) % 2 == 0 and (w - c - 8) <= max_padding:
            in_place = (new or b"") + _junk(w - c - 8, big)
        behind = data[chunks[first][1] + chunks[first][2]:end]
        if new is None:
            rebuilt = behind
        else:
            rebuilt = new + (_junk(padding, big) if padding > 0 else b"")
        layouts.append((in_place, rebuilt))
    in_place_save = (not rebuild) and not inserts and all(p is not None for p, _ in layouts)
    pieces = []
    pos = 12
    insert_at = next((c[1] for c in chunks if c[0] == "data" or (c[0] == "LIST" and data[c[1] + 8:c[1] + 12] == b"wavl")), None)
    pending = list(inserts)
    for (first, last), (p, r) in zip(windows, layouts):
        start = chunks[first][1]
        end = chunks[last][1] + chunks[last][2]
        if pending and insert_at is not None and insert_at < start:
            pieces.append(data[pos:insert_at])
            pieces.append(_insert_bytes(pending, padding, big))
            pending, pos = [], insert_at
        pieces.append(data[pos:start])
        pieces.append(p if (in_place_save or (not rebuild and p is not None)) else r)
        pos = end
    if pending:
        assert insert_at is not None and insert_at >= pos, "no place in front of the wave data"
        pieces.append(data[pos:insert_at])
        pieces.append(_insert_bytes(pending, padding, big))
        pos = insert_at
    pieces.append(data[pos:form_end])
    form = bytearray(data[0:12] + b"".join(pieces))
    new_riff = len(form) - 8
    if head in (b"RIFF", b"RIFX"):
        struct.pack_into(">I" if big else "<I", form, 4, new_riff)
    else:
        assert form[12:16] == b"ds64", "the rebuild of an RF64/BW64 form needs ds64 first"
        struct.pack_into("<Q", form, 20, new_riff)
        if struct.unpack("<I", data[4:8])[0] != 0xFFFFFFFF:
            struct.pack_into("<I", form, 4, new_riff)
    return bytes(form) + data[form_end:]


def _insert_bytes(chunks, padding, big):
    out = b""
    for c in chunks:
        out += c
        if c[0:4] not in (b"id3 ", b"ID3 ") and padding > 0:
            out += _junk(padding, big)
    return out


# the small files of the vector table: [ds64] fmt chunks data, 8000 Hz mono 16 bit, the chunks of the table between fmt and data (`first` in front of fmt)

def wav(chunks, form="RIFF", first=b""):
    big = form == "RIFX"
    real = form == "RF64R"
    kind = "RF64" if real else form
    e = ">" if big else "<"
    body = []
    if kind in ("RF64", "BW64"):
        body.append(b"ds64" + struct.pack("<I", 28) + bytes(28))
    if first:
        body.append(first)
    body.append(chunk_bytes(b"fmt ", struct.pack(e + "HHIIHH", 1, 1, 8000, 16000, 2, 16), big))
    body += list(chunks)
    body.append(chunk_bytes(b"data", pcm_data(big), big))
    content = b"WAVE" + b"".join(body)
    size = len(content)
    if kind in ("RF64", "BW64"):
        placeholder = b"ds64" + struct.pack("<I", 28) + bytes(28)
        ds64 = b"ds64" + struct.pack("<I", 28) + struct.pack("<QQQI", size, 2 * FRAMES, FRAMES if kind == "RF64" else 0, 0)
        content = content.replace(placeholder, ds64, 1)
        return kind.encode() + struct.pack("<I", size if real else 0xFFFFFFFF) + content
    return kind.encode() + struct.pack(">I" if big else "<I", size) + content


def rf64(chunks, form="RF64"):
    return wav(chunks, form)


def rifx(chunks):
    return wav(chunks, "RIFX")


def INFO(items, big=False):
    return info_list(items, big)


def INFO_BE(items):
    return info_list(items, True)


def JUNK(n, big=False):
    return _junk(n, big)


def JUNK_BE(n):
    return _junk(n, True)


def ID3(frames, total, big=False):
    return chunk_bytes(b"id3 ", id3v2_3_tag(frames, total), big)


def BEXT():
    """A bext chunk of 602 bytes (EBU Tech 3285: the fixed part up to the reserved bytes, the version 1 included) and no coding history."""
    payload = bytearray(602)
    struct.pack_into("<H", payload, 346, 1)
    return chunk_bytes(b"bext", bytes(payload))


A = [(b"INAM", b"Old One"), (b"IART", b"Abc")]                                          # INFO chunk of 40 bytes
B = [(b"INAM", b"New Title"), (b"IART", b"Abc"), (b"ICMT", b"a comment")]               # INFO chunk of 60 bytes
F = [("TIT2", b"Title"), ("TPE1", b"Artist")]
F2 = [("TIT2", b"Other")]

# name, input file, rewrites, keyword arguments, what the result must be: chunks [(id, payload size)], info (the items), id3 (the frames), same_length,
# declared (the 32-bit field of an RF64/BW64 form)
VECTORS_WAV_TAGS_SPEC = [
    # INFO of 40 bytes with JUNK of 100 behind it, removed in place: one JUNK of the whole window
    ("remove_info_in_place", lambda: wav([INFO(A), JUNK(100)]), [(1, None)], {},
     dict(chunks=[("fmt ", 16), ("JUNK", 140), ("data", 1600)], same_length=True)),
    # the same as a rebuild: the chunk goes, the JUNK stays, the form size is patched
    ("remove_info_rebuild", lambda: wav([INFO(A), JUNK(100)]), [(1, None)], dict(rebuild=True),
     dict(chunks=[("fmt ", 16), ("JUNK", 100), ("data", 1600)])),
    # a removal whose JUNK would hold more than max_padding gives the rebuild layout
    ("remove_info_above_max_padding", lambda: wav([INFO(A), JUNK(100)]), [(1, None)], dict(max_padding=50),
     dict(chunks=[("fmt ", 16), ("JUNK", 100), ("data", 1600)])),
    # an INFO and an id3 chunk removed in one save, a bext removed in front of them
    ("remove_three", lambda: wav([BEXT(), INFO(A), ID3(F, 64)]), [(1, None), (2, None), (3, None)], {},
     dict(chunks=[("fmt ", 16), ("JUNK", 602), ("JUNK", 32), ("JUNK", 64), ("data", 1600)], same_length=True)),
    # INFO rewritten and id3 removed in one save (several windows)
    ("info_and_id3", lambda: wav([INFO(A), JUNK(60), ID3(F, 64)]), [(1, INFO(B)), (3, None)], {},
     dict(chunks=[("fmt ", 16), ("LIST", 52), ("JUNK", 40), ("JUNK", 64), ("data", 1600)], info=B, same_length=True)),
    # the same as a rebuild: both windows get their rebuilt layout
    ("info_and_id3_rebuild", lambda: wav([INFO(A), JUNK(60), ID3(F, 64)]), [(1, INFO(B)), (3, None)], dict(rebuild=True, padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 52), ("JUNK", 16), ("data", 1600)], info=B)),
    # a window that must grow is rebuilt, the id3 chunk behind it is copied
    ("info_grow_keep_id3", lambda: wav([INFO(A), ID3(F, 64)]), [(1, INFO(B))], dict(padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 52), ("JUNK", 16), ("id3 ", 64), ("data", 1600)], info=B, id3=F)),
    # an id3 chunk rewritten in place (same length)
    ("id3_rewrite_in_place", lambda: wav([INFO(A), ID3(F, 64)]), [(2, ID3(F2, 64))], {},
     dict(chunks=[("fmt ", 16), ("LIST", 32), ("id3 ", 64), ("data", 1600)], info=A, id3=F2, same_length=True)),
    # a new INFO chunk in front of the wave data
    ("insert_info", lambda: wav([]), [], dict(inserts=[INFO(A)], padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 32), ("JUNK", 16), ("data", 1600)], info=A)),
    # a new id3 chunk in front of the wave data, behind an INFO list
    ("insert_id3", lambda: wav([INFO(A)]), [], dict(inserts=[ID3(F, 80)], padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 32), ("id3 ", 80), ("data", 1600)], info=A, id3=F)),
    # an RF64 form: a removal in place keeps ds64 as it is, a rebuild patches riffSize
    ("rf64_remove_in_place", lambda: rf64([INFO(A), JUNK(100)]), [(2, None)], {},
     dict(chunks=[("ds64", 28), ("fmt ", 16), ("JUNK", 140), ("data", 1600)], same_length=True, declared=0xFFFFFFFF)),
    ("rf64_remove_rebuild", lambda: rf64([INFO(A), JUNK(100)]), [(2, None)], dict(rebuild=True),
     dict(chunks=[("ds64", 28), ("fmt ", 16), ("JUNK", 100), ("data", 1600)], declared=0xFFFFFFFF)),
    # an RF64 form that holds its real size in the 32-bit field: both are patched; BW64 with 0xFFFFFFFF: only riffSize
    ("rf64_real_insert_info", lambda: rf64([], "RF64R"), [], dict(inserts=[INFO(A)], padding=0),
     dict(chunks=[("ds64", 28), ("fmt ", 16), ("LIST", 32), ("data", 1600)], info=A)),
    ("bw64_insert_info", lambda: rf64([], "BW64"), [], dict(inserts=[INFO(A)], padding=0),
     dict(chunks=[("ds64", 28), ("fmt ", 16), ("LIST", 32), ("data", 1600)], info=A, declared=0xFFFFFFFF)),
    # the RF64 placeholder (a JUNK of 28 bytes first in a RIFF form) is never room: the removal behind fmt keeps it
    ("riff_placeholder_kept", lambda: wav([INFO(A), JUNK(100)], first=JUNK(28)), [(2, None)], {},
     dict(chunks=[("JUNK", 28), ("fmt ", 16), ("JUNK", 140), ("data", 1600)], same_length=True)),
    # RIFX: big-endian sizes everywhere
    ("rifx_info_set", lambda: rifx([INFO_BE(A), JUNK_BE(100)]), [(1, INFO_BE(B))], {},
     dict(chunks=[("fmt ", 16), ("LIST", 52), ("JUNK", 80), ("data", 1600)], info=B, same_length=True)),
    ("rifx_remove_rebuild", lambda: rifx([INFO_BE(A), JUNK_BE(100)]), [(1, None)], dict(rebuild=True),
     dict(chunks=[("fmt ", 16), ("JUNK", 100), ("data", 1600)])),
    # a window that has its in-place layout keeps it in a rebuild (P6): the grown INFO list is rebuilt, the removed bext stays one JUNK of its length
    ("keep_in_place_in_rebuild", lambda: wav([INFO(A), ID3(F, 64), BEXT()]), [(1, INFO(B)), (3, None)], dict(padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 52), ("JUNK", 16), ("id3 ", 64), ("JUNK", 602), ("data", 1600)], info=B, id3=F)),
    # a new INFO chunk in a RIFX form: big-endian sizes
    ("rifx_insert_info", lambda: rifx([]), [], dict(inserts=[INFO_BE(A)], padding=16),
     dict(chunks=[("fmt ", 16), ("LIST", 32), ("JUNK", 16), ("data", 1600)], info=A)),
]

# name, items, changes, the items after the changes (written by hand from the rules, not computed)
INFO_CASES = [
    ("set_new_id", [(b"INAM", b"a")], [("set", b"IKEY", b"x")], [(b"INAM", b"a"), (b"IKEY", b"x")]),
    ("set_first_of_two", [(b"IART", b"a"), (b"INAM", b"t"), (b"IART", b"b")], [("set", b"IART", b"c")],
     [(b"IART", b"c"), (b"INAM", b"t"), (b"IART", b"b")]),
    ("field_drops_others", [(b"IART", b"a"), (b"INAM", b"t"), (b"IART", b"b")], [("field", "Artist", b"c")], [(b"IART", b"c"), (b"INAM", b"t")]),
    ("field_remove_all", [(b"IART", b"a"), (b"INAM", b"t"), (b"IART", b"b")], [("field", "Artist", None)], [(b"INAM", b"t")]),
    ("field_new_appended", [(b"IART", b"a")], [("field", "Title", b"t")], [(b"IART", b"a"), (b"INAM", b"t")]),
    ("year_after_date", [(b"ICRD", b"1999")], [("field", "Date", b"2024-05-17"), ("field", "Year", b"2020")], [(b"ICRD", b"2020-05-17")]),
    ("date_after_year", [(b"ICRD", b"1999")], [("field", "Year", b"2020"), ("field", "Date", b"2024-05-17")], [(b"ICRD", b"2024-05-17")]),
    ("year_in_nondate", [(b"ICRD", b"May 1999")], [("field", "Year", b"2020")], [(b"ICRD", b"2020")]),
    ("year_not_four_digits", [(b"ICRD", b"1999-01-02")], [("field", "Year", b"20x0")], [(b"ICRD", b"20x0")]),
    ("year_alone_new", [(b"INAM", b"t")], [("field", "Year", b"2020")], [(b"INAM", b"t"), (b"ICRD", b"2020")]),
    ("track_new", [(b"INAM", b"t")], [("field", "Track", b"5"), ("field", "TrackTotal", b"12")], [(b"INAM", b"t"), (b"IPRT", b"5/12")]),
    ("track_keeps_total_and_itrk", [(b"ITRK", b"3/12"), (b"INAM", b"t")], [("field", "Track", b"5")], [(b"ITRK", b"5/12"), (b"INAM", b"t")]),
    ("track_one_of_two", [(b"ITRK", b"9"), (b"IPRT", b"3")], [("field", "Track", b"5")], [(b"IPRT", b"5")]),
    ("track_total_removed", [(b"IPRT", b"3/12")], [("field", "TrackTotal", None)], [(b"IPRT", b"3")]),
    ("track_removed", [(b"IPRT", b"3"), (b"INAM", b"t")], [("field", "Track", None)], [(b"INAM", b"t")]),
    ("undeclared_utf8", [(b"INAM", b"t")], [("field", "Title", "\u0416"), ("field", "Artist", "\u00e4")], [(b"INAM", b"\xd0\x96"), (b"IART", b"\xe4")]),
    ("empty_value", [(b"INAM", b"t")], [("set", b"INAM", b"")], [(b"INAM", b"")]),
    ("replace_index", [(b"INAM", b"a"), (b"IART", b"b"), (b"ICMT", b"c")], [("replace", 1, b"x")], [(b"INAM", b"a"), (b"IART", b"x"), (b"ICMT", b"c")]),
    ("remove_index", [(b"INAM", b"a"), (b"IART", b"b"), (b"ICMT", b"c")], [("remove", 0)], [(b"IART", b"b"), (b"ICMT", b"c")]),
    ("remove_last_two_indexes", [(b"INAM", b"a"), (b"IART", b"b")], [("remove", 0), ("remove", 1)], []),
    ("replace_after_field_set", [(b"IART", b"a"), (b"IART", b"b")], [("field", "Artist", b"c"), ("replace", 0, b"d")], [(b"IART", b"d")]),
    ("remove_dropped_is_nothing", [(b"IART", b"a"), (b"IART", b"b")], [("field", "Artist", b"c"), ("remove", 1)], [(b"IART", b"c")]),
    ("remove_after_field_remove_is_nothing", [(b"IART", b"a"), (b"INAM", b"t")], [("field", "Artist", None), ("remove", 0)], [(b"INAM", b"t")]),
    ("set_after_field_remove_makes_new", [(b"IART", b"a"), (b"INAM", b"t")], [("field", "Artist", None), ("set", b"IART", b"n")],
     [(b"INAM", b"t"), (b"IART", b"n")]),
]
# the changes that are refused (P3, an unknown field, an index that names nothing)
INFO_REFUSALS = [
    ("replace_dropped_refused", [(b"IART", b"a"), (b"IART", b"b")], [("field", "Artist", b"c"), ("replace", 1, b"d")]),
    ("replace_after_field_remove_refused", [(b"IART", b"a")], [("field", "Artist", None), ("replace", 0, b"d")]),
    ("replace_after_remove_refused", [(b"IART", b"a")], [("remove", 0), ("replace", 0, b"d")]),
    ("field_without_subchunk_refused", [(b"IART", b"a")], [("field", "Disc", b"3")]),
    ("replace_unknown_index_refused", [(b"IART", b"a")], [("replace", 5, b"d")]),
]


def vectors_wav_tags():
    """{name: bytes} of the result of every vector, {name_input: bytes} of its input, and the INFO cases as `info_list` of the result and `_input` of the items."""
    out = {}
    for name, build, rewrites, kwargs, _ in VECTORS_WAV_TAGS_SPEC:
        data = build()
        out[name + "_input"] = data
        out[name] = plan_wav_tags(data, rewrites, **kwargs)
    for name, items, changes, _ in INFO_CASES:
        out[name + "_input"] = info_list(items)
        out[name] = info_list(apply_info_changes(items, changes))
    return out


def vectors_wav_tags_print():
    for name, data in vectors_wav_tags().items():
        print(name, data.hex())
    return 0


def _selftest_wav_tags_checks(name, spec_input, result, rewrites, want, work, ffprobe_ok, WAVE):
    """The problems of one vector: form sizes, the chunks that are not named, the audio, the expected chunk layout, ffprobe (INFO) and mutagen (id3 )."""
    problems = []
    sizes = form_sizes(result)
    if not sizes["right"]:
        problems.append("form sizes wrong: declared %#x, ds64 riff %r, length %d, inside %s, ends at the end %s"
                        % (sizes["declared"], sizes["ds64_riff"], sizes["length"], sizes["inside"], sizes["ends_at_form_end"]))
    if "declared" in want and sizes["declared"] != want["declared"]:
        problems.append("the 32-bit size field is %#x, %#x expected" % (sizes["declared"], want["declared"]))
    got_chunks = [(c, s) for c, _, s in sizes["chunks"]]
    if got_chunks != want["chunks"]:
        problems.append("chunks %r != %r" % (got_chunks, want["chunks"]))
    if want.get("same_length") and len(result) != len(spec_input):
        problems.append("the length changed in an in-place save: %d -> %d" % (len(spec_input), len(result)))
    if data_payload(result) != data_payload(spec_input):
        problems.append("the wave data changed")
    # every chunk of the input that is in no window comes back byte for byte, in order
    big, head, chunks, form_end = _riff_head(spec_input)
    named = set()
    for first, last in wav_windows(spec_input, rewrites):
        named.update(range(first, last + 1))
    at = 12
    for k, (cid, start, total, size) in enumerate(chunks):
        if k in named:
            continue
        piece = spec_input[start:start + total]
        if cid == "ds64":   # riffSize is patched
            piece = piece[:8] + bytes(8) + piece[16:]
            found = -1
            for pos in range(at, len(result) - total + 1):
                if result[pos:pos + 4] == b"ds64":
                    cand = result[pos:pos + total]
                    if cand[:8] + bytes(8) + cand[16:] == piece:
                        found = pos
                        break
        else:
            found = result.find(piece, at)
        if found < 0:
            problems.append("the chunk %d (%s) that is not named does not come back byte for byte" % (k, cid))
            break
        at = found + total
    # INFO: the reference's reading of the result against the expectation, then ffprobe against the reference
    items = _info_items(result)
    if items != want.get("info"):
        problems.append("INFO items %r != %r" % (items, want.get("info")))
    path = os.path.join(work, name + ".wav")
    with open(path, "wb") as f:
        f.write(result)
    if ffprobe_ok:
        probe, error = ffprobe(path)
        if probe is None:
            problems.append("ffprobe cannot read it: " + (error.splitlines()[-1] if error else "failed"))
        else:
            stream = probe["streams"][0]
            if int(stream["sample_rate"]) != 8000 or samples_of(stream, probe["format"], 8000) != FRAMES:
                problems.append("ffprobe stream %r" % ((stream.get("sample_rate"), stream.get("duration_ts")),))
            tags = {k.lower(): v for k, v in list(probe["format"].get("tags", {}).items()) + list(stream.get("tags", {}).items())}
            if result[0:4] != b"RIFX":   # FFmpeg shows no INFO of a RIFX file (wav-write.md): the items of a RIFX file are checked against the reference bytes only
                extra = {"title": {t for f, t in want.get("id3", []) if f == "TIT2"}, "artist": {t for f, t in want.get("id3", []) if f == "TPE1"}}
                problems += _info_vs_ffprobe(items, tags, extra)
    # mutagen: the frames of the id3 chunk
    if WAVE is not None and "id3" in want and result[0:4] == b"RIFF":
        try:
            tags = WAVE(path).tags
        except Exception as exc:  # noqa: BLE001
            tags, problems = None, problems + ["mutagen cannot read it: %s" % exc]
        for frame, text in want["id3"]:
            got = tags.get(frame) if tags is not None else None
            if got is None or str(got.text[0]).encode("latin-1") != text:
                problems.append("mutagen %s %r != %r" % (frame, None if got is None else str(got.text[0]), text))
    return problems


def _info_items(data):
    """parse_info with the IDs as bytes, as the vectors write them; None without an INFO list."""
    items, _ = parse_info(data)
    return None if items is None else [(i.encode("latin-1"), v) for i, v in items]


def _info_vs_ffprobe(items, tags, extra=None):
    """ffprobe reads INFO as UTF-8 (F1 of wav-write.md): compare the ASCII values of the registered IDs; a value of a duplicated ID may be any of its values;
    an empty value may be absent.  ffprobe merges the frames of an `id3 ` chunk into the same tags: `extra` {name: Latin-1 values} are accepted as well."""
    problems = []
    for cid, name in INFO_TAGS.items():
        values = [v for i, v in (items or []) if i.decode("latin-1") == cid]
        if not values or not all(v.isascii() for v in values):
            continue
        have = tags.get(name)
        wanted = {v.decode("ascii") for v in values} | {v.decode("latin-1") for v in (extra or {}).get(name, ())}
        if have is None:
            if wanted - {""}:
                problems.append("ffprobe lacks %s (%r)" % (name, sorted(wanted)))
        elif have not in wanted:
            problems.append("ffprobe %s %r not in %r" % (name, have, sorted(wanted)))
    return problems


def selftest_wav_tags():
    import shutil
    import tempfile
    ffprobe_ok = shutil.which("ffprobe") is not None
    if not ffprobe_ok:
        print("SKIP ffprobe: not found on the PATH")
    try:
        from mutagen.wave import WAVE
    except ImportError:
        WAVE = None
        print("SKIP mutagen: not installed for this interpreter")
    work = tempfile.mkdtemp(prefix="ag4-wav-tags-")
    rows = []
    try:
        for name, build, rewrites, kwargs, want in VECTORS_WAV_TAGS_SPEC:
            spec_input = build()
            problems = []
            try:
                result = plan_wav_tags(spec_input, rewrites, **kwargs)
            except AssertionError as exc:
                rows.append((name, ["plan_wav_tags: %s" % exc]))
                continue
            problems += _selftest_wav_tags_checks(name, spec_input, result, rewrites, want, work, ffprobe_ok, WAVE)
            rows.append((name, problems))
        for name, items, changes, expected in INFO_CASES:
            problems = []
            got = apply_info_changes(items, changes)
            if got != expected:
                problems.append("apply_info_changes gave %r, expected %r" % (got, expected))
            for big in (False, True):
                data = wav([INFO(got, big)], "RIFX" if big else "RIFF")
                parsed = _info_items(data)
                if got and parsed != got:
                    problems.append("%s: parse_info of the built list %r != %r" % ("RIFX" if big else "RIFF", parsed, got))
                if not form_sizes(data)["right"]:
                    problems.append("form sizes wrong")
                if not big and ffprobe_ok:
                    path = os.path.join(work, name + ".wav")
                    with open(path, "wb") as f:
                        f.write(data)
                    probe, error = ffprobe(path)
                    if probe is None:
                        problems.append("ffprobe cannot read it: " + (error.splitlines()[-1] if error else "failed"))
                    else:
                        tags = {k.lower(): v for k, v in list(probe["format"].get("tags", {}).items()) + list(probe["streams"][0].get("tags", {}).items())}
                        problems += _info_vs_ffprobe(parsed, tags)
            rows.append((name, problems))
        for name, items, changes in INFO_REFUSALS:
            try:
                apply_info_changes(items, changes)
                rows.append((name, ["no refusal"]))
            except InfoChangeError:
                rows.append((name, []))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    failures = 0
    for name, problems in rows:
        print("%s %s%s" % ("FAIL" if problems else "PASS", name, (": " + "; ".join(problems)) if problems else ""))
        failures += 1 if problems else 0
    print("%d cases (%d vectors, %d INFO cases, %d refusals), %d failed" % (len(rows), len(VECTORS_WAV_TAGS_SPEC), len(INFO_CASES), len(INFO_REFUSALS), failures))
    return 0 if failures == 0 else 1


# ---- AIFF: the per-tag rules of the text runs and the layout of the form with removals (step 4c).
#
# Written from Apple AIFF 1.3 ("Chunks", "Name Chunk", "Annotation Chunk", "Comments Chunk"), EA IFF 85 (the filler chunk, the pad byte, the chunk
# size) and the design 2026-11-07 (Q9, Q10, Q11, Q15) with the plan 2026-11-12-tag-level-aiff.md (P1 to P6); it shares no code with the C++ library.

class AiffChangeError(Exception):
    """A change the per-tag rules refuse (P3, an unknown field, a key that is no text chunk, a value outside 0x01..0x7F, a comment above 65,535 bytes,
    an append on NAME, AUTH or "(c) ", an item that names nothing, a damaged COMT)."""


AIFF_ONCE_IDS = ("NAME", "AUTH", "(c) ", "COMT")           # once per FORM, file-wide (AIFF 1.3: "no more than one")
AIFF_ID_OF_NAME = {"Title": "NAME", "Artist": "AUTH", "Copyright": "(c) "}
AIFF_EPOCH = datetime(1904, 1, 1, tzinfo=timezone.utc)     # AIFF 1.3 'Comments Chunk': the time stamp counts seconds since this instant
STAMP = 0xE0A1B2C3                                         # the stamp the text cases use for a new comment


def aiff_time_stamp(when):
    """AIFF 1.3 'Comments Chunk': timeStamp, the seconds since 1904-01-01 00:00:00; Q10: in UTC, 0xFFFFFFFF from the overflow on 2040-02-06 06:28:16 UTC
    on.  `when` is an aware datetime; computed as (when - datetime(1904, 1, 1, tzinfo=timezone.utc)) // 1 s, not from a constant."""
    if when.tzinfo is None:
        raise ValueError("the time must carry its time zone")
    seconds = (when - AIFF_EPOCH) // timedelta(seconds=1)
    if seconds < 0:
        raise ValueError("before 1904-01-01")
    return min(seconds, 0xFFFFFFFF)


def _aiff_cut(raw):
    """A2: the text of a text chunk or comment ends at the first NUL."""
    return raw.split(b"\0", 1)[0]


def _aiff_value(value):
    """A5 and N3: bytes 0x01 to 0x7F only (b"" is allowed, Q11)."""
    if isinstance(value, str):
        try:
            value = value.encode("ascii")
        except UnicodeEncodeError:
            raise AiffChangeError("the value is not ASCII") from None
    if any(b == 0 or b > 0x7F for b in value):
        raise AiffChangeError("a text chunk holds only the bytes 0x01 to 0x7F")
    return value


def _comt_records(payload):
    """([comment records [stamp, marker, raw text]], the bytes behind the last declared comment, damaged) of a COMT payload as stored: numComments, then per
    comment the stamp (4), the marker (2), count (2), the text and a pad byte for an odd count.  Damaged: too short, or fewer comments than declared."""
    if len(payload) < 2:
        return [], payload, True
    count = struct.unpack(">H", payload[0:2])[0]
    pos, out = 2, []
    for _ in range(count):
        if pos + 8 > len(payload):
            break
        stamp, marker, n = struct.unpack(">IHH", payload[pos:pos + 8])
        if pos + 8 + n > len(payload):
            break
        out.append([stamp, marker, payload[pos + 8:pos + 8 + n]])
        pos += 8 + n + (n & 1)
    return out, payload[pos:], len(out) != count


class _AChunk:
    """One chunk of the run during the replay.  idx: its index as read (None: made by this set).  Text chunks: `cur` is the value now, `cut0` the value as
    read (to the first NUL).  COMT: `comments` are [_AComment] in order, `trailing` the bytes behind the last declared comment."""

    def __init__(self, cid, idx, payload=b""):
        self.cid, self.idx, self.payload = cid, idx, payload
        self.cur = self.cut0 = None
        self.comments, self.trailing, self.n0 = [], b"", 0
        if idx is not None and cid != "COMT":
            self.cur = self.cut0 = _aiff_cut(payload)


class _AComment:
    def __init__(self, stamp, marker, raw, idx):
        self.stamp, self.marker, self.raw, self.idx = stamp, marker, raw, idx
        self.cut0 = None if idx is None else _aiff_cut(raw)
        self.cur = self.cut0 if idx is not None else raw


def _comt_unchanged(e):
    return (e.idx is not None and [c.idx for c in e.comments] == list(range(e.n0)) and all(c.cur == c.cut0 for c in e.comments))


def _comt_payload_of(e):
    """P2b, P2c: numComments recounted, the comments (an unchanged one with its stored text), the bytes behind the last declared comment as stored."""
    out = struct.pack(">H", len(e.comments))
    for c in e.comments:
        text = c.raw if c.cur == c.cut0 else c.cur
        out += struct.pack(">IHH", c.stamp, c.marker, len(text)) + text + (b"\0" if len(text) & 1 else b"")
    return out + e.trailing


def apply_aiff_text_changes(chunks, changes, stamp):
    """chunks: one run as stored, [(id: str, payload: bytes)] (a COMT payload as stored, also one without a comment or with bytes behind the last).
    An item is named by (chunk index as read, comment index as read or None).  changes, in call order:
    ("field", name, value or None)  name in Title Artist Copyright Comment.  Title/Artist/Copyright: the chunk of the ID takes the value where it stands,
        none: a new chunk at the end of the run; None drops it.  Comment (P1): the target is the first comment of the COMT when it has one, else the first
        ANNO whose value (up to the first NUL) is not empty, else a new ANNO at the end; the target takes the value (a comment keeps stamp and marker), every
        other comment of the COMT and every other ANNO goes; None drops every COMT and every ANNO of the run, a COMT without a comment too
    ("set", key, value)  key in NAME AUTH "(c) " ANNO COMT, byte for byte.  NAME/AUTH/"(c) ": as the field; ANNO: the first ANNO, none: a new one at the end;
        COMT: the first comment (stamp and marker kept), a COMT without a comment gets it as its only comment (P2a), no COMT: a new COMT of one comment
        (stamp, marker 0) at the end
    ("append", item, value)  a comment: a new comment (stamp, marker 0) behind the last comment of the COMT; an ANNO: a new ANNO behind the last ANNO of
        the run; NAME/AUTH/"(c) ": refused
    ("replace", item, value)  that chunk or comment takes the value (a comment keeps stamp and marker)
    ("remove", item)          that chunk or comment goes; the COMT goes with its last comment
    An item a field change dropped: replace and append refused (P3), remove changes nothing.  Values are bytes of 0x01..0x7F (b"" allowed, Q11).
    Returns (the chunks after the changes [(id, payload)], unchanged): a COMT that is rewritten is numComments, the comments (an unchanged one as stored
    with a pad byte for an odd count) and the bytes behind its last declared comment as stored (P2b); `unchanged` is true exactly when no chunk and no
    comment was changed, dropped, removed or made, a value set to the bytes it had up to its first NUL counting as no change (P2f).

    Settled here where the text is silent: a COMT that no change touched is copied exactly as stored (a missing pad byte included); a change on a run with
    a damaged COMT is an AiffChangeError (rule 9: it can be removed, not changed); a COMT of more than 65,535 comments is refused."""
    live = []
    for k, (cid, payload) in enumerate(chunks):
        e = _AChunk(cid, k, payload)
        if cid == "COMT":
            records, e.trailing, damaged = _comt_records(payload)
            if damaged and changes:
                raise AiffChangeError("the text chunks are damaged: they can be removed, not changed")
            e.comments = [_AComment(s, m, t, j) for j, (s, m, t) in enumerate(records)]
            e.n0 = len(records)
        live.append(e)
    n_read = len(chunks)
    gone = set()      # items (chunk index, comment index or None) as read that are no longer there
    dropped = set()   # the part of them that a field change dropped

    def drop_chunk(e, by_field):
        live.remove(e)
        if e.idx is not None:
            gone.add((e.idx, None))
            if by_field:
                dropped.add((e.idx, None))
            for c in e.comments:
                if c.idx is not None:
                    gone.add((e.idx, c.idx))
                    if by_field:
                        dropped.add((e.idx, c.idx))

    def new_comment(e, text, at_end=True):
        if len(text) > 65535:
            raise AiffChangeError("a comment holds at most 65,535 bytes")
        if len(e.comments) >= 65535:
            raise AiffChangeError("a COMT holds at most 65,535 comments")
        e.comments.append(_AComment(stamp, 0, text, None))

    def first(cid):
        return next((e for e in live if e.cid == cid), None)

    def set_text(e, value):
        e.cur = value

    def set_once(cid, value):   # NAME, AUTH, "(c) ": the chunk of the ID takes the value where it stands, none: a new one at the end
        mine = [e for e in live if e.cid == cid]
        assert len(mine) <= 1, "a run holds one chunk of an ID that is once per form"
        if mine:
            set_text(mine[0], value)
        else:
            e = _AChunk(cid, None)
            e.cur = value
            live.append(e)

    def resolve(item):
        """The chunk entry of an item as read, after the checks of what the item names; (k, j, entry or None)."""
        k, j = item
        if not isinstance(k, int) or not 0 <= k < n_read:
            raise AiffChangeError("the item %r names no chunk" % (item,))
        cid = chunks[k][0]
        if j is None:
            if cid == "COMT" or cid not in ("NAME", "AUTH", "(c) ", "ANNO"):
                raise AiffChangeError("the item %r names nothing" % (item,))
        else:
            if cid != "COMT" or not isinstance(j, int) or not 0 <= j < len(_comt_records(chunks[k][1])[0]):
                raise AiffChangeError("the item %r names no comment" % (item,))
        return k, j, next((e for e in live if e.idx == k), None)

    for change in changes:
        kind = change[0]
        if kind == "field":
            _, name, value = change
            value = None if value is None else _aiff_value(value)
            if name in AIFF_ID_OF_NAME:
                cid = AIFF_ID_OF_NAME[name]
                if value is None:
                    for e in [e for e in live if e.cid == cid]:
                        drop_chunk(e, True)
                else:
                    set_once(cid, value)
            elif name == "Comment":
                if value is None:
                    for e in [e for e in live if e.cid in ("COMT", "ANNO")]:
                        drop_chunk(e, True)
                    continue
                comt = first("COMT")
                target = None
                if comt is not None and comt.comments:
                    target = comt.comments[0]
                else:
                    target = next((e for e in live if e.cid == "ANNO" and e.cur), None)
                if isinstance(target, _AComment):
                    if len(value) > 65535:
                        raise AiffChangeError("a comment holds at most 65,535 bytes")
                    target.cur = value
                    for c in comt.comments[1:]:
                        if c.idx is not None:
                            gone.add((comt.idx, c.idx))
                            dropped.add((comt.idx, c.idx))
                    del comt.comments[1:]
                    for e in [e for e in live if e.cid == "ANNO"]:
                        drop_chunk(e, True)
                else:
                    for e in [e for e in live if e.cid == "ANNO" and e is not target]:
                        drop_chunk(e, True)
                    if target is None:
                        target = _AChunk("ANNO", None)
                        live.append(target)
                    target.cur = value
            else:
                raise AiffChangeError("the field %s cannot be written to the text chunks" % name)
        elif kind == "set":
            _, key, value = change
            value = _aiff_value(value)
            if key in ("NAME", "AUTH", "(c) "):
                set_once(key, value)
            elif key == "ANNO":
                e = first("ANNO")
                if e is None:
                    e = _AChunk("ANNO", None)
                    live.append(e)
                e.cur = value
            elif key == "COMT":
                e = first("COMT")
                if e is not None and e.comments:
                    if len(value) > 65535:
                        raise AiffChangeError("a comment holds at most 65,535 bytes")
                    e.comments[0].cur = value
                elif e is not None:
                    new_comment(e, value)
                else:
                    e = _AChunk("COMT", None)
                    new_comment(e, value)
                    live.append(e)
            else:
                raise AiffChangeError("the key %r is no text chunk" % (key,))
        elif kind in ("replace", "append"):
            _, item, value = change
            value = _aiff_value(value)
            k, j, e = resolve(item)
            if (k, j) in dropped:
                raise AiffChangeError("the item %r was removed by a field change in this set of changes" % (item,))
            if e is None or (j is not None and not any(c.idx == j for c in e.comments)):
                raise AiffChangeError("the item %r is gone" % (item,))
            if kind == "replace":
                if j is None:
                    e.cur = value
                else:
                    if len(value) > 65535:
                        raise AiffChangeError("a comment holds at most 65,535 bytes")
                    next(c for c in e.comments if c.idx == j).cur = value
            elif j is not None:
                new_comment(e, value)
            elif e.cid == "ANNO":
                last = max(i for i, x in enumerate(live) if x.cid == "ANNO")
                made = _AChunk("ANNO", None)
                made.cur = value
                live.insert(last + 1, made)
            else:
                raise AiffChangeError("an append on %s: the chunk holds one value" % e.cid)
        elif kind == "remove":
            _, item = change
            k, j, e = resolve(item)
            if (k, j) in gone:
                continue
            if j is None:
                drop_chunk(e, False)
            else:
                c = next(c for c in e.comments if c.idx == j)
                e.comments.remove(c)
                gone.add((k, j))
                if not e.comments:
                    drop_chunk(e, False)
        else:
            raise AiffChangeError("unknown change %r" % (kind,))
    out, unchanged = [], [e.idx for e in live] == list(range(n_read))
    for e in live:
        if e.cid == "COMT":
            keep = _comt_unchanged(e)
            out.append((e.cid, e.payload if keep else _comt_payload_of(e)))
        else:
            keep = e.idx is not None and e.cur == e.cut0
            out.append((e.cid, e.payload if keep else e.cur))
        unchanged = unchanged and keep
    return out, unchanged


def aiff_run_bytes(chunks):
    """The run as bytes: aiff_chunk of every (id, payload), each with its pad byte."""
    return b"".join(aiff_chunk(cid, payload) for cid, payload in chunks)


def _aiff_head(data):
    """(chunks as [(id, start, total length incl. header and, where present, the pad byte, size)], the end of the form) of an AIFF form the reference built;
    an odd last chunk that ends the form without its pad byte (D1) has no pad byte in its total."""
    assert data[0:4] == b"FORM", "no FORM"
    end = 8 + struct.unpack(">I", data[4:8])[0]
    assert end <= len(data), "the form is past the file"
    chunks, pos = [], 12
    while pos + 8 <= end:
        cid = data[pos:pos + 4].decode("latin-1")
        size = struct.unpack(">I", data[pos + 4:pos + 8])[0]
        assert pos + 8 + size <= end, "a chunk is past the form"
        total = 8 + size + (size & 1)
        if pos + total > end:
            total = 8 + size
        chunks.append((cid, pos, total, size))
        pos += total
    assert pos == end, "the chunks do not end at the end of the form"
    return chunks, end


def _aiff_ids_of(new):
    """The IDs of the chunks in `new` (whole chunks with their pad bytes)."""
    ids, pos = [], 0
    while pos < len(new):
        ids.append(new[pos:pos + 4].decode("latin-1"))
        pos += 8 + struct.unpack(">I", new[pos + 4:pos + 8])[0]
        pos += pos & 1
    return ids


def aiff_windows(data, rewrites):
    """[(first chunk index, last chunk index of the window)]: the range of a rewrite plus the run of JUNK / filler chunks behind it."""
    chunks, _ = _aiff_head(data)
    out = []
    for (first, last), _ in rewrites:
        assert 0 <= first <= last < len(chunks), "no such chunks"
        wlast = last
        while wlast + 1 < len(chunks) and chunks[wlast + 1][0] in AIFF_ROOM:
            wlast += 1
        out.append((first, wlast))
    for (a, b), (c, d) in zip(out, out[1:]):
        assert b < c, "windows overlap or are not in chunk order"
    return out


def _aiff_junk(payload):
    return aiff_chunk("JUNK", bytes(payload))


def plan_aiff_tags(data, rewrites, rebuild=False, padding=4096, max_padding=0xFFFFFFFF, inserts=(), report=None, window_p5=True):
    """The file after the rewrites of chunk ranges of its FORM: rewrites = [((first, last), new bytes or None)] in chunk order (chunk indexes of the form's
    chunks as parse_aiff walks them, a run is first..last, an ID3 chunk first == last); inserts = [chunk bytes] placed in front of the first SSND, else
    behind the last chunk (an odd last chunk without its pad byte gets it first, D1).  Each window is the range plus the run of JUNK / filler chunks
    behind it.  In place (not rebuild, no inserts): the new bytes C (None: C is 0) and the window W: C == W, or W - C even, at least 8 and (W - C - 8) <=
    max_padding: the window becomes C and one JUNK of W - C bytes (Q15: a removal is one JUNK of W bytes).  Otherwise: the new bytes and a JUNK of
    `padding` payload bytes behind them (none for 0); a removed range goes and the room behind it stays.  P5: when the window holds room (a JUNK or filler behind the
    range) and the chunk behind the window is a text chunk (NAME AUTH "(c) " ANNO COMT), C == W with C > 0 is no in-place layout and the rebuilt layout of new bytes always ends with a JUNK (an empty
    one for padding 0); a removed range without room whose neighbours in front and behind are text chunks leaves an empty JUNK in the rebuild.  The save
    is in place only when every window has its in-place layout and nothing is inserted; in a rebuild a window that has its in-place layout keeps it unless
    `rebuild` is true.  An insert that is an ID3 chunk gets no JUNK (its room is inside its tag).  The form size is the length of the form minus 8,
    big endian at offset 4 (EA IFF 85); the bytes behind the form are kept.

    Settled here where the text is silent: the P5 rule applies only when the new bytes themselves end with a text chunk (a rewritten ID3 chunk that fills
    its window next to a text chunk joins no run, so it keeps its in-place layout); an insert that is not an ID3 chunk (a run) is followed by a JUNK of
    `padding` payload bytes, none for 0; the bytes behind the form are kept.

    P5 on the planned form (the fix of the review of Task 3): the rules above look at the neighbours a window has in the input, but a neighbour can be
    another window (its room used up, a removed chunk).  So the planned form decides: every chunk of the input belongs to a stretch of adjacent text
    chunks (a chunk that is no text chunk is a stretch of its own), the new bytes of a window to the stretch of the window's first chunk, the inserts to
    a stretch of their own; wherever a text chunk of the planned form stands directly in front of a text chunk of another stretch, the two runs would be
    read as one.  An in-place save with such a join is no in-place save (the windows keep their in-place layouts in the rebuild that follows); a rebuild
    puts an empty JUNK between the two.  D1 with an insertion: the pad byte comes first whenever the bytes written into the form so far end on an odd
    offset (a removal window can copy the odd last chunk as stored, room without its pad byte).

    Q14 as built (Weg 3, decided by the owner 2026-11-12): a further chunk as read (aiff_runs: a second NAME, AUTH, "(c) " or COMT of the form) that becomes
    the first of its ID in the planned form (the chunks of its ID in front of it removed in the same save) gets a stretch of its own, and the chunks behind it
    start a new stretch; the rule above then puts an empty JUNK on each side where it would touch a text chunk of another stretch, so it is read as a run
    of its own and no run that is not named gains it or is lost.  A JUNK that stays between them is enough; a further chunk that stays a further chunk
    changes nothing.

    window_p5 false: the general fields (step 6d, the listed difference).  Their windows have no P5 rule of their own, only the planned form has: a window the
    new bytes fill exactly keeps that in-place layout in the rebuild, and the empty JUNK of the planned form keeps the two runs apart."""
    chunks, form_end = _aiff_head(data)
    windows = aiff_windows(data, rewrites)
    text_ids = set(AIFF_TEXT_CHUNKS)
    segment = []   # P5: the first chunk of the stretch of adjacent text chunks each chunk belongs to
    for i, chunk in enumerate(chunks):
        joined = i > 0 and chunk[0] in text_ids and chunks[i - 1][0] in text_ids
        segment.append(segment[-1] if joined else i)
    layouts = []   # per window: (in-place bytes or None, rebuilt bytes)
    for (first, wlast), ((_, last), new) in zip(windows, rewrites):
        start = chunks[first][1]
        range_end = chunks[last][1] + chunks[last][2]
        end = chunks[wlast][1] + chunks[wlast][2]
        w = end - start
        c = len(new) if new is not None else 0
        assert c % 2 == 0, "a chunk has its pad byte"
        holds_room = wlast > last
        behind_id = chunks[wlast + 1][0] if wlast + 1 < len(chunks) else None
        joins = window_p5 and new is not None and holds_room and behind_id in text_ids and _aiff_ids_of(new)[-1] in text_ids
        in_place = None
        if c == w and not joins:
            in_place = new
        elif w - c >= 8 and (w - c) % 2 == 0 and (w - c - 8) <= max_padding:
            in_place = (new or b"") + _aiff_junk(w - c - 8)
        if new is None:
            rebuilt = data[range_end:end]
            if not rebuilt and first > 0 and behind_id in text_ids and chunks[first - 1][0] in text_ids:
                rebuilt = _aiff_junk(0)
        else:
            rebuilt = new + (_aiff_junk(padding) if padding > 0 or joins else b"")
        layouts.append((in_place, rebuilt))
    ssnd = next((k for k, c in enumerate(chunks) if c[0] == "SSND"), None)
    window_at = {first: k for k, (first, _) in enumerate(windows)}
    new_stretch = len(chunks)   # the stretch of the inserts: no chunk of the input has it

    def assemble(in_place_save):
        """The groups of the planned form in order: (bytes, stretch, the index of the copied chunk or None); the pad byte of D1 has the stretch None."""
        groups = []

        def put_inserts():
            if (12 + sum(len(g[0]) for g in groups)) & 1:   # D1: the bytes written so far end on an odd offset
                groups.append((b"\0", None, None))
            groups.append((_aiff_insert_bytes(inserts, padding), new_stretch, None))

        i = 0
        while i < len(chunks):
            if inserts and i == ssnd:
                put_inserts()
            if i in window_at:
                k = window_at[i]
                p, r = layouts[k]
                groups.append((p if (in_place_save or (not rebuild and p is not None)) else r, segment[i], None))
                i = windows[k][1] + 1
                continue
            _, start, total, _ = chunks[i]
            groups.append((data[start:start + total], segment[i], i))
            i += 1
        if inserts and ssnd is None:
            put_inserts()
        return groups

    def joins(groups):
        """The indexes of the groups whose first chunk is a text chunk directly behind a text chunk of another stretch (P5)."""
        out, prev = [], None
        for g, (b, stretch, _) in enumerate(groups):
            ids = _aiff_ids_of(b) if stretch is not None else []
            if not ids:
                continue
            if prev is not None and prev[0] in text_ids and ids[0] in text_ids and prev[1] != stretch:
                out.append(g)
            prev = (ids[-1], stretch)
        return out

    in_place_save = (not rebuild) and not inserts and all(p is not None for p, _ in layouts)
    groups = assemble(in_place_save)
    # Q14 as built (Weg 3, owner 2026-11-12): a further chunk as read (a second NAME, AUTH, "(c) " or COMT of the form) that the planned form makes the
    # first of its ID gets a stretch of its own, and the chunks behind it start a new one: it is read as a run of its own, never as part of a run beside it.
    # The IDs of the planned form do not depend on the layout a window takes, so the groups of either assembly decide it.
    _, further = aiff_runs([(c[0], b"") for c in chunks])
    seen, isolated = set(), set()
    for b, stretch, index in groups:
        ids = _aiff_ids_of(b) if stretch is not None else []
        for cid in ids:
            if cid in AIFF_ONCE_IDS:
                if index is not None and index in further and cid not in seen:
                    isolated.add(index)
                seen.add(cid)
    if isolated:
        segment = []
        for i, chunk in enumerate(chunks):
            joined = i > 0 and i not in isolated and (i - 1) not in isolated and chunk[0] in text_ids and chunks[i - 1][0] in text_ids
            segment.append(segment[-1] if joined else i)
        groups = assemble(in_place_save)
    if in_place_save and joins(groups):
        in_place_save = False   # P5: the in-place layouts would join two runs
        groups = assemble(False)
    if not in_place_save:
        for g in reversed(joins(groups)):
            groups.insert(g, (_aiff_junk(0), None, None))
    form = bytearray(data[0:12] + b"".join(g[0] for g in groups))
    assert in_place_save is False or len(form) == form_end, "an in-place save keeps the length of the form"
    struct.pack_into(">I", form, 4, len(form) - 8)
    if report is not None:   # the strategy of the reference: True when the save is in place (a dict the caller passes in)
        report["in_place"] = in_place_save
    return bytes(form) + data[form_end:]


def _aiff_insert_bytes(inserts, padding):
    out = b""
    for c in inserts:
        out += c
        if c[0:4] not in (b"ID3 ", b"id3 ") and padding > 0:
            out += _aiff_junk(padding)
    return out


# the helpers of the vector table
C = aiff_comm()
S = aiff_ssnd()
N = ("NAME", b"Old")
U = ("AUTH", b"Abc")
J = lambda n: ("JUNK", bytes(n))   # noqa: E731
FILL = ("    ", bytes(20))
AN = lambda t: ("ANNO", t)   # noqa: E731
I3 = lambda frames, total: ("ID3 ", id3v2_3_tag(frames, total))   # noqa: E731
RUN = lambda *chunks: aiff_run_bytes(chunks)   # noqa: E731
P = aiff_comt_payload
R1 = [("NAME", b"t"), ("AUTH", b"a"), ("ANNO", b"x"), ("ANNO", b"y")]
R2 = [("NAME", b"t"), ("COMT", P([(100, 0, b"c1"), (200, 3, b"c2")])), ("ANNO", b"x")]

# name, input file, rewrites [((first, last), bytes or None)], keyword arguments, what the result must be: chunks [(id, payload size)], id3 (the frames),
# same_length, frames (the number of sample frames), ffprobe (False: the shape is probed against the real tool and ffprobe cannot read it)
VECTORS_AIFF_TAGS_SPEC = [
    # a run of NAME and AUTH with JUNK of 100 behind it, removed in place: one JUNK of the whole window (Q15)
    ("remove_run_in_place", lambda: build_aiff([C, N, U, J(100), S]), [((1, 2), None)], {},
     dict(chunks=[("COMM", 18), ("JUNK", 124), ("SSND", 1608)], same_length=True)),
    # the same as a rebuild: the run goes, the JUNK stays, the form size is patched
    ("remove_run_rebuild", lambda: build_aiff([C, N, U, J(100), S]), [((1, 2), None)], dict(rebuild=True),
     dict(chunks=[("COMM", 18), ("JUNK", 100), ("SSND", 1608)])),
    # a removal whose JUNK would hold more than max_padding gives the rebuild layout
    ("remove_run_above_max_padding", lambda: build_aiff([C, N, U, J(100), S]), [((1, 2), None)], dict(max_padding=50),
     dict(chunks=[("COMM", 18), ("JUNK", 100), ("SSND", 1608)])),
    # D1: an odd last chunk without its pad byte: the window is odd, the removal is a rebuild
    ("remove_odd_last_rebuild", lambda: build_aiff([C, S, ("NAME", b"abc")], nopad_last=True), [((2, 2), None)], {},
     dict(chunks=[("COMM", 18), ("SSND", 1608)])),
    # a rewritten run in place: the new run and one JUNK of the rest
    ("rewrite_run_in_place", lambda: build_aiff([C, N, U, J(100), S]), [((1, 2), RUN(("NAME", b"New title"), U))], {},
     dict(chunks=[("COMM", 18), ("NAME", 9), ("AUTH", 3), ("JUNK", 94), ("SSND", 1608)], same_length=True)),
    # a run that grows without room: the rebuild with a JUNK of `padding`
    ("rewrite_run_grow_rebuild", lambda: build_aiff([C, N, U, S]), [((1, 2), RUN(("NAME", b"New title"), U))], dict(padding=16),
     dict(chunks=[("COMM", 18), ("NAME", 9), ("AUTH", 3), ("JUNK", 16), ("SSND", 1608)])),
    # P5: the new run fills its window exactly, but a text chunk follows: no in-place layout, the rebuild keeps a JUNK between the runs
    ("keep_apart_rest_zero", lambda: build_aiff([C, N, J(0), AN(b"x"), S]), [((1, 1), RUN(("NAME", b"New title12")))], dict(padding=16),
     dict(chunks=[("COMM", 18), ("NAME", 11), ("JUNK", 16), ("ANNO", 1), ("SSND", 1608)])),
    ("keep_apart_padding_zero", lambda: build_aiff([C, N, J(0), AN(b"x"), S]), [((1, 1), RUN(("NAME", b"New title12")))], dict(padding=0),
     dict(chunks=[("COMM", 18), ("NAME", 11), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)])),
    # P5: an ID3 chunk between two runs removed in a rebuild leaves an empty JUNK; in place it is one JUNK of its length
    ("id3_removal_between_runs_rebuild", lambda: build_aiff([C, N, I3(F, 64), AN(b"x"), S]), [((2, 2), None)], dict(rebuild=True),
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)])),
    ("id3_removal_in_place", lambda: build_aiff([C, N, I3(F, 64), AN(b"x"), S]), [((2, 2), None)], {},
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 64), ("ANNO", 1), ("SSND", 1608)], same_length=True)),
    # a rewritten run and a removed ID3 chunk in one save (several windows)
    ("two_windows", lambda: build_aiff([C, N, U, J(100), I3(F, 64), S]), [((1, 2), RUN(("NAME", b"New title"), U)), ((4, 4), None)], {},
     dict(chunks=[("COMM", 18), ("NAME", 9), ("AUTH", 3), ("JUNK", 94), ("JUNK", 64), ("SSND", 1608)], same_length=True)),
    # a window that has its in-place layout keeps it in a rebuild: the grown run is rebuilt, the removed ID3 chunk stays one JUNK of its length
    ("keep_in_place_in_rebuild", lambda: build_aiff([C, N, U, I3(F, 64), S]), [((1, 2), RUN(("NAME", b"New title"), U)), ((3, 3), None)], dict(padding=16),
     dict(chunks=[("COMM", 18), ("NAME", 9), ("AUTH", 3), ("JUNK", 16), ("JUNK", 64), ("SSND", 1608)])),
    # an ID3 chunk rewritten in place (same length)
    ("id3_rewrite_in_place", lambda: build_aiff([C, N, I3(F, 64), S]), [((2, 2), aiff_chunk("ID3 ", id3v2_3_tag(F2, 64)))], {},
     dict(chunks=[("COMM", 18), ("NAME", 3), ("ID3 ", 64), ("SSND", 1608)], id3=F2, same_length=True)),
    # new chunks in front of SSND: the run with its JUNK, then the ID3 chunk
    ("insert_run", lambda: build_aiff([C, S]), [], dict(inserts=[RUN(N)], padding=16),
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 16), ("SSND", 1608)])),
    ("insert_run_and_id3", lambda: build_aiff([C, S]), [], dict(inserts=[RUN(N), aiff_chunk("ID3 ", id3v2_3_tag(F, 80))], padding=16),
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 16), ("ID3 ", 80), ("SSND", 1608)], id3=F)),
    # no SSND (numSampleFrames 0): behind the last chunk, whose missing pad byte comes first
    # (XYZ1: an unknown chunk, which neither FFmpeg nor mutagen treats specially; an APPL would need its 4-byte signature, and FFmpeg reads no text behind it)
    ("insert_no_ssnd_odd_last", lambda: build_aiff([aiff_comm(frames=0), ("XYZ1", b"abc")], nopad_last=True), [], dict(inserts=[RUN(N)], padding=16),
     dict(chunks=[("COMM", 18), ("XYZ1", 3), ("NAME", 3), ("JUNK", 16)], frames=0)),
    # AIFF-C: FVER and COMM are copied, the removal is the same
    ("aifc_remove_in_place", lambda: build_aiff([aiff_fver(), aiff_comm("AIFC"), N, J(100), S], "AIFC"), [((2, 2), None)], {},
     dict(chunks=[("FVER", 4), ("COMM", 38), ("JUNK", 112), ("SSND", 1608)], same_length=True)),
    # the filler counts as room; the writer puts a JUNK there, never a filler
    ("filler_room", lambda: build_aiff([C, N, FILL, S]), [((1, 1), RUN(("NAME", b"New title")))], {},
     dict(chunks=[("COMM", 18), ("NAME", 9), ("JUNK", 14), ("SSND", 1608)], same_length=True)),
    # P5 on the planned form: the new NAME uses up its room in place (the chunk behind the room is an ID3 chunk, no text), and the ID3 chunk is removed
    # in a rebuild (its 64 bytes are above max_padding): the NAME and the ANNO would stand side by side, so an empty JUNK stays between them
    ("p5_room_used_up_beside_removal", lambda: build_aiff([C, N, J(0), I3(F, 64), AN(b"x"), S]),
     [((1, 1), RUN(("NAME", b"New title12"))), ((3, 3), None)], dict(max_padding=50),
     dict(chunks=[("COMM", 18), ("NAME", 11), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)])),
    # the same with the room dropped: a rebuild with padding 0 writes the new NAME without a JUNK, the ID3 chunk behind it goes
    ("p5_room_dropped_beside_removal", lambda: build_aiff([C, N, J(10), I3(F, 64), AN(b"x"), S]),
     [((1, 1), RUN(("NAME", b"New"))), ((3, 3), None)], dict(rebuild=True, padding=0),
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)])),
    # two ID3 chunks side by side between two runs, each removed in its own window: one empty JUNK between the runs
    ("p5_two_id3_removed_between_runs", lambda: build_aiff([C, N, I3(F, 64), ("id3 ", id3v2_3_tag(F, 64)), AN(b"x"), S]),
     [((2, 2), None), ((3, 3), None)], dict(rebuild=True),
     dict(chunks=[("COMM", 18), ("NAME", 3), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)])),
    # P5 refuses only a rest of 0: a rest of 8 is an empty JUNK between the runs, in place
    ("keep_apart_rest_eight_in_place", lambda: build_aiff([C, N, J(100), AN(b"x"), S]), [((1, 1), RUN(("NAME", b"N" * 104)))], {},
     dict(chunks=[("COMM", 18), ("NAME", 104), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], same_length=True)),
    # D1 and an insertion: the removal window takes the odd last chunk (room without its pad byte), which the rebuild copies as stored; the bytes
    # written so far end on an odd offset, so the pad byte comes first and the new ID3 chunk stands on an even offset
    ("insert_after_removal_odd_last", lambda: build_aiff([aiff_comm(frames=0), N, ("JUNK", b"abc")], nopad_last=True), [((1, 1), None)],
     dict(inserts=[aiff_chunk("ID3 ", id3v2_3_tag(F, 80))]),
     dict(chunks=[("COMM", 18), ("JUNK", 3), ("ID3 ", 80)], frames=0, id3=F)),
    # Q14 as built (Weg 3, owner 2026-11-12): [NAME a][AUTH b] is run 1, NAME c a further chunk, [ANNO d] run 2.  The NAME of run 1 removed: NAME c becomes
    # the first NAME of the form and is kept apart as a run of its own (an empty JUNK on each side where it would touch a text chunk of another run), so
    # run 2 neither gains it nor is lost.  In place: the window keeps its JUNK of 2, an empty JUNK goes between NAME c and ANNO d (no in-place save)
    ("q14_isolate_keep_in_place_window", lambda: build_aiff([C, ("NAME", b"a"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]),
     [((1, 2), RUN(("AUTH", b"b")))], {},
     dict(chunks=[("COMM", 18), ("AUTH", 1), ("JUNK", 2), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    ("q14_isolate_rebuild", lambda: build_aiff([C, ("NAME", b"a"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]),
     [((1, 2), RUN(("AUTH", b"b")))], dict(rebuild=True, padding=16),
     dict(chunks=[("COMM", 18), ("AUTH", 1), ("JUNK", 16), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    ("q14_isolate_rebuild_padding_zero", lambda: build_aiff([C, ("NAME", b"a"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]),
     [((1, 2), RUN(("AUTH", b"b")))], dict(rebuild=True, padding=0),
     dict(chunks=[("COMM", 18), ("AUTH", 1), ("JUNK", 0), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    # the run removed as a whole: in place one JUNK of the window, then NAME c and an empty JUNK; a rebuild drops the run (COMM in front is no text chunk)
    ("q14_isolate_remove_run", lambda: build_aiff([C, ("NAME", b"a"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]), [((1, 2), None)], {},
     dict(chunks=[("COMM", 18), ("JUNK", 12), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=2)),
    ("q14_isolate_remove_run_rebuild", lambda: build_aiff([C, ("NAME", b"a"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]), [((1, 2), None)],
     dict(rebuild=True, padding=0),
     dict(chunks=[("COMM", 18), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=2)),
    # the second reproduction: [NAME a], XYZ1, [ANNO x], NAME b further, [ANNO y]; run 1 removed: NAME b between the two ANNO runs, each side an empty JUNK
    # (XYZ1: an unknown chunk, as above)
    ("q14_isolate_between_runs", lambda: build_aiff([C, ("NAME", b"a"), ("XYZ1", b"abcd"), AN(b"x"), ("NAME", b"b"), AN(b"y"), S]), [((1, 1), None)], {},
     dict(chunks=[("COMM", 18), ("JUNK", 2), ("XYZ1", 4), ("ANNO", 1), ("JUNK", 0), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    ("q14_isolate_between_runs_rebuild", lambda: build_aiff([C, ("NAME", b"a"), ("XYZ1", b"abcd"), AN(b"x"), ("NAME", b"b"), AN(b"y"), S]), [((1, 1), None)],
     dict(rebuild=True, padding=0),
     dict(chunks=[("COMM", 18), ("XYZ1", 4), ("ANNO", 1), ("JUNK", 0), ("NAME", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    # a further AUTH that becomes the first AUTH: the same
    ("q14_isolate_further_auth", lambda: build_aiff([C, ("AUTH", b"a"), ("NAME", b"b"), ("AUTH", b"c"), AN(b"d"), S]), [((1, 2), RUN(("NAME", b"b")))], {},
     dict(chunks=[("COMM", 18), ("NAME", 1), ("JUNK", 2), ("AUTH", 1), ("JUNK", 0), ("ANNO", 1), ("SSND", 1608)], runs=3)),
    # a further chunk that stays a further chunk (NAME a stays in front of it): nothing is isolated, the save is in place as before
    ("q14_further_stays", lambda: build_aiff([C, ("NAME", b"a"), ("XYZ1", b"abcd"), ("AUTH", b"b"), ("NAME", b"c"), AN(b"d"), S]), [((3, 3), None)], {},
     dict(chunks=[("COMM", 18), ("NAME", 1), ("XYZ1", 4), ("JUNK", 2), ("NAME", 1), ("ANNO", 1), ("SSND", 1608)], same_length=True, runs=2)),
]

# name, the run as stored, the changes, the run after the changes (written by hand from the rules, not computed)
AIFF_TEXT_CASES = [
    ("title_set", R1, [("field", "Title", b"n")], [("NAME", b"n"), ("AUTH", b"a"), ("ANNO", b"x"), ("ANNO", b"y")]),
    ("title_new_at_end", [("AUTH", b"a")], [("field", "Title", b"n")], [("AUTH", b"a"), ("NAME", b"n")]),
    ("title_remove", R1, [("field", "Title", None)], [("AUTH", b"a"), ("ANNO", b"x"), ("ANNO", b"y")]),
    ("title_empty", R1, [("field", "Title", b"")], [("NAME", b""), ("AUTH", b"a"), ("ANNO", b"x"), ("ANNO", b"y")]),
    ("two_new_in_call_order", [("ANNO", b"x")], [("field", "Artist", b"a"), ("field", "Title", b"t")], [("ANNO", b"x"), ("AUTH", b"a"), ("NAME", b"t")]),
    ("comment_anno_drops_others", R1, [("field", "Comment", b"c")], [("NAME", b"t"), ("AUTH", b"a"), ("ANNO", b"c")]),
    ("comment_comt_drops_others", R2, [("field", "Comment", b"v")], [("NAME", b"t"), ("COMT", P([(100, 0, b"v")]))]),
    ("comment_first_nonempty_anno", [("ANNO", b""), ("ANNO", b"x")], [("field", "Comment", b"c")], [("ANNO", b"c")]),
    ("comment_empty_comt_stays", [("COMT", P([])), ("ANNO", b"x")], [("field", "Comment", b"c")], [("COMT", P([])), ("ANNO", b"c")]),
    ("comment_new_anno", [("NAME", b"t")], [("field", "Comment", b"c")], [("NAME", b"t"), ("ANNO", b"c")]),
    ("comment_empty_value", R1, [("field", "Comment", b"")], [("NAME", b"t"), ("AUTH", b"a"), ("ANNO", b"")]),
    ("comment_remove", R2, [("field", "Comment", None)], [("NAME", b"t")]),
    ("comment_remove_drops_empty_comt", [("NAME", b"t"), ("COMT", P([]))], [("field", "Comment", None)], [("NAME", b"t")]),
    ("set_anno_first", R1, [("set", "ANNO", b"z")], [("NAME", b"t"), ("AUTH", b"a"), ("ANNO", b"z"), ("ANNO", b"y")]),
    ("set_anno_new", [("NAME", b"t")], [("set", "ANNO", b"z")], [("NAME", b"t"), ("ANNO", b"z")]),
    ("set_comt_first_keeps_stamp", R2, [("set", "COMT", b"z")], [("NAME", b"t"), ("COMT", P([(100, 0, b"z"), (200, 3, b"c2")])), ("ANNO", b"x")]),
    ("set_comt_into_empty", [("NAME", b"t"), ("COMT", P([]))], [("set", "COMT", b"z")], [("NAME", b"t"), ("COMT", P([(STAMP, 0, b"z")]))]),
    ("set_comt_new_at_end", [("NAME", b"t"), ("ANNO", b"x")], [("set", "COMT", b"z")], [("NAME", b"t"), ("ANNO", b"x"), ("COMT", P([(STAMP, 0, b"z")]))]),
    ("append_comt", R2, [("append", (1, 0), b"c3")], [("NAME", b"t"), ("COMT", P([(100, 0, b"c1"), (200, 3, b"c2"), (STAMP, 0, b"c3")])), ("ANNO", b"x")]),
    ("append_anno_behind_last_anno", [("ANNO", b"x"), ("NAME", b"t"), ("ANNO", b"y"), ("AUTH", b"a")], [("append", (0, None), b"w")],
     [("ANNO", b"x"), ("NAME", b"t"), ("ANNO", b"y"), ("ANNO", b"w"), ("AUTH", b"a")]),
    ("replace_comment_keeps_stamp", R2, [("replace", (1, 1), b"q")], [("NAME", b"t"), ("COMT", P([(100, 0, b"c1"), (200, 3, b"q")])), ("ANNO", b"x")]),
    ("remove_comment", R2, [("remove", (1, 0))], [("NAME", b"t"), ("COMT", P([(200, 3, b"c2")])), ("ANNO", b"x")]),
    ("remove_last_comment_drops_chunk", [("NAME", b"t"), ("COMT", P([(1, 0, b"c")]))], [("remove", (1, 0))], [("NAME", b"t")]),
    ("remove_all", [("NAME", b"t")], [("remove", (0, None))], []),
    ("comt_trailing_bytes_kept", [("COMT", P([(1, 0, b"a"), (2, 0, b"bb")]) + b"\x01\x02")], [("replace", (0, 1), b"c")],
     [("COMT", P([(1, 0, b"a"), (2, 0, b"c")]) + b"\x01\x02")]),
    ("comt_without_last_pad_copied", [("NAME", b"t"), ("COMT", P([(1, 0, b"abc")])[:-1])], [("field", "Title", b"n")],
     [("NAME", b"n"), ("COMT", P([(1, 0, b"abc")])[:-1])]),
    ("set_back_to_value_before_nul", [("NAME", b"abc\0zz")], [("set", "NAME", b"abc")], [("NAME", b"abc\0zz")]),   # unchanged (P2f)
    ("remove_dropped_is_nothing", R1, [("field", "Comment", b"c"), ("remove", (3, None))], [("NAME", b"t"), ("AUTH", b"a"), ("ANNO", b"c")]),
    ("set_after_field_remove_makes_new", R1, [("field", "Title", None), ("set", "NAME", b"n")], [("AUTH", b"a"), ("ANNO", b"x"), ("ANNO", b"y"), ("NAME", b"n")]),
]
AIFF_TEXT_REFUSALS = [
    ("replace_dropped_refused", R1, [("field", "Comment", b"c"), ("replace", (3, None), b"d")]),
    ("append_dropped_refused", R2, [("field", "Comment", b"v"), ("append", (1, 1), b"d")]),
    ("field_album_refused", R1, [("field", "Album", b"x")]),
    ("key_refused", R1, [("set", "APPL", b"x")]),
    ("key_without_blank_refused", R1, [("set", "(c)", b"x")]),
    ("non_ascii_refused", R1, [("set", "NAME", "café".encode("utf-8"))]),
    ("nul_refused", R1, [("set", "NAME", b"a\0b")]),
    ("comment_too_long_refused", R2, [("set", "COMT", b"x" * 65536)]),
    ("append_on_name_refused", R1, [("append", (0, None), b"x")]),
    ("replace_unknown_refused", R1, [("replace", (9, None), b"x")]),
]
AIFF_STAMPS = [   # (name, aware datetime): the stamps of Q10, printed as stamp_<name>
    ("epoch_1904", datetime(1904, 1, 1, tzinfo=timezone.utc)),
    ("unix_epoch", datetime(1970, 1, 1, tzinfo=timezone.utc)),          # 2,082,844,800 (the published offset of the Macintosh epoch)
    ("before_overflow", datetime(2040, 2, 6, 6, 28, 14, tzinfo=timezone.utc)),
    ("last_second", datetime(2040, 2, 6, 6, 28, 15, tzinfo=timezone.utc)),
    ("overflow", datetime(2040, 2, 6, 6, 28, 16, tzinfo=timezone.utc)),
    ("after_overflow", datetime(2050, 1, 1, tzinfo=timezone.utc)),
]
# the stamps the selftest asserts (the published offset of the Macintosh epoch, and the 32-bit overflow)
AIFF_STAMP_WANT = {"epoch_1904": 0, "unix_epoch": 0x7C25B080, "before_overflow": 0xFFFFFFFE, "last_second": 0xFFFFFFFF, "overflow": 0xFFFFFFFF,
                   "after_overflow": 0xFFFFFFFF}


def vectors_aiff_tags():
    """{name: bytes}: the result of every layout vector and its `_input`; the text cases as aiff_run_bytes of the result and `_input`; the stamps as
    `stamp_<name>` 4 bytes."""
    out = {}
    for name, build, rewrites, kwargs, _ in VECTORS_AIFF_TAGS_SPEC:
        data = build()
        out[name + "_input"] = data
        out[name] = plan_aiff_tags(data, rewrites, **kwargs)
    for name, run, changes, _ in AIFF_TEXT_CASES:
        out[name + "_input"] = aiff_run_bytes(run)
        out[name] = aiff_run_bytes(apply_aiff_text_changes(run, changes, STAMP)[0])
    for name, when in AIFF_STAMPS:
        out["stamp_" + name] = struct.pack(">I", aiff_time_stamp(when))
    return out


def vectors_aiff_tags_print():
    for name, data in vectors_aiff_tags().items():
        print(name, data.hex())
    return 0


def _aiff_tags_vs_ffprobe(parsed, tags, extra=None):
    """ffprobe shows the last NAME, AUTH, '(c) ' and ANNO (aiff_ffprobe_tags, an empty one included in the version tested); COMT is not shown.  ffprobe merges
    the frames of an ID3 chunk into the same tags: `extra` {name: Latin-1 values} are accepted as well."""
    problems = []
    expect = aiff_ffprobe_tags(parsed)
    for name in ("title", "author", "copyright", "comment"):
        accepted = {expect[name]} if name in expect else set()
        accepted |= {v.decode("latin-1") for v in (extra or {}).get(name, ())}
        if tags.get(name) is None and not accepted:
            continue
        if tags.get(name) not in accepted:
            problems.append("ffprobe %s %r not in %r" % (name, tags.get(name), sorted(accepted)))
    return problems


def _aiff_stream_problems(probe, frames):
    stream = probe["streams"][0]
    if int(stream["sample_rate"]) != 8000 or samples_of(stream, probe["format"], 8000) != frames:
        return ["ffprobe stream %r" % ((stream.get("sample_rate"), stream.get("duration_ts")),)]
    return []


def _selftest_aiff_tags_checks(name, spec_input, result, rewrites, want, work, ffprobe_ok, AIFF):
    """The problems of one vector: form size, the chunk layout, SSND, the chunks and runs that are not named, ffprobe (the stream and the text) and mutagen
    (the ID3 chunk)."""
    problems = []
    parsed = parse_aiff(result)
    if not parsed["tiles"]:
        problems.append("the chunks do not end exactly at the end of the form")
    if parsed["declared"] != len(result) - 8:
        problems.append("the form size is %d, the length minus 8 is %d" % (parsed["declared"], len(result) - 8))
    got = [(c, len(p)) for c, p in parsed["chunks"]]
    if got != want["chunks"]:
        problems.append("chunks %r != %r" % (got, want["chunks"]))
    if want.get("same_length") and len(result) != len(spec_input):
        problems.append("the length changed in an in-place save: %d -> %d" % (len(spec_input), len(result)))
    old = parse_aiff(spec_input)
    ssnd_in = [p for c, p in old["chunks"] if c == "SSND"]
    ssnd_out = [p for c, p in parsed["chunks"] if c == "SSND"]
    if ssnd_in != ssnd_out:
        problems.append("SSND changed")
    # every chunk of the input that is in no window comes back byte for byte, in order
    chunks, _ = _aiff_head(spec_input)
    named = set()
    for first, wlast in aiff_windows(spec_input, rewrites):
        named.update(range(first, wlast + 1))
    at = 12
    for k, (cid, start, total, size) in enumerate(chunks):
        if k in named:
            continue
        found = result.find(spec_input[start:start + total], at)
        if found < 0:
            problems.append("the chunk %d (%s) that is not named does not come back byte for byte" % (k, cid))
            break
        at = found + total
    # P5: every run outside the windows reads back with the same chunks
    runs_in, _ = aiff_runs(old["chunks"])
    runs_out, _ = aiff_runs(parsed["chunks"])
    after = [[parsed["chunks"][i] for i in run] for run in runs_out]
    for run in runs_in:
        if any(i in named for i in run):
            continue
        content = [old["chunks"][i] for i in run]
        if content in after:
            after.remove(content)
        else:
            problems.append("the run of the chunks %d..%d outside the windows does not read back as it was" % (run[0], run[-1]))
    if "runs" in want and len(runs_out) != want["runs"]:
        problems.append("%d runs read back, %d expected" % (len(runs_out), want["runs"]))
    path =os.path.join(work, name + ".aif")
    with open(path, "wb") as f:
        f.write(result)
    if ffprobe_ok and want.get("ffprobe", True):
        probe, error = ffprobe(path)
        if probe is None:
            problems.append("ffprobe cannot read it: " + (error.splitlines()[-1] if error else "failed"))
        else:
            problems += _aiff_stream_problems(probe, want.get("frames", FRAMES))
            tags = {k.lower(): v for k, v in list(probe["format"].get("tags", {}).items()) + list(probe["streams"][0].get("tags", {}).items())}
            extra = {"title": {t for f, t in want.get("id3", []) if f == "TIT2"}, "artist": {t for f, t in want.get("id3", []) if f == "TPE1"}}
            problems += _aiff_tags_vs_ffprobe(parsed, tags, extra)
    if AIFF is not None and "id3" in want:
        try:
            tags = AIFF(path).tags
        except Exception as exc:  # noqa: BLE001
            tags, problems = None, problems + ["mutagen cannot read it: %s" % exc]
        for frame, text in want["id3"]:
            have = tags.get(frame) if tags is not None else None
            if have is None or str(have.text[0]).encode("latin-1") != text:
                problems.append("mutagen %s %r != %r" % (frame, None if have is None else str(have.text[0]), text))
    return problems


def selftest_aiff_tags():
    import shutil
    import tempfile
    ffprobe_ok = shutil.which("ffprobe") is not None
    if not ffprobe_ok:
        print("SKIP ffprobe: not found on the PATH")
    try:
        from mutagen.aiff import AIFF
    except ImportError:
        AIFF = None
        print("SKIP mutagen: not installed for this interpreter")
    print("note: no tool reads COMT (ffprobe does not show it, mutagen reads no text chunk): its bytes are checked against parse_comt of the reference only")
    work = tempfile.mkdtemp(prefix="ag4-aiff-tags-")
    rows = []
    try:
        for name, build, rewrites, kwargs, want in VECTORS_AIFF_TAGS_SPEC:
            spec_input = build()
            try:
                result = plan_aiff_tags(spec_input, rewrites, **kwargs)
            except AssertionError as exc:
                rows.append((name, ["plan_aiff_tags: %s" % exc]))
                continue
            rows.append((name, _selftest_aiff_tags_checks(name, spec_input, result, rewrites, want, work, ffprobe_ok, AIFF)))
        for name, run, changes, expected in AIFF_TEXT_CASES:
            problems = []
            got, unchanged = apply_aiff_text_changes(run, changes, STAMP)
            if got != expected:
                problems.append("apply_aiff_text_changes gave %r, expected %r" % (got, expected))
            if unchanged != (got == run):
                problems.append("unchanged is %s for a run that %s" % (unchanged, "is the same" if got == run else "differs"))
            data = build_aiff([C] + list(got) + [S])
            parsed = parse_aiff(data)
            if not parsed["tiles"] or parsed["declared"] != len(data) - 8:
                problems.append("the built file does not tile")
            want_texts = [(i, _aiff_cut(p).decode("latin-1")) for i, p in expected if i in ("NAME", "AUTH", "(c) ", "ANNO")]
            if parsed["texts"] != want_texts:
                problems.append("the texts read back %r != %r" % (parsed["texts"], want_texts))
            want_comts = [[(s, m, _aiff_cut(t).decode("latin-1")) for s, m, t in parse_comt(p)] for i, p in expected if i == "COMT"]
            if parsed["comts"] != want_comts:
                problems.append("parse_comt reads %r != %r" % (parsed["comts"], want_comts))
            runs, further = aiff_runs(parsed["chunks"])
            if runs != ([list(range(1, 1 + len(expected)))] if expected else []) or further:
                problems.append("the chunks are not one run: %r, further %r" % (runs, further))
            path = os.path.join(work, name + ".aif")
            with open(path, "wb") as f:
                f.write(data)
            if ffprobe_ok:
                probe, error = ffprobe(path)
                if probe is None:
                    problems.append("ffprobe cannot read it: " + (error.splitlines()[-1] if error else "failed"))
                else:
                    tags = {k.lower(): v for k, v in list(probe["format"].get("tags", {}).items()) + list(probe["streams"][0].get("tags", {}).items())}
                    problems += _aiff_tags_vs_ffprobe(parsed, tags)
            if AIFF is not None:
                try:
                    AIFF(path)
                except Exception as exc:  # noqa: BLE001
                    problems.append("mutagen cannot open it: %s" % exc)
            rows.append((name, problems))
        for name, run, changes in AIFF_TEXT_REFUSALS:
            try:
                apply_aiff_text_changes(run, changes, STAMP)
                rows.append((name, ["no refusal"]))
            except AiffChangeError:
                rows.append((name, []))
        for name, when in AIFF_STAMPS:
            stamp = aiff_time_stamp(when)
            rows.append(("stamp_" + name, [] if stamp == AIFF_STAMP_WANT[name] else ["stamp %#010x, %#010x expected" % (stamp, AIFF_STAMP_WANT[name])]))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    failures = 0
    for name, problems in rows:
        print("%s %s%s" % ("FAIL" if problems else "PASS", name, (": " + "; ".join(problems)) if problems else ""))
        failures += 1 if problems else 0
    print("%d cases (%d vectors, %d text cases, %d refusals, %d stamps), %d failed"
          % (len(rows), len(VECTORS_AIFF_TAGS_SPEC), len(AIFF_TEXT_CASES), len(AIFF_TEXT_REFUSALS), len(AIFF_STAMPS), failures))
    return 0 if failures == 0 else 1


def main(argv):
    if len(argv) == 2 and argv[1] == "--vectors-wav-tags":
        return vectors_wav_tags_print()
    if len(argv) == 2 and argv[1] == "--selftest-wav-tags":
        return selftest_wav_tags()
    if len(argv) == 2 and argv[1] == "--vectors-aiff-tags":
        return vectors_aiff_tags_print()
    if len(argv) == 2 and argv[1] == "--selftest-aiff-tags":
        return selftest_aiff_tags()
    if len(argv) in (3, 5) and argv[1] == "--selftest-write":
        return selftest_write(argv[2], argv[4] if len(argv) == 5 and argv[3] == "--keep" else None)
    if len(argv) == 3 and argv[1] == "--selftest":
        return selftest(argv[2])
    if len(argv) == 3 and argv[1] == "--analyze":
        print(json.dumps(analyze(argv[2]), default=str))
        return 0
    if len(argv) == 3 and argv[1] == "--ext80":
        print(ext80_to_rate(bytes.fromhex(argv[2])))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="replace")   # the notes hold texts a console code page may not
    sys.exit(main(sys.argv))
