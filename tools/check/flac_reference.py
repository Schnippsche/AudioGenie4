"""An independent reading of native FLAC files, written from RFC 9639 (never from the C++ code), and the check of the test builder.

  python -I flac_reference.py --analyze <file>       the blocks, the frames and the derived values as JSON
  python -I flac_reference.py --selftest <dir>       every file of the directory (written by the hidden Catch2 test [.flac-builder-export],
                                                     with manifest.json) against the manifest, ffprobe and the reference decoder `flac -t`
  python -I flac_reference.py --selftest-write <ag4.dll> [--keep <dir>]
                                                     FLAC files made by ffmpeg and metaflac, edited and saved through the C API of <ag4.dll>
                                                     (copies in a temp directory), against this file's model of the saved chain (the comment
                                                     builder, the window of comment and padding), `flac -t`, `metaflac --list` and
                                                     `--export-tags-to`, mutagen and ffprobe
  python -I flac_reference.py --vectors-tags         `name hex` of the chain vectors and the comment cases of writing per tag
  python -I flac_reference.py --selftest-tags        those files (STREAMINFO and frames written here) against `flac -t`, `metaflac --list`, mutagen,
                                                     and the edits of `metaflac` itself; and the picture vectors (step 5: the PICTURE block of RFC 9639
                                                     8.8, the changed and the new run of PICTURE blocks) against `metaflac --list` (every field of every
                                                     picture), mutagen `FLAC.pictures` and ffprobe's `attached_pic` streams
  python -I flac_reference.py --vectors-pictures     `name hex` of the picture vectors (the input file, the file after the changes, the PICTURE payloads)
  python -I flac_reference.py --probe-run-join <ag4.dll>
                                                     step 4 of the pictures plan (fixed in Task 4a: two runs): [STREAMINFO][PICTURE a][VORBIS_COMMENT][PICTURE b] with the comment
                                                     removed under AlwaysRebuild and PaddingFlac 0, through the DLL and through this reference: how many
                                                     runs of PICTURE blocks does the file read as afterwards?

The self test is the builder's proof (lesson L10): "a valid FLAC file" is what ffprobe and libFLAC accept, with the MD5 of the samples (RFC 9639
8.2) checked by the decoder, not what the library under test says.  ffprobe is skipped with a note when it is not on the PATH, `flac -t` (run in
WSL, `flac` 1.5.0 installed in the distribution `Ubuntu`) with a note when WSL or `flac` is missing.

The rules this reader applies:
  * Decision 4 (the duration): STREAMINFO total samples, exact; if it is 0 (unknown), from the last frame: its first sample (variable block size)
    or its frame number x the fixed block size, plus its block size.
  * Decision 5 (the audio range): [first frame, end of the stream); the exact end is the end of the last frame, where its subframes end
    (walked bit by bit, RFC 9639 9.2) and its CRC-16 holds.
"""
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

# ---- the CRCs, table driven from the polynomials (RFC 9639 9.1.8 and 9.3); the C++ builder computes them bitwise

def _table8(poly):
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = ((c << 1) ^ poly) & 0xFF if c & 0x80 else (c << 1) & 0xFF
        table.append(c)
    return table


def _table16(poly):
    table = []
    for i in range(256):
        c = i << 8
        for _ in range(8):
            c = ((c << 1) ^ poly) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
        table.append(c)
    return table


T8 = _table8(0x07)        # x^8 + x^2 + x + 1
T16 = _table16(0x8005)    # x^16 + x^15 + x^2 + 1


def crc8(data, crc=0):
    for b in data:
        crc = T8[crc ^ b]
    return crc


def crc16(data, crc=0):
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ T16[(crc >> 8) ^ b]
    return crc


# ---- the frame header (RFC 9639 9.1)

BLOCK_SIZES = {1: 192, 2: 576, 3: 1152, 4: 2304, 5: 4608, 8: 256, 9: 512, 10: 1024, 11: 2048, 12: 4096, 13: 8192, 14: 16384, 15: 32768}
SAMPLE_RATES = {1: 88200, 2: 176400, 3: 192000, 4: 8000, 5: 16000, 6: 22050, 7: 24000, 8: 32000, 9: 44100, 10: 48000, 11: 96000}
BIT_DEPTHS = {1: 8, 2: 12, 4: 16, 5: 20, 6: 24, 7: 32}


def parse_frame_header(data, pos, streaminfo=None):
    """The frame header at `pos` or None when it is not a valid one (sync, reserved and forbidden values, CRC-8).  streaminfo: the dict of
    parse_streaminfo, used for the values that are stored only there."""
    if pos + 6 > len(data) or data[pos] != 0xFF or (data[pos + 1] & 0xFE) != 0xF8:
        return None
    variable = data[pos + 1] & 1
    bs_code, sr_code = data[pos + 2] >> 4, data[pos + 2] & 15
    ch_code, depth_code, reserved = data[pos + 3] >> 4, (data[pos + 3] >> 1) & 7, data[pos + 3] & 1
    if bs_code == 0 or sr_code == 15 or ch_code > 10 or depth_code == 3 or reserved:
        return None
    first = data[pos + 4]
    if first < 0x80:
        n = 1
    elif first < 0xC0:
        n = 0   # a continuation byte cannot start a number
    elif first >= 0xFE:
        n = 7 if first == 0xFE else 0
    else:
        n = 0
        while first & (0x80 >> n):
            n += 1
    if n == 0 or n == 8 or pos + 4 + n > len(data):
        return None
    number = first & (0x7F >> n) if n > 1 else first
    for i in range(1, n):
        c = data[pos + 4 + i]
        if c & 0xC0 != 0x80:
            return None
        number = (number << 6) | (c & 0x3F)
    p = pos + 4 + n
    if bs_code == 6:
        block = data[p] + 1 if p < len(data) else 0
        p += 1
    elif bs_code == 7:
        if p + 2 > len(data):
            return None
        block = struct.unpack(">H", data[p:p + 2])[0] + 1
        p += 2
        if block == 65536:
            return None   # 9.1.6: forbidden
    else:
        block = BLOCK_SIZES[bs_code]
    if sr_code == 12:
        rate = data[p] * 1000 if p < len(data) else 0
        p += 1
    elif sr_code in (13, 14):
        if p + 2 > len(data):
            return None
        rate = struct.unpack(">H", data[p:p + 2])[0] * (10 if sr_code == 14 else 1)
        p += 2
    elif sr_code == 0:
        rate = streaminfo["rate"] if streaminfo else 0
    else:
        rate = SAMPLE_RATES[sr_code]
    if p >= len(data) or data[p] != crc8(data[pos:p]):
        return None
    if variable == 0 and number >= 1 << 31:
        return None   # 9.1.5: a frame number fits 31 bits
    if ch_code <= 7:
        channels = ch_code + 1
    else:
        channels = 2
    bits = BIT_DEPTHS[depth_code] if depth_code else (streaminfo["bits"] if streaminfo else 0)
    return {"variable": bool(variable), "number": number, "block_size": block, "rate": rate, "channels": channels, "channels_code": ch_code,
            "bits": bits, "length": p + 1 - pos, "block_code": bs_code, "rate_code": sr_code, "bits_code": depth_code}


# ---- the end of a frame (RFC 9639 9.2, 9.3): the subframes walked bit by bit, then the footer CRC-16

class _Bits:
    """The bits of data[:limit], most significant first, from the bit position `bit`.  EOFError instead of reading past the limit."""

    def __init__(self, data, bit, limit):
        self.data, self.bit, self.limit = data, bit, limit * 8

    def read(self, n):
        if n == 0:
            return 0
        end = self.bit + n
        if end > self.limit:
            raise EOFError
        first, last = self.bit >> 3, (end + 7) >> 3
        value = (int.from_bytes(self.data[first:last], "big") >> ((last << 3) - end)) & ((1 << n) - 1)
        self.bit = end
        return value

    def skip(self, n):
        if self.bit + n > self.limit:
            raise EOFError
        self.bit += n

    def unary(self):
        """The zero bits up to a one bit (consumed)."""
        count = 0
        while True:
            if self.bit >= self.limit:
                raise EOFError
            offset = self.bit & 7
            rest = self.data[self.bit >> 3] & (0xFF >> offset)
            if rest == 0:
                count += 8 - offset
                self.bit += 8 - offset
                continue
            zeros = (7 - offset) - (rest.bit_length() - 1)
            self.bit += zeros + 1
            return count + zeros


def frame_end(data, pos, header, limit=None):
    """The end of the frame at `pos` (behind its footer) when its subframes (9.2) end inside the data and the CRC-16 (9.3) holds, else None."""
    limit = len(data) if limit is None else limit
    r = _Bits(data, (pos + header["length"]) * 8, limit)
    n = header["block_size"]
    code = header["channels_code"]
    try:
        for ch in range(header["channels"]):
            bps = header["bits"]
            if (code in (8, 10) and ch == 1) or (code == 9 and ch == 0):
                bps += 1                                    # the side channel (9.2.3)
            if r.read(1):
                return None                                 # the zero bit
            kind = r.read(6)
            if r.read(1):                                   # wasted bits: unary k - 1
                bps -= r.unary() + 1
                if bps < 1:
                    return None
            if kind == 0:
                r.skip(bps)
            elif kind == 1:
                r.skip(bps * n)
            elif 8 <= kind <= 12 or kind >= 32:
                order = kind - 8 if kind <= 12 else kind - 31
                r.skip(order * bps)                         # warm-up samples
                if kind >= 32:
                    precision = r.read(4) + 1
                    if precision == 16:
                        return None                         # 0b1111 is forbidden
                    if r.read(5) & 0x10:
                        return None                         # a negative shift is forbidden
                    r.skip(order * precision)
                method = r.read(2)
                if method > 1:
                    return None
                parameter_bits = 4 + method
                escape = (1 << parameter_bits) - 1
                partition_order = r.read(4)
                per_partition = n >> partition_order
                # RFC 9639 9.2.7: evenly divisible, and (block size >> partition order) larger than the predictor order
                if per_partition << partition_order != n or per_partition <= order:
                    return None
                for part in range(1 << partition_order):
                    count = per_partition - (order if part == 0 else 0)
                    parameter = r.read(parameter_bits)
                    if parameter == escape:
                        r.skip(r.read(5) * count)
                    else:
                        for _ in range(count):
                            r.unary()
                            r.skip(parameter)
            else:
                return None                                 # reserved subframe types
        if r.read((8 - (r.bit & 7)) & 7):
            return None                                     # the zero bits up to the byte boundary
        end = (r.bit >> 3) + 2
    except EOFError:
        return None
    if end > limit or crc16(data[pos:end - 2]) != struct.unpack(">H", data[end - 2:end])[0]:
        return None
    return end


# ---- the metadata blocks (RFC 9639 8)

def parse_streaminfo(b):
    v = int.from_bytes(b[10:18], "big")   # 20 + 3 + 5 + 36 bits
    return {"min_block": struct.unpack(">H", b[0:2])[0], "max_block": struct.unpack(">H", b[2:4])[0],
            "min_frame": int.from_bytes(b[4:7], "big"), "max_frame": int.from_bytes(b[7:10], "big"),
            "rate": v >> 44, "channels": ((v >> 41) & 7) + 1, "bits": ((v >> 36) & 31) + 1, "total_samples": v & ((1 << 36) - 1),
            "md5": b[18:34].hex()}


def parse_vorbis_comment(b):
    pos = 0
    n = struct.unpack("<I", b[pos:pos + 4])[0]
    vendor = b[4:4 + n].decode("utf-8", "replace")
    pos = 4 + n
    count = struct.unpack("<I", b[pos:pos + 4])[0]
    pos += 4
    fields = []
    for _ in range(count):
        n = struct.unpack("<I", b[pos:pos + 4])[0]
        fields.append(b[pos + 4:pos + 4 + n].decode("utf-8", "replace"))
        pos += 4 + n
    return vendor, fields


def parse_picture(b):
    pos = 0

    def u32():
        nonlocal pos
        v = struct.unpack(">I", b[pos:pos + 4])[0]
        pos += 4
        return v
    ptype = u32()
    n = u32()
    mime = b[pos:pos + n].decode("ascii", "replace")
    pos += n
    n = u32()
    description = b[pos:pos + n].decode("utf-8", "replace")
    pos += n
    width, height, depth, colors, size = u32(), u32(), u32(), u32(), u32()
    return {"type": ptype, "mime": mime, "description": description, "width": width, "height": height, "depth": depth, "colors": colors,
            "size": size, "data_ok": pos + size == len(b), "data": b[pos:pos + 8].hex()}


def parse_cuesheet(b):
    lead_in = struct.unpack(">Q", b[128:136])[0]
    cd_da = bool(b[136] & 0x80)
    tracks = []
    pos = 396
    for _ in range(b[395]):
        offset = struct.unpack(">Q", b[pos:pos + 8])[0]
        number = b[pos + 8]
        isrc = b[pos + 9:pos + 21]
        flags = b[pos + 21]
        indexes = []
        count = b[pos + 35]
        pos += 36
        for _ in range(count):
            indexes.append((struct.unpack(">Q", b[pos:pos + 8])[0], b[pos + 8]))
            pos += 12
        tracks.append({"offset": offset, "number": number, "isrc": isrc.rstrip(b"\0").decode("ascii"), "non_audio": bool(flags & 0x80),
                       "pre_emphasis": bool(flags & 0x40), "indexes": indexes})
    return {"catalog": b[0:128].rstrip(b"\0").decode("ascii"), "lead_in": lead_in, "cd_da": cd_da, "tracks": tracks, "end": pos}


def parse_seektable(b):
    points = []
    for i in range(0, len(b) - len(b) % 18, 18):
        points.append(struct.unpack(">QQH", b[i:i + 18]))
    return points


def analyze(path):
    """Everything this reference derives from a FLAC file: the blocks, the frames (found by header and checksum), the values and the ranges."""
    with open(path, "rb") as f:
        return analyze_data(f.read())


def analyze_data(data):
    """analyze() for the bytes of a file that start with `fLaC` (the caller strips a tag in front and adds its length to the offsets)."""
    out = {"size": len(data), "problems": [], "blocks": [], "tags": {}, "vendor": None, "fields": [], "pictures": [], "frames": []}
    if data[:4] != b"fLaC":
        out["problems"].append("no fLaC signature")
        return out
    pos = 4
    streaminfo = None
    while True:
        if pos + 4 > len(data):
            out["problems"].append("metadata block header past the end")
            return out
        last, btype = data[pos] >> 7, data[pos] & 0x7F
        size = int.from_bytes(data[pos + 1:pos + 4], "big")
        body = data[pos + 4:pos + 4 + size]
        if btype == 127 or pos + 4 + size > len(data):
            out["problems"].append("bad metadata block at %d" % pos)
            return out
        out["blocks"].append({"type": btype, "offset": pos, "size": size, "last": bool(last)})
        try:
            if btype == 0:
                streaminfo = parse_streaminfo(body)
                out["streaminfo"] = streaminfo
            elif btype == 3:
                out["seektable"] = parse_seektable(body)
            elif btype == 4:
                out["vendor"], out["fields"] = parse_vorbis_comment(body)
                for field in out["fields"]:
                    name, _, value = field.partition("=")
                    key = name.lower()
                    out["tags"][key] = out["tags"][key] + "; " + value if key in out["tags"] else value
                for field in out["fields"]:
                    if field.upper().startswith("WAVEFORMATEXTENSIBLE_CHANNEL_MASK="):
                        out["channel_mask"] = field.partition("=")[2]
            elif btype == 5:
                out["cuesheet"] = parse_cuesheet(body)
            elif btype == 6:
                out["pictures"].append(parse_picture(body))
        except (ValueError, IndexError, struct.error) as e:
            out['problems'].append('metadata block type %d does not parse: %s' % (btype, e))
        pos += 4 + size
        if last:
            break
    out["first_frame"] = pos
    if streaminfo is None:
        out["problems"].append("no STREAMINFO")
        return out
    # the frames, one behind the other: a header with a valid CRC-8, its end from its subframes and the CRC-16 (frame_end); behind the last
    # frame the bytes that start no frame are "behind" (no problem: the specification has nothing there, the reader reports them)
    frames = []
    start = pos
    out["behind"] = 0
    while start < len(data):
        header = parse_frame_header(data, start, streaminfo)
        if header is None:
            if frames:
                out["behind"] = len(data) - start
            else:
                out["problems"].append("no valid frame header at %d" % start)
            break
        end = frame_end(data, start, header)
        if end is None:
            out["problems"].append("the frame at %d does not end in a valid CRC-16" % start)
            break
        header["offset"], header["end"] = start, end
        frames.append(header)
        start = end
    out["frames"] = frames
    position = 0
    for i, fr in enumerate(frames):
        expected = position if fr["variable"] else i
        if fr["number"] != expected:
            out["problems"].append("frame %d: coded number %d != %d" % (i, fr["number"], expected))
        position += fr["block_size"]
    out["samples"] = position
    out["variable"] = bool(frames and frames[0]["variable"])
    # Decision 4: STREAMINFO total samples; else the last frame
    if streaminfo["total_samples"]:
        out["duration_samples"] = streaminfo["total_samples"]
    elif frames:
        last = frames[-1]
        fixed = streaminfo["min_block"]
        out["duration_samples"] = (last["number"] if last["variable"] else last["number"] * fixed) + last["block_size"]
    else:
        out["duration_samples"] = 0
    # Decision 5: the range from the first frame to the end of the stream; the exact end is the end of the last valid frame
    out["audio_range"] = (out["first_frame"], len(data))
    out["audio_exact_end"] = frames[-1]["end"] if frames else out["first_frame"]
    return out


# ---- the self test

FFMPEG_NAMES = {"tracknumber": "track", "discnumber": "disc", "albumartist": "album_artist"}

def ffprobe(path):
    result = subprocess.run(["ffprobe", "-v", "error", "-count_packets", "-show_streams", "-show_format", "-of", "json", path], capture_output=True)
    if result.returncode != 0:
        return None, result.stderr.decode("utf-8", "replace").strip()
    return json.loads(result.stdout.decode("utf-8")), ""


def wsl_path(path):
    p = os.path.abspath(path).replace("\\", "/")
    if len(p) > 1 and p[1] == ":":
        p = "/mnt/" + p[0].lower() + p[2:]
    return p


def flac_test(paths):
    """`flac -t -s` on every file in WSL: {path: (exit code, message)}; None when WSL or flac is not available."""
    probe = subprocess.run(["wsl.exe", "-d", "Ubuntu", "--", "flac", "--version"], capture_output=True)
    if probe.returncode != 0:
        return None
    # the loop goes through a script file: quotes inside a wsl.exe argument do not survive the Windows command line
    script = 'for f in "$@"; do out=$(flac -t -s "$f" 2>&1); echo "@@@ $? $f"; echo "$out"; done\n'
    handle, script_path = tempfile.mkstemp(suffix=".sh")
    with os.fdopen(handle, "wb") as f:
        f.write(script.encode("ascii"))
    try:
        result = subprocess.run(["wsl.exe", "-d", "Ubuntu", "--", "sh", wsl_path(script_path)] + [wsl_path(p) for p in paths], capture_output=True)
    finally:
        os.remove(script_path)
    text = result.stdout.decode("utf-8", "replace").replace("\r", "")
    results = {}
    by_wsl = {wsl_path(p): p for p in paths}
    current = None
    for line in text.split("\n"):
        if line.startswith("@@@ "):
            _, code, name = line.split(" ", 2)
            current = by_wsl.get(name)
            if current is not None:
                results[current] = [int(code), ""]
        elif current is not None and line.strip():
            results[current][1] += line.strip() + " "
    return {k: (v[0], v[1].strip()) for k, v in results.items()}


def selftest(directory):
    with open(os.path.join(directory, "manifest.json"), encoding="utf-8") as f:
        manifest = json.load(f)["files"]
    paths = [os.path.join(directory, m["name"]) for m in manifest]
    have_ffprobe = subprocess.run(["where.exe", "ffprobe"], capture_output=True).returncode == 0 if os.name == "nt" else \
        subprocess.run(["which", "ffprobe"], capture_output=True).returncode == 0
    flac_results = flac_test(paths)
    notes = []
    if not have_ffprobe:
        notes.append("SKIP ffprobe: not found on the PATH")
    if flac_results is None:
        notes.append("SKIP flac -t: WSL or flac is not available")
    rows = []
    failures = 0
    for m, path in zip(manifest, paths):
        problems = []
        a = analyze(path)
        problems += a["problems"]
        si = a.get("streaminfo", {})
        want_blocks = m["blocks"]
        if [b["type"] for b in a["blocks"]] != want_blocks:
            problems.append("analyze blocks %r != %r" % ([b["type"] for b in a["blocks"]], want_blocks))
        if [b["last"] for b in a["blocks"]] != [False] * (len(want_blocks) - 1) + [True]:
            problems.append("analyze last-block flags %r" % [b["last"] for b in a["blocks"]])
        for key, want in (("rate", m["rate"]), ("channels", m["channels"]), ("bits", m["bits"])):
            if si.get(key) != want:
                problems.append("analyze streaminfo %s %r != %r" % (key, si.get(key), want))
        if si.get("total_samples") != m["streaminfo_total"]:
            problems.append("analyze streaminfo total %r != %r" % (si.get("total_samples"), m["streaminfo_total"]))
        if (si.get("md5", "0" * 32) != "0" * 32) != m["md5"]:
            problems.append("analyze md5 set %r != %r" % (si.get("md5", "0" * 32) != "0" * 32, m["md5"]))
        if a.get("samples") != m["samples"]:
            problems.append("analyze samples %r != %r" % (a.get("samples"), m["samples"]))
        if a.get("duration_samples") != m["samples"]:
            problems.append("analyze duration %r != %r" % (a.get("duration_samples"), m["samples"]))
        if len(a["frames"]) != m["frames"]:
            problems.append("analyze frames %d != %d" % (len(a["frames"]), m["frames"]))
        if a.get("variable") != m["variable"]:
            problems.append("analyze variable %r != %r" % (a.get("variable"), m["variable"]))
        if a.get("first_frame") != m["first_frame"]:
            problems.append("analyze first frame %r != %r" % (a.get("first_frame"), m["first_frame"]))
        if a.get("audio_range") != (m["first_frame"], m["file_size"]) or a.get("audio_exact_end") != m["file_size"]:
            problems.append("analyze audio range %r / %r != (%d, %d)" % (a.get("audio_range"), a.get("audio_exact_end"), m["first_frame"], m["file_size"]))
        if si.get("min_frame") != (min(f["end"] - f["offset"] for f in a["frames"]) if a["frames"] else 0) or \
                si.get("max_frame") != (max(f["end"] - f["offset"] for f in a["frames"]) if a["frames"] else 0):
            problems.append("analyze frame sizes %r..%r" % (si.get("min_frame"), si.get("max_frame")))
        for key, want in m["tags"].items():
            if a["tags"].get(key) != want:
                problems.append("analyze tag %s %r != %r" % (key, a["tags"].get(key), want))
        if len(a["pictures"]) != m["pictures"]:
            problems.append("analyze pictures %d != %d" % (len(a["pictures"]), m["pictures"]))
        for p in a["pictures"]:
            if not p["data_ok"]:
                problems.append("analyze picture length does not fit the block")
        if m["channel_mask"] and a.get("channel_mask") != m["channel_mask"]:
            problems.append("analyze channel mask %r != %r" % (a.get("channel_mask"), m["channel_mask"]))
        # ffprobe
        reader = []
        if have_ffprobe and m["external_reader"]:
            reader.append("ffprobe")
            probe, error = ffprobe(path)
            if probe is None:
                problems.append("ffprobe cannot read it: " + (error.splitlines()[-1] if error else "failed"))
            else:
                audio = [s for s in probe["streams"] if s.get("codec_type") == "audio"]
                pictures = [s for s in probe["streams"] if s.get("disposition", {}).get("attached_pic")]
                if len(audio) != 1:
                    problems.append("ffprobe audio streams %d" % len(audio))
                else:
                    stream = audio[0]
                    if int(stream["sample_rate"]) != m["rate"]:
                        problems.append("ffprobe rate %s != %d" % (stream["sample_rate"], m["rate"]))
                    if int(stream["channels"]) != m["channels"]:
                        problems.append("ffprobe channels %s != %d" % (stream["channels"], m["channels"]))
                    bits = int(stream.get("bits_per_raw_sample") or 0)
                    if bits != m["bits"]:
                        problems.append("ffprobe bits %d != %d" % (bits, m["bits"]))
                    if m["streaminfo_total"]:
                        if stream.get("duration_ts") != m["samples"]:
                            problems.append("ffprobe duration_ts %r != %d" % (stream.get("duration_ts"), m["samples"]))
                    if int(stream.get("nb_read_packets", -1)) != m["frames"]:
                        problems.append("ffprobe packets %s != %d" % (stream.get("nb_read_packets"), m["frames"]))
                tags = {k.lower(): v for k, v in list(probe["format"].get("tags", {}).items()) + list(audio[0].get("tags", {}).items())} if audio else {}
                for key, want in m["tags"].items():
                    # ffmpeg renames TRACKNUMBER to "track" and joins repeated fields with ";"
                    got = tags.get(FFMPEG_NAMES.get(key, key))
                    if got != want.replace("; ", ";"):
                        problems.append("ffprobe tag %s %r != %r" % (key, got, want))
                if len(pictures) != m["pictures"]:
                    problems.append("ffprobe pictures %d != %d" % (len(pictures), m["pictures"]))
        # the reference decoder
        if flac_results is not None:
            reader.append("flac -t")
            code, message = flac_results.get(path, (None, "no result"))
            if code != 0:
                problems.append("flac -t exit %r: %s" % (code, message))
        failures += 1 if problems else 0
        rows.append((m["name"], "+".join(reader) or "python only", "FAIL" if problems else "PASS", problems))
    print("%-4s %-44s %-16s %s" % ("", "file", "readers", "note"))
    for name, reader, result, problems in rows:
        print("%-4s %-44s %-16s %s" % (result, name, reader, "; ".join(problems)))
    for note in notes:
        print(note)
    print("%s" % ("all %d files agree" % len(rows) if failures == 0 else "%d of %d files differ" % (failures, len(rows))))
    return 0 if failures == 0 else 1


# ---- the comment and the chain written (RFC 9639 8.1, 8.6 and the Xiph Vorbis comment specification): the model the saved files are checked against

def vorbis_comment_body(vendor: bytes, fields: list) -> bytes:
    """The payload of a VORBIS_COMMENT block (RFC 9639 8.6): vendor length and string, field count, each field with its length; all little endian."""
    out = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(fields))
    for f in fields:
        if isinstance(f, tuple):   # (name, value) as the per-tag rules keep a field; value None: a field without "=", its bytes in `name`
            f = f[0] if f[1] is None else f[0] + b"=" + f[1]
        out += struct.pack("<I", len(f)) + f
    return out


def read_chain(data: bytes, begin: int = 0):
    """([(type, last, offset, payload_length)] of the metadata blocks behind 'fLaC' at `begin`, the offset of the first frame)."""
    assert data[begin:begin + 4] == b"fLaC"
    at, blocks = begin + 4, []
    while True:
        h = data[at]
        length = int.from_bytes(data[at + 1:at + 4], "big")
        blocks.append((h & 0x7F, bool(h & 0x80), at, length))
        at += 4 + length
        if h & 0x80:
            return blocks, at


def block_bytes(btype: int, last: bool, payload: bytes) -> bytes:
    """One metadata block: the flag and the type in one byte, the 24 bit big endian length, the payload (8.1)."""
    return bytes([(0x80 if last else 0) | btype]) + len(payload).to_bytes(3, "big") + payload


def split_comment(body: bytes):
    """(vendor bytes, [field bytes]) of the payload of a VORBIS_COMMENT block."""
    n = struct.unpack("<I", body[:4])[0]
    vendor = body[4:4 + n]
    pos = 4 + n
    count = struct.unpack("<I", body[pos:pos + 4])[0]
    pos += 4
    fields = []
    for _ in range(count):
        n = struct.unpack("<I", body[pos:pos + 4])[0]
        fields.append(body[pos + 4:pos + 4 + n])
        pos += 4 + n
    assert pos == len(body)
    return vendor, fields


def split_field(field: bytes) -> tuple:
    """(name, value) of the bytes of a field; (the bytes, None) for a field without "=" (kept as it is, the reader's Opaque)."""
    name, eq, value = field.partition(b"=")
    return (name, value) if eq else (field, None)


# the names of a general field (the owner's decision: written under the first, the others of the set are removed when it is edited)
NAME_SETS = {1: ("TITLE",), 2: ("ARTIST",), 3: ("ALBUM",), 4: ("ALBUMARTIST", "ALBUM ARTIST"), 5: ("COMPOSER",), 6: ("GENRE",),
             7: ("DATE", "YEAR"), 8: ("DATE", "YEAR"), 13: ("COMMENT", "DESCRIPTION"), 14: ("LYRICS",), 15: ("COPYRIGHT",),
             16: ("ENCODERSETTINGS", "ENCODEDBY", "ENCODER"), 17: ("BPM",), 18: ("ISRC",), 19: ("COMPILATION",), 20: ("RATING",)}
# the names of these sets mean different things (audit of 2026-12-26, A2): a value goes to the first name that has a value, else the first that is there, else
# the canonical one, and the entries of the other names stay; a removal takes them all
DISTINCT = (13, 16)
PAIRS = {9: ("TRACKNUMBER", ("TRACKTOTAL", "TOTALTRACKS")), 11: ("DISCNUMBER", ("DISCTOTAL", "TOTALDISCS"))}
TOTALS = {10: 9, 12: 11}   # TrackTotal belongs to the pair of Track, DiscTotal to that of Disc


def _is_named(f, names, opaque_stays):
    """Whether the field `f` (bytes) belongs to `names` without regard to ASCII case; with `opaque_stays` a field without "=" belongs to none (the per-tag rule)."""
    if opaque_stays and b"=" not in f:
        return False
    return _ci(f.partition(b"=")[0]) in [_ci(n.encode()) for n in names]


def _value_of(fields, names, opaque_stays=False):
    """The first non-empty value of the first of `names` that has one: the names in their order, each in file order (the read map)."""
    for name in names:
        for f in fields:
            if _is_named(f, (name,), opaque_stays) and f.partition(b"=")[2]:
                return f.partition(b"=")[2]
    return b""


def _apply_op(fields, names, value, opaque_stays):
    """One name set: `value` (bytes) replaces the first field of the set where it stands, under the canonical name, and the others of the set go; no such field: it
    is appended; None: the whole set goes."""
    hits = [i for i, f in enumerate(fields) if _is_named(f, names, opaque_stays)]
    if value is None:
        return [f for i, f in enumerate(fields) if i not in hits]
    new = names[0].encode() + b"=" + value
    if not hits:
        return fields + [new]
    return [new if i == hits[0] else f for i, f in enumerate(fields) if i == hits[0] or i not in hits]


def apply_field_edits(fields, edits, per_tag=False):
    """The fields (list of bytes `NAME=value`) after one batch of edits [(number, value str or None)] of general fields.
    A later edit of a field replaces the earlier one at the place of the first; the sets go in the order of their first edit.
    Year (7) and Date (8) are one set under DATE.  The field path (per_tag False): when the batch holds both, Date wins whatever the order.  Per tag (D1, owner,
    2026-11-09): they are one slot, the later call wins, for a set and a removal, and a field without "=" is neither found nor dropped.
    Track/Disc with a total (the pair rule, computed together at the place of the first edit of the pair): the old number and total from the fields, an edited number
    `5/12` sets both, `5/` sets the number and empties the total, `5` keeps the total; an edited total wins over the part behind a slash whatever the order; an empty part
    goes.  The number and then the total are written like any set: where they stand, or appended."""
    slots = {}
    for number, value in edits:
        slots[8 if per_tag and number == 7 else number] = value   # dict order: the first edit of the slot
    fields = list(fields)
    done = set()
    for key in slots:
        if key in (7, 8):
            if "date" in done:
                continue
            done.add("date")
            value = slots[8] if 8 in slots else slots[7]
            fields = _apply_op(fields, NAME_SETS[7], None if value is None else value.encode("utf-8"), per_tag)
        elif key in PAIRS or key in TOTALS:
            base = TOTALS.get(key, key)
            if base in done:
                continue
            done.add(base)
            number_name, total_names = PAIRS[base]
            total_key = next(t for t, b in TOTALS.items() if b == base)
            new_number, slash, new_total = _value_of(fields, (number_name,), per_tag).partition(b"/")
            separate = _value_of(fields, total_names, per_tag)
            if separate:
                new_total = separate
            if base in slots:
                new_number, slash, tail = (slots[base] or "").encode("utf-8").partition(b"/")
                if slash:
                    new_total = tail
            if total_key in slots:
                new_total = (slots[total_key] or "").encode("utf-8")
            fields = _apply_op(fields, (number_name,), new_number or None, per_tag)
            fields = _apply_op(fields, total_names, new_total or None, per_tag)
        else:
            value = slots[key]
            names = NAME_SETS[key]
            if key in DISTINCT and value is not None:
                there = [n for n in names if any(_is_named(f, (n,), per_tag) for f in fields)]
                names = tuple(([n for n in there if _value_of(fields, (n,), per_tag)] + there + [names[0]])[:1])
            fields = _apply_op(fields, names, None if value is None else value.encode("utf-8"), per_tag)
    return fields


def set_field(fields, number, value):
    """The field path for one edit: apply_field_edits with that edit alone."""
    return apply_field_edits(fields, [(number, value)])


def plan_chain(data, fields, vendor, rebuild=False, padding=4096, max_padding=0xFFFFFF):
    """The metadata chain (bytes from `fLaC` to the first frame) after a save that writes `fields` under `vendor`, and whether it is in place.
    The window is the first VORBIS_COMMENT block plus the PADDING blocks right behind it (without a comment: the PADDING blocks behind STREAMINFO);
    in place when the new comment fills it exactly or leaves at least a block header for one PADDING block of at most `max_padding` bytes,
    else a comment and `padding` bytes."""
    blocks, first = read_chain(data)
    comment = next((i for i, b in enumerate(blocks) if b[0] == 4), None)
    start = comment if comment is not None else 1
    end = start + (1 if comment is not None else 0)
    while end < len(blocks) and blocks[end][0] == 1:
        end += 1
    window = sum(4 + b[3] for b in blocks[start:end])
    ends_chain = end == len(blocks) if end > start else blocks[start - 1][1]
    body = vorbis_comment_body(vendor, fields)
    c = 4 + len(body)
    in_place = not rebuild and (c == window or (c + 4 <= window and window - c - 4 <= min(max_padding, 0xFFFFFF)))
    pad = (window - c - 4 if c != window else None) if in_place else (padding if padding else None)
    out = b"fLaC"
    for i, (t, last, at, n) in enumerate(blocks[:start]):
        out += block_bytes(t, False, data[at + 4:at + 4 + n])
    out += block_bytes(4, pad is None and ends_chain, body)
    if pad is not None:
        out += block_bytes(1, ends_chain, bytes(pad))
    for t, last, at, n in blocks[end:]:
        out += data[at:at + 4 + n]
    return out, in_place


# ---- writing per tag (the plan "tag-level FLAC": P1 to P10, Q1 to Q15): the comment after the changes and the chain after the rewrites

def _ci(name: bytes) -> bytes:
    """A field name without regard to ASCII case (RFC 9639 8.6: the names are ASCII, compared case-insensitively)."""
    return bytes(c + 32 if 65 <= c <= 90 else c for c in name)


def apply_tag_changes(vendor: bytes, fields: list, changes: list) -> tuple:
    """(vendor, fields) after the changes per tag, in call order.  fields: list of (name: bytes, value: bytes) as stored.
    changes: ("field", number, value or None) | ("set", key, value) | ("append", index, value) | ("replace", index, value) | ("remove", index);
    index -1 names the vendor.  A run of consecutive "field" changes is one batch, whose old values are the fields as the batch starts (P1): apply_field_edits with
    per_tag True (the later call wins for Year and Date, D1).  A field without "=" is (its bytes, None) (split_field): a field change neither finds nor drops it,
    and a "set" does not find it.  "set": the first field whose name
    equals key without regard to ASCII case gets the value and keeps its stored name; none: (key, value) at the end (P2).  "append": (name of
    field index, value) inserted behind the last field of that name without regard to case (Q4b).  "replace": the value of field index, or
    the vendor.  "remove": field index goes."""
    fields = list(fields)
    i = 0
    while i < len(changes):
        c = changes[i]
        if c[0] == "field":
            j = i
            while j < len(changes) and changes[j][0] == "field":
                j += 1
            as_bytes = [n if v is None else n + b"=" + v for n, v in fields]
            edits = [(number, None if value is None else value.decode("utf-8")) for _, number, value in changes[i:j]]
            fields = [split_field(f) for f in apply_field_edits(as_bytes, edits, per_tag=True)]
            i = j
            continue
        if c[0] == "set":
            _, key, value = c
            hit = next((k for k, (n, v) in enumerate(fields) if v is not None and _ci(n) == _ci(key)), None)
            if hit is None:
                fields.append((key, value))
            else:
                fields[hit] = (fields[hit][0], value)
        elif c[0] == "append":
            _, index, value = c
            assert index >= 0
            name = fields[index][0]
            last = max(k for k, (n, _) in enumerate(fields) if _ci(n) == _ci(name))
            fields.insert(last + 1, (name, value))
        elif c[0] == "replace":
            _, index, value = c
            if index == -1:
                vendor = value
            else:
                fields[index] = (fields[index][0], value)
        elif c[0] == "remove":
            del fields[c[1]]
        else:
            raise ValueError(c)
        i += 1
    return vendor, fields


class InPlaceRefused(Exception):
    """plan_chain_tags(in_place_only=True): a window has no in-place layout (the caller's refusal, AG4_UNSUPPORTED)."""


def _content_pieces(spec, blocks, data):
    """The content of a window as [(type, payload, is_copy)].  spec: None (nothing), bytes (one new VORBIS_COMMENT payload, the field path and
    4a) or a list of ("new", type, payload) and ("copy", chain block index) (the step 5 form, P14)."""
    if spec is None:
        return []
    if isinstance(spec, (bytes, bytearray)):
        return [(4, bytes(spec), False)]
    out = []
    for item in spec:
        if item[0] == "new":
            out.append((item[1], item[2], False))
        else:
            assert item[0] == "copy"
            t, _, o, n = blocks[item[1]]
            out.append((t, data[o + 4:o + 4 + n], True))
    return out


def plan_chain_tags(data: bytes, rewrites: list, rebuild: bool = False, padding: int = 4096, max_padding: int = 0xFFFFFF, in_place_only: bool = False) -> bytes:
    """The file after the rewrites of its block chain: rewrites = [(first_block, count, content)], in chain order, block indexes of
    read_chain.  content: None (the window's blocks go), a comment body (bytes), or a list of ("new", type, payload) and ("copy", index)
    (P14).  Each window is blocks [first, first + count) plus the PADDING run directly behind them.  In place (not rebuild): content C
    (the sum of 4 + payload) and W the window: C == W, or C + 4 <= W and W - C - 4 <= max_padding (one PADDING block of W - C - 4); for
    None C is 0, so the window becomes one PADDING block of W - 4 (Q5, Q13).  A window whose content holds a copied block has no in-place
    layout (P12).  Otherwise the window's content and a PADDING block of `padding` bytes (none for 0) (P5).
    The boundary rule of P12, decided on the planned chain (every form of content; for None it is the fix of the run join of 4a): the end of a
    window never puts a PICTURE block directly in front of a PICTURE block.  An in-place layout without a PADDING block whose content ends in a
    PICTURE block, followed on the planned chain by a PICTURE block, is no in-place layout; a rebuilt window without a PADDING block whose last
    block on the planned chain is a PICTURE block, followed by one, gets an empty PADDING block (4 bytes).  A rebuilt window that writes nothing
    leaves the decision to its own end.  in_place_only: a window without an in-place layout raises InPlaceRefused.  The final block of the chain
    carries the last flag and no other (P6)."""
    blocks, first = read_chain(data)
    windows = []   # [start, end, content [(type, payload, is_copy)], in_place, pad]
    at = 0
    for start, count, spec in rewrites:
        assert start >= at
        end = start + count
        while end < len(blocks) and blocks[end][0] == 1:
            end += 1
        window = sum(4 + b[3] for b in blocks[start:end])
        content = _content_pieces(spec, blocks, data)
        c = sum(4 + len(payload) for _, payload, _ in content)
        has_copy = any(is_copy for _, _, is_copy in content)
        fits = c == window or (c + 4 <= window and window - c - 4 <= min(max_padding, 0xFFFFFF))
        in_place = not rebuild and not has_copy and fits
        if in_place:
            pad = None if c == window else window - c - 4
        else:
            pad = padding if padding else None
        windows.append([start, end, content, in_place, pad])
        at = end

    def written(k):
        """The block types window k writes."""
        w = windows[k]
        return [t for t, _, _ in w[2]] + ([1] if w[4] is not None else [])

    def first_behind(k):
        """The type of the first block behind window k on the planned chain; None at the end of the chain, or where a rebuilt window that writes
        nothing follows (it decides at its own end)."""
        j, n = windows[k][1], k + 1
        while n < len(windows) and windows[n][0] == j:
            types = written(n)
            if types:
                return types[0]
            if not windows[n][3]:
                return None
            j, n = windows[n][1], n + 1
        return blocks[j][0] if j < len(blocks) else None

    def last_up_to(k):
        """The type of the last block of the planned chain up to the end of window k."""
        types = written(k)
        if types:
            return types[-1]
        j, n = windows[k][0], k - 1
        while n >= 0 and windows[n][1] == j:
            types = written(n)
            if types:
                return types[-1]
            j, n = windows[n][0], n - 1
        return blocks[j - 1][0]   # j >= 1: STREAMINFO is never in a window

    for k, w in enumerate(windows):
        if w[3] and w[4] is None and w[2] and w[2][-1][0] == 6 and first_behind(k) == 6:
            w[3] = False
            w[4] = padding if padding else None
    for w in windows:
        if not w[3] and in_place_only:
            raise InPlaceRefused("window %d..%d has no in-place layout" % (w[0], w[1]))
    for k, w in enumerate(windows):
        if not w[3] and w[4] is None and last_up_to(k) == 6 and first_behind(k) == 6:
            w[4] = 0

    pieces = []   # (type, payload) of the new chain
    at = 0
    for start, end, content, _, pad in windows:
        pieces += [(t, data[o + 4:o + 4 + n]) for t, _, o, n in blocks[at:start]]
        pieces += [(t, payload) for t, payload, _ in content]
        if pad is not None:
            pieces.append((1, bytes(pad)))
        at = end
    pieces += [(t, data[o + 4:o + 4 + n]) for t, _, o, n in blocks[at:]]
    out = b"fLaC"
    for k, (t, payload) in enumerate(pieces):
        out += block_bytes(t, k == len(pieces) - 1, payload)
    return out + data[first:]


def runs_of(data: bytes):
    """[(first block index, count)] of the runs of adjacent PICTURE blocks of a chain (how the reader forms its tags, Decision 7)."""
    blocks, _ = read_chain(data)
    runs, k = [], 0
    while k < len(blocks):
        if blocks[k][0] == 6:
            j = k
            while j < len(blocks) and blocks[j][0] == 6:
                j += 1
            runs.append((k, j - k))
            k = j
        else:
            k += 1
    return runs


def apply_run_changes(run_start: int, run_len: int, changes: list):
    """The rewrite of one run of PICTURE blocks (P12): changes = [("remove", j)] by index inside the run, and [("add", payload)], in call order.
    The window covers the blocks [k, last] of the run (the PADDING run behind them is added by plan_chain_tags), k being the first removed block, or
    run_len when the run only gains pictures.  Content: the surviving blocks of [k, last] as copies, then the new blocks in call order.
    Returns (first, count, content) for plan_chain_tags, or None without a change."""
    removed = sorted({c[1] for c in changes if c[0] == "remove"})
    adds = [c[1] for c in changes if c[0] == "add"]
    if not removed and not adds:
        return None
    k = removed[0] if removed else run_len
    content = [("copy", run_start + j) for j in range(k, run_len) if j not in removed]
    content += [("new", 6, payload) for payload in adds]
    return (run_start + k, run_len - k, content)


def new_run_rewrites(data: bytes, payloads: list, comment=("keep",), remove_runs: bool = False):
    """The windows of a new run of PICTURE blocks (ag4_add_tag(AG4_TAG_FLAC_PICTURES) and its adds, P13), for plan_chain_tags.
    comment: ("keep",) the comment of the file stays, ("rewrite", body) its block is rewritten, ("new", body) the file has none and gets one,
    ("remove",) it goes.  remove_runs: every run of the file is removed in the same set (then the file may hold runs; else it must hold none).
    (a) every run removed: the new run takes the place of the first run, the other runs are removed windows;
    (b) behind the comment as the set leaves it: in its window when it has one, else an insertion in front of block c + 1;
    (c) without a comment: in front of block 1, with a new comment in the same window."""
    blocks, _ = read_chain(data)
    runs = runs_of(data)
    comment_index = next((i for i, b in enumerate(blocks) if b[0] == 4), None)
    new = [("new", 6, p) for p in payloads]
    windows = []   # (first, count, content), sorted into chain order below
    if remove_runs and runs:
        for n, (first, count) in enumerate(runs):
            windows.append((first, count, new if n == 0 else []))
        if comment_index is not None and comment[0] == "rewrite":
            windows.append((comment_index, 1, [("new", 4, comment[1])]))
        elif comment_index is not None and comment[0] == "remove":
            windows.append((comment_index, 1, []))
        elif comment_index is None and comment[0] == "new":
            windows.append((1, 0, [("new", 4, comment[1])]))
    else:
        assert not runs, "the file holds a run that stays"
        if comment_index is None:
            if comment[0] == "new":
                windows.append((1, 0, [("new", 4, comment[1])] + new))
            else:
                windows.append((1, 0, new))
        elif comment[0] == "keep":
            windows.append((comment_index + 1, 0, new))
        elif comment[0] == "rewrite":
            windows.append((comment_index, 1, [("new", 4, comment[1])] + new))
        else:
            assert comment[0] == "remove"
            windows.append((comment_index, 1, new))
    windows.sort(key=lambda w: (w[0], w[1]))   # chain order; an insertion in front of a block comes before the rewrite of that block
    return windows


# the files of the vectors: STREAMINFO and two frames written here from RFC 9639 (9.1 and 9.2: verbatim subframes, CRC-8 and CRC-16), the MD5 of
# the samples (8.2) set, so that `flac -t` proves the frames

def _tiny_parts():
    samples = [(i * 37) % 2000 - 1000 for i in range(384)]
    frames = b""
    for n in (0, 1):
        part = samples[n * 192:(n + 1) * 192]
        head = bytes([0xFF, 0xF8, 0x10, 0x08, n])   # fixed block size, 192 samples, rate and depth from STREAMINFO, mono, frame number n
        head += bytes([crc8(head)])
        body = head + bytes([0x02]) + b"".join(struct.pack(">h", s) for s in part)   # subframe header: VERBATIM, no wasted bits
        frames += body + struct.pack(">H", crc16(body))
    import hashlib
    md5 = hashlib.md5(b"".join(struct.pack("<h", s) for s in samples)).digest()
    packed = (44100 << 44) | (0 << 41) | (15 << 36) | 384   # rate 20 bits, channels - 1 in 3, bits - 1 in 5, total samples 36
    streaminfo = struct.pack(">HH", 192, 192) + (393).to_bytes(3, "big") + (393).to_bytes(3, "big") \
        + packed.to_bytes(8, "big") + md5
    assert len(streaminfo) == 34
    return streaminfo, frames


def tiny(blocks):
    """A minimal file: `fLaC`, STREAMINFO, the blocks (given as (type, payload)), two frames; the last flag on the final block."""
    streaminfo, frames = _tiny_parts()
    chain = [(0, streaminfo)] + list(blocks)
    return b"fLaC" + b"".join(block_bytes(t, k == len(chain) - 1, p) for k, (t, p) in enumerate(chain)) + frames


def VC(vendor, fields):
    return (4, vorbis_comment_body(vendor, fields))


def PAD(n):
    return (1, bytes(n))


def picture_block(ptype, mime, description, width, height, depth, colours, data):
    """The payload of a PICTURE block (RFC 9639 8.8): the type, the length and the media type (ASCII), the length and the description (UTF-8), the
    width, height, colour depth and colour count, the length and the data; every number 32 bit big endian.  A block cannot hold more than the
    24 bit length of its header (16 MiB - 1): more raises ValueError."""
    mime = mime.encode("ascii") if isinstance(mime, str) else mime
    description = description.encode("utf-8") if isinstance(description, str) else description
    body = (struct.pack(">II", ptype, len(mime)) + mime + struct.pack(">I", len(description)) + description
            + struct.pack(">IIIII", width, height, depth, colours, len(data)) + data)
    if len(body) > 0xFFFFFF:
        raise ValueError("a PICTURE block holds at most 16777215 payload bytes, this one %d" % len(body))
    return body


def PIC(data, ptype=3, mime=b"image/png", description=b"", width=0, height=0, depth=0, colours=0):
    """A PICTURE block as (6, payload): by default picture type 3, `image/png`, no description, size 0, no colours (the defaults keep every output
    of the earlier vectors)."""
    return (6, picture_block(ptype, mime, description, width, height, depth, colours, data))


PNG = b"\x89PNG\r\n\x1a\n"
JPG = b"\xff\xd8\xff\xe0"


def chain_cases():
    """[(name, input file, rewrites, options of plan_chain_tags, expected block types)]."""
    title_a = VC(b"v", [(b"TITLE", b"a")])
    body_b = vorbis_comment_body(b"v", [(b"TITLE", b"b")])
    picture_200 = PIC(PNG + bytes(200))
    return [
        # comment, padding 100 behind it, removed in place: one PADDING block of the whole window less its header
        ("remove_comment_in_place", tiny([title_a, PAD(100)]), [(1, 1, None)], {}, [0, 1]),
        # the same as a rebuild with padding 0: the block goes, STREAMINFO gets the last flag
        ("remove_comment_rebuild", tiny([title_a]), [(1, 1, None)], dict(rebuild=True, padding=0), [0]),
        # two pictures in a run and padding behind, removed
        ("remove_pictures", tiny([VC(b"v", []), PIC(PNG), PIC(JPG), PAD(16)]), [(2, 2, None)], {}, [0, 4, 1]),
        # comment rewritten and picture run removed in one save
        ("comment_and_pictures", tiny([title_a, PAD(64), PIC(PNG)]), [(1, 1, body_b), (3, 1, None)], {}, [0, 4, 1, 1]),
        # the last block removed: the block in front of it gets the flag
        ("remove_last_block", tiny([VC(b"v", []), PIC(PNG)]), [(2, 1, None)], dict(rebuild=True, padding=0), [0, 4]),
        # a removal that would leave more padding than max_padding: PADDING of `padding` bytes (a padding option may not exceed max_padding)
        ("remove_comment_max_padding", tiny([title_a, PAD(5000)]), [(1, 1, None)], dict(padding=4096, max_padding=4096), [0, 1]),
        # the comment window fits, the picture window would leave more than max_padding: each window by its own rule (P5)
        ("comment_fits_picture_not", tiny([title_a, PAD(64), picture_200]), [(1, 1, body_b), (3, 1, None)], dict(padding=50, max_padding=100), [0, 4, 1, 1]),
        # the same with every window rebuilt
        ("comment_and_picture_rebuilt", tiny([title_a, PAD(64), picture_200]), [(1, 1, body_b), (3, 1, None)], dict(rebuild=True, padding=50, max_padding=100), [0, 4, 1, 1]),
        # an insertion behind a STREAMINFO that had the last flag
        ("insert_behind_streaminfo", tiny([]), [(1, 0, vorbis_comment_body(b"v", [(b"TITLE", b"a")]))], dict(padding=0), [0, 4]),
        # the last block removed, the block in front of it has no payload: it gets the flag all the same
        ("flag_on_empty_block", tiny([PAD(0), VC(b"v", [])]), [(2, 1, None)], dict(rebuild=True, padding=0), [0, 1]),
        # the second window vanishes: the flag goes to the last block of the window in front of it
        ("comment_then_removed_last", tiny([title_a, PAD(10), PIC(PNG)]), [(1, 1, body_b), (3, 1, None)], dict(rebuild=True, padding=0), [0, 4]),
        # the first window keeps its in-place layout, the second vanishes (Auto, padding 0, more than max_padding would be left): the flag lands on the PADDING block of the first
        ("kept_window_then_vanishing", tiny([title_a, PAD(10), PIC(PNG)]), [(1, 1, body_b), (3, 1, None)], dict(padding=0, max_padding=10), [0, 4, 1]),
        # two windows directly adjacent: the comment fills its window, the picture and the padding behind it are the next window
        ("adjacent_windows", tiny([title_a, PIC(PNG), PAD(8)]), [(1, 1, body_b), (2, 1, None)], {}, [0, 4, 1]),
        # a comment that grows out of its window: the P5 rebuild with a PADDING block of `padding` bytes
        ("grow_comment_padding", tiny([title_a]), [(1, 1, vorbis_comment_body(b"v", [(b"TITLE", b"a" * 40)]))], dict(padding=4096), [0, 4, 1]),
    ]


# the payload lengths of the PADDING blocks of each chain vector, in chain order, computed by hand: a comment block `title_a` or `body_b` is 4 + 20 bytes, PIC(PNG) 4 + 49,
# PIC(JPG) 4 + 45, a picture of 200 zero bytes behind the PNG signature 4 + 249
CHAIN_PADDING = {
    "remove_comment_in_place": [124],           # 24 + 104 - 4
    "remove_comment_rebuild": [],
    "remove_pictures": [118],                   # 53 + 49 + 20 - 4
    "comment_and_pictures": [64, 49],           # 92 - 24 - 4; 53 - 4
    "remove_last_block": [],
    "remove_comment_max_padding": [4096],       # 5024 > max_padding: `padding`
    "comment_fits_picture_not": [64, 50],       # 92 - 24 - 4; 249 > max_padding: `padding`
    "comment_and_picture_rebuilt": [50, 50],
    "insert_behind_streaminfo": [],
    "flag_on_empty_block": [0],
    "comment_then_removed_last": [],
    "kept_window_then_vanishing": [10],         # 38 - 24 - 4; the second window: 49 > max_padding, padding 0
    "adjacent_windows": [61],                   # the first window is filled; 53 + 12 - 4
    "grow_comment_padding": [4096],
}


def vectors_tags():
    """{name: (bytes, expected block types or None)}: the chain vectors are whole files, the comment cases the payload of the comment block."""
    return {name: (plan_chain_tags(data, rewrites, **options), types) for name, data, rewrites, options, types in chain_cases()}


# (name, vendor, fields, changes, expected vendor, expected fields): the expectations are written out by hand
COMMENT_CASES = [
    ("set_new_key", b"v", [(b"TITLE", b"a")], [("set", b"MyKey", b"x")], b"v", [(b"TITLE", b"a"), (b"MyKey", b"x")]),
    ("set_existing_case", b"v", [(b"TITLE", b"a")], [("set", b"title", b"b")], b"v", [(b"TITLE", b"b")]),
    ("append_behind_last", b"v", [(b"ARTIST", b"a"), (b"TITLE", b"t"), (b"ARTIST", b"b")], [("append", 0, b"c")], b"v",
     [(b"ARTIST", b"a"), (b"TITLE", b"t"), (b"ARTIST", b"b"), (b"ARTIST", b"c")]),
    ("replace_vendor", b"v", [(b"TITLE", b"a")], [("replace", -1, b"")], b"", [(b"TITLE", b"a")]),
    # field numbers as in NAME_SETS and PAIRS above: 1 Title, 9 Track, 10 TrackTotal
    ("field_batch", b"v", [(b"TRACKNUMBER", b"1/9")], [("field", 9, b"3"), ("field", 10, b"12")], b"v",
     [(b"TRACKNUMBER", b"3"), (b"TRACKTOTAL", b"12")]),
    ("field_then_set", b"v", [(b"TITLE", b"a")], [("field", 1, b"x"), ("set", b"FOO", b"y"), ("field", 1, b"z")], b"v",
     [(b"TITLE", b"z"), (b"FOO", b"y")]),
    ("empty_value", b"v", [(b"TITLE", b"a")], [("set", b"KEY", b"")], b"v", [(b"TITLE", b"a"), (b"KEY", b"")]),
    # the pair rule: the number stays where it stands, a total that is not there is appended behind the field behind TRACKNUMBER
    ("pair_field_behind_number", b"v", [(b"TRACKNUMBER", b"1/9"), (b"ALBUM", b"k")], [("field", 9, b"3")], b"v",
     [(b"TRACKNUMBER", b"3"), (b"ALBUM", b"k"), (b"TRACKTOTAL", b"9")]),
    # Track "5/" drops the total, the field behind the number stays where it is
    ("pair_empty_total", b"v", [(b"TRACKNUMBER", b"1"), (b"ALBUM", b"k"), (b"TRACKTOTAL", b"9"), (b"TITLE", b"t")], [("field", 9, b"5/")], b"v",
     [(b"TRACKNUMBER", b"5"), (b"ALBUM", b"k"), (b"TITLE", b"t")]),
    # the old total goes by the order of the names (TRACKTOTAL before TOTALTRACKS), and is written where the first field of the set stands (TOTALTRACKS)
    ("pair_alias_name_order", b"v", [(b"TRACKNUMBER", b"1"), (b"TOTALTRACKS", b"8"), (b"TRACKTOTAL", b"9")], [("field", 9, b"5")], b"v",
     [(b"TRACKNUMBER", b"5"), (b"TRACKTOTAL", b"9")]),
    # 7 Year, 8 Date: one slot per tag, the later call wins, for a set and a removal (D1)
    ("year_after_date", b"v", [(b"DATE", b"2000"), (b"ALBUM", b"k")], [("field", 8, b"2001"), ("field", 7, b"1999")], b"v", [(b"DATE", b"1999"), (b"ALBUM", b"k")]),
    ("date_after_year", b"v", [(b"DATE", b"2000"), (b"ALBUM", b"k")], [("field", 7, b"1999"), ("field", 8, b"2001")], b"v", [(b"DATE", b"2001"), (b"ALBUM", b"k")]),
    ("year_after_removed_date", b"v", [(b"DATE", b"2000"), (b"ALBUM", b"k")], [("field", 8, None), ("field", 7, b"1999")], b"v", [(b"DATE", b"1999"), (b"ALBUM", b"k")]),
    ("removed_date_after_year", b"v", [(b"DATE", b"2000"), (b"ALBUM", b"k")], [("field", 7, b"1999"), ("field", 8, None)], b"v", [(b"ALBUM", b"k")]),
    # METADATA_BLOCK_PICTURE and COVERART are fields like any other ("QUJD" is the base64 of "ABC"), whatever the value is
    ("cover_set", b"v", [(b"TITLE", b"a"), (b"COVERART", b"QUJD")], [("set", b"coverart", b"abc"), ("set", b"METADATA_BLOCK_PICTURE", b"x")], b"v",
     [(b"TITLE", b"a"), (b"COVERART", b"abc"), (b"METADATA_BLOCK_PICTURE", b"x")]),
    ("cover_append", b"v", [(b"COVERART", b"QUJD"), (b"TITLE", b"a"), (b"METADATA_BLOCK_PICTURE", b"QUJD")], [("append", 0, b"REVG"), ("append", 3, b"abc")], b"v",
     [(b"COVERART", b"QUJD"), (b"COVERART", b"REVG"), (b"TITLE", b"a"), (b"METADATA_BLOCK_PICTURE", b"QUJD"), (b"METADATA_BLOCK_PICTURE", b"abc")]),
    ("cover_replace", b"v", [(b"COVERART", b"QUJD"), (b"METADATA_BLOCK_PICTURE", b"QUJD")], [("replace", 0, b"abc"), ("replace", 1, b"")], b"v",
     [(b"COVERART", b"abc"), (b"METADATA_BLOCK_PICTURE", b"")]),
    # a removed COVERART goes alone: the COVERARTMIME of its rank is a field of its own and stays
    ("cover_removed", b"v", [(b"COVERART", b"QUJD"), (b"COVERARTMIME", b"image/png"), (b"COVERART", b"REVG"), (b"COVERARTMIME", b"image/jpeg")], [("remove", 0)], b"v",
     [(b"COVERARTMIME", b"image/png"), (b"COVERART", b"REVG"), (b"COVERARTMIME", b"image/jpeg")]),
]


def rule_checks():
    """[(name, [problems])] of the rules that no file of the selftest can show: Date wins on the field path (D1 leaves it), and an Opaque field stays per tag."""
    rows = []
    fields = [b"DATE=2000", b"ALBUM=k"]
    for name, edits, want in (
            ("field_path_date_wins_date_first", [(8, "2001"), (7, "1999")], [b"DATE=2001", b"ALBUM=k"]),
            ("field_path_date_wins_year_first", [(7, "1999"), (8, "2001")], [b"DATE=2001", b"ALBUM=k"]),
            ("field_path_removed_date_wins", [(8, None), (7, "1999")], [b"ALBUM=k"])):
        got = apply_field_edits(fields, edits)
        rows.append((name, [] if got == want else ["got %r, expected %r" % (got, want)]))
    opaque = [(b"TITLE", None), (b"ARTIST", b"a")]
    for name, changes, want in (
            ("opaque_field_stays_on_set", [("field", 1, b"x")], [(b"TITLE", None), (b"ARTIST", b"a"), (b"TITLE", b"x")]),
            ("opaque_field_stays_on_removal", [("field", 1, None)], opaque),
            ("opaque_field_not_found_by_key", [("set", b"title", b"x")], [(b"TITLE", None), (b"ARTIST", b"a"), (b"title", b"x")])):
        got = apply_tag_changes(b"v", opaque, changes)[1]
        rows.append((name, [] if got == want else ["got %r, expected %r" % (got, want)]))
    body = vorbis_comment_body(b"v", opaque)
    rows.append(("opaque_field_bytes", [] if split_comment(body)[1] == [b"TITLE", b"ARTIST=a"] else ["%r" % body]))
    return rows


def comment_case_file(case):
    """(file with the comment after the changes, expected vendor, expected fields)."""
    name, vendor, fields, changes, want_vendor, want_fields = case
    src = tiny([VC(vendor, fields)])
    new_vendor, new_fields = apply_tag_changes(vendor, fields, changes)
    return plan_chain_tags(src, [(1, 1, vorbis_comment_body(new_vendor, new_fields))]), new_vendor, new_fields


def vectors_tags_print():
    for name, (data, _) in vectors_tags().items():
        print(name, data.hex())
    for name, data, _, _, _ in chain_cases():
        print(name + "_input", data.hex())
    for case in COMMENT_CASES:
        _, vendor, fields = comment_case_file(case)
        print(case[0], vorbis_comment_body(vendor, fields).hex())
    return 0


BLOCKS_SCRIPT = '''f="$1"
metaflac --list "$f" 2>&1; echo "@@LIST $?"
'''

LIST_SCRIPT = '''f="$1"
metaflac --list --block-type=VORBIS_COMMENT "$f" 2>&1; echo "@@LIST $?"
'''


def _comment_lines(text):
    """The `comment[i]: NAME=value` lines and the vendor of `metaflac --list`, in order."""
    vendor, fields = None, []
    for line in text.split("\n"):
        s = line.strip()
        if s.startswith("vendor string:"):
            vendor = s[len("vendor string:"):].lstrip(" ")   # the line of an empty vendor ends after the colon
        elif s.startswith("comment["):
            fields.append(s.partition("]: ")[2])
    return vendor, fields


def selftest_tags():
    work = tempfile.mkdtemp(prefix="ag4-flac-tags-")
    try:
        rows = rule_checks()   # (name, [problems])
        paths = {}
        expect = {}   # name -> (types or None, vendor or None, fields or None)
        for name, (data, types) in vectors_tags().items():
            paths[name] = os.path.join(work, name + ".flac")
            expect[name] = (types, None, None)
            open(paths[name], "wb").write(data)
        # the comment cases
        for case in COMMENT_CASES:
            data, vendor, fields = comment_case_file(case)
            problems_own = []
            if vendor != case[4] or fields != case[5]:
                problems_own.append("apply_tag_changes gave %r %r, expected %r %r" % (vendor, fields, case[4], case[5]))
            paths[case[0]] = os.path.join(work, case[0] + ".flac")
            # the comment grows or shrinks: STREAMINFO, the comment, PADDING (4096 bytes, or the room left); the same size: in place, no padding
            same_size = len(vorbis_comment_body(case[1], case[2])) == len(vorbis_comment_body(case[4], case[5]))
            expect[case[0]] = ([0, 4] if same_size else [0, 4, 1], case[4], case[5])
            open(paths[case[0]], "wb").write(data)
            if problems_own:
                rows.append((case[0] + " (rules)", problems_own))
        flac_results = flac_test(list(paths.values()))
        if flac_results is None:
            print("SKIP flac -t: WSL or flac is not available")
        try:
            from mutagen.flac import FLAC
        except ImportError:
            FLAC = None
            print("SKIP mutagen: not installed for this interpreter")
        for name, path in paths.items():
            types, want_vendor, want_fields = expect[name]
            data = open(path, "rb").read()
            blocks, _ = read_chain(data)
            problems = []
            comment = next((b for b in blocks if b[0] == 4), None)
            have_vendor, have_fields = split_comment(data[comment[2] + 4:comment[2] + 4 + comment[3]]) if comment else (None, [])
            want_pairs = want_fields if want_fields is not None else [tuple(f.partition(b"=")[::2]) for f in have_fields]
            if want_vendor is not None and have_vendor != want_vendor:
                problems.append("vendor %r != %r" % (have_vendor, want_vendor))
            if want_fields is not None and [tuple(f.partition(b"=")[::2]) for f in have_fields] != want_fields:
                problems.append("fields %r != %r" % (have_fields, want_fields))
            if types is not None and [b[0] for b in blocks] != types:
                problems.append("block types %r != %r" % ([b[0] for b in blocks], types))
            if name in CHAIN_PADDING and [b[3] for b in blocks if b[0] == 1] != CHAIN_PADDING[name]:
                problems.append("PADDING lengths %r != %r" % ([b[3] for b in blocks if b[0] == 1], CHAIN_PADDING[name]))
            if [b[1] for b in blocks] != [False] * (len(blocks) - 1) + [True]:
                problems.append("read_chain: the last flag is not on exactly the final block")
            if flac_results is not None and flac_results.get(path, (None, ""))[0] != 0:
                problems.append("flac -t %r" % (flac_results.get(path),))
            problems += verify_one(path, [n + b"=" + v for n, v in want_pairs], None)
            # the blocks as metaflac lists them: types, last flag and lengths against the expectation and read_chain
            out = wsl_run(BLOCKS_SCRIPT, [path])
            if "@@LIST 0" not in out:
                problems.append("metaflac --list: %r" % out[-200:])
            else:
                listed = parse_metaflac_list(out)
                if types is not None and [b[0] for b in listed] != types:
                    problems.append("metaflac block types %r != %r" % ([b[0] for b in listed], types))
                if [b[2] for b in listed] != [b[3] for b in blocks]:
                    problems.append("metaflac block lengths %r != %r" % ([b[2] for b in listed], [b[3] for b in blocks]))
                if [b[1] for b in listed] != [False] * (len(listed) - 1) + [True]:
                    problems.append("metaflac last flags %r" % [b[1] for b in listed])
            # the fields in order: metaflac --list, mutagen
            out = wsl_run(LIST_SCRIPT, [path])
            if "@@LIST 0" not in out:
                problems.append("metaflac --list --block-type=VORBIS_COMMENT: %r" % out[-200:])
            else:
                m_vendor, m_fields = _comment_lines(out)
                if comment is not None and m_fields != [(n + b"=" + v).decode("utf-8") for n, v in want_pairs]:
                    problems.append("metaflac comment order %r" % m_fields)
                if comment is not None and m_vendor != have_vendor.decode("utf-8"):
                    problems.append("metaflac vendor %r" % m_vendor)
                if comment is None and m_fields:
                    problems.append("metaflac lists comments of a file without a comment block")
            if FLAC is not None:
                tags = FLAC(path).tags
                got = [(k.upper(), v) for k, v in (tags or [])]
                want = [(n.decode().upper(), v.decode("utf-8")) for n, v in want_pairs]
                if got != want:
                    problems.append("mutagen tags %r != %r" % (got, want))
            rows.append((name, problems))
        # against the edits of metaflac itself
        base = tiny([VC(b"v", [(b"TITLE", b"a")])])
        edit = os.path.join(work, "metaflac_set.flac")
        open(edit, "wb").write(base)
        out = wsl_run('metaflac --set-tag=MyKey=x "$1"\necho "@@RC $?"\n', [edit])
        problems = [] if "@@RC 0" in out else ["metaflac --set-tag: %r" % out]
        if not problems:
            d = open(edit, "rb").read()
            b, _ = read_chain(d)
            c = next(x for x in b if x[0] == 4)
            _, got = split_comment(d[c[2] + 4:c[2] + 4 + c[3]])
            _, want = apply_tag_changes(b"v", [(b"TITLE", b"a")], [("set", b"MyKey", b"x")])
            if [tuple(f.partition(b"=")[::2]) for f in got] != want:
                problems.append("metaflac --set-tag gave %r, set_new_key %r" % (got, want))
        rows.append(("metaflac_set_tag", problems))
        removed = os.path.join(work, "metaflac_remove.flac")
        open(removed, "wb").write(base)
        out = wsl_run('metaflac --remove --block-type=VORBIS_COMMENT --dont-use-padding "$1"\necho "@@RC $?"\n', [removed])
        problems = [] if "@@RC 0" in out else ["metaflac --remove: %r" % out]
        if not problems:
            mine = plan_chain_tags(base, [(1, 1, None)], rebuild=True, padding=0)
            their, ft = read_chain(open(removed, "rb").read())
            ours, fo = read_chain(mine)
            shape = lambda bl: [(t, last, n) for t, last, _, n in bl]
            if shape(their) != shape(ours):
                problems.append("metaflac --remove gave %r, plan_chain_tags %r" % (shape(their), shape(ours)))
            if open(removed, "rb").read()[ft:] != mine[fo:]:
                problems.append("the frames differ")
        rows.append(("metaflac_remove_comment", problems))
        rows += picture_rows()
        failures = 0
        for name, problems in rows:
            print("%s %s%s" % ("FAIL" if problems else "PASS", name, (": " + "; ".join(problems)) if problems else ""))
            failures += 1 if problems else 0
        return 0 if failures == 0 else 1
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---- pictures (step 5): the PICTURE block of RFC 9639 8.8 and the changed and the new run of PICTURE blocks (P11 to P14)

# the pictures of the vectors; the payload sizes are computed by hand: 4 (type) + 4 + len(mime) + 4 + len(description) + 5 * 4 (width, height, depth,
# colours, data length) + len(data)
PIC_A = PIC(PNG)                                                                       # 4+4+9+4+0+20+8  = 49, block 53
PIC_B = PIC(JPG, ptype=4, mime=b"image/jpeg", description="back")                      # 4+4+10+4+4+20+4 = 50, block 54
PIC_C = PIC(PNG + bytes(8), ptype=0, description="x€")                            # 4+4+9+4+4+20+16 = 61, block 65 (the euro sign is 3 bytes in UTF-8)
PIC_N1 = PIC(JPG + bytes(4), ptype=5, mime=b"image/jpeg", description="n")             # 4+4+10+4+1+20+8 = 51, block 55
PIC_N2 = PIC(PNG + bytes(3), ptype=6, description="m")                                 # 4+4+9+4+1+20+11 = 53, block 57
# A5 of the caller decides: an unknown format (RFC 2046's application/octet-stream, the numbers 0), one the caller names, a link (the data are the URI)
JXL = b"\xff\x0a" + bytes(16)
PIC_U = PIC(JXL, mime=b"application/octet-stream", description="u")                    # 4+4+24+4+1+20+18 = 75, block 79
PIC_J = PIC(JXL, mime=b"image/jxl", description="j", width=640, height=480, depth=24, colours=7)   # 4+4+9+4+1+20+18 = 60, block 64
PIC_L = PIC(b"cover.jpg", mime=b"-->", description="l")                                # 4+4+3+4+1+20+9 = 45, block 49
PIC_PAYLOAD_SIZES = {"A": 49, "B": 50, "C": 61, "N1": 51, "N2": 53, "U": 75, "J": 60, "L": 45}
PIC_INFO = {"A": (3, ""), "B": (4, "back"), "C": (0, "x€"), "N1": (5, "n"), "N2": (6, "m"), "U": (3, "u"), "J": (3, "j"), "L": (3, "l")}   # (type, description) by hand


def picture_vectors():
    """[(name, input file, rewrites, options of plan_chain_tags, expected block types, expected PADDING lengths, expected pictures [A, B, ...], expected runs)].
    Everything expected is written out by hand from P12 and P13 (block sizes: 4 + payload; the window of a run is the blocks from the first removed one to
    the end of the run plus the PADDING run behind them)."""
    title_a = VC(b"v", [(b"TITLE", b"a")])                       # payload 20, block 24
    body_b = vorbis_comment_body(b"v", [(b"TITLE", b"b")])       # the same size
    empty = VC(b"v", [])                                         # payload 9, block 13
    vectors = []

    def add(name, data, rewrites, options, types, padding, pictures, runs):
        vectors.append((name, data, rewrites, options, types, padding, pictures, runs))

    # [SI, VC, A, B, PAD 20 (block 24)]: B goes; window B + PAD = 54 + 24 = 78, content 0: one PADDING block of 78 - 4 = 74
    d = tiny([empty, PIC_A, PIC_B, PAD(20)])
    add("pic_remove_last_in_place", d, [apply_run_changes(2, 2, [("remove", 1)])], {}, [0, 4, 6, 1], [74], ["A"], 1)
    # [SI, VC, A, B, C, PAD 20]: B goes, C stays: the window holds a copy, so it is a rebuild: the run is A, C and a PADDING block of 100
    d = tiny([empty, PIC_A, PIC_B, PIC_C, PAD(20)])
    add("pic_remove_middle_rebuild", d, [apply_run_changes(2, 3, [("remove", 1)])], dict(padding=100), [0, 4, 6, 6, 1], [100], ["A", "C"], 1)
    # [SI, VC, A, B, PAD 10 (block 14)]: both go; window 53 + 54 + 14 = 121, content 0: PADDING of 117 (Q5)
    d = tiny([empty, PIC_A, PIC_B, PAD(10)])
    add("pic_remove_all", d, [apply_run_changes(2, 2, [("remove", 0), ("remove", 1)])], {}, [0, 4, 1], [117], [], 0)
    # [SI, VC, A, PAD 100 (block 104)]: N1 (block 55) into the PADDING: 104 - 55 - 4 = 45
    d = tiny([empty, PIC_A, PAD(100)])
    add("pic_add_in_place", d, [apply_run_changes(2, 1, [("add", PIC_N1[1])])], {}, [0, 4, 6, 6, 1], [45], ["A", "N1"], 1)
    # [SI, VC, A, PAD 20 (block 24)]: N1 (55) does not fit: the rebuild, PADDING of `padding` = 100
    d = tiny([empty, PIC_A, PAD(20)])
    add("pic_add_no_room_rebuild", d, [apply_run_changes(2, 1, [("add", PIC_N1[1])])], dict(padding=100), [0, 4, 6, 6, 1], [100], ["A", "N1"], 1)
    # [SI, VC, A, PAD 51 (block 55), C]: N1 (block 55) fills the window of A exactly and C, a PICTURE of the next run, follows: no in-place layout; the rebuild
    # with `padding` 0 puts an empty PADDING block (4 bytes) between the runs, which stay two runs
    d = tiny([empty, PIC_A, PAD(51), PIC_C])
    add("pic_add_rest_zero_before_run", d, [apply_run_changes(2, 1, [("add", PIC_N1[1])])], dict(padding=0), [0, 4, 6, 6, 1, 6], [0], ["A", "N1", "C"], 2)
    # [SI, VC, A, B, PAD 30]: A goes and N1 comes: the window is A (first removed) .. B, content copy B + N1: a rebuild
    d = tiny([empty, PIC_A, PIC_B, PAD(30)])
    add("pic_remove_and_add", d, [apply_run_changes(2, 2, [("remove", 0), ("add", PIC_N1[1])])], dict(padding=100), [0, 4, 6, 6, 1], [100], ["B", "N1"], 1)
    # the same with the last block removed: no copy, in place: window B + PAD 34 = 54 + 34 = 88, N1 55, 88 - 55 - 4 = 29
    d = tiny([empty, PIC_A, PIC_B, PAD(30)])
    add("pic_remove_last_and_add_in_place", d, [apply_run_changes(2, 2, [("remove", 1), ("add", PIC_N1[1])])], {}, [0, 4, 6, 6, 1], [29], ["A", "N1"], 1)
    # a new run behind the comment, which stays: an insertion in front of block 2 over the PADDING there: 124 - (55 + 57) - 4 = 8
    d = tiny([title_a, PAD(120)])
    add("pic_new_run_comment_kept", d, new_run_rewrites(d, [PIC_N1[1], PIC_N2[1]]), {}, [0, 4, 6, 6, 1], [8], ["N1", "N2"], 1)
    add("pic_new_run_any_format", d, new_run_rewrites(d, [PIC_U[1], PIC_J[1], PIC_L[1]]), dict(padding=0), [0, 4, 6, 6, 6], [], ["U", "J", "L"], 1)
    # the comment is rewritten: one window, the comment and the run, 24 + 124 - 136 - 4 = 8
    add("pic_new_run_comment_rewritten", d, new_run_rewrites(d, [PIC_N1[1], PIC_N2[1]], ("rewrite", body_b)), {}, [0, 4, 6, 6, 1], [8], ["N1", "N2"], 1)
    # a file without a comment gets one in the same set: in front of block 1, no room (STREAMINFO alone): the rebuild with padding 0
    d0 = tiny([])
    add("pic_new_run_new_comment", d0, new_run_rewrites(d0, [PIC_N1[1], PIC_N2[1]], ("new", body_b)), dict(padding=0), [0, 4, 6, 6], [], ["N1", "N2"], 1)
    # a file without a comment and without a run: the run alone in front of block 1 (P13 (c))
    add("pic_new_run_no_comment", d0, new_run_rewrites(d0, [PIC_N1[1]]), dict(padding=0), [0, 6], [], ["N1"], 1)
    # the comment goes: the run takes its window, 24 + 124 - 112 - 4 = 32
    add("pic_new_run_comment_removed", d, new_run_rewrites(d, [PIC_N1[1], PIC_N2[1]], ("remove",)), {}, [0, 6, 6, 1], [32], ["N1", "N2"], 1)
    # [SI, VC, A, PAD 10, B]: both runs are removed in the same set, the new run N1 takes the place of the first: A + PAD 14 = 67, 67 - 55 - 4 = 8; B: 54 - 4 = 50
    d = tiny([empty, PIC_A, PAD(10), PIC_B])
    add("pic_new_run_all_runs_removed", d, new_run_rewrites(d, [PIC_N1[1]], remove_runs=True), {}, [0, 4, 6, 1, 1], [8, 50], ["N1"], 1)
    # P13 (a) with each change of the comment.  [SI, VC, A, PAD 10, B]: the comment rewritten in its own window (24 bytes, no PADDING behind it, in place),
    # the new run at A's place as above
    d = tiny([title_a, PIC_A, PAD(10), PIC_B])
    add("pic_new_run_all_runs_removed_comment_rewritten", d, new_run_rewrites(d, [PIC_N1[1]], ("rewrite", body_b), remove_runs=True), {}, [0, 4, 6, 1, 1], [8, 50], ["N1"], 1)
    # the comment removed: its 24 bytes become a PADDING block of 20, then the run at A's place
    add("pic_new_run_all_runs_removed_comment_removed", d, new_run_rewrites(d, [PIC_N1[1]], ("remove",), remove_runs=True), {}, [0, 1, 6, 1, 1], [20, 8, 50], ["N1"], 1)
    # [SI, A, PAD 10, B], no comment: a new one in front of block 1 (an insertion, no room: the rebuild, padding 0), the new run at A's place (A + PAD 14 = 67,
    # 67 - 55 - 4 = 8), B as room (50); the insertion comes before the window of block 1
    d = tiny([PIC_A, PAD(10), PIC_B])
    add("pic_new_run_all_runs_removed_new_comment", d, new_run_rewrites(d, [PIC_N1[1]], ("new", body_b), remove_runs=True), dict(padding=0), [0, 4, 6, 1, 1], [8, 50], ["N1"], 1)
    # the comment is rewritten (the window with its PADDING, same size, 24 + 24 - 24 - 4 = 20) and the run gains N1 (the PADDING behind A is too small):
    # two windows
    d = tiny([title_a, PAD(20), PIC_A, PAD(10)])
    add("pic_comment_and_run_windows", d,
        [(1, 1, body_b), apply_run_changes(3, 1, [("add", PIC_N1[1])])], dict(padding=100), [0, 4, 1, 6, 6, 1], [20, 100], ["A", "N1"], 1)
    # the flag of a copied block (P6 with P14): [SI, VC, A, B, C, PAD 20], B goes under a rebuild with padding 0: C, copied, is the final block now and
    # takes the last flag
    d = tiny([empty, PIC_A, PIC_B, PIC_C, PAD(20)])
    add("pic_copy_takes_last_flag", d, [apply_run_changes(2, 3, [("remove", 1)])], dict(rebuild=True, padding=0), [0, 4, 6, 6], [], ["A", "C"], 1)
    # [SI, VC, A, B, C] (C final): B goes and N1 comes; C, copied, gives the last flag up to the PADDING block of the rebuild (4096 by default)
    d = tiny([empty, PIC_A, PIC_B, PIC_C])
    add("pic_copy_loses_last_flag", d, [apply_run_changes(2, 3, [("remove", 1), ("add", PIC_N1[1])])], {}, [0, 4, 6, 6, 6, 1], [4096], ["A", "C", "N1"], 1)
    # the run join of 4a (open point 4): [SI, A, VC, B], the comment goes under a rebuild with padding 0: an empty PADDING block keeps the two runs apart
    d = tiny([PIC_A, empty, PIC_B])
    add("pic_run_join_comment_removed", d, [(2, 1, None)], dict(rebuild=True, padding=0), [0, 6, 1, 6], [0], ["A", "B"], 2)
    # the same with B's run removed too: on the planned chain no PICTURE block follows A, so no PADDING block is written
    add("pic_run_join_comment_and_run_removed", d, [(2, 1, None), (3, 1, None)], dict(rebuild=True, padding=0), [0, 6], [], ["A"], 1)
    # [SI, A, VC, B, PAD 10, C]: the comment and B's run go, two adjacent windows that write nothing: on the planned chain A meets C behind the second
    # window, which gets the empty PADDING block
    d = tiny([PIC_A, empty, PIC_B, PAD(10), PIC_C])
    add("pic_run_join_two_windows", d, [(2, 1, None), (3, 1, None)], dict(rebuild=True, padding=0), [0, 6, 1, 6], [0], ["A", "C"], 2)
    return vectors


def vectors_pictures():
    """{name: (input, output, expected types)} of picture_vectors(); the run changes are decided by plan_chain_tags."""
    return {name: (data, plan_chain_tags(data, rewrites, **options), types) for name, data, rewrites, options, types, _, _, _ in picture_vectors()}


def picture_refusals():
    """[(name, error)]: the windows with no in-place layout under in_place_only (AG4_UNSUPPORTED of the caller), and the block of 16 MiB."""
    rows = []
    d = tiny([VC(b"v", []), PIC_A, PIC_B, PIC_C, PAD(20)])
    try:
        plan_chain_tags(d, [apply_run_changes(2, 3, [("remove", 1)])], in_place_only=True)
        rows.append(("pic_remove_middle_in_place_refused", "no refusal"))
    except InPlaceRefused:
        rows.append(("pic_remove_middle_in_place_refused", None))
    d = tiny([VC(b"v", []), PIC_A, PAD(51), PIC_C])
    try:
        plan_chain_tags(d, [apply_run_changes(2, 1, [("add", PIC_N1[1])])], in_place_only=True)
        rows.append(("pic_add_rest_zero_in_place_refused", "no refusal"))
    except InPlaceRefused:
        rows.append(("pic_add_rest_zero_in_place_refused", None))
    # a payload of exactly 0xFFFFFF is a block, one byte more raises
    limit = 0xFFFFFF - (4 + 4 + 9 + 4 + 20)
    try:
        ok = len(picture_block(3, "image/png", "", 0, 0, 0, 0, bytes(limit))) == 0xFFFFFF
        rows.append(("pic_block_largest", None if ok else "the largest block is not 0xFFFFFF"))
    except ValueError as e:
        rows.append(("pic_block_largest", "raised: %s" % e))
    try:
        picture_block(3, "image/png", "", 0, 0, 0, 0, bytes(limit + 1))
        rows.append(("pic_block_too_large", "no error"))
    except ValueError:
        rows.append(("pic_block_too_large", None))
    return rows


def real_picture_file():
    """A file with two real pictures (Pillow's images of tests/data/images, sizes from their gen_image_cases.py table: rgb.png 70 x 3, 24 bits;
    baseline.jpg 37 x 19, 24 bits) for ffprobe, which decodes the headers."""
    here = os.path.dirname(os.path.abspath(__file__))
    images = os.path.join(here, "..", "..", "tests", "data", "images")
    png = open(os.path.join(images, "rgb.png"), "rb").read()
    jpg = open(os.path.join(images, "baseline.jpg"), "rb").read()
    return tiny([VC(b"v", []), PIC(png, 3, "image/png", "front", 70, 3, 24, 0), PIC(jpg, 4, "image/jpeg", "back", 37, 19, 24, 0)])


REAL_PICTURES = [(3, "image/png", "front", 70, 3, 24, "png"), (4, "image/jpeg", "back", 37, 19, 24, "mjpeg")]


def vectors_pictures_print():
    for name, data, rewrites, options, types, padding, pictures, runs in picture_vectors():
        print(name + "_input", data.hex())
        print(name, plan_chain_tags(data, rewrites, **options).hex())
    for label, pic in (("A", PIC_A), ("B", PIC_B), ("C", PIC_C), ("N1", PIC_N1), ("N2", PIC_N2), ("U", PIC_U), ("J", PIC_J), ("L", PIC_L)):
        print("picture_" + label, pic[1].hex())
    return 0


def picture_rows():
    """The rows of the picture vectors for --selftest-tags: (name, [problems])."""
    rows = []
    work = tempfile.mkdtemp(prefix="ag4-flac-pictures-")
    try:
        for name, error in picture_refusals():
            rows.append((name, [] if error is None else [error]))
        # the sizes of the pictures by hand against the computed payloads
        rows.append(("picture_payload_sizes", [("%s: %d != %d" % (k, len(p[1]), PIC_PAYLOAD_SIZES[k])) for k, p in
                                                (("A", PIC_A), ("B", PIC_B), ("C", PIC_C), ("N1", PIC_N1), ("N2", PIC_N2), ("U", PIC_U), ("J", PIC_J), ("L", PIC_L)) if len(p[1]) != PIC_PAYLOAD_SIZES[k]]))
        by_name = {"A": PIC_A, "B": PIC_B, "C": PIC_C, "N1": PIC_N1, "N2": PIC_N2, "U": PIC_U, "J": PIC_J, "L": PIC_L}
        paths, expect = {}, {}
        for name, data, rewrites, options, types, padding, pictures, runs in picture_vectors():
            out = plan_chain_tags(data, rewrites, **options)
            paths[name] = os.path.join(work, name + ".flac")
            open(paths[name], "wb").write(out)
            expect[name] = (data, types, padding, pictures, runs)
        real = os.path.join(work, "pic_real_images.flac")
        open(real, "wb").write(real_picture_file())
        flac_results = flac_test(list(paths.values()) + [real])
        if flac_results is None:
            print("SKIP flac -t: WSL or flac is not available")
        try:
            from mutagen.flac import FLAC
        except ImportError:
            FLAC = None
            print("SKIP mutagen: not installed for this interpreter")
        for name, path in paths.items():
            data_in, types, padding, pictures, runs = expect[name]
            data = open(path, "rb").read()
            blocks, first = read_chain(data)
            _, first_in = read_chain(data_in)
            problems = []
            if [b[0] for b in blocks] != types:
                problems.append("block types %r != %r" % ([b[0] for b in blocks], types))
            if [b[3] for b in blocks if b[0] == 1] != padding:
                problems.append("PADDING lengths %r != %r" % ([b[3] for b in blocks if b[0] == 1], padding))
            if [b[1] for b in blocks] != [False] * (len(blocks) - 1) + [True]:
                problems.append("the last flag is not on exactly the final block")
            if data[first:] != data_in[first_in:]:
                problems.append("the audio frames changed")
            if len(runs_of(data)) != runs:
                problems.append("%d runs, expected %d" % (len(runs_of(data)), runs))
            if flac_results is not None and flac_results.get(path, (None, ""))[0] != 0:
                problems.append("flac -t %r" % (flac_results.get(path),))
            parsed = [parse_picture(data[o + 4:o + 4 + n]) for t, _, o, n in blocks if t == 6]
            want = [(PIC_INFO[k][0], PIC_INFO[k][1], len(by_name[k][1])) for k in pictures]
            got = [(p["type"], p["description"], 4 + 4 + len(p["mime"]) + 4 + len(p["description"].encode("utf-8")) + 20 + p["size"]) for p in parsed]
            if got != want:
                problems.append("pictures (type, description, payload) %r != %r" % (got, want))
            if not all(p["data_ok"] for p in parsed):
                problems.append("a picture payload is not exactly its fields")
            out = wsl_run(BLOCKS_SCRIPT, [path])
            if "@@LIST 0" not in out:
                problems.append("metaflac --list: %r" % out[-200:])
            else:
                listed = parse_metaflac_blocks(out)
                if [b["type"] for b in listed] != types:
                    problems.append("metaflac block types %r != %r" % ([b["type"] for b in listed], types))
                if [b["length"] for b in listed] != [b[3] for b in blocks]:
                    problems.append("metaflac block lengths %r != %r" % ([b["length"] for b in listed], [b[3] for b in blocks]))
                if [b["last"] for b in listed] != [b[1] for b in blocks]:
                    problems.append("metaflac last flags %r" % [b["last"] for b in listed])
                theirs = [b["picture"] for b in listed if b["type"] == 6]
                mine = [{"type": p["type"], "mime": p["mime"], "description": p["description"], "width": p["width"], "height": p["height"],
                         "depth": p["depth"], "colours": p["colors"], "data_length": p["size"]} for p in parsed]
                if theirs != mine:
                    problems.append("metaflac pictures %r != %r" % (theirs, mine))
            if FLAC is not None:
                pics = FLAC(path).pictures
                got = [(p.type, p.mime, p.desc, p.width, p.height, p.depth, p.colors, len(p.data)) for p in pics]
                want = [(p["type"], p["mime"], p["description"], p["width"], p["height"], p["depth"], p["colors"], p["size"]) for p in parsed]
                if got != want:
                    problems.append("mutagen pictures %r != %r" % (got, want))
            rows.append((name, problems))
        # real images: ffprobe decodes the headers and shows each PICTURE block as an attached_pic stream with the codec of its media type and its size
        problems = []
        if flac_results is not None and flac_results.get(real, (None, ""))[0] != 0:
            problems.append("flac -t %r" % (flac_results.get(real),))
        probe, error = ffprobe(real)
        if probe is None:
            problems.append("ffprobe: " + error)
        else:
            attached = [s for s in probe["streams"] if s.get("disposition", {}).get("attached_pic") == 1]
            got = [(s.get("codec_name"), s.get("width"), s.get("height")) for s in attached]
            want = [(c, w, h) for _, _, _, w, h, _, c in REAL_PICTURES]
            if got != want:
                problems.append("ffprobe attached_pic streams %r != %r" % (got, want))
        out = wsl_run(BLOCKS_SCRIPT, [real])
        listed = [b["picture"] for b in parse_metaflac_blocks(out) if b["type"] == 6]
        want = [(t, m, d, w, h, depth) for t, m, d, w, h, depth, _ in REAL_PICTURES]
        got = [(p["type"], p["mime"], p["description"], p["width"], p["height"], p["depth"]) for p in listed]
        if got != want:
            problems.append("metaflac pictures %r != %r" % (got, want))
        if FLAC is not None:
            got = [(p.type, p.mime, p.desc, p.width, p.height, p.depth) for p in FLAC(real).pictures]
            if got != want:
                problems.append("mutagen pictures %r != %r" % (got, want))
        rows.append(("pic_real_images", problems))
        return rows
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---- step 4 of the pictures plan: does removing the comment between two runs join them?

def run_join_reference():
    """(runs in the file after, block types) by this reference for [SI][PICTURE a][VORBIS_COMMENT][PICTURE b]: the comment goes under a rebuild with padding 0,
    in the 4a form (None) and in the list form (an empty list).  Both follow the boundary rule of P12 (since Task 4a of the pictures plan): an empty
    PADDING block of 4 bytes keeps the two runs apart."""
    d = tiny([PIC_A, VC(b"v", []), PIC_B])
    out = []
    for label, spec in (("None (4a form)", None), ("list (P12 form)", [])):
        after = plan_chain_tags(d, [(2, 1, spec)], rebuild=True, padding=0)
        out.append((label, len(runs_of(after)), [b[0] for b in read_chain(after)[0]]))
    return out


def probe_run_join(dll):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import ag4_api
    from ctypes import byref, c_void_p, sizeof
    api = ag4_api.Ag4(dll)
    work = tempfile.mkdtemp(prefix="ag4-run-join-")
    try:
        path = os.path.join(work, "join.flac")
        open(path, "wb").write(tiny([PIC_A, VC(b"v", [(b"TITLE", b"t")]), PIC_B]))
        print("input chain types %r, runs %r" % ([b[0] for b in read_chain(open(path, "rb").read())[0]], runs_of(open(path, "rb").read())))
        cfg = api.config_with({400: 2, 406: 0})   # AG4_OPT_WRITE = AlwaysRebuild, AG4_OPT_PADDING_FLAC = 0
        opts = ag4_api.CallOptions(struct_size=sizeof(ag4_api.CallOptions), reserved=0, config=cfg.value)
        handle = c_void_p()
        status = api.open(path.encode("utf-8"), byref(opts), byref(handle), None)
        print("ag4_open %d" % status)
        tags = api.tag_ids_of(handle)
        print("tags before: %r" % [(info.type, info.position) for _, info in tags])
        comment_ids = [tid for tid, info in tags if info.type == 9]
        err = c_void_p()
        status = api.remove_tag(handle, comment_ids[0], byref(err))
        print("ag4_remove_tag(comment) %d %s" % (status, api.error_text(err)))
        report = ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))
        err = c_void_p()
        status = api.save_changes(handle, None, byref(report), byref(err))
        print("ag4_save_changes %d strategy %d %s" % (status, report.strategy, api.error_text(err)))
        api.close(handle)
        after = open(path, "rb").read()
        blocks, _ = read_chain(after)
        print("saved chain types %r, runs by the reference's definition (adjacent PICTURE blocks) %r" % ([b[0] for b in blocks], runs_of(after)))
        handle = c_void_p()
        status = api.open(path.encode("utf-8"), None, byref(handle), None)
        tags = api.tag_ids_of(handle)
        picture_tags = [(tid, info) for tid, info in tags if info.type == 20]
        print("ag4_open of the result %d: tags %r; FLAC_PICTURES tags: %d" % (status, [info.type for _, info in tags], len(picture_tags)))
        api.close(handle)
        print("reference: %r" % (run_join_reference(),))
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---- the self test of the write path

def wsl_run(script, args):
    """Runs a shell script (text) in WSL with the Windows paths in `args` converted; returns the output text (stdout and stderr)."""
    handle, script_path = tempfile.mkstemp(suffix=".sh")
    with os.fdopen(handle, "wb") as f:
        f.write(script.encode("utf-8"))
    try:
        result = subprocess.run(["wsl.exe", "-d", "Ubuntu", "--", "sh", wsl_path(script_path)] + [wsl_path(a) for a in args], capture_output=True)
    finally:
        os.remove(script_path)
    return result.stdout.decode("utf-8", "replace").replace("\r", "") + result.stderr.decode("utf-8", "replace").replace("\r", "")


VERIFY_SCRIPT = '''f="$1"
flac -t -s "$f" 2>&1; echo "@@FLACT $?"
metaflac --list "$f" 2>&1; echo "@@LIST $?"
metaflac --no-utf8-convert --export-tags-to=- "$f" 2>&1; echo "@@TAGS $?"
'''

SOURCES_SCRIPT = '''d="$1"
cp "$d/base.flac" "$d/s1.flac"
cp "$d/base.flac" "$d/s2.flac"; metaflac --remove --block-type=VORBIS_COMMENT,PADDING --dont-use-padding "$d/s2.flac"
cp "$d/base.flac" "$d/s3.flac"; metaflac --set-tag="ALBUM ARTIST=Old AA" --set-tag=YEAR=1999 --set-tag=DESCRIPTION=old --set-tag=ARTIST=Dup1 --set-tag=ARTIST=Dup2 "$d/s3.flac"
cp "$d/base.flac" "$d/s4.flac"; metaflac --add-seekpoint=1s "$d/s4.flac"
cp "$d/base.flac" "$d/s5.flac"; metaflac --remove --block-type=PADDING --dont-use-padding "$d/s5.flac"
cp "$d/base.flac" "$d/s6.flac"; metaflac --remove --block-type=PADDING --dont-use-padding "$d/s6.flac"; metaflac --set-tag="TRACKNUMBER=2/9" --set-tag=TOTALTRACKS=11 --set-tag=DISCNUMBER=1 "$d/s6.flac"
'''

SMALL = [(1, "New Title"), (2, "Artiöst € 中"), (3, "New Album"), (4, "AA New"), (7, "2024"), (9, "5/12"), (13, "New comment")]
GROW = SMALL + [(14, "la " * 6667)]
SCENARIOS = [  # (name, source, edits, config {option: value}, expectation: "ok" or "refused")
    ("s1_small", "s1", SMALL, {}, "ok"), ("s1_grow", "s1", GROW, {}, "ok"), ("s1_rebuild", "s1", SMALL, {400: 2}, "ok"),
    ("s1_in_place_only", "s1", SMALL[:2], {400: 3}, "ok"), ("s1_remove", "s1", [(1, None), (13, None)], {}, "ok"),
    ("s2_small", "s2", SMALL, {}, "ok"), ("s2_in_place_only", "s2", SMALL, {400: 3}, "refused"),
    ("s3_aliases", "s3", SMALL, {}, "ok"), ("s3_remove", "s3", [(4, None), (7, None), (2, None)], {}, "ok"),
    ("s4_seektable", "s4", SMALL, {}, "ok"), ("s5_nopadding", "s5", SMALL, {}, "ok"), ("s5_same_length", "s5", [(1, "New Title")], {400: 3}, "ok"),  # C == W: in place without padding
    ("s6_pair", "s6", [(9, "7"), (11, "2/3"), (12, "20")], {}, "ok"), ("s6_total_only", "s6", [(10, "30")], {}, "ok"),
    # the pair rule (plan: "Edited Track '5/12' sets both parts; an edited TrackTotal sets the total") with the owner decision 2026-10-30: an explicit
    # total wins over the part behind the slash in either edit order
    ("s6_disc_then_total", "s6", [(11, "2/3"), (12, "20")], {}, "ok"), ("s6_total_then_disc", "s6", [(12, "20"), (11, "2/3")], {}, "ok"),
    ("s6_track_slash", "s6", [(9, "5/12")], {}, "ok"),
    ("s6_track_then_total", "s6", [(9, "5/12"), (10, "30")], {}, "ok"), ("s6_total_then_track", "s6", [(10, "30"), (9, "5/12")], {}, "ok"),
    ("s1_max_padding_cap", "s1", SMALL[:2], {406: 50, 409: 4096}, "ok"),
]


def make_sources(work):
    base = os.path.join(work, "base.flac")
    result = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:duration=3", "-ar", "44100", "-ac", "2",
                             "-c:a", "flac", "-metadata", "TITLE=Old Title", "-metadata", "ARTIST=Old Artist", "-metadata", "ALBUM=Old Album", base],
                            capture_output=True)
    if result.returncode != 0:
        raise RuntimeError("ffmpeg: " + result.stderr.decode("utf-8", "replace"))
    out = wsl_run(SOURCES_SCRIPT, [work])
    if out.strip():
        raise RuntimeError("metaflac: " + out)


def parse_metaflac_blocks(text):
    """The blocks of `metaflac --list` as dicts: type, last, length, and for a PICTURE block `picture` (type, mime, description, width, height,
    depth, colours, data_length).  A block starts at its `METADATA block #n` line: the picture's own `type:` line must not start a block."""
    blocks = []
    for line in text.split("\n"):
        s = line.strip()
        if s.startswith("METADATA block #"):
            blocks.append({"type": None, "last": None, "length": None})
        elif not blocks:
            continue
        elif s.startswith("is last: "):
            blocks[-1]["last"] = s.endswith("true")
        elif s.startswith("length: "):
            blocks[-1]["length"] = int(s.split()[1])
        elif s.startswith("type: "):
            number = int(s.split()[1])
            if blocks[-1]["type"] is None:
                blocks[-1]["type"] = number
                if number == 6:
                    blocks[-1]["picture"] = {}
            elif "picture" in blocks[-1]:
                blocks[-1]["picture"]["type"] = number
        elif "picture" in blocks[-1]:
            for key, name in (("MIME type: ", "mime"), ("description: ", "description")):
                if line.lstrip().startswith(key):
                    blocks[-1]["picture"][name] = line.lstrip()[len(key):]
            for key, name in (("width: ", "width"), ("height: ", "height"), ("depth: ", "depth"), ("colors: ", "colours"), ("data length: ", "data_length")):
                if s.startswith(key):
                    blocks[-1]["picture"][name] = int(s[len(key):].split()[0])
    return blocks


def parse_metaflac_list(text):
    return [(b["type"], b["last"], b["length"]) for b in parse_metaflac_blocks(text)]


def verify_one(path, expected_fields, want_chain):
    """Everything the independent tools say about one saved file; returns a list of problems."""
    problems = []
    data = open(path, "rb").read()
    blocks, first = read_chain(data)
    out = wsl_run(VERIFY_SCRIPT, [path])
    parts = {}
    last_end = 0
    for m in re.finditer(r"^@@(FLACT|LIST|TAGS) (\d+)$", out, re.M):
        parts[m.group(1)] = (int(m.group(2)), out[last_end:m.start()])
        last_end = m.end() + 1
    if "FLACT" not in parts or parts["FLACT"][0] != 0:
        problems.append("flac -t: %r" % (parts.get("FLACT"),))
    if "LIST" not in parts or parts["LIST"][0] != 0:
        problems.append("metaflac --list: %r" % (parts.get("LIST"),))
    else:
        listed = parse_metaflac_list(parts["LIST"][1])
        mine = [(t, last, n) for t, last, _, n in blocks]
        if listed != mine:
            problems.append("metaflac --list %r != read_chain %r" % (listed, mine))
        if [b[1] for b in listed] != [False] * (len(listed) - 1) + [True]:
            problems.append("metaflac --list: the last flag is not on exactly the final block: %r" % [b[1] for b in listed])
    if "TAGS" not in parts or parts["TAGS"][0] != 0:
        problems.append("metaflac --export-tags-to: %r" % (parts.get("TAGS"),))
    else:
        exported = sorted((l.partition("=")[0].upper(), l.partition("=")[2]) for l in parts["TAGS"][1].split("\n") if l)
        want = sorted((f.partition(b"=")[0].upper().decode(), f.partition(b"=")[2].decode("utf-8")) for f in expected_fields)
        if exported != want:
            problems.append("metaflac tags %r != %r" % (exported, want))
    try:
        from mutagen.flac import FLAC
    except ImportError:
        FLAC = None
    if FLAC is not None:
        tags = FLAC(path).tags
        got = sorted((k.upper(), v) for k, v in (tags or []))
        want = sorted((f.partition(b"=")[0].upper().decode(), f.partition(b"=")[2].decode("utf-8")) for f in expected_fields)
        if got != want:
            problems.append("mutagen tags %r != %r" % (got, want))
    probe, error = ffprobe(path)
    if probe is None:
        problems.append("ffprobe: " + error)
    else:
        audio = [s for s in probe["streams"] if s.get("codec_type") == "audio"]
        if len(audio) != 1 or audio[0].get("codec_name") != "flac":
            problems.append("ffprobe streams: %r" % [s.get("codec_name") for s in probe["streams"]])
        tags = {k.lower(): v for k, v in probe["format"].get("tags", {}).items()}
        for f in expected_fields:
            k, _, v = f.partition(b"=")
            if k.upper() == b"TITLE" and tags.get("title") != v.decode("utf-8"):
                problems.append("ffprobe title %r != %r" % (tags.get("title"), v.decode("utf-8")))
    return problems


def selftest_write(dll, keep=None):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import ag4_api
    from ctypes import byref, c_void_p, sizeof
    api = ag4_api.Ag4(dll)
    work = tempfile.mkdtemp(prefix="ag4-flac-write-")
    try:
        make_sources(work)
        notes = []
        try:
            import mutagen  # noqa: F401
        except ImportError:
            notes.append("SKIP mutagen: not installed for this interpreter")
        rows, failures = [], 0
        for name, source, edits, config, expectation in SCENARIOS:
            problems = []
            src = os.path.join(work, source + ".flac")
            target = os.path.join(work, name + ".flac")
            shutil.copyfile(src, target)
            before = open(target, "rb").read()
            blocks, first = read_chain(before)
            comment = next((b for b in blocks if b[0] == 4), None)
            vendor, fields = split_comment(before[comment[2] + 4:comment[2] + 4 + comment[3]]) if comment else (None, [])
            if before[blocks[0][2] + 4 + 18:blocks[0][2] + 4 + 34] == bytes(16):
                problems.append("the source has no MD5 in STREAMINFO (flac -t cannot prove the frames)")
            cfg = api.config_with(config) if config else None
            opts = ag4_api.CallOptions(struct_size=sizeof(ag4_api.CallOptions), reserved=0, config=cfg.value if cfg else None)
            handle = c_void_p()
            status = api.open(target.encode("utf-8"), byref(opts), byref(handle), None)
            if status not in (0, 1):
                rows.append((name, "FAIL", ["ag4_open %d" % status]))
                failures += 1
                continue
            for number, value in edits:
                err = c_void_p()
                if value is None:
                    s = api.remove_field(handle, number, byref(err))
                else:
                    s = api.set_field(handle, number, value.encode("utf-8"), byref(err))
                if s != 0:
                    problems.append("field %d: status %d %s" % (number, s, api.error_text(err)))
            # the field path takes all edits as one batch; owner decision 2026-10-30: with Track/Disc "N/M" and an explicit TrackTotal/DiscTotal the explicit total wins,
            # independent of the order of the edits (apply_field_edits)
            fields = apply_field_edits(fields, edits)
            report = ag4_api.SaveReport(struct_size=sizeof(ag4_api.SaveReport))
            err = c_void_p()
            save = api.save_changes(handle, None, byref(report), byref(err))
            message = api.error_text(err) if save not in (0, 1) else ""
            api.close(handle)
            after = open(target, "rb").read()
            leftovers = sorted(f for f in os.listdir(work) if f.startswith(name) and f != name + ".flac")
            if leftovers:
                problems.append("files left behind: %r" % leftovers)
            note = ""
            if save not in (0, 1):
                note = "save %d (%s)" % (save, message.strip()[:60])
                if after != before:
                    problems.append("the save failed (%d) but the file changed" % save)
                if expectation == "ok":
                    problems.append("the save failed unexpectedly: %d %s" % (save, message))
                elif save != -109:
                    problems.append("the refusal is %d, not AG4_UNSUPPORTED (-109)" % save)
                rows.append((name, "FAIL" if problems else "PASS", problems, note))
                failures += 1 if problems else 0
                continue
            if expectation == "refused":
                problems.append("the save succeeded, a refusal was expected")
            a_blocks, a_first = read_chain(after)
            # the chain against the model, byte for byte
            a_comment = next((b for b in a_blocks if b[0] == 4), None)
            if a_comment is None:
                problems.append("no VORBIS_COMMENT block after the save")
                rows.append((name, "FAIL", problems, note))
                failures += 1
                continue
            a_vendor, a_fields = split_comment(after[a_comment[2] + 4:a_comment[2] + 4 + a_comment[3]])
            if vendor is not None and a_vendor != vendor:
                problems.append("vendor %r != %r" % (a_vendor, vendor))
            rebuild = config.get(400) == 2
            want_chain, want_in_place = plan_chain(before, fields, a_vendor if vendor is None else vendor, rebuild=rebuild, padding=config.get(406, 4096), max_padding=config.get(409, 0xFFFFFF))
            if after[:a_first] != want_chain:
                problems.append("the saved chain differs from the model (%d bytes against %d); fields %r vs %r"
                                % (a_first, len(want_chain), a_fields, fields))
            if report.strategy != (1 if want_in_place else 2):
                problems.append("strategy %d, the model says %s" % (report.strategy, "in place" if want_in_place else "rebuild"))
            if want_in_place and len(after) != len(before):
                problems.append("in place but the size changed %d -> %d" % (len(before), len(after)))
            # untouched: the frames, STREAMINFO and every block but the comment and the padding
            if after[a_first:] != before[first:]:
                problems.append("the audio frames changed")
            keep_blocks = lambda d, bl: [(t, d[at + 4:at + 4 + n]) for t, _, at, n in bl if t not in (1, 4)]
            if keep_blocks(after, a_blocks) != keep_blocks(before, blocks):
                problems.append("a block besides the comment and the padding changed")
            problems += verify_one(target, fields, want_chain)
            note = "%s, %d -> %d bytes, %d blocks" % ("in place" if report.strategy == 1 else "rebuild", len(before), len(after), len(a_blocks))
            if keep:
                os.makedirs(keep, exist_ok=True)
                shutil.copyfile(target, os.path.join(keep, name + ".flac"))
            rows.append((name, "FAIL" if problems else "PASS", problems, note))
            failures += 1 if problems else 0
        print("%-4s %-22s %s" % ("", "scenario", "note"))
        for row in rows:
            print("%-4s %-22s %s%s" % (row[1], row[0], row[3] if len(row) > 3 else "", ("  !! " + "; ".join(row[2])) if row[2] else ""))
        for n in notes:
            print(n)
        print("all %d saved files agree" % len(rows) if failures == 0 else "%d of %d saved files differ" % (failures, len(rows)))
        return 0 if failures == 0 else 1
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main(argv):
    sys.stdout.reconfigure(errors="replace")   # tags and messages may hold characters the console code page cannot show
    if len(argv) in (3, 5) and argv[1] == "--selftest-write":
        return selftest_write(argv[2], argv[4] if len(argv) == 5 and argv[3] == "--keep" else None)
    if len(argv) == 2 and argv[1] == "--vectors-tags":
        return vectors_tags_print()
    if len(argv) == 2 and argv[1] == "--vectors-pictures":
        return vectors_pictures_print()
    if len(argv) == 3 and argv[1] == "--probe-run-join":
        return probe_run_join(argv[2])
    if len(argv) == 2 and argv[1] == "--selftest-tags":
        return selftest_tags()
    if len(argv) == 3 and argv[1] == "--selftest":
        return selftest(argv[2])
    if len(argv) == 3 and argv[1] == "--analyze":
        print(json.dumps(analyze(argv[2]), default=str))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
