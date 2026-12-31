# SPDX-License-Identifier: LGPL-2.1-or-later
"""An independent reader and builder of TTA1 files, written from the digest docs/formats/tta-sources.md and the plan docs/formats/tta.md (G1 to G7,
O2, O3), never from src/.

    python -I tools/check/tta_reference.py <file-or-dir> [--json]     one line per .tta file (read only)
    python -I tools/check/tta_reference.py --selftest                 files made by FFmpeg against ffprobe, FFmpeg and mutagen; the built files; the CRC against zlib
    python -I tools/check/tta_reference.py --vectors                  tests/data/tta/vectors.txt

analyze(data) returns a dict or raises Refused(status).  A vector line: <name> <file hex> <the status of the refusal, or key=value joined by ';'>:
    format channels bits rate samples (of the header), frames (0: unknown), header_crc table (ok, crc, cut, none, large), start (the header), end (of the audio), size,
    cut (1: the audio should reach further), tags (the kinds in file order, joined by ',')."""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

HEADER_SIZE = 22
MAX_TABLE = 16 * 1024 * 1024   # a table above that (48 days of sound) is not read


class Refused(Exception):
    def __init__(self, status):
        super().__init__(status)
        self.status = status


def crc32(data):
    """Bit by bit, from the reflected polynomial of the digest."""
    register = 0xFFFFFFFF
    for byte in data:
        register ^= byte
        for _ in range(8):
            register = register >> 1 ^ (0xEDB88320 if register & 1 else 0)
    return register ^ 0xFFFFFFFF


def frame_length(rate):
    return 256 * rate // 245


def frame_count(rate, samples):
    return -(-samples // frame_length(rate)) if rate and samples else 0


def layout(data, start):
    from around_audio_reference import tags_at_end
    """The header at `start` and the seek table; `lowest` is where a tag at the end may start at the earliest, `frames_end` the end of the last frame, or None."""
    if data[start:start + 4] == b"TTA2":
        raise Refused("AG4_UNSUPPORTED_FORMAT")
    if data[start:start + 4] != b"TTA1":
        raise Refused("AG4_UNSUPPORTED_FORMAT")   # G1: no search behind other bytes
    if len(data) - start < HEADER_SIZE:
        raise Refused("AG4_TRUNCATED")
    kind, channels, bits, rate, samples, crc = struct.unpack_from("<HHHIII", data, start + 4)
    out = {"format": kind, "channels": channels, "bits": bits, "rate": rate, "samples": samples, "header_crc": "ok" if crc == crc32(data[start:start + 18]) else "crc",
           "frames": frame_count(rate, samples), "start": start, "frames_end": None}
    table = start + HEADER_SIZE
    length = 4 * out["frames"]
    out["lowest"] = table
    if not out["frames"]:
        out["table"] = "none"
    elif length > MAX_TABLE and table + length + 4 <= len(data):
        out["table"] = "large"
    elif table + length + 4 > len(data):
        out["table"] = "cut"
    else:
        body = data[table:table + length]
        out["table"] = "ok" if struct.unpack_from("<I", data, table + length)[0] == zlib.crc32(body) else "crc"
        out["sizes"] = list(struct.unpack("<%dI" % out["frames"], body))
        if out["table"] == "ok":
            out["lowest"] = table + length + 4
            out["frames_end"] = end = out["lowest"] + sum(out["sizes"])
            # the end by the table holds when nothing but tags is behind it; else a tag may stand behind a file that was cut, in front of that end
            if end <= len(data) and (tags_at_end(data, end)[0] == end or tags_at_end(data, out["lowest"])[0] >= end):
                out["lowest"] = end
    return out


def analyze(data):
    import around_audio_reference as around   # the tags at both ends
    start = sum(len(t) for _, t in around.front_tags(data))
    out = layout(data, start)
    parts = around.split_file(data, "tta")
    region = len(parts.front) + len(parts.audio)
    end = out["frames_end"]
    out["end"] = min(end, region) if end is not None else region
    out["cut"] = int(out["table"] == "cut" or end is not None and end > region or out["table"] == "crc" and region < start + HEADER_SIZE + 4 * out["frames"] + 4)
    out["size"] = len(data)
    out["tags"] = [k for k, _ in around.front_tags(data)] + [k for k, _ in parts.tags]
    return out


# ---- the builder

def filler(seed, size):
    return bytes((seed * 53 + i * 37 + 11) % 251 for i in range(size))


def frame(body):
    return body + struct.pack("<I", crc32(body))


def header(channels=2, bits=16, rate=8000, samples=20000, fmt=1):
    h = b"TTA1" + struct.pack("<HHHII", fmt, channels, bits, rate, samples)
    return h + struct.pack("<I", crc32(h))


def table(sizes):
    t = struct.pack("<%dI" % len(sizes), *sizes)
    return t + struct.pack("<I", crc32(t))


def build(channels=2, bits=16, rate=8000, samples=20000, fmt=1, body=36, frames=None):
    """A whole file: frames of `body` filler bytes and their CRC (or the given ones)."""
    if frames is None:
        frames = [frame(filler(i, body)) for i in range(frame_count(rate, samples))]
    return header(channels, bits, rate, samples, fmt) + table([len(f) for f in frames]) + b"".join(frames)


def built():
    """(name, bytes): the files of the vectors."""
    import ape_tag_reference as at
    import around_audio_reference as around
    n = frame_length(8000)
    plain = build()
    v1, ape, v2 = around.V1, at.tag_bytes(around.OLD), around.id3v2(b"ID3v2 title")
    yield "plain", plain
    yield "one_sample", build(samples=1)
    yield "one_frame", build(samples=n)
    yield "one_frame_and_one", build(samples=n + 1)
    yield "three_frames", build(samples=3 * n)
    yield "mono_8", build(channels=1, bits=8)
    yield "eight_channels_24", build(channels=8, bits=24, rate=192000, samples=192000)
    yield "rate_16777216", build(rate=16777216, samples=16777216)   # 256 * rate passes 2^32
    yield "encrypted", build(fmt=2)
    yield "format_3", build(fmt=3)
    yield "no_channels", build(channels=0)
    yield "no_bits", build(bits=0)
    yield "no_rate", header(rate=0) + filler(1, 100)
    yield "no_samples", header(samples=0) + table([])
    yield "no_samples_and_tag", header(samples=0) + table([]) + v1
    bad = bytearray(plain)
    bad[18] ^= 1
    yield "header_crc", bytes(bad)
    bad = bytearray(plain)
    bad[HEADER_SIZE + 12] ^= 1   # the CRC of the table: three frames
    yield "table_crc", bytes(bad)
    yield "table_crc_tags", bytes(bad) + ape + v1
    bad = bytearray(plain)
    bad[HEADER_SIZE] ^= 1        # a size in it
    yield "table_entry", bytes(bad)
    yield "junk_behind", plain + filler(9, 50)
    yield "junk_behind_and_tag", plain + filler(9, 50) + v1
    yield "cut_header", plain[:21]
    yield "cut_table", plain[:HEADER_SIZE + 7]
    yield "cut_table_crc", plain[:HEADER_SIZE + 14]
    yield "cut_table_and_tag", plain[:HEADER_SIZE + 7] + v1
    yield "cut_frame", plain[:-30]
    yield "cut_frame_and_tag", plain[:-30] + ape
    yield "cut_frame_and_tags", v2 + plain[:-30] + ape + v1
    yield "cut_frame_and_id3v1", plain[:-30] + v1
    yield "junk_behind_frame_like_id3v1", build(frames=[frame(filler(0, 36)), frame(filler(1, 36)), frame(filler(2, 40) + v1[:124])]) + filler(9, 50) + v1
    yield "cut_to_no_frame", plain[:HEADER_SIZE + 16]
    yield "many_frames", header(rate=1, samples=0xFFFFFFFF) + filler(2, 78)
    yield "sizes_beyond", header() + table([0xFFFFFFFF] * 3) + filler(3, 100)
    yield "sizes_zero", header() + table([0, 0, 0])
    # a last frame whose bytes are a tag to who does not know its end
    like_v1 = build(frames=[frame(filler(0, 36)), frame(filler(1, 36)), frame(filler(2, 40) + v1[:124])])
    yield "frame_like_id3v1", like_v1
    yield "frame_like_id3v1_and_tag", like_v1 + v1
    like_ape = build(frames=[frame(filler(0, 36)), frame(filler(1, 36)), filler(2, 40) + ape])
    yield "frame_like_ape", like_ape
    yield "frame_like_ape_and_tag", like_ape + ape + v1
    yield "id3v2", v2 + plain
    yield "all_tags", v2 + plain + ape + v1
    yield "ape_start", at.tag_bytes(around.START_ITEMS) + plain
    yield "tta2", b"TTA2" + plain[4:]


KEYS = ("format", "channels", "bits", "rate", "samples", "frames", "header_crc", "table", "start", "end", "size", "cut")


def vectors():
    for name, data in built():
        try:
            got = analyze(data)
            text = ";".join("%s=%s" % (k, got[k]) for k in KEYS) + ";tags=" + ",".join(got["tags"])
        except Refused as r:
            text = r.status
        print(name, data.hex(), text)
    return 0


# ---- the selftest

def run(*args):
    return subprocess.run(args, capture_output=True, text=True, stdin=subprocess.DEVNULL)


MADE = [(8000, 1, "u8", 2.5), (8000, 2, "s16", 2.5), (44100, 1, "s16", 0.01), (44100, 2, "s16", 2.5), (44100, 2, "s32", 2.5), (44100, 6, "s16", 1.5), (44100, 8, "s16", 1.5),
        (192000, 2, "s16", 1.2), (48000, 2, "s16", 30), (245, 1, "s16", 1024 / 245)]


def selftest():
    failures, count = [], 0

    def check(name, ok, detail=""):
        nonlocal count
        count += 1
        if not ok:
            failures.append(name)
            print("FAIL %s %s" % (name, detail))

    check("crc", crc32(b"123456789") == 0xCBF43926)
    for n in (0, 1, 18, 1000):
        check("crc %d" % n, crc32(filler(n, n)) == zlib.crc32(filler(n, n)))
    for name, data in built():
        try:
            got = analyze(data)
        except Refused as r:
            check(name + " refused", name in ("tta2", "cut_header"), r.status)
            continue
        check(name + " bounds", got["start"] + HEADER_SIZE <= got["end"] <= len(data), got)
        if name.split("_and_")[0] in ("plain", "one_frame", "three_frames", "junk_behind", "id3v2", "all_tags", "ape_start", "frame_like_id3v1", "frame_like_ape"):
            check(name + " end", got["end"] == got["frames_end"] and not got["cut"], got)
    if not (shutil.which("ffmpeg") and shutil.which("ffprobe")):
        print("SKIP ffmpeg or ffprobe is not on the PATH")
        return 1 if failures else 0
    try:
        from mutagen.trueaudio import TrueAudio
    except ImportError:
        TrueAudio = None
        print("SKIP mutagen is not installed")
    with tempfile.TemporaryDirectory() as d:
        for rate, channels, fmt, seconds in MADE:
            name = "%d Hz %d ch %s %g s" % (rate, channels, fmt, seconds)
            path = os.path.join(d, "a.tta")
            samples = round(rate * seconds)
            r = run("ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "aevalsrc=0.3*sin(0.3*n)+0.1*random(0):s=%d" % rate, "-af", "atrim=end_sample=%d" % samples, "-ac", str(channels),
                    "-sample_fmt", fmt, "-c:a", "tta", "-metadata", "title=T", path)
            check(name + " made", r.returncode == 0, r.stderr[:200])
            if r.returncode:
                continue
            with open(path, "rb") as f:
                data = f.read()
            got = analyze(data)
            check(name + " whole", (got["header_crc"], got["table"], got["cut"], got["tags"]) == ("ok", "ok", 0, ["APE"]) and got["end"] == got["frames_end"], got)
            probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", path).stdout)
            s = probe["streams"][0]
            check(name + " ffprobe", (int(s["sample_rate"]), s["channels"], int(s.get("bits_per_raw_sample") or s["bits_per_coded_sample"] if "bits_per_coded_sample" in s else got["bits"]), s["duration_ts"])
                  == (got["rate"], got["channels"], got["bits"], got["samples"]) and got["samples"] == samples, (s, got))
            check(name + " packets", [int(p["size"]) for p in probe["packets"]] == got["sizes"], "")
            check(name + " durations", all(int(p["duration"]) == frame_length(rate) for p in probe["packets"][:-1]), "")
            at = got["frames_end"] - sum(got["sizes"])
            for size in got["sizes"]:
                check(name + " frame CRC", struct.unpack_from("<I", data, at + size - 4)[0] == zlib.crc32(data[at:at + size - 4]))
                at += size
            if TrueAudio:
                info = TrueAudio(path).info
                check(name + " mutagen", (info.sample_rate, round(info.length * rate)) == (rate, samples), (info.sample_rate, info.length))
        for name, data in built():   # FFmpeg opens the built files whose checksums hold
            if name in ("header_crc", "table_crc", "table_crc_tags", "table_entry", "encrypted", "format_3", "tta2", "ape_start", "sizes_zero", "sizes_beyond") or name.startswith(("no_", "cut_", "many_", "rate_")):
                continue
            path = os.path.join(d, "b.tta")
            with open(path, "wb") as f:
                f.write(data)
            r = run("ffprobe", "-v", "error", "-show_entries", "packet=size", "-of", "json", path)
            sizes = [int(p["size"]) for p in json.loads(r.stdout or "{}").get("packets", [])]
            check(name + " built packets", sizes == analyze(data)["sizes"], (sizes, r.stderr[:200]))
    print("%d checks, %d failed" % (count, len(failures)))
    print("FAIL" if failures else "PASS")
    return 1 if failures else 0


def main(argv):
    if "--selftest" in argv:
        return selftest()
    if "--vectors" in argv:
        sys.stdout.reconfigure(newline="\n")
        return vectors()
    paths = [a for a in argv if not a.startswith("--")]
    if not paths:
        print(__doc__)
        return 2
    files = []
    for p in paths:
        files += sorted(os.path.join(d, n) for d, _, names in os.walk(p) for n in names if n.lower().endswith(".tta")) if os.path.isdir(p) else [p]
    for p in files:
        with open(p, "rb") as f:
            data = f.read()
        try:
            got = analyze(data)
            got.pop("sizes", None)
        except Refused as r:
            got = {"status": r.status}
        print(json.dumps({"file": p, **got}) if "--json" in argv else "%s %s" % (p, got))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
