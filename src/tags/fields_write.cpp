// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/fields_write.hpp"

#include "abi/guard.hpp"

#include <algorithm>

namespace ag4 {

std::vector<std::string> id3v2_frame_ids(Field field, uint8_t version) {
    if (version != 3 && version != 4) return {};
    switch (field) {
        case Field::Title: return {"TIT2"};
        case Field::Artist: return {"TPE1"};
        case Field::Album: return {"TALB"};
        case Field::AlbumArtist: return {"TPE2"};
        case Field::Composer: return {"TCOM"};
        case Field::Genre: return {"TCON"};
        case Field::Year:
        case Field::Date: return {version == 4 ? "TDRC" : "TYER"};
        case Field::Track:
        case Field::TrackTotal: return {"TRCK"};
        case Field::Disc:
        case Field::DiscTotal: return {"TPOS"};
        case Field::Comment: return {"COMM"};
        case Field::Lyrics: return {"USLT"};
        case Field::Copyright: return {"TCOP"};
        case Field::Encoder: return {"TSSE"};
        case Field::Bpm: return {"TBPM"};
        case Field::Isrc: return {"TSRC"};
        case Field::Compilation: return {"TCMP"};
        case Field::Rating: return {"POPM"};
        case Field::ReplayGainTrack:
        case Field::ReplayGainAlbum: return {"TXXX"};
        case Field::None: break;
    }
    return {};
}

std::string_view id3v2_field_description(Field field) {
    if (field == Field::ReplayGainTrack) return "REPLAYGAIN_TRACK_GAIN";
    if (field == Field::ReplayGainAlbum) return "REPLAYGAIN_ALBUM_GAIN";
    return {};
}

uint8_t id3v2_rating(const std::string& value) {
    const bool digits = !value.empty() && value.size() <= 3 && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
    unsigned n = 0;
    if (digits)
        for (const char c : value) n = n * 10 + static_cast<unsigned>(c - '0');
    if (!digits || n > 255 || (value.size() > 1 && value[0] == '0'))
        throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the rating of an ID3v2 tag (POPM) is one byte: a whole number from 0 to 255");
    return static_cast<uint8_t>(n);
}

std::optional<std::string> id3v1_field(Field field) {
    switch (field) {
        case Field::Title: return "TITLE";
        case Field::Artist: return "ARTIST";
        case Field::Album: return "ALBUM";
        case Field::Year:
        case Field::Date: return "YEAR";
        case Field::Comment: return "COMMENT";
        case Field::Track: return "TRACK";
        case Field::Genre: return "GENRE";
        case Field::None:
        case Field::AlbumArtist:
        case Field::Composer:
        case Field::TrackTotal:
        case Field::Disc:
        case Field::DiscTotal:
        case Field::Lyrics:
        case Field::Copyright:
        case Field::Encoder:
        case Field::Bpm:
        case Field::Isrc:
        case Field::Compilation:
        case Field::Rating:
        case Field::ReplayGainTrack:
        case Field::ReplayGainAlbum: break;
    }
    return std::nullopt;
}

const char* field_name(Field f) {
    switch (f) {
        case Field::None: return "None";
        case Field::Title: return "Title";
        case Field::Artist: return "Artist";
        case Field::Album: return "Album";
        case Field::AlbumArtist: return "AlbumArtist";
        case Field::Composer: return "Composer";
        case Field::Genre: return "Genre";
        case Field::Year: return "Year";
        case Field::Date: return "Date";
        case Field::Track: return "Track";
        case Field::TrackTotal: return "TrackTotal";
        case Field::Disc: return "Disc";
        case Field::DiscTotal: return "DiscTotal";
        case Field::Comment: return "Comment";
        case Field::Lyrics: return "Lyrics";
        case Field::Copyright: return "Copyright";
        case Field::Encoder: return "Encoder";
        case Field::Bpm: return "Bpm";
        case Field::Isrc: return "Isrc";
        case Field::Compilation: return "Compilation";
        case Field::Rating: return "Rating";
        case Field::ReplayGainTrack: return "ReplayGainTrack";
        case Field::ReplayGainAlbum: return "ReplayGainAlbum";
    }
    return "?";
}

}  // namespace ag4
