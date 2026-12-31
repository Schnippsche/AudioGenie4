# SPDX-License-Identifier: LGPL-2.1-or-later
"""The example of the Python binding: reads and changes the tags of a file.  Use a copy.

Usage: python example.py <audio file> <image file>
"""
import sys

import audiogenie4 as ag4

sys.stdout.reconfigure(encoding="utf-8", newline="\n")
path, image_path = sys.argv[1:3]

print("version %d.%d.%d" % ag4.version())
with ag4.AudioFile(path) as song:
    audio = song.audio_properties
    print("mpeg audio: %s" % ("yes" if song.identity.container == ag4.CONTAINER_MPEG_AUDIO else "no"))
    print("%d Hz, %d channel(s), %d ms" % (audio.sample_rate, audio.channels, audio.duration_ms))
    digest = song.audio_digest(ag4.DIGEST_MD5)
    print("digest " + digest.hex())

    # the general fields, and a field with a name of its own
    song.set_field(ag4.FIELD_TITLE, "Grüße aus 東京")
    song.set_field(ag4.FIELD_ARTIST, "An Artist")
    song.set_field("MOOD", "Calm")
    print("edited title: " + song.get_edited_field(ag4.FIELD_TITLE))
    print("changes: %s" % ("yes" if song.has_changes else "no"))
    song.save()

    # a picture goes into a tag
    tag = [t for t in song.tags() if t.type in (ag4.TAG_ID3V2_3, ag4.TAG_ID3V2_4)][0]
    with open(image_path, "rb") as f:
        image = f.read()
    song.add_picture(tag.id, ag4.PICTURE_FRONT_COVER, image, "Front")
    song.set_item_text(tag.id, "TXXX", "42", "Answer")
    song.save()

with ag4.AudioFile(path) as song:
    print("title: " + song.get_field(ag4.FIELD_TITLE))
    print("artists: " + ", ".join(song.get_field_values(ag4.FIELD_ARTIST)))
    print("mood: " + song.get_field("MOOD"))
    print("composer: " + (song.get_field(ag4.FIELD_COMPOSER) or "(none)"))
    for tag in song.tags():
        print("tag of type %d" % tag.type)
        for item in song.items(tag.id):
            print("  %s [%s] = %s" % (item.key, item.description or "", " / ".join(item.texts)))
    for picture in song.pictures():
        same = song.read_picture(picture.id) == image
        print("picture: %s, %d x %d, %d bytes, %s, %s" % (picture.mime_type, picture.width, picture.height, picture.size, picture.description, "same bytes" if same else "OTHER BYTES"))
    print("audio unchanged: %s" % ("yes" if song.audio_digest(ag4.DIGEST_MD5) == digest else "no"))
    for picture in song.pictures():
        song.remove_picture(picture.id)
    song.remove_field(ag4.FIELD_ARTIST)
    song.save()
    print("after the removal: %d picture(s), artist %s" % (len(song.pictures()), song.get_field(ag4.FIELD_ARTIST) or "(none)"))

try:
    ag4.AudioFile(path + ".missing")
except ag4.AudioGenieError as e:
    print("missing file: " + ag4.status_name(e.status))

for status, song in ag4.open_all([path, path + ".missing"]):
    print("batch: %s, %s" % (ag4.status_name(status), song.get_field(ag4.FIELD_TITLE) if song else "no file"))

with ag4.Config() as config:
    print("warnings of the configuration: %d" % len(config.load("BatchThreads = 2\nNoSuchKey = 1\n")))
    print("batch threads: %d" % config.get_int(ag4.OPT_BATCH_THREADS))
