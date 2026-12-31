# SPDX-License-Identifier: LGPL-2.1-or-later
"""Writes the reference table for the MPEG audio frame header tests.

The tables and the formulas are written from the standard (ISO/IEC 11172-3 for MPEG 1, ISO/IEC 13818-3 for MPEG 2 and the unofficial
MPEG 2.5 extension): an implementation that shares no code with the C++ library (lesson L10).  Every combination of version, layer,
bit rate index, sample rate index, padding and channel mode is written with the four header bytes (built bit by bit here) and the values
that a decoder has to derive from them; the headers that the rules refuse are written with valid = 0.

Usage: python -I gen_mpeg_cases.py <output.inc>
"""
import os
import sys

# bit rates in kbit/s for the bit rate indexes 1 to 14 (index 0 is "free format", index 15 is forbidden)
BITRATES = {
    ("MPEG1", 1): [32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448],
    ("MPEG1", 2): [32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384],
    ("MPEG1", 3): [32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
    ("MPEG2", 1): [32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256],
    ("MPEG2", 2): [8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
    ("MPEG2", 3): [8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
}
BITRATES[("MPEG25", 1)] = BITRATES[("MPEG2", 1)]
BITRATES[("MPEG25", 2)] = BITRATES[("MPEG2", 2)]
BITRATES[("MPEG25", 3)] = BITRATES[("MPEG2", 3)]

SAMPLE_RATES = {"MPEG1": [44100, 48000, 32000], "MPEG2": [22050, 24000, 16000], "MPEG25": [11025, 12000, 8000]}
VERSION_BITS = {"MPEG25": 0b00, "MPEG2": 0b10, "MPEG1": 0b11}   # 01 is reserved
LAYER_BITS = {3: 0b01, 2: 0b10, 1: 0b11}                         # 00 is reserved
MODE_BITS = {"stereo": 0b00, "joint": 0b01, "dual": 0b10, "mono": 0b11}
VERSION_ENUM = {"MPEG25": 0, "MPEG2": 2, "MPEG1": 3}             # the numbers of the C++ enum (the bits of the header)
MODE_ENUM = {"stereo": 2, "joint": 3, "dual": 4, "mono": 1}      # ChannelMode of the library


def samples_per_frame(version, layer):
    if layer == 1:
        return 384
    if layer == 2:
        return 1152
    return 1152 if version == "MPEG1" else 576


def frame_length(version, layer, bitrate_kbps, sample_rate, padding):
    """The formulas of the standard; the bit rate in bit/s, integer division."""
    bitrate = bitrate_kbps * 1000
    if layer == 1:
        return (12 * bitrate // sample_rate + padding) * 4
    if layer == 2 or version == "MPEG1":
        return 144 * bitrate // sample_rate + padding
    return 72 * bitrate // sample_rate + padding


def side_info_offset(version, mode):
    mono = mode == "mono"
    if version == "MPEG1":
        return 21 if mono else 36
    return 13 if mono else 21


def header_bytes(version, layer, bitrate_index, sample_rate_index, padding, mode, protection=1, private=0, mode_ext=0, copyright_=0, original=0, emphasis=0):
    word = 0x7FF << 21                       # eleven bits of sync
    word |= VERSION_BITS[version] << 19
    word |= LAYER_BITS[layer] << 17
    word |= protection << 16
    word |= bitrate_index << 12
    word |= sample_rate_index << 10
    word |= padding << 9
    word |= private << 8
    word |= MODE_BITS[mode] << 6
    word |= mode_ext << 4
    word |= copyright_ << 3
    word |= original << 2
    word |= emphasis
    return word.to_bytes(4, "big")


def row(h, valid, bitrate=0, sample_rate=0, samples=0, length=0, side=0, version=0, layer=0, mode=0):
    b = ", ".join("0x%02X" % x for x in h)
    return "    {{%s}, %d, %d, %d, %d, %d, %d, %d, %d, %d}," % (b, valid, version, layer, mode, bitrate, sample_rate, samples, length, side)


def main(out_path):
    rows = []
    valid_count = 0
    for version in ("MPEG1", "MPEG2", "MPEG25"):
        for layer in (1, 2, 3):
            for index in range(1, 15):
                kbps = BITRATES[(version, layer)][index - 1]
                for sr_index in range(3):
                    sr = SAMPLE_RATES[version][sr_index]
                    for padding in (0, 1):
                        for mode in ("stereo", "joint", "dual", "mono"):
                            h = header_bytes(version, layer, index, sr_index, padding, mode)
                            length = frame_length(version, layer, kbps, sr, padding)
                            rows.append(row(h, 1, kbps * 1000, sr, samples_per_frame(version, layer), length, side_info_offset(version, mode),
                                            VERSION_ENUM[version], layer, MODE_ENUM[mode]))
                            valid_count += 1
    # headers the rules refuse (all from a valid base: MPEG 1 Layer III 128 kbit/s 44.1 kHz stereo)
    base = header_bytes("MPEG1", 3, 9, 0, 0, "stereo")
    invalid = []
    for bit in range(11):                                    # every sync bit broken in turn
        word = int.from_bytes(base, "big") ^ (1 << (31 - bit))
        invalid.append(word.to_bytes(4, "big"))
    word = int.from_bytes(base, "big")
    invalid.append(((word & ~(0b11 << 19)) | (0b01 << 19)).to_bytes(4, "big"))     # version bits 01 are reserved
    invalid.append(((word & ~(0b11 << 17))).to_bytes(4, "big"))                    # layer bits 00 are reserved
    invalid.append(((word & ~(0xF << 12))).to_bytes(4, "big"))                     # bit rate index 0: free format, not supported
    invalid.append(((word & ~(0xF << 12)) | (0xF << 12)).to_bytes(4, "big"))       # bit rate index 15: forbidden
    invalid.append(((word & ~(0b11 << 10)) | (0b11 << 10)).to_bytes(4, "big"))     # sample rate index 3: reserved
    invalid.append(((word & ~0b11) | 0b10).to_bytes(4, "big"))                     # emphasis 10: reserved
    for h in invalid:
        rows.append(row(h, 0))
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Generated by tools/check/gen_mpeg_cases.py: do not edit.\n")
        f.write("// {header bytes}, valid, version, layer, mode, bitrate (bit/s), sample rate, samples per frame, frame length, side info offset\n")
        f.write("\n".join(rows))
        f.write("\n")
    print("%d valid and %d invalid headers" % (valid_count, len(invalid)))


if __name__ == "__main__":
    main(sys.argv[1])
