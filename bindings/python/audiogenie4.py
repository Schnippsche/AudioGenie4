# SPDX-License-Identifier: LGPL-2.1-or-later
"""AudioGenie4 for Python 3.8 or newer: one source file without further packages (ctypes).

    import audiogenie4 as ag4
    with ag4.AudioFile("song.mp3") as song:
        print(song.get_field(ag4.FIELD_TITLE))
        song.set_field(ag4.FIELD_TITLE, "New title")
        song.save()

The library (ag4.dll, libag4.so, libag4.dylib) is looked for in the path of the environment variable AG4_LIBRARY, next to this file, and then where the system
looks for libraries.  Every function of ag4.h, where all of them are described, can be called through `lib`.
"""
import ctypes
import os
import sys
from ctypes import POINTER, Structure, byref, c_char_p, c_int32, c_int64, c_void_p, sizeof

# AG4-GENERATED-BEGIN (bindings/generate.py)
# The constants of ag4.h without the prefix AG4_.
OK = 0
OK_WITH_WARNINGS = 1
NOT_FOUND = -100
ACCESS_DENIED = -101
SHARING_VIOLATION = -102
LOCKED = -103
FILE_CHANGED = -104
NOT_REGULAR_FILE = -105
UNSUPPORTED_FORMAT = -106
INVALID_STRUCTURE = -107
TRUNCATED = -108
UNSUPPORTED = -109
ENCRYPTED = -110
LIMIT_EXCEEDED = -111
WORK_BUDGET_EXCEEDED = -112
LINK_REFUSED = -113
IO_ERROR = -114
DISK_FULL = -200
QUOTA_EXCEEDED = -201
WRITE_FAILED = -202
DIRECTORY_NOT_WRITABLE = -203
READ_ONLY_FILE = -204
HARD_LINKED = -205
REPLACE_FAILED = -206
REPLACE_INCOMPLETE = -207
NEEDS_REBUILD = -208
VERIFICATION_FAILED = -209
VALUE_TOO_LARGE = -210
VALUE_NOT_REPRESENTABLE = -211
INVALID_ARGUMENT = -300
BUFFER_TOO_SMALL = -301
WRONG_STATE = -302
BUSY = -303
CANCELLED = -304
TIMEOUT = -305
OUT_OF_MEMORY = -306
NOT_AVAILABLE = -307
ALREADY_EXISTS = -308
INTERNAL = -900
CAP_OFD_LOCKS = 1
CAP_BLOCK_CLONING = 2
CAP_FORMAT_MPEG_AUDIO = 1
CAP_FORMAT_WAV = 2
CAP_FORMAT_RF64 = 4
CAP_FORMAT_RIFX = 8
CAP_FORMAT_AIFF = 16
CAP_FORMAT_BW64 = 32
CAP_FORMAT_FLAC = 64
CAP_FORMAT_MP4 = 128
CAP_FORMAT_ASF = 256
CAP_FORMAT_MONKEYS_AUDIO = 512
CAP_FORMAT_WAVPACK = 1024
CAP_FORMAT_OGG = 2048
CAP_FORMAT_AAC = 4096
CAP_FORMAT_TTA = 8192
CAP_FORMAT_MUSEPACK = 16384
OPT_MAX_TAG_SIZE = 100
OPT_MAX_PICTURE_SIZE = 101
OPT_MAX_PICTURES_PER_FILE = 102
OPT_MAX_TAGS_PER_FILE = 103
OPT_MAX_ITEMS_PER_TAG = 104
OPT_MAX_DECOMPRESSED_PER_TAG = 105
OPT_MAX_NESTING_DEPTH = 106
OPT_MAX_CHAPTER_NODES = 107
OPT_MAX_MEMORY_PER_HANDLE = 108
OPT_MAX_SCAN_WITHOUT_STRUCTURE = 109
OPT_MAX_SCAN_BYTES_PER_ANALYSIS = 110
OPT_MAX_MP4_SAMPLE_RANGES = 111
OPT_MAX_OGG_PAGES = 112
OPT_CANCEL_AFTER_MS = 113
OPT_LINKS = 200
OPT_MAX_LINKED_FILE_SIZE = 201
OPT_LINK_BASE_DIRECTORY = 202
OPT_TEXT_FALLBACK = 300
OPT_EXACT_FRAME_SCAN = 301
OPT_WRITE = 400
OPT_SECONDARY_TAGS = 401
OPT_ID3V2_VERSION = 402
OPT_ID3V2_ENCODING = 403
OPT_PADDING_ID3V2 = 404
OPT_PADDING_MP4 = 405
OPT_PADDING_FLAC = 406
OPT_PADDING_ASF = 407
OPT_PADDING_OPUS_TAGS = 408
OPT_MAX_PADDING = 409
OPT_VERIFY = 410
OPT_SYNC_TO_DISK = 411
OPT_KEEP_MODIFICATION_TIME = 412
OPT_ALLOW_BREAKING_HARD_LINKS = 413
OPT_LOCK_TIMEOUT_MS = 414
OPT_ALIGN_FOR_BLOCK_CLONING = 415
OPT_PADDING_RIFF = 416
OPT_READ_BLOCK_SIZE = 500
OPT_COPY_BLOCK_SIZE = 501
OPT_USE_BLOCK_CLONING = 502
OPT_BATCH_THREADS = 503
OPT_DIGEST_ALGORITHM = 600
OPT_LOG_LEVEL = 601
OPT_TAGS_MP3_READ = 700
OPT_TAGS_MP3_WRITE = 701
OPT_TAGS_MP3_REMOVE = 702
OPT_TAGS_AAC_READ = 710
OPT_TAGS_AAC_WRITE = 711
OPT_TAGS_AAC_REMOVE = 712
OPT_TAGS_APE_READ = 720
OPT_TAGS_APE_WRITE = 721
OPT_TAGS_APE_REMOVE = 722
OPT_TAGS_WAVPACK_READ = 730
OPT_TAGS_WAVPACK_WRITE = 731
OPT_TAGS_WAVPACK_REMOVE = 732
OPT_TAGS_FLAC_READ = 740
OPT_TAGS_FLAC_WRITE = 741
OPT_TAGS_FLAC_REMOVE = 742
OPT_TAGS_OGG_READ = 750
OPT_TAGS_OGG_WRITE = 751
OPT_TAGS_OGG_REMOVE = 752
OPT_TAGS_WAV_READ = 760
OPT_TAGS_WAV_WRITE = 761
OPT_TAGS_WAV_REMOVE = 762
OPT_TAGS_AIFF_READ = 770
OPT_TAGS_AIFF_WRITE = 771
OPT_TAGS_AIFF_REMOVE = 772
OPT_TAGS_MP4_READ = 780
OPT_TAGS_MP4_WRITE = 781
OPT_TAGS_MP4_REMOVE = 782
OPT_TAGS_ASF_READ = 790
OPT_TAGS_ASF_WRITE = 791
OPT_TAGS_ASF_REMOVE = 792
OPT_TAGS_TTA_READ = 800
OPT_TAGS_TTA_WRITE = 801
OPT_TAGS_TTA_REMOVE = 802
OPT_TAGS_MUSEPACK_READ = 810
OPT_TAGS_MUSEPACK_WRITE = 811
OPT_TAGS_MUSEPACK_REMOVE = 812
LINKS_OFF = 1
LINKS_LOCAL_FILES = 2
LINKS_ANY = 3
TEXT_FALLBACK_WINDOWS1252 = 1
TEXT_FALLBACK_LATIN1 = 2
TEXT_FALLBACK_UTF8_STRICT = 3
WRITE_AUTO = 1
WRITE_ALWAYS_REBUILD = 2
WRITE_IN_PLACE_ONLY = 3
SECONDARY_SYNC_EXISTING = 1
SECONDARY_LEAVE = 2
SECONDARY_REMOVE = 3
ID3V2_LATIN1 = 1
ID3V2_UTF16 = 2
ID3V2_UTF16BE = 3
ID3V2_UTF8 = 4
VERIFY_FULL = 1
VERIFY_STRUCTURE = 2
DIGEST_FROM_CONFIG = 0
DIGEST_MD5 = 1
DIGEST_SHA256 = 2
DIGEST_XXHASH3_128 = 3
LOG_OFF = 0
LOG_ERROR = 1
LOG_WARNING = 2
LOG_INFO = 3
LOG_DEBUG = 4
CONTAINER_UNKNOWN = 0
CONTAINER_MPEG_AUDIO = 1
CONTAINER_MP4 = 2
CONTAINER_FLAC = 3
CONTAINER_OGG = 4
CONTAINER_WAV = 5
CONTAINER_RF64 = 6
CONTAINER_RIFX = 7
CONTAINER_ASF = 8
CONTAINER_MONKEYS_AUDIO = 9
CONTAINER_WAVPACK = 10
CONTAINER_TTA = 11
CONTAINER_MUSEPACK = 12
CONTAINER_AAC_ADTS = 13
CONTAINER_AAC_ADIF = 14
CONTAINER_AIFF = 15
CONTAINER_BW64 = 16
CODEC_UNKNOWN = 0
CODEC_OTHER = 1
CODEC_MP1 = 2
CODEC_MP2 = 3
CODEC_MP3 = 4
CODEC_AAC = 5
CODEC_ALAC = 6
CODEC_FLAC = 7
CODEC_VORBIS = 8
CODEC_OPUS = 9
CODEC_PCM = 10
CODEC_PCM_FLOAT = 11
CODEC_ALAW = 12
CODEC_MULAW = 13
CODEC_ADPCM = 14
CODEC_AC3 = 15
CODEC_WMA = 16
CODEC_WMA_PRO = 17
CODEC_WMA_LOSSLESS = 18
CODEC_APE = 19
CODEC_WAVPACK = 20
CODEC_TTA = 21
CODEC_MUSEPACK = 22
CODEC_EAC3 = 23
CODEC_SPEEX = 24
CHANNEL_MODE_UNKNOWN = 0
CHANNEL_MODE_MONO = 1
CHANNEL_MODE_STEREO = 2
CHANNEL_MODE_JOINT_STEREO = 3
CHANNEL_MODE_DUAL_CHANNEL = 4
CHANNEL_MODE_MULTICHANNEL = 5
TAG_NONE = 0
TAG_ID3V1 = 1
TAG_ID3V2_2 = 2
TAG_ID3V2_3 = 3
TAG_ID3V2_4 = 4
TAG_APE1 = 5
TAG_APE2 = 6
TAG_LYRICS3V1 = 7
TAG_LYRICS3V2 = 8
TAG_VORBIS_COMMENT = 9
TAG_MP4_ILST = 10
TAG_ASF_CONTENT = 11
TAG_ASF_EXTENDED = 12
TAG_ASF_METADATA_LIBRARY = 13
TAG_RIFF_INFO = 14
TAG_RIFF_BEXT = 15
TAG_RIFF_CART = 16
TAG_RIFF_DISP = 17
TAG_ID3V2_IN_CONTAINER = 18
TAG_AIFF_TEXT = 19
TAG_FLAC_PICTURES = 20
TAG_MP4_MDTA = 21
TAG_MP4_UDTA = 22
TAG_3GPP_ASSET = 23
TAG_MP4_CHAPTERS = 24
TAG_ASF_METADATA = 25
TAG_MUSEPACK_CHAPTERS = 26
TAG_MUSEPACK_GAIN = 27
TAG_POSITION_UNKNOWN = 0
TAG_POSITION_START = 1
TAG_POSITION_END = 2
TAG_POSITION_INSIDE = 3
FIELD_NONE = 0
FIELD_TITLE = 1
FIELD_ARTIST = 2
FIELD_ALBUM = 3
FIELD_ALBUM_ARTIST = 4
FIELD_COMPOSER = 5
FIELD_GENRE = 6
FIELD_YEAR = 7
FIELD_DATE = 8
FIELD_TRACK = 9
FIELD_TRACK_TOTAL = 10
FIELD_DISC = 11
FIELD_DISC_TOTAL = 12
FIELD_COMMENT = 13
FIELD_LYRICS = 14
FIELD_COPYRIGHT = 15
FIELD_ENCODER = 16
FIELD_BPM = 17
FIELD_ISRC = 18
FIELD_COMPILATION = 19
FIELD_RATING = 20
FIELD_REPLAYGAIN_TRACK = 21
FIELD_REPLAYGAIN_ALBUM = 22
PICTURE_OTHER = 0
PICTURE_FILE_ICON_32 = 1
PICTURE_OTHER_FILE_ICON = 2
PICTURE_FRONT_COVER = 3
PICTURE_BACK_COVER = 4
PICTURE_LEAFLET = 5
PICTURE_MEDIA = 6
PICTURE_LEAD_ARTIST = 7
PICTURE_ARTIST = 8
PICTURE_CONDUCTOR = 9
PICTURE_BAND = 10
PICTURE_COMPOSER = 11
PICTURE_LYRICIST = 12
PICTURE_RECORDING_LOCATION = 13
PICTURE_DURING_RECORDING = 14
PICTURE_DURING_PERFORMANCE = 15
PICTURE_SCREEN_CAPTURE = 16
PICTURE_BRIGHT_FISH = 17
PICTURE_ILLUSTRATION = 18
PICTURE_BAND_LOGO = 19
PICTURE_PUBLISHER_LOGO = 20
IMAGE_UNKNOWN = 0
IMAGE_JPEG = 1
IMAGE_PNG = 2
IMAGE_GIF = 3
IMAGE_BMP = 4
IMAGE_TIFF = 5
IMAGE_WEBP = 6
IMAGE_AVIF = 7
IMAGE_HEIF = 8
IMAGE_LINK = 9
STATE_ANALYZED = 1
STATE_MODIFIED = 2
STATE_SAVING = 3
STATE_INVALID = 4
ITEM_TEXT = 1
ITEM_URL = 2
ITEM_COMMENT = 3
ITEM_LYRICS = 4
ITEM_PICTURE = 5
ITEM_NUMBER = 6
ITEM_BINARY = 7
ITEM_CHAPTER = 8
ITEM_OPAQUE = 9
ENCODING_LATIN1 = 1
ENCODING_WINDOWS1252 = 2
ENCODING_UTF16 = 3
ENCODING_UTF16BE = 4
ENCODING_UTF8 = 5
ENCODING_FALLBACK = 6
TRANSFORM_UNSYNC = 1
TRANSFORM_ZLIB = 2
TRANSFORM_BASE64 = 4
TRANSFORM_OGG_PAGES = 8
VALUE_BYTES = 1
VALUE_RAW = 2
ITEM_KEY = 1
ITEM_DESCRIPTION = 2
ITEM_LANGUAGE = 3
ITEM_MIME = 4
PICTURE_TEXT_MIME = 1
PICTURE_TEXT_DESCRIPTION = 2
PICTURE_TEXT_LINK = 3
SAVE_NONE = 0
SAVE_IN_PLACE = 1
SAVE_REBUILD = 2
DIGEST_SCHEME = 1


class ErrorInfo(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("status", c_int32),
        ("file_position", c_int64),
        ("warning_count", c_int32),
        ("reserved", c_int32),
    ]


class CapabilitiesInfo(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("flags", c_int32),
        ("formats", c_int32),
        ("reserved", c_int32),
    ]


class Io(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("reserved", c_int32),
        ("user", c_void_p),
        ("size", c_void_p),
        ("read_at", c_void_p),
        ("extension_hint", c_void_p),
    ]


class Identity(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("container", c_int32),
        ("codec", c_int32),
        ("confidence", c_int32),
        ("raw_codec_id", c_int32),
        ("version", c_int32),
        ("layer", c_int32),
        ("profile", c_int32),
    ]


class CallOptions(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("reserved", c_int32),
        ("config", c_void_p),
        ("io", c_void_p),
        ("progress", c_void_p),
        ("user", c_void_p),
    ]


class AudioProperties(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("sample_rate", c_int32),
        ("channels", c_int32),
        ("channel_mode", c_int32),
        ("speaker_mask", c_int32),
        ("bits_per_sample", c_int32),
        ("bitrate_nominal", c_int32),
        ("bitrate_average", c_int32),
        ("vbr", c_int32),
        ("samples_exact", c_int32),
        ("encoder_delay", c_int32),
        ("encoder_padding", c_int32),
        ("samples", c_int64),
        ("duration_ms", c_int64),
        ("audio_start", c_int64),
        ("audio_end", c_int64),
        ("rate_multiplier", c_int32),
        ("reserved", c_int32),
    ]


class TagInfo(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("type", c_int32),
        ("position", c_int32),
        ("version_major", c_int32),
        ("version_minor", c_int32),
        ("damaged", c_int32),
        ("item_count", c_int32),
        ("picture_count", c_int32),
        ("offset", c_int64),
        ("length", c_int64),
    ]


class ItemInfo(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("kind", c_int32),
        ("encoding", c_int32),
        ("transform", c_int32),
        ("text_count", c_int32),
        ("number_count", c_int32),
        ("child_count", c_int32),
        ("value_type", c_int32),
        ("tag_id", c_int64),
        ("parent_id", c_int64),
        ("raw_offset", c_int64),
        ("raw_length", c_int64),
        ("value_size", c_int64),
    ]


class PictureInfo(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("type", c_int32),
        ("image_format", c_int32),
        ("width", c_int32),
        ("height", c_int32),
        ("depth", c_int32),
        ("linked", c_int32),
        ("reserved", c_int32),
        ("tag_id", c_int64),
        ("item_id", c_int64),
        ("size", c_int64),
    ]


class SaveReport(Structure):
    _fields_ = [
        ("struct_size", c_int32),
        ("strategy", c_int32),
        ("bytes_written", c_int64),
        ("warning_count", c_int32),
        ("info_count", c_int32),
    ]


# The functions of ag4.h: name, result, parameters.
_FUNCTIONS = [
    ("ag4_status_name", c_char_p, [c_int32]),
    ("ag4_error_get", c_int32, [c_void_p, POINTER(ErrorInfo)]),
    ("ag4_error_message", c_int32, [c_void_p, c_void_p, c_int32, POINTER(c_int32)]),
    ("ag4_error_structure_path", c_int32, [c_void_p, c_void_p, c_int32, POINTER(c_int32)]),
    ("ag4_error_warning", c_int32, [c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32)]),
    ("ag4_error_free", None, [c_void_p]),
    ("ag4_version", c_int32, []),
    ("ag4_abi_version", c_int32, []),
    ("ag4_capabilities", c_int32, [POINTER(CapabilitiesInfo)]),
    ("ag4_config_create", c_int32, [POINTER(c_void_p), POINTER(c_void_p)]),
    ("ag4_config_set_int", c_int32, [c_void_p, c_int32, c_int64, POINTER(c_void_p)]),
    ("ag4_config_set_string", c_int32, [c_void_p, c_int32, c_char_p, POINTER(c_void_p)]),
    ("ag4_config_get_int", c_int32, [c_void_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_config_get_string", c_int32, [c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_config_set_log_callback", c_int32, [c_void_p, c_void_p, c_void_p, POINTER(c_void_p)]),
    ("ag4_config_load", c_int32, [c_void_p, c_char_p, c_int32, POINTER(c_void_p)]),
    ("ag4_config_save", c_int32, [c_void_p, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_config_free", c_int32, [c_void_p]),
    ("ag4_close", c_int32, [c_void_p]),
    ("ag4_get_state", c_int32, [c_void_p, POINTER(c_int32)]),
    ("ag4_get_config", c_int32, [c_void_p, POINTER(c_void_p), POINTER(c_void_p)]),
    ("ag4_set_tag_rules", c_int32, [c_void_p, c_void_p, POINTER(c_void_p)]),
    ("ag4_recover", c_int32, [c_char_p, POINTER(CallOptions), POINTER(c_void_p)]),
    ("ag4_probe", c_int32, [c_char_p, POINTER(CallOptions), POINTER(Identity), POINTER(c_void_p)]),
    ("ag4_open", c_int32, [c_char_p, POINTER(CallOptions), POINTER(c_void_p), POINTER(c_void_p)]),
    ("ag4_open_w", c_int32, [c_void_p, POINTER(CallOptions), POINTER(c_void_p), POINTER(c_void_p)]),
    ("ag4_get_identity", c_int32, [c_void_p, POINTER(Identity), POINTER(c_void_p)]),
    ("ag4_get_audio_properties", c_int32, [c_void_p, POINTER(AudioProperties), POINTER(c_void_p)]),
    ("ag4_get_diagnostics", c_int32, [c_void_p, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_audio_ranges", c_int32, [c_void_p, POINTER(CallOptions), POINTER(c_int64), c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_field", c_int32, [c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_field_count", c_int32, [c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_field_value", c_int32, [c_void_p, c_int32, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_field_tag", c_int32, [c_void_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_get_named_field", c_int32, [c_void_p, c_char_p, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_named_field_count", c_int32, [c_void_p, c_char_p, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_named_field_value", c_int32, [c_void_p, c_char_p, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_edited_field", c_int32, [c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_edited_named_field", c_int32, [c_void_p, c_char_p, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_tag_field", c_int32, [c_void_p, c_int64, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_tag_field_count", c_int32, [c_void_p, c_int64, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_tag_field_value", c_int32, [c_void_p, c_int64, c_int32, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_list_tags", c_int32, [c_void_p, POINTER(c_int64), c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_tag_info", c_int32, [c_void_p, c_int64, POINTER(TagInfo), POINTER(c_void_p)]),
    ("ag4_remove_tag", c_int32, [c_void_p, c_int64, POINTER(c_void_p)]),
    ("ag4_add_tag", c_int32, [c_void_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_set_tag_field", c_int32, [c_void_p, c_int64, c_int32, c_char_p, POINTER(c_void_p)]),
    ("ag4_remove_tag_field", c_int32, [c_void_p, c_int64, c_int32, POINTER(c_void_p)]),
    ("ag4_set_item_text", c_int32, [c_void_p, c_int64, c_char_p, c_char_p, c_char_p, c_char_p, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_set_item_bytes", c_int32, [c_void_p, c_int64, c_char_p, c_char_p, c_char_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_append_item_text", c_int32, [c_void_p, c_int64, c_char_p, POINTER(c_void_p)]),
    ("ag4_replace_item_text", c_int32, [c_void_p, c_int64, c_char_p, POINTER(c_void_p)]),
    ("ag4_remove_item", c_int32, [c_void_p, c_int64, POINTER(c_void_p)]),
    ("ag4_list_items", c_int32, [c_void_p, c_int64, POINTER(c_int64), c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_list_child_items", c_int32, [c_void_p, c_int64, POINTER(c_int64), c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_item_info", c_int32, [c_void_p, c_int64, POINTER(ItemInfo), POINTER(c_void_p)]),
    ("ag4_get_item_string", c_int32, [c_void_p, c_int64, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_item_text", c_int32, [c_void_p, c_int64, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_item_number", c_int32, [c_void_p, c_int64, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_read_item_value", c_int32, [c_void_p, c_int64, POINTER(CallOptions), c_void_p, c_int32, POINTER(c_int32), POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_list_pictures", c_int32, [c_void_p, POINTER(c_int64), c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_get_picture_info", c_int32, [c_void_p, c_int64, POINTER(PictureInfo), POINTER(c_void_p)]),
    ("ag4_get_picture_string", c_int32, [c_void_p, c_int64, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_read_picture", c_int32, [c_void_p, c_int64, POINTER(CallOptions), c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_add_picture", c_int32, [c_void_p, c_int64, c_int32, c_char_p, c_char_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_add_picture_as", c_int32, [c_void_p, c_int64, c_int32, c_char_p, c_char_p, c_int32, c_int32, c_int32, c_int32, c_char_p, c_int32, POINTER(c_int64), POINTER(c_void_p)]),
    ("ag4_remove_picture", c_int32, [c_void_p, c_int64, POINTER(c_void_p)]),
    ("ag4_set_field", c_int32, [c_void_p, c_int32, c_char_p, POINTER(c_void_p)]),
    ("ag4_remove_field", c_int32, [c_void_p, c_int32, POINTER(c_void_p)]),
    ("ag4_set_named_field", c_int32, [c_void_p, c_char_p, c_char_p, POINTER(c_void_p)]),
    ("ag4_remove_named_field", c_int32, [c_void_p, c_char_p, POINTER(c_void_p)]),
    ("ag4_has_changes", c_int32, [c_void_p, POINTER(c_int32)]),
    ("ag4_discard_changes", c_int32, [c_void_p, POINTER(c_void_p)]),
    ("ag4_save_changes", c_int32, [c_void_p, POINTER(CallOptions), POINTER(SaveReport), POINTER(c_void_p)]),
    ("ag4_get_save_messages", c_int32, [c_void_p, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_audio_digest", c_int32, [c_void_p, c_int32, POINTER(CallOptions), c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_batch_analyze", c_int32, [POINTER(c_char_p), c_int32, POINTER(CallOptions), POINTER(c_void_p), POINTER(c_int32), POINTER(c_void_p)]),
    ("ag4_decode_text", c_int32, [c_char_p, c_int32, c_int32, c_void_p, c_int32, POINTER(c_int32), POINTER(c_void_p)]),
]
# AG4-GENERATED-END


def _load():
    name = "ag4.dll" if os.name == "nt" else "libag4.dylib" if sys.platform == "darwin" else "libag4.so"
    beside = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
    path = os.environ.get("AG4_LIBRARY") or (beside if os.path.exists(beside) else name)
    library = (ctypes.WinDLL if os.name == "nt" else ctypes.CDLL)(path)
    for function, result, parameters in _FUNCTIONS:
        f = getattr(library, function)
        f.restype = result
        f.argtypes = parameters
    return library


lib = _load()


class AudioGenieError(Exception):
    """A call failed.  status is one of the codes of this module (NOT_FOUND, ...), file_position the place in the file or -1."""

    def __init__(self, status, message, file_position):
        super().__init__(message)
        self.status = status
        self.file_position = file_position


def status_name(status):
    return lib.ag4_status_name(status).decode()


def version():
    """The version of the library as (major, minor, patch)."""
    v = lib.ag4_version()
    return v // 10000, v // 100 % 100, v % 100


def _utf8(text):
    if text is None:
        return None
    if "\0" in text:
        raise ValueError("a text for AudioGenie4 cannot hold a zero character")
    return text.encode("utf-8")


def _path(path):
    return _utf8(path) if isinstance(path, str) else os.fsencode(path) if os.name != "nt" else _utf8(os.fspath(path))


def _check(status, err):
    """Frees the error object, raises for an error and returns the warnings otherwise."""
    message, position, warnings = "", -1, []
    if err:
        try:
            info = ErrorInfo(struct_size=sizeof(ErrorInfo))
            if lib.ag4_error_get(err, byref(info)) >= 0:
                position = info.file_position
            message = _error_text(lambda b, n, needed: lib.ag4_error_message(err, b, n, needed))
            warnings = [_error_text(lambda b, n, needed: lib.ag4_error_warning(err, i, b, n, needed)) for i in range(info.warning_count)]
        finally:
            lib.ag4_error_free(err)
    if status < 0:
        raise AudioGenieError(status, status_name(status) + (": " + message if message else ""), position)
    return warnings


def _error_text(call):
    needed = c_int32()
    if call(None, 0, byref(needed)) < 0 or needed.value < 1:
        return ""
    buffer = ctypes.create_string_buffer(needed.value)
    return "" if call(buffer, needed.value, byref(needed)) < 0 else buffer.value.decode("utf-8")


def _call(function, *arguments):
    err = c_void_p()
    return _check(function(*arguments, byref(err)), err)


def _text(function, *arguments):
    """A text; None when there is none (NOT_FOUND)."""
    size = 256
    while True:
        buffer, needed, err = ctypes.create_string_buffer(size), c_int32(), c_void_p()
        status = function(*arguments, buffer, size, byref(needed), byref(err))
        if status == BUFFER_TOO_SMALL and needed.value > size:
            lib.ag4_error_free(err)
            size = needed.value
            continue
        if status == NOT_FOUND:
            lib.ag4_error_free(err)
            return None
        _check(status, err)
        return buffer.raw[:needed.value - 1].decode("utf-8")


def _bytes(function, *arguments, tail=()):
    needed = c_int32()
    _call(function, *arguments, None, 0, byref(needed), *tail)
    buffer = ctypes.create_string_buffer(max(needed.value, 1))
    if needed.value:
        _call(function, *arguments, buffer, needed.value, byref(needed), *tail)
    return buffer.raw[:needed.value]


def _ids(function, *arguments):
    count = c_int32()
    _call(function, *arguments, None, 0, byref(count))
    ids = (c_int64 * count.value)()
    if count.value:
        _call(function, *arguments, ids, count.value, byref(count))
    return list(ids)


def _new_id(function, *arguments):
    result = c_int64()
    _call(function, *arguments, byref(result))
    return result.value


def _options(config):
    return None if config is None else byref(CallOptions(struct_size=sizeof(CallOptions), config=config.handle))


def _info(kind, function, *arguments):
    result = kind(struct_size=sizeof(kind))
    _call(function, *arguments, byref(result))
    return result


def probe(path):
    """Identifies a file from its first bytes, without reading its tags: an Identity."""
    return _info(Identity, lib.ag4_probe, _path(path), None)


def recover(directory):
    """Repairs what interrupted saves left in a directory.  Returns a line for each file that was kept."""
    return _call(lib.ag4_recover, _path(directory), None)


def open_all(paths, config=None):
    """Opens many files on all cores: a list of (status, AudioFile or None).  Pass large collections in parts of a few hundred."""
    paths = [_path(p) for p in paths]
    files, statuses = (c_void_p * len(paths))(), (c_int32 * len(paths))()
    _call(lib.ag4_batch_analyze, (c_char_p * len(paths))(*paths), len(paths), _options(config), files, statuses)
    return [(status, AudioFile._of(handle) if handle else None) for status, handle in zip(statuses, files)]


class Config:
    """Settings and rules for the general fields.  Can be used for many files."""

    def __init__(self):
        self.handle = c_void_p()
        _call(lib.ag4_config_create, byref(self.handle))

    def load(self, text):
        """Applies lines "key = value".  Returns the warnings, for example about unknown keys."""
        return _call(lib.ag4_config_load, self.handle, _utf8(text), -1)

    def save(self):
        return _text(lib.ag4_config_save, self.handle)

    def set_int(self, option, value):
        _call(lib.ag4_config_set_int, self.handle, option, value)

    def get_int(self, option):
        return _new_id(lib.ag4_config_get_int, self.handle, option)

    def set_string(self, option, value):
        _call(lib.ag4_config_set_string, self.handle, option, _utf8(value))

    def get_string(self, option):
        return _text(lib.ag4_config_get_string, self.handle, option)

    def close(self):
        handle, self.handle = getattr(self, "handle", None), None
        if handle:
            lib.ag4_config_free(handle)

    __del__ = close

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


class Entry:
    """A tag, an item or a picture: its id, valid until the next save, and the fields of its structure in ag4.h (type, item_count, ...)."""

    def __init__(self, id, info, **more):
        self.id = id
        for name, _ in info._fields_[1:]:
            setattr(self, name, getattr(info, name))
        self.__dict__.update(more)

    def __repr__(self):
        return "Entry(%s)" % ", ".join("%s=%r" % i for i in self.__dict__.items())


class AudioFile:
    """An analyzed audio file.  Changes are collected and written by save(); until then the reading functions show the file as it was opened."""

    def __init__(self, path, config=None):
        self.handle = c_void_p()
        _call(lib.ag4_open, _path(path), _options(config), byref(self.handle))

    @classmethod
    def _of(cls, handle):
        self = cls.__new__(cls)
        self.handle = c_void_p(handle)
        return self

    def close(self):
        handle, self.handle = getattr(self, "handle", None), None
        if handle:
            lib.ag4_close(handle)

    __del__ = close

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    # ---- the file

    @property
    def identity(self):
        return _info(Identity, lib.ag4_get_identity, self.handle)

    @property
    def audio_properties(self):
        return _info(AudioProperties, lib.ag4_get_audio_properties, self.handle)

    @property
    def diagnostics(self):
        """What the analysis noticed, one line per entry."""
        return _text(lib.ag4_get_diagnostics, self.handle)

    def audio_digest(self, algorithm=DIGEST_MD5):
        """A hash of the audio data alone, which stays the same when tags change."""
        size = 32 if algorithm == DIGEST_SHA256 else 16
        buffer = ctypes.create_string_buffer(size)
        _call(lib.ag4_audio_digest, self.handle, algorithm, None, buffer, size, None)
        return buffer.raw

    # ---- the general fields: the library finds the right tags.  field: a constant (FIELD_TITLE) or a name ("MOOD")

    def get_field(self, field):
        """The value of a field, None if the file has none."""
        if isinstance(field, str):
            return _text(lib.ag4_get_named_field, self.handle, _utf8(field))
        return _text(lib.ag4_get_field, self.handle, field)

    def get_field_values(self, field):
        named = isinstance(field, str)
        field = _utf8(field) if named else field
        count = c_int32()
        _call(lib.ag4_get_named_field_count if named else lib.ag4_get_field_count, self.handle, field, byref(count))
        return [_text(lib.ag4_get_named_field_value if named else lib.ag4_get_field_value, self.handle, field, i) for i in range(count.value)]

    def set_field(self, field, value):
        if isinstance(field, str):
            _call(lib.ag4_set_named_field, self.handle, _utf8(field), _utf8(value))
        else:
            _call(lib.ag4_set_field, self.handle, field, _utf8(value))

    def remove_field(self, field):
        if isinstance(field, str):
            _call(lib.ag4_remove_named_field, self.handle, _utf8(field))
        else:
            _call(lib.ag4_remove_field, self.handle, field)

    def get_edited_field(self, field):
        """The value a field will have after the save."""
        if isinstance(field, str):
            return _text(lib.ag4_get_edited_named_field, self.handle, _utf8(field))
        return _text(lib.ag4_get_edited_field, self.handle, field)

    def set_tag_rules(self, config):
        """Gives the open file the rules of the general fields of a configuration."""
        _call(lib.ag4_set_tag_rules, self.handle, config.handle)

    # ---- single tags and their entries

    def tags(self):
        return [Entry(i, _info(TagInfo, lib.ag4_get_tag_info, self.handle, i)) for i in _ids(lib.ag4_list_tags, self.handle)]

    def add_tag(self, type):
        """Makes a new tag (TAG_ID3V2_4, ...) and returns its ID."""
        return _new_id(lib.ag4_add_tag, self.handle, type)

    def remove_tag(self, tag_id):
        _call(lib.ag4_remove_tag, self.handle, tag_id)

    def get_tag_field(self, tag_id, field):
        return _text(lib.ag4_get_tag_field, self.handle, tag_id, field)

    def set_tag_field(self, tag_id, field, value):
        _call(lib.ag4_set_tag_field, self.handle, tag_id, field, _utf8(value))

    def remove_tag_field(self, tag_id, field):
        _call(lib.ag4_remove_tag_field, self.handle, tag_id, field)

    def items(self, tag_id):
        return [self._item(i) for i in _ids(lib.ag4_list_items, self.handle, tag_id)]

    def child_items(self, item_id):
        """The entries inside an entry (chapters)."""
        return [self._item(i) for i in _ids(lib.ag4_list_child_items, self.handle, item_id)]

    def _item(self, id):
        info = _info(ItemInfo, lib.ag4_get_item_info, self.handle, id)
        key, description, language = (_text(lib.ag4_get_item_string, self.handle, id, which) for which in (ITEM_KEY, ITEM_DESCRIPTION, ITEM_LANGUAGE))
        texts = [_text(lib.ag4_get_item_text, self.handle, id, i) for i in range(info.text_count)]
        numbers = [_new_id(lib.ag4_get_item_number, self.handle, id, i) for i in range(info.number_count)]
        return Entry(id, info, key=key, description=description, language=language, texts=texts, numbers=numbers)

    def read_item_value(self, item_id):
        """The bytes of an entry, read from the file."""
        return _bytes(lib.ag4_read_item_value, self.handle, item_id, None, tail=(None,))

    def set_item_text(self, tag_id, key, value, description=None, language=None):
        """Changes or makes the entry with this key ("TPE4"; "TXXX" with a description) and returns its ID."""
        return _new_id(lib.ag4_set_item_text, self.handle, tag_id, _utf8(key), _utf8(description), _utf8(language), _utf8(value))

    def set_item_bytes(self, tag_id, key, value, description=None):
        return _new_id(lib.ag4_set_item_bytes, self.handle, tag_id, _utf8(key), _utf8(description), value, len(value))

    def append_item_text(self, item_id, value):
        _call(lib.ag4_append_item_text, self.handle, item_id, _utf8(value))

    def replace_item_text(self, item_id, value):
        _call(lib.ag4_replace_item_text, self.handle, item_id, _utf8(value))

    def remove_item(self, item_id):
        _call(lib.ag4_remove_item, self.handle, item_id)

    # ---- pictures

    def pictures(self):
        result = []
        for i in _ids(lib.ag4_list_pictures, self.handle):
            mime, description = (_text(lib.ag4_get_picture_string, self.handle, i, which) for which in (PICTURE_TEXT_MIME, PICTURE_TEXT_DESCRIPTION))
            result.append(Entry(i, _info(PictureInfo, lib.ag4_get_picture_info, self.handle, i), mime_type=mime, description=description))
        return result

    def read_picture(self, picture_id):
        """The bytes of the image, read from the file."""
        return _bytes(lib.ag4_read_picture, self.handle, picture_id, None)

    def add_picture(self, tag_id, type, image, description=None):
        """Adds a picture to a tag; the bytes are stored as they are.  type: PICTURE_FRONT_COVER, ..."""
        return _new_id(lib.ag4_add_picture, self.handle, tag_id, type, _utf8(description), image, len(image))

    def remove_picture(self, picture_id):
        _call(lib.ag4_remove_picture, self.handle, picture_id)

    # ---- saving

    @property
    def has_changes(self):
        changed = c_int32()
        _check(lib.ag4_has_changes(self.handle, byref(changed)), None)
        return bool(changed.value)

    def discard_changes(self):
        _call(lib.ag4_discard_changes, self.handle)

    def save(self, config=None):
        """Writes the changes and returns a SaveReport.  The audio data stay as they are.  Afterwards the IDs of tags, items and pictures are new."""
        return _info(SaveReport, lib.ag4_save_changes, self.handle, _options(config))

    @property
    def save_messages(self):
        """The warnings and infos of the last save, one per line."""
        return _text(lib.ag4_get_save_messages, self.handle)
