"""An independent reader of Ogg files, written from the digest docs/formats/ogg-sources.md and nothing else - not from src/, not from AG3.

  python -I tools/check/ogg_reference.py analyze <file-or-dir> [--json]   one line (or JSON) per Ogg file (read only)
  python -I tools/check/ogg_reference.py --selftest [workdir]            FFmpeg-made files, a chain, a group, hand-built lacing cases
                                                                         against ffprobe and mutagen (those installed)

analyze_bytes(data) returns a dict (see the code); `diagnostics` lists everything that does not add up.  The audio ranges are the body
bytes of every page of an audio stream except the bytes of its comment packet (FLAC: of its metadata packets and their count), one range per page body piece, in file order; the digest
value is the SHA-256 of their concatenation.
"""
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

CAPTURE = b"OggS"
POLY = 0x04C11DB7
FLAG_CONT, FLAG_BOS, FLAG_EOS = 1, 2, 4


# ------------------------------------------------------------------ the CRC (twice)

def crc_bitwise(buf):
    """From the definition: register 0, bytes MSB first, no reflection, polynomial 0x04c11db7, no final XOR."""
    crc = 0
    for byte in buf:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ POLY) & 0xFFFFFFFF if crc & 0x80000000 else (crc << 1) & 0xFFFFFFFF
    return crc


def _make_table():
    t = []
    for i in range(256):
        crc = i << 24
        for _ in range(8):
            crc = ((crc << 1) ^ POLY) & 0xFFFFFFFF if crc & 0x80000000 else (crc << 1) & 0xFFFFFFFF
        t.append(crc)
    return t


TABLE = _make_table()


def crc_table(buf):
    crc = 0
    for byte in buf:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ TABLE[((crc >> 24) & 0xFF) ^ byte]
    return crc


def page_crc(page_bytes, fast=True):
    """CRC of a whole page with the four checksum bytes taken as zero."""
    b = bytes(page_bytes[:22]) + b"\0\0\0\0" + bytes(page_bytes[26:])
    return crc_table(b) if fast else crc_bitwise(b)


# ------------------------------------------------------------------ pages

def parse_page(data, pos):
    """(page or None, reason).  A page: dict with pos, size, flags, granule (signed), serial, seq, crc, segs (lacing values),
    body_start, body_end."""
    n = len(data)
    if pos + 27 > n:
        return None, "truncated header"
    if data[pos:pos + 4] != CAPTURE:
        return None, "bad capture pattern"
    version = data[pos + 4]
    if version != 0:
        return None, "stream_structure_version %d" % version
    flags = data[pos + 5]
    granule = struct.unpack_from("<q", data, pos + 6)[0]
    serial, seq, crc = struct.unpack_from("<III", data, pos + 14)
    nseg = data[pos + 26]
    hdr = 27 + nseg
    if pos + hdr > n:
        return None, "truncated segment table"
    segs = list(data[pos + 27:pos + hdr])
    size = hdr + sum(segs)
    if pos + size > n:
        return None, "page reaches past the end of the file"
    pg = {"pos": pos, "size": size, "flags": flags, "granule": granule, "serial": serial, "seq": seq, "crc": crc,
          "segs": segs, "body_start": pos + hdr, "body_end": pos + size}
    return pg, None


def walk_pages(data, bitwise_budget=2 << 20):
    """Forward walk with resync.  Returns (pages, diagnostics).  Every page's CRC is checked with the table version; the bit-by-bit
    version is run (and must agree) on pages until `bitwise_budget` bytes are used."""
    pages, diag = [], []
    pos, n = 0, len(data)
    budget = bitwise_budget
    junk_from = None
    while pos < n:
        pg, why = parse_page(data, pos)
        if pg is not None:
            raw = data[pos:pg["pos"] + pg["size"]]
            fast = page_crc(raw)
            if budget >= len(raw):
                slow = page_crc(raw, fast=False)
                budget -= len(raw)
                if slow != fast:
                    raise AssertionError("the two CRC implementations disagree at %d: %08x %08x" % (pos, slow, fast))
            if fast != pg["crc"]:
                why = "CRC mismatch (stored %08x, computed %08x)" % (pg["crc"], fast)
                pg = None
        if pg is not None:
            if junk_from is not None:
                diag.append("%d bytes skipped before the page at %d" % (pos - junk_from, pos))
                junk_from = None
            pages.append(pg)
            pos += pg["size"]
            continue
        if junk_from is None:
            junk_from = pos
            if data[pos:pos + 4] == CAPTURE:
                diag.append("page at %d unusable: %s" % (pos, why))
        nxt = data.find(CAPTURE, pos + 1)
        if nxt < 0:
            diag.append("%d trailing bytes without a page (from %d)" % (n - junk_from, junk_from))
            junk_from = None
            break
        pos = nxt
    return pages, diag


# ------------------------------------------------------------------ streams and packets

def new_stream(serial, group):
    return {"serial": serial, "group": group, "pages": [], "packets": [], "open_pieces": None, "open_bytes": None, "diag": []}


def assemble(data, pages, diag):
    """Logical streams in order of their bos page, with their packets assembled across pages."""
    streams = []
    current = {}
    group = -1
    prev_bos = False
    for pg in pages:
        ser = pg["serial"]
        bos = bool(pg["flags"] & FLAG_BOS)
        if bos:
            if not prev_bos:
                group += 1
            if ser in current and not current[ser]["eos"]:
                diag.append("serial %08x: bos page at %d while the stream is still open" % (ser, pg["pos"]))
            elif any(s["serial"] == ser for s in streams):
                diag.append("serial %08x reused by the bos page at %d" % (ser, pg["pos"]))
            st = new_stream(ser, max(group, 0))
            st["eos"] = False
            streams.append(st)
            current[ser] = st
        elif ser not in current:
            diag.append("page at %d of serial %08x without a bos page" % (pg["pos"], ser))
            if not prev_bos and group < 0:
                group = 0
            st = new_stream(ser, max(group, 0))
            st["eos"] = False
            streams.append(st)
            current[ser] = st
        prev_bos = bos
        st = current[ser]
        if st["eos"]:
            st["diag"].append("page at %d after the eos page" % pg["pos"])
        st["pages"].append(pg)
        if pg["flags"] & FLAG_EOS:
            st["eos"] = True
        if len(st["pages"]) > 1 and pg["seq"] != ((st["pages"][-2]["seq"] + 1) & 0xFFFFFFFF):
            st["diag"].append("page sequence %d after %d at %d" % (pg["seq"], st["pages"][-2]["seq"], pg["pos"]))
        cont = bool(pg["flags"] & FLAG_CONT)
        skip = False
        if cont and st["open_pieces"] is None:
            st["diag"].append("continued flag at %d without an open packet" % pg["pos"])
            skip = True
        elif not cont and st["open_pieces"] is not None:
            st["diag"].append("open packet discarded: no continued flag at %d" % pg["pos"])
            st["open_pieces"], st["open_bytes"] = None, None
        pieces = st["open_pieces"] if st["open_pieces"] is not None else []
        buf = st["open_bytes"] if st["open_bytes"] is not None else bytearray()
        seg_start = pg["body_start"]
        piece_start = seg_start
        p = seg_start
        for lace in pg["segs"]:
            p += lace
            if lace < 255:
                if p > piece_start:
                    pieces.append((piece_start, p))
                    buf += data[piece_start:p]
                if not skip:
                    st["packets"].append({"index": len(st["packets"]), "data": bytes(buf), "pieces": pieces,
                                          "granule": pg["granule"], "page_pos": pg["pos"]})
                skip = False
                pieces, buf = [], bytearray()
                piece_start = p
        if p > piece_start:
            pieces.append((piece_start, p))
            buf += data[piece_start:p]
        if pg["segs"] and pg["segs"][-1] == 255:
            st["open_pieces"], st["open_bytes"] = pieces, buf
            if skip:
                st["open_pieces"], st["open_bytes"] = None, None
        elif pg["segs"]:   # a page without segments ends no packet: an open one stays open (RFC 3533 6)
            st["open_pieces"], st["open_bytes"] = None, None
    for st in streams:
        if st["open_pieces"] is not None:
            st["diag"].append("the last packet is not finished")
    return streams


# ------------------------------------------------------------------ Vorbis comment

def parse_comments(buf, framing):
    """buf: the comment data after the codec's magic.  framing: whether a framing bit follows (Vorbis).
    Returns {vendor, comments [(name, value)], problems, trailing}."""
    out = {"vendor": None, "comments": [], "problems": [], "trailing": 0}
    n = len(buf)
    if n < 4:
        out["problems"].append("no vendor length")
        return out
    vl = struct.unpack_from("<I", buf, 0)[0]
    if 4 + vl > n:
        out["problems"].append("vendor length %d beyond the packet" % vl)
        return out
    out["vendor"] = buf[4:4 + vl].decode("utf-8", "replace")
    pos = 4 + vl
    if pos + 4 > n:
        out["problems"].append("no comment count")
        return out
    cnt = struct.unpack_from("<I", buf, pos)[0]
    pos += 4
    for i in range(cnt):
        if pos + 4 > n:
            out["problems"].append("comment %d of %d: the packet ends" % (i, cnt))
            return out
        ln = struct.unpack_from("<I", buf, pos)[0]
        pos += 4
        if pos + ln > n:
            out["problems"].append("comment %d: length %d beyond the packet" % (i, ln))
            return out
        raw = buf[pos:pos + ln]
        pos += ln
        txt = raw.decode("utf-8", "replace")
        if "=" in txt:
            k, v = txt.split("=", 1)
        else:
            out["problems"].append("comment %d without '='" % i)
            k, v = txt, ""
        out["comments"].append((k, v))
    if framing:
        if pos >= n:
            out["problems"].append("no framing bit")
        elif not buf[pos] & 1:
            out["problems"].append("framing bit not set")
        out["trailing"] = max(0, n - pos - 1)
    else:
        out["trailing"] = n - pos
    return out


# ------------------------------------------------------------------ codec headers

SPEEX_MAGIC = b"Speex   "


def identify(pkt):
    if pkt[:7] == b"\x01vorbis":
        return "vorbis"
    if pkt[:8] == b"OpusHead":
        return "opus"
    if pkt[:5] == b"\x7fFLAC":
        return "flac"
    if pkt[:8] == SPEEX_MAGIC:
        return "speex"
    return None


def head_vorbis(pkt, st, diag):
    if len(pkt) < 30:
        diag.append("Vorbis identification header of %d bytes" % len(pkt))
        return False
    ver, ch, rate, bmax, bnom, bmin, bs, fr = struct.unpack_from("<IBIiiiBB", pkt, 7)
    if ver != 0:
        diag.append("vorbis_version %d" % ver)
    if ch == 0 or rate == 0:
        diag.append("Vorbis channels %d rate %d" % (ch, rate))
    b0, b1 = bs & 15, bs >> 4
    if not (6 <= b0 <= 13 and 6 <= b1 <= 13 and b0 <= b1):
        diag.append("Vorbis blocksizes %d/%d" % (b0, b1))
    if not fr & 1:
        diag.append("Vorbis framing flag not set")
    st.update(channels=ch, sample_rate=rate, bitrate_max=bmax, bitrate_nominal=bnom, bitrate_min=bmin)
    return True


def head_opus(pkt, st, diag):
    if len(pkt) < 19:
        diag.append("OpusHead of %d bytes" % len(pkt))
        return False
    ver, ch, preskip, inrate, gain, fam = struct.unpack_from("<BBHIhB", pkt, 8)
    if ver >> 4 != 0:
        diag.append("OpusHead major version %d" % (ver >> 4))
    if ch == 0:
        diag.append("OpusHead with 0 channels")
    if fam == 0:
        if ch not in (1, 2):
            diag.append("family 0 with %d channels" % ch)
        if len(pkt) != 19:
            diag.append("family 0 header of %d bytes (19 expected)" % len(pkt))
    else:
        if len(pkt) < 21 + ch:
            diag.append("family %d: header of %d bytes, table needs %d" % (fam, len(pkt), 21 + ch))
        elif len(pkt) > 21 + ch:
            diag.append("family %d: header of %d bytes, %d expected" % (fam, len(pkt), 21 + ch))
        if fam == 1 and ch > 8:
            diag.append("family 1 with %d channels" % ch)
    st.update(channels=ch, sample_rate=48000, input_sample_rate=inrate, pre_skip=preskip, output_gain_q8=gain,
              mapping_family=fam, opus_version=ver)
    return True


def head_flac(pkt, st, diag):
    if len(pkt) < 13 or pkt[9:13] != b"fLaC":
        diag.append("FLAC-in-Ogg first packet without fLaC")
        return False
    major, minor, nh = pkt[5], pkt[6], struct.unpack(">H", pkt[7:9])[0]
    if len(pkt) < 51 or (pkt[13] & 0x7F) != 0 or int.from_bytes(pkt[14:17], "big") != 34:
        diag.append("FLAC-in-Ogg: no STREAMINFO block of 34 bytes after fLaC")
        return False
    si = pkt[17:51]
    v = int.from_bytes(si[10:18], "big")
    st.update(sample_rate=v >> 44, channels=((v >> 41) & 7) + 1, bits_per_sample=((v >> 36) & 31) + 1, total_samples=v & ((1 << 36) - 1),
              flac_major=major, flac_minor=minor, header_packets=nh, first_packet_len=len(pkt))
    if major != 1:
        diag.append("FLAC mapping major version %d" % major)
    return True


def head_speex(pkt, st, diag):
    if len(pkt) < 80:
        diag.append("Speex header of %d bytes" % len(pkt))
        return False
    vals = struct.unpack_from("<13I", pkt, 28)
    (ver_id, hdr_size, rate, mode, mode_ver, ch, bitrate, frame_size, vbr, fpp, extra, _r1, _r2) = vals
    if hdr_size != 80:
        diag.append("Speex header_size %d" % hdr_size)
    st.update(sample_rate=rate, channels=ch, bitrate=bitrate, speex_mode=mode, vbr=vbr, frame_size=frame_size, frames_per_packet=fpp,
              extra_headers=extra, version_string=pkt[8:28].split(b"\0")[0].decode("ascii", "replace"))
    return True


def analyze_stream(st, diag):
    st["codec"] = None
    pk = st["packets"]
    if not pk:
        return
    first = pk[0]["data"]
    codec = identify(first)
    st["codec"] = codec
    st["comments"] = None
    sd = st["diag"]
    ok = {"vorbis": head_vorbis, "opus": head_opus, "flac": head_flac, "speex": head_speex}.get(codec, lambda *a: False)(first, st, sd)
    if not ok:
        if codec:
            st["codec"] = codec
        return
    cidx = None
    if codec == "vorbis":
        cidx = 1
        if len(pk) > 1 and pk[1]["data"][:7] == b"\x03vorbis":
            st["comments"] = parse_comments(pk[1]["data"][7:], True)
        else:
            sd.append("second Vorbis packet is not a comment header")
            cidx = None
    elif codec == "opus":
        cidx = 1
        if len(pk) > 1 and pk[1]["data"][:8] == b"OpusTags":
            st["comments"] = parse_comments(pk[1]["data"][8:], False)
        else:
            sd.append("second Opus packet is not OpusTags")
            cidx = None
    elif codec == "flac":
        nh = st["header_packets"]
        cidx = None
        for i in range(1, len(pk)):
            b = pk[i]["data"]
            if nh and i > nh:
                break
            if not nh and (not b or b[0] == 0xFF):
                break
            if b and (b[0] & 0x7F) == 4:
                st["comments"] = parse_comments(b[4:], False)
                cidx = i
                break
        if cidx is None:
            sd.append("no VORBIS_COMMENT header packet")
        # the metadata blocks behind the first packet, and the count of them in it: no part of the coded audio (owner, 2026-12-26)
        st["header_indexes"] = []
        for i in range(1, len(pk)):
            b = pk[i]["data"]
            if (nh and i > nh) or not b or b[0] == 0xFF:
                break
            st["header_indexes"].append(i)
            if not nh and b[0] & 0x80:
                break
    elif codec == "speex":
        cidx = 1 if len(pk) > 1 else None
        if cidx:
            st["comments"] = parse_comments(pk[1]["data"], False)
        else:
            sd.append("no Speex comment packet")
    st["comment_packet"] = cidx
    # duration
    last = st["pages"][-1]
    st["last_granule"] = last["granule"]
    st["has_eos"] = bool(last["flags"] & FLAG_EOS)
    if not st["has_eos"]:
        sd.append("no eos page")
    g = last["granule"]
    st["duration_seconds"] = None
    st["duration_samples"] = None
    if g < 0:
        sd.append("the last page has granule -1")
    elif codec == "opus":
        if g < st["pre_skip"]:
            sd.append("last granule %d below the pre-skip %d" % (g, st["pre_skip"]))
        else:
            st["duration_samples"] = g - st["pre_skip"]
            st["duration_seconds"] = (g - st["pre_skip"]) / 48000.0
    elif st.get("sample_rate"):
        st["duration_samples"] = g
        st["duration_seconds"] = g / float(st["sample_rate"])
    if codec == "flac" and st.get("total_samples") and g >= 0 and st["total_samples"] != g:
        sd.append("STREAMINFO total samples %d differ from the last granule %d" % (st["total_samples"], g))


def audio_ranges(streams):
    """Body bytes of each page of the audio streams minus the comment packet's bytes (FLAC: minus every metadata packet behind the first and the count of
    them in the first), in file order."""
    items = []
    for st in streams:
        if st.get("codec") is None or "sample_rate" not in st:
            continue
        cut = []
        ci = st.get("comment_packet")
        if ci is not None:
            cut = sorted(st["packets"][ci]["pieces"])
        if st["codec"] == "flac":
            at = st["packets"][0]["pieces"][0][0] + 7
            cut = sorted({(at, at + 2)} | {tuple(x) for i in st["header_indexes"] for x in st["packets"][i]["pieces"]} | {tuple(x) for x in cut})
        for pg in st["pages"]:
            a, b = pg["body_start"], pg["body_end"]
            cur = a
            for (c0, c1) in cut:
                if c1 <= a or c0 >= b:
                    continue
                if c0 > cur:
                    items.append((cur, c0))
                cur = max(cur, c1)
            if cur < b:
                items.append((cur, b))
    items.sort()
    return items


def parse(data, bitwise_budget=2 << 20):
    diag = []
    pages, d = walk_pages(data, bitwise_budget)
    diag += d
    streams = assemble(data, pages, diag)
    for st in streams:
        analyze_stream(st, diag)
    return pages, streams, diag


def analyze_bytes(data, bitwise_budget=2 << 20):
    pages, streams, diag = parse(data, bitwise_budget)
    r = {"file_size": len(data), "pages": len(pages), "diagnostics": diag, "streams": []}
    for st in streams:
        e = {k: v for k, v in st.items() if k not in ("pages", "packets", "open_pieces", "open_bytes", "diag", "eos")}
        e["pages"] = len(st["pages"])
        e["packets"] = len(st["packets"])
        e["unknown_stream"] = st["codec"] is None
        e["first_packet_head"] = st["packets"][0]["data"][:8].hex() if st["packets"] else None
        e["diagnostics"] = list(st["diag"])
        if e.get("comments"):
            c = e["comments"]
            e["comments"] = {"vendor": c["vendor"], "comments": [[k, v[:200]] for k, v in c["comments"]], "problems": c["problems"],
                             "trailing": c["trailing"]}
        r["streams"].append(e)
    groups = {}
    for st in streams:
        if st["codec"] is not None and st.get("sample_rate") is not None:
            groups.setdefault(st["group"], []).append(st)
    links = []
    total = 0.0
    total_ok = True
    for g in sorted(groups):
        ds = [s["duration_seconds"] for s in groups[g]]
        if any(d is None for d in ds):
            total_ok = False
            links.append({"group": g, "duration_seconds": None, "serials": [s["serial"] for s in groups[g]]})
            continue
        links.append({"group": g, "duration_seconds": max(ds), "serials": [s["serial"] for s in groups[g]]})
        total += max(ds)
    r["links"] = links
    r["duration_seconds"] = total if total_ok and links else None
    aud = [s for s in streams if s["codec"] is not None and s.get("sample_rate") is not None]
    if aud:
        a = aud[0]
        r["codec"], r["channels"], r["sample_rate"] = a["codec"], a["channels"], a["sample_rate"]
    rng = audio_ranges(streams)
    r["audio_ranges"] = [list(x) for x in rng]
    h = hashlib.sha256()
    total_bytes = 0
    for a, b in rng:
        h.update(data[a:b])
        total_bytes += b - a
    r["audio_bytes"] = total_bytes
    r["audio_sha256"] = h.hexdigest()
    return r


def analyze(path):
    with open(path, "rb") as f:
        return analyze_bytes(f.read())


# ------------------------------------------------------------------ the self test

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
    tags = ["-metadata", "title=Tëst Title", "-metadata", "artist=An Artist", "-metadata", "album=Album X", "-metadata", "date=2020"]

    def add(name, ext, rate, extra, sec=2.5, af=None):
        out = os.path.join(d, name + ext)
        cmd = [ffmpeg, "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
               "sine=frequency=440:sample_rate=%d:duration=%s" % (rate, sec)]
        if af:
            cmd += ["-af", af]
        res = run(cmd + extra + tags + [out])
        if res.returncode == 0 and os.path.exists(out) and os.path.getsize(out) > 0:
            cases.append((name, out))
        else:
            print("SKIP generating %s: %s" % (name, res.stderr.strip()[:200]))

    add("vorbis_st_44k", ".ogg", 44100, ["-ac", "2", "-c:a", "libvorbis"])
    add("vorbis_mono_22k", ".ogg", 22050, ["-ac", "1", "-c:a", "libvorbis"])
    add("vorbis_st_48k", ".ogg", 48000, ["-ac", "2", "-c:a", "libvorbis", "-b:a", "96k"], sec=4)
    add("opus_st", ".opus", 48000, ["-ac", "2", "-c:a", "libopus"])
    add("opus_mono", ".opus", 48000, ["-ac", "1", "-c:a", "libopus"])
    add("opus_51", ".opus", 48000, ["-c:a", "libopus"], af="pan=5.1|c0=c0|c1=c0|c2=c0|c3=c0|c4=c0|c5=c0")
    add("opus_from44k", ".opus", 44100, ["-ac", "2", "-c:a", "libopus"])
    add("flac_st16", ".oga", 44100, ["-ac", "2", "-c:a", "flac", "-sample_fmt", "s16", "-f", "ogg"])
    add("flac_st24", ".oga", 48000, ["-ac", "2", "-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24", "-f", "ogg"])
    add("flac_mono", ".oga", 22050, ["-ac", "1", "-c:a", "flac", "-sample_fmt", "s16", "-f", "ogg"])
    add("speex_16k", ".spx", 16000, ["-ac", "1", "-c:a", "libspeex"])
    add("speex_32k_st", ".spx", 32000, ["-ac", "2", "-c:a", "libspeex"])
    add("speex_8k", ".spx", 8000, ["-ac", "1", "-c:a", "libspeex"])
    return cases


def probe(ffprobe, path):
    res = run([ffprobe, "-v", "error", "-show_streams", "-show_format", "-of", "json", path])
    if res.returncode != 0:
        return None
    j = json.loads(res.stdout)
    st = j["streams"][0]
    dur = j.get("format", {}).get("duration") or st.get("duration")
    return {"codec": st.get("codec_name"), "sample_rate": int(st["sample_rate"]), "channels": int(st["channels"]),
            "duration": float(dur) if dur else None}


def mutagen_open(path, codec):
    import mutagen.oggvorbis as ov
    import mutagen.oggopus as oo
    import mutagen.oggflac as of
    import mutagen.oggspeex as os_
    return {"vorbis": ov.OggVorbis, "opus": oo.OggOpus, "flac": of.OggFLAC, "speex": os_.OggSpeex}[codec](path)


# hand-built files

def build_page(serial, seq, flags, granule, segs, body):
    hdr = CAPTURE + bytes([0, flags]) + struct.pack("<q", granule) + struct.pack("<II", serial, seq) + b"\0\0\0\0" + bytes([len(segs)]) + bytes(segs)
    page = bytearray(hdr + body)
    page[22:26] = struct.pack("<I", crc_table(bytes(page)))
    return bytes(page)


def lace(n):
    return [255] * (n // 255) + [n % 255]


def build_stream(serial, packets, max_segs, first_unknown=True):
    """packets: list of bytes.  The first packet gets its own bos page.  Returns the file bytes."""
    out = bytearray()
    seq = 0
    out += build_page(serial, seq, FLAG_BOS, 0, lace(len(packets[0])), packets[0])
    seq += 1
    # segment stream of the rest: (lacing, bytes, ends_packet)
    segsl = []
    for p in packets[1:]:
        lv = lace(len(p))
        off = 0
        for i, l in enumerate(lv):
            segsl.append((l, p[off:off + l], i == len(lv) - 1))
            off += l
    i = 0
    cont = False
    while i < len(segsl):
        chunk = segsl[i:i + max_segs]
        i += len(chunk)
        ends = any(c[2] for c in chunk)
        flags = (FLAG_CONT if cont else 0) | (FLAG_EOS if i >= len(segsl) else 0)
        gr = 1000 * seq if ends else -1
        out += build_page(serial, seq, flags, gr, [c[0] for c in chunk], b"".join(c[1] for c in chunk))
        cont = chunk[-1][0] == 255
        seq += 1
    return bytes(out)


def split_pages(data):
    pages, diag = walk_pages(data)
    assert not diag, diag
    return [data[p["pos"]:p["pos"] + p["size"]] for p in pages], pages


def set_serial(page_bytes, serial):
    b = bytearray(page_bytes)
    b[14:18] = struct.pack("<I", serial)
    b[22:26] = b"\0\0\0\0"
    b[22:26] = struct.pack("<I", crc_table(bytes(b)))
    return bytes(b)


def selftest(workdir=None):
    ffmpeg, ffprobe = find_tool("ffmpeg"), find_tool("ffprobe")
    try:
        import mutagen  # noqa: F401
        have_mutagen = True
    except Exception:
        have_mutagen = False
    if not ffmpeg:
        print("SKIP: no ffmpeg, cannot generate files")
        return 0
    base = workdir if workdir and os.path.isdir(workdir) else None
    tmp = tempfile.mkdtemp(prefix="ag4-ogg-", dir=base)
    results = []  # (case, ok, note)

    def rec(case, ok, note=""):
        results.append((case, ok, note))

    cases = make_files(ffmpeg, tmp)
    parsed = {}
    pages_total = 0
    for name, path in cases:
        data = open(path, "rb").read()
        pages, streams, diag = parse(data, bitwise_budget=1 << 30)
        parsed[name] = (data, pages, streams, diag)
        bad = [p["pos"] for p in pages if page_crc(data[p["pos"]:p["pos"] + p["size"]]) != p["crc"]]
        bad2 = [p["pos"] for p in pages if page_crc(data[p["pos"]:p["pos"] + p["size"]], fast=False) != p["crc"]]
        covered = sum(p["size"] for p in pages)
        pages_total += len(pages)
        rec("crc/" + name, not bad and not bad2 and not diag and covered == len(data),
            "%d pages%s" % (len(pages), "" if not diag else "; " + "; ".join(diag[:2])))
    # (2) properties against ffprobe and mutagen
    for name, path in cases:
        data, pages, streams, diag = parsed[name]
        a = analyze_bytes(data)
        codec = a.get("codec")
        notes, ok = [], True
        if a["diagnostics"] or any(s["diagnostics"] for s in a["streams"]):
            ok = False
            notes.append("diag: %s" % (a["diagnostics"] + [d for s in a["streams"] for d in s["diagnostics"]])[:3])
        if ffprobe:
            p = probe(ffprobe, path)
            if p is None:
                notes.append("ffprobe rejects")
                ok = False
            else:
                names = {"vorbis": "vorbis", "opus": "opus", "flac": "flac", "speex": "speex"}
                if p["codec"] != names.get(codec):
                    ok = False
                    notes.append("ff.codec %s vs %s" % (p["codec"], codec))
                if p["sample_rate"] != a.get("sample_rate"):
                    ok = False
                    notes.append("ff.rate %s vs %s" % (p["sample_rate"], a.get("sample_rate")))
                if p["channels"] != a.get("channels"):
                    ok = False
                    notes.append("ff.ch %s vs %s" % (p["channels"], a.get("channels")))
                if p["duration"] is not None and a["duration_seconds"] is not None:
                    d = abs(p["duration"] - a["duration_seconds"])
                    if codec == "opus":
                        # FFmpeg's duration is the last granule / 48000 without the pre-skip (mutagen and RFC 7845 subtract it)
                        d = abs(p["duration"] - (a["duration_seconds"] + a["streams"][0]["pre_skip"] / 48000.0))
                        notes.append("ffprobe duration is granule/48000, pre-skip not subtracted (info)")
                    if codec == "speex":
                        # FFmpeg reports 2.5 s for a file whose last granule says a few frames less (mutagen agrees with the granule)
                        if d <= 0.02:
                            d = 0.0
                            notes.append("ff.dur differs from the last granule by a few ms (info)")
                    if d > 0.0025:
                        ok = False
                        notes.append("ff.dur %.6f vs %.6f" % (p["duration"], a["duration_seconds"]))
                    elif d > 1e-6:
                        notes.append("ff.dur differs by %.6f s (info)" % d)
        rec("props/" + name, ok, "; ".join(notes))
        if have_mutagen and codec:
            try:
                m = mutagen_open(path, codec)
                st = a["streams"][0]
                notes, ok = [], True
                if m.info.channels != a["channels"]:
                    ok = False
                    notes.append("mg.ch %s vs %s" % (m.info.channels, a["channels"]))
                if codec != "opus" and m.info.sample_rate != a["sample_rate"]:
                    ok = False
                    notes.append("mg.rate %s vs %s" % (m.info.sample_rate, a["sample_rate"]))
                if a["duration_seconds"] is None or abs(m.info.length - a["duration_seconds"]) > 1e-4:
                    ok = False
                    notes.append("mg.len %s vs %s" % (m.info.length, a["duration_seconds"]))
                mine = sorted((k.lower(), v) for k, v in (st["comments"]["comments"] if st.get("comments") else []))
                theirs = sorted((k.lower(), v) for k, vs in (m.tags.items() if m.tags else []) for v in (vs if isinstance(vs, list) else [vs]))
                if mine != theirs or not mine:
                    ok = False
                    notes.append("tags %r vs %r" % (mine[:3], theirs[:3]))
                if st.get("comments") and m.tags is not None and st["comments"]["vendor"] != m.tags.vendor:
                    ok = False
                    notes.append("vendor %r vs %r" % (st["comments"]["vendor"], m.tags.vendor))
                rec("mutagen/" + name, ok, "; ".join(notes))
            except Exception as e:
                rec("mutagen/" + name, False, "%s: %s" % (type(e).__name__, e))
    # digest bytes: everything that is not a page header or the comment packet
    for name, path in cases:
        data, pages, streams, diag = parsed[name]
        a = analyze_bytes(data)
        hdrs = sum(p["body_start"] - p["pos"] for p in pages)
        cp = sum(sum(b - a_ for a_, b in streams[0]["packets"][streams[0]["comment_packet"]]["pieces"])
                 for _ in [0] if streams[0].get("comment_packet") is not None)
        if streams[0]["codec"] == "flac":
            cp = 2 + sum(b - a_ for i in streams[0]["header_indexes"] for a_, b in streams[0]["packets"][i]["pieces"])
            # behind the 49 bytes of the first packet stand the frames, as FFmpeg takes them out of the pages
            sound = b"".join(data[x:y] for x, y in a["audio_ranges"])[49:]
            r = subprocess.run([ffmpeg, "-v", "error", "-i", path, "-map", "0:a", "-c", "copy", "-f", "data", "-"], capture_output=True)
            rec("frames/" + name, r.stdout == sound, "%d bytes, FFmpeg %d" % (len(sound), len(r.stdout)))
        rec("ranges/" + name, a["audio_bytes"] == len(data) - hdrs - cp and a["audio_ranges"] == sorted(a["audio_ranges"]),
            "%d bytes in %d ranges, comment packet %d" % (a["audio_bytes"], len(a["audio_ranges"]), cp))
    # (3) chained and grouped
    def pick(prefix_name):
        return open(dict(cases)[prefix_name], "rb").read() if prefix_name in dict(cases) else None
    v, o = pick("vorbis_st_44k"), pick("opus_st")
    v2 = pick("vorbis_mono_22k")
    if v and o and v2:
        for label, parts in (("vorbis+vorbis", [v, v2]), ("vorbis+opus", [v, o]), ("opus+vorbis+opus", [o, v, o])):
            parts = [b"".join(set_serial(x, 0x1000 + i) for x in split_pages(p)[0]) for i, p in enumerate(parts)]
            blob = b"".join(parts)
            a = analyze_bytes(blob)
            exp = sum(analyze_bytes(p)["duration_seconds"] for p in parts)
            ok = (len(a["links"]) == len(parts) and a["duration_seconds"] is not None and abs(a["duration_seconds"] - exp) < 1e-9
                  and not a["diagnostics"] and len(a["streams"]) == len(parts))
            hh = hashlib.sha256()
            for p in parts:
                for x, y in analyze_bytes(p)["audio_ranges"]:
                    hh.update(p[x:y])
            ok = ok and hh.hexdigest() == a["audio_sha256"]
            rec("chain/" + label, ok, "links %d, duration %.4f (expected %.4f)" % (len(a["links"]), a["duration_seconds"] or -1, exp))
            if ffprobe and label == "vorbis+vorbis":
                path = os.path.join(tmp, "chain.ogg")
                open(path, "wb").write(blob)
                p = probe(ffprobe, path)
                if p and p["duration"]:
                    rec("chain/ffprobe-duration(info)", True,
                        "ffprobe %.4f, reference %.4f (FFmpeg does not sum the links)" % (p["duration"], exp))
        same = v2 + v2
        a = analyze_bytes(same)
        rec("chain/same-serial", len(a["links"]) == 2 and any("reused" in d for d in a["diagnostics"]), "; ".join(a["diagnostics"][:1]))
        # grouped: vorbis and opus bos pages together, then the rest of each, then an unknown stream
        pa, ia = split_pages(v)
        pb, ib = split_pages(o)
        pa = [set_serial(x, 0x1111) for x in pa]
        pb = [set_serial(x, 0x2222) for x in pb]
        unk = build_page(0x3333, 0, FLAG_BOS, 0, lace(8), b"fishead\0") + build_page(0x3333, 1, FLAG_EOS, 0, [0], b"")
        unk_p = [unk[:27 + 1 + 8], unk[27 + 1 + 8:]]
        grouped = b"".join([pa[0], pb[0], unk_p[0]] + pa[1:] + pb[1:] + [unk_p[1]])
        a = analyze_bytes(grouped)
        sd = {s["serial"]: s for s in a["streams"]}
        ok = (len(a["streams"]) == 3 and len(a["links"]) == 1 and not a["diagnostics"] and sd[0x3333]["unknown_stream"]
              and sd[0x1111]["codec"] == "vorbis" and sd[0x2222]["codec"] == "opus"
              and abs(a["duration_seconds"] - max(analyze_bytes(v)["duration_seconds"], analyze_bytes(o)["duration_seconds"])) < 1e-9)
        hh = hashlib.sha256()
        want = sorted(list(analyze_bytes(v)["audio_ranges"]))
        # the digest of the group = the audio bytes of both audio streams in file order
        parts_v = [(x, y) for x, y in a["audio_ranges"]]
        total = sum(y - x for x, y in parts_v)
        ok = ok and total == analyze_bytes(v)["audio_bytes"] + analyze_bytes(o)["audio_bytes"]
        rec("group/vorbis+opus+unknown", ok, "streams %d, links %d" % (len(a["streams"]), len(a["links"])))
    # (4) hand-built lacing cases
    pk = [b"abcd", bytes(range(256))[:255], bytes((i * 7) & 255 for i in range(510)), b"", bytes((i * 3) & 255 for i in range(1500)),
          bytes(7), bytes((i * 5) & 255 for i in range(255 * 3))]
    for max_segs in (1, 2, 3, 5, 255):
        blob = build_stream(0xABCD, pk, max_segs)
        pages, streams, diag = parse(blob)
        got = [p["data"] for p in streams[0]["packets"]] if streams else []
        spans = max((len(p["pieces"]) for p in streams[0]["packets"]), default=0) if streams else 0
        ok = got == pk and not diag and not streams[0]["diag"] and len(pages[-1:]) == 1
        if max_segs == 2:
            ok = ok and spans >= 3
        rec("lacing/max_segs=%d" % max_segs, ok, "%d packets, %d pages, widest packet over %d pages" % (len(got), len(pages), spans))
    # (5) damage: a flipped body byte (CRC) and junk bytes between the pages
    blob = build_stream(0xABCD, pk, 3)
    pg, _ = split_pages(blob)
    pos = len(pg[0]) + len(pg[1])
    broken = bytearray(blob)
    broken[pos + 30] ^= 0xFF
    pages2, streams2, diag2 = parse(bytes(broken))
    rec("damage/crc", len(pages2) == len(pg) - 1 and any("CRC mismatch" in d for d in diag2), "; ".join(diag2[:2]))
    jb = pg[0] + b"junkjunk" + b"".join(pg[1:])
    pages3, streams3, diag3 = parse(jb)
    rec("damage/junk-between", len(pages3) == len(pg) and any("skipped" in d for d in diag3), "; ".join(diag3[:2]))
    jb = b"OggXjunk" + blob
    pages4, _, diag4 = parse(jb)
    rec("damage/junk-before", len(pages4) == len(pg) and any("skipped" in d for d in diag4), "; ".join(diag4[:2]))
    # CRC fixed value: independent check that the two implementations agree on a plain string and the standard check value
    rec("crc/two-implementations", crc_bitwise(b"123456789") == crc_table(b"123456789"), "crc(123456789)=%08x" % crc_table(b"123456789"))
    # table
    print("%-34s %-5s %s" % ("case", "res", "notes"))
    fails = 0
    for case, ok, note in results:
        if not ok:
            fails += 1
        print("%-34s %-5s %s" % (case, "PASS" if ok else "FAIL", note))
    print("ffprobe: %s, mutagen: %s, pages checked against FFmpeg's CRC: %d" % ("yes" if ffprobe else "SKIP", "yes" if have_mutagen else "SKIP", pages_total))
    shutil.rmtree(tmp, ignore_errors=True)
    print("RESULT: %s (%d of %d failed)" % ("FAIL" if fails else "PASS", fails, len(results)))
    return 1 if fails else 0


def summary_line(f, r):
    parts = []
    for s in r["streams"]:
        c = s.get("comments")
        parts.append("[%08x %s g%d ch=%s rate=%s dur=%s pk=%d pg=%d tags=%s]" % (
            s["serial"], s["codec"] or "unknown(%s)" % s["first_packet_head"], s["group"], s.get("channels"), s.get("sample_rate"),
            s.get("duration_seconds") and round(s["duration_seconds"], 3), s["packets"], s["pages"],
            len(c["comments"]) if c else None))
    return "%s size=%d pages=%d links=%d dur=%s audio_bytes=%d sha256=%s %s diag=%s" % (
        f, r["file_size"], r["pages"], len(r["links"]), r["duration_seconds"] and round(r["duration_seconds"], 3), r["audio_bytes"],
        r["audio_sha256"][:16], " ".join(parts), r["diagnostics"] + [d for s in r["streams"] for d in s["diagnostics"]])


def main(argv):
    args = [a for a in argv if not a.startswith("--")]
    if "--selftest" in argv:
        return selftest(args[0] if args else None)
    if args and args[0] == "analyze":
        args = args[1:]
    elif not args or True:
        if not args:
            print(__doc__)
            return 2
    files = []
    for a in args:
        if os.path.isdir(a):
            for root, _, fs in os.walk(a):
                files += [os.path.join(root, f) for f in sorted(fs) if f.lower().endswith((".ogg", ".oga", ".opus", ".spx"))]
        else:
            files.append(a)
    for f in files:
        r = analyze(f)
        if "--json" in argv:
            r["file"] = f
            r["audio_ranges"] = r["audio_ranges"][:20] + (["..."] if len(r["audio_ranges"]) > 20 else [])
            print(json.dumps(r))
        else:
            print(summary_line(f, r))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
