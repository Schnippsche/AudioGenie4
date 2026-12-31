"""Writing the tags of ASF files (step 10, docs/formats/asf-write.md, G1 to G13), once more and apart from src/: written from the
Microsoft ASF specification (docs/formats/asf-sources.md) over the reader of asf_reference.py.

  py -3.11 -I tools/check/asf_write_reference.py --vectors          writes tests/data/asf_write/vectors.txt
  python3 -I tools/check/asf_write_reference.py --selftest [files]  (WSL) the results against FFmpeg, mutagen and ExifTool; files: ASF files, read only

plan_asf(data, changes, padding, rebuild) -> (mode, the new file), or Refused.  The changes, one after the other, separated by ';', their parts by '|':
  text|O|key|language|value     the first attribute of this name (of the whole file; in that language, or in any where it is empty), else a new one
  bytes|O|key|value in hex      the same as a byte array
  append|O|n|value              a further attribute with the name of the n-th one
  replace|O|n|value             the n-th attribute (counted in the original, from 0)
  remove|O|n
  field|O|field|value           a general field; no value: removed
  pic|O|type|description|image|zeros    a picture: an image of tests/data/images with zero bytes behind it
  rmpic|O|k                     the k-th WM/Picture as the changes so far leave them
  rmtag|O
O: C Content Description, E Extended Content Description, M Metadata, L Metadata Library: the first one of the file, or a new one.  In a value x*500 stands
for 500 times 'x'.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import asf_reference as ref  # noqa: E402

MAX_PADDING = 16 * 1024 * 1024
KINDS = {"C": "ContentDescription", "E": "ExtendedContentDescription", "M": "Metadata", "L": "MetadataLibrary"}
OF_GUID = {ref.NAME_TO_GUID[v]: k for k, v in KINDS.items()}
PADDING, EXTENSION, FILE, LANGUAGES = (ref.NAME_TO_GUID[n] for n in ("Padding", "HeaderExtension", "FileProperties", "LanguageList"))
CONTENT = ("Title", "Author", "Copyright", "Description", "Rating")
STRING, BYTES, BOOL, DWORD, QWORD, WORD, GUID = range(7)
# the types of the "Attribute List" of the Windows Media Format SDK (learn.microsoft.com, read on 2026-12-26) for the attributes a file stores; else a text
TYPES = {BOOL: ("IsVBR", "WM/IsCompilation", "WM/MediaIsDelay", "WM/MediaIsFinale", "WM/MediaIsLive", "WM/MediaIsPremiere", "WM/MediaIsRepeat", "WM/MediaIsSAP", "WM/MediaIsStereo",
                "WM/MediaIsSubtitled", "WM/MediaIsTape", "WM/VideoClosedCaptioning"),
         DWORD: ("AverageLevel", "PeakValue", "WM/PeakBitrate", "WM/SharedUserRating", "WM/VideoFrameRate", "WM/VideoHeight", "WM/VideoWidth", "WM/WMADRCAverageReference",
                 "WM/WMADRCAverageTarget", "WM/WMADRCPeakReference", "WM/WMADRCPeakTarget"),
         QWORD: ("WM/ASFPacketCount", "WM/ASFSecurityObjectsSize", "WM/EncodingTime"),
         GUID: ("WM/MediaClassPrimaryID", "WM/MediaClassSecondaryID", "WM/WMCollectionGroupID", "WM/WMCollectionID", "WM/WMContentID"),
         BYTES: ("WM/ContainerFormat", "WM/Lyrics_Synchronised", "WM/MCDI", "WM/Picture", "WM/StreamTypeInfo", "WM/Text", "WM/UserWebURL")}
TYPE_OF = {name: t for t, names in TYPES.items() for name in names}
FIELDS = {"Title": ("Title",), "Artist": ("Author",), "Album": ("WM/AlbumTitle",), "AlbumArtist": ("WM/AlbumArtist",), "Composer": ("WM/Composer",),
          "Genre": ("WM/Genre", "WM/GenreID"), "Year": ("WM/Year",), "Date": ("WM/Year",), "Track": ("WM/TrackNumber", "WM/Track"), "TrackTotal": ("WM/TrackNumber", "WM/Track"),
          "Disc": ("WM/PartOfSet",), "DiscTotal": ("WM/PartOfSet",), "Comment": ("Description",), "Lyrics": ("WM/Lyrics",), "Copyright": ("Copyright",),
          "Encoder": ("WM/EncodingSettings", "WM/ToolName"), "Bpm": ("WM/BeatsPerMinute",), "Isrc": ("WM/ISRC",), "Rating": ("WM/SharedUserRating",),
          "Compilation": ("WM/IsCompilation",), "ReplayGainTrack": ("REPLAYGAIN_TRACK_GAIN",), "ReplayGainAlbum": ("REPLAYGAIN_ALBUM_GAIN",)}


class Refused(Exception):
    def __init__(self, status, why):
        super().__init__(status, why)
        self.status, self.why = status, why


def wide(s):
    return s.encode("utf-16-le") + b"\0\0"


def text_of(raw):
    return raw[:len(raw) & ~1].decode("utf-16-le", "replace").rstrip("\0")


def obj(guid, payload):
    return ref.uuid.UUID(guid).bytes_le + struct.pack("<Q", 24 + len(payload)) + payload


# ------------------------------------------------------------------ the attribute objects

class Record:
    def __init__(self, name, typ, value, stream=0, index=0, raw=None, name_raw=None):
        self.name, self.typ, self.value, self.stream, self.index, self.raw = name, typ, value, stream, index, raw
        self.name_raw = wide(name) if name_raw is None else name_raw

    def set(self, typ, value):
        if (typ, value) != (self.typ, self.value):
            self.typ, self.value, self.raw = typ, value, None

    def bytes(self, which):
        if self.raw is not None:
            return self.raw
        if len(self.name_raw) > 0xFFFF:
            raise Refused("AG4_VALUE_TOO_LARGE", "the length of a name has 16 bits")
        if which == "E":
            return struct.pack("<H", len(self.name_raw)) + self.name_raw + struct.pack("<HH", self.typ, len(self.value)) + self.value
        return struct.pack("<HHHHI", self.index, self.stream, len(self.name_raw), self.typ, len(self.value)) + self.name_raw + self.value


def fits(which, value):
    if which != "L" and len(value) > 0xFFFF:
        raise Refused("AG4_VALUE_TOO_LARGE", "a value has at most 65,535 bytes here: the Metadata Library takes a longer one")
    return value


def encoded(which, name, text, old):
    """The type and the bytes of a text value: an existing attribute keeps its type and width, a new one has the type of Microsoft's list."""
    typ = old.typ if old else TYPE_OF.get(name, STRING)
    if typ == GUID and not old and which != "L":
        typ = STRING   # the type exists in the Metadata Library only
    if typ == STRING:
        return STRING, fits(which, wide(text))
    if typ == GUID:
        if not re.fullmatch(r"[0-9A-Fa-f]{8}(-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}", text):
            raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "no GUID")
        return GUID, ref.uuid.UUID(text).bytes_le
    width = {BOOL: 4 if which == "E" else 2, DWORD: 4, QWORD: 8, WORD: 2}.get(typ)
    if old and width:
        width = len(old.value) if len(old.value) in ((2, 4) if typ == BOOL else (width,)) else None   # what no reader takes for a number
    if not width or not re.fullmatch(r"[0-9]+", text) or int(text) >= 1 << (8 * width) or (typ == BOOL and int(text) > 1):
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "the attribute holds another type")
    return typ, int(text).to_bytes(width, "little")


def read_object(which, payload):
    """The records of an object and what stands behind them."""
    if which == "C":
        if len(payload) < 10:
            raise Refused("AG4_UNSUPPORTED", "damaged")
        lens, at, out = struct.unpack_from("<5H", payload), 10, []
        for name, n in zip(CONTENT, lens):
            if at + n > len(payload):
                raise Refused("AG4_UNSUPPORTED", "damaged")
            if n:
                out.append(Record(name, STRING, payload[at:at + n]))
            at += n
        return out, payload[at:]
    if len(payload) < 2:
        raise Refused("AG4_UNSUPPORTED", "damaged")
    out, at = [], 2
    for _ in range(struct.unpack_from("<H", payload)[0]):
        start = at
        try:
            if which == "E":
                n = struct.unpack_from("<H", payload, at)[0]
                name = payload[at + 2:at + 2 + n]
                typ, size = struct.unpack_from("<HH", payload, at + 2 + n)
                index = stream = 0
                at += 6 + n
            else:
                index, stream, n, typ, size = struct.unpack_from("<HHHHI", payload, at)
                name = payload[at + 12:at + 12 + n]
                at += 12 + n
        except struct.error:
            raise Refused("AG4_UNSUPPORTED", "damaged") from None
        if at + size > len(payload):
            raise Refused("AG4_UNSUPPORTED", "damaged")
        out.append(Record(text_of(name), typ, payload[at:at + size], stream, index, payload[start:at + size], name))
        at += size
    return out, payload[at:]


def read_some(payload):
    """The records of a Metadata Library Object as far as they are whole."""
    for n in range(struct.unpack_from("<H", payload)[0] if len(payload) >= 2 else 0, 0, -1):
        try:
            return read_object("L", struct.pack("<H", n) + payload[2:])[0]
        except Refused:
            pass
    return []


def object_bytes(which, records, behind):
    if which == "C":
        values = [next((r.value for r in records if r.name == name), b"") for name in CONTENT]
        payload = struct.pack("<5H", *map(len, values)) + b"".join(values)
    else:
        if len(records) > 0xFFFF:
            raise Refused("AG4_LIMIT_EXCEEDED", "the number of attributes has 16 bits")
        payload = struct.pack("<H", len(records)) + b"".join(r.bytes(which) for r in records)
    return obj(ref.NAME_TO_GUID[KINDS[which]], payload + behind)


def value_of(text):
    m = re.fullmatch(r"(.)\*(\d+)", text)
    return m.group(1) * int(m.group(2)) if m else text


def hex_of(text):
    m = re.fullmatch(r"(..)\*(\d+)", text)
    return m.group(1) * int(m.group(2)) if m else text


def shown(r):
    """A value as the pair of numbers of a track or a disc; None where it is none."""
    return text_of(r.value) if r.typ == STRING else str(int.from_bytes(r.value, "little")) if r.typ in (BOOL, DWORD, QWORD, WORD) else None


def set_field(which, records, field, value):
    names = FIELDS.get(field)
    if not names or (which == "C") != (names[0] in CONTENT) and which == "C":
        raise Refused("AG4_UNSUPPORTED", "the field has no place in this tag")
    if field == "Compilation" and value not in (None, "", "0", "1"):
        raise Refused("AG4_VALUE_NOT_REPRESENTABLE", "0 or 1")
    held = [r for r in records if r.name in names and r.stream == 0]
    if field.startswith("ReplayGain"):   # programs write these names in capitals and in small letters
        held = [r for r in records if r.name.upper() == names[0] and r.stream == 0]
        names = (held[0].name,) if held else names
    if field in ("Genre", "Track", "TrackTotal"):   # WM/GenreID and WM/Track are read, not written
        name = names[0]
    else:
        name = next((n for n in names if any(r.name == n for r in held)), names[0])
    old = next((r for r in held if r.name == name), None)
    if field in ("Track", "TrackTotal", "Disc", "DiscTotal"):
        stored = shown(old) if old else ""
        if not old and held:   # WM/Track counts from 0
            stored = shown(held[0]) or ""
            if re.fullmatch(r"[0-9]{1,9}", stored):
                stored = str(int(stored) + 1)
        number, _, total = (stored or "").partition("/")
        if field in ("Track", "Disc"):
            number, slash, behind = (value or "").partition("/")
            total = behind if slash else total
        else:
            if not value and not total:
                return   # there is none
            total = value or ""
        value = number + ("/" + total if total else "")
        typ_value = (old.typ, old.value) if old and stored == value else None
        if typ_value is None and value:
            keeps = old and not (old.typ in (BOOL, DWORD, QWORD, WORD) and not re.fullmatch(r"[0-9]+", value))   # a number becomes a text for "n/total"
            typ_value = encoded(which, name, value, old if keeps else None)
    else:
        typ_value = encoded(which, name, value, old) if value else None
    if not value:
        for r in held:
            records.remove(r)
        return
    if old:
        old.set(*typ_value)
    else:
        old = Record(name, *typ_value)
        records.append(old)
    for r in held:
        if r is not old:
            records.remove(r)


def picture_value(typ, description, image, zeros):
    mime = "image/png" if image.endswith(".png") else "image/jpeg"
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "images", image), "rb") as f:
        data = f.read() + bytes(zeros)
    return struct.pack("<BI", typ, len(data)) + wide(mime) + wide(description) + data


def apply(which, records, ops, languages, has_list):
    original, known_before = list(records), len(languages)
    for op in ops:
        kind, args = op[0], op[2:]
        if kind in ("text", "bytes"):
            key, language = args[0], args[1] if kind == "text" else ""
            if which == "C" and (key not in CONTENT or language or kind == "bytes") or not key or language and which != "L":
                raise Refused("AG4_INVALID_ARGUMENT", "no such attribute in this tag")
            index = 0
            if language:
                known = [x.lower() for x in languages]
                if language.lower() not in known:
                    if not has_list:
                        raise Refused("AG4_UNSUPPORTED", "the file has no Language List")
                    languages.append(language)
                    known.append(language.lower())
                index = known.index(language.lower())
            old = next((r for r in records if r.name == key and r.stream == 0 and
                        (not language or r.index < len(languages) and languages[r.index].lower() == language.lower())), None)
            typ_value = (BYTES, fits(which, bytes.fromhex(hex_of(args[1])))) if kind == "bytes" else encoded(which, key, value_of(args[2]), old)
            if old:
                old.set(*typ_value)
            else:
                records.append(Record(key, *typ_value, index=index))
        elif kind == "append":
            r = original[int(args[0])]
            if which == "C" or r.typ != STRING:
                raise Refused("AG4_UNSUPPORTED", "no further value")
            last = max(i for i, x in enumerate(records) if x.name == r.name and x.stream == r.stream and x.index == r.index)
            records.insert(last + 1, Record(r.name, STRING, fits(which, wide(value_of(args[1]))), r.stream, r.index, name_raw=r.name_raw))
        elif kind == "replace":
            r = original[int(args[0])]
            r.set(*encoded(which, r.name, value_of(args[1]), r))
        elif kind == "remove":
            records.remove(original[int(args[0])])
        elif kind == "field":
            set_field(which, records, args[0], value_of(args[1]))
        elif kind == "pic":
            if which == "C":
                raise Refused("AG4_UNSUPPORTED", "no place for a picture")
            records.append(Record("WM/Picture", BYTES, fits(which, picture_value(int(args[0]), args[1], args[2], int(args[3])))))
        elif kind == "rmpic":
            records.remove([r for r in records if r.name == "WM/Picture"][int(args[0])])
        else:
            raise ValueError(op)
    while len(languages) > known_before and all(r.index != len(languages) - 1 for r in records):
        languages.pop()   # the attribute that brought it went again


# ------------------------------------------------------------------ the layout

class Box:
    """A run of objects: the header behind its 30 bytes, or the data of a Header Extension Object."""

    def __init__(self, data, begin, end):
        self.begin, self.end = begin, end
        problems = []
        self.objects = ref.walk_objects(data, begin, end, problems, "")
        self.whole = not problems
        if problems and self.objects and (struct.unpack_from("<Q", data, self.objects[-1][1] + 16)[0] != self.objects[-1][2] or self.objects[-1][2] < 24):
            self.objects.pop()   # the one that does not fit


def plan_asf(data, changes, padding=4096, rebuild=False):
    start = 0
    if data[:3] == b"ID3":
        start = 10 + (data[6] << 21 | data[7] << 14 | data[8] << 7 | data[9]) + (10 if data[5] & 0x10 else 0)
    size, count = struct.unpack_from("<QI", data, start + 16)
    top = Box(data, start + 30, start + size)
    boxes, extensions = [top], []
    for g, p, n in top.objects:
        if g == EXTENSION and n >= 46:
            b = Box(data, p + 46, min(p + n, p + 46 + struct.unpack_from("<I", data, p + 42)[0]))
            boxes.append(b)
            extensions.append((p, b))
    everything = sorted((o for b in boxes for o in b.objects), key=lambda o: o[1])

    listed = next((o for _, b in extensions for o in b.objects if o[0] == LANGUAGES), None)
    languages = []
    if listed:
        at = listed[1] + 26
        for _ in range(struct.unpack_from("<H", data, listed[1] + 24)[0]):
            languages.append(text_of(data[at + 1:at + 1 + data[at]]))
            at += 1 + data[at]
        if at != listed[1] + listed[2]:
            listed = None   # its end is not where its count says: a new entry has no safe place
    known = len(languages)
    # a new entry must not become the language of an attribute or a stream that names a place behind the end of the list
    used = [r.index for g, p, n in everything if OF_GUID.get(g) == "L" for r in read_some(data[p + 24:p + n])]
    used += [struct.unpack_from("<H", data, p + 74)[0] for g, p, n in everything if g == ref.NAME_TO_GUID["ExtendedStreamProperties"] and n >= 76]
    if any(i >= known for i in used):
        listed = None

    ops = {}
    for c in changes.split(";"):
        parts = c.split("|")
        ops.setdefault(parts[1], []).append(parts)
    new_bytes, fresh = {}, {}   # of an object by its position; of a new one
    for which in "CEML":
        if which not in ops:
            continue
        old = next((o for o in everything if OF_GUID.get(o[0]) == which), None)
        if ops[which][-1][0] == "rmtag":
            new_bytes[old[1]] = b""
            continue
        records, behind = read_object(which, data[old[1] + 24:old[1] + old[2]]) if old else ([], b"")
        apply(which, records, ops[which], languages, listed is not None)
        made = object_bytes(which, records, behind) if records else b""
        if old:
            if made != data[old[1]:old[1] + old[2]]:
                new_bytes[old[1]] = made
        elif made:
            fresh[which] = made
    if len(languages) > known:
        g, p, n = listed
        if len(languages) > 0xFFFF or any(len(wide(x)) > 255 for x in languages[known:]):
            raise Refused("AG4_VALUE_TOO_LARGE", "the length of a language has 8 bits")
        new_bytes[p] = obj(LANGUAGES, struct.pack("<H", len(languages)) + data[p + 26:p + n] + b"".join(bytes([len(wide(x))]) + wide(x) for x in languages[known:]))

    if not new_bytes and not fresh:
        return "none", data

    behind = {id(top): [fresh[k] for k in "CE" if k in fresh]}
    inner = [fresh[k] for k in "ML" if k in fresh]
    if inner and extensions:
        behind[id(extensions[0][1])] = inner
    elif inner:
        kids = b"".join(inner)
        behind[id(top)].append(obj(EXTENSION, ref.uuid.UUID(ref.RESERVED_1).bytes_le + struct.pack("<HI", 6, len(kids)) + kids))

    windows = []   # begin, end, the new objects, how many objects there were, the box
    for b in boxes:
        more = behind.get(id(b), [])
        if more and not b.whole:
            raise Refused("AG4_UNSUPPORTED", "the objects do not fill the header: a new one behind them would not be found")
        run, runs = [], []
        for o in b.objects:
            if o[0] in OF_GUID or o[0] == PADDING or o[1] in new_bytes:
                run.append(o)
            elif run:
                runs.append(run)
                run = []
        if run:
            runs.append(run)
        if more and not (runs and runs[-1][-1][1] + runs[-1][-1][2] == b.end):
            runs.append([])
        for i, r in enumerate(runs):
            mine = more if i == len(runs) - 1 else []
            if not mine and not any(o[1] in new_bytes for o in r):
                continue
            kept = [new_bytes.get(p, data[p:p + n]) for g, p, n in r if g != PADDING]
            windows.append((r[0][1] if r else b.end, r[-1][1] + r[-1][2] if r else b.end, [x for x in kept if x] + mine, len(r), b))
    windows.sort(key=lambda w: (w[0], w[1], w[4] is top))   # a new object at the end of an extension comes before what follows it

    def padded(room):
        return [obj(PADDING, bytes(room - 24))] if room else []

    rests = [e - a - sum(map(len, objects)) for a, e, objects, _, _ in windows]
    mode = "in-place" if not rebuild and all(r == 0 or 24 <= r <= 24 + MAX_PADDING for r in rests) else "rebuild"
    out, at, grown, more_objects = [], 0, {id(b): 0 for b in boxes}, 0
    for (a, e, objects, n, b), rest in zip(windows, rests):
        objects = objects + padded(rest if mode == "in-place" else 24 + padding if padding else 0)
        made = b"".join(objects)
        out += [data[at:a], made]
        at = e
        grown[id(b)] += len(made) - (e - a)
        if b is top:
            more_objects += len(objects) - n
    new = bytearray(b"".join(out) + data[at:])

    # the fields that follow; what stands in front of a field has moved it
    def moved(p):
        return p + sum(len(x) - (w[1] - w[0]) for x, w in zip(out[1::2], windows) if w[1] <= p)

    everywhere = sum(grown.values())
    struct.pack_into("<QI", new, start + 16, size + everywhere, min(max(0, count + more_objects), 0xFFFFFFFF))
    for p, b in extensions:
        g = grown[id(b)]
        n, inside = struct.unpack_from("<Q", data, p + 16)[0], struct.unpack_from("<I", data, p + 42)[0]
        if inside + g > 0xFFFFFFFF:
            raise Refused("AG4_LIMIT_EXCEEDED", "the size of the Header Extension Object has 32 bits")
        struct.pack_into("<Q", new, moved(p) + 16, n + g)
        struct.pack_into("<I", new, moved(p) + 42, inside + g)
    if len(new) != len(data):
        f = next((o for o in everything if o[0] == FILE and o[2] >= 104), None)
        if f and not data[f[1] + 88] & 1:
            struct.pack_into("<Q", new, moved(f[1]) + 40, len(new))
    return mode, bytes(new)


# ------------------------------------------------------------------ the files of the vectors

def record(which, name, typ, value, stream=0, index=0):
    return Record(name, typ, value if isinstance(value, bytes) else wide(value), stream, index).bytes(which)


def tag(which, *records, behind=b""):
    return obj(ref.NAME_TO_GUID[KINDS[which]], struct.pack("<H", len(records)) + b"".join(records) + behind)


def content(*texts, behind=b""):
    values = [wide(t) if t else b"" for t in texts]
    return obj(ref.NAME_TO_GUID["ContentDescription"], struct.pack("<5H", *map(len, values)) + b"".join(values) + behind)


def languages(*names):
    return obj(LANGUAGES, struct.pack("<H", len(names)) + b"".join(bytes([len(wide(n))]) + wide(n) for n in names))


def extension(*objects, less=0):
    kids = b"".join(objects)
    return obj(EXTENSION, ref.uuid.UUID(ref.RESERVED_1).bytes_le + struct.pack("<HI", 6, len(kids) - less) + kids)


def pad(n):
    return obj(PADDING, bytes(n))


FILE_ID = bytes(range(16))
STREAM = obj(ref.NAME_TO_GUID["StreamProperties"],
             ref.uuid.UUID("F8699E40-5B4D-11CF-A8FD-00805F5C442B").bytes_le + ref.uuid.UUID("20FB5700-5B55-11CF-A8FD-00805F5C442B").bytes_le +
             struct.pack("<QIIHI", 0, 28, 0, 1, 0) + struct.pack("<HHIIHHH", 0x161, 2, 44100, 16000, 743, 16, 10) + bytes(10))
CODECS = obj(ref.NAME_TO_GUID["CodecList"], ref.uuid.UUID("86D15241-311D-11D0-A3A4-00A0C90348F6").bytes_le + struct.pack("<I", 0))
FILE_PROPERTIES = "the File Properties Object"   # its size field is known at the end


def asf(*objects, broadcast=False, count=0, front=b"", behind=b"", broken=b""):
    packets = 2
    data = ref.uuid.UUID(ref.NAME_TO_GUID["Data"]).bytes_le + struct.pack("<Q", 0 if broadcast else 50 + packets * 64) + FILE_ID + struct.pack("<QH", packets, 0x101)
    data += bytes((i * 37 + 11) & 0xFF for i in range(packets * 64))
    header = b"".join(bytes(104) if o is FILE_PROPERTIES else o for o in objects) + broken
    size = len(front) + 30 + len(header) + len(data) + len(behind)
    properties = obj(FILE, FILE_ID + struct.pack("<QQQQQQIIII", size, 0, packets, 131000000, 100000000, 3100, 1 if broadcast else 2, 64, 64, 128000))
    header = b"".join(properties if o is FILE_PROPERTIES else o for o in objects) + broken
    head = ref.uuid.UUID(ref.NAME_TO_GUID["Header"]).bytes_le + struct.pack("<QIBB", 30 + len(header), len(objects) + count, 1, 2)
    return front + head + header + data + behind


def inputs():
    f = FILE_PROPERTIES
    one = struct.pack("<I", 1)
    title = content("Title", "Artist", "", "Comment", "")
    album = tag("E", record("E", "WM/AlbumTitle", STRING, "Album"), record("E", "IsVBR", BOOL, one), record("E", "WM/Track", DWORD, struct.pack("<I", 2)),
                record("E", "WM/GenreID", STRING, "(17)"), record("E", "Mine", 9, b"abc"), record("E", "WM/AlbumTitle", STRING, "Second"))
    vbr = tag("M", record("M", "IsVBR", BOOL, b"\1\0", 1), record("M", "Same", STRING, "of stream 1", 1), record("M", "Same", STRING, "of the file"))
    library = tag("L", record("L", "WM/Genre", STRING, "Rock", 0, 1), record("L", "WM/Genre", STRING, "Pop", 0, 0), record("L", "WM/MediaClassPrimaryID", GUID, bytes(range(16))),
                  record("L", "WM/Picture", BYTES, picture_value(3, "front", "grey.png", 0)))
    word = lambda w: obj(ref.NAME_TO_GUID[w], struct.pack("<I", 4) + b"abcd")   # noqa: E731
    return {
        "plain": asf(f, extension(), STREAM),
        "windows": asf(f, extension(languages("en-us", "de-de"), vbr, pad(200)), STREAM, title, CODECS, album),
        "room": asf(f, extension(library, languages("en-us", "de-de"), pad(100)), title, album, pad(300), STREAM),
        "rooms": asf(f, extension(), pad(40), title, pad(10), pad(0), album, STREAM, pad(500)),
        "pairs": asf(f, extension(), STREAM, tag("E", record("E", "WM/TrackNumber", STRING, "3/12"), record("E", "WM/PartOfSet", DWORD, struct.pack("<I", 1)),
                                                 record("E", "WM/ToolName", STRING, "tool"), record("E", "WM/Year", STRING, "1999"), record("E", "WM/Year", STRING, "2001"),
                                                 record("E", "WM/BeatsPerMinute", WORD, b"\x80\0"), record("E", "WM/Bytes", BYTES, b"abc"))),
        "no_extension": asf(f, STREAM, title),
        "unfinished": asf(f, extension(), STREAM, title, broadcast=True),
        "wrong_count": asf(f, extension(vbr, less=0) + b"", STREAM, title, count=3),
        "wrong_inner": asf(f, extension(vbr, pad(30), less=54), STREAM, title),
        "damaged": asf(f, extension(), STREAM, title, obj(ref.NAME_TO_GUID["ExtendedContentDescription"], b"\5\0xxxx")),
        "behind": asf(f, extension(), STREAM, content("Title", "", "", "", "", behind=b"tail"), tag("E", record("E", "A", STRING, "b"), behind=b"more")),
        "broken_end": asf(f, extension(), title, STREAM, broken=ref.uuid.UUID(PADDING).bytes_le + struct.pack("<Q", 5000) + bytes(8)),
        "short_end": asf(f, extension(), title, STREAM, broken=bytes(7)),
        "id3": asf(f, extension(), STREAM, title, front=b"ID3\3\0\0\0\0\0\x0a" + bytes(10)),
        "protected": asf(f, extension(), STREAM, word("ContentEncryption"), title, word("DigitalSignature")),
        "two": asf(f, extension(tag("M", record("M", "A", STRING, "b"))), extension(languages("fr"), library), STREAM, title, content("Other", "", "", "", ""), album, album),
        "two_ends": asf(f, STREAM, extension(CODECS)),
        "no_languages": asf(f, extension(languages(), tag("L", record("L", "Mood", STRING, "a", 0, 0))), STREAM),
        "language_past_the_end": asf(f, extension(languages("en"), tag("L", record("L", "Mood", STRING, "a", 0, 0), record("L", "Mood", STRING, "b", 0, 1))), STREAM),
        "stream_past_the_end": asf(f, extension(languages("en"), obj(ref.NAME_TO_GUID["ExtendedStreamProperties"], bytes(48) + struct.pack("<HHQHH", 1, 1, 0, 0, 0))), STREAM),
        "empty_list": asf(f, extension(languages()), STREAM),
        "widths": asf(f, extension(), STREAM, tag("E", record("E", "WM/SharedUserRating", DWORD, b"\1\0"), record("E", "IsVBR", BOOL, b"\1\0"), record("E", "Odd", BOOL, b"\1"),
                                                  record("E", "WM/TrackNumber", BYTES, b"abc"), record("E", "WM/PartOfSet", STRING, "/3"))),
        "in_the_header": asf(f, STREAM, library, vbr, extension(pad(50))),
    }


CASES = """
plain: text|C|Title||New; text|E|WM/AlbumTitle||New; text|M|Mood||calm; text|L|Mood||calm; field|C|Title|x;field|E|Album|y;field|L|Genre|z
plain: pic|E|3|front|grey.png|0; pic|L|3|front|baseline.jpg|70000; pic|E|3||baseline.jpg|70000; pic|M|4||baseline.jpg|0;rmpic|M|0; text|C|Mood||x; text|M|A|de|x
plain: text|E|IsVBR||1; text|L|IsVBR||0; text|E|IsVBR||2; text|E|WM/SharedUserRating||99; text|E|WM/EncodingTime||18446744073709551615; text|E|WM/EncodingTime||18446744073709551616
plain: text|L|WM/WMContentID||00112233-4455-6677-8899-AABBCCDDEEFF; text|L|WM/WMContentID||0011; text|E|WM/WMContentID||0011; text|E|WM/MCDI||x; bytes|E|WM/MCDI|0102
plain: text|E|A||x*32766; text|E|A||x*32767; bytes|E|A|00*65535; bytes|E|A|00*65536; text|M|A||x*32767; text|L|A||x*32767; text|C|Title||x*32766; text|C|Title||x*32767
windows: text|C|Title||Title; text|C|Title||Another title; text|E|WM/AlbumTitle||x; field|E|Album|x; field|E|Track|7; field|E|TrackTotal|12; field|E|Genre|Jazz; field|E|Genre|
windows: text|E|IsVBR||0; text|M|IsVBR||0; text|M|Same||new; replace|M|1|new; replace|M|0|0; replace|M|0|2; remove|M|0; append|M|2|more; append|M|0|more; append|E|0|Third
windows: replace|E|4|x; remove|E|4; remove|E|5; text|E|Mine||x; bytes|E|Mine|0102; replace|E|2|70000; replace|E|2|x; replace|E|2|4294967296
windows: rmtag|C; rmtag|E; rmtag|M; rmtag|C;rmtag|E;rmtag|M; text|L|WM/Genre|de-DE|Schlager; text|L|WM/Genre|fr|Chanson; text|L|A||x; text|M|A|de-de|x; text|M|A||x*30; text|M|A||x*200
windows: text|E|A||1;text|M|A||2;text|C|Copyright||3;text|L|A||4; field|C|Artist|; field|C|Artist|;field|C|Title|;field|C|Comment|; field|C|Copyright|(c)
room: text|C|Title||x; text|C|Title||x*100; text|C|Title||x*200; rmtag|C; rmtag|E; rmtag|C;rmtag|E; rmtag|L; text|L|WM/Genre||x; text|L|WM/Genre|en-US|x; field|L|Genre|x
room: append|L|1|Folk; append|L|0|Folk; remove|L|2; replace|L|2|FFEEDDCC-BBAA-9988-7766-554433221100; replace|L|2|x; rmpic|L|0; pic|L|4|back|baseline.jpg|0;rmpic|L|0; pic|L|4|back|grey.png|0
room: bytes|E|Pad|00*333; bytes|E|Pad|00*334; bytes|E|Pad|00*335; bytes|E|Pad|00*310; bytes|E|Pad|00*311; text|L|A|nl|x; text|L|A|nl|x*50; text|L|A|nl|x;text|L|A|nl|y; text|L|WM/Genre|DE|x;remove|L|0
rooms: text|C|Title||x; text|C|Title||x*60; text|C|Title||x*300; rmtag|C; rmtag|C;rmtag|E; text|E|A||x*2000
pairs: field|E|Track|4; field|E|Track|4/9; field|E|TrackTotal|9; field|E|TrackTotal|; field|E|Track|; field|E|Track|;field|E|TrackTotal|; field|E|Disc|2; field|E|DiscTotal|3; field|E|Disc|x
pairs: field|E|Encoder|x; field|E|Encoder|; field|E|Year|2020; field|E|Date|2020-02-03; field|E|Bpm|99; field|E|Bpm|70000; field|E|Rating|50; field|E|Rating|x; field|E|Compilation|1; field|C|Album|x
pairs: field|E|Compilation|2; field|E|Compilation|0;field|E|Compilation|1; field|E|ReplayGainTrack|-6.50 dB; field|C|Compilation|1; text|E|replaygain_track_gain||1 dB;field|E|ReplayGainTrack|-6.50 dB
pairs: text|E|ReplayGain_Album_Gain||a;text|E|REPLAYGAIN_ALBUM_GAIN||b;field|E|ReplayGainAlbum|c; text|E|ReplayGain_Album_Gain||a;text|E|REPLAYGAIN_ALBUM_GAIN||b;field|E|ReplayGainAlbum|
plain: field|M|Compilation|1; field|L|Compilation|1; field|L|ReplayGainAlbum|x
pairs: field|E|Title|x; text|E|WM/Bytes||x; replace|E|6|x; bytes|E|WM/Bytes|00; bytes|E|WM/Bytes|616263; field|E|Lyrics|la; field|E|Isrc|DE; field|E|Composer|c; field|E|AlbumArtist|a
no_extension: text|M|A||x; text|L|A||x;text|M|B||y; text|C|Title||x; text|L|A|de|x; pic|L|3|front|baseline.jpg|1048576
unfinished: text|C|Title||x*50; rmtag|C; pic|L|3|front|baseline.jpg|0
wrong_count: text|C|Title||x*50; rmtag|C; text|E|A||x; text|M|A||x
wrong_inner: text|M|A||x; text|M|A||x*50; text|C|Title||longer than before
damaged: text|E|A||x; rmtag|E; text|C|Title||x*30
behind: text|C|Title||x; text|C|Title||; field|C|Title|; text|E|A||c; remove|E|0
broken_end: text|C|Title||x; text|C|Title||x*40; text|E|A||x; text|L|A||x
short_end: text|C|Title||x; text|C|Title||x*40; text|E|A||x; rmtag|C
id3: text|C|Title||x; text|C|Title||x*40; text|E|A||x
protected: text|C|Title||x; text|C|Title||x*40; rmtag|C
two: text|C|Title||x; text|E|WM/AlbumTitle||x; text|M|B||y; text|L|B|fr|y; text|L|B|it|y; rmtag|C; rmtag|L
in_the_header: text|M|A||x; text|L|A||x; rmtag|L; rmtag|M;rmtag|L; text|C|Title||x
two_ends: text|C|Title||x;text|L|A||y; text|E|A||x;text|M|A||y; text|C|Title||x; text|M|A||y
no_languages: text|L|New|de|x; text|L|New||x
language_past_the_end: text|L|New|de|x; text|L|New|EN|x; text|L|Mood||x
stream_past_the_end: text|L|New|de|x; text|L|New|en|x
empty_list: text|L|New|de|x
widths: field|E|Rating|50; text|E|IsVBR||0; text|E|Odd||0; field|E|TrackTotal|; field|E|Track|; field|E|DiscTotal|; field|E|DiscTotal|4; field|E|Disc|
windows: field|E|TrackTotal|
"""
# what follows a save: the result of the case in front of it, changed again
CHAINS = (("windows", "text|C|Title||A longer title than before", "text|C|Title||x*1000", "text|C|Title||x*3000", "text|C|Title||Title", "rmtag|C"),
          ("windows", "pic|L|3|front|baseline.jpg|1048576", "rmpic|L|0", "text|M|A||x*1000", "rmtag|M"),
          ("plain", "text|E|A||x", "bytes|E|A|00*4050", "bytes|E|A|00*4075", "bytes|E|A|00*4076", "rmtag|E"),
          ("no_extension", "text|L|A||x", "text|M|A||x", "rmtag|L", "rmtag|M"),
          ("room", "text|L|A|nl|x*50", "text|L|A|nl|y", "text|L|A|NL|"))
MORE = (("windows", "text|C|Title||x", 0, False), ("windows", "text|C|Title||x*9", 0, False), ("windows", "text|C|Title||x*9", 1, False), ("room", "text|C|Title||x", 4096, True),
        ("room", "text|C|Title||x*300", 0, False), ("no_extension", "text|M|A||x", 0, False))


def cases():
    for line in CASES.strip().splitlines():
        name, changes = line.split(": ", 1)
        # "; " separates cases, ";" the changes of one
        for c in changes.split("; "):
            yield name, name, 4096, False, c
    for source, changes, padding, rebuild in MORE:
        yield source, source, padding, rebuild, changes


HEADER = """# The vectors of writing ASF files (step 10), written by: py -3.11 -I tools/check/asf_write_reference.py --vectors
# Do not edit.  Fields are separated by a tab; '-' means none.
#
# input <name> <hex of the file>
# case <number> <input> <padding> <1: always rebuild> <changes> <mode|status> <length> <sha256 of the file>
#     input: the name of an input, or '=' and the number of a case above: the result of that case.  The changes: the head of asf_write_reference.py.
#     mode: in-place | rebuild | none (nothing changes); a refusal gives the status instead.
"""


def vectors(path):
    files, results, modes = inputs(), {}, {}
    lines = [HEADER.rstrip("\n")] + ["input\t%s\t%s" % (n, d.hex()) for n, d in files.items()]
    todo = [(source, padding, rebuild, changes) for _, source, padding, rebuild, changes in cases()]
    for chain in CHAINS:
        todo += [(chain[0] if i == 0 else None, 4096, False, c) for i, c in enumerate(chain[1:])]
    for number, (source, padding, rebuild, changes) in enumerate(todo):
        if source is None:
            source = "=%d" % (number - 1)
        data = results[source[1:]] if source[0] == "=" else files[source]
        try:
            mode, new = plan_asf(data, changes, padding, rebuild)
            check(data, new, mode)
            results[str(number)] = new
            outcome = "%s\t%d\t%s" % (mode, len(new), hashlib.sha256(new).hexdigest())
        except Refused as r:
            mode = r.status
            outcome = mode + "\t-\t-"
        lines.append("case\t%d\t%s\t%d\t%d\t%s\t%s" % (number, source, padding, rebuild, changes, outcome))
        modes[mode] = modes.get(mode, 0) + 1
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("%s: %d inputs, cases %s" % (path, len(files), modes))
    return 0


def flat(data):
    """The objects of the header and of its extensions as the reader finds them, and where the header begins and ends."""
    start = 10 + (data[6] << 21 | data[7] << 14 | data[8] << 7 | data[9]) if data[:3] == b"ID3" else 0
    size, count = struct.unpack_from("<QI", data, start + 16)
    out, problems = [], []
    top = ref.walk_objects(data, start + 30, start + size, problems, "")
    for g, p, n in top:
        out.append((g, p, n))
        if g == EXTENSION:
            inside = struct.unpack_from("<I", data, p + 42)[0]
            assert inside + 46 <= n
            out += ref.walk_objects(data, p + 46, p + 46 + inside, problems, "")
    return start, size, count, top, out, problems


def check(old, new, mode):
    """What has to hold for every save, whatever changed, judged by the reader alone."""
    a, b = flat(old), flat(new)
    assert old[a[0] + a[1]:] == new[b[0] + b[1]:], "the Data Object or what follows it differs"
    assert old[:a[0]] == new[:b[0]]
    made = 0 if any(o[0] == EXTENSION for o in a[4]) else 1

    def kept(data, objects):
        out = []
        for g, p, n in objects:
            if g in OF_GUID or g == PADDING:
                continue
            raw = data[p:p + n]
            if g == FILE:
                raw = raw[:40] + raw[48:]
            elif g == EXTENSION:
                raw = raw[24:42]
            elif g == LANGUAGES:
                raw = raw[26:]
            out.append((g, raw))
        return out
    x, y = kept(old, a[4]), kept(new, b[4])
    if made and len(y) > len(x):
        x.append(y[-1])
    assert len(x) == len(y) and all(p[0] == q[0] and (p[1] == q[1] or p[0] == LANGUAGES and q[1].startswith(p[1])) for p, q in zip(x, y)), "an object that was not named changed"
    assert b[2] - a[2] == len(b[3]) - len(a[3]), "the number of objects"
    assert len(a[5]) == len(b[5]), "the walk finds other problems"
    f, g = next(o for o in a[4] if o[0] == FILE), next(o for o in b[4] if o[0] == FILE)
    size = struct.unpack_from("<Q", new, g[1] + 40)[0]
    assert size == (struct.unpack_from("<Q", old, f[1] + 40)[0] if old[f[1] + 88] & 1 else len(new)), "the size of the file"
    assert (len(old) == len(new)) or mode == "rebuild"


# ------------------------------------------------------------------ the self test

def decoded(path):
    r = subprocess.run(["ffmpeg", "-v", "warning", "-i", path, "-map", "0:a", "-f", "md5", "-"], capture_output=True, text=True, errors="replace")
    return r.stdout.strip(), [re.sub(r"0x[0-9a-f]+|#0:\d+", "", x) for x in r.stderr.splitlines()]   # a cover counts as a stream


def tags_of(path):
    import json

    import mutagen.asf
    m = {k: [str(x) for x in v] for k, v in mutagen.asf.ASF(path).tags.as_dict().items() if k != "WM/Picture"}
    pictures = [len(x.value) for x in mutagen.asf.ASF(path).get("WM/Picture", [])]
    p = json.loads(subprocess.run(["ffprobe", "-v", "error", "-show_format", "-of", "json", path], capture_output=True, text=True, errors="replace").stdout or "{}")
    e = json.loads(subprocess.run(["exiftool", "-j", "-Title", "-AlbumTitle", "-Genre", "-TrackNumber", "-Warning", "-Error", path], capture_output=True, text=True, errors="replace").stdout or "[{}]")
    return m, pictures, p.get("format", {}).get("tags", {}), e[0]


def selftest(files, workdir=None):
    tmp = tempfile.mkdtemp(prefix="ag4-asf-write-", dir=workdir)
    if not files:
        for name, args in (("wmav2", ["-c:a", "wmav2"]), ("wmav1", ["-c:a", "wmav1"]), ("tags", ["-c:a", "wmav2", "-metadata", "title=Old", "-metadata", "album=Old", "-metadata", "genre=Old"])):
            path = os.path.join(tmp, name + ".wma")
            subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=440:duration=3", "-ac", "2", *args, path], check=True)
            files.append(path)
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(max_workers=8) as pool:   # the work is in the other programs
        done = list(pool.map(lambda a: check_file(a[1], os.path.join(tmp, "out%d.wma" % a[0])), enumerate(files)))
    saves, bad = sum(d[0] for d in done), sum(d[1] for d in done)
    print("files %d, saves %d, failures %d" % (len(files), saves, bad))
    print("FAIL" if bad or not files else "PASS")
    return 1 if bad or not files else 0


def check_file(path, out):
    """One file through every step: how many saves, how many of them wrong."""
    saves = bad = 0
    steps = (("field|C|Title|New title;field|E|Album|New album;field|E|Genre|Jazz;field|E|Track|3/12", "New title", 0), ("text|C|Title||x*30", "x" * 30, 0),
             ("pic|E|3|front|baseline.jpg|10", "x" * 30, 1), ("pic|L|3|front|baseline.jpg|65000", "x" * 30, 2), ("pic|L|4|back|baseline.jpg|1048576", "x" * 30, 3),
             ("text|M|Mood||calm;text|L|Mood||calm", "x" * 30, 3), ("rmtag|L;rmtag|M", "x" * 30, 1), ("field|C|Title|", None, 1), ("rmtag|E", None, 0),
             ("text|C|Title||\u00e4\u6f22\U0001f600;field|E|Album|again;text|E|Album||x*70", "\u00e4\u6f22\U0001f600", 0))
    with open(path, "rb") as f:
        data = f.read()
    want, said = decoded(path)
    # one starting point for the pictures: no tag of the file
    present = [k for k in "CEML" if any(OF_GUID.get(o[0]) == k for o in flat(data)[4])]
    clean = ";".join("rmtag|" + k for k in present)
    for changes, title, pictures in (((clean, None, 0),) if clean else ()) + steps:
        present = {OF_GUID.get(o[0]) for o in flat(data)[4]}
        changes = ";".join(c for c in changes.split(";") if not c.startswith("rmtag|") or c[-1] in present)
        problems = []
        mode, new = plan_asf(data, changes)
        check(data, new, mode)
        with open(out, "wb") as f:
            f.write(new)
        saves += 1
        got, text = decoded(out)
        if got != want or text != said:
            problems.append("FFmpeg: same samples %s, says %s" % (got == want, text[:2]))
        m, held, p, e = tags_of(out)
        if (m.get("Title") or [None])[-1] != title or p.get("title") != title or "\U0001f600" not in (title or "") and e.get("Title") != title:   # ExifTool reads no surrogate pairs here
            problems.append("the title: %r %r %r" % (m.get("Title"), p.get("title"), e.get("Title")))
        if len(held) != pictures:
            problems.append("mutagen reads %d pictures, not %d" % (len(held), pictures))
        if e.get("Warning") or e.get("Error"):
            problems.append("ExifTool: %s" % (e.get("Warning") or e.get("Error")))
        if "New album" in changes and not (m.get("WM/AlbumTitle") == ["New album"] and m.get("WM/Genre") == ["Jazz"] and m.get("WM/TrackNumber") == ["3/12"] and
                                            p.get("album") == "New album" and p.get("genre") == "Jazz" and p.get("track") == "3/12" and e.get("AlbumTitle") == "New album"):
            problems.append("the fields: %r %r %r" % (m, p, e))
        if problems:
            bad += 1
            print("  FAIL %s, %s (%s): %s" % (os.path.basename(path), changes, mode, "; ".join(problems)))
        data = new
    return saves, bad


def main(argv):
    if "--vectors" in argv:
        return vectors(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tests", "data", "asf_write", "vectors.txt"))
    if "--selftest" in argv:
        return selftest([a for a in argv if not a.startswith("--")])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
