# SPDX-License-Identifier: LGPL-2.1-or-later
"""References for the MPEG audio reader.

--selftest <ag4_mpeg_samples>
    Proves the synthetic file builder of the tests: the samples it writes are demuxed with FFmpeg (PyAV) and the number of packets, the
    sample rate and the number of channels must be what the builder meant.  A builder bug would otherwise be shared by the library and
    its tests (lesson L10).

--ranges <file>
    The audio range of an MPEG audio file by the definition of the plan for M2.1 and M2.2 (Decision 3), written here once more as a plain
    loop over the bytes, sharing no code with the library: the tags at the start and at the end, the first run of three frames in the
    first half of the data, the header frame (Xing, Info, VBRI) that is not audio, and the walk with the acceptance rules of AG3.  Prints
    one line "first_audio=<n> end=<n> frames=<n>".

--digest <file>
    The audio digest of concept 8 (scheme 1) by this definition: MD5 and SHA-256 (Python's hashlib) of the bytes from first_audio to end.
    Prints one line "md5=<hex> sha256=<hex>".
"""
import hashlib
import os
import subprocess
import sys
import tempfile

# ---- frame headers (ISO/IEC 11172-3, 13818-3)

BITRATES = {
    (3, 1): [32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448],
    (3, 2): [32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384],
    (3, 3): [32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
}
for v in (0, 2):
    BITRATES[(v, 1)] = [32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256]
    BITRATES[(v, 2)] = [8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]
    BITRATES[(v, 3)] = BITRATES[(v, 2)]
RATES = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}


def header(data, pos):
    """(version, layer, rate_index, length, padding, protection_absent, mono) or None."""
    if pos + 4 > len(data):
        return None
    b0, b1, b2, b3 = data[pos], data[pos + 1], data[pos + 2], data[pos + 3]
    if b0 != 0xFF or (b1 & 0xE0) != 0xE0:
        return None
    version, layer_bits = (b1 >> 3) & 3, (b1 >> 1) & 3
    index, rate_index, emphasis = b2 >> 4, (b2 >> 2) & 3, b3 & 3
    if version == 1 or layer_bits == 0 or index in (0, 15) or rate_index == 3 or emphasis == 2:
        return None
    layer = 4 - layer_bits
    bitrate = BITRATES[(version, layer)][index - 1] * 1000
    rate = RATES[version][rate_index]
    padding = (b2 >> 1) & 1
    if layer == 1:
        length = (12 * bitrate // rate + padding) * 4
    elif layer == 2 or version == 3:
        length = 144 * bitrate // rate + padding
    else:
        length = 72 * bitrate // rate + padding
    return (version, layer, rate_index, length, padding, b1 & 1, ((b3 >> 6) & 3) == 3)


def same(a, b):
    return a is not None and b is not None and a[:3] == b[:3]


# ---- tags: ID3v2 at the start; ID3v1, APE and Lyrics3 at the end, in any order (Lyrics3 was missing until the digest comparison of M2.4
# found five files of the library whose last frame a Lyrics3 tag cuts)

def tag_bounds(data):
    start = 0
    while start + 10 <= len(data) and data[start:start + 3] == b"ID3" and data[start + 3] in (2, 3, 4) and data[start + 4] != 0xFF \
            and all(x < 0x80 for x in data[start + 6:start + 10]):
        size = 0
        for x in data[start + 6:start + 10]:
            size = (size << 7) | x
        total = 10 + size + (10 if data[start + 3] == 4 and data[start + 5] & 0x10 else 0)
        if start + total > len(data):
            break
        start += total
    end = len(data)
    if end - 128 >= start and data[end - 128:end - 125] == b"TAG":
        end -= 128
    while True:   # APE and Lyrics3 in front of it, in either order
        if end - 32 >= start and data[end - 32:end - 24] == b"APETAGEX":
            size = int.from_bytes(data[end - 20:end - 16], "little")
            flags = int.from_bytes(data[end - 12:end - 8], "little")
            total = size + (32 if flags & 0x80000000 else 0)
            if total <= end - start:
                end -= total
                continue
        if end - 15 >= start and data[end - 9:end] == b"LYRICS200" and data[end - 15:end - 9].isdigit():
            # Lyrics3 v2: six digits, the size of LYRICSBEGIN and the fields (not of the digits and LYRICS200)
            total = int(data[end - 15:end - 9]) + 15
            if total <= end - start and data[end - total:end - total + 11] == b"LYRICSBEGIN":
                end -= total
                continue
        if end - 20 >= start and data[end - 9:end] == b"LYRICSEND":
            # Lyrics3 v1: LYRICSBEGIN, at most 5100 bytes of text, LYRICSEND
            begin = data.rfind(b"LYRICSBEGIN", max(start, end - 9 - 5100 - 11), end - 9)
            if begin >= 0:
                end = begin
                continue
        break
    return start, end


# ---- the definition

def chain_length(data, pos, first, want):
    count, p, h = 0, pos, first
    while True:
        count += 1
        nxt = p + h[3]
        if nxt > len(data) or count >= want:
            return count
        h2 = header(data, nxt)
        if not same(first, h2):
            return count
        h, p = h2, nxt


def first_run(data, start, limit):
    p = start
    while p < min(limit, len(data)):
        h = header(data, p)
        if h is not None and chain_length(data, p, h, 3) >= 3:
            return p, h
        p += 1
    return None


def is_header_frame(data, pos, h):
    version, mono, protection_absent = h[0], h[6], h[5]
    side = (21 if mono else 36) if version == 3 else (13 if mono else 21)
    candidates = ([side + 2] if not protection_absent else []) + [side]
    for off in candidates:
        if data[pos + off:pos + off + 4] in (b"Xing", b"Info"):
            return True
    return data[pos + 36:pos + 40] == b"VBRI"


def walk(data, start, first, audio_end, header_frame):
    pos, confirmed, frames, end = start, None, 0, start
    slot = 4 if first[1] == 1 else 1
    while pos + 4 <= audio_end:
        h = header(data, pos)
        accepted, step = False, 1
        if same(first, h):
            nxt = pos + h[3]
            if nxt > audio_end:
                break
            step = h[3]
            last = nxt + 4 > audio_end
            follow, damaged = None, False
            if not last:
                if same(first, header(data, nxt)):
                    follow = nxt
                else:
                    unpadded = h[3] - (slot if h[4] else 0)
                    for extra in (0, slot):
                        c = nxt + unpadded + extra
                        if c + 4 <= audio_end and same(first, header(data, c)):
                            follow, damaged = c, True
                            break
            accepted = last or follow is not None or pos == confirmed
            confirmed = follow
            if damaged and follow is not None:
                step = follow - pos
            if accepted:
                frames += 1
                end = nxt
        if not accepted:
            step = 1
        pos += step
    if header_frame and frames > 0:
        frames -= 1
    return end, frames


def audio_range(data):
    """(first_audio, end, frames) by the definition, or None if there is no run of frames."""
    audio_start, audio_end = tag_bounds(data)
    found = first_run(data, audio_start, audio_start + (audio_end - audio_start) // 2 + 1)
    if found is None:
        return None
    start, h = found
    hf = is_header_frame(data, start, h)
    first_audio = min(start + h[3], audio_end) if hf else start
    end, frames = walk(data, start, h, audio_end, hf)
    return first_audio, max(end, first_audio), frames


def digest(path):
    data = open(path, "rb").read()
    found = audio_range(data)
    if found is None:
        print("md5=none sha256=none")
        return 1
    audio = data[found[0]:found[1]]
    print("md5=%s sha256=%s" % (hashlib.md5(audio).hexdigest(), hashlib.sha256(audio).hexdigest()))
    return 0


def ranges(path):
    data = open(path, "rb").read()
    audio_start, audio_end = tag_bounds(data)
    found = first_run(data, audio_start, audio_start + (audio_end - audio_start) // 2 + 1)
    if found is None:
        print("first_audio=none end=none frames=0")
        return 1
    start, h = found
    hf = is_header_frame(data, start, h)
    first_audio = min(start + h[3], audio_end) if hf else start
    end, frames = walk(data, start, h, audio_end, hf)
    print("first_audio=%d end=%d frames=%d" % (first_audio, max(end, first_audio), frames))
    return 0


def selftest(samples_exe):
    import av   # only the self test needs FFmpeg

    with tempfile.TemporaryDirectory(prefix="ag4-mpeg-samples-") as directory:
        subprocess.run([samples_exe, directory], check=True, capture_output=True)
        failures = 0
        with open(os.path.join(directory, "manifest.txt"), encoding="utf-8") as manifest:
            for line in manifest:
                name, frames, rate, channels = line.split()
                frames, rate, channels = int(frames), int(rate), int(channels)
                with av.open(os.path.join(directory, name)) as container:
                    stream = container.streams.audio[0]
                    packets = sum(1 for p in container.demux(stream) if p.size > 0)
                    got_rate = stream.codec_context.sample_rate
                    got_channels = stream.codec_context.layout.nb_channels
                ok = packets == frames and got_rate == rate and got_channels == channels
                failures += 0 if ok else 1
                print("%-4s %-40s packets %3d (built %3d)  rate %5d (built %5d)  channels %d (built %d)" %
                      ("ok" if ok else "FAIL", name, packets, frames, got_rate, rate, got_channels, channels))
        print("%s" % ("all samples agree with FFmpeg" if failures == 0 else "%d samples differ" % failures))
        return 0 if failures == 0 else 1


def main(argv):
    if len(argv) == 3 and argv[1] == "--selftest":
        return selftest(argv[2])
    if len(argv) == 3 and argv[1] == "--ranges":
        return ranges(argv[2])
    if len(argv) == 3 and argv[1] == "--digest":
        return digest(argv[2])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
