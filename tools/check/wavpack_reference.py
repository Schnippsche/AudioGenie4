"""An independent reader of the WavPack block headers, written from the digest docs/formats/wavpack-sources.md (and the channel
info layout verified against the reference library's read_channel_info) and nothing else - not from src/, not from AG3.

  python -I tools/check/wavpack_reference.py <file-or-dir> [--json]   one line per .wv file (read only)
  python -I tools/check/wavpack_reference.py --selftest [workdir]     FFmpeg-made files against ffprobe and mutagen (those installed)
  python -I tools/check/wavpack_reference.py --builder-selftest <dir> the C++ builder's export (.wv + .json sidecar of the expected values)
                                                                      against the reference, ffprobe and mutagen

analyze(path_or_bytes) returns a dict (see the code); `diagnostics` lists everything that does not add up.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

MAGIC = b"wvpk"
HEADER_SIZE = 32
MIN_VERSION = 0x402
MAX_VERSION = 0x410
SAMPLE_RATES = [6000, 8000, 9600, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 192000]
RATE_CUSTOM = 15

F_MONO = 1 << 2
F_HYBRID = 1 << 3
F_JOINT = 1 << 4
F_CROSS = 1 << 5
F_SHAPING = 1 << 6
F_FLOAT = 1 << 7
F_EXT_INT = 1 << 8
F_HYBRID_BITRATE = 1 << 9
F_BALANCED = 1 << 10
F_INITIAL = 1 << 11
F_FINAL = 1 << 12
F_HAS_CHECKSUM = 1 << 28
F_IIR = 1 << 29
F_FALSE_STEREO = 1 << 30
F_DSD = 1 << 31

ID_DUMMY = 0x00
ID_CHANNEL_INFO = 0x0d
ID_DSD = 0x0e
ID_MD5 = 0x26
ID_SAMPLE_RATE = 0x27
ID_BLOCK_CHECKSUM = 0x2f
UNKNOWN32 = 0xFFFFFFFF


def id3v2_size(data):
    if len(data) >= 10 and data[:3] == b"ID3" and data[3] != 0xFF and data[4] != 0xFF:
        s = data[6:10]
        if all(b < 0x80 for b in s):
            return 10 + ((s[0] << 21) | (s[1] << 14) | (s[2] << 7) | s[3]) + (10 if (data[5] & 0x10) else 0)
    return 0


def parse_header(data, pos):
    (ck_size, version, bi_hi, ts_hi, ts_lo, bi_lo, bsamples, flags, crc) = struct.unpack_from("<IHBBIIIII", data, pos + 4)
    return {
        "pos": pos, "ck_size": ck_size, "version": version,
        "block_index": (bi_hi << 32) | bi_lo,
        "total_samples_raw": (ts_hi << 32) | ts_lo, "total_low": ts_lo,
        "block_samples": bsamples, "flags": flags, "crc": crc,
    }


def walk_subblocks(data, start, end):
    """Yields (id, payload_bytes, problem or None) for the sub-blocks in data[start:end]."""
    pos = start
    while pos + 2 <= end:
        sid = data[pos]
        if sid & 0x80:
            if pos + 4 > end:
                yield sid, b"", "truncated large sub-block header"
                return
            words = data[pos + 1] | (data[pos + 2] << 8) | (data[pos + 3] << 16)
            pos += 4
        else:
            words = data[pos + 1]
            pos += 2
        n = words * 2
        if pos + n > end:
            yield sid, b"", "sub-block 0x%02x reaches past the block" % (sid & 0x3F)
            return
        payload = data[pos:pos + n]
        if sid & 0x40:
            if n == 0:
                yield sid, b"", "odd sub-block without data"
                pos += n
                continue
            payload = payload[:-1]
        yield sid, payload, None
        pos += n


def parse_channel_info(p):
    """(channels, mask or None, problem) from the payload of 0x0d, as the reference library's read_channel_info.
    1-5 bytes: byte 0 = channel count, then size-1 bytes of mask (little endian).  6-7 bytes: count-1 = byte 0 | (byte 2 & 0xf) << 8,
    max streams-1 = byte 1 | (byte 2 & 0xf0) << 4, mask in bytes 3-5 (and 6)."""
    n = len(p)
    if n < 1 or n > 7:
        return None, None, "channel info of %d bytes" % n
    if n >= 6:
        ch = (p[0] | ((p[2] & 0xF) << 8)) + 1
        mask = int.from_bytes(p[3:], "little")
        return ch, mask, None
    return p[0], int.from_bytes(p[1:], "little"), None


def analyze(src):
    data = src if isinstance(src, (bytes, bytearray)) else open(src, "rb").read()
    size = len(data)
    diag = []
    r = {"file_size": size, "diagnostics": diag}
    start = id3v2_size(data)
    r["leading_tag_bytes"] = start
    if data[start:start + 4] != MAGIC:
        i = data.find(MAGIC, start, start + (1 << 20))
        if i < 0:
            diag.append("no wvpk block found")
            r["blocks"] = 0
            return r
        diag.append("%d junk bytes before the first block" % (i - start))
        start = i
    blocks = []
    pos = start
    end_of_blocks = start
    while pos + HEADER_SIZE <= size and data[pos:pos + 4] == MAGIC:
        h = parse_header(data, pos)
        total = h["ck_size"] + 8
        if h["ck_size"] < 24:
            diag.append("block at %d: ckSize %d < 24" % (pos, h["ck_size"]))
            break
        if not (MIN_VERSION <= h["version"] <= MAX_VERSION):
            diag.append("block at %d: version 0x%x" % (pos, h["version"]))
        if pos + total > size:
            diag.append("block at %d reaches past the end of the file (%d > %d)" % (pos, pos + total, size))
            h["truncated"] = True
            h["end"] = size
        else:
            h["end"] = pos + total
        h["subs"] = []
        for sid, payload, prob in walk_subblocks(data, pos + HEADER_SIZE, h["end"]):
            if prob:
                diag.append("block at %d: %s" % (pos, prob))
            h["subs"].append((sid & 0x3F, payload))
        blocks.append(h)
        end_of_blocks = h["end"]
        if h.get("truncated"):
            break
        pos += total
    if pos < size and not (blocks and blocks[-1].get("truncated")):
        tail = size - pos
        if data[pos:pos + 8] == b"APETAGEX" or data[pos:pos + 3] == b"TAG" or tail <= 128 + (1 << 20):
            r["trailing_bytes"] = tail
        else:
            diag.append("%d trailing bytes after the last block" % tail)
            r["trailing_bytes"] = tail
    r["blocks"] = len(blocks)
    r["audio_blocks"] = sum(1 for b in blocks if b["block_samples"] > 0)
    first = next((b for b in blocks if b["block_samples"] > 0), None)
    if first is None:
        diag.append("no block with audio")
        return r
    fl = first["flags"]
    r["version"] = first["version"]
    r["first_audio_block"] = blocks.index(first)
    r["first_audio_block_index"] = first["block_index"]
    r["audio_range"] = [start, end_of_blocks]
    r["flags"] = {
        "mono": bool(fl & F_MONO), "hybrid": bool(fl & F_HYBRID), "float": bool(fl & F_FLOAT), "dsd": bool(fl & F_DSD),
        "joint_stereo": bool(fl & F_JOINT), "cross_decorrelation": bool(fl & F_CROSS), "false_stereo": bool(fl & F_FALSE_STEREO),
        "extended_ints": bool(fl & F_EXT_INT), "initial": bool(fl & F_INITIAL), "final": bool(fl & F_FINAL),
        "has_checksum": bool(fl & F_HAS_CHECKSUM), "shift": (fl >> 13) & 31, "magnitude": (fl >> 18) & 31,
        "raw": fl,
    }
    # sample rate
    idx = (fl >> 23) & 15
    rate = SAMPLE_RATES[idx] if idx < RATE_CUSTOM else None
    custom = next((p for i, p in first["subs"] if i == ID_SAMPLE_RATE), None)
    if idx == RATE_CUSTOM:
        if custom is not None and 1 <= len(custom) <= 4:
            rate = int.from_bytes(custom, "little")
        else:
            diag.append("custom sample rate without a usable 0x27 sub-block")
    elif custom is not None:
        diag.append("0x27 sub-block present with the standard rate index %d" % idx)
    # DSD (owner's rule, 2026-10-22): the sample rate is the header rate x rate_multiplier (the "byte" rate of WavpackGetSampleRate, in which
    # total_samples counts; no factor 4), 0/unknown above 4294967295; rate_multiplier is 0 for a non-DSD file, 1 << (shift of 0x0e & 31),
    # 1 without 0x0e
    multiplier = 0
    if fl & F_DSD:
        dsd = next((p for i, p in first["subs"] if i == ID_DSD), None)
        multiplier = 1 << (dsd[0] & 0x1F) if dsd else 1
        if rate is not None:
            rate *= multiplier
            if rate > 0xFFFFFFFF:
                diag.append("the DSD rate is above 4294967295")
                rate = None
    r["sample_rate"] = rate
    r["rate_multiplier"] = multiplier
    r["bits_per_sample"] = None if fl & F_DSD else (32 if fl & F_FLOAT else ((fl & 3) + 1) * 8)
    # channels: the first block sequence (INITIAL .. FINAL) starting at the first audio block
    seq_ch = 0
    for b in blocks[r["first_audio_block"]:]:
        seq_ch += 1 if b["flags"] & F_MONO else 2
        if b["flags"] & F_FINAL:
            break
    single = bool(fl & F_INITIAL) and bool(fl & F_FINAL)
    info = next((p for i, p in first["subs"] if i == ID_CHANNEL_INFO), None)
    mask = None
    info_ch = None
    if info is not None:
        info_ch, mask, prob = parse_channel_info(info)
        if prob:
            diag.append(prob)
    if single:
        channels = 1 if fl & F_MONO else 2
        if info_ch is not None and info_ch != channels:
            diag.append("channel info says %d, the block says %d" % (info_ch, channels))
    else:
        channels = info_ch if info_ch is not None else seq_ch
        if info_ch is not None and info_ch != seq_ch:
            diag.append("channel info says %d, the block sequence has %d" % (info_ch, seq_ch))
    r["channels"] = channels
    r["channel_mask"] = mask
    r["block_sequence_channels"] = seq_ch
    # total samples: valid in the block with block_index 0
    ts = None
    t0 = next((b for b in blocks if b["block_samples"] > 0 and b["block_index"] == 0), None)
    if t0 is None:
        diag.append("first audio block has block_index %d, total samples unknown" % first["block_index"])
    elif t0["total_low"] == UNKNOWN32:
        diag.append("total samples unknown (all ones)")
    else:
        ts = t0["total_samples_raw"]
    r["total_samples"] = ts
    # sum over the first block of every sequence (INITIAL)
    s = 0
    for b in blocks:
        if b["flags"] & F_INITIAL:
            s += b["block_samples"]
    r["sum_of_block_samples"] = s
    if ts is not None and ts != s:
        diag.append("total_samples %d differs from the sum of the blocks %d" % (ts, s))
    if rate:
        r["duration_seconds"] = (ts if ts is not None else s) / rate
    else:
        r["duration_seconds"] = None
    # index continuity of the first group
    nxt = first["block_index"]
    for b in blocks[r["first_audio_block"]:]:
        if b["flags"] & F_INITIAL:
            if b["block_index"] != nxt:
                diag.append("block index %d where %d expected" % (b["block_index"], nxt))
                nxt = b["block_index"]
            nxt += b["block_samples"]
    return r


# ---------------------------------------------------------------- selftest

def find_tool(name):
    p = shutil.which(name)
    if p:
        return p
    try:
        out = subprocess.run(["where", name], capture_output=True, text=True).stdout.splitlines()
        return out[0] if out else None
    except Exception:
        return None


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def make_files(ffmpeg, d):
    cases = []
    base = ["-f", "lavfi", "-i"]
    def add(name, src, extra):
        out = os.path.join(d, name + ".wv")
        res = run([ffmpeg, "-y", "-hide_banner", "-loglevel", "error"] + base + [src] + extra + [out])
        if res.returncode == 0 and os.path.getsize(out) > 0:
            cases.append((name, out))
        else:
            print("SKIP generating %s: %s" % (name, res.stderr.strip()[:200]))
    def sine(rate, sec=2.5):
        return "sine=frequency=440:sample_rate=%d:duration=%s" % (rate, sec)
    add("mono16_44k", sine(44100), ["-ac", "1", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("stereo16_44k", sine(44100), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("stereo16_48k", sine(48000), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("stereo24_44k", sine(44100), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s32p", "-bits_per_raw_sample", "24"])
    add("stereo32_48k", sine(48000), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s32p"])
    add("stereo_float_44k", sine(44100), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "fltp"])
    add("mono8_22k", sine(22050), ["-ac", "1", "-c:a", "wavpack", "-sample_fmt", "u8p"])
    add("stereo16_96k", sine(96000, 1.5), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("stereo16_hybrid", sine(44100), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s16p", "-compression_level", "2", "-b:a", "128k"])
    add("ch51_16_48k", sine(48000), ["-af", "pan=5.1|c0=c0|c1=c0|c2=c0|c3=c0|c4=c0|c5=c0", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("ch3_16_44k", sine(44100), ["-af", "pan=3.0|c0=c0|c1=c0|c2=c0", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("ch8_16_48k", sine(48000), ["-af", "pan=7.1|c0=c0|c1=c0|c2=c0|c3=c0|c4=c0|c5=c0|c6=c0|c7=c0", "-c:a", "wavpack", "-sample_fmt", "s16p"])
    add("stereo16_ape", sine(44100), ["-ac", "2", "-c:a", "wavpack", "-sample_fmt", "s16p", "-metadata", "title=x", "-metadata", "artist=y"])
    # byte-wise variants
    for name, path in list(cases):
        if name == "stereo16_ape":
            raw = open(path, "rb").read()
            tag = b"ID3\x04\x00\x00\x00\x00\x00\x20" + b"\x00" * 32
            open(os.path.join(d, "stereo16_id3v2.wv"), "wb").write(tag + raw)
            cases.append(("stereo16_id3v2", os.path.join(d, "stereo16_id3v2.wv")))
            open(os.path.join(d, "stereo16_id3v1.wv"), "wb").write(raw + b"TAG" + b"\x00" * 125)
            cases.append(("stereo16_id3v1", os.path.join(d, "stereo16_id3v1.wv")))
    return cases


def probe(ffprobe, path):
    res = run([ffprobe, "-v", "error", "-show_entries", "stream=sample_rate,channels,duration:format=duration", "-of", "json", path])
    if res.returncode != 0:
        return None
    j = json.loads(res.stdout)
    st = j["streams"][0]
    dur = st.get("duration") or j.get("format", {}).get("duration")
    return {"sample_rate": int(st["sample_rate"]), "channels": int(st["channels"]), "duration": float(dur) if dur else None}


def selftest(workdir=None):
    ffmpeg = find_tool("ffmpeg")
    ffprobe = find_tool("ffprobe")
    try:
        from mutagen.wavpack import WavPack
    except Exception:
        WavPack = None
    if workdir and os.path.isfile(workdir):
        cases = [(os.path.basename(workdir), workdir)]
        tmp = None
    elif workdir and os.path.isdir(workdir) and any(f.endswith(".wv") for f in os.listdir(workdir)):
        cases = [(f, os.path.join(workdir, f)) for f in sorted(os.listdir(workdir)) if f.endswith(".wv")]
        tmp = None
    else:
        if not ffmpeg:
            print("SKIP: no ffmpeg, cannot generate files")
            return 0
        tmp = tempfile.mkdtemp(prefix="ag4-wv-", dir=workdir if workdir and os.path.isdir(workdir) else None)
        cases = make_files(ffmpeg, tmp)
    rows = []
    fails = 0
    for name, path in cases:
        a = analyze(path)
        checks = []
        def chk(label, ok):
            nonlocal fails
            checks.append((label, ok))
            if not ok:
                fails += 1
        chk("analyze", a.get("sample_rate") is not None and not [d for d in a["diagnostics"]])
        if ffprobe:
            p = probe(ffprobe, path)
            if p is None:
                checks.append(("ffprobe", None))
            else:
                chk("ff.rate", a.get("sample_rate") == p["sample_rate"])
                chk("ff.ch", a.get("channels") == p["channels"])
                if p["duration"] is not None and a.get("duration_seconds") is not None and a.get("sample_rate"):
                    chk("ff.dur", abs(a["duration_seconds"] - p["duration"]) <= 1.0 / a["sample_rate"] + 1e-9)
        if WavPack is not None:
            try:
                m = WavPack(path)
                chk("mg.rate", a.get("sample_rate") == m.info.sample_rate)
                if (a.get("channels") or 0) > 2:
                    # mutagen reads the channel count from the mono flag alone (it ignores sub-block 0x0d): not a yardstick here
                    checks.append(("mutagen says %d channels (known limit)" % m.info.channels, None))
                else:
                    chk("mg.ch", a.get("channels") == m.info.channels)
                chk("mg.bits", a.get("bits_per_sample") == m.info.bits_per_sample)
                chk("mg.len", a.get("duration_seconds") is not None and abs(a["duration_seconds"] - m.info.length) <= 1.0 / a["sample_rate"] + 1e-6)
            except Exception as e:
                checks.append(("mutagen:" + type(e).__name__, None))
        chk("sum==total", a.get("total_samples") == a.get("sum_of_block_samples"))
        status = "FAIL" if any(ok is False for _, ok in checks) else "PASS"
        rows.append((name, status, a, [l for l, ok in checks if ok is False], [l for l, ok in checks if ok is None]))
    print("%-22s %-5s %6s %3s %4s %10s %7s %s" % ("file", "res", "rate", "ch", "bits", "samples", "blocks", "notes"))
    for name, status, a, bad, skipped in rows:
        notes = []
        if bad:
            notes.append("failed: " + ",".join(bad))
        if skipped:
            notes.append("skipped: " + ",".join(skipped))
        notes += a["diagnostics"][:2]
        print("%-22s %-5s %6s %3s %4s %10s %7s %s" % (name, status, a.get("sample_rate"), a.get("channels"), a.get("bits_per_sample"),
                                                      a.get("total_samples"), a.get("blocks"), "; ".join(notes)))
    print("ffprobe: %s, mutagen: %s" % ("yes" if ffprobe else "SKIP", "yes" if WavPack else "SKIP"))
    if tmp:
        shutil.rmtree(tmp, ignore_errors=True)
    print("RESULT: %s (%d failed checks)" % ("FAIL" if fails else "PASS", fails))
    return 1 if fails else 0


# DSD (owner's rule, 2026-10-22): the rate is the header rate x rate_multiplier (1 << shift of 0x0e, 1 without it).  ffprobe agrees with 0x0e
# (table x (1 << shift)); without 0x0e FFmpeg gives table x 4 and the rule table x 1.  mutagen gives table x 4 for a DSD file and ignores 0x0e
# (checked empirically on the export: 176400 for both files, from the table rate 44100 and shift 3), so it differs for both.
KNOWN_DSD_RATE_FFPROBE = {"dsd_flag_only"}
KNOWN_DSD_RATE_MUTAGEN = {"dsd_flag_only", "dsd_shift_subblock", "abi_caller_dsd"}


def builder_selftest(directory):
    """The export of tests/test_wavpack_builder.cpp: every NAME.wv has a NAME.json with the values the builder expects.  The reference must
    agree with the sidecar; ffprobe and mutagen are compared only where they accept the file (the bitstreams are filler, not decodable)."""
    ffprobe = find_tool("ffprobe")
    try:
        from mutagen.wavpack import WavPack
    except Exception:
        WavPack = None
    names = sorted(f[:-3] for f in os.listdir(directory) if f.endswith(".wv"))
    if not names:
        print("FAIL: no .wv files in %s" % directory)
        return 1
    fails = 0
    ff_ok = ff_rej = mg_ok = mg_rej = 0
    ff_rejected, mg_rejected = [], []
    print("%-44s %-5s %-9s %-9s %s" % ("file", "ref", "ffprobe", "mutagen", "notes"))
    for name in names:
        path = os.path.join(directory, name + ".wv")
        with open(os.path.join(directory, name + ".json")) as fh:
            exp = json.load(fh)
        a = analyze(path)
        bad = []
        fl = a.get("flags", {})
        got = {
            "version": a.get("version"), "sample_rate": a.get("sample_rate"), "channels": a.get("channels"),
            "bits_per_sample": a.get("bits_per_sample"), "total_samples": a.get("total_samples"),
            "sum_of_block_samples": a.get("sum_of_block_samples"), "blocks": a.get("blocks"), "audio_blocks": a.get("audio_blocks"),
            "first_audio_block": a.get("first_audio_block"), "first_audio_block_index": a.get("first_audio_block_index"),
            "audio_range": a.get("audio_range"), "channel_mask": a.get("channel_mask"),
            "hybrid": fl.get("hybrid"), "float": fl.get("float"), "dsd": fl.get("dsd"), "rate_multiplier": a.get("rate_multiplier"),
        }
        for k, v in got.items():
            if k in exp and exp[k] != v:
                bad.append("%s: expected %r, reference %r" % (k, exp[k], v))
        diag = a["diagnostics"]
        if exp["diagnostics"]:
            for want in exp["diagnostics"]:
                if not any(want in d for d in diag):
                    bad.append("diagnostic %r missing (got %r)" % (want, diag))
        elif diag:
            bad.append("unexpected diagnostics %r" % (diag,))
        known = []
        ffs = "-"
        if ffprobe:
            p = probe(ffprobe, path)
            if p is None:
                ffs = "reject"
                ff_rej += 1
                ff_rejected.append(name)
            else:
                ffs = "ok"
                ff_ok += 1
                if p["sample_rate"] != exp["sample_rate"]:
                    if name in KNOWN_DSD_RATE_FFPROBE:
                        known.append("ffprobe rate %s (FFmpeg: table x 4 without 0x0e; the rule: table x 1)" % p["sample_rate"])
                    else:
                        bad.append("ffprobe rate %s vs %s" % (p["sample_rate"], exp["sample_rate"]))
                if p["channels"] != exp["channels"]:
                    if p["channels"] == 0 and exp["channel_mask"] is None and exp["channels"] > 2:
                        known.append("ffprobe 0 channels (no 0x0d: FFmpeg cannot tell)")
                    else:
                        bad.append("ffprobe channels %s vs %s" % (p["channels"], exp["channels"]))
        mgs = "-"
        if WavPack is not None:
            try:
                m = WavPack(path)
                mgs = "ok"
                mg_ok += 1
                if m.info.sample_rate != exp["sample_rate"]:
                    if name in KNOWN_DSD_RATE_MUTAGEN:
                        known.append("mutagen rate %s (mutagen: table x 4 for a DSD file, ignores 0x0e; the rule: table x multiplier)" % m.info.sample_rate)
                    else:
                        bad.append("mutagen rate %s vs %s" % (m.info.sample_rate, exp["sample_rate"]))
                if exp["channels"] <= 2 and m.info.channels != exp["channels"]:
                    bad.append("mutagen channels %s vs %s" % (m.info.channels, exp["channels"]))
                if exp["bits_per_sample"] is not None and m.info.bits_per_sample != exp["bits_per_sample"]:
                    bad.append("mutagen bits %s vs %s" % (m.info.bits_per_sample, exp["bits_per_sample"]))
                if exp["total_samples"] is not None and exp["sample_rate"] and abs(m.info.length - exp["total_samples"] / exp["sample_rate"]) > 1e-6:
                    if exp["total_samples"] > 0xFFFFFFFF or name in KNOWN_DSD_RATE_MUTAGEN:
                        known.append("mutagen length (32-bit total only / DSD rate)")
                    else:
                        bad.append("mutagen length %s vs %s" % (m.info.length, exp["total_samples"] / exp["sample_rate"]))
            except Exception as e:
                mgs = "reject"
                mg_rej += 1
                mg_rejected.append("%s (%s)" % (name, type(e).__name__))
        if bad:
            fails += 1
        print("%-44s %-5s %-9s %-9s %s" % (name, "FAIL" if bad else "PASS", ffs, mgs, "; ".join(bad + ["known: " + k for k in known])))
    print("files: %d, failed: %d" % (len(names), fails))
    print("ffprobe: %s (accepted %d, rejected %d)" % ("yes" if ffprobe else "SKIP", ff_ok, ff_rej))
    if ff_rejected:
        print("  ffprobe rejected: " + ", ".join(ff_rejected))
    print("mutagen: %s (accepted %d, rejected %d)" % ("yes" if WavPack else "SKIP", mg_ok, mg_rej))
    if mg_rejected:
        print("  mutagen rejected: " + ", ".join(mg_rejected))
    print("RESULT: %s" % ("FAIL" if fails else "PASS"))
    return 1 if fails else 0


def main(argv):
    args = [a for a in argv if not a.startswith("--")]
    if "--builder-selftest" in argv:
        if not args:
            print("usage: --builder-selftest <dir>")
            return 2
        return builder_selftest(args[0])
    if "--selftest" in argv:
        return selftest(args[0] if args else None)
    if not args:
        print(__doc__)
        return 2
    files = []
    for a in args:
        if os.path.isdir(a):
            for root, _, fs in os.walk(a):
                files += [os.path.join(root, f) for f in sorted(fs) if f.lower().endswith(".wv")]
        else:
            files.append(a)
    for f in files:
        r = analyze(f)
        if "--json" in argv:
            r["file"] = f
            print(json.dumps(r))
        else:
            fl = r.get("flags", {})
            print("%s size=%d ver=%s rate=%s mult=%s ch=%s mask=%s bits=%s hybrid=%s float=%s dsd=%s total=%s sum=%s dur=%s blocks=%s audio=%s first_idx=%s range=%s diag=%s" % (
                os.path.basename(f) if "--names" in argv else "#%d" % files.index(f), r["file_size"], r.get("version") and hex(r["version"]),
                r.get("sample_rate"), r.get("rate_multiplier"), r.get("channels"), r.get("channel_mask"), r.get("bits_per_sample"), fl.get("hybrid"),
                fl.get("float"), fl.get("dsd"), r.get("total_samples"), r.get("sum_of_block_samples"),
                r.get("duration_seconds") and round(r["duration_seconds"], 3), r.get("blocks"), r.get("audio_blocks"),
                r.get("first_audio_block_index"), r.get("audio_range"), r["diagnostics"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
