"""The APE tag (APEv1 and APEv2) written from the specification (mutagen-specs copy of the Hydrogenaudio text, kept in
apev2-mutagen-specs-2026-11-04.txt): the bytes of an item and of a tag, and the parse of a tag.
--selftest: against mutagen.apev2 in both directions.  --vectors: the hex of the cases of tests/test_ape_write.cpp.

Pictures (step 5): cover_key and cover_item.  No official APEv2 text names the keys "Cover Art (...)".  The names are those of src/tags/ape.cpp, which the owner
keeps binding for reader and writer (2026-11-13).  The independent list (lofty 0.16.1 APE_PICTURE_TYPES, lofty-picture-rs-2026-11-13.html)
agrees on 19 of the 21 names and differs on the types 1 and 2 (lofty: "Png Icon", "Icon"; here "Icon", "Other Icon"): those two types are tested against this
table only, the others against mutagen as well."""
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import picture_media

PREAMBLE = b"APETAGEX"
HAS_HEADER, NO_FOOTER, IS_HEADER = 1 << 31, 1 << 30, 1 << 29
FORBIDDEN_KEYS = (b"ID3", b"TAG", b"OggS", b"MP+")


def valid_key(key: bytes) -> bool:
    """2 to 255 characters from 0x20 to 0x7E, not one of the four keys the specification forbids."""
    return 2 <= len(key) <= 255 and all(0x20 <= b <= 0x7E for b in key) and key not in FORBIDDEN_KEYS


def item_bytes(key, value, item_type=0, read_only=False):
    """Value size, item flags (bits 2-1 the type, bit 0 read only), key, 0x00, value."""
    assert valid_key(key) and 0 <= item_type <= 3
    flags = (item_type << 1) | (1 if read_only else 0)
    return struct.pack("<II", len(value), flags) + key + b"\x00" + value


def block(version, size, count, flags):
    """Header or footer: preamble, version, tag size, item count, flags, 8 reserved bytes that must be zero."""
    return PREAMBLE + struct.pack("<IIII", version, size, count, flags) + bytes(8)


def tag_bytes(items, version=2000, header=True, read_only=False, sort=False):
    """A tag at the end of a file: items, footer, and for APEv2 optionally the header.  The tag size counts the items and the footer, not the header.
    APE 1.0 uses no flags and has no header."""
    if sort:
        items = sorted(items, key=len)   # "should be sorted ascending by size"; sorted() is stable: equal sizes keep their order
    body = b"".join(items)
    size = len(body) + 32
    if version < 2000:
        return body + block(version, size, len(items), 0)
    flags = (HAS_HEADER if header else 0) | (1 if read_only else 0)
    out = block(version, size, len(items), flags | IS_HEADER) if header else b""
    return out + body + block(version, size, len(items), flags)


def parse_tag(data):
    """The tag that ends at the end of `data`."""
    foot = data[-32:]
    assert foot[:8] == PREAMBLE, "no footer"
    version, size, count, footer_flags = struct.unpack("<IIII", foot[8:24])
    start = len(data) - size
    header = version >= 2000 and (footer_flags & HAS_HEADER) != 0 and data[start - 32:start - 24] == PREAMBLE
    header_flags = struct.unpack("<I", data[start - 12:start - 8])[0] if header else None
    items, p = [], start
    for _ in range(count):
        value_size, flags = struct.unpack("<II", data[p:p + 8])
        nul = data.index(b"\x00", p + 8)
        key = data[p + 8:nul]
        items.append((key, flags, data[nul + 1:nul + 1 + value_size]))
        p = nul + 1 + value_size
    assert p == len(data) - 32, "the items do not end at the footer"
    return {"version": version, "header": header, "header_flags": header_flags, "footer_flags": footer_flags, "items": items}


VECTORS = {
    "new_title_artist": tag_bytes([item_bytes(b"Artist", b"Someone"), item_bytes(b"Title", b"Abc")], sort=True),
    "item_title_abc": item_bytes(b"Title", b"Abc"),
    "item_list_a_b": item_bytes(b"Artist", b"a\x00b"),
    "item_binary": item_bytes(b"Data", b"\x00\x01\x02", item_type=1),
    "item_locator": item_bytes(b"Related", b"http://x/", item_type=2),
    "v2_footer_only": tag_bytes([item_bytes(b"Title", b"Abc")], header=False),
    "v1_title": tag_bytes([item_bytes(b"Title", b"Abc")], version=1000),
    "header_footer_empty_items_title_xyz": tag_bytes([item_bytes(b"Title", b"Xyz")]),
    "track_3_12": item_bytes(b"Track", b"3/12"),
    "track_slash_12": item_bytes(b"Track", b"/12"),
    # A8 of the caller decides: a value size of 0 is a valid size field; a further value behind an empty one: a zero byte, then the value
    "item_empty_text": item_bytes(b"Title", b""),
    "item_empty_binary": item_bytes(b"Data", b"", item_type=1),
    "item_empty_locator": item_bytes(b"Related", b"", item_type=2),
    "item_empty_then_x": item_bytes(b"Title", b"\x00x"),
}


# the names between "Cover Art (" and ")", in the order of the ID3v2 picture types 0 to 20 (the owner's table)
COVER_NAMES = ["Other", "Icon", "Other Icon", "Front", "Back", "Leaflet", "Media", "Lead Artist", "Artist", "Conductor", "Band", "Composer", "Lyricist",
               "Recording Location", "During Recording", "During Performance", "Video Capture", "Fish", "Illustration", "Band Logotype", "Publisher Logotype"]
# the independent list (lofty 0.16.1): the types where it differs from COVER_NAMES
LOFTY_DIFFERENCES = {1: "Png Icon", 2: "Icon"}


def cover_key(ptype):
    """The item key of a picture of type 0 to 20: "Cover Art (<name>)"."""
    if not 0 <= ptype <= 20:
        raise ValueError("picture type %d" % ptype)
    return ("Cover Art (%s)" % COVER_NAMES[ptype]).encode("ascii")


def cover_item(ptype, filename, data, fmt="png"):
    """A binary item: the filename in UTF-8 (the description; empty gives cover.<extension of the format>, or cover for an unknown format, None, O4), a zero byte, the image bytes."""
    name = filename if filename != "" else "cover" if fmt is None else "cover." + picture_media.extension(fmt)
    return item_bytes(cover_key(ptype), name.encode("utf-8") + b"\x00" + data, item_type=BINARY_TYPE)


BINARY_TYPE = 1
COVER_PNG = b"\x89PNG\r\n\x1a\n" + bytes(8)
JXL = b"\xff\x0a" + bytes(16)   # the start of a JPEG XL codestream: a format the library does not know
COVER_JPEG = b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\xff\xd9"

# (name, items before (bytes of the existing tag's items, in order), the cover added, sorted: a new tag is sorted ascending by size (A6), an existing one is not)
COVER_VECTORS = {
    "cover_new_tag_sorted": tag_bytes([item_bytes(b"Title", b"Abc"), cover_item(3, "front.png", COVER_PNG),
                                       item_bytes(b"Artist", b"Someone")], sort=True),
    "cover_existing_behind": tag_bytes([item_bytes(b"Artist", b"Someone"), item_bytes(b"Title", b"Abc"), cover_item(3, "front.png", COVER_PNG)]),
    "cover_default_png": cover_item(3, "", COVER_PNG, "png"),
    "cover_default_jpeg": cover_item(3, "", COVER_JPEG, "jpeg"),
    "cover_default_webp": cover_item(4, "", b"RIFF\x00\x00\x00\x00WEBP", "webp"),
    "cover_default_heic": cover_item(0, "", bytes(12), "heic"),
    "cover_default_heif": cover_item(0, "", bytes(12), "heif"),
    "cover_default_tiff": cover_item(0, "", b"II*\x00", "tiff"),
    "cover_unknown": cover_item(3, "", JXL, None),
    "cover_description_utf8": cover_item(8, "k\u00fcnstler \u20ac.jpg", COVER_JPEG),
    "cover_type1_icon": cover_item(1, "icon.png", COVER_PNG),
    "cover_type2_other_icon": cover_item(2, "icon.gif", b"GIF89a"),
    "cover_type20": cover_item(20, "logo.png", COVER_PNG),
}
VECTORS.update(COVER_VECTORS)

TEXT, BINARY, EXTERNAL = 0, 1, 2
FAILURES = []


def check(name, ok, detail=""):
    """One line per check; the failures are counted for the exit code."""
    if ok:
        print(f"PASS {name}")
    else:
        print(f"FAIL {name}: {detail}")
        FAILURES.append(name)


def info(text):
    print(f"INFO {text}")


def write_zeros_then_tag(directory, name, tag):
    path = os.path.join(directory, name)
    with open(path, "wb") as f:
        f.write(bytes(1000) + tag)
    return path


def mutagen_value_ok(tag, key, item_type, expected):
    """The mutagen value of `key` has the kind and the content the case expects."""
    value = tag[key]
    if item_type == TEXT:
        return value.kind == TEXT and list(value) == expected
    if item_type == BINARY:
        return value.kind == BINARY and value.value == expected
    return value.kind == EXTERNAL and value.value == expected


def selftest_reference_to_mutagen(directory, apev2):
    """Step 2.1: the reference builds, mutagen reads."""
    cases = [
        ("one text item", [item_bytes(b"Title", b"Abc")], True,
         {b"Title": (TEXT, ["Abc"])}),
        ("three items with a list", [item_bytes(b"Artist", b"a\x00b"), item_bytes(b"Title", b"Abc"),
                                     item_bytes(b"Album", b"Xyz")], True,
         {b"Artist": (TEXT, ["a", "b"]), b"Title": (TEXT, ["Abc"]), b"Album": (TEXT, ["Xyz"])}),
        ("binary item", [item_bytes(b"Data", b"\x00\x01\x02", item_type=1)], True,
         {b"Data": (BINARY, b"\x00\x01\x02")}),
        ("locator", [item_bytes(b"Related", b"http://x/", item_type=2)], True,
         {b"Related": (EXTERNAL, "http://x/")}),
        ("non-ASCII UTF-8 value", [item_bytes(b"Artist", "M\u00f6tley Cr\u00fce".encode("utf-8"))], True,
         {b"Artist": (TEXT, ["M\u00f6tley Cr\u00fce"])}),
        ("empty items of the three types", [item_bytes(b"Title", b""), item_bytes(b"Data", b"", item_type=1), item_bytes(b"Related", b"", item_type=2)], True,
         {b"Title": (TEXT, [""]), b"Data": (BINARY, b""), b"Related": (EXTERNAL, "")}),
        ("an empty value and a further one", [item_bytes(b"Title", b"\x00x")], True,
         {b"Title": (TEXT, ["", "x"])}),
        ("tag without a header", [item_bytes(b"Title", b"Abc")], False,
         {b"Title": (TEXT, ["Abc"])}),
        ("sorted tag of four items", [item_bytes(b"Comment", b"A considerably longer comment text"),
                                      item_bytes(b"Artist", b"Someone Else"),
                                      item_bytes(b"Album", b"Mid size"),
                                      item_bytes(b"Title", b"Abc")], True,
         {b"Comment": (TEXT, ["A considerably longer comment text"]), b"Artist": (TEXT, ["Someone Else"]),
          b"Album": (TEXT, ["Mid size"]), b"Title": (TEXT, ["Abc"])}),
    ]
    for name, items, header, expected in cases:
        label = f"reference builds, mutagen reads: {name}"
        try:
            tag = tag_bytes(items, header=header, sort=(name == "sorted tag of four items"))
            path = write_zeros_then_tag(directory, "read-%d.bin" % len(os.listdir(directory)), tag)
            t = apev2.APEv2(path)
            keys_ok = sorted(t.keys()) == sorted(k.decode("ascii") for k in expected)
            values_ok = all(mutagen_value_ok(t, k.decode("ascii"), typ, val) for k, (typ, val) in expected.items())
            check(label, keys_ok and values_ok,
                  f"keys {sorted(t.keys())} expected {sorted(k.decode('ascii') for k in expected)}, "
                  f"values {[(k, list(t[k]) if t[k].kind == TEXT else t[k].value) for k in t.keys()]}")
        except Exception as e:  # a mutagen exception is a failed check, not a crash of the selftest
            check(label, False, repr(e))


def selftest_mutagen_to_reference(directory, apev2):
    """Step 2.2: mutagen writes, the reference reads."""
    label = "mutagen writes, reference reads"
    try:
        path = os.path.join(directory, "mutagen-written.bin")
        with open(path, "wb") as f:
            f.write(bytes(1000))
        t = apev2.APEv2()
        t["Title"] = "x"
        t["Artist"] = ["a", "b"]
        t["Comment"] = ""
        t["Cover"] = apev2.APEValue(b"\x01\x02", apev2.BINARY)
        t.save(path)
        with open(path, "rb") as f:
            data = f.read()
        p = parse_tag(data)
        got = {key.decode("ascii"): (flags >> 1) & 3 for key, flags, _ in p["items"]}
        values = {key.decode("ascii"): value for key, _, value in p["items"]}
        expected_types = {"Title": 0, "Artist": 0, "Comment": 0, "Cover": 1}
        expected_values = {"Title": b"x", "Artist": b"a\x00b", "Comment": b"", "Cover": b"\x01\x02"}
        check(label, p["version"] == 2000 and p["header"] and got == expected_types and values == expected_values,
              f"version {p['version']} header {p['header']} types {got} values {values}")
        info(f"mutagen header flags {p['header_flags']:#010x}, footer flags {p['footer_flags']:#010x}")
        order = [key.decode("ascii") for key, _, _ in p["items"]]
        sizes = [8 + len(key) + 1 + len(value) for key, _, value in p["items"]]
        info(f"mutagen item order {order}, item sizes {sizes}")
        info(f"mutagen order ascending by size: {all(a <= b for a, b in zip(sizes, sizes[1:]))}")
    except Exception as e:
        check(label, False, repr(e))


def selftest_covers(directory, apev2):
    """Step 5: the cover items against mutagen (key, binary kind, the bytes behind the zero byte), and against the table by hand; the types 1 and 2 are checked against
    COVER_NAMES only (lofty names them otherwise), every other type also against mutagen's reading of the key."""
    hand = {0: "Cover Art (Other)", 3: "Cover Art (Front)", 4: "Cover Art (Back)", 13: "Cover Art (Recording Location)", 20: "Cover Art (Publisher Logotype)",
            1: "Cover Art (Icon)", 2: "Cover Art (Other Icon)"}
    for ptype, key in hand.items():
        check("cover_key %d by hand" % ptype, cover_key(ptype).decode("ascii") == key, cover_key(ptype))
    check("cover_key has 21 distinct names", len({cover_key(t) for t in range(21)}) == 21 and len(COVER_NAMES) == 21)
    check("cover_key refuses 21", all(_refuses(t) for t in (-1, 21)))
    check("the lofty list agrees with COVER_NAMES on 19 names", sum(1 for t in range(21) if t not in LOFTY_DIFFERENCES) == 19)
    # the bytes of an item by hand: size 9 + 4 = value; here "a.png" NUL + 3 bytes
    got = cover_item(3, "a.png", b"\x01\x02\x03")
    want = struct.pack("<II", 5 + 1 + 3, 2) + b"Cover Art (Front)" + b"\x00" + b"a.png" + b"\x00" + b"\x01\x02\x03"
    check("cover_item bytes by hand (flags 0x02: binary)", got == want, got)
    check("cover_item default name is cover.<ext>", b"\x00cover.jpg\x00" in cover_item(3, "", b"\xff\xd8", "jpeg"), "")
    check("cover_item default name of an unknown format is cover", b"\x00cover\x00" + JXL in cover_item(3, "", JXL, None), "")
    check("cover_item default name of heic is cover.heic", b"\x00cover.heic\x00" in cover_item(3, "", b"\x00", "heic"), "")
    cases = [(3, "front.png", COVER_PNG), (4, "back \u20ac.jpg", COVER_JPEG), (0, "", COVER_PNG), (13, "x", COVER_JPEG), (20, "logo.png", COVER_PNG),
             (1, "icon.png", COVER_PNG), (2, "icon.gif", b"GIF89a")]
    for ptype, name, data in cases:
        label = "cover to mutagen, type %d %r" % (ptype, name)
        try:
            shown = name if name != "" else "cover.png"
            items = [item_bytes(b"Title", b"Abc"), cover_item(ptype, name, data)]
            tag = tag_bytes(items, sort=True)
            path = write_zeros_then_tag(directory, "cover-%d.bin" % len(os.listdir(directory)), tag)
            t = apev2.APEv2(path)
            key = cover_key(ptype).decode("ascii")
            ok = key in t and t[key].kind == BINARY and t[key].value == shown.encode("utf-8") + b"\x00" + data
            check(label, ok, "keys %s" % sorted(t.keys()))
            # the reference's own parse reads the same item back
            parsed = parse_tag(open(path, "rb").read())
            own = [(k, (f >> 1) & 3, v) for k, f, v in parsed["items"] if k == cover_key(ptype)]
            check(label + " (parse_tag)", own == [(cover_key(ptype), 1, shown.encode("utf-8") + b"\x00" + data)], own)
        except Exception as e:  # noqa: BLE001
            check(label, False, repr(e))
    # mutagen writes a cover (Front, Back: names both tables share), the reference reads its structure
    try:
        path = os.path.join(directory, "mutagen-cover.bin")
        open(path, "wb").write(bytes(1000))
        t = apev2.APEv2()
        t["Cover Art (Front)"] = apev2.APEValue(b"front.png\x00" + COVER_PNG, apev2.BINARY)
        t["Cover Art (Back)"] = apev2.APEValue(b"back.jpg\x00" + COVER_JPEG, apev2.BINARY)
        t.save(path)
        parsed = parse_tag(open(path, "rb").read())
        got = {k: (f >> 1) & 3 for k, f, _ in parsed["items"]}
        values = {k: v for k, _, v in parsed["items"]}
        check("mutagen writes covers, the reference reads them", got == {b"Cover Art (Front)": 1, b"Cover Art (Back)": 1}
              and values[b"Cover Art (Front)"] == b"front.png\x00" + COVER_PNG and values[cover_key(4)] == b"back.jpg\x00" + COVER_JPEG, (got,))
    except Exception as e:  # noqa: BLE001
        check("mutagen writes covers, the reference reads them", False, repr(e))
    # ffprobe: does it show an APE cover of an MPEG audio file as an attached picture?  (information, not a check: ffmpeg's APE demuxer reads the tag for
    # the metadata only)
    try:
        import json
        import subprocess
        mp3 = os.path.join(directory, "probe.mp3")
        r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:duration=1", "-c:a", "libmp3lame", "-id3v2_version", "0",
                            "-write_id3v1", "0", "-write_xing", "0", mp3], capture_output=True)
        if r.returncode != 0:
            info("ffprobe of an APE cover: SKIP (ffmpeg could not make an MP3: %s)" % r.stderr.decode("utf-8", "replace")[:80])
        else:
            data = open(mp3, "rb").read() + tag_bytes([item_bytes(b"Title", b"Abc"), cover_item(3, "front.png", COVER_PNG)], sort=True)
            open(mp3, "wb").write(data)
            r = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", mp3], capture_output=True)
            j = json.loads(r.stdout.decode("utf-8"))
            attached = [s for s in j["streams"] if s.get("disposition", {}).get("attached_pic") == 1]
            tags = {k.lower(): v for k, v in j["format"].get("tags", {}).items()}
            info("ffprobe of an APE cover in an MP3: %d attached_pic streams, %d streams, title tag %r" % (len(attached), len(j["streams"]), tags.get("title")))
    except Exception as e:  # noqa: BLE001
        info("ffprobe of an APE cover: not run (%r)" % (e,))


def _refuses(ptype):
    try:
        cover_key(ptype)
        return False
    except ValueError:
        return True


def selftest_valid_key():
    """Step 2.3: the key rules."""
    for key in (b"A", b"x" * 256, b"Tit\x7Fle", b"ID3", b"TAG", b"OggS", b"MP+"):
        shown = repr(key) if len(key) <= 16 else f"{len(key)} characters"
        check(f"valid_key refuses {shown}", not valid_key(key), "accepted")
    for key in (b"Album Artist", b"Cover Art (Front)"):
        check(f"valid_key accepts {key!r}", valid_key(key), "refused")


def selftest():
    try:
        import mutagen.apev2 as apev2
    except ImportError as e:
        print(f"FAIL mutagen import: {e}")
        return 1
    with tempfile.TemporaryDirectory() as directory:
        selftest_reference_to_mutagen(directory, apev2)
        selftest_mutagen_to_reference(directory, apev2)
        selftest_covers(directory, apev2)
    selftest_valid_key()
    if FAILURES:
        print(f"{len(FAILURES)} check(s) failed")
        return 1
    print("all checks passed")
    return 0


def vectors():
    for name, data in VECTORS.items():
        print(f"{name} {data.hex()}")
    return 0


if __name__ == "__main__":
    if "--selftest" in sys.argv[1:]:
        sys.exit(selftest())
    if "--vectors" in sys.argv[1:]:
        sys.exit(vectors())
    print("usage: ape_tag_reference.py --selftest | --vectors", file=sys.stderr)
    sys.exit(2)
