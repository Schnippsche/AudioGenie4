# SPDX-License-Identifier: LGPL-2.1-or-later
"""The whole file after a set of changes, for Monkey's Audio (.ape), WavPack (.wv), raw AAC files (ADTS and ADIF) and MPEG audio files (a new APE v1 tag
only) - and, for new tags, FLAC, WAV (RIFF, RIFX, RF64, BW64) and AIFF (AIFF, AIFF-C) files -, whose tags stand around audio no tag operation touches (steps 7a
and 7b; a new APE v1 tag: A9 of the audit "the caller decides"; FLAC, WAV and AIFF: A2 of the audit, rules R1 to R7 of
docs/formats/tag-level-writing.md).  Written from the APE specification (through ape_tag_reference.py), the ID3v1 and ID3v2 layouts, the AAC digest (through
aac_reference.py) and the rules of docs/formats/tag-level-writing.md (B1 to B8), the plan beside it (Q1 to Q7) and
docs/formats/tag-level-writing.md, never from the library.  An APE tag at the start of a file: the APE specification and R2 and R3 of
docs/formats/tag-level-writing.md (A4 of the audit).

    py -3.11 -I tools/check/around_audio_reference.py --selftest              the reference against mutagen (tools/build/around-audio-selftest.bat)
    py -3.11 -I tools/check/around_audio_reference.py --vectors > tests/data/around_audio/vectors.txt

split_file(data, kind) -> Parts(front, audio, tags); plan(data, kind, changes, policy) -> bytes, or raises Refused(status).  A change is a tuple:
    ("remove", tag)  ("add", tag)  ("tag_field", tag, field, value or None)  ("item", tag, key, text)  ("field", field, value or None)
with tag "APE", "ID3V1", "APE_START" (an APE v2 tag at the start that the file holds: "remove", "tag_field" and "item"), or, for a new tag only, "APE1" (an APE v1 tag, named "APE" by the calls behind it), "ID3V2_3" and "ID3V2_4" (the field "Title" alone; a new tag without a frame is not written).  The changes per
tag of one tag and the general fields are not mixed in one tag (the order of mixed calls is tested in C++).  The general fields are not covered for raw AAC, nor
beside a new ID3v2 tag.

The kinds "flac", "wav" and "aiff" (A2): a new ID3v2, ID3v1 or APE tag around a FLAC stream, a new ID3v1 or APE tag behind a WAV or AIFF form, by the same rules as
above.  What stands between the tags in front and the tags at the end is copied: the stream or form and any bytes behind it.  A tag at the end starts at the earliest
behind the block chain (FLAC) or behind the form by its size field (RF64, BW64: ds64).  The size field does not count the new tag and a missing pad byte is not added.
("remove", "ID3V2") takes the ID3v2 tag in front of a FLAC stream away, so that a new one may be made.  The general fields are not covered for these kinds, and in WAV
and AIFF files the ID3v2 types mean a chunk inside the form, so there are no calls for them.  In the name of a case, the part in the middle is the surroundings, led by
the variant of the built file where it is not the main one ("rf64_none").  Not covered either: a form that runs past the end of the file, Lyrics3 without an ID3v1 tag,
pictures, the infos of a save, `InPlaceOnly`, changes of the Vorbis comment, the INFO list or the text chunks in the same set.

The kind "mp4" (step 8a, S13 of docs/formats/mp4-write.md): the same three tags in front of the first box and behind the last one.  The chunk
offsets of `stco` and `co64` are positions in the file (ISO/IEC 14496-12, 8.7.5): each one moves by what the tags in front grow or shrink (moved_mp4).

The kind "tta" (step 11): the same tags around the header, the seek table and the frames; a tag at the end starts behind the last frame (tta_reference.layout).
The kinds "musepack" (stream version 8) and "musepack7" (step 12): behind the packet SE, or behind the header (musepack_reference.layout).

In front of the audio stand any number of ID3v2 tags and APEv2 tags with a header, one directly behind the other from offset 0 (front_tags).  A tag at the start is
rewritten where it stands, with header and footer, unsorted, and is not written without an item; the general fields of Monkey's Audio and WavPack files and a new APE
tag are refused while it stays; a new ID3v2 tag stands in front of it.
Not covered: changes of an ID3v2 tag the file holds (id3v2_write_selftest.py), pictures (ape_tag_reference.cover_item), damaged tags, an APE tag at the start without a
footer, a second APE tag at the start, the general fields of MPEG audio files (also beside a tag at the start).

A vector line: <name> <kind> <input hex> <calls> <output hex, or the status of the refusal>; the calls are joined by ';', their parts by ':', a value is
percent-encoded, a removal is '-'."""
import collections
import concurrent.futures
import os
import struct
import subprocess
import sys
import tempfile
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import aac_reference
import ape_audio_reference
import ape_tag_reference as at
import flac_reference
import mp4_reference
import riff_reference
import musepack_reference
import tta_reference

Parts = collections.namedtuple("Parts", "front audio tags")   # tags: [(kind, bytes)] in file order, kind "APE", "ID3V1", "LYRICS3"
AAC_KINDS = ("adts", "adif")
EDGE_KINDS = ("flac", "wav", "aiff", "mp4")   # A2: new tags alone; the stream or form and what is behind it is copied
ID3V2_TAGS = {"ID3V2_3": 3, "ID3V2_4": 4}
ID3V2_PADDING = 4096


class Refused(Exception):
    def __init__(self, status):
        super().__init__(status)
        self.status = status


# ---- the file

def id3v2_length(data):
    if data[:3] != b"ID3" or any(b & 0x80 for b in data[6:10]):
        return 0
    size = data[6] << 21 | data[7] << 14 | data[8] << 7 | data[9]
    return 10 + size + (10 if data[5] & 0x10 else 0)


def ape_start_length(data):
    """The length of an APEv2 tag whose header is the first byte of `data` (version 2000, "has header" and "is header"; the size counts the items and the footer), or 0."""
    if len(data) < 64 or data[:8] != at.PREAMBLE:
        return 0
    version, size, _, flags = struct.unpack("<IIII", data[8:24])
    if version != 2000 or flags & (at.HAS_HEADER | at.IS_HEADER) != at.HAS_HEADER | at.IS_HEADER:
        return 0
    if size < 32 or 32 + size > len(data) or data[size:size + 8] != at.PREAMBLE:   # the footer is the last 32 of the 32 + size bytes
        return 0
    return 32 + size


def front_tags(data):
    """[(kind, bytes)] of the tags at the start of `data`, one directly behind the other from offset 0: kind "ID3V2" or "APE_START"."""
    tags, pos = [], 0
    while True:
        size, kind = id3v2_length(data[pos:]), "ID3V2"
        if not size:
            size, kind = ape_start_length(data[pos:]), "APE_START"
        if not size:
            return tags
        tags.append((kind, data[pos:pos + size]))
        pos += size


def mp4_boxes(data, start, end):
    """(type, start of the box, start of its content, end) of the boxes of 32-bit size between `start` and `end`."""
    while start + 8 <= end:
        size = struct.unpack(">I", data[start:start + 4])[0]
        if size < 8 or start + size > end:
            return
        yield data[start + 4:start + 8], start, start + 8, start + size
        start += size


def moved_mp4(boxes, delta):
    """The boxes of an MP4 file with every chunk offset moved by `delta`; those of a fragmented file by the rules of mp4_reference (step 8c)."""
    if delta and any(name in (b"moof", b"sidx", b"mfra") for name, *_ in mp4_boxes(boxes, 0, len(boxes))):
        if delta > 0:
            return mp4_reference.with_front(boxes, bytes(delta))[delta:]
        n = -delta - 10      # as if a tag of this length stood in front
        front = b"ID3\4\0\0" + bytes(n >> shift & 0x7F for shift in (21, 14, 7, 0)) + bytes(n)
        return mp4_reference.with_front(front + boxes, b"")
    out = bytearray(boxes)

    def walk(start, end):
        for name, _, content, stop in mp4_boxes(boxes, start, end):
            if name in (b"moov", b"trak", b"mdia", b"minf", b"stbl"):
                walk(content, stop)
            elif name in (b"stco", b"co64"):
                form = ">I" if name == b"stco" else ">Q"
                width = struct.calcsize(form)
                count = struct.unpack(">I", boxes[content + 4:content + 8])[0]
                for at_ in range(content + 8, content + 8 + count * width, width):
                    out[at_:at_ + width] = struct.pack(form, struct.unpack(form, boxes[at_:at_ + width])[0] + delta)

    walk(0, len(boxes))
    return bytes(out)


def placed(kind, audio, start):
    """The audio as it stands in a file from `start` on: an MP4 file holds positions."""
    return moved_mp4(audio, start) if kind == "mp4" else audio


def split_file(data, kind):
    start = sum(len(t) for _, t in front_tags(data))   # MPEG and raw AAC: the audio stands directly behind the tags in front
    if kind in ("ape", "wavpack"):
        start = data.index({"ape": b"MAC ", "wavpack": b"wvpk"}[kind], start)
    # lowest: where a tag at the end may start at the earliest
    if kind == "ape":
        lowest = min(start + ape_audio_reference.analyze(data[start:])["first_frame_offset"], len(data))
    elif kind == "wavpack":
        lowest = start + 32
    elif kind == "tta":
        lowest = tta_reference.layout(data, start)["lowest"]
    elif kind in ("musepack", "musepack7"):
        lowest = musepack_reference.layout(data, start)["lowest"]
    elif kind == "flac":
        lowest = flac_reference.read_chain(data, start)[1]   # the first frame
    elif kind in ("wav", "aiff"):   # the end of the form by its size field
        magic = data[start:start + 4]
        assert magic in ((b"RIFF", b"RIFX", b"RF64", b"BW64") if kind == "wav" else (b"FORM",))
        size = struct.unpack(">I" if magic in (b"RIFX", b"FORM") else "<I", data[start + 4:start + 8])[0]
        if size == 0xFFFFFFFF and magic in (b"RF64", b"BW64"):
            assert data[start + 12:start + 16] == b"ds64"
            size = struct.unpack("<Q", data[start + 20:start + 28])[0]
        lowest = min(start + 8 + size, len(data))
    elif kind == "mp4":
        lowest = start
        for _, _, _, lowest in mp4_boxes(data, start, len(data)):
            pass
    elif kind == "mpeg":
        assert data[start:start + 2] == b"\xff\xfb"
        lowest = start + 4
    elif kind == "adts":
        assert aac_reference.adts_header(data, start, len(data))
        lowest = start + 7
    else:
        assert data[start:start + 4] == b"ADIF"
        lowest = start + aac_reference.analyze(data[start:])["header_size"]
    end, tags = tags_at_end(data, lowest)
    return Parts(data[:start], data[start:end], tags)


def tags_at_end(data, lowest):
    """(the start of the first tag at the end, the tags); none starts in front of `lowest`."""
    end, tags = len(data), []
    while True:
        have = [t[0] for t in tags]
        # no ID3v1 tag (docs/formats/id3v1-lyrics3.md): behind an APE footer at the end nothing follows that footer, and the "TAG" of an "APETAGEX" at EOF-131
        # that is a valid APE header or footer is none (an APE tag of 131 bytes)
        of_ape = end - 32 >= lowest and data[end - 32:end - 24] == at.PREAMBLE or end - 131 >= lowest and aac_reference.ape_header(data, end - 131, end)
        if end - 128 >= lowest and data[end - 128:end - 125] == b"TAG" and not tags and not of_ape:
            size, name = 128, "ID3V1"
        elif end - 32 >= lowest and data[end - 32:end - 24] == at.PREAMBLE and "APE" not in have:
            t = at.parse_tag(data[:end])
            size = struct.unpack("<I", data[end - 20:end - 16])[0] + (32 if t["header"] else 0)
            name = "APE"
        elif end - 15 >= lowest and data[end - 9:end] == b"LYRICS200" and data[end - 15:end - 9].isdigit() and "LYRICS3" not in have:
            size, name = int(data[end - 15:end - 9]) + 15, "LYRICS3"
            assert data[end - size:end - size + 11] == b"LYRICSBEGIN"
        else:
            break
        if end - size < lowest:
            break
        tags.insert(0, (name, data[end - size:end]))
        end -= size
    return end, tags


# ---- the APE tag

FIELD_KEYS = {"Title": ["Title"], "Artist": ["Artist"], "Album": ["Album"], "AlbumArtist": ["Album Artist", "AlbumArtist"], "Composer": ["Composer"], "Genre": ["Genre"],
              "Year": ["Year"], "Date": ["Year"], "Track": ["Track"], "TrackTotal": ["Track"], "Disc": ["Disc"], "DiscTotal": ["Disc"], "Comment": ["Comment"],
              "Lyrics": ["Lyrics"], "Copyright": ["Copyright"], "Encoder": ["Tool Name", "Encoder"], "Bpm": ["BPM"], "Isrc": ["ISRC"], "Compilation": ["Compilation"], "Rating": ["Rating"]}
TOTALS = ("TrackTotal", "DiscTotal")
PARTS = ("Track", "Disc") + TOTALS


class ApeTag:
    """The items as [key, flags, value]; a changed item keeps its key, its place and its type and loses the other flag bits (P1)."""

    def __init__(self, data=None, version=2000):
        self.new = data is None
        self.version, self.header, self.items = version, version >= 2000, []   # APE v1 has no header
        if data is not None:
            t = at.parse_tag(data)
            self.version, self.header, self.items = t["version"], t["header"], [list(i) for i in t["items"]]
        self.before = [list(i) for i in self.items]

    def check(self, value):
        if "\0" in value:
            raise Refused("AG4_VALUE_NOT_REPRESENTABLE")
        if self.version < 2000 and any(ord(c) > 0x7E for c in value):
            raise Refused("AG4_VALUE_NOT_REPRESENTABLE")   # A4, B6

    def set_item(self, key, value):
        self.check(value)
        for i in self.items:
            if i[0].lower() == key.encode().lower():
                i[1], i[2] = i[1] & 6, value.encode("utf-8")
                return
        self.items.append([key.encode(), 0, value.encode("utf-8")])

    def of(self, field):
        for key in FIELD_KEYS[field]:
            for i in self.items:
                if i[0].lower() == key.encode().lower() and (i[1] >> 1) & 3 in (0, 2) and i[2]:
                    return i
        return None

    def set_field(self, field, value):
        self.check(value)
        item = self.of(field)
        if field in PARTS:
            number, _, total = (item[2].decode("utf-8").split("\0")[0] if item else "").partition("/")
            if field in TOTALS:
                if "/" in value:
                    raise Refused("AG4_VALUE_NOT_REPRESENTABLE")
                value = number + "/" + value if value else number
            elif "/" not in value and total:
                value = value + "/" + total
            if not value:   # neither part is left: no item
                self.items = [i for i in self.items if i is not item]
                return
        if item:
            item[1], item[2] = item[1] & 6, value.encode("utf-8")
        else:
            self.items.append([FIELD_KEYS[field][0].encode(), 0, value.encode("utf-8")])

    def remove_field(self, field):
        keep = []
        for i in self.items:
            if (i[1] >> 1) & 3 in (0, 2) and i[0].lower() in [k.encode().lower() for k in FIELD_KEYS[field]]:
                if field not in PARTS:
                    continue
                number, slash, total = i[2].decode("utf-8").split("\0")[0].partition("/")
                if field in TOTALS and not slash:   # no total to remove
                    keep.append(i)
                    continue
                rest = number if field in TOTALS else ("/" + total if total else "")
                if not rest:
                    continue
                i[1], i[2] = i[1] & 6, rest.encode("utf-8")
            keep.append(i)
        self.items = keep

    def data(self):
        if not self.items:
            return b""   # N2
        items = [struct.pack("<II", len(v), f) + k + b"\0" + v for k, f, v in self.items]
        return at.tag_bytes(items, version=self.version, header=self.header, sort=self.new)


# ---- the ID3v1 tag (id3.org: "TAG", 30, 30, 30, 4, 30 or 28 + 0 + track, genre)

GENRES = {"Jazz": 8, "Rock": 17}


def id3v1_change(tag, field, value, exact):
    """The 128 bytes after one field; `exact` (a call per tag) refuses what the sync of the general fields cuts."""
    t = bytearray(tag)
    slots = {"Title": (3, 30), "Artist": (33, 30), "Album": (63, 30), "Year": (93, 4), "Date": (93, 4)}
    v11 = t[125] == 0 and t[126] != 0
    if field == "Comment":
        at_, size = 97, 28 if v11 else 30
    elif field == "Track":
        number = (value or "").split("/")[0]
        if value and exact and not value.isdigit():
            raise Refused("AG4_VALUE_NOT_REPRESENTABLE")
        t[125], t[126] = 0, int(number) if number.isdigit() and 1 <= int(number) <= 255 else 0
        return bytes(t)
    elif field == "Genre":
        t[127] = GENRES.get(value, 255) if value else 255
        return bytes(t)
    elif field in slots:
        at_, size = slots[field]
    else:
        if exact:
            raise Refused("AG4_UNSUPPORTED")
        return bytes(t)
    text = (value or "").encode("cp1252")
    if field in ("Year", "Date") and not exact and text[:4].isdigit():
        text = text[:4]
    if exact and (len(text) > size or (field in ("Year", "Date") and value and len(text) != 4)):
        raise Refused("AG4_VALUE_TOO_LARGE")
    t[at_:at_ + size] = text[:size].ljust(size, b"\0")
    return bytes(t)


ID3V1_FIELDS = ("Title", "Artist", "Album", "Year", "Date", "Comment", "Track", "Genre")
BLANK_ID3V1 = b"TAG" + bytes(124) + b"\xff"


# ---- a new ID3v2 tag (id3.org: ID3v2.3.0 and ID3v2.4.0, the header, one TIT2 frame in UTF-16 with a BOM and no terminator, the padding)

def synchsafe(n):
    return bytes([n >> 21 & 0x7F, n >> 14 & 0x7F, n >> 7 & 0x7F, n & 0x7F])


def new_id3v2(version, title):
    body = b"\x01\xff\xfe" + title.encode("utf-16-le")
    size = synchsafe(len(body)) if version == 4 else struct.pack(">I", len(body))
    frames = b"TIT2" + size + b"\0\0" + body
    return b"ID3" + bytes([version, 0, 0]) + synchsafe(len(frames) + ID3V2_PADDING) + frames + bytes(ID3V2_PADDING)


# ---- the plan

def named(tag):
    """The tag the calls behind an "add" name: a file has one APE tag, whatever its version."""
    return "APE" if tag == "APE1" else tag


def plan(data, kind, changes, policy="sync"):
    front, audio, tags = split_file(data, kind)
    tags = [list(t) for t in tags]
    ahead = [list(t) for t in front_tags(front)]
    between = front[sum(len(t[1]) for t in ahead):]   # what is no tag, in front of the audio
    fields = collections.OrderedDict()   # the union: a later value replaces the earlier one in its place
    for c in changes:
        if c[0] == "field":
            fields[c[1]] = c[2]

    def find(name):
        return next((t for t in tags if t[0] == name), None)

    new = {}
    per_tag = collections.OrderedDict()
    for c in changes:
        if c[0] == "remove" and c[1] == "APE_START":
            ahead.remove(next(t for t in ahead if t[0] == "APE_START"))
            per_tag.pop("APE_START", None)
        elif c[0] == "remove" and c[1] == "ID3V2":   # an ID3v2 tag in front that the file holds
            ahead.remove(next(t for t in ahead if t[0] == "ID3V2"))
        elif c[0] == "remove":
            t = find(c[1])
            if t:
                tags.remove(t)
            else:
                new.pop(c[1])
                per_tag.pop(c[1], None)
        elif c[0] == "add":
            if c[1] in ID3V2_TAGS:   # all ID3v2 versions are one type, and the new tag stands at offset 0
                if any(t[0] == "ID3V2" for t in ahead) or any(n in ID3V2_TAGS for n in new):
                    raise Refused("AG4_UNSUPPORTED")
            elif (c[1] not in ("APE", "APE1", "ID3V1") or find(named(c[1])) or named(c[1]) in new
                  or (named(c[1]) == "APE" and any(t[0] == "APE_START" for t in ahead))):   # one APE tag for the add call
                raise Refused("AG4_UNSUPPORTED")   # B2, N4; a file has one APE tag, of either version
            new[named(c[1])] = 1000 if c[1] == "APE1" else True
        elif c[0] in ("tag_field", "item"):
            per_tag.setdefault(c[1], []).append(c)

    if kind in EDGE_KINDS:
        assert not fields, "the general fields of FLAC, WAV and AIFF files are not covered"
        assert kind in ("flac", "mp4") or not any(c[1].startswith("ID3V2") for c in changes), "the ID3v2 types of WAV and AIFF files mean a chunk"

    # R3: the general fields of Monkey's Audio and WavPack files while a tag at the start stays
    start_tag = next((t for t in ahead if t[0] == "APE_START"), None)
    if start_tag and fields and kind in ("ape", "wavpack"):
        raise Refused("AG4_UNSUPPORTED")
    # the tag at the start: where it stands, with its header; without an item it is not written
    if "APE_START" in per_tag:
        ape = ApeTag(start_tag[1])
        for c in per_tag["APE_START"]:
            if c[0] == "item":
                ape.set_item(c[2], c[3])
            elif c[3] is None:
                ape.remove_field(c[2])
            else:
                ape.set_field(c[2], c[3])
        if ape.items != ape.before:
            start_tag[1] = ape.data()

    # a new ID3v2 tag: in front of everything; without a frame it is not written
    head = b""
    for name in (n for n in new if n in ID3V2_TAGS):
        assert not fields, "the general fields beside a new ID3v2 tag are not covered"
        title = None
        for c in per_tag.get(name, []):
            assert c[0] == "tag_field" and c[2] == "Title", "only the title of a new ID3v2 tag is covered"
            title = c[3]
        if title is not None:
            head = new_id3v2(ID3V2_TAGS[name], title)
    assert all(n in new for n in per_tag if n in ID3V2_TAGS), "changes of a held ID3v2 tag are not covered"

    # the APE tag: the calls per tag, or the general fields
    old = find("APE")
    writes = any(v is not None for v in fields.values())
    version = 1000 if new.get("APE") == 1000 else 2000
    ape = ApeTag(old[1]) if old else (ApeTag(version=version) if "APE" in new or writes else None)   # Q3: removals alone make no tag
    if ape:
        for c in per_tag.get("APE", []):
            if c[0] == "item":
                ape.set_item(c[2], c[3])
            elif c[3] is None:
                ape.remove_field(c[2])
            else:
                ape.set_field(c[2], c[3])
        for f, v in fields.items():
            if f == "Year" and "Date" in fields:
                continue   # Q4
            if v is not None:
                if v == "":
                    raise Refused("AG4_VALUE_NOT_REPRESENTABLE")   # A3 stays the rule of the general fields; a call per tag may write an empty item
                ape.set_field(f, v)
            else:
                ape.remove_field(f)
        if old:
            if ape.items != ape.before:
                old[1] = ape.data()
        else:
            at_ = len(tags)
            while at_ > 0 and tags[at_ - 1][0] in ("ID3V1", "LYRICS3"):
                at_ -= 1
            tags.insert(at_, ["APE", ape.data()])

    v1 = find("ID3V1")
    made = "ID3V1" in new
    if v1 and policy == "remove" and fields and "ID3V1" not in per_tag:
        tags.remove(v1)
        v1 = None
    if made:
        v1 = ["ID3V1", BLANK_ID3V1]
        tags.append(v1)
    if v1:
        for c in per_tag.get("ID3V1", []):
            v1[1] = id3v1_change(v1[1], c[2], c[3], True)
        if policy == "sync":
            for f, v in fields.items():
                if not (f == "Year" and "Date" in fields and list(fields).index("Date") > list(fields).index("Year")):   # one slot: the later one
                    v1[1] = id3v1_change(v1[1], f, v, False)
    lead = head + b"".join(t[1] for t in ahead) + between
    return lead + placed(kind, audio, len(lead) - len(front)) + b"".join(t[1] for t in tags)


# ---- built files

def ape_audio(frame=96):
    frames = bytes((i * 37 + 11) & 0xFF for i in range(frame))
    header = struct.pack("<HHIIIHHI", 2000, 0, 73728, 1000, 1, 16, 2, 44100)
    return b"MAC " + struct.pack("<HHIIIIIII", 3990, 0, 52, 24, 4, 0, len(frames), 0, 0) + bytes(16) + header + struct.pack("<I", 80) + frames


def wavpack_audio(bitstream=64):
    payload = b"\x0a" + bytes([bitstream // 2]) + bytes((i * 29 + 5) & 0xFF for i in range(bitstream))
    flags = 1 | 1 << 11 | 1 << 12 | 9 << 23   # 16 bits, INITIAL, FINAL, 44100 Hz
    return b"wvpk" + struct.pack("<IHBBIIIII", 24 + len(payload), 0x410, 0, 0, 1000, 0, 1000, flags, 0) + payload


def adts_audio(count=4, length=96):
    """ADTS frames: MPEG-4, LC, 44,100 Hz, stereo, no CRC, one raw data block, buffer fullness 0x7FF; no payload byte is 0xFF."""
    header = bytes([0xFF, 0xF1, 1 << 6 | 4 << 2, 2 << 6 | length >> 11, length >> 3 & 0xFF, (length & 7) << 5 | 0x1F, 0xFC])
    return b"".join(header + bytes((f * 53 + i * 37 + 11) % 255 for i in range(length - 7)) for f in range(count))


def adif_audio(body=200):
    """An ADIF header with one stereo PCE at 44,100 Hz, 128,000 bit/s, constant rate, and the payload; no payload byte is 0xFF."""
    return aac_reference.make_adif([1], [], [], 0, 4, 128000, False, False, bytes((i * 41 + 7) % 255 for i in range(body)))


def mpeg_audio(count=3):
    """MPEG-1 Layer III frames of 128 kbit/s at 44,100 Hz, stereo, 417 bytes each; no payload byte is 0xFF."""
    return b"".join(b"\xff\xfb\x90\x00" + bytes((f * 31 + i * 37 + 11) % 255 for i in range(413)) for f in range(count))


def id3v1(title, artist, track=0):
    return b"TAG" + title.ljust(30, b"\0") + artist.ljust(30, b"\0") + bytes(30) + b"1999" + bytes(29) + bytes([track, 17])


def lyrics3():
    body = b"LYRICSBEGIN" + b"IND00002" + b"10" + b"LYR00005" + b"words"
    return body + b"%06d" % len(body) + b"LYRICS200"


def id3v2(title):
    frame = b"TIT2" + struct.pack(">I", len(title) + 1) + b"\0\0" + b"\0" + title
    body = frame + bytes(20)
    return b"ID3\x03\0\0" + bytes([0, 0, len(body) >> 7, len(body) & 0x7F]) + body


OLD = [at.item_bytes(b"Title", b"Old title"), at.item_bytes(b"ARTIST", b"One\0Two"), at.item_bytes(b"Track", b"3/12"), at.item_bytes(b"Data", b"\0\1\2", 1),
       at.item_bytes(b"Encoder", b"Tool")]
V1 = id3v1(b"V1 title", b"V1 artist", 3)
FILES = {
    "none": (b"", b""),
    "ape": (b"", at.tag_bytes(OLD)),
    "ape_footer": (b"", at.tag_bytes(OLD, header=False)),
    "ape_v1": (b"", at.tag_bytes(OLD[:3], version=1000)),
    "id3v1": (b"", V1),
    "ape_id3v1": (b"", at.tag_bytes(OLD) + V1),
    "lyrics3_id3v1": (b"", lyrics3() + V1),
    "ape_lyrics3_id3v1": (b"", at.tag_bytes(OLD) + lyrics3() + V1),
    "id3v2_ape": (id3v2(b"ID3v2 title"), at.tag_bytes(OLD)),
}
AUDIO = {"ape": ape_audio(), "wavpack": wavpack_audio(), "adts": adts_audio(), "adif": adif_audio(), "mpeg": mpeg_audio(), "tta": tta_reference.build(),
         "musepack": musepack_reference.build_sv8(), "musepack7": musepack_reference.build_sv7()}
LATER_KINDS = ("tta", "musepack", "musepack7")   # steps 11 and 12: behind all others, the older vectors keep their lines

LONG = "A title of more than thirty characters, cut in ID3v1"
CALLS = {
    "remove_ape": [("remove", "APE")],
    "remove_id3v1": [("remove", "ID3V1")],
    "add_ape": [("add", "APE"), ("tag_field", "APE", "Title", "New"), ("tag_field", "APE", "Artist", "K\u00fcnstler"), ("item", "APE", "Mood", "calm")],
    "add_id3v1": [("add", "ID3V1"), ("tag_field", "ID3V1", "Title", "New"), ("tag_field", "ID3V1", "Track", "7")],
    "add_both": [("add", "ID3V1"), ("tag_field", "ID3V1", "Artist", "A"), ("add", "APE"), ("tag_field", "APE", "Artist", "A")],
    "add_empty_ape": [("add", "APE")],
    "ape_title": [("tag_field", "APE", "Title", "Gr\u00f6\u00dfe")],
    "ape_title_ascii": [("tag_field", "APE", "Title", "Same size")],
    "ape_parts": [("tag_field", "APE", "Track", "4"), ("tag_field", "APE", "DiscTotal", "2")],
    "ape_remove_fields": [("tag_field", "APE", "Artist", None), ("tag_field", "APE", "TrackTotal", None)],
    "ape_same": [("tag_field", "APE", "Title", "Old title")],
    "ape_empty": [("tag_field", "APE", "Title", "")],
    "ape_empty_track": [("tag_field", "APE", "Track", ""), ("tag_field", "APE", "DiscTotal", "")],
    "ape_rating": [("tag_field", "APE", "Rating", "5")],
    "id3v1_artist": [("tag_field", "ID3V1", "Artist", "New artist")],
    "id3v1_long": [("tag_field", "ID3V1", "Title", LONG)],
    "field_title": [("field", "Title", "Gr\u00f6\u00dfe")],
    "field_title_ascii": [("field", "Title", LONG)],
    "field_many": [("field", "Album", "Album"), ("field", "Track", "5"), ("field", "TrackTotal", "9"), ("field", "Encoder", "AG4"), ("field", "AlbumArtist", "AA")],
    "field_date_year": [("field", "Date", "2001-02-03"), ("field", "Year", "1987")],
    "field_year_date": [("field", "Year", "1987"), ("field", "Date", "2001-02-03")],
    "field_remove": [("field", "Title", None), ("field", "Track", None)],
    "field_remove_rating": [("field", "Rating", None)],
    "field_rating": [("field", "Rating", "5"), ("field", "Title", "T")],
    "field_empty": [("field", "Title", "")],
    "field_replace_ape": [("remove", "APE"), ("field", "Title", "Fresh")],
    "field_genre": [("field", "Genre", "Jazz"), ("field", "Lyrics", "la\nla")],
    "add_id3v2_3": [("add", "ID3V2_3"), ("tag_field", "ID3V2_3", "Title", "New")],
    "add_id3v2_4": [("add", "ID3V2_4"), ("tag_field", "ID3V2_4", "Title", "Gr\u00f6\u00dfe \u20ac")],
    "add_all": [("add", "ID3V2_3"), ("tag_field", "ID3V2_3", "Title", "Three"), ("add", "APE"), ("tag_field", "APE", "Title", "Three"),
                ("add", "ID3V1"), ("tag_field", "ID3V1", "Title", "Three")],
    "add_empty_id3v2": [("add", "ID3V2_3")],
}
ID3V2_FILES = ("none", "ape", "id3v1")   # a new ID3v2 tag costs 4 KB of padding per vector: these files only

# A new APE v1 tag.  "add_ape1_131": the tag is 131 bytes long, so that its first byte stands where the APETAGEX of the EOF-131 rule would.  "add_ape1_tag_at_128":
# the value holds "TAG" at EOF-128, where an ID3v1 tag would begin.  "replace_by_*": the APE tag of the file goes and one of the named version takes its place.
NEW_V1 = [("add", "APE1"), ("tag_field", "APE", "Title", "Fresh")]
APE1_CALLS = {
    "add_ape1": [("add", "APE1"), ("tag_field", "APE", "Title", "New"), ("tag_field", "APE", "Artist", "Somebody Else"), ("item", "APE", "Mood", "calm")],
    "add_ape1_non_ascii": [("add", "APE1"), ("tag_field", "APE", "Title", "K\u00fcnstler")],
    "add_ape1_empty": [("add", "APE1")],
    "add_ape1_131": [("add", "APE1"), ("tag_field", "APE", "Title", "x" * 85)],
    "add_ape1_tag_at_128": [("add", "APE1"), ("tag_field", "APE", "Title", "TAG" + "x" * 93)],
    "add_ape1_id3v1": [("add", "ID3V1"), ("tag_field", "ID3V1", "Artist", "A"), ("add", "APE1"), ("tag_field", "APE", "Artist", "A")],
    "replace_by_ape1": [("remove", "APE")] + NEW_V1,
    "replace_by_ape2": [("remove", "APE"), ("add", "APE"), ("tag_field", "APE", "Title", "Fresh")],
}
APE1_FILES = {"ape_v1_lyrics3_id3v1": (b"", at.tag_bytes(OLD[:3], version=1000) + lyrics3() + V1)}   # these calls only


# An APE tag at the start (A4).  These files get these calls only; "behind" the audio as above.
START_ITEMS = [at.item_bytes(b"Title", b"Old title"), at.item_bytes(b"Artist", b"Someone")]
START_TAG = at.tag_bytes(START_ITEMS)
START_FILES = {
    "start": (START_TAG, b""),
    "start_ape": (START_TAG, at.tag_bytes(OLD)),
    "id3v2_start": (id3v2(b"ID3v2 title") + START_TAG, b""),
    "start_id3v2": (START_TAG + id3v2(b"ID3v2 title"), b""),
    "start_id3v1": (START_TAG, V1),
}
START_CALLS = {
    "start_title": [("tag_field", "APE_START", "Title", "A longer title than before")],
    "start_same_length": [("tag_field", "APE_START", "Title", "New title")],
    "start_remove_field": [("tag_field", "APE_START", "Artist", None)],
    "start_item": [("item", "APE_START", "Mood", "calm")],
    "start_last_item": [("tag_field", "APE_START", "Title", None), ("tag_field", "APE_START", "Artist", None)],
    "start_unchanged": [("tag_field", "APE_START", "Title", "Old title")],
    "start_and_end": [("tag_field", "APE_START", "Title", "At the start"), ("tag_field", "APE", "Title", "At the end")],   # start_ape only
    "start_remove": [("remove", "APE_START")],
    "start_field": [("field", "Title", "General")],   # Monkey's Audio and WavPack only, as the next one
    "start_field_removed": [("remove", "APE_START"), ("field", "Title", "General")],
    "start_add_ape": [("add", "APE")],                # "start" only, as the next two
    "start_add_ape1": [("add", "APE1")],
    "start_add_id3v2": [("add", "ID3V2_3"), ("tag_field", "ID3V2_3", "Title", "New")],
}
START_REFUSED = ("start_field", "start_add_ape", "start_add_ape1")


def start_cases(kinds):
    for kind in kinds:
        audio = AUDIO[kind]
        for file, (front, behind) in START_FILES.items():
            data = front + audio + behind
            for name, calls in START_CALLS.items():
                if any(c[0] == "field" for c in calls) and kind not in ("ape", "wavpack"):
                    continue
                if name == "start_and_end" and file != "start_ape" or name.startswith("start_add_") and file != "start":
                    continue
                try:
                    out = plan(data, kind, calls)
                except Refused as r:
                    out = r.status
                yield "%s/%s/%s" % (kind, file, name), kind, data, calls, out


# ---- A2: new tags around a FLAC stream and behind a WAV or AIFF form.  Short audio: 384 samples of FLAC, 100 frames of PCM (99 of 8 bits where the last chunk is odd)

FOREIGN = bytes((i * 53 + 7) % 251 for i in range(40))   # behind a form: bytes no reader takes for a tag


def riff_form(form, chunks, nopad_last=False, frames=100):
    """A RIFF, RIFX, RF64 or BW64 WAVE form of whole chunks; `nopad_last` drops the pad byte of the odd last chunk, and the size field agrees."""
    body = b"".join(chunks)[:-1 if nopad_last else None]
    if form not in ("RF64", "BW64"):
        return form.encode() + struct.pack(">I" if form == "RIFX" else "<I", 4 + len(body)) + b"WAVE" + body
    size = 4 + 36 + len(body)   # "WAVE", ds64 and the chunks
    ds64 = riff_reference.chunk_bytes(b"ds64", struct.pack("<QQQI", size, 2 * frames, frames if form == "RF64" else 0, 0))
    return form.encode() + struct.pack("<I", 0xFFFFFFFF) + b"WAVE" + ds64 + body


def wav_file(form="RIFF", bits=16, frames=100, nopad_last=False):
    big = form == "RIFX"
    fmt = struct.pack((">" if big else "<") + "HHIIHH", 1, 1, 8000, 8000 * bits // 8, bits // 8, bits)
    samples = riff_reference.pcm_data(big)[:frames * bits // 8]
    chunks = [riff_reference.chunk_bytes(b"fmt ", fmt, big), riff_reference.info_list([("INAM", b"Old title")], big),
              riff_reference.chunk_bytes(b"data", samples, big)]
    return riff_form(form, chunks, nopad_last, frames)


def aiff_file(form="AIFF", bits=16, frames=100, nopad_last=False):
    comm = riff_reference.aiff_comm(form, frames)
    if bits != 16:
        comm = ("COMM", struct.pack(">hIh", 1, frames, bits) + riff_reference.ext80_of_int(8000))
    ssnd = ("SSND", struct.pack(">II", 0, 0) + riff_reference.pcm_data(True)[:frames * bits // 8])
    head = [riff_reference.aiff_fver()] if form == "AIFC" else []
    return riff_reference.build_aiff(head + [comm, ("NAME", b"Old title"), ssnd], form, nopad_last)


# (kind, variant) -> the stream or form and what is behind it; "" is the main variant
EDGE_AUDIO = collections.OrderedDict([
    (("flac", ""), flac_reference.tiny([flac_reference.VC(b"reference", [b"TITLE=Old title"]), flac_reference.PAD(16)])),
    (("wav", ""), wav_file()),
    (("wav", "rifx"), wav_file("RIFX")),
    (("wav", "rf64"), wav_file("RF64")),
    (("wav", "bw64"), wav_file("BW64")),
    (("wav", "odd"), wav_file(bits=8, frames=99, nopad_last=True)),
    (("wav", "foreign"), wav_file() + FOREIGN),
    (("aiff", ""), aiff_file()),
    (("aiff", "aifc"), aiff_file("AIFC")),
    (("aiff", "odd"), aiff_file(bits=8, frames=99, nopad_last=True)),
    (("aiff", "foreign"), aiff_file() + FOREIGN),
    (("mp4", ""), mp4_reference.input_of("front_noroom")),
    (("mp4", "tail"), mp4_reference.input_of("behind_mdat")),
])
EDGE_SURROUND = collections.OrderedDict((s, FILES[s]) for s in ("none", "ape", "id3v1", "lyrics3_id3v1", "ape_lyrics3_id3v1", "id3v2_ape"))
EDGE_SURROUND["start"] = (START_TAG, b"")
EDGE_HELD = {"none": set(), "ape": {"APE"}, "id3v1": {"ID3V1"}, "lyrics3_id3v1": {"ID3V1"}, "ape_lyrics3_id3v1": {"APE", "ID3V1"},
             "id3v2_ape": {"ID3V2", "APE"}, "start": {"APE_START"}}
EDGE_CALLS = collections.OrderedDict(
    [(n, CALLS[n]) for n in ("add_ape", "add_id3v1", "add_both", "add_empty_ape")]
    + [("add_empty_id3v1", [("add", "ID3V1")])]
    + [(n, APE1_CALLS[n]) for n in ("add_ape1", "add_ape1_131", "add_ape1_tag_at_128", "add_ape1_non_ascii")]
    + [(n, CALLS[n]) for n in ("add_id3v2_3", "add_id3v2_4", "add_all", "add_empty_id3v2")]
    + [(n, APE1_CALLS[n]) for n in ("replace_by_ape1", "replace_by_ape2")]
    + [("replace_id3v1", [("remove", "ID3V1"), ("add", "ID3V1"), ("tag_field", "ID3V1", "Title", "Fresh")]),
       ("replace_id3v2", [("remove", "ID3V2"), ("add", "ID3V2_4"), ("tag_field", "ID3V2_4", "Title", "Fresh")]),
       ("second_ape", [("add", "APE")]), ("second_ape1", [("add", "APE1")]), ("second_id3v1", [("add", "ID3V1")]),
       ("second_id3v2", [("add", "ID3V2_3")])])
VARIANT_SURROUND = ("none", "id3v1")
VARIANT_CALLS = ("add_ape", "add_id3v1", "add_both", "add_ape1")


def family(tag):
    """The type of a tag: a file has one APE and one ID3v2 tag, whatever the version."""
    return "ID3V2" if tag.startswith("ID3V2") else named(tag)


def edge_file(variant, surround):
    return variant + "_" + surround if variant else surround


def edge_cases():
    for (kind, variant), audio in EDGE_AUDIO.items():
        for surround, (front, behind) in EDGE_SURROUND.items():
            if variant and surround not in VARIANT_SURROUND:
                continue
            data = front + placed(kind, audio, len(front)) + behind
            held = EDGE_HELD[surround]
            for name, calls in EDGE_CALLS.items():
                if variant and name not in VARIANT_CALLS:
                    continue
                added = {family(c[1]) for c in calls if c[0] == "add"}
                removed = {c[1] for c in calls if c[0] == "remove"}
                if "ID3V2" in added:
                    # a new tag costs 4 KB of padding per vector: ID3V2_FILES only, but for the refusal and the replacement
                    if kind not in ("flac", "mp4") or name not in ("second_id3v2", "replace_id3v2") and surround not in ID3V2_FILES:
                        continue
                if name.startswith("second_"):
                    if not added <= held | ({"APE"} if "APE_START" in held else set()):
                        continue
                elif removed - held or added & (held - removed):
                    continue
                try:
                    out = plan(data, kind, calls)
                except Refused as r:
                    out = r.status
                yield "%s/%s/%s" % (kind, edge_file(variant, surround), name), kind, data, calls, out


def kind_cases(kinds):
    """(name, kind, input, changes, output or status): every set of calls on every file that holds the tags it names.  MPEG audio files get the calls of
    APE1_CALLS only: their other rules are those of other references."""
    for kind in kinds:
        audio = AUDIO[kind]
        for file, (front, behind) in list(FILES.items()) + list(APE1_FILES.items()):
            data = front + audio + behind
            parts = split_file(data, kind)
            held = {t[0] for t in parts.tags} | (set(ID3V2_TAGS) if parts.front else set())
            for name, calls in list(CALLS.items()) + list(APE1_CALLS.items()):
                if name not in APE1_CALLS and (kind == "mpeg" or file in APE1_FILES):
                    continue
                added = {named(c[1]) for c in calls if c[0] == "add"}
                removed = {c[1] for c in calls if c[0] == "remove"}
                if added & set(ID3V2_TAGS) and file not in ID3V2_FILES:
                    continue
                if kind in AAC_KINDS + LATER_KINDS and any(c[0] == "field" for c in calls):
                    continue
                if any(c[0] in ("tag_field", "item") and c[1] not in held | added for c in calls) or removed - held or added & (held - removed):
                    continue
                try:
                    out = plan(data, kind, calls)
                except Refused as r:
                    out = r.status
                yield "%s/%s/%s" % (kind, file, name), kind, data, calls, out


def cases():
    first = [k for k in AUDIO if k not in LATER_KINDS]
    yield from kind_cases(first)
    yield from start_cases(first)   # behind all others: the older vectors keep their lines
    yield from edge_cases()         # and behind those
    yield from kind_cases(LATER_KINDS)
    yield from start_cases(LATER_KINDS)


def vectors():
    def part(v):
        return "-" if v is None else urllib.parse.quote(v, safe="")
    for name, kind, data, calls, out in cases():
        text = ";".join(":".join([c[0]] + [part(p) for p in c[1:]]) for c in calls)
        print(name, kind, data.hex(), text, out if isinstance(out, str) else out.hex())
    return 0


# ---- the selftest: mutagen reads what the reference wrote

# what the tag at the start holds after the call, by hand: None = no tag
START_WANT = {
    "start_title": {"Title": "A longer title than before", "Artist": "Someone"},
    "start_same_length": {"Title": "New title", "Artist": "Someone"},
    "start_remove_field": {"Title": "Old title"},
    "start_item": {"Title": "Old title", "Artist": "Someone", "Mood": "calm"},
    "start_last_item": None,
    "start_unchanged": {"Title": "Old title", "Artist": "Someone"},
    "start_and_end": {"Title": "At the start", "Artist": "Someone"},
    "start_remove": None,
    "start_field_removed": None,
    "start_add_id3v2": {"Title": "Old title", "Artist": "Someone"},
}


def check_start(check, path, name, data, out):
    """A case with a tag at the start, without ApeTag, split_file and front_tags: the output is cut at the audio and each part compared with the file's parts."""
    import mutagen.apev2
    import mutagen.id3

    def read(tag):   # mutagen reads the tag alone, behind some junk
        with open(path, "wb") as f:
            f.write(bytes(100) + tag)
        return {k: str(v) for k, v in mutagen.apev2.APEv2(path).items()}

    kind, file, call = name.split("/")
    if call in START_REFUSED:
        check(name + " refused", out == "AG4_UNSUPPORTED", out if isinstance(out, str) else "written")
        return
    if isinstance(out, str):
        check(name + " written", False, out)
        return
    front, behind = START_FILES[file]
    audio = AUDIO[kind]
    check(name + " audio", out.count(audio) == 1 and data == front + audio + behind)
    if out.count(audio) != 1:
        return
    pre, post = out.split(audio)
    old_id3 = front.replace(START_TAG, b"")
    want = START_WANT[call]
    if call == "start_add_id3v2":
        check(name + " new ID3v2 at offset 0", pre[:3] == b"ID3" and pre.endswith(START_TAG))
        with open(path, "wb") as f:
            f.write(out)
        got = str(mutagen.id3.ID3(path)["TIT2"])
        check(name + " ID3v2 title", got == "New", got)
        tag = START_TAG
    elif file == "id3v2_start":
        check(name + " ID3v2 kept", pre.startswith(old_id3))
        tag = pre[len(old_id3):]
    elif file == "start_id3v2":
        check(name + " ID3v2 kept", pre.endswith(old_id3))
        tag = pre[:len(pre) - len(old_id3)]
    else:
        tag = pre
    if want is None:
        check(name + " tag gone", tag == b"", tag[:16])
    else:
        ok = len(tag) >= 64
        check(name + " tag present", ok)
        if ok:
            size = len(tag) - 32
            for part, block, flags in (("header", tag[:32], 0xA0000000), ("footer", tag[-32:], 0x80000000)):
                expected = b"APETAGEX" + struct.pack("<IIII", 2000, size, len(want), flags) + bytes(8)
                check(name + " " + part, block == expected, block.hex())
            got = read(tag)
            check(name + " items", got == want, "%r != %r" % (got, want))
    if call == "start_unchanged":
        check(name + " nothing written", out == data)
    if call == "start_same_length":
        check(name + " same length", len(out) == len(data) and out != data)
    old_end = {"Title": "Old title", "ARTIST": "One\0Two", "Track": "3/12", "Encoder": "Tool"}
    if call in ("start_and_end", "start_field_removed"):
        v1 = V1 if behind.endswith(V1) else b""
        end = post[:len(post) - len(v1)]
        value = "At the end" if call == "start_and_end" else "General"
        expected = dict(old_end, Title=value) if file == "start_ape" else {"Title": value}
        got = read(end)
        data_item = got.pop("Data", None)   # binary: compared as bytes
        check(name + " end items", got == expected and (data_item is not None) == (file == "start_ape"), "%r != %r" % (got, expected))
        if file == "start_ape":
            check(name + " end binary item kept", OLD[3] in end)
        if v1:
            check(name + " ID3v1", post[len(end):][:3] == b"TAG" and post[len(end) + 3:len(end) + 33] == b"General".ljust(30, b"\0")
                  and post[len(end) + 33:] == v1[33:])
    else:
        check(name + " end kept", post == behind)


# a case with a new tag around a stream or form, without ApeTag, split_file and front_tags: the output is cut at the audio, and what stands in front and behind
# is compared with what the calls ask for, all by hand

def edge_refusal(surround, call):
    """The status the case must be refused with, or None."""
    if call.startswith("second_"):
        return "AG4_UNSUPPORTED"
    if surround == "start" and call in ("add_ape", "add_both", "add_empty_ape", "add_ape1", "add_ape1_131", "add_ape1_tag_at_128", "add_ape1_non_ascii"):
        return "AG4_UNSUPPORTED"
    return "AG4_VALUE_NOT_REPRESENTABLE" if call == "add_ape1_non_ascii" else None


def check_edge(check, path, name, data, calls, out):
    import mutagen.apev2
    import mutagen.id3

    kind, file, call = name.split("/")
    variant, surround = next((v, s) for k, v in EDGE_AUDIO for s in EDGE_SURROUND if k == kind and edge_file(v, s) == file)
    refusal = edge_refusal(surround, call)
    if refusal or isinstance(out, str):
        check(name + " refusal", out == refusal, "%s != %s" % (out if isinstance(out, str) else "written", refusal))
        return
    front, behind = EDGE_SURROUND[surround]
    audio = EDGE_AUDIO[kind, variant]
    held_audio = placed(kind, audio, len(front))
    if kind == "mp4":   # the boxes begin with `ftyp`; wherever they stand, their positions fit
        audio = placed(kind, audio, out.index(b"ftyp") - 4)
    check(name + " audio", data == front + held_audio + behind and out.count(audio) == 1)
    if out.count(audio) != 1:
        return
    if call.startswith("add_empty_a") or call == "add_empty_id3v2":
        check(name + " nothing written", out == data)
    pre, post = out.split(audio)
    removed = {c[1] for c in calls if c[0] == "remove"}
    added = {family(c[1]): c[1] for c in calls if c[0] == "add"}
    held = EDGE_HELD[surround]

    def wanted(tag):
        return [(c[2], c[3]) for c in calls if c[0] in ("tag_field", "item") and family(c[1]) == tag]

    # in front: the new ID3v2 tag, then what was there and stays
    kept = b"" if "ID3V2" in removed else front
    check(name + " front kept", pre.endswith(kept), pre[-16:])
    new = pre[:len(pre) - len(kept)]
    if "ID3V2" in added and wanted("ID3V2"):
        version = ID3V2_TAGS[added["ID3V2"]]
        size = sum(b << s for b, s in zip(new[6:10], (21, 14, 7, 0)))
        check(name + " new ID3v2 at offset 0", new[:4] == b"ID3" + bytes([version]) and len(new) == 10 + size, new[:10].hex())
        with open(path, "wb") as f:
            f.write(out)
        tag = mutagen.id3.ID3(path)
        got = str(tag["TIT2"]) if "TIT2" in tag else None
        check(name + " ID3v2 title", tag.version[:2] == (2, version) and got == wanted("ID3V2")[0][1], "%r %r" % (tag.version, got))
    else:
        check(name + " nothing new in front", new == b"", new[:16])

    # behind, from the end: ID3v1, Lyrics3, APE, and nothing else
    rest = post
    if "ID3V1" in added or "ID3V1" in held - removed:
        tail, rest = rest[-128:], rest[:-128]
        if "ID3V1" in added:
            expected = bytearray(b"TAG" + bytes(124) + b"\xff")
            for field, value in wanted("ID3V1"):
                if field == "Track":
                    expected[126] = int(value)
                else:
                    at_ = {"Title": 3, "Artist": 33}[field]
                    expected[at_:at_ + 30] = value.encode("ascii").ljust(30, b"\0")
        else:
            expected = V1
        check(name + " ID3v1", tail == bytes(expected), tail.hex())
    if "lyrics3" in surround:
        block = lyrics3()
        check(name + " Lyrics3", rest.endswith(block), rest[-16:])
        rest = rest[:-len(block)]
    want = dict(wanted("APE"))
    if "APE" in added and want:
        version = 1000 if added["APE"] == "APE1" else 2000
        head = 32 if version == 2000 else 0
        ok = len(rest) >= head + 32 and rest[-32:-24] == b"APETAGEX"
        check(name + " APE footer", ok, rest[-32:])
        if not ok:
            return
        footer = struct.unpack("<IIII", rest[-24:-8])
        check(name + " APE form", footer == (version, len(rest) - head, len(want), 0x80000000 if head else 0), footer)
        if head:
            check(name + " APE header", rest[:32] == b"APETAGEX" + struct.pack("<IIII", 2000, len(rest) - 32, len(want), 0xA0000000) + bytes(8), rest[:32].hex())
        with open(path, "wb") as f:
            f.write(bytes(100) + rest)
        got = {k: str(v) for k, v in mutagen.apev2.APEv2(path).items()}
        check(name + " APE items", got == want, "%r != %r" % (got, want))
        if call == "add_ape1_131":
            check(name + " 131 bytes", len(rest) == 131, len(rest))
    else:
        old = behind[:behind.index(b"LYRICSBEGIN")] if "lyrics3" in surround else behind[:len(behind) - (128 if "ID3V1" in held else 0)]
        check(name + " end", rest == (old if "APE" in held - removed else b""), rest[:40])


def ffmpeg_md5(path):
    """The MD5 of the decoded audio, or None; of an MP4 file, whose built samples are no coded sound, that of the packets."""
    with open(path, "rb") as f:
        copy = ["-c", "copy"] if b"ftyp" in f.read(8192) else []
    result = subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-i", path, "-map", "0:a", *copy, "-f", "md5", "-"], capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 and result.stdout.startswith("MD5=") else None


def check_players(check, directory, written):
    """mutagen (every case) and FFmpeg (a sample of 16 cases per kind, the variants and surroundings in turn) on input and output."""
    import mutagen.aiff
    import mutagen.flac
    import mutagen.mp4
    import mutagen.wave

    opener = {"flac": mutagen.flac.FLAC, "wav": mutagen.wave.WAVE, "aiff": mutagen.aiff.AIFF, "mp4": mutagen.mp4.MP4}
    path = os.path.join(directory, "player")
    unread = collections.OrderedDict()

    def info(kind, data):
        with open(path, "wb") as f:
            f.write(data)
        try:
            i = opener[kind](path).info
        except Exception as e:   # mutagen raises many types
            return repr(e)
        return (i.length, i.sample_rate)

    for name, kind, data, out in written:
        file = name.split("/")[1]
        if file.startswith(("rifx_", "rf64_", "bw64_")):
            continue   # mutagen.wave knows RIFF alone
        before = info(kind, data)
        if isinstance(before, str):
            unread[kind + "/" + file] = before
            continue
        if kind == "mp4" and out[:3] == b"ID3":
            continue   # mutagen.mp4 opens no file with a tag in front
        after = info(kind, out)
        check(name + " mutagen", after == before and before[1] == (44100 if kind in ("flac", "mp4") else 8000), "%r != %r" % (after, before))
    for file, error in unread.items():
        print("note: mutagen does not read the input %s: %s" % (file, error))

    sample = []
    for kind in EDGE_KINDS:
        groups = collections.OrderedDict()
        for case in written:
            if case[1] == kind and case[2] != case[3]:
                groups.setdefault(case[0].split("/")[1], []).append(case)
        chosen, turn = [], 0
        while len(chosen) < 16 and any(groups.values()):
            for i, group in enumerate(groups.values()):
                if group and len(chosen) < 16:
                    chosen.append(group.pop((turn * 3 + i) % len(group)))
            turn += 1
        sample += chosen
    paths = {}
    bare = [("%s/%s/bare" % (k, edge_file(v, "none")), k, audio, audio) for (k, v), audio in EDGE_AUDIO.items()]
    for name, kind, data, out in bare + sample:
        for blob in (data, out):
            if blob not in paths:
                paths[blob] = os.path.join(directory, "ffmpeg%d" % len(paths))
                with open(paths[blob], "wb") as f:
                    f.write(blob)
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        md5 = dict(zip(paths, pool.map(ffmpeg_md5, paths.values())))
    for name, kind, data, out in bare:
        if md5[data] is None:
            print("note: FFmpeg does not read the built file %s" % name)
    for name, kind, data, out in sample:
        if md5[data] is None:
            print("note: FFmpeg does not read the input of %s" % name)
        else:
            check(name + " FFmpeg", md5[out] == md5[data], "%r != %r" % (md5[out], md5[data]))


def check_built(check):
    """The built files say what they are meant to say, by the parsers of the FLAC and RIFF references."""
    for (kind, variant), audio in EDGE_AUDIO.items():
        name = "built %s %s" % (kind, variant)
        check(name + " size", len(audio) < 2048, len(audio))
        if kind == "mp4":
            check(name, [b[0] for b in mp4_boxes(audio, 0, len(audio))] == [b"ftyp"] + ([b"free", b"mdat", b"moov"] if variant else [b"moov", b"mdat"]) and moved_mp4(audio, 9) != audio)
            continue
        if kind == "flac":
            got = flac_reference.analyze_data(audio)
            check(name, not got["problems"] and got["samples"] == 384 and got["behind"] == 0, got["problems"])
            continue
        form = audio[:-len(FOREIGN)] if variant == "foreign" else audio
        got = riff_reference.analyze_data(audio)
        check(name, got["rate"] == 8000 and got["frames"] == (99 if variant == "odd" else 100), got)
        size = struct.unpack(">I" if form[:4] in (b"RIFX", b"FORM") else "<I", form[4:8])[0]
        if variant in ("rf64", "bw64"):
            size = struct.unpack("<Q", form[20:28])[0] if size == 0xFFFFFFFF else None
        check(name + " form size", size == len(form) - 8, size)
        if variant == "odd":
            check(name + " no pad byte", len(form) & 1 == 1)


def selftest():
    import mutagen.apev2
    import mutagen.id3
    import mutagen.monkeysaudio
    import mutagen.wavpack
    failures, count = [], 0

    def check(name, ok, detail=""):
        nonlocal count
        count += 1
        if not ok:
            failures.append(name)
            print("FAIL %s %s" % (name, detail))

    opener = {"ape": mutagen.monkeysaudio.MonkeysAudio, "wavpack": mutagen.wavpack.WavPack}
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "file")
        check_built(check)
        written = []   # FLAC, WAV and AIFF: (name, kind, input, output)
        for name, kind, data, calls, out in cases():
            if kind in EDGE_KINDS:
                check_edge(check, path, name, data, calls, out)
                if not isinstance(out, str):
                    written.append((name, kind, data, out))
                continue
            audio = AUDIO[kind]
            if name.split("/")[1] in START_FILES:
                check_start(check, path, name, data, out)
                continue
            if isinstance(out, str):
                check(name, "empty" in name or "long" in name or "ape_v1" in name or "non_ascii" in name, out)
                continue
            before, after = split_file(data, kind), split_file(out, kind)
            added = next((c[1] for c in calls if c[0] == "add" and c[1] in ID3V2_TAGS), None)
            title = next((c[3] for c in calls if c[0] == "tag_field" and c[1] == added and c[2] == "Title"), None)
            if title is None:
                check(name + " audio", before.audio == after.audio == AUDIO[kind] and before.front == after.front)
            else:
                check(name + " audio", before.audio == after.audio == AUDIO[kind] and before.front == b"" and after.front[:3] == b"ID3")
            if kind in AAC_KINDS:
                sizes = [aac_reference.analyze(x).get("audio_size") for x in (data, out)]
                check(name + " audio length", sizes == [len(AUDIO[kind])] * 2, sizes)
            if added and title is None:
                check(name + " nothing written", out == data)
            order = [t[0] for t in after.tags]
            check(name + " order", order == [k for k in ("APE", "LYRICS3", "ID3V1") if k in order], order)
            ape = next((t[1] for t in after.tags if t[0] == "APE"), None)
            if ape is not None and any(c[0] == "add" and c[1] == "APE1" for c in calls):
                # version 1000, no header, all flags 0; mutagen reads the tag alone (it does not look behind every Lyrics3 tag, A8)
                v1 = at.parse_tag(ape)
                check(name + " v1 form", (v1["version"], v1["header"], v1["footer_flags"]) == (1000, False, 0) and len(ape) == struct.unpack("<I", ape[-20:-16])[0]
                      and all(f == 0 for _, f, _ in v1["items"]), v1)
                check(name + " sorted", [len(k) + len(v) for k, _, v in v1["items"]] == sorted(len(k) + len(v) for k, _, v in v1["items"]))
                with open(path, "wb") as f:
                    f.write(audio + ape)
                alone = mutagen.apev2.APEv2(path)
                want = {(c[2]): c[3] for c in calls if c[0] in ("tag_field", "item") and c[1] == "APE"}
                got = {k: str(alone[k]) if k in alone else None for k in want}
                check(name + " v1 fields", got == want, "%r != %r" % (got, want))
            with open(path, "wb") as f:
                f.write(out)
            if title is not None:
                v2 = mutagen.id3.ID3(path)
                got = str(v2["TIT2"]) if "TIT2" in v2 else None
                check(name + " ID3v2 title", v2.version[:2] == (2, ID3V2_TAGS[added]) and got == title, "%r %r != %r" % (v2.version, got, title))
            if "LYRICS3" in order:
                continue   # mutagen 1.48.1 does not look behind every Lyrics3 tag (A8)
            if after.front or kind not in opener:   # mutagen opens no Monkey's Audio file behind an ID3v2 tag, and no APE tag through its AAC or MP3 type: the tag alone
                try:
                    tags = mutagen.apev2.APEv2(path)
                except mutagen.apev2.APENoHeaderError:
                    tags = None
            else:
                tags = opener[kind](path).tags
            check(name + " tag found", (tags is not None and len(tags) > 0) == (ape is not None))
            if ape is None:
                continue
            for c in calls:
                field, value = (c[2], c[3]) if c[0] == "tag_field" and c[1] == "APE" else (c[1], c[2]) if c[0] == "field" else (None, None)
                if field is None or field in PARTS or (field == "Year" and any(x[1] == "Date" for x in calls)):
                    continue
                got = next((str(tags[k]) for k in FIELD_KEYS[field] if k in tags), None)
                check(name + " " + field, got == value, "%r != %r" % (got, value))
            if "field_many" in name:
                check(name + " Track", str(tags["Track"]) == "5/9", str(tags["Track"]))
        check_players(check, d, written)
    print("%d checks, %d failed" % (count, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    if "--selftest" in sys.argv[1:]:
        sys.exit(selftest())
    if "--vectors" in sys.argv[1:]:
        sys.stdout.reconfigure(newline="\n")
        sys.exit(vectors())
    print("usage: around_audio_reference.py --selftest | --vectors", file=sys.stderr)
    sys.exit(2)
