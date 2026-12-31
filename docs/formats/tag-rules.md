# The rules of the general fields

Which tags `ag4_get_field` reads and `ag4_set_field` and `ag4_remove_field` write is set per format group in the configuration, so that an application can keep several profiles. Example profiles are in `docs/profiles/`. This page says what is built.

## The lists

Three options per group (`Mp3`, `Aac`, `Ape`, `WavPack`, `Flac`, `Ogg`, `Wav`, `Aiff`, `Mp4`, `Asf`, `Tta`, `Musepack`): `<Group>.Read`, `<Group>.Write`, `<Group>.Remove`. An empty option means the rules AG4 has by itself, `None` a list without a tag. `src/config/tag_rules.*` parses, prints and checks them.

| Option | Entry | Meaning |
|---|---|---|
| `Read` | a tag | the first tag of the list that has a value for the field gives it |
| `Write` | a tag with `existing` (the default), `create` or `fallback` | written when it is there; `create` makes a missing one, `fallback` only when the file holds no other tag of the list |
| `Remove` | a tag | goes in a save that writes a general field |

In WAV and AIFF files `Id3v2` is a tag in front of the form. It can be written, not made: `Id3v2:create` is refused with a reference to `Id3v2Chunk`, because a tag in front hides the form from other programs.

## The map: which entry a field is

A line `Map.<kind of tag>.<field>` says where a field stands in a kind of tag.

```
Map.Id3v2.AlbumArtist     = TPE2, TXXX:ALBUMARTIST
Map.VorbisComment.Comment = DESCRIPTION, Default
Map.Info.Composer         = IMUS
Map.Id3v2.Mood            = TMOO, TXXX:MOOD
```

| Kind | Entries |
|---|---|
| `Id3v2` (around the audio, in a chunk, in `ID32`) | a text or URL frame by its ID, `TXXX:<description>`, `COMM:<description>`, `USLT:<description>` |
| `Ape`, `VorbisComment`, `Mdta`, `Asf` | a key; ASF: the name of an attribute, the object is that of the lists |
| `Ilst` | a text atom, `----:<mean>:<name>` |
| `Udta`, `Gpp3` | the keys of the item calls that hold text |
| `Info` | a subchunk ID of four characters |
| `AiffText` | `NAME`, `AUTH`, `(c)`, `ANNO`, `COMT` |
| `Id3v1` | `TITLE`, `ARTIST`, `ALBUM`, `YEAR`, `COMMENT`, `TRACK`, `GENRE` |

- Reading takes the first entry of the line with a value.
- Writing goes into the first entry this version of the tag has. It holds the value once afterwards, whatever stood there. The other entries stay; an info names one with another value.
- Removing takes every entry of the line out.
- `Default` is what AG4 does by itself for the field in this tag, conversions included. Every other entry is plain text. A line without `Default` replaces the built-in entries; a line of `Default` alone is no map.
- An empty line takes the map of the field away. `Maps =` takes all maps and all lists of fields away; `ag4_config_save` writes it in front of them.
- `ag4_get_tag_field`, `ag4_set_tag_field` and `ag4_remove_tag_field` follow the map; the item calls do not.
- Two fields on one entry in one save: the later call counts, with a warning.
- An entry with a comma stands in quotation marks. A line AG4 cannot use is `AG4_INVALID_ARGUMENT` with its number.

## Named fields

`ag4_get_named_field`, `ag4_get_named_field_count`, `ag4_get_named_field_value`, `ag4_set_named_field` and `ag4_remove_named_field` take a name. The name of a field of AG4 is that field. Any other goes by its map, and without one into the free entry of the name: `TXXX:<name>`, the key in APE, Vorbis comment, `mdta` and ASF, `----:com.apple.iTunes:<name>` in iTunes metadata. INFO, AIFF text, ID3v1, user data and 3GPP have no free entries and take a named field by a map alone. Case does not matter; an entry that is there keeps its spelling. When a tag of a `Remove` list goes, named fields with a map move like the others; without one they are counted as items.

## Lists of one field

`<Group>.Read.<field>` and `<Group>.Write.<field>` replace the list of the group for this field, named fields included. A tag the list leaves out is not touched for the field. A tag made for one field holds that field alone. `Remove` stays with the group.

## Reading what was set

`ag4_get_edited_field` and `ag4_get_edited_named_field` give the value set and not yet saved, as it was given, `AG4_NOT_FOUND` for a removed field, else the value of the file. Track and TrackTotal, Disc and DiscTotal, Year and Date answer together. Of a Year and a Date set in one save Date decides, in MP4 and ASF files the later call. A Year set after Date was removed is written, without the month and day of the old date (2026-12-29); a removal of Date after it takes both. Where a map gives Year or Date an entry of its own in a tag, the two stay apart there. Changes made for one tag or one item are not seen.

## Writing

`src/write/resolve_rules.*` turns the general fields of a set into changes per tag; the planners per tag write them, so every rule about bytes, positions and checks is that of the calls per tag.

- A field goes into every tag of the list that has a place for it. No such tag: the save is `AG4_UNSUPPORTED` and names the field and the list.
- A value one tag cannot hold is left out there, with a warning, and an old value of the field goes. No tag can hold it: the save fails with the status of the first one. A rating that is no whole number from 0 to 255 is such a value for ID3v2. ID3v1 cuts texts, with a warning; an unknown genre and a track number above 255 count as values it cannot hold.
- A new tag is made only when it would hold at least one of the values. Removals make no tag.
- Of two tags of one kind the one the field is read from is written, else the first, and an info names the other. A removal goes through all of them.
- A removed tag gives the general fields that only it holds to the tags of `Write` that have none (the first value of several, with a warning). A warning names the pictures and the items that go with it.
- A tag the same set changes per tag is not removed. A tag the caller removes does not exist for the rules, and one the caller makes does.
- The planned file is read once more. A warning names the tag from which another value than the one set would be read.

## Without a list

A save that sets a field with a map or a list of its own, or a named field, goes through the resolver of the rules in every format, with the defaults as lists. Every field then reads as the other way leaves it; the bytes can be laid out otherwise.

MP3, FLAC, WAV, AIFF, Monkey's Audio and WavPack files are written as before, by the resolvers of `resolve_fields.*`. For MP3 and FLAC the recorded cases of `tests/data/set_field/` are also run through the list that says the default, and must give the same bytes. One difference remains: with two ID3v2 tags a list writes the one the field is read from, the empty option the first.

A `Remove` list alone in a WAV or AIFF file: an ID3v2 tag that is there is written, else the text of the form while it holds every value, else a new ID3v2 chunk. The text of the form and an ID3v1 tag that are there are written too.

The other formats have defaults that are lists:

| Group | Write |
|---|---|
| `Aac` | `Ape:existing, Id3v2:fallback, Id3v1:existing` |
| `Ogg` | `VorbisComment:create` |
| `Mp4` | `Ilst:fallback, Mdta:existing, Udta:existing, Gpp3:existing, Id3v2Box:existing` |
| `Asf` | `AsfContent:create, AsfExtended:create, AsfMetadata:existing, AsfLibrary:existing` |
| `Tta`, `Musepack` | `Ape:fallback, Id3v2:existing, Id3v1:existing` |

`SecondaryTags` counts only while `Write` and `Remove` of the group are empty. In these six groups `Leave` writes the first tag that takes the field alone, and `Remove` removes the ID3v1 tag of an AAC, TTA or Musepack file.

The gain values in the stream of a Musepack file are the tag `StreamGain`, which only `Musepack.Read` takes; without a list it is asked last, so a value in a tag goes first. `ag4_set_field` never changes the stream. A set of a ReplayGain field gives an info when the stream has a value of its own, because programs may use that one.

## Checks

- `tests/test_tag_rules.cpp`: the options and reading by them.
- `tests/test_tag_rules_save.cpp`: the saved file against the one the calls per tag give, byte for byte, in every format; random lists over random tags in all twelve groups, where the test works out by itself what a list stands for.
- `tests/test_set_field_vectors.cpp`: the list that says the default, over the recorded cases of FLAC and MP3.
- `tests/test_field_map.cpp`, `tests/test_field_map_save.cpp`: the lines, reading by them, and mapped sets against the file of the item call, in every kind of tag.
- `tests/test_set_field_vectors.cpp` also runs the recorded cases of FLAC, MP3, WAV and AIFF through the resolver with the defaults and compares how every field reads.
- A roundtrip: Title and Artist set by the default rules and by every profile of `docs/profiles/`, then Title removed, on copies of AAC, Ogg, MP4 and WMA files: the audio digest, FFmpeg's samples, the values read back, a refusal that changes nothing.
- `fuzz_write`: random lists, maps and named fields in every format (`set_random_rules`, `set_random_maps`).
