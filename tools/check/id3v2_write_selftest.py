"""The check of the ID3v2 serializer (src/tags/id3v2_write.*) against mutagen 1.48.1 and an independent walk over the bytes.

  python -I tools/check/id3v2_write_selftest.py prepare <dir>   writes the input tags (made by mutagen, and by hand from the ID3v2 specifications)
                                                                 and the edits to apply to them (NAME.in, NAME.edits)
  python -I tools/check/id3v2_write_selftest.py check <dir>     checks what the hidden test `[.id3v2-write-export]` of tests/test_id3v2_write.cpp
                                                                 wrote into <dir>
  python -I tools/check/id3v2_write_selftest.py --selftest-apic  the APIC reference (step 5: apic_body, from ID3v2.3.0 4.15 and ID3v2.4.0 4.14) against
                                                                 mutagen in both directions, and its tag-level cases
  python -I tools/check/id3v2_write_selftest.py --selftest-rating, --vectors-rating   the same for the POPM frame and the TXXX frames of the ReplayGain
  python -I tools/check/id3v2_write_selftest.py --vectors-apic   `name hex` of the APIC frames and of the expected frames of the tag-level cases

Two directions (plan M3 Task 2):
  (1) tags written from nothing by the C++ code (NAME.id3 with the fields it was given in NAME.json) are read by mutagen.id3 and compared field by field,
      and walked by `walk` below (a parser of the v2.3/v2.4 structure written here: header, synchsafe or plain sizes, frame flags, zero padding);
  (2) tags written by mutagen (v2.3 and v2.4, with a picture, TXXX, COMM with and without a description, USLT) or built by hand (unsynchronised, v2.2,
      extended header, footer, plain v2.4 sizes, zero-padded IDs) are rewritten by the C++ code with an edit (NAME.in -> NAME.out); mutagen must read the
      changed fields and the untouched frames, the walk must find the untouched frames as the same bytes.
  (3) ID3v1 (plan M3 Task 3, src/tags/id3v1_write.*): old 128 bytes (NAME.in1, made by mutagen's MakeID3v1 or by hand) are rewritten with edits
      (NAME.edits1) into NAME.out1; the bytes must equal the 128 bytes that V1_CASES writes by hand from the ID3v1/v1.1 layout (Python codecs for the
      text), and mutagen.id3.ParseID3v1 must read the fields.
A difference that is a limit of mutagen is listed as NOTE (never hidden); every other difference is a FAIL.  Without mutagen the script prints SKIP.
"""
import json
import os
import re
import sys

try:
    import mutagen
    from mutagen import id3
except ImportError:
    mutagen = None

NOTES = []
FAILS = []
CHECKS = [0]


def fail(case, text):
    FAILS.append("%s: %s" % (case, text))


def check(case, what, want, got):
    CHECKS[0] += 1
    if want != got:
        fail(case, "%s: expected %r, got %r" % (what, want, got))


def note(case, text):
    NOTES.append("%s: %s" % (case, text))


# ---- the bytes of ID3v2, written here from the specifications (id3.org: ID3v2.2, ID3v2.3.0, ID3v2.4.0 structure)

def synchsafe(v):
    assert 0 <= v < (1 << 28)
    return bytes([(v >> 21) & 0x7F, (v >> 14) & 0x7F, (v >> 7) & 0x7F, v & 0x7F])


def unsynchsafe(b):
    assert all(x < 0x80 for x in b), "not a synchsafe integer: %r" % (b,)
    return (b[0] << 21) | (b[1] << 14) | (b[2] << 7) | b[3]


def frame3(fid, body, flags=0):
    return fid.encode() + len(body).to_bytes(4, "big") + flags.to_bytes(2, "big") + body


def frame4(fid, body, flags=0):
    return fid.encode() + synchsafe(len(body)) + flags.to_bytes(2, "big") + body


def frame2(fid, body):
    return fid.encode() + len(body).to_bytes(3, "big") + body


def tag(version, flags, body, padding=0, footer=b""):
    return b"ID3" + bytes([version, 0, flags]) + synchsafe(len(body) + padding) + body + b"\0" * padding + footer


def unsync(data):
    """The unsynchronisation scheme: a zero byte after every FF that is followed by a byte >= E0 or 00, and after a final FF."""
    out = bytearray()
    for i, b in enumerate(data):
        out.append(b)
        if b == 0xFF and (i + 1 == len(data) or data[i + 1] >= 0xE0 or data[i + 1] == 0):
            out.append(0)
    return bytes(out)


def walk(data):
    """An independent walk over a written v2.3/v2.4 tag.  Returns (version, flags, frames[(id, flags, body)], padding) or raises AssertionError."""
    assert data[:3] == b"ID3", "no ID3 header"
    version, revision, flags = data[3], data[4], data[5]
    assert version in (3, 4), "version %d" % version
    assert revision == 0
    size = unsynchsafe(data[6:10])
    end = 10 + size
    assert end <= len(data), "the size field %d runs past the data (%d bytes)" % (size, len(data))
    frames = []
    pos = 10
    while pos < end:
        if data[pos] == 0:
            break
        fid = data[pos:pos + 4]
        assert re.fullmatch(rb"[A-Z0-9]{4}", fid), "frame ID %r at %d" % (fid, pos)
        raw_size = data[pos + 4:pos + 8]
        fsize = unsynchsafe(raw_size) if version == 4 else int.from_bytes(raw_size, "big")
        fl = int.from_bytes(data[pos + 8:pos + 10], "big")
        body = data[pos + 10:pos + 10 + fsize]
        assert pos + 10 + fsize <= end, "frame %r runs past the tag" % fid
        frames.append((fid.decode(), fl, body))
        pos += 10 + fsize
    padding = data[pos:end]
    assert all(b == 0 for b in padding), "non-zero byte in the padding"
    return version, flags, frames, len(padding), end


def frame_sig(f):
    names = [s.name for s in f._framespec] + [s.name for s in getattr(f, "_optionalspec", [])]
    return (type(f).__name__, tuple((n, repr(getattr(f, n, None))) for n in names))


def load(path):
    return id3.ID3(path, translate=False)


# ---- (1) tags written from nothing

TEXT_KEYS = {"Title": "TIT2", "Artist": "TPE1", "Album": "TALB", "AlbumArtist": "TPE2", "Composer": "TCOM", "Genre": "TCON", "Copyright": "TCOP",
             "Encoder": "TSSE", "Bpm": "TBPM", "Isrc": "TSRC", "Compilation": "TCMP"}
ENC = {"latin1": 0, "utf16": 1, "utf16be": 2, "utf8": 3}


def check_new(directory, name):
    path = os.path.join(directory, name + ".id3")
    meta = json.load(open(os.path.join(directory, name + ".json"), encoding="utf-8"))
    data = open(path, "rb").read()
    version = meta["version"]
    case = "new/" + name
    try:
        v, flags, frames, padding, end = walk(data)
    except AssertionError as e:
        fail(case, "walk: %s" % e)
        return
    check(case, "version byte", version, v)
    check(case, "flags", 0, flags)
    check(case, "total size", meta["size"], len(data))
    check(case, "size field + 10", len(data), end)
    ids = [f[0] for f in frames]
    check(case, "frames have no flags", True, all(f[1] == 0 for f in frames))
    check(case, "no duplicate frame", len([i for i in ids if i != "APIC"]), len(set(i for i in ids if i != "APIC")))
    t = load(path)
    if "pictures" in meta:
        check_pictures(directory, name, meta, frames, version, t, case)
    check(case, "mutagen version", (2, version, 0), tuple(t.version))
    sets = {k: v for k, v in meta["sets"]}
    want_enc = meta["encoding"]
    # Track / TrackTotal and Disc / DiscTotal share a frame
    for num, tot, key in (("Track", "TrackTotal", "TRCK"), ("Disc", "DiscTotal", "TPOS")):
        if num in sets or tot in sets:
            value = sets.get(num, "")
            if tot in sets and sets[tot]:
                value += "/" + sets[tot]
            check(case, key, [value], [str(x) for x in t[key].text] if key in t else None)
            if key in t:
                check(case, key + " encoding", want_enc, int(t[key].encoding))
    for field, value in sets.items():
        if field in ("Track", "TrackTotal", "Disc", "DiscTotal"):
            continue
        if field in TEXT_KEYS:
            key = TEXT_KEYS[field]
            if key not in t:
                fail(case, "%s missing" % key)
                continue
            got = [str(x) for x in t[key].text]
            if value == "" and got == []:
                note(case, "mutagen reads the empty %s as no value instead of one empty value" % key)
            else:
                check(case, key, [value], got)
            check(case, key + " encoding", want_enc, int(t[key].encoding))
        elif field in ("Date", "Year"):
            key = "TYER" if version == 3 else "TDRC"
            if key not in t:
                fail(case, "%s missing" % key)
                continue
            want = value[:4] if version == 3 else value
            check(case, key, [want], [str(x) for x in t[key].text])
        elif field == "Comment":
            f = t.get("COMM::XXX")
            if f is None:
                fail(case, "COMM::XXX missing")
                continue
            check(case, "COMM text", [value], [str(x) for x in f.text])
            check(case, "COMM encoding", want_enc, int(f.encoding))
        elif field == "Lyrics":
            f = t.get("USLT::XXX")
            if f is None:
                fail(case, "USLT::XXX missing")
                continue
            check(case, "USLT text", value, str(f.text))
            check(case, "USLT encoding", want_enc, int(f.encoding))
        else:
            fail(case, "no check for the field %s" % field)
    # nothing else is in the tag: the frames of the fields only
    expected_ids = set()
    if meta.get("pictures"):
        expected_ids.add("APIC")
    for field in sets:
        if field in ("Track", "TrackTotal"):
            expected_ids.add("TRCK")
        elif field in ("Disc", "DiscTotal"):
            expected_ids.add("TPOS")
        elif field in TEXT_KEYS:
            expected_ids.add(TEXT_KEYS[field])
        elif field in ("Date", "Year"):
            expected_ids.add("TYER" if version == 3 else "TDRC")
        elif field == "Comment":
            expected_ids.add("COMM")
        elif field == "Lyrics":
            expected_ids.add("USLT")
    check(case, "frame IDs", sorted(expected_ids), sorted(set(ids)))


# ---- (2) tags rewritten by the C++ code

PNG = bytes([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0xFF, 0xFE, 0x00, 0xFF, 0xE0, 0x01, 0x02])
JPEG = bytes([0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0xFF, 0xD9])


def mutagen_tag(version, frames, padding=200):
    import tempfile
    d = tempfile.mkdtemp(prefix="ag4-id3w-")
    path = os.path.join(d, "x.mp3")
    open(path, "wb").close()
    t = id3.ID3()
    for f in frames:
        t.add(f)
    t.save(path, v1=0, v2_version=version, padding=lambda info: padding)
    data = open(path, "rb").read()
    os.remove(path)
    os.rmdir(d)
    return data


def build_m1():
    e = id3.Encoding
    return mutagen_tag(3, [
        id3.TIT2(encoding=e.UTF16, text="Old title"), id3.TPE1(encoding=e.UTF16, text="Old Artist"), id3.TALB(encoding=e.UTF16, text="Old Album"),
        id3.TRCK(encoding=e.LATIN1, text="3/12"), id3.TDRC(encoding=e.UTF16, text="2019"),
        id3.TXXX(encoding=e.UTF16, desc="MY", text="v1"), id3.APIC(encoding=e.LATIN1, mime="image/png", type=3, desc="", data=PNG),
        id3.COMM(encoding=e.UTF16, lang="eng", desc="", text="old comment"),
        id3.COMM(encoding=e.LATIN1, lang="eng", desc="iTunNORM", text=" 00000000 00000000"),
        id3.USLT(encoding=e.UTF16, lang="eng", desc="", text="old lyrics " * 30)])


def build_m2():
    e = id3.Encoding
    return mutagen_tag(4, [
        id3.TIT2(encoding=e.UTF8, text="Old title"), id3.TPE1(encoding=e.UTF8, text="Old Artist"), id3.TALB(encoding=e.UTF8, text="Old Album"),
        id3.TDRC(encoding=e.UTF8, text="2019-01-02"), id3.TCON(encoding=e.UTF8, text="Rock"), id3.TRCK(encoding=e.UTF8, text="1/9"),
        id3.TPOS(encoding=e.UTF8, text="1/2"), id3.TXXX(encoding=e.UTF8, desc="MY", text="v1"),
        id3.APIC(encoding=e.UTF8, mime="image/jpeg", type=3, desc="front", data=JPEG), id3.PRIV(owner="me@example.com", data=b"\xff\xe0\x00\x01"),
        id3.USLT(encoding=e.UTF8, lang="deu", desc="", text="alt " * 80)])


def build_m3():
    e = id3.Encoding
    return mutagen_tag(3, [id3.TIT2(encoding=e.UTF16, text="Titel"), id3.TPE1(encoding=e.LATIN1, text="Künstler")])


def build_m4():
    e = id3.Encoding
    return mutagen_tag(4, [id3.TIT2(encoding=e.UTF8, text="Titel"), id3.TALB(encoding=e.UTF16BE, text="Album €")])


def build_m5():
    e = id3.Encoding
    return mutagen_tag(4, [id3.TIT2(encoding=e.UTF8, text="Same"), id3.TXXX(encoding=e.UTF8, desc="a", text="b"),
                           id3.APIC(encoding=e.UTF8, mime="image/png", type=3, desc="", data=PNG * 20)], padding=64)


def build_m6():
    e = id3.Encoding
    return mutagen_tag(3, [id3.TIT2(encoding=e.UTF16, text="Same"), id3.COMM(encoding=e.UTF16, lang="eng", desc="", text="c"),
                           id3.APIC(encoding=e.LATIN1, mime="image/png", type=3, desc="", data=PNG * 20)], padding=64)


def build_r4():
    e = id3.Encoding
    return mutagen_tag(3, [id3.TIT2(encoding=e.UTF16, text="Same"), id3.TRCK(encoding=e.LATIN1, text="3/10"), id3.TPOS(encoding=e.LATIN1, text="1/2")])


def build_r5_v24():
    e = id3.Encoding
    return mutagen_tag(4, [id3.TIT2(encoding=e.UTF8, text="Same"), id3.TDRC(encoding=e.UTF8, text="2019-01-02")])


def build_r5_v23():
    e = id3.Encoding
    return mutagen_tag(3, [id3.TIT2(encoding=e.UTF16, text="Same"), id3.TYER(encoding=e.LATIN1, text="2019"), id3.TDAT(encoding=e.LATIN1, text="0102")])


def build_r6_v23():
    body = (frame3("TIT2", b"\x00Same") + frame3("XABC", b"\x01\x02\x03", 0x8000) + frame3("XDEF", b"\x04\x05") + frame3("TPE1", b"\x00Artist", 0x8000))
    return tag(3, 0, body, padding=20)


def build_r6_v24():
    body = (frame4("TIT2", b"\x03Same") + frame4("XABC", b"\x01\x02\x03", 0x4000) + frame4("XDEF", b"\x04\x05") + frame4("TPE1", b"\x03Artist", 0x4000))
    return tag(4, 0, body, padding=20)


def build_h_unsync3():
    big = b"\x00" + b"d\x00" + b"a" * 252   # 255 bytes: the size field is 00 00 00 FF
    frames = frame3("TIT2", b"\x00Old Title") + frame3("PRIV", b"own\x00\xff\xe0\xff\x00A\xff") + frame3("TXXX", big)
    return tag(3, 0x80, unsync(frames), padding=20)


def build_h_unsync4():
    data = b"own\x00\xff\xe0A\xff\x00"
    return tag(4, 0x80, frame4("TIT2", unsync(b"\x03Old\xff\xe0"), 0x0002) + frame4("PRIV", unsync(data), 0x0002), padding=10)


def build_h_v22():
    pic = b"\x00PNG\x03\x00" + PNG
    frames = (frame2("TT2", b"\x00Old Title") + frame2("TP1", b"\x00Old Artist") + frame2("PIC", pic) + frame2("COM", b"\x00eng\x00comment") +
              frame2("TYE", b"\x002001") + frame2("TRK", b"\x002/10") + frame2("XYZ", b"\x01\x02\x03") + frame2("TCP", b"\x001"))
    return tag(2, 0, frames, padding=30)


def build_h_ext3():
    ext = (6).to_bytes(4, "big") + b"\x00\x00" + (0).to_bytes(4, "big")   # v2.3: the size does not count its own 4 bytes
    return tag(3, 0x40, ext + frame3("TIT2", b"\x00Old Title") + frame3("TPE1", b"\x00Old Artist"), padding=20)


def build_h_ext4_footer():
    ext = synchsafe(6) + b"\x01\x00"                                   # v2.4: the size counts the whole extended header
    body = ext + frame4("TIT2", b"\x03Old Title") + frame4("TPE1", b"\x03Old Artist")
    footer = b"3DI" + bytes([4, 0, 0x50]) + synchsafe(len(body))
    return tag(4, 0x50, body, footer=footer)


def build_h_plain4():
    body = b"\x03" + b"a" * 199                                         # 200 bytes: 00 00 00 C8 is not a synchsafe integer
    return tag(4, 0, b"TIT2" + (200).to_bytes(4, "big") + b"\x00\x00" + body + frame4("TPE1", b"\x03Artist"), padding=10)


def build_h_padded_ids():
    return tag(3, 0, b"TT2\x00" + (6).to_bytes(4, "big") + b"\x00\x00" + b"\x00Title" + frame3("TPE1", b"\x00Artist"), padding=10)


def build_h_flags3():
    # frame flags that stay as they are: tag alter preservation (0x8000) and read only (0x2000)
    return tag(3, 0, frame3("TIT2", b"\x00Old Title", 0xA000) + frame3("TPE1", b"\x00Old Artist", 0x2000), padding=10)


# name -> dict(build, edits, version, warn, ...); see run_rewrite for the keys
CASES = {
    "m1_v23_mutagen": dict(
        build=build_m1, version=3, enc="utf16",
        edits=["set Title\tNew title €", "set Track\t5", "remove Album", "set Comment\tnew comment", "set Date\t2020-05-03"],
        expect={"TIT2": ["New title €"], "TRCK": ["5/12"], "COMM::eng": ["new comment"], "TYER": ["2020"], "TDAT": ["0305"]},
        gone=["TALB", "TDRC"], touched=["TIT2", "TRCK", "TALB", "COMM", "TYER", "TDAT", "TDRC"], raw=True, fits=True),
    "m2_v24_mutagen": dict(
        build=build_m2, version=4, enc="utf8",
        edits=["set Date\t1999", "set Artist\tNew Ärtist", "remove Genre", "set Disc\t2", "set Lyrics\t" + "neu " * 100],
        expect={"TDRC": ["1999"], "TPE1": ["New Ärtist"], "TPOS": ["2/2"]},
        gone=["TCON"], touched=["TDRC", "TPE1", "TCON", "TPOS", "USLT"], raw=True, fits=True,
        lyrics=("USLT::deu", "neu " * 100)),
    "m3_v23_stays_v23": dict(
        build=build_m3, version=4, enc="utf8", edits=["set Composer\tCömposer"], expect={"TCOM": ["Cömposer"]}, out_version=3, enc_of={"TCOM": 1},
        touched=["TCOM"], warn="UTF-8", raw=True, fits=True),
    "m4_v24_stays_v24": dict(
        build=build_m4, version=3, enc="utf16", edits=["set Artist\tKünstler"], expect={"TPE1": ["Künstler"]}, out_version=4, enc_of={"TPE1": 1},
        touched=["TPE1"], raw=True, fits=True),
    "m5_v24_identity": dict(build=build_m5, version=3, enc="utf16", edits=[], out_version=4, touched=[], raw=True, identical=True),
    "m6_v23_identity": dict(build=build_m6, version=4, enc="utf8", edits=[], out_version=3, touched=[], raw=True, identical=True),
    "r4_track_slash_v23": dict(
        build=build_r4, version=3, enc="latin1", edits=["set Track\t5/12", "set Disc\t2/"], expect={"TRCK": ["5/12"], "TPOS": ["2"]}, out_version=3,
        touched=["TRCK", "TPOS"], raw=True, fits=True),
    "r5_year_v24": dict(
        build=build_r5_v24, version=4, enc="utf8", edits=["set Year\t2020"], expect={"TDRC": ["2020-01-02"]}, out_version=4, touched=["TDRC"], raw=True,
        fits=True),
    "r5_year_v23": dict(
        build=build_r5_v23, version=3, enc="latin1", edits=["set Year\t2020"], expect={"TYER": ["2020"], "TDAT": ["0102"]}, out_version=3,
        touched=["TYER"], raw=True, fits=True),
    "r5_date_v23": dict(   # the date is TYER, TDAT (DDMM) and TIME (HHMM) together (ID3v2.3.0 4.2.1)
        build=build_r5_v23, version=3, enc="latin1", edits=["set Date\t2021-05-06T07:08"], expect={"TYER": ["2021"], "TDAT": ["0605"], "TIME": ["0708"]}, out_version=3,
        touched=["TYER", "TDAT", "TIME"], raw=True),
    "r5_date_v23_year": dict(   # a date that is a year alone leaves no day and no month of the old date there
        build=build_r5_v23, version=3, enc="latin1", edits=["set Date\t2021"], expect={"TYER": ["2021"]}, gone=["TDAT", "TIME"], out_version=3,
        touched=["TYER", "TDAT", "TIME"], raw=True),
    "r6_alter_flag_v23": dict(
        build=build_r6_v23, version=3, enc="latin1", edits=["set Album\tA"], expect={"TALB": ["A"]}, out_version=3, touched=["TALB"],
        ids=["TIT2", "XDEF", "TPE1", "TALB"], flags_of={"TPE1": 0x8000, "XDEF": 0}, warn="XABC"),
    "r6_alter_flag_v24": dict(
        build=build_r6_v24, version=4, enc="utf8", edits=["set Album\tA"], expect={"TALB": ["A"]}, out_version=4, touched=["TALB"],
        ids=["TIT2", "XDEF", "TPE1", "TALB"], flags_of={"TPE1": 0x4000, "XDEF": 0}, warn="XABC"),
    "h_unsync_v23": dict(
        build=build_h_unsync3, version=3, enc="latin1", edits=["set Title\tNew"], expect={"TIT2": ["New"]}, out_version=3, touched=["TIT2"],
        exact=[("PRIV", b"own\x00\xff\xe0\xff\x00A\xff"), ("TXXX", b"\x00" + b"d\x00" + b"a" * 252)]),
    "h_unsync_v24": dict(
        build=build_h_unsync4, version=4, enc="utf8", edits=["set Title\tNew"], expect={"TIT2": ["New"]}, out_version=4, touched=["TIT2"],
        exact=[("PRIV", b"own\x00\xff\xe0A\xff\x00")]),
    "h_v22_to_v23": dict(
        build=build_h_v22, version=3, enc="utf16", edits=["set Artist\tNew Artist", "set Track\t4"],
        expect={"TPE1": ["New Artist"], "TRCK": ["4/10"], "TIT2": ["Old Title"], "TYER": ["2001"], "COMM::eng": ["comment"]},
        out_version=3, touched=["TPE1", "TRCK"], warn="XYZ", ids=["TIT2", "TPE1", "APIC", "COMM", "TYER", "TRCK", "TCMP"],
        apic=("image/png", 3, PNG), mutagen_reads_input=True,
        known={"APIC:": "mutagen upgrades the v2.2 PIC without turning the image format PNG into a MIME type (the output is checked for image/png above)"}),
    "h_v22_to_v24": dict(
        build=build_h_v22, version=4, enc="utf8", edits=["set Title\tNeu"], expect={"TIT2": ["Neu"], "TDRC": ["2001"], "TRCK": ["2/10"]},
        out_version=4, touched=["TIT2"], warn="XYZ", ids=["TIT2", "TPE1", "APIC", "COMM", "TDRC", "TRCK", "TCMP"], apic=("image/png", 3, PNG),
        mutagen_reads_input=True,
        known={"APIC:": "mutagen upgrades the v2.2 PIC without turning the image format PNG into a MIME type (the output is checked for image/png above)",
               "TYER": "the year of the v2.2 tag is TDRC in the v2.4 output (checked above)"}),
    "h_ext_header_v23": dict(
        build=build_h_ext3, version=3, enc="latin1", edits=["set Title\tNew"], expect={"TIT2": ["New"], "TPE1": ["Old Artist"]}, out_version=3,
        touched=["TIT2"], exact=[("TPE1", b"\x00Old Artist")]),
    "h_ext_header_footer_v24": dict(
        build=build_h_ext4_footer, version=4, enc="utf8", edits=["set Title\tNew"], expect={"TIT2": ["New"], "TPE1": ["Old Artist"]}, out_version=4,
        touched=["TIT2"], exact=[("TPE1", b"\x03Old Artist")]),
    "h_plain_size_v24": dict(
        build=build_h_plain4, version=4, enc="utf8", edits=["set Artist\tNew"], expect={"TPE1": ["New"]}, out_version=4, touched=["TPE1"],
        exact=[("TIT2", b"\x03" + b"a" * 199)], warn="TIT2"),
    "h_padded_id_v23": dict(
        build=build_h_padded_ids, version=3, enc="latin1", edits=["set Artist\tNew"], expect={"TIT2": ["Title"], "TPE1": ["New"]}, out_version=3,
        touched=["TPE1"], ids=["TIT2", "TPE1"]),
    "h_flags_kept_v23": dict(
        build=build_h_flags3, version=3, enc="latin1", edits=["set Artist\tNew"], expect={"TPE1": ["New"]}, out_version=3, touched=["TPE1"],
        flags_of={"TIT2": 0xA000, "TPE1": 0}),
}


# ---- (3) ID3v1 (src/tags/id3v1_write.*)

def v1_bytes(title="", artist="", album="", year="", comment="", track=0, genre=255, enc="cp1252", pad=b"\0"):
    """The 128 bytes of an ID3v1 / v1.1 tag from the layout: TAG, 30, 30, 30, 4, comment 30 (28 + 00 + track with a track), genre."""
    def f(text, n):
        raw = text.encode(enc) if isinstance(text, str) else text
        assert len(raw) <= n, (text, n)
        return raw + pad * (n - len(raw))
    out = b"TAG" + f(title, 30) + f(artist, 30) + f(album, 30) + f(year, 4)
    out += (f(comment, 28) + b"\0" + bytes([track])) if track else f(comment, 30)
    return out + bytes([genre])


def v1_old_mutagen():
    e = 0
    return id3._id3v1.MakeID3v1({
        "TIT2": id3.TIT2(encoding=e, text="Old Title"), "TPE1": id3.TPE1(encoding=e, text="Old Artist"), "TALB": id3.TALB(encoding=e, text="Old Album"),
        "TDRC": id3.TDRC(encoding=e, text="1999"), "COMM": id3.COMM(encoding=e, lang="eng", desc="", text="old comment"),
        "TRCK": id3.TRCK(encoding=e, text="3"), "TCON": id3.TCON(encoding=e, text="Rock")})


def v1_old_v10():
    return v1_bytes(title="Old", comment="k" * 30, genre=17)


def v1_blank():
    return v1_bytes()


OLD = dict(title="Old Title", artist="Old Artist", album="Old Album", year="1999", comment="old comment", track=3, genre=17)

def V1_SPACED():
    return v1_bytes(title="Old", artist="Art", album="Alb", year="2001", comment="cm", genre=9, pad=b" ")


def V1_UNDEFINED():
    # 0x81 0x8D 0x8F 0x90 0x9D are undefined in Windows-1252
    return v1_bytes(title=b"a\x81\x8d", artist=b"\x8f\x90\x9d z", comment=b"c\x81", genre=3)


def V1_ENHANCED():
    plus = b"TAG+" + b"More".ljust(60, b"\0") + bytes(60) + bytes(60) + b"\0" + bytes(30) + bytes(6) + bytes(6)
    assert len(plus) == 227
    return plus + b"TAG" + b"Title".ljust(30, b" ") + bytes(30 + 30 + 4 + 30) + b"\xff"


# name -> (old bytes, fallback, edits, expected bytes (written here by hand from the layout), words that the warnings must contain)
V1_CASES = {
    "v1_golden": (v1_blank, "windows1252", ["set Title\tHi", "set Track\t7", "set Genre\tRock"], v1_bytes(title="Hi", track=7, genre=17), []),
    "v1_golden_literal": (v1_blank, "windows1252", ["set Title\tHi", "set Track\t7", "set Genre\tRock"],
                          b"TAG" + b"Hi" + bytes(28) + bytes(30) + bytes(30) + bytes(4) + bytes(28) + b"\x00\x07\x11", []),
    "v1_untouched_fields": (v1_old_mutagen, "windows1252", ["set Artist\tNew Artist"], v1_bytes(**dict(OLD, artist="New Artist")), []),
    "v1_text_latin1_range": (v1_blank, "windows1252",
                             ["set Title\tCafé", "set Artist\tBeyoncé", "set Comment\tnaïve", "set Date\t2021-05-03"],
                             v1_bytes(title="Café", artist="Beyoncé", comment="naïve", year="2021"), []),
    "v1_euro_windows1252": (v1_blank, "windows1252", ["set Title\t5 € only", "set Album\t“quoted” ™"],
                            v1_bytes(title="5 € only", album="“quoted” ™"), []),
    "v1_latin1_config": (v1_blank, "latin1", ["set Title\tCafé", "set Artist\t€"], v1_bytes(title="Café", enc="latin1"), ["Artist", "U+20AC"]),
    "v1_cut": (v1_blank, "windows1252", ["set Title\t" + "x" * 40, "set Comment\t" + "c" * 29, "set Track\t3"],
               v1_bytes(title="x" * 30, comment="c" * 28, track=3), ["Title", "Comment"]),
    "v1_omega": (v1_old_mutagen, "windows1252", ["set Title\tΩ", "set Album\tkept"], v1_bytes(**dict(OLD, title="", album="kept")), ["Title", "U+03A9"]),
    "v1_unknown_genre": (v1_old_mutagen, "windows1252", ["set Genre\tNonesuch"], v1_bytes(**dict(OLD, genre=255)), ["Genre"]),
    "v1_removals": (v1_old_mutagen, "windows1252", ["remove Title", "remove Genre", "remove Track", "remove Year"],
                    v1_bytes(**dict(OLD, title="", genre=255, track=0, year="")), []),
    "v1_track_of_total": (v1_old_mutagen, "windows1252", ["set Track\t5/12", "set TrackTotal\t12", "set Disc\t1"], v1_bytes(**dict(OLD, track=5)), []),
    "v1_bad_track": (v1_old_mutagen, "windows1252", ["set Track\t300"], v1_bytes(**dict(OLD, track=0)), ["Track"]),
    "v1_v10_stays": (v1_old_v10, "windows1252", ["set Title\tNew"], v1_bytes(title="New", comment="k" * 30, genre=17), []),
    "v1_v10_gets_track": (v1_old_v10, "windows1252", ["set Track\t2"], v1_bytes(title="Old", comment="k" * 28, track=2, genre=17), ["Comment"]),
    "v1_utf8_config": (v1_blank, "utf8", ["set Title\t" + "a" * 29 + "é", "set Artist\tΩmega"],
                       v1_bytes(title="a" * 29, artist="Ωmega", enc="utf-8"), ["Title"]),
    # unedited slots stay byte-identical (padding style, undefined bytes, a genre above 191): only the edited slot is written
    "v1_space_padded_old": (V1_SPACED, "windows1252", ["set Title\tNew"], b"TAG" + b"New" + bytes(27) + V1_SPACED()[33:], []),
    "v1_undefined_cp1252": (V1_UNDEFINED, "windows1252", ["set Album\tx"], V1_UNDEFINED()[:63] + b"x" + bytes(29) + V1_UNDEFINED()[93:], []),
    "v1_genre_above_191": (lambda: v1_bytes(title="T", genre=200), "windows1252", ["set Title\tNew"], v1_bytes(title="New", genre=200), []),
    # an enhanced tag (355 bytes): "Title" + 25 blanks is a full field and the TAG+ title continues it with "More"
    "v1_enhanced_untouched": (V1_ENHANCED, "windows1252", ["set Artist\tZ"], V1_ENHANCED()[227:260] + b"Z" + bytes(29) + V1_ENHANCED()[290:], []),
    "v1_enhanced_stale": (V1_ENHANCED, "windows1252", ["set Title\t" + "n" * 30], b"TAG" + b"n" * 30 + V1_ENHANCED()[260:], ["Title"]),
    "v1_enhanced_short_title": (V1_ENHANCED, "windows1252", ["set Title\tShort"], b"TAG" + b"Short" + bytes(25) + V1_ENHANCED()[260:], []),
}
V1_STALE = {"v1_enhanced_stale": ["TITLE"]}


def check_v1(directory, name):
    case = "v1/" + name
    old_fn, fallback, edits, want, words = V1_CASES[name]
    check(case, "the input on disk is the input built now", old_fn(), open(os.path.join(directory, name + ".in1"), "rb").read())
    got = open(os.path.join(directory, name + ".out1"), "rb").read()
    info = json.load(open(os.path.join(directory, name + ".out1.json"), encoding="utf-8"))
    check(case, "length", 128, len(got))
    check(case, "the 128 bytes", want, got)
    for w in words:
        check(case, "a warning mentions " + w, True, any(w in x for x in info["warnings"]))
    if not words:
        check(case, "no warning", [], info["warnings"])
    check(case, "stale continuation", V1_STALE.get(name, []), info["stale"])
    # mutagen reads the same fields (it decodes the text as ISO 8859-1)
    try:
        frames = id3.ParseID3v1(got)
    except Exception as e:  # noqa: BLE001
        fail(case, "mutagen cannot read the output: %r" % (e,))
        return
    if frames is None:
        fail(case, "mutagen finds no ID3v1 tag")
        return

    def txt(key):
        return [str(x) for x in frames[key].text] if key in frames else None

    def field_of(lo, n):
        raw = want[lo:lo + n].split(b"\0")[0].rstrip(b" ")
        return [raw.decode("latin1")] if raw else None

    if fallback != "utf8":
        check(case, "TIT2", field_of(3, 30), txt("TIT2"))
        check(case, "TPE1", field_of(33, 30), txt("TPE1"))
        check(case, "TALB", field_of(63, 30), txt("TALB"))
        check(case, "TDRC", field_of(93, 4), txt("TDRC"))
        v11 = want[125] == 0 and want[126] != 0
        check(case, "COMM", field_of(97, 28 if v11 else 30), txt("COMM"))
        check(case, "TRCK", [str(want[126])] if v11 else None, txt("TRCK"))
    check(case, "TCON", [str(want[127])] if want[127] != 255 else None, txt("TCON"))


# ---- (4) pictures (step 5): the APIC frame, from ID3v2.3.0 4.15 and ID3v2.4.0 4.14

# text encodings of the frame: name -> (encoding byte, python codec, terminator), the byte order mark of UTF-16 is FF FE (little endian, what mutagen writes;
# the specifications allow either order); v2.3 knows 0 and 1 only, v2.4 all four
APIC_ENCODINGS = {"latin1": (0, "latin-1", b"\x00"), "utf16": (1, "utf-16-le", b"\x00\x00"), "utf16be": (2, "utf-16-be", b"\x00\x00"),
                  "utf8": (3, "utf-8", b"\x00")}
PICTURE_TYPES = {0: "Other", 1: "32x32 pixels file icon (PNG only)", 2: "Other file icon", 3: "Cover (front)", 4: "Cover (back)", 5: "Leaflet page",
                 6: "Media", 7: "Lead artist", 8: "Artist", 9: "Conductor", 10: "Band/Orchestra", 11: "Composer", 12: "Lyricist",
                 13: "Recording Location", 14: "During recording", 15: "During performance", 16: "Movie/video screen capture",
                 17: "A bright coloured fish", 18: "Illustration", 19: "Band/artist logotype", 20: "Publisher/Studio logotype"}


def apic_body(version, encoding, mime, ptype, description, data):
    """The body of an APIC frame: the encoding byte, the MIME type in ISO-8859-1 with a NUL, the type byte, the description in the encoding with its terminator, the
    data.  Raises ValueError for an encoding the version does not know, a type outside 0 to 20 and a description or MIME type the encoding cannot hold (ISO-8859-1
    holds the first 256 code points only)."""
    assert version in (3, 4)
    byte, codec, terminator = APIC_ENCODINGS[encoding]
    if version == 3 and byte > 1:
        raise ValueError("ID3v2.3 knows the encodings 0 and 1 only")
    if not 0 <= ptype <= 20:
        raise ValueError("picture type %d" % ptype)
    try:
        mime_bytes = mime.encode("latin-1")
        text = description.encode(codec)
    except UnicodeEncodeError as e:
        raise ValueError("not representable: %s" % e)
    if byte == 1:
        text = b"\xff\xfe" + text   # UTF-16 with a byte order mark: the description starts with it, also an empty one
    return bytes([byte]) + mime_bytes + b"\x00" + bytes([ptype]) + text + terminator + data


def apic_frame(version, encoding, mime, ptype, description, data):
    body = apic_body(version, encoding, mime, ptype, description, data)
    return frame3("APIC", body) if version == 3 else frame4("APIC", body)


def text_frame(version, encoding, fid, text):
    """A text frame (one value) in the encoding, for the expected frames of the tag-level vectors."""
    byte, codec, terminator = APIC_ENCODINGS[encoding]
    raw = text.encode(codec)
    if byte == 1:
        raw = b"\xff\xfe" + raw
    body = bytes([byte]) + raw
    return frame3(fid, body) if version == 3 else frame4(fid, body)


PNG15 = PNG          # 15 bytes with FF FE 00 FF E0: the bytes that an unsynchronisation would change (the writer applies none)
PNG_HEAD = bytes([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52])
EURO_ETC = "Cover \u20ac \u4e2d"   # not representable in ISO-8859-1

# (name, version, encoding, mime, picture type, description, data): the expected body is built from the layout above
APIC_CASES = [
    ("v23_latin1_front", 3, "latin1", "image/png", 3, "Front", PNG_HEAD),
    ("v23_latin1_accents", 3, "latin1", "image/jpeg", 4, "Caf\u00e9 \u00fcber", JPEG),
    ("v23_utf16_bom", 3, "utf16", "image/png", 3, EURO_ETC, PNG15),
    ("v23_utf16_empty", 3, "utf16", "image/png", 3, "", PNG15),
    ("v23_latin1_empty", 3, "latin1", "image/gif", 0, "", b"GIF89a"),
    ("v24_utf8", 4, "utf8", "image/jpeg", 3, EURO_ETC, JPEG),
    ("v24_utf8_empty", 4, "utf8", "image/png", 20, "", PNG_HEAD),
    ("v24_utf16be", 4, "utf16be", "image/png", 6, EURO_ETC, PNG15),
    ("v24_utf16be_empty", 4, "utf16be", "image/webp", 3, "", b"RIFF\x00\x00\x00\x00WEBP"),
    ("v24_utf16_bom", 4, "utf16", "image/png", 3, "x", PNG15),
    ("v24_latin1", 4, "latin1", "image/bmp", 12, "back", b"BM" + bytes(12)),
    # A5 of the caller decides: the implied media type of an unknown format, one the caller names, a link (the data are the URI)
    ("v23_unknown", 3, "latin1", "image/", 3, "x", b"\xff\x0a" + bytes(16)),
    ("v24_named", 4, "utf8", "image/jxl", 3, "x", b"\xff\x0a" + bytes(16)),
    ("v24_link", 4, "utf8", "-->", 3, "x", b"cover.jpg"),
]
# refused: (name, version, encoding, description): a description the encoding cannot hold (AG4_VALUE_NOT_REPRESENTABLE)
APIC_REFUSED = [("v23_latin1_not_representable", 3, "latin1", EURO_ETC), ("v24_latin1_not_representable", 4, "latin1", "\u4e2d"),
                ("v23_utf8_unknown_to_v23", 3, "utf8", "x")]

# the bytes of the v2.2 input of the tag-level case: TT2 and a PIC frame (encoding 0, image format PNG, type 3, description "old", data)
V22_PIC_DATA = PNG_HEAD + b"\xff\xe0"


def v22_input():
    pic = b"\x00PNG\x03old\x00" + V22_PIC_DATA
    return tag(2, 0, frame2("TT2", b"\x00Old Title") + frame2("PIC", pic), padding=16)


def tag_level_cases():
    """[(name, input tag bytes or None (a new tag), version of the output, encoding, [changes], expected frames in order (bytes), note)].  changes: ("add", mime, ptype,
    description, data) or ("field", number, value) or ("remove_frame", frame id and description as `ID:description`); the expected frames are written here from the rules of
    P7: a new frame goes behind the frames of the tag in call order, the encoding is the configured one."""
    cases = []
    new_a = ("add", "image/png", 3, "Front", PNG_HEAD)
    cases.append(("new_tag_only_picture", None, 4, "utf8", [new_a], [apic_frame(4, "utf8", "image/png", 3, "Front", PNG_HEAD)],
                  "a new tag holding only a picture"))
    cases.append(("new_tag_only_picture_v23", None, 3, "utf16", [new_a], [apic_frame(3, "utf16", "image/png", 3, "Front", PNG_HEAD)],
                  "the same in v2.3 with UTF-16"))
    # [Track, add, TrackTotal]: the add breaks the batch, the tag has TRCK "5/9" and the second batch changes it again; the frame stays where it is, the picture is behind it
    old = tag(4, 0, frame4("TRCK", b"\x035/9") + frame4("TIT2", b"\x03Same"), padding=32)
    cases.append(("field_add_field", old, 4, "utf8", [("field", 9, "3"), new_a, ("field", 10, "12")],
                  [text_frame(4, "utf8", "TRCK", "3/12"), frame4("TIT2", b"\x03Same"), apic_frame(4, "utf8", "image/png", 3, "Front", PNG_HEAD)],
                  "the picture goes behind the existing frames; TRCK is changed in place by both batches"))
    # a v2.2 tag with a PIC plus an add: the converted tag is written in the configured version (v2.3 here); the PIC becomes an APIC with the media type image/png
    # (its bytes depend on the conversion of rule 7, so the check reads it back through mutagen), the new picture is the last frame
    cases.append(("v22_pic_and_add", v22_input(), 3, "utf16", [("add", "image/jpeg", 4, "Back", JPEG)],
                  [None, None, apic_frame(3, "utf16", "image/jpeg", 4, "Back", JPEG)],
                  "TIT2 and the converted PIC (read back through mutagen), then the new APIC"))
    # remove the picture with the description "Front" and add one with the same description: the new one is behind the others
    existing = [apic_frame(4, "utf8", "image/png", 3, "Front", PNG_HEAD), frame4("TIT2", b"\x03Same"), apic_frame(4, "utf8", "image/jpeg", 4, "Back", JPEG)]
    old = tag(4, 0, b"".join(existing), padding=16)
    new_front = ("add", "image/jpeg", 3, "Front", JPEG)
    cases.append(("remove_and_add_same_description", old, 4, "utf8", [("remove_frame", "APIC:Front"), new_front],
                  [existing[1], existing[2], apic_frame(4, "utf8", "image/jpeg", 3, "Front", JPEG)],
                  "replacing moves the picture to the end of the tag"))
    return cases


def apic_vector_lines():
    lines = []
    for name, version, enc, mime, ptype, desc, data in APIC_CASES:
        lines.append((name + "_body", apic_body(version, enc, mime, ptype, desc, data)))
        lines.append((name, apic_frame(version, enc, mime, ptype, desc, data)))
    for name, inp, version, enc, changes, frames, note in tag_level_cases():
        if inp is not None:
            lines.append((name + "_input", inp))
        lines.append((name + "_frames", b"".join(f for f in frames if f is not None)))
    return lines


def vectors_apic():
    """`name hex` of the APIC frames and bodies and of the expected frames of the tag-level cases (for tests/test_id3v2_write.cpp, Task 2)."""
    for name, data in apic_vector_lines():
        print(name, data.hex())
    return 0


# ---- the rating and the ReplayGain (docs/formats/id3v2-write.md, R1 to R4)

def popm_body(address, rating, counter=b""):
    """ID3v2.3.0 4.18, ID3v2.4.0 4.17: the address in ISO-8859-1 with a NUL, the rating byte, the counter (left out, or four bytes and more)."""
    assert 0 <= rating <= 255 and (not counter or len(counter) >= 4)
    return address.encode("latin-1") + b"\x00" + bytes([rating]) + counter


def txxx_body(encoding, description, value):
    """ID3v2.3.0 4.2.2, ID3v2.4.0 4.2.6: the encoding byte, the description with its terminator, the value."""
    byte, codec, terminator = APIC_ENCODINGS[encoding]
    mark = b"\xff\xfe" if byte == 1 else b""
    return bytes([byte]) + mark + description.encode(codec) + terminator + mark + value.encode(codec)


# (name, version, frame ID, body, what mutagen has to read)
RATING_CASES = [
    ("v23_rating_new", 3, "POPM", popm_body("", 196), ("", 196, None)),
    ("v24_rating_zero", 4, "POPM", popm_body("", 0), ("", 0, None)),
    ("v23_rating_counter", 3, "POPM", popm_body("a@b.c", 255, bytes([0, 0, 1, 2])), ("a@b.c", 255, 258)),
    ("v24_rating_long_counter", 4, "POPM", popm_body("Windows Media Player 9 Series", 1, bytes([0, 0, 0, 1, 0, 0, 0, 9])), ("Windows Media Player 9 Series", 1, (1 << 32) + 9)),
    ("v23_gain_latin1", 3, "TXXX", txxx_body("latin1", "REPLAYGAIN_TRACK_GAIN", "-6.50 dB"), ("REPLAYGAIN_TRACK_GAIN", "-6.50 dB")),
    ("v23_gain_utf16", 3, "TXXX", txxx_body("utf16", "REPLAYGAIN_ALBUM_GAIN", "-7.10 dB"), ("REPLAYGAIN_ALBUM_GAIN", "-7.10 dB")),
    ("v24_gain_utf8", 4, "TXXX", txxx_body("utf8", "REPLAYGAIN_TRACK_GAIN", "-6.50 dB"), ("REPLAYGAIN_TRACK_GAIN", "-6.50 dB")),
]


def vectors_rating():
    """`name hex` of the frames (for tests/test_id3v2_write.cpp)."""
    for name, version, fid, body, _ in RATING_CASES:
        print(name, (frame3(fid, body) if version == 3 else frame4(fid, body)).hex())
    return 0


def selftest_rating():
    """Each frame is read by mutagen; and mutagen writes the same body from the same values."""
    import io
    for name, version, fid, body, want in RATING_CASES:
        data = tag(version, 0, frame3(fid, body) if version == 3 else frame4(fid, body), padding=32)
        t = id3.ID3()
        t.load(io.BytesIO(data), translate=False)
        got = t.getall(fid)
        check(name, "frames", 1, len(got))
        if not got:
            continue
        f = got[0]
        if fid == "POPM":
            check(name, "values", want, (f.email, f.rating, getattr(f, "count", None)))
            again = id3.POPM(email=want[0], rating=want[1], count=want[2]) if want[2] is not None else id3.POPM(email=want[0], rating=want[1])
        else:
            check(name, "values", want, (f.desc, str(f)))
            again = id3.TXXX(encoding=f.encoding, desc=want[0], text=[want[1]])
        made = again._writeData()
        # mutagen ends a text with a terminator, which the frame size makes needless, and writes a counter of at least four bytes, as short as it can
        ends = {"POPM": b"", "TXXX": b"\x00\x00" if body[0] in (1, 2) else b"\x00"}[fid]
        if made not in (body, body + ends):
            fail(name, "mutagen writes %s, the reference %s" % (made.hex(), body.hex())) if len(made) == len(body) else note(name, "mutagen writes a counter of another length")
    for line in NOTES:
        print("NOTE", line)
    for line in FAILS:
        print("FAIL", line)
    print("%d checks, %d failures" % (CHECKS[0], len(FAILS)))
    return 1 if FAILS else 0


def selftest_apic():
    """The reference against mutagen in both directions, and the hand-written layout: (a) every APIC case, wrapped in a tag, is read by mutagen (encoding, MIME type,
    type, description, data) and walked by `walk`; (b) mutagen writes the same pictures and the walk finds the same bodies for the encodings that give one body;
    (c) the refused cases; (d) the tag-level cases: the expected frames walk, mutagen reads them, and a v2.2 input is read by mutagen."""
    import tempfile
    results = []

    def row(name, problems):
        results.append((name, problems))

    d = tempfile.mkdtemp(prefix="ag4-apic-")
    try:
        # hand-written bytes of the layout, not computed by apic_body: v2.3, Latin-1, "x"
        hand = bytes([0x00]) + b"image/png\x00" + bytes([0x03]) + b"x\x00" + b"\x89PNG"
        row("apic_body_by_hand_latin1", [] if apic_body(3, "latin1", "image/png", 3, "x", b"\x89PNG") == hand else ["got %r" % apic_body(3, "latin1", "image/png", 3, "x", b"\x89PNG")])
        hand = bytes([0x01]) + b"image/png\x00" + bytes([0x03]) + b"\xff\xfe\x00\x00" + b"D"
        row("apic_body_by_hand_utf16_empty", [] if apic_body(3, "utf16", "image/png", 3, "", b"D") == hand else ["got %r" % apic_body(3, "utf16", "image/png", 3, "", b"D")])
        hand = bytes([0x02]) + b"image/jpeg\x00" + bytes([0x14]) + b"\x00x\x00\x00" + b"D"
        row("apic_body_by_hand_utf16be", [] if apic_body(4, "utf16be", "image/jpeg", 20, "x", b"D") == hand else ["got %r" % apic_body(4, "utf16be", "image/jpeg", 20, "x", b"D")])
        hand = bytes([0x03]) + b"image/gif\x00" + bytes([0x00]) + b"\xe2\x82\xac\x00" + b"D"
        row("apic_body_by_hand_utf8", [] if apic_body(4, "utf8", "image/gif", 0, "\u20ac", b"D") == hand else ["got %r" % apic_body(4, "utf8", "image/gif", 0, "\u20ac", b"D")])
        # (a) the reference builds, mutagen reads, the walk finds the frame
        for name, version, enc, mime, ptype, desc, data in APIC_CASES:
            problems = []
            frame = apic_frame(version, enc, mime, ptype, desc, data)
            blob = tag(version, 0, frame, padding=8)
            path = os.path.join(d, name + ".id3")
            open(path, "wb").write(blob)
            try:
                v, flags, frames, padding, end = walk(blob)
                if frames != [("APIC", 0, apic_body(version, enc, mime, ptype, desc, data))] or v != version or end != len(blob):
                    problems.append("walk: %r" % (frames,))
                t = load(path)
                pics = t.getall("APIC")
                if len(pics) != 1:
                    problems.append("mutagen finds %d APIC frames" % len(pics))
                else:
                    p = pics[0]
                    got = (int(p.encoding), p.mime, int(p.type), p.desc, p.data)
                    want = (APIC_ENCODINGS[enc][0], mime, ptype, desc, data)
                    if got != want:
                        problems.append("mutagen reads %r, expected %r" % (got, want))
            except Exception as e:  # noqa: BLE001
                problems.append(repr(e))
            row("reference_to_mutagen/" + name, problems)
        # (b) mutagen writes, the walk finds the body the reference builds (UTF-16: mutagen's byte order mark is the one fixed above)
        for name, version, enc, mime, ptype, desc, data in APIC_CASES:
            problems = []
            try:
                blob = mutagen_tag(version, [id3.APIC(encoding=APIC_ENCODINGS[enc][0], mime=mime, type=ptype, desc=desc, data=data)], padding=0)
                v, flags, frames, padding, end = walk(blob)
                want = apic_body(version, enc, mime, ptype, desc, data)
                if len(frames) != 1 or frames[0][2] != want:
                    problems.append("mutagen wrote %r, the reference %r" % (frames[0][2] if frames else frames, want))
            except Exception as e:  # noqa: BLE001
                problems.append(repr(e))
            row("mutagen_to_reference/" + name, problems)
        # (c) the refusals
        for name, version, enc, desc in APIC_REFUSED:
            try:
                apic_body(version, enc, "image/png", 3, desc, b"D")
                row("refused/" + name, ["accepted"])
            except ValueError:
                row("refused/" + name, [])
        for ptype in (-1, 21):
            try:
                apic_body(4, "utf8", "image/png", ptype, "", b"D")
                row("refused/type_%d" % ptype, ["accepted"])
            except ValueError:
                row("refused/type_%d" % ptype, [])
        # (d) the tag-level cases: the expected frames, as a tag, are read by mutagen; the input of the v2.2 case is read by mutagen and walked as v2.2 by hand
        for name, inp, version, enc, changes, frames, note in tag_level_cases():
            problems = []
            known = [f for f in frames if f is not None]
            body = b"".join(known)
            blob = tag(version, 0, body, padding=0)
            path = os.path.join(d, "tl-" + name + ".id3")
            open(path, "wb").write(blob)
            try:
                v, flags, walked, padding, end = walk(blob)
                if [f[0] for f in walked] != [(f[:4]).decode() for f in known]:
                    problems.append("walk of the expected frames: %r" % ([f[0] for f in walked],))
                t = load(path)
                if len(t.getall("APIC")) != sum(1 for f in known if f[:4] == b"APIC"):
                    problems.append("mutagen finds %d APIC" % len(t.getall("APIC")))
                if name == "v22_pic_and_add":
                    p2 = os.path.join(d, "in22.id3")
                    open(p2, "wb").write(inp)
                    t2 = load(p2)
                    pics = t2.getall("APIC")
                    if len(pics) != 1 or int(pics[0].type) != 3 or pics[0].desc != "old" or pics[0].data != V22_PIC_DATA:
                        problems.append("mutagen reads the v2.2 PIC as %r" % ([(int(p.type), p.desc, p.data) for p in pics],))
                    if pics and pics[0].mime not in ("image/png", "PNG"):
                        problems.append("mutagen: media type %r" % pics[0].mime)
                if name == "field_add_field":
                    t = load(path)
                    if [str(x) for x in t["TRCK"].text] != ["3/12"]:
                        problems.append("TRCK %r" % [str(x) for x in t["TRCK"].text])
            except Exception as e:  # noqa: BLE001
                problems.append(repr(e))
            row("tag_level/" + name, problems)
    finally:
        import shutil
        shutil.rmtree(d, ignore_errors=True)
    failures = 0
    for name, problems in results:
        print("%s %s%s" % ("FAIL" if problems else "PASS", name, (": " + "; ".join(problems)) if problems else ""))
        failures += 1 if problems else 0
    print("%d checks, %d failed" % (len(results), failures))
    return 1 if failures else 0


def check_pictures(directory, name, meta, frames, version, t, case):
    """The pictures of a tag written by the C++ code (the hidden export, Task 2): meta["pictures"] = [{"mime", "type", "description", "encoding", "data"(hex)}] in
    the order of the tag; the walk finds exactly these APIC bodies (in this order, behind the other frames) and mutagen reads their fields."""
    pics = meta.get("pictures", [])
    apic = [f for f in frames if f[0] == "APIC"]
    check(case, "APIC count", len(pics), len(apic))
    for k, (want, got) in enumerate(zip(pics, apic)):
        body = apic_body(version, want["encoding"], want["mime"], want["type"], want["description"], bytes.fromhex(want["data"]))
        check(case, "APIC %d body" % k, body, got[2])
        check(case, "APIC %d flags" % k, 0, got[1])
    ids = [f[0] for f in frames]
    if pics:
        check(case, "the pictures are the last frames", ["APIC"] * len(pics), ids[len(ids) - len(pics):])
    m = t.getall("APIC")
    check(case, "mutagen APIC count", len(pics), len(m))
    for k, (want, got) in enumerate(zip(pics, m)):
        check(case, "mutagen APIC %d" % k, (want["mime"], want["type"], want["description"], bytes.fromhex(want["data"])),
              (got.mime, int(got.type), got.desc, got.data))


def prepare(directory):
    os.makedirs(directory, exist_ok=True)
    for name, (old_fn, fallback, edits, _want, _words) in V1_CASES.items():
        open(os.path.join(directory, name + ".in1"), "wb").write(old_fn())
        lines = ["option fallback " + fallback] + edits
        open(os.path.join(directory, name + ".edits1"), "wb").write(("\n".join(lines) + "\n").encode("utf-8"))
    for name, c in CASES.items():
        data = c["build"]()
        open(os.path.join(directory, name + ".in"), "wb").write(data)
        lines = ["option version %d" % c["version"], "option encoding %s" % c["enc"]] + c["edits"]
        open(os.path.join(directory, name + ".edits"), "wb").write(("\n".join(lines) + "\n").encode("utf-8"))
    print("prepared %d input tags in %s" % (len(CASES), directory))


def texts(f):
    t = f.text
    return [str(x) for x in t] if isinstance(t, list) else [str(t)]


def run_rewrite(directory, name, c):
    case = "rewrite/" + name
    in_path = os.path.join(directory, name + ".in")
    out_path = os.path.join(directory, name + ".out")
    if not os.path.exists(out_path):
        fail(case, "the export wrote no .out file")
        return
    data_in = open(in_path, "rb").read()
    check(case, "the input on disk is the input built now", c["build"](), data_in)
    data_out = open(out_path, "rb").read()
    info = json.load(open(os.path.join(directory, name + ".out.json"), encoding="utf-8"))
    out_version = c.get("out_version", c["version"])
    try:
        v, flags, frames, padding, end = walk(data_out)
    except AssertionError as e:
        fail(case, "walk of the output: %s" % e)
        return
    check(case, "version byte", out_version, v)
    check(case, "header flags", 0, flags)
    check(case, "size field + 10 = file size", len(data_out), end)
    check(case, "version reported", out_version, info["version"])
    if c.get("fits"):
        check(case, "the tag keeps its size when the frames fit", len(data_in), len(data_out))
    if c.get("identical"):
        check(case, "an empty edit set rewrites the tag byte for byte", data_in, data_out)
    if c.get("warn"):
        check(case, "a warning mentions " + c["warn"], True, any(c["warn"] in w for w in info["warnings"]))
    if "ids" in c:
        check(case, "frame IDs in order", c["ids"], [f[0] for f in frames])
    for fid, body in c.get("exact", []):
        got = [f for f in frames if f[0] == fid]
        if len(got) != 1 or got[0][2] != body or got[0][1] != 0:
            fail(case, "frame %s is not the exact original bytes: %r" % (fid, got))
        else:
            CHECKS[0] += 1
    for fid, fl in c.get("flags_of", {}).items():
        got = [f[1] for f in frames if f[0] == fid]
        check(case, "flags of " + fid, [fl], got)
    # untouched frames of a plain input are the same bytes in the same order
    if c.get("raw"):
        try:
            _, _, frames_in, _, _ = walk(data_in)
        except AssertionError as e:
            fail(case, "walk of the input: %s" % e)
            return
        kept_in = [f for f in frames_in if f[0] not in c["touched"]]
        kept_out = [f for f in frames if f[0] not in c["touched"]]
        check(case, "untouched frames are the same bytes in the same order", kept_in, kept_out)
    # mutagen reads the output
    try:
        t = load(out_path)
    except Exception as e:  # noqa: BLE001
        fail(case, "mutagen cannot read the output: %r" % (e,))
        return
    check(case, "mutagen version", (2, out_version, 0), tuple(t.version))
    for key, want in c.get("expect", {}).items():
        if key not in t:
            fail(case, "mutagen does not find %s" % key)
        else:
            check(case, key, want, texts(t[key]))
    for key in c.get("gone", []):
        check(case, key + " is gone", False, key in t)
    for key, enc in c.get("enc_of", {}).items():
        if key in t:
            check(case, key + " encoding", enc, int(t[key].encoding))
    if "lyrics" in c:
        key, want = c["lyrics"]
        check(case, key, want, str(t[key].text) if key in t else None)
    if "apic" in c:
        mime, ptype, pdata = c["apic"]
        pics = t.getall("APIC")
        if len(pics) != 1:
            fail(case, "expected one APIC, mutagen finds %d" % len(pics))
        else:
            check(case, "APIC mime", mime, pics[0].mime)
            check(case, "APIC type", ptype, int(pics[0].type))
            check(case, "APIC data", pdata, pics[0].data)
    # the frames of the input that were not touched are read by mutagen as before
    try:
        before = load(in_path)
    except Exception as e:  # noqa: BLE001
        note(case, "mutagen cannot read the input (%r): the untouched frames are compared by their bytes only" % (e,))
        before = None
    if before is not None:
        for key in before.keys():
            base = key.split(":")[0]
            if base in c.get("touched", []) or (base == "COMM" and "COMM" in c["touched"] and key.count(":") and key.split(":")[1] == ""):
                continue
            if key in c.get("known", {}):
                note(case, "%s not compared: %s" % (key, c["known"][key]))
                continue
            if key not in t:
                fail(case, "untouched %s missing from the output" % key)
                continue
            check(case, "untouched " + key + " as mutagen reads it", frame_sig(before[key]), frame_sig(t[key]))
        for key in t.keys():
            if key not in before.keys() and key.split(":")[0] not in c.get("touched", []) and not c.get("mutagen_reads_input"):
                fail(case, "frame %s appeared" % key)


def check_dir(directory):
    names = sorted(f[:-4] for f in os.listdir(directory) if f.endswith(".id3"))
    for name in names:
        check_new(directory, name)
    for name, c in CASES.items():
        run_rewrite(directory, name, c)
    for name in V1_CASES:
        check_v1(directory, name)
    return len(names), len(CASES)


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "--vectors-rating":
        return vectors_rating()
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest-rating":
        if mutagen is None:
            print("SKIP mutagen is not installed")
            return 0
        return selftest_rating()
    if len(sys.argv) == 2 and sys.argv[1] == "--vectors-apic":
        return vectors_apic()
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest-apic":
        if mutagen is None:
            print("SKIP mutagen is not installed: the APIC reference is not compared with it")
            return 0
        return selftest_apic()
    if len(sys.argv) != 3 or sys.argv[1] not in ("prepare", "check"):
        print(__doc__)
        return 2
    if mutagen is None:
        print("SKIP mutagen is not installed: the ID3v2 writer is not compared with it")
        return 0
    if sys.argv[1] == "prepare":
        prepare(sys.argv[2])
        return 0
    n_new, n_rewrite = check_dir(sys.argv[2])
    print("mutagen %s: %d new tags, %d rewritten tags, %d ID3v1 tags, %d checks" % (mutagen.version_string, n_new, n_rewrite, len(V1_CASES), CHECKS[0]))
    for n in NOTES:
        print("NOTE (tool limit) " + n)
    for f in FAILS:
        print("FAIL " + f)
    if FAILS:
        print("%d FAIL" % len(FAILS))
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
