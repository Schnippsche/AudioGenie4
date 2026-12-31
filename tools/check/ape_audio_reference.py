"""An independent reader of the Monkey's Audio headers, written from the digest docs/formats/monkeys-audio-sources.md and nothing else -
not from src/, not from AG3.  It exists to check the test builder (tests/support/ape_builder.hpp, later) and the library: "a valid file"
must not be defined by the library alone.

  python -I tools/check/ape_audio_reference.py <file-or-dir> [--json]   one JSON line per file (read only)
  python -I tools/check/ape_audio_reference.py --selftest <dir|file>    every .ape file against ffprobe and mutagen (those installed)

analyze(path_or_bytes) returns a dict (see ANALYZE_KEYS in the code); `problems` lists everything that does not add up, `notes` lists
differences that are only diagnostics (sizes of the descriptor that do not meet the end of the audio range, the first seek entry).
"""
import hashlib
import json
import os
import struct
import subprocess
import sys

MAGIC = b"MAC "
SCAN_LIMIT = 1 << 20
MIN_VERSION = 3800   # FFmpeg: APE_MIN_VERSION
MAX_VERSION = 3990   # FFmpeg: APE_MAX_VERSION
NEW_FORMAT_VERSION = 3980

FLAG_8_BIT = 1
FLAG_CRC = 2
FLAG_HAS_PEAK_LEVEL = 4
FLAG_24_BIT = 8
FLAG_HAS_SEEK_ELEMENTS = 16
FLAG_CREATE_WAV_HEADER = 32

LEVELS = {1000: "fast", 2000: "normal", 3000: "high", 4000: "extra high", 5000: "insane"}


def id3v2_size(data):
    """The size of a leading ID3v2 tag (header, body, footer) or 0."""
    if len(data) >= 10 and data[:3] == b"ID3" and data[3] != 0xFF and data[4] != 0xFF:
        s = data[6:10]
        if all(b < 0x80 for b in s):
            size = (s[0] << 21) | (s[1] << 14) | (s[2] << 7) | s[3]
            footer = 10 if (data[5] & 0x10) else 0
            return 10 + size + footer
    return 0


def blocks_per_frame_old(version, level):
    """Not stored in the old format: derived from the version and the compression level."""
    if version >= 3950:
        return 73728 * 4
    if version >= 3900 or (version >= 3800 and level >= 4000):
        return 73728
    return 9216


def find_tags_at_end(data, end_limit):
    """Returns (tag_start, ape_info, id3v1) for the tags at the end of data[:end_limit]."""
    end = end_limit
    id3v1 = False
    if end >= 128 and data[end - 128:end - 125] == b"TAG":
        id3v1 = True
        end -= 128
    ape = None
    if end >= 32 and data[end - 32:end - 24] == b"APETAGEX":
        ver, size, count, flags = struct.unpack_from("<IIII", data, end - 24)
        has_header = bool(flags & 0x80000000)
        total = size + (32 if has_header else 0)
        if total <= end and size >= 32:
            ape = {"version": ver, "size": size, "items": count, "flags": flags, "has_header": has_header}
            end -= total
    return end, ape, id3v1


def analyze(src):
    data = src if isinstance(src, (bytes, bytearray)) else open(src, "rb").read()
    size = len(data)
    r = {"file_size": size, "problems": [], "notes": []}
    problems = r["problems"]
    notes = r["notes"]

    # junk in front: a leading ID3v2 tag counts as junk, else scan for the magic
    id3 = id3v2_size(data)
    r["id3v2_length"] = id3
    junk = None
    if id3 and data[id3:id3 + 4] == MAGIC:
        junk = id3
    else:
        pos = data.find(MAGIC, 0, SCAN_LIMIT + 4)
        if pos >= 0:
            junk = pos
            if id3:
                notes.append("ID3v2 tag not directly followed by the magic")
    if junk is None:
        problems.append("no 'MAC ' magic within the first 1 MiB")
        return r
    r["junk_length"] = junk
    if junk and junk != id3:
        notes.append("junk in front that is not (only) an ID3v2 tag")

    if size < junk + 8:
        problems.append("file ends inside the header")
        return r
    version = struct.unpack_from("<H", data, junk + 4)[0]
    r["version"] = version
    new_format = version >= NEW_FORMAT_VERSION
    r["new_format"] = new_format
    if not (MIN_VERSION <= version <= MAX_VERSION):
        problems.append("version %d outside %d..%d" % (version, MIN_VERSION, MAX_VERSION))

    tag_start, ape, id3v1 = find_tags_at_end(data, size)
    r["tag_start"] = tag_start
    r["ape_tag"] = ape
    r["id3v1"] = id3v1
    r["audio_end"] = tag_start
    r["audio_start"] = junk

    seek_entries = 0
    try:
        if new_format:
            if size < junk + 52:
                problems.append("file ends inside the descriptor")
                return r
            (desc_bytes, hdr_bytes, seek_bytes, hdrdata_bytes, frame_lo, frame_hi, term_bytes) = \
                struct.unpack_from("<7I", data, junk + 8)
            r["md5"] = data[junk + 36:junk + 52].hex()
            frame_bytes = frame_lo | (frame_hi << 32)
            r.update(descriptor_bytes=desc_bytes, header_bytes=hdr_bytes, seek_table_bytes=seek_bytes,
                     header_data_bytes=hdrdata_bytes, frame_data_bytes=frame_bytes, terminating_bytes=term_bytes)
            if desc_bytes < 52:
                problems.append("descriptor_bytes %d < 52" % desc_bytes)
            if hdr_bytes < 24:
                problems.append("header_bytes %d < 24" % hdr_bytes)
            hpos = junk + desc_bytes
            if hdr_bytes >= 24 and hpos + 24 <= size:
                (level, flags, bpf, final, frames, bits, channels, rate) = struct.unpack_from("<HHIIIHHI", data, hpos)
            else:
                problems.append("header past the end of the file")
                return r
            first_frame = junk + desc_bytes + hdr_bytes + seek_bytes + hdrdata_bytes
            seek_entries = seek_bytes // 4
            if seek_bytes % 4:
                problems.append("seek_table_bytes not a multiple of 4")
            layout_end = first_frame + frame_bytes + term_bytes
            if layout_end > size:
                problems.append("descriptor sizes reach %d past the end of the file (%d)" % (layout_end, size))
            elif layout_end > tag_start:
                problems.append("descriptor sizes reach %d into the tags at the end (%d)" % (layout_end, tag_start))
            elif layout_end != tag_start:
                notes.append("descriptor sizes end at %d, the tags at the end start at %d" % (layout_end, tag_start))
            r["layout_end"] = layout_end
            seek_end = junk + desc_bytes + hdr_bytes + seek_bytes
            if layout_end <= size and seek_end <= layout_end:
                # the MD5 of the digest, out of order: the end of the seek table to the end of the terminating data, then the end of the
                # descriptor to the end of the seek table
                r["md5_computed"] = hashlib.md5(data[seek_end:layout_end] + data[junk + desc_bytes:seek_end]).hexdigest()
            seekpos = junk + desc_bytes + hdr_bytes
            if seekpos + seek_bytes <= size and seek_entries:
                r["seek_table_first"] = struct.unpack_from("<I", data, seekpos)[0] + junk
                if r["seek_table_first"] != first_frame:
                    notes.append("first seek entry %d (with junk) != first frame offset %d" % (r["seek_table_first"], first_frame))
            elif seek_entries:
                problems.append("seek table past the end of the file")
            if first_frame > size:
                problems.append("first frame offset past the end of the file")
        else:
            if size < junk + 32:
                problems.append("file ends inside the old header")
                return r
            (_, version2, level, flags, channels, rate, hdr_bytes, term_bytes, frames, final) = \
                struct.unpack_from("<4sHHHHIIIII", data, junk)
            bpf = blocks_per_frame_old(version, level)
            bits = 8 if flags & FLAG_8_BIT else 24 if flags & FLAG_24_BIT else 16
            pos = junk + 32
            if flags & FLAG_HAS_PEAK_LEVEL:
                pos += 4
            if flags & FLAG_HAS_SEEK_ELEMENTS:
                if pos + 4 <= size:
                    seek_entries = struct.unpack_from("<I", data, pos)[0]
                else:
                    problems.append("file ends before the seek element count")
                pos += 4
            else:
                seek_entries = frames
            hdrdata = 0 if flags & FLAG_CREATE_WAV_HEADER else hdr_bytes
            pos += hdrdata
            seek_bytes = seek_entries * 4
            seekpos = pos
            pos += seek_bytes
            if version < 3810:
                pos += frames
            first_frame = pos
            r.update(descriptor_bytes=0, header_bytes=32, seek_table_bytes=seek_bytes, header_data_bytes=hdrdata,
                     terminating_bytes=term_bytes)
            frame_bytes = tag_start - term_bytes - first_frame
            r["frame_data_bytes"] = frame_bytes
            if first_frame > size:
                problems.append("first frame offset past the end of the file")
            elif frame_bytes < 0:
                problems.append("terminating data and header reach past the audio end")
            if seekpos + seek_bytes <= size and seek_entries:
                r["seek_table_first"] = struct.unpack_from("<I", data, seekpos)[0] + junk
                if r["seek_table_first"] != first_frame:
                    notes.append("first seek entry %d (with junk) != first frame offset %d" % (r["seek_table_first"], first_frame))
            elif seek_entries:
                problems.append("seek table past the end of the file")
    except struct.error as e:
        problems.append("truncated: %s" % e)
        return r

    r.update(compression_level=level, compression_name=LEVELS.get(level), format_flags=flags, blocks_per_frame=bpf,
             final_frame_blocks=final, total_frames=frames, bits_per_sample=bits, channels=channels, sample_rate=rate,
             seek_table_entries=seek_entries, first_frame_offset=first_frame)
    if frames == 0:
        problems.append("zero frames")
        total = 0
    else:
        total = (frames - 1) * bpf + final
    r["total_blocks"] = total
    r["duration_seconds"] = total / rate if rate else 0.0
    if rate == 0:
        problems.append("zero sample rate")
    if channels == 0:
        problems.append("zero channels")
    if frames and bpf == 0:
        problems.append("zero blocks per frame")
    if frames and (final == 0 or final > bpf):
        problems.append("final_frame_blocks %d outside 1..%d" % (final, bpf))
    if seek_entries < frames:
        problems.append("seek table has %d entries for %d frames" % (seek_entries, frames))
    return r


# ---------------------------------------------------------------------------------------------------------------------------------

def ffprobe(path, skip_bytes=0):
    cmd = ["ffprobe", "-v", "error"]
    if skip_bytes:
        cmd += ["-skip_initial_bytes", str(skip_bytes)]
    try:
        out = subprocess.run(cmd + ["-show_streams", "-show_format", "-of", "json", path],
                             capture_output=True, timeout=120)
    except (OSError, subprocess.SubprocessError):
        return None
    if out.returncode != 0:
        return {"error": out.stderr.decode("utf-8", "replace").strip()}
    return json.loads(out.stdout)


def mutagen_info(path):
    try:
        from mutagen.monkeysaudio import MonkeysAudio
    except ImportError:
        return None
    try:
        i = MonkeysAudio(path).info
        return {"sample_rate": i.sample_rate, "channels": i.channels, "bits_per_sample": i.bits_per_sample,
                "length": i.length, "version": i.version}
    except Exception as e:  # noqa: BLE001
        return {"error": "%s: %s" % (type(e).__name__, e)}


def tool_limits(a):
    """What a tool cannot read by design, found by experiment and in the tool's source (not by the format); {tool: [reasons]}.
    The files concerned are compared with the rest of the tools only; the reasons are printed by --selftest.
      ffprobe: FFmpeg 8.1 ape_read_header does not skip nHeaderBytes - 24 (the seek table is read from the wrong place);
               the decoder rejects compression level 5000 in a file of a version below 3980 (opened by ffprobe's stream analysis);
               ID3v2 in front is not skipped by the demuxer (it needs -skip_initial_bytes, which the selftest passes)
      mutagen: MonkeysAudioInfo reads a fixed 76-byte header at offset 0: no junk in front, nDescriptorBytes and nHeaderBytes ignored;
               the old format: bits per sample only from a WAV header at offset 48; blocks per frame for 3800..3899 only for level == 4
               (compression_level is 4000 in the file, so the branch never matches: a bug of mutagen)."""
    lim = {"ffprobe": [], "mutagen": []}
    new_format = a.get("new_format")
    if new_format and a.get("header_bytes", 24) > 24:
        lim["ffprobe"].append("nHeaderBytes %d > 24 is not skipped by FFmpeg" % a["header_bytes"])
    if not new_format and a.get("version", 0) < 3980 and a.get("compression_level") == 5000:
        lim["ffprobe"].append("FFmpeg's decoder rejects compression level 5000 below version 3980")
    if a.get("junk_length"):
        lim["mutagen"].append("mutagen needs 'MAC ' at offset 0 (%d junk bytes in front)" % a["junk_length"])
    if new_format and (a.get("descriptor_bytes", 52) != 52 or a.get("header_bytes", 24) != 24):
        lim["mutagen"].append("mutagen assumes descriptor 52 and header 24 bytes")
    if not new_format and a.get("version", 0) < 3900 and a.get("compression_level", 0) >= 4000:
        lim["mutagen"].append("mutagen: blocks per frame of 3800..3899 only for level == 4 (never matches): length differs")
    return lim


def check_file(path, a=None):
    """The comparison of analyze() with ffprobe and mutagen; returns (mismatches, skipped, details)."""
    a = a or analyze(path)
    bad = []
    skipped = []
    det = {}
    if "total_blocks" not in a:
        return ["analyze() failed: %s" % a["problems"]], skipped, det
    rate = a["sample_rate"] or 1
    tol = 1.0 / rate + 2e-6
    lim = tool_limits(a)
    if a.get("new_format") and "md5_computed" in a and a["md5_computed"] != a["md5"]:
        bad.append("cFileMD5 %s != %s computed as the digest says" % (a["md5"], a["md5_computed"]))
    if a["problems"]:
        bad.append("the reference found problems: %s" % "; ".join(a["problems"]))
    fp = ffprobe(path, a.get("junk_length", 0)) if not lim["ffprobe"] else None
    if lim["ffprobe"]:
        skipped.append("ffprobe: " + "; ".join(lim["ffprobe"]))
    elif fp is None:
        skipped.append("ffprobe not installed")
    elif "error" in fp:
        bad.append("ffprobe error: %s" % fp["error"])
    else:
        st = [s for s in fp.get("streams", []) if s.get("codec_type") == "audio"]
        if not st:
            bad.append("ffprobe: no audio stream")
        else:
            s = st[0]
            det["ffprobe"] = {k: s.get(k) for k in ("codec_name", "sample_rate", "channels", "bits_per_raw_sample",
                                                    "bits_per_coded_sample", "duration")}
            det["ffprobe"]["format_duration"] = fp.get("format", {}).get("duration")
            if s.get("codec_name") != "ape":
                bad.append("ffprobe codec_name %r" % s.get("codec_name"))
            if int(s.get("sample_rate", 0)) != a["sample_rate"]:
                bad.append("ffprobe sample_rate %s != %d" % (s.get("sample_rate"), a["sample_rate"]))
            if int(s.get("channels", 0)) != a["channels"]:
                bad.append("ffprobe channels %s != %d" % (s.get("channels"), a["channels"]))
            bits = int(s.get("bits_per_raw_sample") or 0) or int(s.get("bits_per_coded_sample") or 0)
            if bits != a["bits_per_sample"]:
                bad.append("ffprobe bits %s != %d" % (bits, a["bits_per_sample"]))
            dur = s.get("duration") or fp.get("format", {}).get("duration")
            if dur is None:
                bad.append("ffprobe: no duration")
            elif abs(float(dur) - a["duration_seconds"]) > tol:
                bad.append("ffprobe duration %s != %.6f" % (dur, a["duration_seconds"]))
    whole = [r for r in lim["mutagen"] if "level == 4" not in r]   # the reasons that exclude the whole file
    mg = mutagen_info(path) if not whole else None
    if whole:
        skipped.append("mutagen: " + "; ".join(whole))
    elif mg is None:
        skipped.append("mutagen not installed")
    elif "error" in mg:
        bad.append("mutagen error: %s" % mg["error"])
    else:
        det["mutagen"] = mg
        for k, mine in (("sample_rate", a["sample_rate"]), ("channels", a["channels"]), ("bits_per_sample", a["bits_per_sample"])):
            if k == "bits_per_sample" and not a["new_format"] and mg[k] == 0:
                continue   # mutagen knows the bits of the old format only from a WAV header at offset 48
            if mg[k] != mine:
                bad.append("mutagen %s %s != %s" % (k, mg[k], mine))
        if len(whole) != len(lim["mutagen"]):
            skipped.append("mutagen length: " + "; ".join(r for r in lim["mutagen"] if r not in whole))
        elif abs(mg["length"] - a["duration_seconds"]) > tol:
            bad.append("mutagen length %.6f != %.6f" % (mg["length"], a["duration_seconds"]))
        if abs(mg["version"] - a["version"] / 1000.0) > 1e-9:
            bad.append("mutagen version %s != %d" % (mg["version"], a["version"]))
    return bad, skipped, det


def list_files(p):
    if os.path.isdir(p):
        out = []
        for root, _, names in os.walk(p):
            out += [os.path.join(root, n) for n in names if n.lower().endswith(".ape")]
        return sorted(out)
    return [p]


def selftest(p):
    files = list_files(p)
    if not files:
        print("FAIL no .ape files in %s" % p)
        return 1
    fails = 0
    for f in files:
        bad, skipped, _ = check_file(f)
        if bad:
            fails += 1
            print("FAIL %s: %s" % (os.path.basename(f), "; ".join(bad)))
        else:
            print("PASS %s%s" % (os.path.basename(f), "  (SKIP %s)" % ", ".join(skipped) if skipped else ""))
    print("%s: %d of %d files passed" % ("PASS" if not fails else "FAIL", len(files) - fails, len(files)))
    return 1 if fails else 0


def main(argv):
    args = [a for a in argv if not a.startswith("--")]
    if "--selftest" in argv:
        if not args:
            print("usage: ape_audio_reference.py --selftest <dir|file>")
            return 2
        return selftest(args[0])
    if not args:
        print("usage: ape_audio_reference.py <file-or-dir> [--json]")
        return 2
    for f in list_files(args[0]):
        a = analyze(f)
        a["path"] = f
        print(json.dumps(a, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
