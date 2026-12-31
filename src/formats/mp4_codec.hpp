// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The codec configurations of an audio sample entry of the MP4 family (M2.6c, digest docs/formats/mp4-sources.md sections 4.2 to 4.7, plan Decisions 2, 3
// and 5): `esds` with its descriptors and the AudioSpecificConfig, `dac3`, `dec3`, `dOps`, `dfLa` (through parse_flac_streaminfo), the ALAC cookie in both
// forms, and the first MPEG audio frame of an MP3 track (through parse_frame_header).  The properties of an audio track come from here (Decision 5):
// the sample rate, the channels and the bits of the codec configuration win over the fields of the sample entry, which are the reader's fallback.
//
// Every parse_* function is a pure function of the bytes of one box payload (so that the fuzz target and the tests need no file); `position` is the
// absolute file offset of the first byte, used for the issues.  What does not fit the rules is an Mp4Issue (Warning; Info for what the sources tolerate)
// and the values read so far are kept; a configuration that cannot be read at all (too short for its fixed fields, an unknown version) is nullopt.
// Nothing is guessed: a reserved value is reported and leaves the field 0.
//
// This unit does not choose the track and does not compute durations, delay or padding (Decision 4 and 5 are the reader's).
//
// read_codec_config is the interface of the reader (Task 8): given a parsed sound entry (mp4_movie.hpp) it reads the configuration box that belongs to
// the codec and returns the Mp4CodecInfo.  A value that the configuration does not give is 0 ("not in the config"): the reader then falls back to the
// sample entry.  The mapping to the codec enum is Decision 3.

#include "core/enums.hpp"
#include "formats/aac.hpp"
#include "formats/flac_metadata.hpp"
#include "formats/mp4_box.hpp"
#include "formats/mp4_movie.hpp"
#include "formats/mpeg_frame.hpp"
#include "io/source.hpp"
#include "model/range.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

// ---- esds (digest 4.2)

struct Mp4Esds {
    uint16_t es_id = 0;
    uint8_t stream_priority = 0;                  // the 5 bits behind the three flags
    std::optional<uint16_t> depends_on_es_id;     // streamDependenceFlag
    std::optional<std::string> url;               // URL_Flag: the URLstring bytes
    std::optional<uint16_t> ocr_es_id;            // OCRstreamFlag
    bool has_decoder_config = false;              // a DecoderConfigDescriptor with its 13 fixed bytes was read; the fields below are valid
    uint8_t object_type = 0;                      // objectTypeIndication (MP4RA oti.csv): 0x40 MPEG-4 audio, 0x66-0x68 AAC of 13818-7, 0x69 / 0x6B MPEG audio
    uint8_t stream_type = 0;                      // 5 = audio (MP4RA stream-types.csv)
    bool up_stream = false;
    uint32_t buffer_size_db = 0;
    uint32_t max_bitrate = 0;                     // bit/s, 0 = unknown
    uint32_t avg_bitrate = 0;                     // bit/s, 0 = unknown
    bool has_decoder_specific_info = false;
    std::vector<std::byte> decoder_specific_info; // the AudioSpecificConfig for object type 0x40 (clamped to the descriptor it sits in)
};

// `payload` includes the version and flags of the full box.  Version other than 0, a first descriptor that is not the ES_Descriptor (tag 3), a descriptor
// header that does not fit: nullopt.  Descriptor lengths (1 to 4 expandable bytes) that run past the descriptor around them are clamped and reported.
std::optional<Mp4Esds> parse_esds(std::span<const std::byte> payload, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- AudioSpecificConfig (digest 4.2)

enum class Mp4AscSignalling : uint8_t {
    None,           // no SBR / PS signalling in the configuration
    Hierarchical,   // explicit: the first object type is 5 (SBR) or 29 (PS), the core object type follows the extension rate
    Backward,       // implicit, backward compatible: the sync extension 0x2B7 (and 0x548 for PS) behind the core configuration
};

// program_config_element(): the channel layout for channel configuration 0.  The structure and its parser are shared with the AAC reader
// (formats/aac.hpp, M2.6h): the same syntax in the MP4 AudioSpecificConfig, in an ADIF header and in an ADTS raw data block.
using Mp4PceElement = AacPceElement;
using Mp4ProgramConfig = AacProgramConfig;

struct Mp4AudioSpecificConfig {
    Mp4AscSignalling signalling = Mp4AscSignalling::None;
    uint32_t outer_audio_object_type = 0;   // the first audioObjectType as stored (5 or 29 in the hierarchical form)
    uint32_t audio_object_type = 0;         // the core codec's: the second one in the hierarchical form
    uint32_t extension_audio_object_type = 0;   // 5 (SBR) or 22 when SBR is signalled, else 0
    bool sbr = false;
    bool ps = false;
    uint32_t sampling_frequency_index = 0;  // as stored: 0 to 12, 15 explicit, 13 / 14 reserved
    uint32_t core_sample_rate = 0;          // Hz, 0 if the index is reserved
    uint32_t extension_sampling_frequency_index = 0;
    uint32_t extension_sample_rate = 0;     // Hz, the SBR rate; 0 without SBR (or a reserved index)
    uint32_t channel_configuration = 0;     // as stored (0 = program_config_element)
    uint32_t extension_channel_configuration = 0;   // object type 22 only
    uint32_t channels = 0;                  // of the core: the table, or the program_config_element; 0 if reserved, absent or unknown
    uint32_t output_sample_rate = 0;        // the extension rate if SBR is signalled, else the core rate
    uint32_t output_channels = 0;           // 2 if PS is signalled, else `channels`
    // GASpecificConfig
    bool specific_config_parsed = false;    // the object type has a GASpecificConfig and it was read to its end (nothing else of the config is interpreted)
    bool frame_length_flag = false;
    uint32_t frame_length = 0;              // samples per frame: 1024 / 960 (object type 23: 512 / 480); 0 if the specific config was not parsed
    bool depends_on_core_coder = false;
    uint32_t core_coder_delay = 0;
    bool extension_flag = false;
    uint32_t layer_nr = 0;
    uint32_t ep_config = 0;
    std::optional<Mp4ProgramConfig> pce;
    bool complete = true;                   // false: the bits ended inside the part that was being read (reported)

    // The "profile" of the identity (plan Decision 2): 29 when PS is signalled, 5 when SBR is signalled behind another core, else the object type.
    uint32_t profile() const noexcept {
        if (ps) return 29;
        if (sbr && extension_audio_object_type == 5) return 5;
        return audio_object_type;
    }
};

// The bytes of the DecoderSpecificInfo.  Fewer than the 13 bits of the fixed part (object type, rate index, channel configuration): nullopt.
std::optional<Mp4AudioSpecificConfig> parse_audio_specific_config(std::span<const std::byte> data, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- AC-3 and E-AC-3 (ETSI TS 102 366 Annex F, digest 4.4)

struct Mp4Ac3 {
    uint8_t fscod = 0, bsid = 0, bsmod = 0, acmod = 0;
    bool lfeon = false;
    uint8_t bit_rate_code = 0;
    uint32_t sample_rate = 0;       // 48000, 44100, 32000; 0 for the reserved fscod 3
    uint32_t channels = 0;          // the full-bandwidth channels of acmod (1+1 = 2) plus the LFE
    uint32_t bit_rate = 0;          // bit/s from the table of F.4.1 (32 to 640 kbit/s); 0 for a code above 18
};
std::optional<Mp4Ac3> parse_dac3(std::span<const std::byte> payload, uint64_t position, const std::string& path, Mp4Issues& issues);

struct Mp4Eac3Substream {
    uint8_t fscod = 0, bsid = 0, bsmod = 0, acmod = 0;
    bool asvc = false;              // associated service
    bool lfeon = false;
    uint8_t num_dep_sub = 0;
    uint16_t chan_loc = 0;          // 9 bits, only when num_dep_sub > 0
    uint32_t channels = 0;          // the independent substream (acmod, lfeon) plus the channels its dependent substreams add (chan_loc)
};
struct Mp4Eac3 {
    uint32_t data_rate = 0;         // kbit/s of the whole stream
    uint32_t declared_substreams = 0;   // num_ind_sub + 1
    std::vector<Mp4Eac3Substream> substreams;   // the ones that fit the box
    uint32_t sample_rate = 0;       // of substream 0: 48000, 44100, 32000; 0 for fscod 3 (the reduced rates are in the bitstream: use the entry / mdhd)
    uint32_t channels = 0;          // of substream 0 (the main program)
    uint32_t bit_rate = 0;          // data_rate x 1000
};
std::optional<Mp4Eac3> parse_dec3(std::span<const std::byte> payload, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- Opus (digest 4.5)

struct Mp4Opus {
    uint8_t version = 0;
    uint8_t output_channel_count = 0;
    uint16_t pre_skip = 0;          // samples at 48 kHz
    uint32_t input_sample_rate = 0;
    int16_t output_gain = 0;        // Q7.8 dB
    uint8_t channel_mapping_family = 0;
    uint8_t stream_count = 0, coupled_count = 0;
    std::vector<uint8_t> channel_mapping;
};
// Version other than 0: nullopt (the fields behind it must not be read).
std::optional<Mp4Opus> parse_dops(std::span<const std::byte> payload, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- FLAC (digest 4.6)

struct Mp4FlacConfig {
    FlacStreamInfo stream_info;
    uint64_t total_samples = 0;     // 0 = unknown
};
// `payload` includes the version and flags of the full box; the first block must be STREAMINFO.
std::optional<Mp4FlacConfig> parse_dfla(std::span<const std::byte> payload, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- ALAC (digest 4.3)

enum class Mp4AlacLayoutSource : uint8_t { None, InCookie, ChanBox };
struct Mp4AlacConfig {
    uint32_t frame_length = 0;
    uint8_t compatible_version = 0;
    uint8_t bit_depth = 0;
    uint8_t pb = 0, mb = 0, kb = 0;
    uint8_t channels = 0;
    uint16_t max_run = 0;
    uint32_t max_frame_bytes = 0;
    uint32_t avg_bit_rate = 0;      // bit/s, 0 = unknown
    uint32_t sample_rate = 0;
    uint32_t layout_tag = 0;        // the Core Audio channel layout tag; 0 without a layout
    Mp4AlacLayoutSource layout_source = Mp4AlacLayoutSource::None;
};
// `payload` = the `alac` box payload: version and flags, the 24-byte cookie, the optional 24-byte channel layout info.  The same bytes in both forms (bare
// in the sample entry, or inside `wave`).  `chan_box`: the `chan` box of the entry (the wave form), used when the cookie has no layout info.
std::optional<Mp4AlacConfig> parse_alac(std::span<const std::byte> payload, const std::optional<Mp4ChannelLayout>& chan_box, uint64_t position, const std::string& path,
                                        Mp4Issues& issues);

// ---- MPEG audio in MP4 (digest 4.7)

struct Mp4MpegAudio {
    mpeg::Version version = mpeg::Version::Mpeg1;
    mpeg::Layer layer = mpeg::Layer::III;
    uint32_t sample_rate = 0;
    uint32_t channels = 0;          // 1 for mono, else 2
    uint32_t bit_rate = 0;          // bit/s of that frame
    uint32_t samples_per_frame = 0;
};
// The four bytes at the start of the first sample.  Fewer than 4 bytes or an invalid header: nullopt, reported.  `object_type`: the esds objectTypeIndication
// (0x6B MPEG-1, 0x69 MPEG-2 audio) to compare with the frame, 0 for the QuickTime entries `.mp3` and 0x6D730055.
std::optional<Mp4MpegAudio> parse_mpeg_audio_sample(std::span<const std::byte> sample_start, unsigned object_type, uint64_t position, const std::string& path, Mp4Issues& issues);

// ---- the entry

struct Mp4CodecInfo {
    uint32_t raw_codec_id = 0;      // the 4CC of the entry as stored (`enca` stays `enca`)
    uint32_t format = 0;            // the effective 4CC: the `frma` format of an `enca` entry, else raw_codec_id
    bool encrypted = false;
    Codec codec = Codec::Unknown;
    uint32_t profile = 0;           // mp4a: the MPEG-4 audio object type (Mp4AudioSpecificConfig::profile()); 0 elsewhere
    // From the configuration; 0 = not in the configuration (the reader falls back to the sample entry).
    uint32_t sample_rate = 0;       // the output rate (SBR rate for HE-AAC)
    uint32_t core_sample_rate = 0;  // before SBR (AAC only)
    uint32_t channels = 0;          // the output channels (2 for PS)
    uint32_t bits = 0;              // FLAC, ALAC
    uint32_t nominal_bit_rate = 0;  // bit/s: esds avgBitrate, dac3 bit rate, dec3 data rate, the ALAC average; 0 = none given
    uint32_t max_bit_rate = 0;      // bit/s: esds maxBitrate, ALAC maxFrameBytes is not converted
    bool wants_first_sample = false;    // MPEG audio (esds 0x69 / 0x6B, `.mp3`, 0x6D730055): sample rate and channels come from the first frame
    std::optional<Mp4Esds> esds;
    std::optional<Mp4AudioSpecificConfig> asc;
    std::optional<Mp4Ac3> ac3;
    std::optional<Mp4Eac3> eac3;
    std::optional<Mp4Opus> opus;
    std::optional<Mp4FlacConfig> flac;
    std::optional<Mp4AlacConfig> alac;
    std::optional<Mp4MpegAudio> mpeg;
};

// Decision 3 for the entries that need no configuration: `.mp3` and 0x6D730055 Mp3, alac, fLaC, Opus, ac-3, ec-3 Eac3, lpcm / twos / sowt / in24 /
// in32 / raw  / NONE Pcm, fl32 / fl64 PcmFloat, ulaw MuLaw, alaw ALaw, ima4 Adpcm; `lpcm` with the float flag (0x1) of QuickTime version 2 is PcmFloat.
// `mp4a` (decided by its configuration) and `enca` (by its frma) and everything else: Other.
Codec mp4_codec_for_format(uint32_t format, uint32_t lpcm_format_flags = 0) noexcept;

// Reads the configuration of an audio entry (`entry.audio`; an entry that was not parsed gives only raw_codec_id, format and the codec by its format).
// `path` is the structure path of the entry ("moov/trak/mdia/minf/stbl/stsd/mp4a"); the issues name the configuration box below it.  `first_sample`: the
// byte range of the first sample of the track, for the entries that want it (an MPEG frame header is read from its first 4 bytes); without it such an
// entry gets wants_first_sample and, for mp4a, the codec Other.
//
// mp4a: the esds is read; object type 0x40: the AudioSpecificConfig decides the codec (audio object type 32 / 33 / 34 Mp1 / Mp2 / Mp3, the AAC family
// 1 2 3 4 5 6 17 19 20 22 23 29 39 Aac, everything else Other) and the profile; without a DecoderSpecificInfo the object type is unknown: Other.  0x66 to
// 0x68: Aac (the profile 1 / 2 / 3 when there is no AudioSpecificConfig).  0x69 / 0x6B: the layer of the first frame.  Any other object type: Other.
// An `enca` entry is read as its frma format, with a warning "encrypted".
Mp4CodecInfo read_codec_config(const ByteSource& src, const Mp4SampleEntry& entry, const std::string& path, Mp4Issues& issues,
                               const std::optional<ByteRange>& first_sample = std::nullopt);

}  // namespace ag4
