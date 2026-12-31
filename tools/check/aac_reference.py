"""An independent reader of raw AAC files (ADTS and ADIF), written from the digest docs/formats/aac-sources.md and the rules of the plan
docs/formats/aac.md and nothing else - not from src/, not from AG3, not from tests/support.

  python -I tools/check/aac_reference.py <file-or-dir> [--json]    one line per .aac/.adts/.adif file (read only)
  python -I tools/check/aac_reference.py --selftest [workdir]      FFmpeg-made ADTS files (tagged, concatenated, hand-patched) and
                                                                   hand-built ADIF / PCE files against ffprobe and mutagen

analyze(path_or_bytes) returns a dict (see the code); `diagnostics` lists everything that does not add up as (severity, text) pairs,
severity "info" or "warning". Tags are only located (extents and one flag per kind), never decoded.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350]
PROFILE_NAMES = {1: "Main", 2: "LC", 3: "SSR", 4: "LTP"}
SCAN_LIMIT = 64 * 1024      # the bounded search for the first frame (plan: limits.max_scan_without_structure)
GAP_LIMIT = 1 << 20         # bytes searched for one resync
ESTIMATE_FRAMES = 100       # the frames the estimate looks at (mutagen's number)


# ---------------------------------------------------------------- tag extents

def id3v2_at(data, pos, limit):
    """Total size of an ID3v2 tag at pos (header + size + footer), or 0."""
    if pos + 10 > limit or data[pos:pos + 3] != b"ID3":
        return 0
    major, rev, flags = data[pos + 3], data[pos + 4], data[pos + 5]
    if major not in (2, 3, 4) or rev == 0xFF:
        return 0
    s = data[pos + 6:pos + 10]
    if any(b >= 0x80 for b in s):
        return 0
    size = (s[0] << 21) | (s[1] << 14) | (s[2] << 7) | s[3]
    total = 10 + size + (10 if (major == 4 and flags & 0x10) else 0)
    if pos + total > limit:
        return -total       # runs past: not a tag
    return total


def ape_header(data, pos, limit):
    """(version, size, count, flags) of an APE header or footer at pos, or None."""
    if pos < 0 or pos + 32 > limit or data[pos:pos + 8] != b"APETAGEX":
        return None
    ver, size, count, flags = struct.unpack_from("<IIII", data, pos + 8)
    if ver not in (1000, 2000) or size < 32 or count * 11 > size - 32:
        return None
    return ver, size, count, flags


def start_tags(data, limit):
    tags, pos, diags = [], 0, []
    while pos < limit:
        n = id3v2_at(data, pos, limit)
        if n > 0:
            tags.append({"kind": "id3v2", "offset": pos, "size": n, "version": data[pos + 3]})
            pos += n
            continue
        if n < 0:
            diags.append(("warning", "ID3v2 tag at %d runs past the file (size %d)" % (pos, -n)))
        h = ape_header(data, pos, limit)
        if h and (h[3] & 0x80000000) and (h[3] & 0x20000000):          # a header: bit 31 has header, bit 29 is the header
            total = 32 + h[1]
            if pos + total <= limit:
                tags.append({"kind": "ape", "offset": pos, "size": total, "version": h[0]})
                pos += total
                continue
        break
    return tags, pos, diags


def end_tags(data, lo, end):
    """Tags at the end, in any order; returns (list from the file start, new end)."""
    found = []
    first = True
    while end > lo:
        # an ID3v1 tag is a tag only as the very last bytes of the file; one in front of another tag at the end is no tag, its bytes are audio
        # (M2.6e; owner's decision D3 of M2.6h, 2026-10-25)
        was_first, first = first, False
        # nor is the "TAG" of an "APETAGEX" at EOF-131 that is a valid APE header or footer (docs/formats/id3v1-lyrics3.md: the APE tag of exactly 131 bytes)
        of_ape = end - 131 >= lo and data[end - 131:end - 123] == b"APETAGEX" and ape_header(data, end - 131, end)
        # and behind a valid APE footer that ends the file no ID3v1 tag stands: the APE specification puts it behind that footer (the same rules)
        foot = ape_header(data, end - 32, end) if end - 32 >= lo else None
        of_ape = of_ape or (foot and not (foot[3] & 0x20000000) and end - foot[1] - (32 if foot[3] & 0x80000000 else 0) >= lo)
        if was_first and end - 128 >= lo and data[end - 128:end - 125] == b"TAG" and not of_ape:
            size = 128
            if end - 355 >= lo and data[end - 355:end - 351] == b"TAG+":
                size = 355
            found.append({"kind": "id3v1", "offset": end - size, "size": size})
            end -= size
            continue
        if end - 15 >= lo and data[end - 9:end] == b"LYRICS200":
            digits = data[end - 15:end - 9]
            if digits.isdigit():
                n = int(digits)
                st = end - 15 - n
                if st >= lo and data[st:st + 11] == b"LYRICSBEGIN":
                    found.append({"kind": "lyrics3", "offset": st, "size": end - st, "version": 2})
                    end = st
                    continue
        if end - 20 >= lo and data[end - 9:end] == b"LYRICSEND":
            st = data.rfind(b"LYRICSBEGIN", max(lo, end - 9 - 5100 - 11), end)
            if st >= 0:
                found.append({"kind": "lyrics3", "offset": st, "size": end - st, "version": 1})
                end = st
                continue
        h = ape_header(data, end - 32, end)
        if h and not (h[3] & 0x20000000):                                # a footer
            total = h[1] + (32 if (h[3] & 0x80000000) else 0)
            if end - total >= lo:
                found.append({"kind": "ape", "offset": end - total, "size": total, "version": h[0]})
                end -= total
                continue
        break
    found.reverse()
    return found, end


# ---------------------------------------------------------------- bits

class Bits:
    def __init__(self, data, pos, limit):
        self.data, self.pos, self.limit = data, pos * 8, limit * 8      # bit positions

    def read(self, n):
        if self.pos + n > self.limit:
            raise ValueError("bit reader past the end")
        v = 0
        for _ in range(n):
            v = (v << 1) | ((self.data[self.pos >> 3] >> (7 - (self.pos & 7))) & 1)
            self.pos += 1
        return v


def parse_pce(br, base_bit):
    """The program config element; byte alignment is relative to base_bit. Layout from the digest (the digest does not give the widths
    of the LFE and associated data tags and the coupling flag: 4, 4 and 1+4 bits are taken, the usual ones)."""
    r = br.read
    pce = {"tag": r(4), "object_type": r(2), "sfi": r(4)}
    nfront, nside, nback, nlfe, nassoc, ncc = r(4), r(4), r(4), r(2), r(3), r(4)
    if r(1):
        r(4)
    if r(1):
        r(4)
    if r(1):
        r(3)
    ch = 0
    for n in (nfront, nside, nback):
        for _ in range(n):
            cpe = r(1)
            r(4)
            ch += 1 + cpe
    for _ in range(nlfe):
        r(4)
        ch += 1
    for _ in range(nassoc):
        r(4)
    for _ in range(ncc):
        r(1)
        r(4)
    br.pos += (-(br.pos - base_bit)) % 8
    clen = r(8)
    for _ in range(clen):
        r(8)
    pce.update(channels=ch, counts=(nfront, nside, nback, nlfe, nassoc, ncc), comment_len=clen, profile=pce["object_type"] + 1,
               sample_rate=RATES[pce["sfi"]] if pce["sfi"] < len(RATES) else None)
    return pce


# ---------------------------------------------------------------- ADTS

def adts_header(data, pos, end):
    if pos + 7 > end or data[pos] != 0xFF or (data[pos + 1] & 0xF6) != 0xF0:
        return None
    b = data[pos:pos + 7]
    h = {
        "id": (b[1] >> 3) & 1, "protection_absent": b[1] & 1, "profile": b[2] >> 6, "sfi": (b[2] >> 2) & 0xF,
        "private": (b[2] >> 1) & 1, "channel_config": ((b[2] & 1) << 2) | (b[3] >> 6),
        "length": ((b[3] & 3) << 11) | (b[4] << 3) | (b[5] >> 5), "fullness": ((b[5] & 0x1F) << 6) | (b[6] >> 2),
        "blocks": (b[6] & 3) + 1,
    }
    h["header_len"] = 7 if h["protection_absent"] else 9
    if h["sfi"] > 12 or h["length"] < h["header_len"]:
        return None
    h["fixed"] = (h["id"], h["profile"], h["sfi"], h["channel_config"])
    return h


def chain_at(data, pos, end, count=3):
    h0 = adts_header(data, pos, end)
    if not h0:
        return False
    p = pos
    for _ in range(count):
        h = adts_header(data, p, end)
        if not h or h["fixed"] != h0["fixed"] or p + h["length"] > end:
            return False
        p += h["length"]
    return True


def channels_of(cfg):
    return 8 if cfg == 7 else cfg


def analyze(src):
    data = src if isinstance(src, (bytes, bytearray)) else open(src, "rb").read()
    size = len(data)
    r = {"file_size": size, "container": None, "diagnostics": [], "tags_start": [], "tags_end": [], "tags": {}}
    diags = r["diagnostics"]
    tstart, pos, d0 = start_tags(data, size)
    diags += d0
    tend, end = end_tags(data, pos, size)
    r["tags_start"], r["tags_end"] = tstart, tend
    r["tags"] = {k: any(t["kind"] == k for t in tstart + tend) for k in ("id3v2", "ape", "id3v1", "lyrics3")}
    # the first frame (or the ADIF magic): at pos, else a bounded search
    first = None
    for p in range(pos, min(end, pos + SCAN_LIMIT + 1)):
        if data[p:p + 4] == b"ADIF":
            first, r["container"] = p, "adif"
            break
        # directly behind the tags one valid frame is enough (plan, "Tags and the first frame"); the chain of three is for the search
        if data[p] == 0xFF and ((p == pos and adts_header(data, p, end)) or chain_at(data, p, end)):
            first, r["container"] = p, "adts"
            break
    if first is None:
        diags.append(("warning", "no ADIF magic and no chain of three ADTS frames within %d bytes" % SCAN_LIMIT))
        return r
    if first > pos:
        diags.append(("warning", "%d junk bytes between %d and the first frame at %d" % (first - pos, pos, first)))
    r["first_frame"] = first
    r["audio_range"] = (first, end)
    r["audio_size"] = end - first
    if r["container"] == "adts":
        adts(data, r, first, end)
    else:
        adif(data, r, first, end)
    return r


def adts(data, r, first, end):
    diags = r["diagnostics"]
    h0 = adts_header(data, first, end)
    r["mpeg_version"] = "MPEG-2" if h0["id"] else "MPEG-4"
    r["profile"] = h0["profile"] + 1
    r["profile_name"] = PROFILE_NAMES.get(r["profile"])
    r["sample_rate"] = RATES[h0["sfi"]]
    r["channel_config"] = h0["channel_config"]
    r["channels"] = channels_of(h0["channel_config"])
    r["crc"] = not h0["protection_absent"]
    if h0["channel_config"] == 0:
        r["channels"] = 0
        if h0["blocks"] == 1:
            try:
                p = first + h0["header_len"]
                br = Bits(data, p, min(end, first + h0["length"]))
                base = br.pos
                if br.read(3) == 5:
                    pce = parse_pce(br, base)
                    r["pce"] = pce
                    r["channels"] = pce["channels"]
                else:
                    diags.append(("info", "channel configuration 0 and the first element is no PCE"))
            except ValueError:
                diags.append(("info", "channel configuration 0 and the PCE does not fit the first frame"))
        else:
            diags.append(("info", "channel configuration 0 and %d raw data blocks in the first frame" % h0["blocks"]))
        if r["channels"] == 0 and not any(d[1].startswith("channel configuration 0") for d in diags):
            diags.append(("info", "channel configuration 0 and no usable PCE"))
    frames = samples = frame_bytes = 0
    vbr = False
    id3_inside = []
    gaps = []
    est_n = est_bytes = est_blocks = 0
    pos = first
    gap_total = 0
    while pos < end:
        h = adts_header(data, pos, end)
        if h and h["fixed"] == h0["fixed"] and pos + h["length"] <= end:
            frames += 1
            samples += h["blocks"] * 1024
            frame_bytes += h["length"]
            vbr = vbr or h["fullness"] == 0x7FF
            if est_n < ESTIMATE_FRAMES:
                est_n += 1
                est_bytes += h["length"]
                est_blocks += h["blocks"]
            pos += h["length"]
            continue
        # a gap: an ID3v2 tag, a frame of another stream, a frame cut by the end, or damage
        gstart = pos
        n = id3v2_at(data, pos, end)
        if n > 0:
            id3_inside.append({"offset": pos, "size": n})
            diags.append(("info", "ID3v2 tag inside the stream at %d (%d bytes)" % (pos, n)))
            pos += n
            continue
        if h and h["fixed"] != h0["fixed"]:
            diags.append(("warning", "fixed header differs at %d (rate %s, channels %d, profile %d)" % (
                pos, RATES[h["sfi"]], h["channel_config"], h["profile"] + 1)))
        elif h:
            diags.append(("warning", "frame at %d runs past the region (length %d)" % (pos, h["length"])))
        q = pos + 1
        found = None
        lim = min(end, pos + GAP_LIMIT)
        while q < lim:
            if data[q] == 0xFF:
                g = adts_header(data, q, end)
                if g and g["fixed"] == h0["fixed"] and q + g["length"] <= end:
                    nx = q + g["length"]
                    if nx == end or adts_header(data, nx, end):
                        found = q
                        break
            elif data[q] == 0x49 and id3v2_at(data, q, end) > 0:
                found = q
                break
            q += 1
        if found is None:
            gaps.append((gstart, end - gstart))
            gap_total += end - gstart
            if not (h and h["fixed"] == h0["fixed"]):
                diags.append(("warning", "damaged region at %d to the end of the audio (%d bytes), no further frame" % (gstart, end - gstart)))
            pos = end
            break
        gaps.append((gstart, found - gstart))
        gap_total += found - gstart
        diags.append(("warning", "damaged region at %d (%d bytes)" % (gstart, found - gstart)))
        pos = found
    r.update(frames=frames, samples_exact=samples, frame_bytes=frame_bytes, vbr=vbr, id3v2_inside=id3_inside, gaps=gaps,
             damaged_bytes=gap_total)
    rate = r["sample_rate"]
    if est_n:
        avg_len = est_bytes / est_n
        avg_samples = est_blocks * 1024 / est_n
        r["estimated_samples"] = int((end - first) / avg_len * avg_samples)
        r["duration_estimate"] = r["estimated_samples"] / rate
    r["duration_exact"] = samples / rate
    r["bit_rate"] = int(frame_bytes * 8 / r["duration_exact"]) if samples else None
    r["header_fullness_vbr"] = vbr


def adif(data, r, first, end):
    diags = r["diagnostics"]
    r["mpeg_version"] = "MPEG-2"
    try:
        br = Bits(data, first, min(end, first + SCAN_LIMIT))
        base = br.pos
        br.read(32)
        if br.read(1):
            br.read(72)
            r["copyright_id"] = True
        else:
            r["copyright_id"] = False
        br.read(2)
        r["bitstream_type"] = br.read(1)
        r["adif_bit_rate"] = br.read(23)
        n = br.read(4) + 1
        pces = []
        for _ in range(n):
            if r["bitstream_type"] == 0:
                br.read(20)
            pces.append(parse_pce(br, base))
        r["pces"] = pces
        hdr_end = (br.pos + 7) // 8
    except ValueError:
        diags.append(("warning", "ADIF header does not fit the head read"))
        return
    r["header_size"] = hdr_end - first
    p0 = pces[0]
    r["profile"] = p0["profile"]
    r["profile_name"] = PROFILE_NAMES.get(p0["profile"])
    r["sample_rate"] = p0["sample_rate"]
    r["channels"] = p0["channels"]
    r["vbr"] = bool(r["bitstream_type"])
    r["samples_exact"] = 0
    body = end - hdr_end
    r["body_size"] = body
    if r["adif_bit_rate"] == 0:
        diags.append(("info", "ADIF bit rate 0: the duration is unknown"))
        r["duration_estimate"] = None
    else:
        r["duration_estimate"] = body * 8 / r["adif_bit_rate"]
    r["bit_rate"] = r["adif_bit_rate"] or None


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


def ffprobe_info(ffprobe, path):
    res = run([ffprobe, "-v", "error", "-count_packets", "-show_entries", "stream=sample_rate,channels,duration,nb_read_packets,profile:format=duration",
               "-of", "json", path])
    if res.returncode != 0 or not res.stdout.strip():
        return None
    try:
        j = json.loads(res.stdout)
        st = j["streams"][0]
    except (ValueError, KeyError, IndexError):
        return None
    dur = st.get("duration") or j.get("format", {}).get("duration")
    return {"sample_rate": int(st["sample_rate"]), "channels": int(st["channels"]), "duration": float(dur) if dur else None,
            "packets": int(st["nb_read_packets"]) if st.get("nb_read_packets") else None, "profile": st.get("profile")}


def mutagen_info(path):
    try:
        from mutagen.aac import AAC
        i = AAC(path).info
        return {"sample_rate": i.sample_rate, "channels": i.channels, "duration": i.length, "bitrate": i.bitrate}
    except Exception as e:
        return {"error": "%s: %s" % (type(e).__name__, e)}


class BitW:
    def __init__(self):
        self.bits = []

    def w(self, v, n):
        self.bits += [(v >> (n - 1 - i)) & 1 for i in range(n)]

    def align(self):
        while len(self.bits) % 8:
            self.bits.append(0)

    def bytes(self):
        self.align()
        return bytes(int("".join(map(str, self.bits[i:i + 8])), 2) for i in range(0, len(self.bits), 8))


def write_pce(bw, sfi, fronts, sides, backs, lfe, obj=1, base=0):
    """fronts/sides/backs: lists of cpe flags."""
    bw.w(0, 4)
    bw.w(obj, 2)
    bw.w(sfi, 4)
    bw.w(len(fronts), 4)
    bw.w(len(sides), 4)
    bw.w(len(backs), 4)
    bw.w(lfe, 2)
    bw.w(0, 3)
    bw.w(0, 4)
    bw.w(0, 1)
    bw.w(0, 1)
    bw.w(0, 1)
    for lst in (fronts, sides, backs):
        for i, c in enumerate(lst):
            bw.w(c, 1)
            bw.w(i, 4)
    for i in range(lfe):
        bw.w(i, 4)
    while (len(bw.bits) - base) % 8:
        bw.bits.append(0)
    bw.w(0, 8)


def make_adif(fronts, sides, backs, lfe, sfi, bitrate, vbr, copyright_id, body, npce=1):
    bw = BitW()
    for c in b"ADIF":
        bw.w(c, 8)
    bw.w(1 if copyright_id else 0, 1)
    if copyright_id:
        for c in b"CPRIGHT!!":
            bw.w(c, 8)
    bw.w(0, 2)
    bw.w(1 if vbr else 0, 1)
    bw.w(bitrate, 23)
    bw.w(npce - 1, 4)
    for _ in range(npce):
        if not vbr:
            bw.w(0x12345, 20)
        write_pce(bw, sfi, fronts, sides, backs, lfe)
    return bw.bytes() + body


def make_adts_pce(frames, sfi, fronts, sides, backs, lfe, framelen=60):
    out = b""
    for _ in range(frames):
        bw = BitW()
        bw.w(5, 3)
        write_pce(bw, sfi, fronts, sides, backs, lfe, base=0)
        raw = bw.bytes()
        raw = raw + b"\x00" * (framelen - 7 - len(raw))
        n = framelen
        hdr = bytes([0xFF, 0xF1, (1 << 6) | (sfi << 2) | 0, 0x00 | ((n >> 11) & 3), (n >> 3) & 0xFF, ((n & 7) << 5) | 0x1F, 0xFC])
        out += hdr + raw
    return out


def add_crc(data):
    """Rewrite an ADTS stream with protection_absent 0: two zero CRC bytes in every frame (hand-built; the CRC value is not checked)."""
    out, pos = bytearray(), 0
    while pos < len(data):
        h = adts_header(data, pos, len(data))
        if not h:
            break
        n = h["length"] + 2
        f = bytearray(data[pos:pos + h["length"]])
        f[1] &= 0xFE
        f[3] = (f[3] & 0xFC) | ((n >> 11) & 3)
        f[4] = (n >> 3) & 0xFF
        f[5] = (f[5] & 0x1F) | ((n & 7) << 5)
        out += f[:7] + b"\x00\x00" + f[7:]
        pos += h["length"]
    return bytes(out)


def make_files(ffmpeg, d):
    cases = []        # (name, path, expect dict)
    def gen(name, rate, layout, secs=2.5, extra=None, id3=False, ape=False):
        out = os.path.join(d, name + ".aac")
        src = "sine=frequency=440:sample_rate=%d:duration=%s" % (rate, secs)
        cmd = [ffmpeg, "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", src]
        if layout == "5.1":
            cmd += ["-af", "pan=5.1|c0=c0|c1=c0|c2=c0|c3=c0|c4=c0|c5=c0"]
        elif layout == "mono":
            cmd += ["-ac", "1"]
        else:
            cmd += ["-ac", "2"]
        cmd += ["-c:a", "aac"] + (extra or []) + ["-f", "adts", "-write_id3v2", "1" if id3 else "0"]
        if ape:
            cmd += ["-write_apetag", "1"]
        cmd += [out]
        res = run(cmd)
        if res.returncode == 0 and os.path.getsize(out) > 0:
            return out
        print("SKIP generating %s: %s" % (name, res.stderr.strip()[:200]))
        return None
    chans = {"5.1": 6, "mono": 1, "stereo": 2}
    for rate in (44100, 48000, 22050):
        for lay in ("stereo", "mono", "5.1"):
            if lay == "5.1" and rate == 22050:
                continue
            p = gen("%s_%d" % (lay.replace(".", ""), rate), rate, lay)
            if p:
                cases.append(("%s_%d" % (lay.replace(".", ""), rate), p, {"rate": rate, "channels": chans[lay]}))
    p = gen("stereo_44100_id3", 44100, "stereo", id3=True)
    if p:
        cases.append(("stereo_44100_id3", p, {"rate": 44100, "channels": 2, "id3v2": True}))
    p = gen("stereo_44100_mpeg2", 44100, "stereo", extra=[], id3=False)
    p2 = None
    if p:
        out = os.path.join(d, "stereo_44100_mpeg2.aac")
        res = run([ffmpeg, "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=2.5",
                   "-ac", "2", "-c:a", "aac", "-f", "adts", "-write_mpeg2", "1", out])
        if res.returncode == 0:
            cases.append(("stereo_44100_mpeg2", out, {"rate": 44100, "channels": 2, "version": "MPEG-2"}))
    p = gen("stereo_44100_apemux", 44100, "stereo", ape=True)
    if p:
        cases.append(("stereo_44100_apemux", p, {"rate": 44100, "channels": 2, "ape": True}))
    base = [c for c in cases if c[0] == "stereo_44100"]
    if base:
        raw = open(base[0][1], "rb").read()
        crc = os.path.join(d, "stereo_44100_crc.aac")
        open(crc, "wb").write(add_crc(raw))
        cases.append(("stereo_44100_crc", crc, {"rate": 44100, "channels": 2, "crc": True}))
        try:
            from mutagen.apev2 import APEv2
            from mutagen.id3 import ID3, TIT2, TPE1
            def copy(name):
                pth = os.path.join(d, name + ".aac")
                open(pth, "wb").write(raw)
                return pth
            def v2(pth, ver):
                t = ID3()
                t.add(TIT2(encoding=3, text=["Title"]))
                t.add(TPE1(encoding=3, text=["Artist"]))
                t.save(pth, v1=0, v2_version=ver)
            def ape(pth):
                t = APEv2()
                t["Title"] = "Title"
                t["Artist"] = "Artist"
                t.save(pth)
            def v1(pth):
                t = ID3()
                t.add(TIT2(encoding=0, text=["Title"]))
                t.save(pth, v1=2, v2_version=4)
            # no-op saves of ID3 write both; v1 only: write v2 then strip is not needed - use raw v1 bytes instead
            def raw_v1(pth):
                with open(pth, "ab") as f:
                    f.write(b"TAG" + b"Title".ljust(30, b"\0") + b"\0" * 30 * 2 + b"2000" + b"\0" * 30 + b"\xff")
            e = {"rate": 44100, "channels": 2}
            p = copy("t_ape"); ape(p); cases.append(("t_ape", p, dict(e, ape=True)))
            p = copy("t_v1"); raw_v1(p); cases.append(("t_v1", p, dict(e, id3v1=True)))
            p = copy("t_ape_v1"); ape(p); raw_v1(p); cases.append(("t_ape_v1", p, dict(e, ape=True, id3v1=True)))
            p = copy("t_v1_ape"); raw_v1(p); ape(p); cases.append(("t_v1_ape", p, dict(e, ape=True, id3v1=False, damaged=128)))   # an ID3v1 tag in front of an APE tag is no tag: its 128 bytes are audio (D3)
            p = copy("t_v23"); v2(p, 3); cases.append(("t_v23", p, dict(e, id3v2=True)))
            p = copy("t_v24"); v2(p, 4); cases.append(("t_v24", p, dict(e, id3v2=True)))
            p = copy("t_v24_ape_v1"); v2(p, 4); ape(p); raw_v1(p); cases.append(("t_v24_ape_v1", p, dict(e, id3v2=True, ape=True, id3v1=True)))
        except ImportError:
            print("SKIP tag variants: mutagen missing")
    idf = [c for c in cases if c[0] == "stereo_44100_id3"]
    if idf:
        raw = open(idf[0][1], "rb").read()
        cc = os.path.join(d, "concat_id3.aac")
        open(cc, "wb").write(raw + raw)
        cases.append(("concat_id3", cc, {"rate": 44100, "channels": 2, "inside": 1, "id3v2": True}))
    return cases


def selftest(workdir=None):
    ffmpeg, ffprobe = find_tool("ffmpeg"), find_tool("ffprobe")
    d = workdir or os.path.join(tempfile.gettempdir(), "ag4-aac-selftest")
    os.makedirs(d, exist_ok=True)
    fails, diffs = 0, []
    def check(name, ok, msg):
        nonlocal fails
        if not ok:
            fails += 1
            print("  FAIL %s: %s" % (name, msg))
    cases = make_files(ffmpeg, d) if ffmpeg else []
    if not ffmpeg or not ffprobe:
        print("ffmpeg/ffprobe missing: only hand-built cases")
    nok = 0
    results = {}
    for name, path, exp in cases:
        r = analyze(path)
        results[name] = r
        before = fails
        ff = ffprobe_info(ffprobe, path) if ffprobe else None
        mg = mutagen_info(path)
        check(name, r["container"] == "adts", "container %s" % r["container"])
        check(name, r.get("sample_rate") == exp["rate"], "rate %s != %s" % (r.get("sample_rate"), exp["rate"]))
        check(name, r.get("channels") == exp["channels"], "channels %s != %s" % (r.get("channels"), exp["channels"]))
        for k, key in (("id3v2", "id3v2"), ("ape", "ape"), ("id3v1", "id3v1")):
            check(name, r["tags"][key] == bool(exp.get(k)), "tag flag %s is %s" % (k, r["tags"][key]))
        if exp.get("version"):
            check(name, r.get("mpeg_version") == exp["version"], "version %s" % r.get("mpeg_version"))
        if "crc" in exp:
            check(name, r.get("crc") is True, "crc flag")
        if exp.get("inside"):
            check(name, len(r["id3v2_inside"]) == 1, "id3v2 inside: %s" % r["id3v2_inside"])
        check(name, r["damaged_bytes"] == exp.get("damaged", 0), "damaged bytes %d: %s" % (r["damaged_bytes"], r["diagnostics"]))
        if ff:
            check(name, ff["sample_rate"] == r["sample_rate"] and ff["channels"] == r["channels"], "ffprobe %s" % ff)
            if ff["packets"] is not None:
                check(name, ff["packets"] == r["frames"], "frames %d != ffprobe packets %d" % (r["frames"], ff["packets"]))
            if ff["duration"] is not None:
                tol = 1024.0 / r["sample_rate"]
                dd = abs(ff["duration"] - r["duration_exact"])
                if dd > tol:
                    diffs.append("%s: duration exact %.4f vs ffprobe %.4f" % (name, r["duration_exact"], ff["duration"]))
        if "error" in mg:
            diffs.append("%s: mutagen: %s" % (name, mg["error"]))
        else:
            check(name, mg["sample_rate"] == r["sample_rate"] and mg["channels"] == r["channels"], "mutagen %s" % mg)
            if abs(mg["duration"] - r["duration_exact"]) > 2 * 1024.0 / r["sample_rate"]:
                diffs.append("%s: duration exact %.4f vs mutagen estimate %.4f" % (name, r["duration_exact"], mg["duration"]))
        if r.get("duration_estimate") and abs(r["duration_estimate"] - r["duration_exact"]) > 0.15 * r["duration_exact"] + 0.1:
            diffs.append("%s: own estimate %.3f vs exact %.3f" % (name, r["duration_estimate"], r["duration_exact"]))
        print("%s %s frames=%d dur=%.3f est=%.3f ff=%s mg=%s" % ("PASS" if fails == before else "FAIL", name, r["frames"], r["duration_exact"],
              r.get("duration_estimate") or 0, ff and ff["duration"], mg.get("duration")))
        nok += fails == before
    # a doubled file: twice the frames of the single one
    if "concat_id3" in results and "stereo_44100_id3" in results:
        a, b = results["stereo_44100_id3"], results["concat_id3"]
        check("concat_id3", b["frames"] == 2 * a["frames"], "frames %d vs 2 x %d" % (b["frames"], a["frames"]))
    # hand-built ADIF
    def adif_case(name, blob, exp, tail=b""):
        nonlocal nok
        path = os.path.join(d, name + ".aac")
        open(path, "wb").write(blob + tail)
        before = fails
        r = analyze(path)
        mg = mutagen_info(path)
        check(name, r["container"] == "adif", "container %s" % r["container"])
        for k, v in exp.items():
            check(name, r.get(k) == v, "%s %s != %s" % (k, r.get(k), v))
        if "error" in mg:
            diffs.append("%s: mutagen: %s" % (name, mg["error"]))
        else:
            check(name, mg["sample_rate"] == r["sample_rate"] and mg["channels"] == r["channels"], "mutagen %s" % mg)
            if r.get("duration_estimate") and abs(mg["duration"] - r["duration_estimate"]) > 0.0005:
                diffs.append("%s: ADIF duration %.4f vs mutagen %.4f" % (name, r["duration_estimate"], mg["duration"]))
        print("%s %s rate=%s ch=%s dur=%s mg=%s" % ("PASS" if fails == before else "FAIL", name, r.get("sample_rate"), r.get("channels"),
              r.get("duration_estimate"), mg))
        nok += fails == before
        cases.append((name, path, None))
    body = bytes(range(256)) * 20
    adif_case("adif_stereo_cbr", make_adif([1], [], [], 0, 4, 128000, False, False, body), dict(sample_rate=44100, channels=2, profile=2, vbr=False))
    adif_case("adif_51_cbr_cr", make_adif([0, 1], [], [1], 1, 3, 256000, False, True, body), dict(sample_rate=48000, channels=6, copyright_id=True))
    adif_case("adif_stereo_vbr", make_adif([1], [], [], 0, 4, 128000, True, False, body), dict(vbr=True, channels=2))
    adif_case("adif_rate0", make_adif([1], [], [], 0, 4, 0, False, False, body), dict(duration_estimate=None, channels=2))
    adif_case("adif_2pce", make_adif([1], [], [], 0, 4, 128000, False, False, body, npce=2), dict(channels=2))
    adif_case("adif_id3v2_v1", b"ID3\x04\x00\x00\x00\x00\x00\x20" + b"\0" * 32 + make_adif([1], [], [], 0, 4, 128000, False, False, body),
              dict(channels=2), tail=b"TAG" + b"\0" * 124 + b"\xff")
    # hand-built ADTS with channel configuration 0 and a PCE
    pce = make_adts_pce(6, 3, [0, 1], [], [1], 1)
    path = os.path.join(d, "adts_pce51.aac")
    open(path, "wb").write(pce)
    r = analyze(path)
    before = fails
    check("adts_pce51", r["container"] == "adts" and r["channels"] == 6 and r["channel_config"] == 0, "got %s ch=%s" % (r["container"], r.get("channels")))
    check("adts_pce51", r["frames"] == 6, "frames %s" % r.get("frames"))
    ff = ffprobe_info(ffprobe, path) if ffprobe else None
    print("%s adts_pce51 ch=%s ffprobe=%s mutagen=%s" % ("PASS" if fails == before else "FAIL", r["channels"], ff, mutagen_info(path)))
    nok += fails == before
    cases.append(("adts_pce51", path, None))
    # damage: junk between frames, a frame of another rate, a cut last frame
    src = [c for c in cases if c[0] == "stereo_44100"]
    if src:
        raw = open(src[0][1], "rb").read()
        h = adts_header(raw, 0, len(raw))
        other = [c for c in cases if c[0] == "stereo_48000"]
        n0 = analyze(raw)["frames"]
        l0 = h["length"]
        # junk (not a frame start) after the 10th frame
        pos = 0
        for _ in range(10):
            pos += adts_header(raw, pos, len(raw))["length"]
        junk = raw[:pos] + b"\x00\x11\x22\x33\x44" + raw[pos:]
        r = analyze(junk)
        before = fails
        check("junk", r["frames"] == n0 and r["damaged_bytes"] == 5, "frames %d/%d damaged %d" % (r["frames"], n0, r["damaged_bytes"]))
        print("%s junk_between_frames frames=%d damaged=%d" % ("PASS" if fails == before else "FAIL", r["frames"], r["damaged_bytes"]))
        nok += fails == before
        cut = raw[:-3]
        r = analyze(cut)
        before = fails
        check("cut", r["frames"] == n0 - 1, "frames %d vs %d" % (r["frames"], n0 - 1))
        print("%s cut_last_frame frames=%d diag=%s" % ("PASS" if fails == before else "FAIL", r["frames"], r["diagnostics"]))
        nok += fails == before
        if other:
            raw2 = open(other[0][1], "rb").read()
            r = analyze(raw + raw2)
            before = fails
            check("rate_change", r["frames"] == n0 and r["sample_rate"] == 44100 and any("fixed header differs" in x[1] for x in r["diagnostics"]),
                  "frames %d diag %s" % (r["frames"], r["diagnostics"][:2]))
            print("%s concat_other_rate frames=%d damaged=%d" % ("PASS" if fails == before else "FAIL", r["frames"], r["damaged_bytes"]))
            nok += fails == before
        # leading zeros: a bounded search
        r = analyze(b"\0" * 300 + raw)
        before = fails
        check("lead_zeros", r["first_frame"] == 300 and r["frames"] == n0, "first %s frames %s" % (r.get("first_frame"), r.get("frames")))
        print("%s leading_zeros first=%s" % ("PASS" if fails == before else "FAIL", r.get("first_frame")))
        nok += fails == before
    total = nok + (fails and 0)
    print("tool differences (not failures):")
    for x in diffs or ["none"]:
        print("  " + x)
    print("RESULT: %s (%d failed checks)" % ("FAIL" if fails else "PASS", fails))
    return 1 if fails else 0


def describe(f, r):
    return "%s size=%d container=%s ver=%s profile=%s rate=%s ch=%s cfg=%s vbr=%s crc=%s frames=%s samples=%s dur_exact=%s dur_est=%s br=%s first=%s range=%s tags=%s diag=%s" % (
        f, r["file_size"], r["container"], r.get("mpeg_version"), r.get("profile_name") or r.get("profile"), r.get("sample_rate"), r.get("channels"),
        r.get("channel_config"), r.get("vbr", r.get("header_fullness_vbr")), r.get("crc"), r.get("frames"), r.get("samples_exact"),
        r.get("duration_exact") and round(r["duration_exact"], 3), r.get("duration_estimate") and round(r["duration_estimate"], 3), r.get("bit_rate"),
        r.get("first_frame"), r.get("audio_range"), [(t["kind"], t["offset"], t["size"]) for t in r["tags_start"] + r["tags_end"]], r["diagnostics"])


def main(argv):
    args = [a for a in argv if not a.startswith("--")]
    if "--selftest" in argv:
        return selftest(args[0] if args else None)
    if not args:
        print(__doc__)
        return 2
    files = []
    for a in args:
        if os.path.isdir(a):
            for root, _, fs in os.walk(a):
                files += [os.path.join(root, f) for f in sorted(fs) if f.lower().endswith((".aac", ".adts", ".adif"))]
        else:
            files.append(a)
    for f in files:
        r = analyze(f)
        if "--json" in argv:
            r["file"] = f
            print(json.dumps(r))
        else:
            print(describe(os.path.basename(f), r))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
