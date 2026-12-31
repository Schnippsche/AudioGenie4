// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The C++ enums of the configuration values (concept 5.1).  The numbers are the C constants of ag4.h; the static_asserts keep them
// in step.

#include <ag4/ag4.h>

#include <cstdint>

namespace ag4 {

enum class Container : uint16_t {
    Unknown = 0, MpegAudio, Mp4, Flac, Ogg, Wav, Rf64, Rifx, Asf, MonkeysAudio, WavPack, Tta, Musepack, AacAdts, AacAdif,
    Aiff, Bw64
};
enum class Codec : uint16_t {
    Unknown = 0, Other, Mp1, Mp2, Mp3, Aac, Alac, Flac, Vorbis, Opus, Pcm, PcmFloat, ALaw, MuLaw, Adpcm, Ac3,
    Wma, WmaPro, WmaLossless, Ape, WavPack, Tta, Musepack, Eac3, Speex
};
enum class ChannelMode : uint8_t { Unknown = 0, Mono, Stereo, JointStereo, DualChannel, Multichannel };
enum class TagType : uint16_t {
    None = 0, Id3v1, Id3v2_2, Id3v2_3, Id3v2_4, Ape1, Ape2, Lyrics3v1, Lyrics3v2,
    VorbisComment, Mp4Ilst, AsfContent, AsfExtended, AsfMetadataLibrary,
    RiffInfo, RiffBext, RiffCart, RiffDisp,
    Id3v2InContainer, AiffText, FlacPictures, Mp4Mdta, Mp4Udta, Asset3gpp, Mp4Chapters, AsfMetadata,
    MusepackChapters, MusepackGain
};
enum class TagPosition : uint8_t { Unknown = 0, Start, End, Inside };
enum class Field : uint16_t {
    None = 0, Title, Artist, Album, AlbumArtist, Composer, Genre, Year, Date, Track, TrackTotal, Disc, DiscTotal,
    Comment, Lyrics, Copyright, Encoder, Bpm, Isrc, Compilation, Rating, ReplayGainTrack, ReplayGainAlbum
};
enum class PictureType : uint8_t {
    Other = 0, FileIcon32, OtherFileIcon, FrontCover, BackCover, Leaflet, Media, LeadArtist, Artist, Conductor,
    Band, Composer, Lyricist, RecordingLocation, DuringRecording, DuringPerformance, ScreenCapture,
    BrightFish, Illustration, BandLogo, PublisherLogo
};
enum class ImageFormat : uint8_t { Unknown = 0, Jpeg, Png, Gif, Bmp, Tiff, WebP, Avif, Heif, Link };
enum class LinkPolicy : uint8_t { Off = 1, LocalFiles, Any };
enum class TextFallback : uint8_t { Windows1252 = 1, Latin1, Utf8Strict };
enum class WriteStrategy : uint8_t { Auto = 1, AlwaysRebuild, InPlaceOnly };
enum class SecondaryTagPolicy : uint8_t { SyncExisting = 1, Leave, Remove };
enum class Id3v2Encoding : uint8_t { Latin1 = 1, Utf16, Utf16Be, Utf8 };
enum class VerifyLevel : uint8_t { Full = 1, Structure };
enum class DigestAlgorithm : uint8_t { FromConfig = 0, Md5, Sha256, XxHash3_128 };
enum class LogLevel : uint8_t { Off = 0, Error, Warning, Info, Debug };

static_assert(static_cast<int>(Container::Unknown) == AG4_CONTAINER_UNKNOWN && static_cast<int>(Container::MpegAudio) == AG4_CONTAINER_MPEG_AUDIO &&
              static_cast<int>(Container::Flac) == AG4_CONTAINER_FLAC && static_cast<int>(Container::AacAdif) == AG4_CONTAINER_AAC_ADIF &&
              static_cast<int>(Container::Aiff) == AG4_CONTAINER_AIFF && static_cast<int>(Container::Bw64) == AG4_CONTAINER_BW64);
static_assert(static_cast<int>(Codec::Unknown) == AG4_CODEC_UNKNOWN && static_cast<int>(Codec::Mp3) == AG4_CODEC_MP3 &&
              static_cast<int>(Codec::Opus) == AG4_CODEC_OPUS && static_cast<int>(Codec::Musepack) == AG4_CODEC_MUSEPACK);
static_assert(static_cast<int>(ChannelMode::Unknown) == AG4_CHANNEL_MODE_UNKNOWN && static_cast<int>(ChannelMode::Stereo) == AG4_CHANNEL_MODE_STEREO &&
              static_cast<int>(ChannelMode::Multichannel) == AG4_CHANNEL_MODE_MULTICHANNEL);
static_assert(static_cast<int>(TagType::None) == AG4_TAG_NONE && static_cast<int>(TagType::Id3v2_4) == AG4_TAG_ID3V2_4 &&
              static_cast<int>(TagType::Lyrics3v2) == AG4_TAG_LYRICS3V2 && static_cast<int>(TagType::Id3v2InContainer) == AG4_TAG_ID3V2_IN_CONTAINER &&
              static_cast<int>(TagType::AiffText) == AG4_TAG_AIFF_TEXT &&
              static_cast<int>(TagType::FlacPictures) == AG4_TAG_FLAC_PICTURES &&
              static_cast<int>(TagType::Mp4Mdta) == AG4_TAG_MP4_MDTA && static_cast<int>(TagType::Mp4Udta) == AG4_TAG_MP4_UDTA &&
              static_cast<int>(TagType::Asset3gpp) == AG4_TAG_3GPP_ASSET && static_cast<int>(TagType::Mp4Chapters) == AG4_TAG_MP4_CHAPTERS &&
              static_cast<int>(TagType::AsfMetadata) == AG4_TAG_ASF_METADATA &&
              static_cast<int>(TagType::MusepackChapters) == AG4_TAG_MUSEPACK_CHAPTERS && static_cast<int>(TagType::MusepackGain) == AG4_TAG_MUSEPACK_GAIN);
static_assert(static_cast<int>(Codec::Musepack) == AG4_CODEC_MUSEPACK && static_cast<int>(Codec::Eac3) == AG4_CODEC_EAC3 &&
              static_cast<int>(Codec::Speex) == AG4_CODEC_SPEEX);
static_assert(static_cast<int>(TagPosition::Unknown) == AG4_TAG_POSITION_UNKNOWN && static_cast<int>(TagPosition::Inside) == AG4_TAG_POSITION_INSIDE);
static_assert(static_cast<int>(Field::None) == AG4_FIELD_NONE && static_cast<int>(Field::Genre) == AG4_FIELD_GENRE &&
              static_cast<int>(Field::ReplayGainAlbum) == AG4_FIELD_REPLAYGAIN_ALBUM);
static_assert(static_cast<int>(PictureType::Other) == AG4_PICTURE_OTHER && static_cast<int>(PictureType::FrontCover) == AG4_PICTURE_FRONT_COVER &&
              static_cast<int>(PictureType::PublisherLogo) == AG4_PICTURE_PUBLISHER_LOGO);
static_assert(static_cast<int>(ImageFormat::Unknown) == AG4_IMAGE_UNKNOWN && static_cast<int>(ImageFormat::Link) == AG4_IMAGE_LINK);
static_assert(static_cast<int>(LinkPolicy::Off) == AG4_LINKS_OFF && static_cast<int>(LinkPolicy::Any) == AG4_LINKS_ANY);
static_assert(static_cast<int>(TextFallback::Windows1252) == AG4_TEXT_FALLBACK_WINDOWS1252 &&
              static_cast<int>(TextFallback::Utf8Strict) == AG4_TEXT_FALLBACK_UTF8_STRICT);
static_assert(static_cast<int>(WriteStrategy::Auto) == AG4_WRITE_AUTO &&
              static_cast<int>(WriteStrategy::InPlaceOnly) == AG4_WRITE_IN_PLACE_ONLY);
static_assert(static_cast<int>(SecondaryTagPolicy::SyncExisting) == AG4_SECONDARY_SYNC_EXISTING &&
              static_cast<int>(SecondaryTagPolicy::Remove) == AG4_SECONDARY_REMOVE);
static_assert(static_cast<int>(Id3v2Encoding::Latin1) == AG4_ID3V2_LATIN1 && static_cast<int>(Id3v2Encoding::Utf8) == AG4_ID3V2_UTF8);
static_assert(static_cast<int>(VerifyLevel::Full) == AG4_VERIFY_FULL && static_cast<int>(VerifyLevel::Structure) == AG4_VERIFY_STRUCTURE);
static_assert(static_cast<int>(DigestAlgorithm::FromConfig) == AG4_DIGEST_FROM_CONFIG &&
              static_cast<int>(DigestAlgorithm::XxHash3_128) == AG4_DIGEST_XXHASH3_128);
static_assert(static_cast<int>(LogLevel::Off) == AG4_LOG_OFF && static_cast<int>(LogLevel::Debug) == AG4_LOG_DEBUG);

}  // namespace ag4
