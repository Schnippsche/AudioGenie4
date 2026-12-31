// SPDX-License-Identifier: LGPL-2.1-or-later
#include "tags/check_field.hpp"

#include "abi/guard.hpp"
#include "tags/aiff_text_write.hpp"
#include "tags/ape_write.hpp"
#include "tags/asf_attributes_write.hpp"
#include "tags/fields_write.hpp"
#include "tags/id3v1_write.hpp"
#include "tags/mp4_ilst_write.hpp"
#include "tags/mp4_mdta_write.hpp"
#include "tags/mp4_udta_write.hpp"
#include "tags/r128_gain.hpp"
#include "tags/riff_info_write.hpp"
#include "tags/vorbis_comment_write.hpp"

#include <algorithm>

namespace ag4 {
namespace {

void check_slashes(Field f, const std::string* value, bool disc) {
    if (!value) return;
    const auto slashes = std::count(value->begin(), value->end(), '/');
    if ((f == Field::TrackTotal || (disc && f == Field::DiscTotal)) && slashes > 0) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(f) + " must not contain a slash");
    if ((f == Field::Track || (disc && f == Field::Disc)) && slashes > 1) throw Failure(AG4_INVALID_ARGUMENT, std::string("the value of ") + field_name(f) + " has more than one slash");
}

[[noreturn]] void no_place(Field f, const char* where) { throw Failure(AG4_UNSUPPORTED, std::string("the field ") + field_name(f) + " cannot be written to " + where); }

}  // namespace

void check_field_of_tag(TagType type, const TagFlavour& flavour, Field f, const std::string* value) {
    switch (type) {
        case TagType::Id3v1:
            if (!id3v1_field(f)) throw Failure(AG4_UNSUPPORTED, std::string("an ID3v1 tag has no field ") + field_name(f));
            if (value) id3v1_check_exact(f, *value, flavour.fallback);
            return;
        case TagType::Id3v2_2:
        case TagType::Id3v2_3:
        case TagType::Id3v2_4:
        case TagType::Id3v2InContainer:
            if (id3v2_frame_ids(f, flavour.id3v2_version).empty()) no_place(f, "an ID3v2 tag");
            if (value && f == Field::Rating) (void)id3v2_rating(*value);
            return;
        case TagType::Ape1:
        case TagType::Ape2: ape_check_field_value(f, value, flavour.ape_version); return;
        case TagType::VorbisComment:
            if (vorbis_names(f).empty()) no_place(f, "a Vorbis comment yet");
            if (value && flavour.opus && (f == Field::ReplayGainTrack || f == Field::ReplayGainAlbum)) (void)r128_of_replaygain(*value);
            check_slashes(f, value, true);
            return;
        case TagType::RiffInfo:
            if (!info_id(f)) no_place(f, "an INFO list");   // P1
            check_slashes(f, value, false);
            return;
        case TagType::RiffBext:
        case TagType::RiffCart:
        case TagType::RiffDisp: throw Failure(AG4_UNSUPPORTED, "the fixed fields of this chunk cannot be written yet");   // P11
        case TagType::AiffText:
            if (!aiff_text_id(f)) no_place(f, "the AIFF text chunks");
            if (value && !aiff_text_holds(*value)) throw Failure(AG4_VALUE_NOT_REPRESENTABLE, "the AIFF text chunks hold only ASCII (0x01 to 0x7F)");   // A5, N3
            return;
        case TagType::Mp4Ilst: mp4_check_field(f, value); return;
        case TagType::Mp4Mdta: mp4_check_mdta_field(f, value); return;
        case TagType::Mp4Udta:
        case TagType::Asset3gpp: mp4_check_user_field(type, f, value); return;
        case TagType::AsfContent:
        case TagType::AsfExtended:
        case TagType::AsfMetadata:
        case TagType::AsfMetadataLibrary:
            if (const auto object = asf_attribute_object(type)) asf_check_field(*object, f, value);
            return;
        case TagType::Lyrics3v1:
        case TagType::Lyrics3v2: throw Failure(AG4_UNSUPPORTED, kLyrics3NotWritten);
        case TagType::None:
        case TagType::FlacPictures:
        case TagType::MusepackChapters:
        case TagType::MusepackGain:
        case TagType::Mp4Chapters: break;
    }
    throw Failure(AG4_UNSUPPORTED, "the fields of this tag type cannot be written yet");
}

bool tag_has_place(TagType type, const TagFlavour& flavour, Field field) {
    try {
        check_field_of_tag(type, flavour, field, nullptr);
    } catch (const Failure& e) {
        if (e.status() == AG4_UNSUPPORTED) return false;
        throw;
    }
    return true;
}

}  // namespace ag4
