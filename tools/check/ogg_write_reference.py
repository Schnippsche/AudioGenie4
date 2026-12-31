"""The writing of the comment of an Ogg stream (step 9), written from docs/formats/ogg-sources.md and the rules G1 to G8 of
docs/formats/ogg-write.md, over the reader of ogg_reference.py - nothing from src/.

  py -3.11 -I tools/check/ogg_write_reference.py --vectors               writes tests/data/ogg_write/vectors.txt
  python3 -I tools/check/ogg_write_reference.py --selftest [workdir]     FFmpeg-made files against FFmpeg (the decoded samples) and mutagen (run it
                                                                         in Linux: it writes many files)

plan_ogg(data, payload, ...) returns (mode, new file).  The checksum of every page that is written is computed over the whole page.
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ogg_reference as ref  # noqa: E402

MASK = 0xFFFFFFFF
MAX_PADDING = 16 << 20


class Refused(Exception):
    """status: the name of the AG4 status; the text: why."""

    def __init__(self, status, why):
        super().__init__(status + ": " + why)
        self.status = status


def payload_of(fields, vendor=b"reference"):
    out = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(fields))
    for f in fields:
        out += struct.pack("<I", len(f)) + f
    return out


def split_comment(codec, packet):
    """(magic, payload, framing, what stands behind) of a comment packet; behind is None when the fields are not whole."""
    head = {"vorbis": 7, "opus": 8, "speex": 0, "flac": 4}[codec]
    p = head
    try:
        p += 4 + struct.unpack_from("<I", packet, p)[0]
        count = struct.unpack_from("<I", packet, p)[0]
        p += 4
        for _ in range(count):
            p += 4 + struct.unpack_from("<I", packet, p)[0]
            if p > len(packet):
                raise struct.error
    except struct.error:
        return packet[:head], b"", b"", None
    end = p
    if codec == "vorbis":
        p = min(p + 1, len(packet))
    return packet[:head], packet[head:end], packet[end:p], packet[p:]


def kept_behind(codec, behind):
    """G7: what a new comment keeps of the bytes behind the old one."""
    if not behind or codec == "flac":
        return b""
    if codec == "opus":
        return behind if behind[0] & 1 else b""     # RFC 7845 5.2
    return behind if any(behind) else b""           # Vorbis, Speex: no rule; zeros are what programs write as room


def target_stream(streams):
    """The stream whose comment AG4 shows: the first audio stream of the first link."""
    for st in streams:
        if st["group"] == 0 and st["codec"] is not None and "sample_rate" in st:
            return st
    raise Refused("AG4_UNSUPPORTED_FORMAT", "no audio stream")


def block(kind, payload):
    """A FLAC metadata block (RFC 9639 8.1), as it stands in a packet of its own."""
    if len(payload) > 0xFFFFFF:
        raise Refused("AG4_LIMIT_EXCEEDED", "a block of more than 24 bits")
    return bytes([kind]) + struct.pack(">I", len(payload))[1:] + payload


def frame(codec, old, payload):
    if codec == "vorbis":
        return b"\3vorbis" + payload + b"\1"
    if codec == "opus":
        return b"OpusTags" + payload
    if codec == "flac":
        return old[:1] + block(0, payload)[1:]
    return payload


def page_bytes(serial, seq, flags, granule, segs, body):
    return ref.build_page(serial, seq & MASK, flags, granule, segs, body)


def plan_ogg(data, payload, padding=0, max_padding=MAX_PADDING, rebuild=False):
    """The file with another comment.  payload: the vendor and the fields, as they stand in the packet."""
    pages, streams, _ = ref.parse(data, 0)
    st = target_stream(streams)
    index = st["comment_packet"]
    if index is None:
        raise Refused("AG4_UNSUPPORTED", "the comment packet is not there or not whole")
    old = st["packets"][index]
    codec = st["codec"]
    first, last = pages_of_packets(st, [old])
    window = st["pages"][first:last + 1]
    if codec == "speex" and first and window[0]["seq"] != (st["pages"][first - 1]["seq"] + 1) & MASK:
        raise Refused("AG4_UNSUPPORTED", "a page is missing in front of the comment, which has no magic: the packet may be sound")
    behind = split_comment(codec, old["data"])[3]
    kept = kept_behind(codec, behind)
    new = frame(codec, old["data"], payload) + kept
    room = len(old["data"]) - len(new)
    may_pad = codec != "flac" and not kept
    if not rebuild and (room == 0 or (may_pad and 0 < room <= max_padding)):
        return "in-place", in_place(data, window, old["pieces"], new + bytes(room))
    if may_pad:
        new += bytes(min(padding, max_padding))
    return "rebuild", relay(data, pages, st, [old], [new])


def pages_of_packets(st, packets):
    if any(not p["pieces"] for p in packets) or not packets:
        raise Refused("AG4_UNSUPPORTED", "the packet is empty")
    first = next(i for i, p in enumerate(st["pages"]) if p["body_start"] <= packets[0]["pieces"][0][0] < p["body_end"])
    last = next(i for i, p in enumerate(st["pages"]) if p["pos"] == packets[-1]["page_pos"])
    window = st["pages"][first:last + 1]
    for a, b in zip(window, window[1:]):
        if b["seq"] != (a["seq"] + 1) & MASK:
            raise Refused("AG4_UNSUPPORTED", "a page of the packets is missing")
    return first, last


def relay(data, pages, st, olds, news):
    """The file with the packets `news` where the packets `olds` stood, which follow one another."""
    first, last = pages_of_packets(st, olds)
    window = st["pages"][first:last + 1]
    begin, end = olds[0]["pieces"][0][0], olds[-1]["pieces"][-1][1]
    # the lacing in front of the comment on its first page, and behind it on its last one
    front_segs, front = [], b""
    p = window[0]["body_start"]
    for l in window[0]["segs"]:
        if p == begin and l:      # a zero in front of it is a packet without bytes
            break
        front_segs.append(l)
        front += data[p:p + l]
        p += l
    at, p = 0, window[-1]["body_start"]
    while p + window[-1]["segs"][at] < end or window[-1]["segs"][at] == 255:
        p += window[-1]["segs"][at]
        at += 1
    tail_segs = window[-1]["segs"][at + 1:]
    tail = data[window[-1]["body_end"] - sum(tail_segs):window[-1]["body_end"]]

    segs, body = front_segs + [l for n in news for l in ref.lace(len(n))], front + b"".join(news)
    chunks = [segs[i:i + 255] for i in range(0, len(segs), 255)]
    bodies, p = [], 0
    for c in chunks:
        bodies.append(body[p:p + sum(c)])
        p += sum(c)
    # what stands between the pages of the comment stays in front of what follows the comment on its last page
    apart = any(b["pos"] != a["body_end"] for a, b in zip(window, window[1:]))
    if tail_segs:
        if len(chunks[-1]) + len(tail_segs) <= 255 and not apart:
            chunks[-1] = chunks[-1] + tail_segs
            bodies[-1] += tail
        else:
            chunks.append(tail_segs)
            bodies.append(tail)
    made = []
    for i, (c, b) in enumerate(zip(chunks, bodies)):
        flags = window[0]["flags"] & ~4 if i == 0 else (1 if chunks[i - 1][-1] == 255 else 0)
        ends = any(l < 255 for l in c)
        granule = 0 if ends else -1             # RFC 3533 6: -1 where no packet ends
        if i == len(chunks) - 1:
            flags |= window[-1]["flags"] & 4
        if ends and not any(l < 255 for x in chunks[i + 1:] for l in x):
            granule = window[-1]["granule"]     # of the last packet that ends on these pages
        made.append(page_bytes(st["serial"], window[0]["seq"] + i, flags, granule, c, b))
    at_end = made.pop() if apart and tail_segs else b""

    behind = next((q for q in pages if q["pos"] >= window[0]["body_end"]), None)
    if window[0]["flags"] & 2 and len(chunks) > 1 and behind and behind["flags"] & 2:
        raise Refused("AG4_UNSUPPORTED", "a further page would stand in front of the first page of another stream")   # RFC 3533 4: all first pages come first
    after = next((q for q in pages if q["pos"] >= window[-1]["body_end"]), None)
    if window[0]["flags"] & 2 and len(chunks) == 1 < len(window) and after and after["flags"] & 2:
        raise Refused("AG4_UNSUPPORTED", "the first page of the next piece would join the first pages of this one")
    delta = len(chunks) - len(window)
    out, at = [], 0
    renumber = {q["pos"] for q in st["pages"][last + 1:]}
    replaced = {q["pos"] for q in window}
    for q in pages:
        if q["pos"] in replaced:
            out.append(data[at:q["pos"]])
            if q["pos"] == window[0]["pos"]:
                out += made
            if q["pos"] == window[-1]["pos"]:
                out.append(at_end)
            at = q["body_end"]
        elif delta and q["pos"] in renumber:
            out.append(data[at:q["pos"]])
            out.append(page_bytes(q["serial"], q["seq"] + delta, q["flags"], q["granule"], q["segs"], data[q["body_start"]:q["body_end"]]))
            at = q["body_end"]
    out.append(data[at:])
    return b"".join(out)


def picture_block(kind, name, text, more):
    """A PICTURE block (RFC 9639 8.8) of an image of tests/data/images; more: zero bytes behind it."""
    mime, width, height, depth = IMAGES[name]
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "images", name), "rb") as f:
        image = f.read() + bytes(more)
    text = text.encode("utf-8")
    return (struct.pack(">II", kind, len(mime)) + mime + struct.pack(">I", len(text)) + text +
            struct.pack(">IIIII", width, height, depth, 0, len(image)) + image)


IMAGES = {"grey.png": (b"image/png", 300, 2, 8), "baseline.jpg": (b"image/jpeg", 37, 19, 24)}


def plan_flac(data, ops, rebuild=False):
    """The file after the changes `ops` of the metadata packets of a FLAC stream, separated by commas:
    title:N            the comment becomes "reference" and a title of N 'x'
    rm:R:I             picture I of run R (adjacent PICTURE packets) goes
    rmrun:R            run R goes
    add:R:T:D:F:Z      a picture at the end of run R: type, description, image, zero bytes behind it
    new:T:D:F:Z        a picture in a new run: where the first removed run stood when none stays, else behind the comment
    """
    pages, streams, _ = ref.parse(data, 0)
    st = target_stream(streams)
    olds = [st["packets"][i] for i in st["header_indexes"]]
    keep = [[p["data"]] for p in olds]
    kinds = [p["data"][0] & 0x7F for p in olds]
    runs, removed, fresh = [], [], []
    for i, k in enumerate(kinds):
        if k == 6:
            if i and kinds[i - 1] == 6:
                runs[-1].append(i)
            else:
                runs.append([i])
    if not olds:
        raise Refused("AG4_UNSUPPORTED", "no metadata packet that is whole")
    head = st["pages"][:pages_of_packets(st, olds)[1] + 1]
    begun = [q["pos"] for q in pages if not q["flags"] & 2][0]
    if any(q["flags"] & 2 and begun < q["pos"] < head[-1]["pos"] for q in pages):
        raise Refused("AG4_UNSUPPORTED", "another stream begins among the metadata packets")
    comment = kinds.index(4) if 4 in kinds else None
    ends = {r: [] for r in range(len(runs))}
    for op in ops.split(","):
        w = op.split(":")
        if w[0] == "title":
            keep[comment] = [block(4, payload_of([b"TITLE=" + b"x" * int(w[1])]))]
        elif w[0] == "rm":
            keep[runs[int(w[1])][int(w[2])]] = []
        elif w[0] == "rmrun":
            removed.append(int(w[1]))
            for i in runs[int(w[1])]:
                keep[i] = []
        elif w[0] == "add":
            ends[int(w[1])].append(block(6, picture_block(int(w[2]), w[4], w[3], int(w[5]))))
        else:
            fresh.append(block(6, picture_block(int(w[1]), w[3], w[2], int(w[4]))))
    for r, more in ends.items():
        keep[runs[r][-1]] += more
    if removed or comment is not None:
        keep[runs[min(removed)][0] if removed else comment] += fresh
    else:
        keep.insert(0, fresh)
    news = [p for k in keep for p in k]
    news = [bytes([p[0] & 0x7F | (0x80 if i == len(news) - 1 else 0)]) + p[1:] for i, p in enumerate(news)]
    out = bytearray(relay(data, pages, st, olds, news))
    if st["header_packets"]:   # the count in the first packet; 0 says "unknown" and stays
        page = ref.parse_page(bytes(out), st["pages"][0]["pos"])[0]
        if st["header_packets"] + len(news) - len(olds) > 0xFFFF:
            raise Refused("AG4_LIMIT_EXCEEDED", "the count has 16 bits")
        out[page["body_start"] + 7:page["body_start"] + 9] = struct.pack(">H", st["header_packets"] + len(news) - len(olds))
        out[page["pos"] + 22:page["pos"] + 26] = struct.pack("<I", ref.page_crc(bytes(out[page["pos"]:page["body_end"]])))
    return "rebuild", bytes(out)


def in_place(data, window, pieces, packet):
    out = bytearray(data)
    p = 0
    for a, b in pieces:
        out[a:b] = packet[p:p + b - a]
        p += b - a
    assert p == len(packet)
    for q in window:
        crc = ref.page_crc(bytes(out[q["pos"]:q["body_end"]]))
        out[q["pos"] + 22:q["pos"] + 26] = struct.pack("<I", crc)
    return bytes(out)


# ------------------------------------------------------------------ the vectors

def noise(seed, n):
    out, x = bytearray(), seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append(x >> 16 & 0xFF)
    return bytes(out)


def heads(codec, header_packets=1):
    if codec == "vorbis":
        return b"\1vorbis" + struct.pack("<IBIiiiBB", 0, 2, 44100, 0, 128000, 0, 0xB8, 1)
    if codec == "opus":
        return b"OpusHead" + struct.pack("<BBHIhB", 1, 2, 312, 48000, 0, 0)
    if codec == "speex":
        return (b"Speex   " + b"1.2.0".ljust(20, b"\0") + struct.pack("<13I", 1, 80, 16000, 1, 4, 1, MASK, 320, 0, 1, 0, 0, 0))
    info = struct.pack(">HH", 4096, 4096) + bytes(6) + struct.pack(">Q", 44100 << 44 | 1 << 41 | 15 << 36 | 40960) + bytes(16)
    return b"\x7fFLAC\1\0" + struct.pack(">H", header_packets) + b"fLaC\0" + struct.pack(">I", 34)[1:] + info


def sound(codec, k, n=300):
    b = bytearray(noise(k + 1, n))
    if codec == "vorbis":
        b[0] &= 0xFE
    if codec == "flac":
        b[:2] = b"\xff\xf8"
    return bytes(b)


def stream(codec, comment=None, serial=0x1001, first=0, setup=700, packets=6, per_page=2, eos=True, limit=255, apart=False, more=(), count=None, first_page=False):
    """The pages of a stream as a list: the first packet, the headers (as few pages as `limit` segments allow), the sound."""
    if comment is None:
        comment = frame(codec, b"\x84", payload_of([b"TITLE=old title", b"ARTIST=somebody"]))
    if more:   # FLAC: further metadata packets; the last one has the flag of the last block
        comment = bytes([4]) + comment[1:]
        more = list(more[:-1]) + [bytes([more[-1][0] | 0x80]) + more[-1][1:]]
    head = heads(codec, 1 + len(more) if count is None else count)
    out = [ref.build_page(serial, first & MASK, 2, 0, ref.lace(len(head)), head)]
    headers = [comment] + list(more) + ([b"\5vorbis" + noise(9, setup - 7)] if codec == "vorbis" else [])

    def put(group, granule, last=False):
        segs, body = [], b"".join(group)
        for g in group:
            segs += ref.lace(len(g))
        p, cont = 0, False
        for i in range(0, len(segs), limit):
            c = segs[i:i + limit]
            end = i + limit >= len(segs)
            out.append(ref.build_page(serial, (first + len(out)) & MASK, (1 if cont else 0) | (4 if last and end else 0),
                                      granule if any(l < 255 for l in c) else -1, c, body[p:p + sum(c)]))
            p += sum(c)
            cont = c[-1] == 255
    if first_page:   # the comment behind the first packet, on its page
        out = [ref.build_page(serial, first & MASK, 2, 0, ref.lace(len(head)) + ref.lace(len(headers[0])), head + headers.pop(0))]
    if not headers:
        pass
    elif apart:
        for h in headers:
            put([h], 0)
    else:
        put(headers, 0)
    for k in range(0, packets, per_page):
        put([sound(codec, j) for j in range(k, min(k + per_page, packets))], 1024 * min(k + per_page, packets), eos and k + per_page >= packets)
    return out


def foreign(serial, body, first=False, seq=0, last=False):
    return ref.build_page(serial, seq, (2 if first else 0) | (4 if last else 0), 0, ref.lace(len(body)), body)


CODECS = ("vorbis", "opus", "speex", "flac")


def inputs():
    big = [b"TITLE=" + b"c" * 150000]
    out = {}
    for c in CODECS:
        out[c] = b"".join(stream(c))
        out[c + "_long"] = b"".join(stream(c, frame(c, b"\x84", payload_of(big))))
        out[c + "_room"] = b"".join(stream(c, frame(c, b"\x84", payload_of([b"TITLE=a"])) + (bytes(500) if c != "flac" else b"")))
    out["small_pages"] = b"".join(stream("vorbis", frame("vorbis", b"", payload_of([b"TITLE=" + b"d" * 3000])), limit=4))
    out["setup_apart"] = b"".join(stream("vorbis", apart=True))
    out["setup_long"] = b"".join(stream("vorbis", setup=70000))
    out["setup_full"] = b"".join(stream("vorbis", setup=253 * 255 - 1))
    out["speex_data"] = b"".join(stream("speex", payload_of([b"TITLE=a"]) + b"\0data"))
    out["opus_data"] = b"".join(stream("opus", frame("opus", b"", payload_of([b"TITLE=a"])) + b"\1data kept"))
    out["opus_binary"] = b"".join(stream("opus", frame("opus", b"", payload_of([b"TITLE=a"])) + b"\2data not kept"))
    out["no_framing"] = b"".join(stream("vorbis", frame("vorbis", b"", payload_of([b"TITLE=a"]))[:-1]))
    out["damaged_fields"] = b"".join(stream("vorbis", b"\3vorbis" + payload_of([b"TITLE=a"])[:13] + struct.pack("<I", 9) + b"\1"))
    out["wrap"] = b"".join(stream("opus", first=MASK - 2))
    out["no_eos"] = b"".join(stream("vorbis", eos=False))
    out["cut"] = b"".join(stream("vorbis"))[:-100]
    out["page_per_packet"] = b"".join(stream("opus", packets=40, per_page=1))
    s = stream("vorbis", packets=10)
    damaged = bytearray(s[4])
    damaged[60] ^= 1
    out["damaged_page"] = b"".join(s[:4] + [bytes(damaged)] + s[5:])
    out["missing_page"] = b"".join(s[:4] + s[5:])
    out["behind_eos"] = b"".join(stream("vorbis") + [ref.build_page(0x1001, 9, 0, 9999, [50], noise(3, 50))])
    long = stream("vorbis", frame("vorbis", b"", payload_of(big)))
    out["missing_comment_page"] = b"".join(long[:2] + long[3:])
    out["broken_comment_page"] = b"".join(long[:2] + [long[2][:500] + b"?" + long[2][501:]] + long[3:])
    other = [foreign(7, b"fishead\0" + bytes(56), True), foreign(7, b"fisbone\0" + bytes(60), seq=1), foreign(7, b"x" * 30, seq=2, last=True)]
    out["group"] = b"".join([other[0]] + s[:2] + [other[1]] + s[2:5] + [other[2]] + s[5:])
    out["between"] = b"".join([other[0]] + long[:2] + [other[1]] + long[2:3] + [other[2]] + long[3:])
    one = heads("speex")
    fields = payload_of([b"TITLE=" + b"e" * (255 - 17 - 6 - 4)])
    assert len(fields) == 255
    behind = [ref.build_page(5, 1 + i, 4 * (i == 1), 320 * (i + 1), [40], noise(i, 40)) for i in range(2)]
    out["empty_packet"] = b"".join([ref.build_page(5, 0, 2, 0, ref.lace(len(one)) + [255, 0, 0, 7], one + fields + b"1234567")] + behind)
    out["empty_comment"] = b"".join([ref.build_page(5, 0, 2, 0, ref.lace(len(one)) + [0, 7], one + b"1234567")] + behind)
    begins = stream("vorbis", first_page=True)
    out["two_begin"] = b"".join(begins[:1] + [foreign(7, b"\x80theora" + bytes(35), True)] + begins[1:3] + [foreign(7, b"x" * 30, seq=1, last=True)] + begins[3:])
    out["two_begin_junk"] = b"".join(begins[:1] + [b"junk" * 5, foreign(7, b"\x80theora" + bytes(35), True)] + begins[1:])
    flac = stream("flac", frame("flac", b"\x84", payload_of(big)))   # no room in a FLAC packet: a shorter comment takes the page between the junk away
    out["junk"] = b"".join(flac[:2] + [b"junk" * 5] + flac[2:3] + [b"JUNK" * 5] + flac[3:])
    out["junk_behind"] = b"".join(flac[:2] + [b"junk" * 5] + flac[2:4] + [b"JUNK" * 5] + flac[4:])   # as many pages as before, and the last one goes from between the junk
    out["chain"] = b"".join(s + stream("opus", serial=0x2002))
    out["same_serial"] = b"".join(s + stream("vorbis"))
    return out


def flac_inputs():
    a, b, c = [block(6, picture_block(k, n, t, 0)) for k, n, t in ((3, "grey.png", "front"), (4, "baseline.jpg", "back"), (0, "grey.png", ""))]
    big = block(6, picture_block(3, "baseline.jpg", "big", 100000))
    seek, room = block(3, bytes(18)), block(1, bytes(40))
    out = {"pic_none": stream("flac"), "pic_two": stream("flac", more=[a, b]), "pic_runs": stream("flac", more=[a, seek, b, c]),
           "pic_first": stream("flac", more=[seek, a, room]), "pic_count0": stream("flac", more=[a], count=0),
           "pic_big": stream("flac", more=[big, c]), "pic_apart": stream("flac", more=[a, seek], apart=True),
           "pic_first_page": stream("flac", more=[a], first_page=True), "pic_alone": stream("flac", first_page=True),
           "pic_count_high": stream("flac", more=[a], count=9)}
    long = stream("flac", more=[big])
    out["pic_missing_page"] = long[:2] + long[3:]
    gap = stream("flac", more=[a, seek], apart=True)
    out["pic_gap"] = gap[:2] + gap[3:]   # the page of the picture is missing, the last block stands behind the gap
    rest = page_bytes(0x1001, 3, 1, 0, [200], noise(5, 200))   # the end of a packet whose start is missing, and no packet that begins
    out["pic_gap_rest"] = gap[:3] + [rest] + [renumbered(p, 5 + i) for i, p in enumerate(gap[3:])]
    out["pic_gap_rest_sound"] = gap[:3] + [rest] + [renumbered(p, 5 + i) for i, p in enumerate(gap[4:])]
    out["pic_split"] = gap[:3] + [foreign(7, b"\x80theora" + bytes(35), True)] + gap[3:]   # another stream begins among the metadata packets
    out["pic_first_no_sound"] = stream("flac", more=[a], first_page=True, packets=0) + stream("opus", serial=7)   # nothing but its second page stands in front of the next piece
    other = [foreign(7, b"fishead\0" + bytes(56), True), foreign(7, b"fisbone\0" + bytes(60), seq=1)]
    out["pic_between"] = [other[0]] + long[:2] + [other[1]] + long[2:]
    s = stream("flac", more=[a], eos=False)
    out["pic_with_sound"] = s[:1] + [ref.build_page(0x1001, 1, 0, 2048, *joined(s[1:3]))] + [renumbered(p, i + 2) for i, p in enumerate(s[3:])]
    return {k: b"".join(v) for k, v in out.items()}


def joined(pages):
    """The lacing and the body of two pages in one."""
    segs, body = [], b""
    for p in pages:
        q = ref.parse_page(p, 0)[0]
        segs += q["segs"]
        body += p[q["body_start"]:q["body_end"]]
    return segs, body


def renumbered(p, seq):
    q = ref.parse_page(p, 0)[0]
    return page_bytes(q["serial"], seq, q["flags"], q["granule"], q["segs"], p[q["body_start"]:q["body_end"]])


def flac_cases():
    """name, the input as in cases(), the changes of plan_flac"""
    new, png = "new:3:front:%s:%d", "grey.png"
    out = [("pic_none/new", "pic_none", new % (png, 0)), ("pic_none/new_two", "pic_none", new % (png, 0) + ",new:4:back:baseline.jpg:7"),
           ("pic_none/new_title", "pic_none", "title:900," + new % (png, 0)), ("pic_none/huge", "pic_none", new % (png, 3000000)),
           ("pic_none/back", "=pic_none/huge", "rmrun:0"),
           ("pic_two/first", "pic_two", "rm:0:0"), ("pic_two/last", "pic_two", "rm:0:1"), ("pic_two/both", "pic_two", "rm:0:0,rm:0:1"),
           ("pic_two/replace", "pic_two", "rm:0:0,add:0:3:other:baseline.jpg:300"), ("pic_two/add", "pic_two", "add:0:5::grey.png:66000"),
           ("pic_two/new", "pic_two", "rmrun:0," + new % (png, 1)), ("pic_runs/first", "pic_runs", "rmrun:0"), ("pic_runs/second", "pic_runs", "rmrun:1"),
           ("pic_runs/both", "pic_runs", "rmrun:0,rmrun:1"), ("pic_runs/new", "pic_runs", "rmrun:0,rmrun:1," + new % (png, 0)),
           ("pic_runs/adds", "pic_runs", "add:0:1:a:grey.png:0,add:1:2:b:baseline.jpg:0,title:3"),
           ("pic_first/remove", "pic_first", "rmrun:0"), ("pic_first/add", "pic_first", "add:0:4:b:grey.png:0"), ("pic_count_high/add", "pic_count_high", "add:0:4:b:grey.png:0")]
    for name in ("pic_count0", "pic_big", "pic_apart", "pic_first_page", "pic_between", "pic_with_sound"):
        out += [(name + "/remove", name, "rmrun:0"), (name + "/add", name, "add:0:4:b:grey.png:70000")]
    return out + [("pic_count_high/many", "pic_count_high", "add:0:4:b:grey.png:200000"), ("pic_missing_page/new", "pic_missing_page", new % (png, 0)), ("pic_gap/new", "pic_gap", new % (png, 0)), ("pic_split/add", "pic_split", "add:0:4:b:grey.png:0"), ("pic_gap_rest/add", "pic_gap_rest", "add:0:4:b:grey.png:0"),
                  ("pic_gap_rest_sound/add", "pic_gap_rest_sound", "add:0:4:b:grey.png:0"),
                  ("pic_first_no_sound/remove", "pic_first_no_sound", "rmrun:0"), ("pic_first_no_sound/add", "pic_first_no_sound", "add:0:4:b:grey.png:70000"), ("pic_alone/new", "pic_alone", new % (png, 0))]


def cases(files):
    """name, the input (a file or, with '=', the result of a case), the room, the length of the title"""
    out = []
    for c in CODECS:
        old = len(files[c])
        assert old
        for name, room, n in (("shorter", 0, 2), ("equal", 0, 9), ("longer", 0, 500), ("room", 4096, 500), ("full", 0, 60000), ("one_more", 0, 65100), ("many", 0, 300000)):
            out.append(("%s/%s" % (c, name), c, room, n))
        out.append((c + "/back", "=" + c + "/many", 0, 9))
        for n in (65300, 200000, 10):
            out.append(("%s_long/%d" % (c, n), c + "_long", 0, n))
        out.append((c + "_room/used", c + "_room", 0, 300))
        out.append((c + "_room/more", c + "_room", 0, 3000))
    # where the comment ends exactly at the end of a page
    for c in CODECS:
        over = len(frame(c, b"\4", payload_of([b"TITLE="])))
        for n in (254 * 255 - over, 255 * 255 - 1 - over, 255 * 255 - over, 510 * 255 - over):
            out.append(("%s/edge_%d" % (c, n), c, 0, n))
    done = {i for _, i, _, _ in out}
    out += [("between/rebuild", "between", 0, 160000), ("group/room", "group", 100, 900)]
    for name in files:
        if name not in done:
            for label, room, n in (("shorter", 0, 1), ("longer", 0, 900), ("many", 0, 140000)):
                out.append((name + "/" + label, name, room, n))
    return out


HEADER = """# The vectors of writing Ogg files (step 9), written by: py -3.11 -I tools/check/ogg_write_reference.py --vectors
# Do not edit.  Fields are separated by one blank; '-' means none.
#
# input <name> <hex of the file>
# flac <name> <input> <changes> <mode|status> <length> <sha256 of the file>
#     the changes of the metadata packets of a FLAC stream, separated by commas: title:N | rm:run:index | rmrun:run |
#     add:run:type:description:image of tests/data/images:zero bytes behind it | new:type:description:image:zero bytes
# case <name> <input> <room> <length of the title> <mode|status> <length> <sha256 of the file>
#     the comment becomes the vendor "reference" and one field, TITLE= and as many 'x' as the length says.  input: '=' and the name of a
#     case above stands for the result of that case.  mode: in-place | rebuild; a refusal gives the status instead.
"""


def vectors(path):
    files = inputs()
    lines, results, modes = [HEADER.rstrip("\n")], {}, {}
    for name, data in files.items():
        lines.append("input %s %s" % (name, data.hex()))
    for name, source, room, n in cases(files):
        data = results[source[1:]] if source[0] == "=" else files[source]
        try:
            mode, new = plan_ogg(data, payload_of([b"TITLE=" + b"x" * n]), room)
            check(data, new, b"TITLE=" + b"x" * n)
            results[name] = new
            lines.append("case %s %s %d %d %s %d %s" % (name, source, room, n, mode, len(new), hashlib.sha256(new).hexdigest()))
        except Refused as r:
            mode = r.status
            lines.append("case %s %s %d %d %s - -" % (name, source, room, n, r.status))
        modes[mode] = modes.get(mode, 0) + 1
    more, flac_modes = flac_inputs(), {}
    for name, data in more.items():
        lines.append("input %s %s" % (name, data.hex()))
    for name, source, ops in flac_cases():
        data = results[source[1:]] if source[0] == "=" else more[source]
        try:
            mode, new = plan_flac(data, ops)
            check(data, new, None)
            results[name] = new
            lines.append("flac %s %s %s %s %d %s" % (name, source, ops, mode, len(new), hashlib.sha256(new).hexdigest()))
        except Refused as r:
            mode = r.status
            lines.append("flac %s %s %s %s - -" % (name, source, ops, mode))
        flac_modes[mode] = flac_modes.get(mode, 0) + 1
    assert results["pic_none/back"] == more["pic_none"], "a picture that came and went leaves the file as it was"
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("%s: %d inputs, cases %s, FLAC metadata: %d inputs, cases %s" % (path, len(files), modes, len(more), flac_modes))
    return 0


def check(old, new, field):
    """What has to hold for every save, judged by the reader of ogg_reference.py alone."""
    a, b = ref.analyze_bytes(old, 0), ref.analyze_bytes(new, 0)
    assert a["audio_sha256"] == b["audio_sha256"], "the audio differs"
    assert a["duration_seconds"] == b["duration_seconds"]
    pa, sa, _ = ref.parse(old, 0)
    pb, sb, _ = ref.parse(new, 0)
    assert len(sa) == len(sb)
    target = target_stream(sa)
    for x, y in zip(sa, sb):
        ci = x.get("comment_packet") if x is target else None
        if x is target and field is None:   # plan_flac: the metadata packets changed
            hx, hy = x["header_indexes"], y["header_indexes"]
            kept = lambda s, h: [bytes([d[0] & 0x7F]) + d[1:] for d in (s["packets"][i]["data"] for i in h) if d[0] & 0x7F not in (4, 6)]   # noqa: E731
            assert kept(x, hx) == kept(y, hy), "another metadata block changed"
            assert [y["packets"][i]["data"][0] >> 7 for i in hy] == [0] * (len(hy) - 1) + [1], "the flag of the last block"
            assert (y["header_packets"] - len(hy) == x["header_packets"] - len(hx)) if x["header_packets"] else y["header_packets"] == 0, "the count"
            a, b = x["packets"][0]["data"], y["packets"][0]["data"]
            assert a[:7] + a[9:] == b[:7] + b[9:]
            for key in ("data", "granule"):
                assert [p[key] for p in x["packets"][len(hx) + 1:]] == [p[key] for p in y["packets"][len(hy) + 1:]]
        else:
            for key in ("data", "granule"):
                assert [p[key] for i, p in enumerate(x["packets"]) if i != ci] == [p[key] for i, p in enumerate(y["packets"]) if i != ci]
        gaps = lambda s: [d for d in (((q["seq"] - p["seq"]) & MASK) for p, q in zip(s["pages"], s["pages"][1:])) if d != 1]   # noqa: E731
        assert gaps(x) == gaps(y), "a gap in the numbers appeared or went"
        assert x["pages"][0]["seq"] == y["pages"][0]["seq"]
        if x is target and field is not None:
            got = split_comment(x["codec"], y["packets"][ci]["data"])[1]
            assert got.endswith(field), "the field is not there"


# ------------------------------------------------------------------ the self test

def decoded(path):
    r = subprocess.run(["ffmpeg", "-v", "warning", "-i", path, "-map", "0:a", "-f", "md5", "-"], capture_output=True, text=True)
    noise_ = [x for x in r.stderr.splitlines() if "Guessed Channel Layout" not in x]
    return r.stdout.strip(), noise_


def selftest(workdir=None):
    import mutagen
    tmp = tempfile.mkdtemp(prefix="ag4-ogg-write-", dir=workdir)
    files = ref.make_files(ref.find_tool("ffmpeg"), tmp)
    saves = bad = 0
    for name, path in files:
        with open(path, "rb") as f:
            data = f.read()
        want, said = decoded(path)
        if said:
            print("  the original:", name, said[:2])
        for n, room in ((10, 0), (60000, 0), (65025, 4096), (65026, 0), (300000, 0), (5000000, 0), (10, 0), (12, 100)):
            field = b"TITLE=" + b"x" * n
            mode, new = plan_ogg(data, payload_of([field]), room, rebuild=n == 12)
            out = os.path.join(tmp, "out" + os.path.splitext(path)[1])
            with open(out, "wb") as f:
                f.write(new)
            saves += 1
            problems = []
            got, text = decoded(out)
            if got != want:
                problems.append("FFmpeg decodes other samples")
            if text != said:
                problems.append("FFmpeg says " + str(text[:2]))
            titles = mutagen.File(out).get("title")
            if titles != ["x" * n]:
                problems.append("mutagen reads %.60r" % (titles,))
            if problems:
                bad += 1
                print("  FAIL %s %d %s: %s" % (name, n, mode, "; ".join(problems)))
            data = new
        if name.startswith("flac"):   # the pictures as metaflac lists them (FFmpeg and mutagen pass over PICTURE packets in Ogg); FFmpeg and flac decode the sound
            for ops, count in (("new:3:front:grey.png:200000", 1), ("add:0:4:back:baseline.jpg:0", 2), ("rm:0:0", 1), ("rmrun:0,new:3:again:grey.png:0", 1), ("rmrun:0", 0)):
                mode, new = plan_flac(data, ops)
                with open(out, "wb") as f:
                    f.write(new)
                saves += 1
                got, _ = decoded(out)
                r = subprocess.run(["metaflac", "--list", "--block-type=PICTURE", out], capture_output=True, text=True, errors="replace")
                seen = r.stdout.count("type: 6 (PICTURE)")
                flac = subprocess.run(["flac", "-t", "-s", "--ogg", out], capture_output=True, text=True, errors="replace")
                if got != want or seen != count or r.returncode or flac.returncode or mutagen.File(out).get("title") != titles:
                    bad += 1
                    print("  FAIL %s %s: same samples %s, pictures %d of %d, %s %s" % (name, ops, got == want, seen, count, r.stderr[:200], flac.stderr[:200]))
                data = new
    print("files %d, saves %d, failures %d" % (len(files), saves, bad))
    print("FAIL" if bad or not files else "PASS")
    return 1 if bad or not files else 0


def main(argv):
    if "--vectors" in argv:
        return vectors(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "ogg_write", "vectors.txt"))
    if "--selftest" in argv:
        rest = [a for a in argv if not a.startswith("--")]
        return selftest(rest[0] if rest else None)
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
