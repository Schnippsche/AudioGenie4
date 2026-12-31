// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include "core/enums.hpp"

#include <ag4/ag4.h>

#include <cstddef>

// The numbers of the C header are ABI (concept 5.1: values are stable, new values are only appended).  The C++ enums are checked by
// static_asserts in core/enums.hpp; these tests pin the numbers themselves, so that a renumbered constant is noticed.

TEST_CASE("enums: the container numbers are the order of concept 5.1") {
    CHECK(AG4_CONTAINER_UNKNOWN == 0);
    CHECK(AG4_CONTAINER_MPEG_AUDIO == 1);
    CHECK(AG4_CONTAINER_MP4 == 2);
    CHECK(AG4_CONTAINER_FLAC == 3);
    CHECK(AG4_CONTAINER_OGG == 4);
    CHECK(AG4_CONTAINER_WAV == 5);
    CHECK(AG4_CONTAINER_RF64 == 6);
    CHECK(AG4_CONTAINER_RIFX == 7);
    CHECK(AG4_CONTAINER_ASF == 8);
    CHECK(AG4_CONTAINER_MONKEYS_AUDIO == 9);
    CHECK(AG4_CONTAINER_WAVPACK == 10);
    CHECK(AG4_CONTAINER_TTA == 11);
    CHECK(AG4_CONTAINER_MUSEPACK == 12);
    CHECK(AG4_CONTAINER_AAC_ADTS == 13);
    CHECK(AG4_CONTAINER_AAC_ADIF == 14);
    CHECK(AG4_CONTAINER_AIFF == 15);
    CHECK(AG4_CONTAINER_BW64 == 16);
}

TEST_CASE("enums: the tag type AIFF_TEXT is appended after the container ID3v2 tag") {
    CHECK(AG4_TAG_ID3V2_IN_CONTAINER == 18);
    CHECK(AG4_TAG_AIFF_TEXT == 19);
    CHECK(static_cast<int>(ag4::TagType::AiffText) == AG4_TAG_AIFF_TEXT);
    CHECK(static_cast<int>(ag4::Container::Aiff) == AG4_CONTAINER_AIFF);
    CHECK(static_cast<int>(ag4::Container::Bw64) == AG4_CONTAINER_BW64);
}

TEST_CASE("enums: the tag type FLAC_PICTURES is appended after the AIFF text tag") {
    CHECK(AG4_TAG_AIFF_TEXT == 19);
    CHECK(AG4_TAG_FLAC_PICTURES == 20);
    CHECK(static_cast<int>(ag4::TagType::FlacPictures) == AG4_TAG_FLAC_PICTURES);
    CHECK(static_cast<int>(ag4::TagType::AiffText) == AG4_TAG_AIFF_TEXT);
}

TEST_CASE("enums: the MP4 tag types are appended after the FLAC pictures tag") {
    CHECK(AG4_TAG_MP4_ILST == 10);
    CHECK(AG4_TAG_FLAC_PICTURES == 20);
    CHECK(AG4_TAG_MP4_MDTA == 21);
    CHECK(AG4_TAG_MP4_UDTA == 22);
    CHECK(AG4_TAG_3GPP_ASSET == 23);
    CHECK(AG4_TAG_MP4_CHAPTERS == 24);
    CHECK(static_cast<int>(ag4::TagType::Mp4Ilst) == AG4_TAG_MP4_ILST);
    CHECK(static_cast<int>(ag4::TagType::Mp4Mdta) == AG4_TAG_MP4_MDTA);
    CHECK(static_cast<int>(ag4::TagType::Mp4Udta) == AG4_TAG_MP4_UDTA);
    CHECK(static_cast<int>(ag4::TagType::Asset3gpp) == AG4_TAG_3GPP_ASSET);
    CHECK(static_cast<int>(ag4::TagType::Mp4Chapters) == AG4_TAG_MP4_CHAPTERS);
}

TEST_CASE("enums: the ASF tag types are the three of concept 5.1 and the Metadata Object appended after the MP4 chapters") {
    CHECK(AG4_TAG_ASF_CONTENT == 11);
    CHECK(AG4_TAG_ASF_EXTENDED == 12);
    CHECK(AG4_TAG_ASF_METADATA_LIBRARY == 13);
    CHECK(AG4_TAG_MP4_CHAPTERS == 24);
    CHECK(AG4_TAG_ASF_METADATA == 25);
    CHECK(static_cast<int>(ag4::TagType::AsfContent) == AG4_TAG_ASF_CONTENT);
    CHECK(static_cast<int>(ag4::TagType::AsfExtended) == AG4_TAG_ASF_EXTENDED);
    CHECK(static_cast<int>(ag4::TagType::AsfMetadataLibrary) == AG4_TAG_ASF_METADATA_LIBRARY);
    CHECK(static_cast<int>(ag4::TagType::AsfMetadata) == AG4_TAG_ASF_METADATA);
    CHECK(AG4_TAG_MUSEPACK_CHAPTERS == 26);   // step 12
    CHECK(AG4_TAG_MUSEPACK_GAIN == 27);
}

TEST_CASE("enums: the codec numbers are the order of concept 5.1") {
    CHECK(AG4_CODEC_UNKNOWN == 0);
    CHECK(AG4_CODEC_OTHER == 1);
    CHECK(AG4_CODEC_MP1 == 2);
    CHECK(AG4_CODEC_MP2 == 3);
    CHECK(AG4_CODEC_MP3 == 4);
    CHECK(AG4_CODEC_AAC == 5);
    CHECK(AG4_CODEC_ALAC == 6);
    CHECK(AG4_CODEC_FLAC == 7);
    CHECK(AG4_CODEC_VORBIS == 8);
    CHECK(AG4_CODEC_OPUS == 9);
    CHECK(AG4_CODEC_PCM == 10);
    CHECK(AG4_CODEC_PCM_FLOAT == 11);
    CHECK(AG4_CODEC_ALAW == 12);
    CHECK(AG4_CODEC_MULAW == 13);
    CHECK(AG4_CODEC_ADPCM == 14);
    CHECK(AG4_CODEC_AC3 == 15);
    CHECK(AG4_CODEC_WMA == 16);
    CHECK(AG4_CODEC_WMA_PRO == 17);
    CHECK(AG4_CODEC_WMA_LOSSLESS == 18);
    CHECK(AG4_CODEC_APE == 19);
    CHECK(AG4_CODEC_WAVPACK == 20);
    CHECK(AG4_CODEC_TTA == 21);
    CHECK(AG4_CODEC_MUSEPACK == 22);
    CHECK(AG4_CODEC_EAC3 == 23);
    CHECK(static_cast<int>(ag4::Codec::Eac3) == AG4_CODEC_EAC3);
    CHECK(AG4_CODEC_SPEEX == 24);
    CHECK(static_cast<int>(ag4::Codec::Speex) == AG4_CODEC_SPEEX);
    CHECK(static_cast<int>(ag4::Codec::Musepack) == AG4_CODEC_MUSEPACK);
}

TEST_CASE("enums: the channel modes") {
    CHECK(AG4_CHANNEL_MODE_UNKNOWN == 0);
    CHECK(AG4_CHANNEL_MODE_MONO == 1);
    CHECK(AG4_CHANNEL_MODE_STEREO == 2);
    CHECK(AG4_CHANNEL_MODE_JOINT_STEREO == 3);
    CHECK(AG4_CHANNEL_MODE_DUAL_CHANNEL == 4);
    CHECK(AG4_CHANNEL_MODE_MULTICHANNEL == 5);
}

TEST_CASE("enums: the C++ enums have the sizes of the concept and every value of the C header") {
    CHECK(sizeof(ag4::Container) == 2);
    CHECK(sizeof(ag4::Codec) == 2);
    CHECK(sizeof(ag4::ChannelMode) == 1);
    CHECK(static_cast<int>(ag4::Container::AacAdif) == AG4_CONTAINER_AAC_ADIF);
    CHECK(static_cast<int>(ag4::Codec::Musepack) == AG4_CODEC_MUSEPACK);
    CHECK(static_cast<int>(ag4::ChannelMode::Multichannel) == AG4_CHANNEL_MODE_MULTICHANNEL);
}

TEST_CASE("ag4_identity: 32 bytes without padding, the fields in the order of the header") {
    CHECK(sizeof(ag4_identity) == 32);
    CHECK(offsetof(ag4_identity, struct_size) == 0);
    CHECK(offsetof(ag4_identity, container) == 4);
    CHECK(offsetof(ag4_identity, codec) == 8);
    CHECK(offsetof(ag4_identity, confidence) == 12);
    CHECK(offsetof(ag4_identity, raw_codec_id) == 16);
    CHECK(offsetof(ag4_identity, version) == 20);
    CHECK(offsetof(ag4_identity, layer) == 24);
    CHECK(offsetof(ag4_identity, profile) == 28);
}
