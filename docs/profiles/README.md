# Profiles

A profile is an `ag4_config` with rules for the general fields: which tags `ag4_get_field` reads, which ones `ag4_set_field` and `ag4_remove_field` write, and which go in such a save. The files here are examples in the text format of `ag4_config_load`; an option that a profile does not name keeps its default.

| File | What it does |
|---|---|
| `id3v2-only.txt` | MP3, raw AAC and TTA files keep one tag, ID3v2.3; APE, ID3v1 and Lyrics3 tags go |
| `old-players.txt` | ID3v2.3 with an ID3v1 tag beside it, for players that read nothing else |
| `ape-only.txt` | APE tags in MP3, Monkey's Audio, WavPack, raw AAC, TTA and Musepack files |
| `native-only.txt` | FLAC, Ogg, MP4 and ASF files keep the tag of the format, tags around the audio go |
| `mp3tag-names.txt` | fields by the names Mp3tag uses (`CONDUCTOR`, `MOOD`, `PUBLISHER`, ...) for `ag4_get_named_field` and `ag4_set_named_field`, in the entries of [its table](https://docs.mp3tag.de/mapping-table/) for ID3v2, MP4 and WMA files; it changes no list |

Load a file into an `ag4_config` with `ag4_config_load`, then either open files with it (`ag4_call_options.config`) or give it to an open handle with `ag4_set_tag_rules`. An application can hold as many as it likes and switch between them.

A name without a line needs no profile: AG4 uses the free entry of that name, `TXXX:MIXARTIST` in ID3v2 or `MIXARTIST` in an APE tag. `Maps =` takes the maps and lists of fields loaded before away.

A tag in a `Remove` list goes only in a save that writes a general field. The general fields that only this tag holds move into the written tags first; pictures and other items do not move, and the save warns about them.
