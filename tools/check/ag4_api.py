# SPDX-License-Identifier: LGPL-2.1-or-later
"""AG4 through its C ABI (ctypes), for the comparison tools of the containers that ag4_mpeg_dump does not know (WAV, AIFF, later more).

    api = Ag4(r"build\\win-x64\\bin\\Release\\ag4.dll")
    for model in api.models(paths, digest=True, tags=True): ...

models() analyzes the paths with ag4_batch_analyze in chunks and returns one dict per path: "path", "status" (0 = read), and for a read file
"container", "codec", "raw_codec_id", "version", "confidence", "profile" (MP4 mp4a: the audio object type), "layer", "props" (ag4_audio_properties as a dict), "ranges" [(offset, length)],
"fields" {name: first value}, "diagnostics" (text), "md5" (hex, with digest=True; digest="sha256" gives "sha256" instead), "tags" (with tags=True: type, position, version, damaged,
offset, length and the items with key, kind, description and texts).  The structures follow tests/abi/caller.py and include/ag4/ag4.h.
"""
import ctypes
import os
from ctypes import POINTER, Structure, addressof, byref, c_char_p, c_int32, c_int64, c_void_p, create_string_buffer, sizeof

PTR = POINTER(c_void_p)
I32P, I64P, U8P = POINTER(c_int32), POINTER(c_int64), POINTER(ctypes.c_uint8)

CONTAINERS = {0: "unknown", 1: "mpeg", 2: "mp4", 3: "flac", 4: "ogg", 5: "wav", 6: "rf64", 7: "rifx", 8: "asf", 9: "ape", 10: "wavpack", 11: "tta",
              12: "musepack", 13: "adts", 14: "adif", 15: "aiff", 16: "bw64"}
CODECS = {0: "unknown", 1: "other", 2: "mp1", 3: "mp2", 4: "mp3", 5: "aac", 6: "alac", 7: "flac", 8: "vorbis", 9: "opus", 10: "pcm",
          11: "pcm_float", 12: "alaw", 13: "mulaw", 14: "adpcm", 15: "ac3", 16: "wma", 17: "wma_pro", 18: "wma_lossless", 19: "ape", 20: "wavpack",
          21: "tta", 22: "musepack", 23: "eac3", 24: "speex"}
TAG_TYPES = {1: "id3v1", 2: "id3v2.2", 3: "id3v2.3", 4: "id3v2.4", 5: "ape1", 6: "ape2", 7: "lyrics3v1", 8: "lyrics3v2", 9: "vorbis_comment", 10: "mp4_ilst", 14: "riff_info",
             15: "bext", 16: "cart", 17: "disp", 18: "id3v2_in_container", 19: "aiff_text", 20: "flac_pictures",
             21: "mp4_mdta", 22: "mp4_udta", 23: "3gpp_asset", 24: "mp4_chapters", 11: "asf_content", 12: "asf_extended", 13: "asf_metadata_library",
             25: "asf_metadata", 26: "musepack_chapters", 27: "musepack_gain"}
ITEM_KINDS = {1: "text", 2: "url", 3: "comment", 4: "lyrics", 5: "picture", 6: "number", 7: "binary", 8: "chapter", 9: "opaque"}
FIELDS = {1: "title", 2: "artist", 3: "album", 4: "album_artist", 5: "composer", 6: "genre", 7: "year", 8: "date", 9: "track", 13: "comment",
          15: "copyright", 16: "encoder", 18: "isrc"}


class Identity(Structure):
    _fields_ = [("struct_size", c_int32), ("container", c_int32), ("codec", c_int32), ("confidence", c_int32), ("raw_codec_id", c_int32),
                ("version", c_int32), ("layer", c_int32), ("profile", c_int32)]


class AudioProperties(Structure):
    _fields_ = [("struct_size", c_int32), ("sample_rate", c_int32), ("channels", c_int32), ("channel_mode", c_int32), ("speaker_mask", c_int32),
                ("bits_per_sample", c_int32), ("bitrate_nominal", c_int32), ("bitrate_average", c_int32), ("vbr", c_int32),
                ("samples_exact", c_int32), ("encoder_delay", c_int32), ("encoder_padding", c_int32), ("samples", c_int64),
                ("duration_ms", c_int64), ("audio_start", c_int64), ("audio_end", c_int64),
                ("rate_multiplier", c_int32), ("reserved", c_int32)]


class TagInfo(Structure):
    _fields_ = [("struct_size", c_int32), ("type", c_int32), ("position", c_int32), ("version_major", c_int32), ("version_minor", c_int32),
                ("damaged", c_int32), ("item_count", c_int32), ("picture_count", c_int32), ("offset", c_int64), ("length", c_int64)]


class ItemInfo(Structure):
    _fields_ = [("struct_size", c_int32), ("kind", c_int32), ("encoding", c_int32), ("transform", c_int32), ("text_count", c_int32),
                ("number_count", c_int32), ("child_count", c_int32), ("value_type", c_int32), ("tag_id", c_int64), ("parent_id", c_int64),
                ("raw_offset", c_int64), ("raw_length", c_int64), ("value_size", c_int64)]


class PictureInfo(Structure):
    _fields_ = [("struct_size", c_int32), ("type", c_int32), ("image_format", c_int32), ("width", c_int32), ("height", c_int32),
                ("depth", c_int32), ("linked", c_int32), ("reserved", c_int32), ("tag_id", c_int64), ("item_id", c_int64), ("size", c_int64)]


class SaveReport(Structure):   # ag4_save_report: strategy 0 none, 1 in place, 2 rebuild
    _fields_ = [("struct_size", c_int32), ("strategy", c_int32), ("bytes_written", c_int64), ("warning_count", c_int32), ("info_count", c_int32)]


class CallOptions(Structure):   # ag4_call_options (include/ag4/ag4.h): struct_size, reserved, config, io, progress, user
    _fields_ = [("struct_size", c_int32), ("reserved", c_int32), ("config", c_void_p), ("io", c_void_p), ("progress", c_void_p), ("user", c_void_p)]


class Ag4:
    def __init__(self, dll):
        self.lib = (ctypes.WinDLL if os.name == "nt" else ctypes.CDLL)(dll)
        d = self._declare
        self.config_create = d("ag4_config_create", c_int32, PTR, PTR)
        self.config_set_int = d("ag4_config_set_int", c_int32, c_void_p, c_int32, c_int64, PTR)
        self.probe = d("ag4_probe", c_int32, c_char_p, c_void_p, POINTER(Identity), PTR)
        self.close = d("ag4_close", c_int32, c_void_p)
        self.batch = d("ag4_batch_analyze", c_int32, POINTER(c_char_p), c_int32, c_void_p, POINTER(c_void_p), I32P, PTR)
        self.identity = d("ag4_get_identity", c_int32, c_void_p, POINTER(Identity), PTR)
        self.props = d("ag4_get_audio_properties", c_int32, c_void_p, POINTER(AudioProperties), PTR)
        self.diagnostics = d("ag4_get_diagnostics", c_int32, c_void_p, c_void_p, c_int32, I32P, PTR)
        self.ranges = d("ag4_get_audio_ranges", c_int32, c_void_p, c_void_p, I64P, c_int32, I32P, PTR)
        self.field = d("ag4_get_field", c_int32, c_void_p, c_int32, c_void_p, c_int32, I32P, PTR)
        self.list_tags = d("ag4_list_tags", c_int32, c_void_p, I64P, c_int32, I32P, PTR)
        self.tag_info = d("ag4_get_tag_info", c_int32, c_void_p, c_int64, POINTER(TagInfo), PTR)
        self.list_items = d("ag4_list_items", c_int32, c_void_p, c_int64, I64P, c_int32, I32P, PTR)
        self.item_info = d("ag4_get_item_info", c_int32, c_void_p, c_int64, POINTER(ItemInfo), PTR)
        self.item_string = d("ag4_get_item_string", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
        self.item_text = d("ag4_get_item_text", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
        self.item_number = d("ag4_get_item_number", c_int32, c_void_p, c_int64, c_int32, I64P, PTR)
        self.list_pictures = d("ag4_list_pictures", c_int32, c_void_p, I64P, c_int32, I32P, PTR)
        self.picture_info = d("ag4_get_picture_info", c_int32, c_void_p, c_int64, POINTER(PictureInfo), PTR)
        self.picture_string = d("ag4_get_picture_string", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
        self.digest = d("ag4_audio_digest", c_int32, c_void_p, c_int32, c_void_p, U8P, c_int32, I32P, PTR)
        # the write path (M3)
        self.open = d("ag4_open", c_int32, c_char_p, c_void_p, POINTER(c_void_p), PTR)
        self.set_field = d("ag4_set_field", c_int32, c_void_p, c_int32, c_char_p, PTR)
        self.remove_field = d("ag4_remove_field", c_int32, c_void_p, c_int32, PTR)
        self.save_changes = d("ag4_save_changes", c_int32, c_void_p, c_void_p, POINTER(SaveReport), PTR)
        self.error_message = d("ag4_error_message", c_int32, c_void_p, c_void_p, c_int32, I32P)
        self.error_free = d("ag4_error_free", None, c_void_p)
        self.save_messages = d("ag4_get_save_messages", c_int32, c_void_p, c_void_p, c_int32, I32P, PTR)
        # writing per tag and per item (tag-level writing on MP3)
        self.remove_tag = d("ag4_remove_tag", c_int32, c_void_p, c_int64, PTR)
        self.add_tag = d("ag4_add_tag", c_int32, c_void_p, c_int32, I64P, PTR)
        self.get_tag_field = d("ag4_get_tag_field", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
        self.get_tag_field_count = d("ag4_get_tag_field_count", c_int32, c_void_p, c_int64, c_int32, I32P, PTR)
        self.set_tag_field = d("ag4_set_tag_field", c_int32, c_void_p, c_int64, c_int32, c_char_p, PTR)
        self.remove_tag_field = d("ag4_remove_tag_field", c_int32, c_void_p, c_int64, c_int32, PTR)
        self.set_item_text = d("ag4_set_item_text", c_int32, c_void_p, c_int64, c_char_p, c_char_p, c_char_p, c_char_p, I64P, PTR)
        self.set_item_bytes = d("ag4_set_item_bytes", c_int32, c_void_p, c_int64, c_char_p, c_char_p, U8P, c_int32, I64P, PTR)
        self.append_item_text = d("ag4_append_item_text", c_int32, c_void_p, c_int64, c_char_p, PTR)
        self.replace_item_text = d("ag4_replace_item_text", c_int32, c_void_p, c_int64, c_char_p, PTR)
        self.remove_item = d("ag4_remove_item", c_int32, c_void_p, c_int64, PTR)
        # pictures (step 5 of the writing per tag); AG4_ALREADY_EXISTS = -308 refuses a duplicate
        self.add_picture = d("ag4_add_picture", c_int32, c_void_p, c_int64, c_int32, c_char_p, U8P, c_int32, I64P, PTR)
        self.remove_picture = d("ag4_remove_picture", c_int32, c_void_p, c_int64, PTR)

    def _declare(self, name, restype, *argtypes):
        function = getattr(self.lib, name)
        function.restype = restype
        function.argtypes = list(argtypes)
        return function

    def tag_ids_of(self, handle):
        """[(tag id, TagInfo)] of an open handle, in file order."""
        count = c_int32()
        self.list_tags(handle, None, 0, byref(count), None)
        ids = (c_int64 * max(count.value, 1))()
        self.list_tags(handle, ids, count.value, byref(count), None)
        out = []
        for i in range(count.value):
            info = TagInfo(struct_size=sizeof(TagInfo))
            self.tag_info(handle, ids[i], byref(info), None)
            out.append((ids[i], info))
        return out

    def item_ids_of(self, handle, tag_id):
        """[(item id, key, description)] of one tag, in file order."""
        count = c_int32()
        self.list_items(handle, tag_id, None, 0, byref(count), None)
        ids = (c_int64 * max(count.value, 1))()
        self.list_items(handle, tag_id, ids, count.value, byref(count), None)
        return [(ids[i], self._string(self.item_string, handle, ids[i], 1) or "", self._string(self.item_string, handle, ids[i], 2) or "")
                for i in range(count.value)]

    def error_text(self, err):
        """The message of an ag4_error (a c_void_p filled by a failing call), then frees it; "" if there is none."""
        if not err or not err.value:
            return ""
        buf = create_string_buffer(2048)
        needed = c_int32()
        self.error_message(err, buf, 2048, byref(needed))
        text = buf.value.decode("utf-8", errors="replace")
        self.error_free(err)
        return text

    def _string(self, function, *args):
        needed = c_int32()
        buf = create_string_buffer(65536)
        status = function(*args, buf, 65536, byref(needed), None)
        if status == -301 and needed.value > 65536:   # AG4_ERR_BUFFER_TOO_SMALL: the call reports the size needed (a Vorbis comment value can be megabytes)
            buf = create_string_buffer(needed.value)
            status = function(*args, buf, needed.value, byref(needed), None)
        return buf.value.decode("utf-8", errors="replace") if status == 0 else None

    def model(self, path, handle, digest, tags):
        m = {"path": path, "status": 0}
        ident = Identity(struct_size=sizeof(Identity))
        self.identity(handle, byref(ident), None)
        m.update(container=CONTAINERS.get(ident.container, ident.container), codec=CODECS.get(ident.codec, ident.codec),
                 raw_codec_id=ident.raw_codec_id, version=ident.version, confidence=ident.confidence, profile=ident.profile, layer=ident.layer)
        p = AudioProperties(struct_size=sizeof(AudioProperties))
        self.props(handle, byref(p), None)
        m["props"] = {name: getattr(p, name) for name, _ in AudioProperties._fields_ if name != "struct_size"}
        count = c_int32()
        pairs = (c_int64 * 2048)()
        status = self.ranges(handle, None, pairs, 1024, byref(count), None)
        if count.value > 1024:   # more ranges than the first buffer held (an MP4 file with many samples out of order; the call reports the count needed)
            pairs = (c_int64 * (2 * count.value))()
            status = self.ranges(handle, None, pairs, count.value, byref(count), None)
        m["ranges_status"] = status
        m["ranges"] = [(pairs[2 * i], pairs[2 * i + 1]) for i in range(count.value)] if status == 0 else []
        m["diagnostics"] = self._string(self.diagnostics, handle) or ""
        m["fields"] = {}
        for number, name in FIELDS.items():
            value = self._string(self.field, handle, number)
            if value is not None:
                m["fields"][name] = value
        if digest:
            out = (ctypes.c_uint8 * 32)()
            scheme = c_int32()
            if digest == "sha256":   # AG4_DIGEST_SHA256 (the Ogg survey compares it with the reference's SHA-256)
                status = self.digest(handle, 2, None, out, 32, byref(scheme), None)
                m["sha256"] = bytes(out[:32]).hex() if status == 0 else None
            else:
                status = self.digest(handle, 1, None, out, 32, byref(scheme), None)
                m["md5"] = bytes(out[:16]).hex() if status == 0 else None
            m["digest_status"] = status
        if tags:
            m["tags"], m["pictures"] = self.tags_of(handle)
        return m

    def tags_of(self, handle):
        ids = (c_int64 * 64)()
        count = c_int32()
        self.list_tags(handle, ids, 64, byref(count), None)
        result = []
        tag_ids = []
        for t in range(count.value):
            info = TagInfo(struct_size=sizeof(TagInfo))
            self.tag_info(handle, ids[t], byref(info), None)
            tag_ids.append(ids[t])
            tag = {"type": TAG_TYPES.get(info.type, info.type), "type_id": info.type, "position": info.position, "version": [info.version_major, info.version_minor],
                   "damaged": info.damaged, "offset": info.offset, "length": info.length, "items": []}
            items = (c_int64 * 1024)()
            n = c_int32()
            self.list_items(handle, ids[t], items, 1024, byref(n), None)
            if n.value > 1024:   # more items than the first buffer held (the call reports the count needed)
                items = (c_int64 * n.value)()
                self.list_items(handle, ids[t], items, n.value, byref(n), None)
            for i in range(n.value):
                ii = ItemInfo(struct_size=sizeof(ItemInfo))
                self.item_info(handle, items[i], byref(ii), None)
                item = {"kind": ITEM_KINDS.get(ii.kind, ii.kind), "key": self._string(self.item_string, handle, items[i], 1) or "",
                        "description": self._string(self.item_string, handle, items[i], 2) or "",
                        "language": self._string(self.item_string, handle, items[i], 3) or "", "texts": [], "numbers": [],
                        "value_size": ii.value_size}
                for k in range(ii.number_count):
                    value = c_int64()
                    if self.item_number(handle, items[i], k, byref(value), None) == 0:
                        item["numbers"].append(value.value)
                for k in range(ii.text_count):
                    text = self._string(self.item_text, handle, items[i], k)
                    item["texts"].append(text if text is not None else None)
                tag["items"].append(item)
            result.append(tag)
        return result, self.pictures_of(handle, tag_ids)

    def pictures_of(self, handle, tag_ids):
        ids = (c_int64 * 64)()
        count = c_int32()
        self.list_pictures(handle, ids, 64, byref(count), None)
        result = []
        for i in range(count.value):
            info = PictureInfo(struct_size=sizeof(PictureInfo))
            self.picture_info(handle, ids[i], byref(info), None)
            result.append({"tag": tag_ids.index(info.tag_id) if info.tag_id in tag_ids else -1, "type": info.type, "size": info.size,
                           "mime": self._string(self.picture_string, handle, ids[i], 1) or ""})
        return result

    def identify(self, path):
        """ag4_probe: the file's signatures (not the analysis). Returns (status, dict of container, codec, version, profile, confidence)."""
        ident = Identity(struct_size=sizeof(Identity))
        status = self.probe(path.encode("utf-8"), None, byref(ident), None)
        return status, {"container": CONTAINERS.get(ident.container, ident.container), "codec": CODECS.get(ident.codec, ident.codec),
                        "version": ident.version, "profile": ident.profile, "confidence": ident.confidence}

    def _exact_options(self):
        """A call option set with AG4_OPT_EXACT_FRAME_SCAN = 1 (the config must stay alive while the call runs: it is kept on self)."""
        cfg = c_void_p()
        status = self.config_create(byref(cfg), None)
        if status != 0:
            raise RuntimeError("ag4_config_create %d" % status)
        status = self.config_set_int(cfg, 301, 1, None)   # AG4_OPT_EXACT_FRAME_SCAN
        if status != 0:
            raise RuntimeError("ag4_config_set_int %d" % status)
        self._cfg = cfg
        opts = CallOptions(struct_size=sizeof(CallOptions), reserved=0, config=cfg.value)
        self._opts = opts
        return addressof(opts)

    def config_with(self, values):
        cfg = c_void_p()
        status = self.config_create(byref(cfg), None)
        if status != 0:
            raise RuntimeError("ag4_config_create %d" % status)
        for option, value in values.items():
            status = self.config_set_int(cfg, option, value, None)
            if status != 0:
                raise RuntimeError("ag4_config_set_int %d %d" % (option, status))
        return cfg

    def models(self, paths, digest=False, tags=False, chunk=200, exact=False):
        options = self._exact_options() if exact else None
        for start in range(0, len(paths), chunk):
            part = paths[start:start + chunk]
            raw = (c_char_p * len(part))(*[p.encode("utf-8") for p in part])
            handles = (c_void_p * len(part))()
            statuses = (c_int32 * len(part))(*([12345] * len(part)))
            self.batch(raw, len(part), options, handles, statuses, None)
            for i, path in enumerate(part):
                if statuses[i] not in (0, 1) or not handles[i]:   # 1: AG4_OK_WITH_WARNINGS
                    yield {"path": path, "status": statuses[i]}
                    continue
                try:
                    yield self.model(path, handles[i], digest, tags)
                finally:
                    self.close(handles[i])


def hash_record(api, handle, report, refused=None, detail=""):
    """What a --hashes line of a field roundtrip records besides the file: the report of the save (strategy, bytes_written, warning_count, info_count),
    the SHA-256 of ag4_get_save_messages and the detail (the text of a refusal or of a failed save).  Call it after the save and before ag4_close."""
    import hashlib
    raw = None if refused is not None else api._string(api.save_messages, handle)
    text = refused if refused is not None else (detail or "")
    return {"report": [report.strategy, report.bytes_written, report.warning_count, report.info_count],
            "msg_sha": hashlib.sha256((raw or "").encode("utf-8")).hexdigest(),
            "detail": " | ".join(text.strip().replace("\t", " ").replace("\r", "").split("\n"))}


def hash_line(name, rel, s):
    """The line of --hashes for one scenario entry `s`: the SHA-256 of an accepted save, or 'refused' and the status.  An entry of a field roundtrip (with
    "hash_rec") also gets the detail of a refusal, the report of the save and the SHA-256 of the save messages."""
    rec = s.get("hash_rec")
    head = s["sha256"] if "sha256" in s else "refused\t%s" % s.get("status")
    if rec is None:
        return "%s\t%s\t%s" % (name, rel, head)
    if "sha256" not in s:
        head += "\t" + rec["detail"]
    return "%s\t%s\t%s\tstrategy=%d;bytes_written=%d;warnings=%d;infos=%d\tmessages=%s" % ((name, rel, head) + tuple(rec["report"]) + (rec["msg_sha"],))

