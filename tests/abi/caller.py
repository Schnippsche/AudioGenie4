# SPDX-License-Identifier: LGPL-2.1-or-later
"""The Python caller of the C ABI (plan M1.8): prints the lines of tests/abi/expected.txt.

Usage: python -I caller.py <path of ag4.dll or libag4.so>
"""
import ctypes
import os
import sys
import tempfile
from ctypes import POINTER, Structure, byref, c_char_p, c_int32, c_int64, c_void_p, create_string_buffer, sizeof


class ErrorInfo(Structure):
    _fields_ = [("struct_size", c_int32), ("status", c_int32), ("file_position", c_int64), ("warning_count", c_int32), ("reserved", c_int32)]


class Capabilities(Structure):
    _fields_ = [("struct_size", c_int32), ("flags", c_int32), ("formats", c_int32), ("reserved", c_int32)]


class CallOptions(Structure):
    _fields_ = [("struct_size", c_int32), ("reserved", c_int32), ("config", c_void_p), ("io", c_void_p), ("progress", c_void_p), ("user", c_void_p)]


# The sizes of the structures are part of the ABI: checked before any call.
assert ctypes.sizeof(ErrorInfo) == 24, ctypes.sizeof(ErrorInfo)
assert ctypes.sizeof(Capabilities) == 16, ctypes.sizeof(Capabilities)
assert ctypes.sizeof(CallOptions) == 8 + 4 * ctypes.sizeof(c_void_p), ctypes.sizeof(CallOptions)

WINDOWS = os.name == "nt"
lib = (ctypes.WinDLL if WINDOWS else ctypes.CDLL)(sys.argv[1])  # stdcall on Windows (the default of the header on x86), cdecl elsewhere
LogFn = (ctypes.WINFUNCTYPE if WINDOWS else ctypes.CFUNCTYPE)(None, c_void_p, c_int32, c_char_p)
PTR = POINTER(c_void_p)


def declare(name, restype, *argtypes):
    """Every function gets its types: without them ctypes passes Python integers as 32-bit values."""
    function = getattr(lib, name)
    function.restype = restype
    function.argtypes = list(argtypes)
    return function


status_name = declare("ag4_status_name", c_char_p, c_int32)
abi_version = declare("ag4_abi_version", c_int32)
library_version = declare("ag4_version", c_int32)
capabilities = declare("ag4_capabilities", c_int32, c_void_p)
config_create = declare("ag4_config_create", c_int32, PTR, PTR)
config_set_int = declare("ag4_config_set_int", c_int32, c_void_p, c_int32, c_int64, PTR)
config_set_string = declare("ag4_config_set_string", c_int32, c_void_p, c_int32, c_char_p, PTR)
config_get_int = declare("ag4_config_get_int", c_int32, c_void_p, c_int32, POINTER(c_int64), PTR)
config_get_string = declare("ag4_config_get_string", c_int32, c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32), PTR)
set_log_callback = declare("ag4_config_set_log_callback", c_int32, c_void_p, c_void_p, c_void_p, PTR)
config_load = declare("ag4_config_load", c_int32, c_void_p, c_char_p, c_int32, PTR)
config_save = declare("ag4_config_save", c_int32, c_void_p, c_void_p, c_int32, POINTER(c_int32), PTR)
config_free = declare("ag4_config_free", c_int32, c_void_p)
set_tag_rules = declare("ag4_set_tag_rules", c_int32, c_void_p, c_void_p, PTR)
get_field_tag = declare("ag4_get_field_tag", c_int32, c_void_p, c_int32, POINTER(c_int64), PTR)
get_named_field = declare("ag4_get_named_field", c_int32, c_void_p, c_char_p, c_void_p, c_int32, POINTER(c_int32), PTR)
get_named_field_count = declare("ag4_get_named_field_count", c_int32, c_void_p, c_char_p, POINTER(c_int32), PTR)
get_named_field_value = declare("ag4_get_named_field_value", c_int32, c_void_p, c_char_p, c_int32, c_void_p, c_int32, POINTER(c_int32), PTR)
get_edited_field = declare("ag4_get_edited_field", c_int32, c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32), PTR)
get_edited_named_field = declare("ag4_get_edited_named_field", c_int32, c_void_p, c_char_p, c_void_p, c_int32, POINTER(c_int32), PTR)
set_named_field = declare("ag4_set_named_field", c_int32, c_void_p, c_char_p, c_char_p, PTR)
remove_named_field = declare("ag4_remove_named_field", c_int32, c_void_p, c_char_p, PTR)
close_file = declare("ag4_close", c_int32, c_void_p)
error_get = declare("ag4_error_get", c_int32, c_void_p, POINTER(ErrorInfo))
error_message = declare("ag4_error_message", c_int32, c_void_p, c_void_p, c_int32, POINTER(c_int32))
error_warning = declare("ag4_error_warning", c_int32, c_void_p, c_int32, c_void_p, c_int32, POINTER(c_int32))
error_free = declare("ag4_error_free", None, c_void_p)
recover = declare("ag4_recover", c_int32, c_char_p, c_void_p, PTR)


class Identity(Structure):
    _fields_ = [("struct_size", c_int32), ("container", c_int32), ("codec", c_int32), ("confidence", c_int32),
                ("raw_codec_id", c_int32), ("version", c_int32), ("layer", c_int32), ("profile", c_int32)]


probe = declare("ag4_probe", c_int32, c_char_p, c_void_p, POINTER(Identity), PTR)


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


SizeFn = (ctypes.WINFUNCTYPE if WINDOWS else ctypes.CFUNCTYPE)(c_int32, c_void_p, POINTER(c_int64))
ReadFn = (ctypes.WINFUNCTYPE if WINDOWS else ctypes.CFUNCTYPE)(c_int32, c_void_p, c_int64, c_void_p, c_int32)


class Io(Structure):
    _fields_ = [("struct_size", c_int32), ("reserved", c_int32), ("user", c_void_p), ("size", SizeFn), ("read_at", ReadFn),
                ("extension_hint", c_char_p)]


assert sizeof(AudioProperties) == 88 and sizeof(TagInfo) == 48 and sizeof(ItemInfo) == 72 and sizeof(PictureInfo) == 56

U8P = POINTER(ctypes.c_uint8)
I32P = POINTER(c_int32)
I64P = POINTER(c_int64)
open_file = declare("ag4_open", c_int32, c_char_p, c_void_p, PTR, PTR)
get_identity = declare("ag4_get_identity", c_int32, c_void_p, POINTER(Identity), PTR)
get_audio_properties = declare("ag4_get_audio_properties", c_int32, c_void_p, POINTER(AudioProperties), PTR)
get_diagnostics = declare("ag4_get_diagnostics", c_int32, c_void_p, c_void_p, c_int32, I32P, PTR)
get_audio_ranges = declare("ag4_get_audio_ranges", c_int32, c_void_p, c_void_p, I64P, c_int32, I32P, PTR)
get_field = declare("ag4_get_field", c_int32, c_void_p, c_int32, c_void_p, c_int32, I32P, PTR)
batch_analyze = declare("ag4_batch_analyze", c_int32, POINTER(c_char_p), c_int32, c_void_p, POINTER(c_void_p), I32P, PTR)
get_field_count = declare("ag4_get_field_count", c_int32, c_void_p, c_int32, I32P, PTR)
list_tags = declare("ag4_list_tags", c_int32, c_void_p, I64P, c_int32, I32P, PTR)
get_tag_info = declare("ag4_get_tag_info", c_int32, c_void_p, c_int64, POINTER(TagInfo), PTR)
list_items = declare("ag4_list_items", c_int32, c_void_p, c_int64, I64P, c_int32, I32P, PTR)
get_item_info = declare("ag4_get_item_info", c_int32, c_void_p, c_int64, POINTER(ItemInfo), PTR)
get_item_string = declare("ag4_get_item_string", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
get_item_text = declare("ag4_get_item_text", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
list_pictures = declare("ag4_list_pictures", c_int32, c_void_p, I64P, c_int32, I32P, PTR)
get_picture_info = declare("ag4_get_picture_info", c_int32, c_void_p, c_int64, POINTER(PictureInfo), PTR)
get_picture_string = declare("ag4_get_picture_string", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)
read_picture = declare("ag4_read_picture", c_int32, c_void_p, c_int64, c_void_p, U8P, c_int32, I32P, PTR)
audio_digest = declare("ag4_audio_digest", c_int32, c_void_p, c_int32, c_void_p, U8P, c_int32, I32P, PTR)
FIELD_TITLE, FIELD_ARTIST, ITEM_KEY, PICTURE_TEXT_MIME = 1, 2, 1, 1
FIELD_NONE, FIELD_TRACK = 0, 9
set_field = declare("ag4_set_field", c_int32, c_void_p, c_int32, c_char_p, PTR)
has_changes = declare("ag4_has_changes", c_int32, c_void_p, I32P)
discard_changes = declare("ag4_discard_changes", c_int32, c_void_p, PTR)
get_state = declare("ag4_get_state", c_int32, c_void_p, I32P)
remove_tag = declare("ag4_remove_tag", c_int32, c_void_p, c_int64, PTR)
add_tag = declare("ag4_add_tag", c_int32, c_void_p, c_int32, I64P, PTR)
set_tag_field = declare("ag4_set_tag_field", c_int32, c_void_p, c_int64, c_int32, c_char_p, PTR)
set_item_text = declare("ag4_set_item_text", c_int32, c_void_p, c_int64, c_char_p, c_char_p, c_char_p, c_char_p, I64P, PTR)
remove_item = declare("ag4_remove_item", c_int32, c_void_p, c_int64, PTR)
get_tag_field = declare("ag4_get_tag_field", c_int32, c_void_p, c_int64, c_int32, c_void_p, c_int32, I32P, PTR)


class SaveReport(Structure):
    _fields_ = [("struct_size", c_int32), ("strategy", c_int32), ("bytes_written", c_int64), ("warning_count", c_int32), ("info_count", c_int32)]


assert sizeof(SaveReport) == 24
save_changes = declare("ag4_save_changes", c_int32, c_void_p, c_void_p, POINTER(SaveReport), PTR)
add_picture = declare("ag4_add_picture", c_int32, c_void_p, c_int64, c_int32, c_char_p, c_char_p, c_int32, I64P, PTR)
add_picture_as = declare("ag4_add_picture_as", c_int32, c_void_p, c_int64, c_int32, c_char_p, c_char_p, c_int32, c_int32, c_int32, c_int32, c_char_p, c_int32, I64P, PTR)
remove_picture = declare("ag4_remove_picture", c_int32, c_void_p, c_int64, PTR)
TAG_FLAC_PICTURES, PICTURE_TEXT_DESCRIPTION = 20, 2
# The image of the picture calls: the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked).
PNG_2X3 = (b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x00\x02\x00\x00\x00\x03\x08\x02\x00\x00\x00\x00\x00\x00\x00")
assert len(PNG_2X3) == 33

# An ID3v2.3 tag of 82 bytes, built from the ID3v2.3.0 structure: TIT2 "Title" (ISO-8859-1) and an APIC (image/png, front cover, no
# description) whose image is the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked).
TAGGED_HEADER = (b"ID3\x03\x00\x00\x00\x00\x00\x48" + b"TIT2\x00\x00\x00\x06\x00\x00\x00Title"
                 + b"APIC\x00\x00\x00\x2e\x00\x00\x00image/png\x00\x03\x00"
                 + b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x00\x02\x00\x00\x00\x03\x08\x02\x00\x00\x00\x00\x00\x00\x00")
assert len(TAGGED_HEADER) == 82


# A RIFF/WAVE file of 4,086 bytes, built from the RIFF 1.0 structure (little endian, a pad byte behind a chunk of odd size): the RIFF chunk
# (size 4,078) with "fmt " (PCM, 2 channels, 8,000 Hz, 32,000 bytes per second, block align 4, 16 bits), "data" (4,000 bytes) and LIST/INFO
# (34 bytes) with INAM "Title" and IART "Artist" (NUL-terminated; the 7 bytes of IART are followed by a pad byte).
WAV_BYTES = (b"RIFF\xee\x0f\x00\x00WAVE"
             + b"fmt \x10\x00\x00\x00\x01\x00\x02\x00\x40\x1f\x00\x00\x00\x7d\x00\x00\x04\x00\x10\x00"
             + b"data\xa0\x0f\x00\x00" + bytes(4000)
             + b"LIST\x22\x00\x00\x00INFO"
             + b"INAM\x06\x00\x00\x00Title\x00"
             + b"IART\x07\x00\x00\x00Artist\x00\x00")
assert len(WAV_BYTES) == 4086

# An AIFF file of 4,082 bytes, built from AIFF 1.3 (big endian, a pad byte behind a chunk of odd size): the FORM chunk (size 4,074) with COMM
# (2 channels, 1,000 frames, 16 bits, 8,000 Hz as the 80-bit extended 400B FA00 0000 0000 0000), NAME "Title" (a pad byte), AUTH "Artist" and SSND
# (offset 0, block size 0, 4,000 bytes of silence).
AIFF_BYTES = (b"FORM\x00\x00\x0f\xeaAIFF"
              + b"COMM\x00\x00\x00\x12\x00\x02\x00\x00\x03\xe8\x00\x10\x40\x0b\xfa\x00\x00\x00\x00\x00\x00\x00"
              + b"NAME\x00\x00\x00\x05Title\x00"
              + b"AUTH\x00\x00\x00\x06Artist"
              + b"SSND\x00\x00\x0f\xa8" + bytes(8) + bytes(4000))
assert len(AIFF_BYTES) == 4082


def flac_crc8(data):   # x^8 + x^2 + x + 1, initial value 0 (RFC 9639 9.1.8)
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def flac_crc16(data):   # x^16 + x^15 + x^2 + 1, initial value 0 (RFC 9639 9.3)
    crc = 0
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x8005) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def flac_frame(number):
    # fixed block size (FF F8), block size code 0b0110 = the 8-bit value 15 behind the frame number, sample rate code 0b0100 = 8 kHz, mono, 16 bits,
    # one CONSTANT subframe of the value 0 (header byte 0, the sample 0x0000)
    header = bytes([0xFF, 0xF8, 0x64, 0x08, number, 0x0F])
    frame = header + bytes([flac_crc8(header)]) + bytes([0, 0, 0])
    return frame + flac_crc16(frame).to_bytes(2, "big")


# A native FLAC file of 113 bytes, built from RFC 9639: "fLaC", STREAMINFO (not last; block sizes 16 / 16, frame sizes 0, 8,000 Hz, 1 channel, 16 bits,
# 32 samples, MD5 0), VORBIS_COMMENT (last; vendor "ag4", TITLE=Title and ARTIST=Artist), then two frames of 16 samples each.
FLAC_BYTES = (b"fLaC\x00\x00\x00\x22"
              + b"\x00\x10\x00\x10" + bytes(6) + b"\x01\xf4\x00\xf0\x00\x00\x00\x20" + bytes(16)
              + b"\x84\x00\x00\x2b"
              + b"\x03\x00\x00\x00ag4\x02\x00\x00\x00"
              + b"\x0b\x00\x00\x00TITLE=Title"
              + b"\x0d\x00\x00\x00ARTIST=Artist"
              + flac_frame(0) + flac_frame(1))
assert len(FLAC_BYTES) == 113


def box(kind, payload):   # size u32 (the header included), the type, the payload
    return (8 + len(payload)).to_bytes(4, "big") + kind + payload


def full_box(kind, flags, payload):   # version 0, flags u24 first
    return box(kind, flags.to_bytes(4, "big") + payload)


def be(*values):   # u32 values, big endian
    return b"".join(v.to_bytes(4, "big") for v in values)


# An ASF (.wma) file of 908 bytes, built from the ASF specification revision 01.20.03 (docs/formats/asf-sources.md) by tests/support/asf_builder.hpp and
# checked with tools/check/asf_reference.py, ffprobe and mutagen: the Header Object (File Properties, one audio Stream Properties Object, WMA 0x0161, 1 channel,
# 8,000 Hz, block alignment 100; an empty Header Extension Object; a Content Description Object with Title "Title" and Author "Artist"), then the Data Object
# with four data packets of 128 bytes (each holds one media object of 100 zero bytes; 100 ms per object, no preroll): 400 ms, 3,200 samples.
WMA_BYTES = bytes.fromhex(
    "3026b2758e66cf11a6d900aa0062ce6c5a01000000000000040000000102a1dcab8c47a9cf118ee400c00c2053656800"
    "000000000000e938910c1bbd814981c53aab1d9f2e768c0300000000000000803ed5deb19d0104000000000000000009"
    "3d000000000000093d00000000000000000000000000020000008000000080000000803e00009107dcb7b7a9cf118ee6"
    "00c00c2053656a00000000000000409e69f84d5bcf11a8fd00805f5c442b0057fb20555bcf11a8fd00805f5c442b0000"
    "0000000000001c0000000000000001000000000061010100401f0000d0070000640010000a0000000000010000000000"
    "b503bf5f2ea9cf118ee300c00c2053652e0000000000000011d2d3abbaa9cf118ee600c00c2053650600000000003326"
    "b2758e66cf11a6d900aa0062ce6c3c000000000000000c000e000000000000005400690074006c006500000041007200"
    "740069007300740000003626b2758e66cf11a6d900aa0062ce6c3202000000000000e938910c1bbd814981c53aab1d9f"
    "2e7604000000000000000101085d04000000006400810000000000086400000000000000000000000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000085d0464"
    "000000640081010000000008640000006400000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000085d04c800000064008102000000000864000000"
    "c80000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000000000085d042c010000640081030000000008640000002c010000000000000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
)

# A Monkey's Audio (.ape) file of 200 bytes, built from docs/formats/monkeys-audio-sources.md by tests/support/ape_builder.hpp (the export
# "abi_caller") and checked with tools/check/ape_audio_reference.py, ffprobe and mutagen: version 3.99, APE_DESCRIPTOR (52 bytes), APE_HEADER (level
# 2000, 73,728 blocks per frame, 4,000 blocks in the final frame, one frame, 16 bits, 1 channel, 8,000 Hz), a seek table of one entry, one frame of 16
# bytes, then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist": 4,000 samples, 500 ms.
APE_BYTES = bytes.fromhex(
    "4d414320960f000034000000180000000400000000000000100000000000000000000000817d6d31caeba3a5ca9bb6c0"
    "9bbd0b8ad007000000200100a00f00000100000010000100401f000050000000383ffffacee7ca0d1ccc258359924dee"
    "4150455441474558d00700004800000002000000000000a0000000000000000005000000000000005469746c65005469"
    "746c650600000000000000417274697374004172746973744150455441474558d0070000480000000200000000000080"
    "0000000000000000"
)


# A WavPack (.wv) file of 154 bytes, built from docs/formats/wavpack-sources.md by tests/support/wavpack_builder.hpp (the export "abi_caller")
# and checked with tools/check/wavpack_reference.py, ffprobe and mutagen: one stereo block (version 0x410, lossless, 16 bits, 44,100 Hz, 4,000
# samples, a bitstream of 16 bytes; the block is 50 bytes), then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist".
WV_BYTES = bytes.fromhex(
    "7776706b2a00000010040000a00f000000000000a00f00000118bc04dec0dec00a08eac1820eb08734ea1af869"
    "5bb57ddfb34150455441474558d00700004800000002000000000000a000000000000000000500000000000000"
    "5469746c65005469746c650600000000000000417274697374004172746973744150455441474558d007000048"
    "00000002000000000000800000000000000000"
)

# A WavPack DSD file of 68 bytes (the export "abi_caller_dsd"): one stereo block of 4,000 samples whose header says 44,100 Hz and carries the
# DSD flag, with the sub-block 0x0e (the shift 3): rate_multiplier 8, so the DSD data runs at 8 x 44,100 Hz.  No tag.
# An Ogg Opus file of 161 bytes (M2.6g), built with the pages of tools/check/ogg_reference.py (written from docs/formats/ogg-sources.md) and
# checked with it, ffprobe and mutagen: OpusHead (version 1, 1 channel, pre-skip 312, input rate 48,000 Hz, family 0) alone on the bos page,
# OpusTags (vendor "ag4", TITLE=Title, ARTIST=Artist) on the second page, two audio packets of 3 bytes on the eos page with the granule
# 312 + 2 x 960.
OGG_BYTES = bytes.fromhex(
    "4f676753000200000000000000000434474100000000436f8f0301134f707573486561640101380180bb000000"
    "00004f67675300000000000000000000043447410100000053305ec901334f7075735461677303000000616734"
    "020000000b0000005449544c453d5469746c650d0000004152544953543d4172746973744f6767530004b80800"
    "00000000000434474102000000b2d4c728020303f8fffef8fffe"
)


# A raw AAC (ADTS) file of 202 bytes (M2.6h), built here byte by byte from docs/formats/aac-sources.md and checked with tools/check/aac_reference.py,
# ffprobe (aac LC, 2 channels, 3 packets; the title and the artist of the ID3v1 tag) and mutagen (ADTS, 44,100 Hz, 2 channels, the ID3v2 TIT2):
# an ID3v2.3 tag of 26 bytes (TIT2 "Title"), three ADTS frames of 16 bytes (MPEG-4, LC, 44,100 Hz, channel configuration 2, no CRC, buffer
# fullness 0x7FF, one raw data block of 9 zero bytes: FF F1 50 80 02 1F FC) and an ID3v1 tag (title "V1title", artist "Artist", genre 255).
def aac_file():
    tit2 = b"TIT2" + (6).to_bytes(4, "big") + b"\x00\x00" + b"\x00Title"
    id3v2 = b"ID3\x03\x00\x00" + bytes([0, 0, 0, len(tit2)]) + tit2
    frame = bytes([0xFF, 0xF1, 0x50, 0x80, 0x02, 0x1F, 0xFC]) + bytes(9)
    v1 = bytearray(128)
    v1[0:3] = b"TAG"
    v1[3:10] = b"V1title"
    v1[33:39] = b"Artist"
    v1[127] = 0xFF
    return id3v2 + frame * 3 + bytes(v1)
WV_DSD_BYTES = bytes.fromhex(
    "7776706b3c00000010040000a00f000000000000a00f000000189c84dec0dec00e0803bd5f5850cf75d4627fa9"
    "4034ae25330a08ab929d8e44ebeaddad7819b313dc3f87"
)


# An MP4 (.m4a) file of 2,653 bytes, built from the QuickTime File Format Specification and the ISO box layouts of docs/formats/mp4-sources.md:
# ftyp (major brand "M4A "), moov with mvhd, one trak (tkhd, mdia with mdhd 8,000 Hz, hdlr soun, minf with smhd, dinf/dref and stbl: one ISO
# AudioSampleEntry "twos" (1 channel, 16 bits, 8,000 Hz), 1,000 samples of 2 bytes in one chunk at offset 653) and udta/meta (handler mdir) with
# the iTunes items (c)nam "Title" and (c)ART "Artist" (data type 1, UTF-8), then mdat with 2,000 zero bytes.
MATRIX = be(0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000)
M4A_MOOV = box(b"moov",
               full_box(b"mvhd", 0, be(0, 0, 8000, 1000, 0x10000) + b"\x01\x00" + bytes(10) + MATRIX + bytes(24) + be(2))
               + box(b"trak",
                     full_box(b"tkhd", 3, be(0, 0, 1, 0, 1000) + bytes(8) + b"\x00\x00\x00\x00\x01\x00\x00\x00" + MATRIX + be(0, 0))
                     + box(b"mdia",
                           full_box(b"mdhd", 0, be(0, 0, 8000, 1000) + b"\x55\xc4\x00\x00")
                           + full_box(b"hdlr", 0, be(0) + b"soun" + bytes(12) + b"\x00")
                           + box(b"minf",
                                 full_box(b"smhd", 0, bytes(4))
                                 + box(b"dinf", full_box(b"dref", 0, be(1) + full_box(b"url ", 1, b"")))
                                 + box(b"stbl",
                                       full_box(b"stsd", 0, be(1) + box(b"twos", bytes(6) + b"\x00\x01" + bytes(8)
                                                                        + b"\x00\x01\x00\x10\x00\x00\x00\x00" + be(8000 << 16)))
                                       + full_box(b"stts", 0, be(1, 1000, 1))
                                       + full_box(b"stsc", 0, be(1, 1, 1000, 1))
                                       + full_box(b"stsz", 0, be(2, 1000))
                                       + full_box(b"stco", 0, be(1, 653))))))
               + box(b"udta", full_box(b"meta", 0,
                                       full_box(b"hdlr", 0, be(0) + b"mdirappl" + bytes(8) + b"\x00")
                                       + box(b"ilst", box(b"\xa9nam", box(b"data", be(1, 0) + b"Title"))
                                             + box(b"\xa9ART", box(b"data", be(1, 0) + b"Artist"))))))
M4A_BYTES = box(b"ftyp", b"M4A " + be(0) + b"M4A isom") + M4A_MOOV + box(b"mdat", bytes(2000))
assert len(M4A_BYTES) == 2653 and M4A_BYTES[653:] == bytes(2000)


def string_or_status(status, buf):
    return buf.value.decode("utf-8") if status == 0 else status


def walk_handle(prefix, f):
    """The walk through the read path on one handle (the expected values come from the bytes above and the 200 frames behind them)."""
    def line(name, value):
        emit("%s.%s" % (prefix, name), value)

    needed = c_int32()
    count = c_int32()
    buf = create_string_buffer(256)
    p = AudioProperties(struct_size=sizeof(AudioProperties))
    get_audio_properties(f, byref(p), None)
    for name in ("sample_rate", "channels", "channel_mode", "bitrate_nominal", "samples", "samples_exact", "duration_ms", "audio_start", "audio_end"):
        line("props." + name, getattr(p, name))
    ident = Identity(struct_size=sizeof(Identity))
    get_identity(f, byref(ident), None)
    line("identity.container", ident.container)
    line("identity.codec", ident.codec)
    get_diagnostics(f, buf, 256, byref(needed), None)
    line("diagnostics.mention_padding", flag(b"padding" in buf.value))
    pairs = (c_int64 * 4)()
    line("ranges.status", get_audio_ranges(f, None, pairs, 2, byref(count), None))
    line("ranges.count", count.value)
    line("ranges.offset", pairs[0])
    line("ranges.length", pairs[1])
    line("field.title", string_or_status(get_field(f, FIELD_TITLE, buf, 256, byref(needed), None), buf))
    line("field.artist", string_or_status(get_field(f, FIELD_ARTIST, buf, 256, byref(needed), None), buf))
    get_field_count(f, FIELD_TITLE, byref(count), None)
    line("field.title_count", count.value)
    ids = (c_int64 * 4)()
    list_tags(f, ids, 4, byref(count), None)
    line("tags.count", count.value)
    tag = TagInfo(struct_size=sizeof(TagInfo))
    get_tag_info(f, ids[0], byref(tag), None)
    line("tag.type", tag.type)
    line("tag.position", tag.position)
    line("tag.items", tag.item_count)
    line("tag.pictures", tag.picture_count)
    line("tag.length", tag.length)
    list_items(f, ids[0], ids, 4, byref(count), None)
    line("items.count", count.value)
    first, second = ids[0], ids[1]
    item = ItemInfo(struct_size=sizeof(ItemInfo))
    get_item_info(f, first, byref(item), None)
    line("item0.key", string_or_status(get_item_string(f, first, ITEM_KEY, buf, 256, byref(needed), None), buf))
    line("item0.kind", item.kind)
    line("item0.text", string_or_status(get_item_text(f, first, 0, buf, 256, byref(needed), None), buf))
    get_item_info(f, second, byref(item), None)
    line("item1.key", string_or_status(get_item_string(f, second, ITEM_KEY, buf, 256, byref(needed), None), buf))
    line("item1.kind", item.kind)
    list_pictures(f, ids, 4, byref(count), None)
    line("pictures.count", count.value)
    pic = PictureInfo(struct_size=sizeof(PictureInfo))
    get_picture_info(f, ids[0], byref(pic), None)
    line("picture.type", pic.type)
    line("picture.format", pic.image_format)
    line("picture.width", pic.width)
    line("picture.height", pic.height)
    line("picture.depth", pic.depth)
    line("picture.size", pic.size)
    line("picture.mime", string_or_status(get_picture_string(f, ids[0], PICTURE_TEXT_MIME, buf, 256, byref(needed), None), buf))
    image = (ctypes.c_uint8 * 64)()
    line("picture.read", read_picture(f, ids[0], None, image, 64, byref(needed), None))
    line("picture.bytes", needed.value)
    line("picture.first_byte", image[0])
    digest = (ctypes.c_uint8 * 32)(*([0xAA] * 32))
    scheme = c_int32(0)
    line("digest.small", audio_digest(f, DIGEST_MD5, None, digest, 15, byref(scheme), None))
    line("digest.small_untouched", 1 if digest[0] == 0xAA else 0)
    line("digest.status", audio_digest(f, DIGEST_MD5, None, digest, 32, byref(scheme), None))
    line("digest.scheme", scheme.value)
    line("digest.md5", bytes(digest[:16]).hex())

OPT_LINKS, OPT_LINK_BASE_DIRECTORY, OPT_READ_BLOCK_SIZE, OPT_COPY_BLOCK_SIZE = 200, 202, 500, 501
OPT_DIGEST_ALGORITHM, OPT_LOG_LEVEL, OPT_MAX_PICTURES_PER_FILE = 600, 601, 102
DIGEST_MD5 = 1
OPT_ID3V2_VERSION, OPT_ID3V2_ENCODING, ID3V2_UTF8 = 402, 403, 4

lines = []


def emit(name, value):
    lines.append("%s=%s" % (name, value))


def flag(condition):
    return 1 if condition else 0


def message_not_empty(error):
    needed = c_int32()
    if error_message(error, None, 0, byref(needed)) != 0 or needed.value <= 1:
        return False
    buf = create_string_buffer(needed.value)
    return error_message(error, buf, needed.value, byref(needed)) == 0 and buf.raw[0] != 0


def warning_text(error, index):
    if not error:
        return ""
    buf = create_string_buffer(256)
    needed = c_int32()
    if error_warning(error, index, buf, 256, byref(needed)) != 0:
        return ""
    return buf.value.decode("utf-8")


emit("abi_version", abi_version())
emit("version", library_version())
for status in (0, 1, -100, -205, -207, -301, -308, -900, -1, 12345):
    emit("status.%d" % status, status_name(status).decode("ascii"))

caps = Capabilities(struct_size=ctypes.sizeof(Capabilities))
emit("caps.status", capabilities(byref(caps)))
emit("caps.flags_match_platform", flag(caps.flags == (1 if sys.platform.startswith("linux") else 0)))  # OFD locks: Linux only
emit("caps.formats", caps.formats)
caps.struct_size = 8
emit("caps.small_struct", capabilities(byref(caps)))
emit("caps.null", capabilities(None))

cfg = c_void_p()
err = c_void_p()
emit("cfg.create", config_create(byref(cfg), byref(err)))
for option in (OPT_ID3V2_VERSION, OPT_LINKS, OPT_READ_BLOCK_SIZE, OPT_COPY_BLOCK_SIZE, OPT_DIGEST_ALGORITHM, OPT_LOG_LEVEL, OPT_MAX_PICTURES_PER_FILE):
    value = c_int64(-1)
    config_get_int(cfg, option, byref(value), None)
    emit("default.%d" % option, value.value)

emit("set.402.4", config_set_int(cfg, OPT_ID3V2_VERSION, 4, None))
value = c_int64()
config_get_int(cfg, OPT_ID3V2_VERSION, byref(value), None)
emit("get.402", value.value)

err = c_void_p()
emit("set.402.5", config_set_int(cfg, OPT_ID3V2_VERSION, 5, byref(err)))
info = ErrorInfo(struct_size=ctypes.sizeof(ErrorInfo))
if err.value and error_get(err, byref(info)) == 0:
    emit("error.status", info.status)
    emit("error.info_size", info.struct_size)
    emit("error.position", info.file_position)
    emit("error.warnings", info.warning_count)
    emit("error.message_nonempty", flag(message_not_empty(err)))
else:
    emit("error.status", "no error object")
error_free(err)

emit("set.402.3", config_set_int(cfg, OPT_ID3V2_VERSION, 3, None))
emit("combo.utf8_with_v3", config_set_int(cfg, OPT_ID3V2_ENCODING, ID3V2_UTF8, None))
emit("set.402.4_again", config_set_int(cfg, OPT_ID3V2_VERSION, 4, None))
emit("combo.utf8_with_v4", config_set_int(cfg, OPT_ID3V2_ENCODING, ID3V2_UTF8, None))

text = "Käse/日本語"  # Kase with an a-umlaut, a slash and three Japanese characters: 15 bytes in UTF-8
emit("string.set", config_set_string(cfg, OPT_LINK_BASE_DIRECTORY, text.encode("utf-8"), None))
needed = c_int32()
config_get_string(cfg, OPT_LINK_BASE_DIRECTORY, None, 0, byref(needed), None)
emit("string.needed", needed.value)
small = create_string_buffer(b"\x55" * 8, 8)
emit("string.small", config_get_string(cfg, OPT_LINK_BASE_DIRECTORY, small, 8, byref(needed), None))
emit("string.small_untouched", flag(small.raw == b"\x55" * 8))
exact = create_string_buffer(16)
emit("string.exact", config_get_string(cfg, OPT_LINK_BASE_DIRECTORY, exact, 16, byref(needed), None))
emit("string.roundtrip", flag(exact.value.decode("utf-8") == text))

cfg2 = c_void_p()
emit("cfg2.create", config_create(byref(cfg2), None))
text_in = b"Id3v2Version = 4\nLinks = LocalFiles\n"
emit("load.status", config_load(cfg2, text_in, len(text_in), None))
config_get_int(cfg2, OPT_ID3V2_VERSION, byref(value), None)
emit("load.402", value.value)
config_get_int(cfg2, OPT_LINKS, byref(value), None)
emit("load.200", value.value)
emit("save.status", config_save(cfg2, None, 0, byref(needed), None))
saved = create_string_buffer(needed.value)
config_save(cfg2, saved, needed.value, byref(needed), None)
emit("save.mentions_version", flag(b"Id3v2Version = 4" in saved.value))

bad = b"NoSuchOption = 1\n"
err = c_void_p()
info = ErrorInfo(struct_size=ctypes.sizeof(ErrorInfo))
emit("unknown_key.status", config_load(cfg2, bad, len(bad), byref(err)))
if err.value and error_get(err, byref(info)) == 0:
    emit("unknown_key.warnings", info.warning_count)
emit("unknown_key.warning0", warning_text(err, 0))
error_free(err)

log_callback = LogFn(lambda user, level, message: None)  # alive for the whole run
emit("log.set", set_log_callback(cfg, log_callback, None, None))
emit("log.clear", set_log_callback(cfg, None, None, None))
emit("cfg.free", config_free(cfg))
emit("cfg2.free", config_free(cfg2))
emit("close.null", close_file(None))

directory = os.path.join(tempfile.gettempdir(), "ag4-abi-%d-Musik-ä" % os.getpid())
original = os.path.join(directory, "a.mp3")
temp = os.path.join(directory, ".a.mp3.ag4-00ff.tmp")
orphan = os.path.join(directory, ".c.mp3.ag4-00ff.tmp")
os.mkdir(directory)
for path in (original, temp):
    with open(path, "xb") as f:
        f.write(bytes(32))
encoded = directory.encode("utf-8")
emit("recover.clean", recover(encoded, None, None))
emit("recover.temp_removed", flag(not os.path.exists(temp)))
emit("recover.original_kept", flag(os.path.exists(original)))
with open(orphan, "xb") as f:
    f.write(bytes(32))
err = c_void_p()
emit("recover.keep", recover(encoded, None, byref(err)))
emit("recover.kept_file_still_there", flag(os.path.exists(orphan)))
emit("recover.keep_warning_ok", flag(warning_text(err, 0).startswith(".c.mp3.ag4-00ff.tmp")))
error_free(err)
emit("recover.null_directory", recover(None, None, None))
options = CallOptions(struct_size=8)
emit("recover.small_options", recover(encoded, byref(options), None))
# 200 frames of MPEG 1 Layer III, 128 kbit/s, 44.1 kHz, no padding: 417 bytes each, header FF FB 90 00
song = os.path.join(directory, "probe.mp3")
zero = os.path.join(directory, "zero.bin")
with open(song, "xb") as f:
    f.write((bytes([0xFF, 0xFB, 0x90, 0x00]) + bytes(413)) * 200)
with open(zero, "xb") as f:
    f.write(bytes(4096))
identity = Identity(struct_size=sizeof(Identity))
emit("probe.status", probe(song.encode("utf-8"), None, byref(identity), None))
emit("probe.container", identity.container)
emit("probe.codec", identity.codec)
emit("probe.version", identity.version)
emit("probe.layer", identity.layer)
emit("probe.profile", identity.profile)
emit("probe.confidence", identity.confidence)
identity = Identity(struct_size=sizeof(Identity))
emit("probe.zero.status", probe(zero.encode("utf-8"), None, byref(identity), None))
emit("probe.zero.container", identity.container)
emit("probe.zero.confidence", identity.confidence)
emit("probe.missing", probe(os.path.join(directory, "missing.mp3").encode("utf-8"), None, byref(identity), None))
small = Identity(struct_size=8)
emit("probe.small_struct", probe(song.encode("utf-8"), None, byref(small), None))

# the read path: the tag in front of the same frames, through the file and through custom I/O
tagged_bytes = TAGGED_HEADER + (bytes([0xFF, 0xFB, 0x90, 0x00]) + bytes(413)) * 200
tagged = os.path.join(directory, "tagged.mp3")
with open(tagged, "xb") as f:
    f.write(tagged_bytes)
handle = c_void_p()
emit("open.status", open_file(tagged.encode("utf-8"), None, byref(handle), None))
walk_handle("open", handle)
emit("open.close", close_file(handle))
handle = c_void_p(1)
emit("open.missing", open_file(os.path.join(directory, "missing.mp3").encode("utf-8"), None, byref(handle), None))
emit("open.missing_out_null", flag(not handle.value))
batch_paths = (c_char_p * 2)(tagged.encode("utf-8"), os.path.join(directory, "missing.mp3").encode("utf-8"))
batch_files = (c_void_p * 2)()
batch_statuses = (c_int32 * 2)(12345, 12345)
emit("batch.status", batch_analyze(batch_paths, 2, None, batch_files, batch_statuses, None))
emit("batch.0.status", batch_statuses[0])
title = create_string_buffer(64)
title_needed = c_int32()
emit("batch.0.title", string_or_status(get_field(batch_files[0], 1, title, 64, byref(title_needed), None), title))
emit("batch.1.status", batch_statuses[1])
emit("batch.1.null", flag(not batch_files[1]))
emit("batch.close", close_file(batch_files[0]))
reads = [0]


def io_size(user, out):
    out[0] = len(tagged_bytes)
    return 0


def io_read(user, offset, buf, length):
    reads[0] += 1
    if offset < 0 or offset >= len(tagged_bytes):
        return 0
    chunk = tagged_bytes[offset:offset + length]
    ctypes.memmove(buf, chunk, len(chunk))
    return len(chunk)


size_callback = SizeFn(io_size)   # alive while the handle exists
read_callback = ReadFn(io_read)
io = Io(struct_size=sizeof(Io), user=None, size=size_callback, read_at=read_callback, extension_hint=b"mp3")
io_options = CallOptions(struct_size=sizeof(CallOptions), io=ctypes.cast(ctypes.pointer(io), c_void_p))
handle = c_void_p()
emit("io.status", open_file(None, byref(io_options), byref(handle), None))
walk_handle("io", handle)
emit("io.callbacks_called", flag(reads[0] > 0))
emit("io.close", close_file(handle))
# a WAV file next to the tagged MP3: PCM, 1,000 frames of silence, LIST/INFO
wav_path = os.path.join(directory, "silence.wav")
with open(wav_path, "xb") as f:
    f.write(WAV_BYTES)
handle = c_void_p()
open_file(wav_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("wav.container", ident.container)
emit("wav.codec", ident.codec)
wav_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(wav_props), None)
emit("wav.samples", wav_props.samples)
wav_text = create_string_buffer(64)
wav_needed = c_int32()
emit("wav.title", string_or_status(get_field(handle, FIELD_TITLE, wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.artist", string_or_status(get_field(handle, FIELD_ARTIST, wav_text, 64, byref(wav_needed), None), wav_text))
# the write path of M4 on the same file: "Title" to "Saved title" grows the INFO list, which has no room behind it, so the file is rebuilt
emit("wav.save.set_title", set_field(handle, FIELD_TITLE, b"Saved title", None))
wav_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("wav.save.status", save_changes(handle, None, byref(wav_report), None))
emit("wav.save.strategy", wav_report.strategy)
wav_again = c_void_p()
emit("wav.save.reopen", open_file(wav_path.encode("utf-8"), None, byref(wav_again), None))
emit("wav.save.title", string_or_status(get_field(wav_again, FIELD_TITLE, wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.save.artist", string_or_status(get_field(wav_again, FIELD_ARTIST, wav_text, 64, byref(wav_needed), None), wav_text))
# the rules of the general fields: no tag to read, then the INFO list; the tag a field comes from
wav_rules = c_void_p()
wav_from = c_int64()
wav_first = (c_int64 * 1)()
wav_tag_count = c_int32()
config_create(byref(wav_rules), None)
emit("wav.rules.load", config_load(wav_rules, b"Wav.Read = None", 15, None))
emit("wav.rules.set", set_tag_rules(wav_again, wav_rules, None))
emit("wav.rules.title_none", string_or_status(get_field(wav_again, FIELD_TITLE, wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.rules.tag_none", get_field_tag(wav_again, FIELD_TITLE, byref(wav_from), None))
wav_both = b"Wav.Write = Info\nWav.Remove = Info"
emit("wav.rules.both", config_load(wav_rules, wav_both, len(wav_both), None))
config_load(wav_rules, b"Wav.Read = Info", 15, None)
set_tag_rules(wav_again, wav_rules, None)
emit("wav.rules.title", string_or_status(get_field(wav_again, FIELD_TITLE, wav_text, 64, byref(wav_needed), None), wav_text))
list_tags(wav_again, wav_first, 1, byref(wav_tag_count), None)
emit("wav.rules.tag", get_field_tag(wav_again, FIELD_TITLE, byref(wav_from), None))
emit("wav.rules.tag_is_info", 1 if wav_from.value == wav_first[0] and wav_from.value != 0 else 0)
# a map, a field by its name, and the value that waits for the save; nothing is saved
wav_map = b"Maps =\nMap.Info.Mood = IMOO\nMap.Info.AlbumArtist = IART"
wav_values = c_int32(-1)
emit("wav.map.bad", config_load(wav_rules, b"Map.Info.Mood = MOODS", 21, None))
emit("wav.map.load", config_load(wav_rules, wav_map, len(wav_map), None))
emit("wav.map.set", set_tag_rules(wav_again, wav_rules, None))
emit("wav.map.by_name", string_or_status(get_named_field(wav_again, b"albumartist", wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.map.set_mood", set_named_field(wav_again, b"Mood", b"calm", None))
emit("wav.map.edited", string_or_status(get_edited_named_field(wav_again, b"mood", wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.map.edited_title", string_or_status(get_edited_field(wav_again, FIELD_TITLE, wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.map.count", get_named_field_count(wav_again, b"Mood", byref(wav_values), None))
emit("wav.map.values", wav_values.value)
emit("wav.map.value", string_or_status(get_named_field_value(wav_again, b"Artist", 0, wav_text, 64, byref(wav_needed), None), wav_text))
emit("wav.map.remove_mood", remove_named_field(wav_again, b"Mood", None))
emit("wav.map.removed", get_edited_named_field(wav_again, b"Mood", wav_text, 64, byref(wav_needed), None))
emit("wav.map.discard", discard_changes(wav_again, None))
config_free(wav_rules)
# writing per tag on the reopened file: the INFO list, no ID3v1 tag, a key of three bytes, a field, the save
wav_tags = (c_int64 * 4)()
wav_count = c_int32()
wav_tid = c_int64()
wav_iid = c_int64()
emit("wav.tagedit.list", list_tags(wav_again, wav_tags, 4, byref(wav_count), None))
info_id = wav_tags[0]
emit("wav.tagedit.add_v1", add_tag(wav_again, 1, byref(wav_tid), None))
emit("wav.tagedit.key", set_item_text(wav_again, info_id, b"ABC", None, None, b"x", byref(wav_iid), None))
emit("wav.tagedit.set", set_tag_field(wav_again, info_id, FIELD_ARTIST, b"Per tag", None))
emit("wav.tagedit.save", save_changes(wav_again, None, byref(wav_report), None))
close_file(wav_again)
close_file(handle)
os.remove(wav_path)
# an AIFF file: 1,000 frames of silence, NAME and AUTH
aiff_path = os.path.join(directory, "silence.aiff")
with open(aiff_path, "xb") as f:
    f.write(AIFF_BYTES)
handle = c_void_p()
open_file(aiff_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("aiff.container", ident.container)
emit("aiff.codec", ident.codec)
aiff_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(aiff_props), None)
emit("aiff.samples", aiff_props.samples)
aiff_text = create_string_buffer(64)
aiff_needed = c_int32()
emit("aiff.title", string_or_status(get_field(handle, FIELD_TITLE, aiff_text, 64, byref(aiff_needed), None), aiff_text))
emit("aiff.artist", string_or_status(get_field(handle, FIELD_ARTIST, aiff_text, 64, byref(aiff_needed), None), aiff_text))
# the write path of M4 on the same file: "Title" to "Saved title" grows the NAME chunk, which has no room behind it, so the file is rebuilt
emit("aiff.save.set_title", set_field(handle, FIELD_TITLE, b"Saved title", None))
aiff_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("aiff.save.status", save_changes(handle, None, byref(aiff_report), None))
emit("aiff.save.strategy", aiff_report.strategy)
aiff_again = c_void_p()
emit("aiff.save.reopen", open_file(aiff_path.encode("utf-8"), None, byref(aiff_again), None))
emit("aiff.save.title", string_or_status(get_field(aiff_again, FIELD_TITLE, aiff_text, 64, byref(aiff_needed), None), aiff_text))
emit("aiff.save.artist", string_or_status(get_field(aiff_again, FIELD_ARTIST, aiff_text, 64, byref(aiff_needed), None), aiff_text))
# writing per tag on the reopened file: the run of NAME and AUTH, no second run, a key that is no text chunk, a field without a chunk, a non-ASCII value, a field, the save
aiff_tags = (c_int64 * 4)()
aiff_count = c_int32()
aiff_tid = c_int64()
aiff_iid = c_int64()
emit("aiff.tagedit.list", list_tags(aiff_again, aiff_tags, 4, byref(aiff_count), None))
text_id = aiff_tags[0]
emit("aiff.tagedit.add_text", add_tag(aiff_again, 19, byref(aiff_tid), None))
emit("aiff.tagedit.key", set_item_text(aiff_again, text_id, b"ABCD", None, None, b"x", byref(aiff_iid), None))
emit("aiff.tagedit.album", set_tag_field(aiff_again, text_id, 3, b"x", None))
emit("aiff.tagedit.ascii", set_tag_field(aiff_again, text_id, FIELD_ARTIST, "Caf\u00e9".encode("utf-8"), None))
emit("aiff.tagedit.set", set_tag_field(aiff_again, text_id, FIELD_ARTIST, b"Per tag", None))
emit("aiff.tagedit.save", save_changes(aiff_again, None, byref(aiff_report), None))
close_file(aiff_again)
close_file(handle)
os.remove(aiff_path)
# a native FLAC file: two frames of 16 samples, a Vorbis comment with TITLE and ARTIST
flac_path = os.path.join(directory, "silence.flac")
with open(flac_path, "xb") as f:
    f.write(FLAC_BYTES)
handle = c_void_p()
open_file(flac_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("flac.container", ident.container)
emit("flac.codec", ident.codec)
flac_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(flac_props), None)
emit("flac.samples", flac_props.samples)
flac_text = create_string_buffer(64)
flac_needed = c_int32()
emit("flac.title", string_or_status(get_field(handle, FIELD_TITLE, flac_text, 64, byref(flac_needed), None), flac_text))
emit("flac.artist", string_or_status(get_field(handle, FIELD_ARTIST, flac_text, 64, byref(flac_needed), None), flac_text))
# the write path of M4 on the same file: "Title" to "Saved title" grows the tag, which has no padding, so the file is rebuilt
emit("flac.save.set_title", set_field(handle, FIELD_TITLE, b"Saved title", None))
flac_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("flac.save.status", save_changes(handle, None, byref(flac_report), None))
emit("flac.save.strategy", flac_report.strategy)
flac_again = c_void_p()
emit("flac.save.reopen", open_file(flac_path.encode("utf-8"), None, byref(flac_again), None))
emit("flac.save.title", string_or_status(get_field(flac_again, FIELD_TITLE, flac_text, 64, byref(flac_needed), None), flac_text))
# writing per tag on the reopened file: the comment, no other tag type, a key that is no Vorbis field name, a field, the save
flac_tags = (c_int64 * 4)()
flac_count = c_int32()
flac_tid = c_int64()
flac_iid = c_int64()
emit("flac.tagedit.list", list_tags(flac_again, flac_tags, 4, byref(flac_count), None))
comment_id = flac_tags[0]
emit("flac.tagedit.add_v1", add_tag(flac_again, 1, byref(flac_tid), None))
emit("flac.tagedit.key", set_item_text(flac_again, comment_id, b"A=B", None, None, b"x", byref(flac_iid), None))
emit("flac.tagedit.set", set_tag_field(flac_again, comment_id, FIELD_ARTIST, b"Per tag", None))
emit("flac.tagedit.save", save_changes(flac_again, None, byref(flac_report), None))
close_file(flac_again)
# pictures: a run of PICTURE blocks is created, one picture is added and read back
fpic_handle = c_void_p()
flac_run = c_int64()
flac_pid = c_int64()
flac_pids = (c_int64 * 4)()
flac_pcount = c_int32()
emit("flac.pic.open", open_file(flac_path.encode("utf-8"), None, byref(fpic_handle), None))
emit("flac.pic.add_tag", add_tag(fpic_handle, TAG_FLAC_PICTURES, byref(flac_run), None))
emit("flac.pic.add_tag_again", add_tag(fpic_handle, TAG_FLAC_PICTURES, byref(flac_pid), None))
emit("flac.pic.add", add_picture(fpic_handle, flac_run.value, 3, b"front", PNG_2X3, 33, byref(flac_pid), None))
emit("flac.pic.save", save_changes(fpic_handle, None, byref(flac_report), None))
emit("flac.pic.close", close_file(fpic_handle))
fpic_handle = c_void_p()
emit("flac.pic.reopen", open_file(flac_path.encode("utf-8"), None, byref(fpic_handle), None))
emit("flac.pic.list", list_pictures(fpic_handle, flac_pids, 4, byref(flac_pcount), None))
emit("flac.pic.count", flac_pcount.value)
flac_pinfo = PictureInfo(struct_size=sizeof(PictureInfo))
emit("flac.pic.info", get_picture_info(fpic_handle, flac_pids[0], byref(flac_pinfo), None))
emit("flac.pic.type", flac_pinfo.type)
emit("flac.pic.width", flac_pinfo.width)
emit("flac.pic.height", flac_pinfo.height)
emit("flac.pic.description", string_or_status(get_picture_string(fpic_handle, flac_pids[0], PICTURE_TEXT_DESCRIPTION, flac_text, 64, byref(flac_needed), None), flac_text))
emit("flac.pic.remove", remove_picture(fpic_handle, flac_pids[0], None))
emit("flac.pic.remove_again", remove_picture(fpic_handle, flac_pids[0], None))
emit("flac.pic.close2", close_file(fpic_handle))
fpic_handle = c_void_p()
close_file(handle)
os.remove(flac_path)
# an MP4 file: one PCM track of 1,000 samples, the iTunes items (c)nam and (c)ART
m4a_path = os.path.join(directory, "silence.m4a")
with open(m4a_path, "xb") as f:
    f.write(M4A_BYTES)
handle = c_void_p()
open_file(m4a_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("mp4.container", ident.container)
emit("mp4.codec", ident.codec)
m4a_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(m4a_props), None)
emit("mp4.samples", m4a_props.samples)
m4a_text = create_string_buffer(64)
m4a_needed = c_int32()
emit("mp4.title", string_or_status(get_field(handle, FIELD_TITLE, m4a_text, 64, byref(m4a_needed), None), m4a_text))
emit("mp4.artist", string_or_status(get_field(handle, FIELD_ARTIST, m4a_text, 64, byref(m4a_needed), None), m4a_text))
close_file(handle)
os.remove(m4a_path)
# an ASF file: one WMA stream of 3,200 samples, the Title and Author of the Content Description Object
wma_path = os.path.join(directory, "silence.wma")
with open(wma_path, "xb") as f:
    f.write(WMA_BYTES)
handle = c_void_p()
open_file(wma_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("asf.container", ident.container)
emit("asf.codec", ident.codec)
wma_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(wma_props), None)
emit("asf.samples", wma_props.samples)
wma_text = create_string_buffer(64)
wma_needed = c_int32()
emit("asf.title", string_or_status(get_field(handle, FIELD_TITLE, wma_text, 64, byref(wma_needed), None), wma_text))
emit("asf.artist", string_or_status(get_field(handle, FIELD_ARTIST, wma_text, 64, byref(wma_needed), None), wma_text))
close_file(handle)
os.remove(wma_path)
# a Monkey's Audio file: one frame, 4,000 samples, the Title and Artist of the APEv2 tag
ape_path = os.path.join(directory, "silence.ape")
with open(ape_path, "xb") as f:
    f.write(APE_BYTES)
handle = c_void_p()
open_file(ape_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("ape.container", ident.container)
emit("ape.codec", ident.codec)
ape_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(ape_props), None)
emit("ape.sample_rate", ape_props.sample_rate)
emit("ape.channels", ape_props.channels)
emit("ape.bits_per_sample", ape_props.bits_per_sample)
emit("ape.samples", ape_props.samples)
emit("ape.duration_ms", ape_props.duration_ms)
ape_text = create_string_buffer(64)
ape_needed = c_int32()
emit("ape.title", string_or_status(get_field(handle, FIELD_TITLE, ape_text, 64, byref(ape_needed), None), ape_text))
emit("ape.artist", string_or_status(get_field(handle, FIELD_ARTIST, ape_text, 64, byref(ape_needed), None), ape_text))
# the Title goes into the APE tag (step 7a)
ape_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("ape.save.set_field", set_field(handle, FIELD_TITLE, b"New title", None))
emit("ape.save.status", save_changes(handle, None, byref(ape_report), None))
emit("ape.save.strategy", ape_report.strategy)
emit("ape.save.title", string_or_status(get_field(handle, FIELD_TITLE, ape_text, 64, byref(ape_needed), None), ape_text))
emit("ape.save.artist", string_or_status(get_field(handle, FIELD_ARTIST, ape_text, 64, byref(ape_needed), None), ape_text))
close_file(handle)
os.remove(ape_path)
# a WavPack file (lossless, tagged) and a WavPack DSD file (the multiplier of sub-block 0x0e)
wv_path = os.path.join(directory, "silence.wv")
with open(wv_path, "xb") as f:
    f.write(WV_BYTES)
handle = c_void_p()
open_file(wv_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("wv.container", ident.container)
emit("wv.codec", ident.codec)
emit("wv.version", ident.version)
emit("wv.profile", ident.profile)
wv_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(wv_props), None)
emit("wv.sample_rate", wv_props.sample_rate)
emit("wv.channels", wv_props.channels)
emit("wv.bits_per_sample", wv_props.bits_per_sample)
emit("wv.samples", wv_props.samples)
emit("wv.duration_ms", wv_props.duration_ms)
emit("wv.audio_start", wv_props.audio_start)
emit("wv.audio_end", wv_props.audio_end)
emit("wv.rate_multiplier", wv_props.rate_multiplier)
wv_text = create_string_buffer(64)
wv_needed = c_int32()
emit("wv.title", string_or_status(get_field(handle, FIELD_TITLE, wv_text, 64, byref(wv_needed), None), wv_text))
emit("wv.artist", string_or_status(get_field(handle, FIELD_ARTIST, wv_text, 64, byref(wv_needed), None), wv_text))
# the Title goes into the APE tag (step 7a)
wv_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("wv.save.set_field", set_field(handle, FIELD_TITLE, b"New title", None))
emit("wv.save.status", save_changes(handle, None, byref(wv_report), None))
emit("wv.save.strategy", wv_report.strategy)
emit("wv.save.title", string_or_status(get_field(handle, FIELD_TITLE, wv_text, 64, byref(wv_needed), None), wv_text))
emit("wv.save.artist", string_or_status(get_field(handle, FIELD_ARTIST, wv_text, 64, byref(wv_needed), None), wv_text))
close_file(handle)
os.remove(wv_path)
dsd_path = os.path.join(directory, "dsd.wv")
with open(dsd_path, "xb") as f:
    f.write(WV_DSD_BYTES)
handle = c_void_p()
open_file(dsd_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("wvdsd.container", ident.container)
emit("wvdsd.codec", ident.codec)
emit("wvdsd.profile", ident.profile)
dsd_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(dsd_props), None)
emit("wvdsd.sample_rate", dsd_props.sample_rate)
emit("wvdsd.channels", dsd_props.channels)
emit("wvdsd.bits_per_sample", dsd_props.bits_per_sample)
emit("wvdsd.samples", dsd_props.samples)
emit("wvdsd.rate_multiplier", dsd_props.rate_multiplier)
close_file(handle)
os.remove(dsd_path)
# an Ogg Opus file (M2.6g)
ogg_path = os.path.join(directory, "silence.opus")
with open(ogg_path, "xb") as f:
    f.write(OGG_BYTES)
handle = c_void_p()
open_file(ogg_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("ogg.container", ident.container)
emit("ogg.codec", ident.codec)
emit("ogg.version", ident.version)
ogg_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(ogg_props), None)
emit("ogg.sample_rate", ogg_props.sample_rate)
emit("ogg.channels", ogg_props.channels)
emit("ogg.samples", ogg_props.samples)
emit("ogg.duration_ms", ogg_props.duration_ms)
emit("ogg.encoder_delay", ogg_props.encoder_delay)
ogg_text = create_string_buffer(64)
ogg_needed = c_int32()
emit("ogg.title", string_or_status(get_field(handle, FIELD_TITLE, ogg_text, 64, byref(ogg_needed), None), ogg_text))
emit("ogg.artist", string_or_status(get_field(handle, FIELD_ARTIST, ogg_text, 64, byref(ogg_needed), None), ogg_text))
close_file(handle)
os.remove(ogg_path)
# a raw AAC (ADTS) file (M2.6h)
aac_path = os.path.join(directory, "silence.aac")
with open(aac_path, "xb") as f:
    f.write(aac_file())
handle = c_void_p()
open_file(aac_path.encode("utf-8"), None, byref(handle), None)
ident = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(ident), None)
emit("aac.container", ident.container)
emit("aac.codec", ident.codec)
emit("aac.version", ident.version)
emit("aac.profile", ident.profile)
aac_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(aac_props), None)
emit("aac.sample_rate", aac_props.sample_rate)
emit("aac.channels", aac_props.channels)
emit("aac.bits_per_sample", aac_props.bits_per_sample)
emit("aac.vbr", aac_props.vbr)
emit("aac.samples", aac_props.samples)
emit("aac.samples_exact", aac_props.samples_exact)
emit("aac.duration_ms", aac_props.duration_ms)
emit("aac.audio_start", aac_props.audio_start)
emit("aac.audio_end", aac_props.audio_end)
aac_text = create_string_buffer(64)
aac_needed = c_int32()
emit("aac.title", string_or_status(get_field(handle, FIELD_TITLE, aac_text, 64, byref(aac_needed), None), aac_text))
emit("aac.artist", string_or_status(get_field(handle, FIELD_ARTIST, aac_text, 64, byref(aac_needed), None), aac_text))
close_file(handle)
os.remove(aac_path)
# writing per tag in a raw AAC file (step 7b): a copy of the file above; the general field calls are refused there
aw_path = os.path.join(directory, "aac_write.aac")
with open(aw_path, "xb") as f:
    f.write(aac_file())
handle = c_void_p()
emit("aac_write.open", open_file(aw_path.encode("utf-8"), None, byref(handle), None))
emit("aac_write.set_field", set_field(handle, FIELD_TITLE, b"New title", None))
aw_tags = (c_int64 * 4)()
aw_count = c_int32()
emit("aac_write.list", list_tags(handle, aw_tags, 4, byref(aw_count), None))
emit("aac_write.tags", aw_count.value)
emit("aac_write.remove_id3v2", remove_tag(handle, aw_tags[0], None))
aw_id3 = c_int64()
aw_ape = c_int64()
emit("aac_write.add_id3v2", add_tag(handle, 3, byref(aw_id3), None))
emit("aac_write.set_title", set_tag_field(handle, aw_id3, FIELD_TITLE, "F\u00fcr AAC".encode("utf-8"), None))
emit("aac_write.add_ape2", add_tag(handle, 6, byref(aw_ape), None))
emit("aac_write.ape_title", set_tag_field(handle, aw_ape, FIELD_TITLE, b"APE title", None))
aw_report = SaveReport(struct_size=sizeof(SaveReport))
emit("aac_write.save", save_changes(handle, None, byref(aw_report), None))
emit("aac_write.save.strategy", aw_report.strategy)
emit("aac_write.close", close_file(handle))
handle = c_void_p()
emit("aac_write.reopen", open_file(aw_path.encode("utf-8"), None, byref(handle), None))
aw_tags = (c_int64 * 4)()
emit("aac_write.reopen.list", list_tags(handle, aw_tags, 4, byref(aw_count), None))
emit("aac_write.reopen.tags", aw_count.value)
aw_text = create_string_buffer(64)
aw_needed = c_int32()
for k in range(3):
    aw_info = TagInfo(struct_size=sizeof(TagInfo))
    get_tag_info(handle, aw_tags[k], byref(aw_info), None)
    emit("aac_write.reopen.tag%d.type" % k, aw_info.type)
    emit("aac_write.reopen.tag%d.title" % k,
         string_or_status(get_tag_field(handle, aw_tags[k], FIELD_TITLE, aw_text, 64, byref(aw_needed), None), aw_text))
emit("aac_write.reopen.close", close_file(handle))
os.remove(aw_path)
# a TTA file of one frame (step 11): "one_sample" of tools/check/tta_reference.py; a general field makes an APE tag there
tta_path = os.path.join(directory, "song.tta")
with open(tta_path, "xb") as f:
    f.write(bytes.fromhex("54544131010002001000401f0000010000008945e56228000000cd58c2440b30557a9fc4e913385d82a7ccf11b40658aafd4f923486d92b7dc062b50759abfe40e33b1e59469"))
handle = c_void_p()
emit("tta.open", open_file(tta_path.encode("utf-8"), None, byref(handle), None))
tta_id = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(tta_id), None)
emit("tta.container", tta_id.container)
emit("tta.codec", tta_id.codec)
tta_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(tta_props), None)
emit("tta.sample_rate", tta_props.sample_rate)
emit("tta.samples", tta_props.samples)
emit("tta.audio_end", tta_props.audio_end)
emit("tta.set_field", set_field(handle, FIELD_TITLE, b"TTA title", None))
emit("tta.save", save_changes(handle, None, None, None))
emit("tta.close", close_file(handle))
handle = c_void_p()
emit("tta.reopen", open_file(tta_path.encode("utf-8"), None, byref(handle), None))
tta_tags = (c_int64 * 2)()
tta_count = c_int32()
list_tags(handle, tta_tags, 2, byref(tta_count), None)
emit("tta.reopen.tags", tta_count.value)
tta_info = TagInfo(struct_size=sizeof(TagInfo))
get_tag_info(handle, tta_tags[0], byref(tta_info), None)
emit("tta.reopen.type", tta_info.type)
tta_text = create_string_buffer(64)
tta_needed = c_int32()
emit("tta.reopen.title", string_or_status(get_field(handle, FIELD_TITLE, tta_text, 64, byref(tta_needed), None), tta_text))
emit("tta.reopen.close", close_file(handle))
os.remove(tta_path)
# a Musepack file (step 12): "sv8_small" of tools/check/musepack_reference.py, with a gain value and a chapter; a general field makes an APE tag there
mpc_path = os.path.join(directory, "song.mpc")
with open(mpc_path, "xb") as f:
    f.write(bytes.fromhex("4d50434b53480eb5668ef608868d20001a1b52470c014e8f59f53c0060c1454907a0011e01534f098080808080204150170b30557a9fc4e913385d82a7ccf11b40658aafd453540e0100df092e53789dc2e711435433876800000000d00700001200000001000000000000a0000000000000000004000000000000005469746c650050617274534503"))
handle = c_void_p()
emit("mpc.open", open_file(mpc_path.encode("utf-8"), None, byref(handle), None))
mpc_id = Identity(struct_size=sizeof(Identity))
get_identity(handle, byref(mpc_id), None)
emit("mpc.container", mpc_id.container)
emit("mpc.codec", mpc_id.codec)
mpc_props = AudioProperties(struct_size=sizeof(AudioProperties))
get_audio_properties(handle, byref(mpc_props), None)
emit("mpc.sample_rate", mpc_props.sample_rate)
emit("mpc.samples", mpc_props.samples)
emit("mpc.audio_end", mpc_props.audio_end)
emit("mpc.set_field", set_field(handle, FIELD_TITLE, b"Musepack title", None))
emit("mpc.save", save_changes(handle, None, None, None))
emit("mpc.close", close_file(handle))
handle = c_void_p()
emit("mpc.reopen", open_file(mpc_path.encode("utf-8"), None, byref(handle), None))
mpc_tags = (c_int64 * 4)()
mpc_count = c_int32()
list_tags(handle, mpc_tags, 4, byref(mpc_count), None)
emit("mpc.reopen.tags", mpc_count.value)
for i in range(mpc_count.value):
    mpc_info = TagInfo(struct_size=sizeof(TagInfo))
    get_tag_info(handle, mpc_tags[i], byref(mpc_info), None)
    emit("mpc.reopen.type.%d" % i, mpc_info.type)
mpc_text = create_string_buffer(64)
mpc_needed = c_int32()
emit("mpc.reopen.title", string_or_status(get_field(handle, FIELD_TITLE, mpc_text, 64, byref(mpc_needed), None), mpc_text))
emit("mpc.reopen.gain", string_or_status(get_field(handle, 21, mpc_text, 64, byref(mpc_needed), None), mpc_text))
emit("mpc.reopen.close", close_file(handle))
os.remove(mpc_path)
# the write path of M3 on a copy of the tagged file: Title and Track are set, the tag grows (a rebuild), the audio stays the same bytes
saved_path = os.path.join(directory, "saved.mp3")
with open(saved_path, "xb") as f:
    f.write(tagged_bytes)


def md5_hex(f):
    out = (ctypes.c_uint8 * 32)()
    scheme = c_int32(0)
    audio_digest(f, DIGEST_MD5, None, out, 32, byref(scheme), None)
    return bytes(out[:16]).hex()


handle = c_void_p()
emit("save.open", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("save.null_value", set_field(handle, FIELD_TITLE, None, None))
emit("save.field_none", set_field(handle, FIELD_NONE, b"x", None))
emit("save.set_title", set_field(handle, FIELD_TITLE, b"Saved", None))
emit("save.set_track", set_field(handle, FIELD_TRACK, b"5", None))
changed, state = c_int32(-1), c_int32(0)
has_changes(handle, byref(changed))
emit("save.has_changes", changed.value)
get_state(handle, byref(state))
emit("save.state", state.value)
save_text = create_string_buffer(64)
save_needed = c_int32()
emit("save.title_before", string_or_status(get_field(handle, FIELD_TITLE, save_text, 64, byref(save_needed), None), save_text))
report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("save.status", save_changes(handle, None, byref(report), None))
emit("save.strategy", report.strategy)
emit("save.bytes_written_positive", flag(report.bytes_written > 0))
emit("save.warnings", report.warning_count)
get_state(handle, byref(state))
emit("save.state_after", state.value)
changed = c_int32(-1)
has_changes(handle, byref(changed))
emit("save.has_changes_after", changed.value)
emit("save.title", string_or_status(get_field(handle, FIELD_TITLE, save_text, 64, byref(save_needed), None), save_text))
emit("save.track", string_or_status(get_field(handle, FIELD_TRACK, save_text, 64, byref(save_needed), None), save_text))
emit("save.digest.md5", md5_hex(handle))
again = c_void_p()
emit("save.reopen", open_file(saved_path.encode("utf-8"), None, byref(again), None))
emit("save.reopen.title", string_or_status(get_field(again, FIELD_TITLE, save_text, 64, byref(save_needed), None), save_text))
emit("save.reopen.track", string_or_status(get_field(again, FIELD_TRACK, save_text, 64, byref(save_needed), None), save_text))
close_file(again)
report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("save.no_change.status", save_changes(handle, None, byref(report), None))
emit("save.no_change.strategy", report.strategy)
emit("save.discard", discard_changes(handle, None))
emit("save.close", close_file(handle))
# writing per tag: a fresh copy of the same bytes; the refusals of the calls per tag and per item
with open(saved_path, "wb") as f:
    f.write(tagged_bytes)
handle = c_void_p()
new_id = c_int64()
emit("tagedit.open", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("tagedit.null", remove_tag(None, 1, None))
emit("tagedit.unknown", remove_tag(handle, 999999, None))
emit("tagedit.add_v2_2", add_tag(handle, 2, byref(new_id), None))
emit("tagedit.set_field_unknown_tag", set_tag_field(handle, 999999, FIELD_TITLE, b"x", None))
emit("tagedit.set_item_unknown_tag", set_item_text(handle, 999999, b"TXXX", b"d", None, b"x", byref(new_id), None))
emit("tagedit.remove_item_unknown", remove_item(handle, 999999, None))
emit("tagedit.field_unknown_tag", string_or_status(get_tag_field(handle, 999999, FIELD_TITLE, save_text, 64, byref(save_needed), None), save_text))
emit("tagedit.add_ape1", add_tag(handle, 5, byref(new_id), None))
emit("tagedit.add_ape2", add_tag(handle, 6, byref(new_id), None))
item_id = c_int64()
emit("tagedit.ape_item_language", set_item_text(handle, new_id.value, b"Title", None, b"eng", b"x", byref(item_id), None))
emit("tagedit.ape_item_empty", set_item_text(handle, new_id.value, b"Title", None, None, b"", byref(item_id), None))
emit("tagedit.ape_item_key", set_item_text(handle, new_id.value, b"TAG", None, None, b"x", byref(item_id), None))
emit("tagedit.close", close_file(handle))
# the picture calls on a fresh copy: its ID3v2 tag holds an APIC with an empty description
with open(saved_path, "wb") as f:
    f.write(tagged_bytes)
handle = c_void_p()
pic_tags = (c_int64 * 4)()
pic_ids = (c_int64 * 4)()
pic_count = c_int32()
pic_added = c_int64()
pic_text = create_string_buffer(256)
pic_needed = c_int32()
pic_image = (ctypes.c_uint8 * 64)()
emit("tagedit.pic.open", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("tagedit.pic.list_tags", list_tags(handle, pic_tags, 4, byref(pic_count), None))
emit("tagedit.pic.tags", pic_count.value)
emit("tagedit.pic.list", list_pictures(handle, pic_ids, 4, byref(pic_count), None))
emit("tagedit.pic.count", pic_count.value)
old_picture = pic_ids[0]
emit("tagedit.pic.add_empty", add_picture(handle, pic_tags[0], 3, b"", PNG_2X3, 33, byref(pic_added), None))
emit("tagedit.pic.add_x", add_picture(handle, pic_tags[0], 3, b"x", PNG_2X3, 33, byref(pic_added), None))
emit("tagedit.pic.add_x_again", add_picture(handle, pic_tags[0], 3, b"x", PNG_2X3, 33, None, None))
emit("tagedit.pic.add_type21", add_picture(handle, pic_tags[0], 21, b"y", PNG_2X3, 33, None, None))
emit("tagedit.pic.add_zeros", add_picture(handle, pic_tags[0], 3, b"y", bytes(16), 16, byref(pic_added), None))
emit("tagedit.pic.remove_zeros", remove_picture(handle, pic_added.value, None))
emit("tagedit.pic.add_as_bad", add_picture_as(handle, pic_tags[0], 3, b"image/x", b"y", -2, -1, -1, -1, bytes(16), 16, None, None))
emit("tagedit.pic.add_as", add_picture_as(handle, pic_tags[0], 3, b"image/x", b"y", 1, 2, 3, 4, bytes(16), 16, byref(pic_added), None))
emit("tagedit.pic.remove_as", remove_picture(handle, pic_added.value, None))
pic_info = PictureInfo(struct_size=sizeof(PictureInfo))
emit("tagedit.pic.info_added", get_picture_info(handle, pic_added.value, byref(pic_info), None))
emit("tagedit.pic.remove_old", remove_picture(handle, old_picture, None))
emit("tagedit.pic.remove_old_again", remove_picture(handle, old_picture, None))
pic_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("tagedit.pic.save", save_changes(handle, None, byref(pic_report), None))
emit("tagedit.pic.close", close_file(handle))
handle = c_void_p()
emit("tagedit.pic.reopen", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("tagedit.pic.reopen.list", list_pictures(handle, pic_ids, 4, byref(pic_count), None))
emit("tagedit.pic.reopen.count", pic_count.value)
pic_info = PictureInfo(struct_size=sizeof(PictureInfo))
emit("tagedit.pic.reopen.info", get_picture_info(handle, pic_ids[0], byref(pic_info), None))
emit("tagedit.pic.reopen.type", pic_info.type)
emit("tagedit.pic.reopen.width", pic_info.width)
emit("tagedit.pic.reopen.height", pic_info.height)
emit("tagedit.pic.reopen.mime", string_or_status(get_picture_string(handle, pic_ids[0], PICTURE_TEXT_MIME, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.pic.reopen.description", string_or_status(get_picture_string(handle, pic_ids[0], PICTURE_TEXT_DESCRIPTION, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.pic.reopen.read", read_picture(handle, pic_ids[0], None, pic_image, 64, byref(pic_needed), None))
emit("tagedit.pic.reopen.bytes", pic_needed.value)
emit("tagedit.pic.reopen.same", flag(bytes(pic_image[:33]) == PNG_2X3))
emit("tagedit.pic.reopen.close", close_file(handle))
# a general field and an item per tag in one set of changes, on a fresh copy: both are written
with open(saved_path, "wb") as f:
    f.write(tagged_bytes)
handle = c_void_p()
mix_tags = (c_int64 * 4)()
mix_items = (c_int64 * 4)()
mix_count = c_int32()
mix_item = c_int64()
emit("tagedit.mix.open", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("tagedit.mix.list_tags", list_tags(handle, mix_tags, 4, byref(mix_count), None))
emit("tagedit.mix.set_field", set_field(handle, FIELD_TITLE, b"Mixed title", None))
emit("tagedit.mix.set_item", set_item_text(handle, mix_tags[0], b"TXXX", b"d", None, b"x", byref(mix_item), None))
mix_report = SaveReport(struct_size=sizeof(SaveReport), strategy=-1)
emit("tagedit.mix.save", save_changes(handle, None, byref(mix_report), None))
emit("tagedit.mix.close", close_file(handle))
handle = c_void_p()
emit("tagedit.mix.reopen", open_file(saved_path.encode("utf-8"), None, byref(handle), None))
emit("tagedit.mix.reopen.title", string_or_status(get_field(handle, FIELD_TITLE, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.mix.reopen.list_tags", list_tags(handle, mix_tags, 4, byref(mix_count), None))
emit("tagedit.mix.reopen.list_items", list_items(handle, mix_tags[0], mix_items, 4, byref(mix_count), None))
emit("tagedit.mix.reopen.items", mix_count.value)
emit("tagedit.mix.reopen.key", string_or_status(get_item_string(handle, mix_items[2], 1, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.mix.reopen.description", string_or_status(get_item_string(handle, mix_items[2], 2, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.mix.reopen.text", string_or_status(get_item_text(handle, mix_items[2], 0, pic_text, 256, byref(pic_needed), None), pic_text))
emit("rating.set", set_field(handle, 20, b"196", None))
emit("rating.gain_set", set_field(handle, 21, b"-6.50 dB", None))
emit("rating.no_byte", set_tag_field(handle, mix_tags[0], 20, b"256", None))
emit("rating.save", save_changes(handle, None, byref(mix_report), None))
emit("rating.value", string_or_status(get_field(handle, 20, pic_text, 256, byref(pic_needed), None), pic_text))
emit("rating.gain", string_or_status(get_field(handle, 21, pic_text, 256, byref(pic_needed), None), pic_text))
emit("tagedit.mix.reopen.close", close_file(handle))
os.remove(saved_path)
os.remove(tagged)
os.remove(song)
os.remove(zero)
for path in (original, orphan, temp):
    if os.path.exists(path):
        os.remove(path)
os.rmdir(directory)

loop_config = c_void_p()
config_create(byref(loop_config), None)
sink = c_int64()
for _ in range(20000):
    config_get_int(loop_config, OPT_ID3V2_VERSION, byref(sink), None)
emit("stack.balanced", flag(abi_version() == 1 and sink.value == 3))
config_free(loop_config)
emit("done", 1)

sys.stdout.buffer.write(("\n".join(lines) + "\n").encode("utf-8"))  # bytes: no \r\n on Windows
