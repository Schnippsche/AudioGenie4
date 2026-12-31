// SPDX-License-Identifier: LGPL-2.1-or-later
// AudioGenie4 for Delphi 2009 or newer and Free Pascal 3.2 or newer: one unit.  Put ag4.dll of the same architecture next to the program.  TAudioFile is the class to
// start with; the functions ag4_... are those of ag4.h, where all of them are described.
unit AudioGenie4;

{$IFDEF FPC}{$MODE DELPHIUNICODE}{$ENDIF}

interface

uses
  SysUtils;

const
{$IFDEF MSWINDOWS}
  AG4_LIBRARY = 'ag4.dll';
{$ELSE}{$IFDEF DARWIN}
  AG4_LIBRARY = 'libag4.dylib';
{$ELSE}
  AG4_LIBRARY = 'libag4.so';
{$ENDIF}{$ENDIF}

// AG4-GENERATED-BEGIN (bindings/generate.py)
const
  AG4_OK = 0;
  AG4_OK_WITH_WARNINGS = 1;
  AG4_NOT_FOUND = -100;
  AG4_ACCESS_DENIED = -101;
  AG4_SHARING_VIOLATION = -102;
  AG4_LOCKED = -103;
  AG4_FILE_CHANGED = -104;
  AG4_NOT_REGULAR_FILE = -105;
  AG4_UNSUPPORTED_FORMAT = -106;
  AG4_INVALID_STRUCTURE = -107;
  AG4_TRUNCATED = -108;
  AG4_UNSUPPORTED = -109;
  AG4_ENCRYPTED = -110;
  AG4_LIMIT_EXCEEDED = -111;
  AG4_WORK_BUDGET_EXCEEDED = -112;
  AG4_LINK_REFUSED = -113;
  AG4_IO_ERROR = -114;
  AG4_DISK_FULL = -200;
  AG4_QUOTA_EXCEEDED = -201;
  AG4_WRITE_FAILED = -202;
  AG4_DIRECTORY_NOT_WRITABLE = -203;
  AG4_READ_ONLY_FILE = -204;
  AG4_HARD_LINKED = -205;
  AG4_REPLACE_FAILED = -206;
  AG4_REPLACE_INCOMPLETE = -207;
  AG4_NEEDS_REBUILD = -208;
  AG4_VERIFICATION_FAILED = -209;
  AG4_VALUE_TOO_LARGE = -210;
  AG4_VALUE_NOT_REPRESENTABLE = -211;
  AG4_INVALID_ARGUMENT = -300;
  AG4_BUFFER_TOO_SMALL = -301;
  AG4_WRONG_STATE = -302;
  AG4_BUSY = -303;
  AG4_CANCELLED = -304;
  AG4_TIMEOUT = -305;
  AG4_OUT_OF_MEMORY = -306;
  AG4_NOT_AVAILABLE = -307;
  AG4_ALREADY_EXISTS = -308;
  AG4_INTERNAL = -900;
  AG4_CAP_OFD_LOCKS = 1;
  AG4_CAP_BLOCK_CLONING = 2;
  AG4_CAP_FORMAT_MPEG_AUDIO = 1;
  AG4_CAP_FORMAT_WAV = 2;
  AG4_CAP_FORMAT_RF64 = 4;
  AG4_CAP_FORMAT_RIFX = 8;
  AG4_CAP_FORMAT_AIFF = 16;
  AG4_CAP_FORMAT_BW64 = 32;
  AG4_CAP_FORMAT_FLAC = 64;
  AG4_CAP_FORMAT_MP4 = 128;
  AG4_CAP_FORMAT_ASF = 256;
  AG4_CAP_FORMAT_MONKEYS_AUDIO = 512;
  AG4_CAP_FORMAT_WAVPACK = 1024;
  AG4_CAP_FORMAT_OGG = 2048;
  AG4_CAP_FORMAT_AAC = 4096;
  AG4_CAP_FORMAT_TTA = 8192;
  AG4_CAP_FORMAT_MUSEPACK = 16384;
  AG4_OPT_MAX_TAG_SIZE = 100;
  AG4_OPT_MAX_PICTURE_SIZE = 101;
  AG4_OPT_MAX_PICTURES_PER_FILE = 102;
  AG4_OPT_MAX_TAGS_PER_FILE = 103;
  AG4_OPT_MAX_ITEMS_PER_TAG = 104;
  AG4_OPT_MAX_DECOMPRESSED_PER_TAG = 105;
  AG4_OPT_MAX_NESTING_DEPTH = 106;
  AG4_OPT_MAX_CHAPTER_NODES = 107;
  AG4_OPT_MAX_MEMORY_PER_HANDLE = 108;
  AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE = 109;
  AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS = 110;
  AG4_OPT_MAX_MP4_SAMPLE_RANGES = 111;
  AG4_OPT_MAX_OGG_PAGES = 112;
  AG4_OPT_CANCEL_AFTER_MS = 113;
  AG4_OPT_LINKS = 200;
  AG4_OPT_MAX_LINKED_FILE_SIZE = 201;
  AG4_OPT_LINK_BASE_DIRECTORY = 202;
  AG4_OPT_TEXT_FALLBACK = 300;
  AG4_OPT_EXACT_FRAME_SCAN = 301;
  AG4_OPT_WRITE = 400;
  AG4_OPT_SECONDARY_TAGS = 401;
  AG4_OPT_ID3V2_VERSION = 402;
  AG4_OPT_ID3V2_ENCODING = 403;
  AG4_OPT_PADDING_ID3V2 = 404;
  AG4_OPT_PADDING_MP4 = 405;
  AG4_OPT_PADDING_FLAC = 406;
  AG4_OPT_PADDING_ASF = 407;
  AG4_OPT_PADDING_OPUS_TAGS = 408;
  AG4_OPT_MAX_PADDING = 409;
  AG4_OPT_VERIFY = 410;
  AG4_OPT_SYNC_TO_DISK = 411;
  AG4_OPT_KEEP_MODIFICATION_TIME = 412;
  AG4_OPT_ALLOW_BREAKING_HARD_LINKS = 413;
  AG4_OPT_LOCK_TIMEOUT_MS = 414;
  AG4_OPT_ALIGN_FOR_BLOCK_CLONING = 415;
  AG4_OPT_PADDING_RIFF = 416;
  AG4_OPT_READ_BLOCK_SIZE = 500;
  AG4_OPT_COPY_BLOCK_SIZE = 501;
  AG4_OPT_USE_BLOCK_CLONING = 502;
  AG4_OPT_BATCH_THREADS = 503;
  AG4_OPT_DIGEST_ALGORITHM = 600;
  AG4_OPT_LOG_LEVEL = 601;
  AG4_OPT_TAGS_MP3_READ = 700;
  AG4_OPT_TAGS_MP3_WRITE = 701;
  AG4_OPT_TAGS_MP3_REMOVE = 702;
  AG4_OPT_TAGS_AAC_READ = 710;
  AG4_OPT_TAGS_AAC_WRITE = 711;
  AG4_OPT_TAGS_AAC_REMOVE = 712;
  AG4_OPT_TAGS_APE_READ = 720;
  AG4_OPT_TAGS_APE_WRITE = 721;
  AG4_OPT_TAGS_APE_REMOVE = 722;
  AG4_OPT_TAGS_WAVPACK_READ = 730;
  AG4_OPT_TAGS_WAVPACK_WRITE = 731;
  AG4_OPT_TAGS_WAVPACK_REMOVE = 732;
  AG4_OPT_TAGS_FLAC_READ = 740;
  AG4_OPT_TAGS_FLAC_WRITE = 741;
  AG4_OPT_TAGS_FLAC_REMOVE = 742;
  AG4_OPT_TAGS_OGG_READ = 750;
  AG4_OPT_TAGS_OGG_WRITE = 751;
  AG4_OPT_TAGS_OGG_REMOVE = 752;
  AG4_OPT_TAGS_WAV_READ = 760;
  AG4_OPT_TAGS_WAV_WRITE = 761;
  AG4_OPT_TAGS_WAV_REMOVE = 762;
  AG4_OPT_TAGS_AIFF_READ = 770;
  AG4_OPT_TAGS_AIFF_WRITE = 771;
  AG4_OPT_TAGS_AIFF_REMOVE = 772;
  AG4_OPT_TAGS_MP4_READ = 780;
  AG4_OPT_TAGS_MP4_WRITE = 781;
  AG4_OPT_TAGS_MP4_REMOVE = 782;
  AG4_OPT_TAGS_ASF_READ = 790;
  AG4_OPT_TAGS_ASF_WRITE = 791;
  AG4_OPT_TAGS_ASF_REMOVE = 792;
  AG4_OPT_TAGS_TTA_READ = 800;
  AG4_OPT_TAGS_TTA_WRITE = 801;
  AG4_OPT_TAGS_TTA_REMOVE = 802;
  AG4_OPT_TAGS_MUSEPACK_READ = 810;
  AG4_OPT_TAGS_MUSEPACK_WRITE = 811;
  AG4_OPT_TAGS_MUSEPACK_REMOVE = 812;
  AG4_LINKS_OFF = 1;
  AG4_LINKS_LOCAL_FILES = 2;
  AG4_LINKS_ANY = 3;
  AG4_TEXT_FALLBACK_WINDOWS1252 = 1;
  AG4_TEXT_FALLBACK_LATIN1 = 2;
  AG4_TEXT_FALLBACK_UTF8_STRICT = 3;
  AG4_WRITE_AUTO = 1;
  AG4_WRITE_ALWAYS_REBUILD = 2;
  AG4_WRITE_IN_PLACE_ONLY = 3;
  AG4_SECONDARY_SYNC_EXISTING = 1;
  AG4_SECONDARY_LEAVE = 2;
  AG4_SECONDARY_REMOVE = 3;
  AG4_ID3V2_LATIN1 = 1;
  AG4_ID3V2_UTF16 = 2;
  AG4_ID3V2_UTF16BE = 3;
  AG4_ID3V2_UTF8 = 4;
  AG4_VERIFY_FULL = 1;
  AG4_VERIFY_STRUCTURE = 2;
  AG4_DIGEST_FROM_CONFIG = 0;
  AG4_DIGEST_MD5 = 1;
  AG4_DIGEST_SHA256 = 2;
  AG4_DIGEST_XXHASH3_128 = 3;
  AG4_LOG_OFF = 0;
  AG4_LOG_ERROR = 1;
  AG4_LOG_WARNING = 2;
  AG4_LOG_INFO = 3;
  AG4_LOG_DEBUG = 4;
  AG4_CONTAINER_UNKNOWN = 0;
  AG4_CONTAINER_MPEG_AUDIO = 1;
  AG4_CONTAINER_MP4 = 2;
  AG4_CONTAINER_FLAC = 3;
  AG4_CONTAINER_OGG = 4;
  AG4_CONTAINER_WAV = 5;
  AG4_CONTAINER_RF64 = 6;
  AG4_CONTAINER_RIFX = 7;
  AG4_CONTAINER_ASF = 8;
  AG4_CONTAINER_MONKEYS_AUDIO = 9;
  AG4_CONTAINER_WAVPACK = 10;
  AG4_CONTAINER_TTA = 11;
  AG4_CONTAINER_MUSEPACK = 12;
  AG4_CONTAINER_AAC_ADTS = 13;
  AG4_CONTAINER_AAC_ADIF = 14;
  AG4_CONTAINER_AIFF = 15;
  AG4_CONTAINER_BW64 = 16;
  AG4_CODEC_UNKNOWN = 0;
  AG4_CODEC_OTHER = 1;
  AG4_CODEC_MP1 = 2;
  AG4_CODEC_MP2 = 3;
  AG4_CODEC_MP3 = 4;
  AG4_CODEC_AAC = 5;
  AG4_CODEC_ALAC = 6;
  AG4_CODEC_FLAC = 7;
  AG4_CODEC_VORBIS = 8;
  AG4_CODEC_OPUS = 9;
  AG4_CODEC_PCM = 10;
  AG4_CODEC_PCM_FLOAT = 11;
  AG4_CODEC_ALAW = 12;
  AG4_CODEC_MULAW = 13;
  AG4_CODEC_ADPCM = 14;
  AG4_CODEC_AC3 = 15;
  AG4_CODEC_WMA = 16;
  AG4_CODEC_WMA_PRO = 17;
  AG4_CODEC_WMA_LOSSLESS = 18;
  AG4_CODEC_APE = 19;
  AG4_CODEC_WAVPACK = 20;
  AG4_CODEC_TTA = 21;
  AG4_CODEC_MUSEPACK = 22;
  AG4_CODEC_EAC3 = 23;
  AG4_CODEC_SPEEX = 24;
  AG4_CHANNEL_MODE_UNKNOWN = 0;
  AG4_CHANNEL_MODE_MONO = 1;
  AG4_CHANNEL_MODE_STEREO = 2;
  AG4_CHANNEL_MODE_JOINT_STEREO = 3;
  AG4_CHANNEL_MODE_DUAL_CHANNEL = 4;
  AG4_CHANNEL_MODE_MULTICHANNEL = 5;
  AG4_TAG_NONE = 0;
  AG4_TAG_ID3V1 = 1;
  AG4_TAG_ID3V2_2 = 2;
  AG4_TAG_ID3V2_3 = 3;
  AG4_TAG_ID3V2_4 = 4;
  AG4_TAG_APE1 = 5;
  AG4_TAG_APE2 = 6;
  AG4_TAG_LYRICS3V1 = 7;
  AG4_TAG_LYRICS3V2 = 8;
  AG4_TAG_VORBIS_COMMENT = 9;
  AG4_TAG_MP4_ILST = 10;
  AG4_TAG_ASF_CONTENT = 11;
  AG4_TAG_ASF_EXTENDED = 12;
  AG4_TAG_ASF_METADATA_LIBRARY = 13;
  AG4_TAG_RIFF_INFO = 14;
  AG4_TAG_RIFF_BEXT = 15;
  AG4_TAG_RIFF_CART = 16;
  AG4_TAG_RIFF_DISP = 17;
  AG4_TAG_ID3V2_IN_CONTAINER = 18;
  AG4_TAG_AIFF_TEXT = 19;
  AG4_TAG_FLAC_PICTURES = 20;
  AG4_TAG_MP4_MDTA = 21;
  AG4_TAG_MP4_UDTA = 22;
  AG4_TAG_3GPP_ASSET = 23;
  AG4_TAG_MP4_CHAPTERS = 24;
  AG4_TAG_ASF_METADATA = 25;
  AG4_TAG_MUSEPACK_CHAPTERS = 26;
  AG4_TAG_MUSEPACK_GAIN = 27;
  AG4_TAG_POSITION_UNKNOWN = 0;
  AG4_TAG_POSITION_START = 1;
  AG4_TAG_POSITION_END = 2;
  AG4_TAG_POSITION_INSIDE = 3;
  AG4_FIELD_NONE = 0;
  AG4_FIELD_TITLE = 1;
  AG4_FIELD_ARTIST = 2;
  AG4_FIELD_ALBUM = 3;
  AG4_FIELD_ALBUM_ARTIST = 4;
  AG4_FIELD_COMPOSER = 5;
  AG4_FIELD_GENRE = 6;
  AG4_FIELD_YEAR = 7;
  AG4_FIELD_DATE = 8;
  AG4_FIELD_TRACK = 9;
  AG4_FIELD_TRACK_TOTAL = 10;
  AG4_FIELD_DISC = 11;
  AG4_FIELD_DISC_TOTAL = 12;
  AG4_FIELD_COMMENT = 13;
  AG4_FIELD_LYRICS = 14;
  AG4_FIELD_COPYRIGHT = 15;
  AG4_FIELD_ENCODER = 16;
  AG4_FIELD_BPM = 17;
  AG4_FIELD_ISRC = 18;
  AG4_FIELD_COMPILATION = 19;
  AG4_FIELD_RATING = 20;
  AG4_FIELD_REPLAYGAIN_TRACK = 21;
  AG4_FIELD_REPLAYGAIN_ALBUM = 22;
  AG4_PICTURE_OTHER = 0;
  AG4_PICTURE_FILE_ICON_32 = 1;
  AG4_PICTURE_OTHER_FILE_ICON = 2;
  AG4_PICTURE_FRONT_COVER = 3;
  AG4_PICTURE_BACK_COVER = 4;
  AG4_PICTURE_LEAFLET = 5;
  AG4_PICTURE_MEDIA = 6;
  AG4_PICTURE_LEAD_ARTIST = 7;
  AG4_PICTURE_ARTIST = 8;
  AG4_PICTURE_CONDUCTOR = 9;
  AG4_PICTURE_BAND = 10;
  AG4_PICTURE_COMPOSER = 11;
  AG4_PICTURE_LYRICIST = 12;
  AG4_PICTURE_RECORDING_LOCATION = 13;
  AG4_PICTURE_DURING_RECORDING = 14;
  AG4_PICTURE_DURING_PERFORMANCE = 15;
  AG4_PICTURE_SCREEN_CAPTURE = 16;
  AG4_PICTURE_BRIGHT_FISH = 17;
  AG4_PICTURE_ILLUSTRATION = 18;
  AG4_PICTURE_BAND_LOGO = 19;
  AG4_PICTURE_PUBLISHER_LOGO = 20;
  AG4_IMAGE_UNKNOWN = 0;
  AG4_IMAGE_JPEG = 1;
  AG4_IMAGE_PNG = 2;
  AG4_IMAGE_GIF = 3;
  AG4_IMAGE_BMP = 4;
  AG4_IMAGE_TIFF = 5;
  AG4_IMAGE_WEBP = 6;
  AG4_IMAGE_AVIF = 7;
  AG4_IMAGE_HEIF = 8;
  AG4_IMAGE_LINK = 9;
  AG4_STATE_ANALYZED = 1;
  AG4_STATE_MODIFIED = 2;
  AG4_STATE_SAVING = 3;
  AG4_STATE_INVALID = 4;
  AG4_ITEM_TEXT = 1;
  AG4_ITEM_URL = 2;
  AG4_ITEM_COMMENT = 3;
  AG4_ITEM_LYRICS = 4;
  AG4_ITEM_PICTURE = 5;
  AG4_ITEM_NUMBER = 6;
  AG4_ITEM_BINARY = 7;
  AG4_ITEM_CHAPTER = 8;
  AG4_ITEM_OPAQUE = 9;
  AG4_ENCODING_LATIN1 = 1;
  AG4_ENCODING_WINDOWS1252 = 2;
  AG4_ENCODING_UTF16 = 3;
  AG4_ENCODING_UTF16BE = 4;
  AG4_ENCODING_UTF8 = 5;
  AG4_ENCODING_FALLBACK = 6;
  AG4_TRANSFORM_UNSYNC = 1;
  AG4_TRANSFORM_ZLIB = 2;
  AG4_TRANSFORM_BASE64 = 4;
  AG4_TRANSFORM_OGG_PAGES = 8;
  AG4_VALUE_BYTES = 1;
  AG4_VALUE_RAW = 2;
  AG4_ITEM_KEY = 1;
  AG4_ITEM_DESCRIPTION = 2;
  AG4_ITEM_LANGUAGE = 3;
  AG4_ITEM_MIME = 4;
  AG4_PICTURE_TEXT_MIME = 1;
  AG4_PICTURE_TEXT_DESCRIPTION = 2;
  AG4_PICTURE_TEXT_LINK = 3;
  AG4_SAVE_NONE = 0;
  AG4_SAVE_IN_PLACE = 1;
  AG4_SAVE_REBUILD = 2;
  AG4_DIGEST_SCHEME = 1;

type
  PAg4Handle = ^Pointer;
  PAg4ErrorInfo = ^TAg4ErrorInfo;
  TAg4ErrorInfo = record
    struct_size: Integer;
    status: Integer;
    file_position: Int64;
    warning_count: Integer;
    reserved: Integer;
  end;
  PAg4CapabilitiesInfo = ^TAg4CapabilitiesInfo;
  TAg4CapabilitiesInfo = record
    struct_size: Integer;
    flags: Integer;
    formats: Integer;
    reserved: Integer;
  end;
  PAg4Io = ^TAg4Io;
  TAg4Io = record
    struct_size: Integer;
    reserved: Integer;
    user: Pointer;
    size: Pointer;
    read_at: Pointer;
    extension_hint: Pointer;
  end;
  PAg4Identity = ^TAg4Identity;
  TAg4Identity = record
    struct_size: Integer;
    container: Integer;
    codec: Integer;
    confidence: Integer;
    raw_codec_id: Integer;
    version: Integer;
    layer: Integer;
    profile: Integer;
  end;
  PAg4CallOptions = ^TAg4CallOptions;
  TAg4CallOptions = record
    struct_size: Integer;
    reserved: Integer;
    config: Pointer;
    io: Pointer;
    progress: Pointer;
    user: Pointer;
  end;
  PAg4AudioProperties = ^TAg4AudioProperties;
  TAg4AudioProperties = record
    struct_size: Integer;
    sample_rate: Integer;
    channels: Integer;
    channel_mode: Integer;
    speaker_mask: Integer;
    bits_per_sample: Integer;
    bitrate_nominal: Integer;
    bitrate_average: Integer;
    vbr: Integer;
    samples_exact: Integer;
    encoder_delay: Integer;
    encoder_padding: Integer;
    samples: Int64;
    duration_ms: Int64;
    audio_start: Int64;
    audio_end: Int64;
    rate_multiplier: Integer;
    reserved: Integer;
  end;
  PAg4TagInfo = ^TAg4TagInfo;
  TAg4TagInfo = record
    struct_size: Integer;
    type_: Integer;
    position_: Integer;
    version_major: Integer;
    version_minor: Integer;
    damaged: Integer;
    item_count: Integer;
    picture_count: Integer;
    offset: Int64;
    length: Int64;
  end;
  PAg4ItemInfo = ^TAg4ItemInfo;
  TAg4ItemInfo = record
    struct_size: Integer;
    kind: Integer;
    encoding: Integer;
    transform: Integer;
    text_count: Integer;
    number_count: Integer;
    child_count: Integer;
    value_type: Integer;
    tag_id: Int64;
    parent_id: Int64;
    raw_offset: Int64;
    raw_length: Int64;
    value_size: Int64;
  end;
  PAg4PictureInfo = ^TAg4PictureInfo;
  TAg4PictureInfo = record
    struct_size: Integer;
    type_: Integer;
    image_format: Integer;
    width: Integer;
    height: Integer;
    depth: Integer;
    linked: Integer;
    reserved: Integer;
    tag_id: Int64;
    item_id: Int64;
    size: Int64;
  end;
  PAg4SaveReport = ^TAg4SaveReport;
  TAg4SaveReport = record
    struct_size: Integer;
    strategy: Integer;
    bytes_written: Int64;
    warning_count: Integer;
    info_count: Integer;
  end;

{ The functions of ag4.h. Text is UTF-8 with a terminating zero. }
function ag4_status_name(status: Integer): PAnsiChar; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_error_get(e: Pointer; out_: PAg4ErrorInfo): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_error_message(e: Pointer; buf: Pointer; buf_size: Integer; needed: PInteger): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_error_structure_path(e: Pointer; buf: Pointer; buf_size: Integer; needed: PInteger): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_error_warning(e: Pointer; index_: Integer; buf: Pointer; buf_size: Integer; needed: PInteger): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
procedure ag4_error_free(e: Pointer); {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_version: Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_abi_version: Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_capabilities(out_: PAg4CapabilitiesInfo): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_create(out_: PAg4Handle; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_set_int(config: Pointer; option: Integer; value: Int64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_set_string(config: Pointer; option: Integer; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_get_int(config: Pointer; option: Integer; value: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_get_string(config: Pointer; option: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_set_log_callback(config: Pointer; fn: Pointer; user: Pointer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_load(config: Pointer; text_utf8: PAnsiChar; length: Integer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_save(config: Pointer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_config_free(config: Pointer): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_close(file_: Pointer): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_state(file_: Pointer; state: PInteger): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_config(file_: Pointer; copy: PAg4Handle; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_tag_rules(file_: Pointer; config: Pointer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_recover(directory_utf8: PAnsiChar; options: PAg4CallOptions; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_probe(path_utf8: PAnsiChar; options: PAg4CallOptions; out_: PAg4Identity; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_open(path_utf8: PAnsiChar; options: PAg4CallOptions; out_: PAg4Handle; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_open_w(path_utf16: PWideChar; options: PAg4CallOptions; out_: PAg4Handle; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_identity(file_: Pointer; out_: PAg4Identity; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_audio_properties(file_: Pointer; out_: PAg4AudioProperties; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_diagnostics(file_: Pointer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_audio_ranges(file_: Pointer; options: PAg4CallOptions; pairs: PInt64; max_pairs: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_field(file_: Pointer; field: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_field_count(file_: Pointer; field: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_field_value(file_: Pointer; field: Integer; index_: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_field_tag(file_: Pointer; field: Integer; tag_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_named_field(file_: Pointer; name_utf8: PAnsiChar; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_named_field_count(file_: Pointer; name_utf8: PAnsiChar; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_named_field_value(file_: Pointer; name_utf8: PAnsiChar; index_: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_edited_field(file_: Pointer; field: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_edited_named_field(file_: Pointer; name_utf8: PAnsiChar; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_tag_field(file_: Pointer; tag_id: Int64; field: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_tag_field_count(file_: Pointer; tag_id: Int64; field: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_tag_field_value(file_: Pointer; tag_id: Int64; field: Integer; index_: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_list_tags(file_: Pointer; tag_ids: PInt64; max: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_tag_info(file_: Pointer; tag_id: Int64; out_: PAg4TagInfo; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_tag(file_: Pointer; tag_id: Int64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_add_tag(file_: Pointer; tag_type: Integer; tag_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_tag_field(file_: Pointer; tag_id: Int64; field: Integer; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_tag_field(file_: Pointer; tag_id: Int64; field: Integer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_item_text(file_: Pointer; tag_id: Int64; key_utf8: PAnsiChar; description_utf8: PAnsiChar; language: PAnsiChar; value_utf8: PAnsiChar; item_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_item_bytes(file_: Pointer; tag_id: Int64; key_utf8: PAnsiChar; description_utf8: PAnsiChar; value: Pointer; size: Integer; item_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_append_item_text(file_: Pointer; item_id: Int64; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_replace_item_text(file_: Pointer; item_id: Int64; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_item(file_: Pointer; item_id: Int64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_list_items(file_: Pointer; tag_id: Int64; item_ids: PInt64; max: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_list_child_items(file_: Pointer; item_id: Int64; item_ids: PInt64; max: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_item_info(file_: Pointer; item_id: Int64; out_: PAg4ItemInfo; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_item_string(file_: Pointer; item_id: Int64; which: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_item_text(file_: Pointer; item_id: Int64; index_: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_item_number(file_: Pointer; item_id: Int64; index_: Integer; value: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_read_item_value(file_: Pointer; item_id: Int64; options: PAg4CallOptions; buf: Pointer; buf_size: Integer; needed: PInteger; value_type: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_list_pictures(file_: Pointer; picture_ids: PInt64; max: Integer; count: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_picture_info(file_: Pointer; picture_id: Int64; out_: PAg4PictureInfo; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_picture_string(file_: Pointer; picture_id: Int64; which: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_read_picture(file_: Pointer; picture_id: Int64; options: PAg4CallOptions; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_add_picture(file_: Pointer; tag_id: Int64; picture_type: Integer; description_utf8: PAnsiChar; data: Pointer; size: Integer; picture_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_add_picture_as(file_: Pointer; tag_id: Int64; picture_type: Integer; mime_type: PAnsiChar; description_utf8: PAnsiChar; width: Integer; height: Integer; depth: Integer; colors: Integer; data: Pointer; size: Integer; picture_id: PInt64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_picture(file_: Pointer; picture_id: Int64; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_field(file_: Pointer; field: Integer; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_field(file_: Pointer; field: Integer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_set_named_field(file_: Pointer; name_utf8: PAnsiChar; value_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_remove_named_field(file_: Pointer; name_utf8: PAnsiChar; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_has_changes(file_: Pointer; changed: PInteger): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_discard_changes(file_: Pointer; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_save_changes(file_: Pointer; options: PAg4CallOptions; report: PAg4SaveReport; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_get_save_messages(file_: Pointer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_audio_digest(file_: Pointer; algorithm: Integer; options: PAg4CallOptions; out_: Pointer; out_size: Integer; scheme: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_batch_analyze(paths_utf8: PAg4Handle; count: Integer; options: PAg4CallOptions; files: PAg4Handle; statuses: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
function ag4_decode_text(bytes: Pointer; size: Integer; encoding: Integer; buf: Pointer; buf_size: Integer; needed: PInteger; err: PAg4Handle): Integer; {$IFDEF MSWINDOWS}stdcall{$ELSE}cdecl{$ENDIF}; external AG4_LIBRARY;
// AG4-GENERATED-END

type
  TAg4Strings = array of string;
  TAg4Ids = array of Int64;
  TAg4Bytes = array of Byte;

  // A call failed. Status is one of the codes AG4_..., FilePosition the place in the file or -1.
  EAudioGenie = class(Exception)
  private
    FStatus: Integer;
    FFilePosition: Int64;
  public
    constructor Create(AStatus: Integer; const AMessage: string; APosition: Int64);
    property Status: Integer read FStatus;
    property FilePosition: Int64 read FFilePosition;
  end;

  // Settings and rules for the general fields. Can be used for many files.
  TAudioConfig = class
  private
    FHandle: Pointer;
  public
    constructor Create;
    destructor Destroy; override;
    // Applies lines "key = value". Returns the warnings, for example about unknown keys.
    function Load(const Text: string): TAg4Strings;
    function Save: string;
    procedure SetInt(Option: Integer; Value: Int64);
    function GetInt(Option: Integer): Int64;
    procedure SetString(Option: Integer; const Value: string);
    function GetString(Option: Integer): string;
    property Handle: Pointer read FHandle;
  end;

  TAudioFile = class;

  // File_ is nil when Status is an error; the caller frees it.
  TAg4BatchResult = record
    Path: string;
    Status: Integer;
    File_: TAudioFile;
  end;
  TAg4BatchResults = array of TAg4BatchResult;

  // An analyzed audio file. Changes are collected and written by Save; until then the reading functions show the file as it was opened.
  // A function that reads a text returns False (or an empty string) when there is none. IDs are valid until the next save.
  TAudioFile = class
  private
    FHandle: Pointer;
    constructor CreateFromHandle(AHandle: Pointer);
  public
    constructor Create(const Path: string; Config: TAudioConfig = nil);
    destructor Destroy; override;
    property Handle: Pointer read FHandle;
    // Opens many files on all cores. Pass large collections in parts of a few hundred.
    class function OpenAll(const Paths: array of string; Config: TAudioConfig = nil): TAg4BatchResults;

    // the file
    function Identity: TAg4Identity;
    function AudioProperties: TAg4AudioProperties;
    function Diagnostics: string;
    // A hash of the audio data alone, which stays the same when tags change (AG4_DIGEST_MD5, ...).
    function AudioDigest(Algorithm: Integer): TAg4Bytes;

    // the general fields: the library finds the right tags
    function TryGetField(Field: Integer; out Value: string): Boolean; overload;
    function TryGetField(const Name: string; out Value: string): Boolean; overload;
    function GetField(Field: Integer): string; overload;
    function GetField(const Name: string): string; overload;
    function GetFieldValues(Field: Integer): TAg4Strings;
    procedure SetField(Field: Integer; const Value: string); overload;
    procedure SetField(const Name, Value: string); overload;
    procedure RemoveField(Field: Integer); overload;
    procedure RemoveField(const Name: string); overload;
    // The value a field will have after the save.
    function GetEditedField(Field: Integer): string;
    procedure SetTagRules(Config: TAudioConfig);

    // single tags and their entries
    function TagIds: TAg4Ids;
    function TagInfo(TagId: Int64): TAg4TagInfo;
    function AddTag(TagType: Integer): Int64;
    procedure RemoveTag(TagId: Int64);
    function GetTagField(TagId: Int64; Field: Integer): string;
    procedure SetTagField(TagId: Int64; Field: Integer; const Value: string);
    procedure RemoveTagField(TagId: Int64; Field: Integer);
    function ItemIds(TagId: Int64): TAg4Ids;
    function ChildItemIds(ItemId: Int64): TAg4Ids;
    function ItemInfo(ItemId: Int64): TAg4ItemInfo;
    // Which: AG4_ITEM_KEY, AG4_ITEM_DESCRIPTION, AG4_ITEM_LANGUAGE, ...
    function ItemString(ItemId: Int64; Which: Integer): string;
    function ItemTexts(ItemId: Int64): TAg4Strings;
    function ItemNumber(ItemId: Int64; Index: Integer): Int64;
    function ReadItemValue(ItemId: Int64): TAg4Bytes;
    // Changes or makes the entry with this key ('TPE4'; 'TXXX' with a description) and returns its ID.
    function SetItemText(TagId: Int64; const Key, Value: string; const Description: string = ''; const Language: string = ''): Int64;
    function SetItemBytes(TagId: Int64; const Key: string; const Value: TAg4Bytes; const Description: string = ''): Int64;
    procedure AppendItemText(ItemId: Int64; const Value: string);
    procedure ReplaceItemText(ItemId: Int64; const Value: string);
    procedure RemoveItem(ItemId: Int64);

    // pictures
    function PictureIds: TAg4Ids;
    function PictureInfo(PictureId: Int64): TAg4PictureInfo;
    // Which: AG4_PICTURE_TEXT_MIME, AG4_PICTURE_TEXT_DESCRIPTION, ...
    function PictureString(PictureId: Int64; Which: Integer): string;
    function ReadPicture(PictureId: Int64): TAg4Bytes;
    // Adds a picture to a tag; the bytes are stored as they are. PictureType: AG4_PICTURE_FRONT_COVER, ...
    function AddPicture(TagId: Int64; PictureType: Integer; const Image: TAg4Bytes; const Description: string = ''): Int64;
    procedure RemovePicture(PictureId: Int64);

    // saving: the audio data stay as they are
    function HasChanges: Boolean;
    procedure DiscardChanges;
    function Save(Config: TAudioConfig = nil): TAg4SaveReport;
    // The warnings and infos of the last save, one per line.
    function SaveMessages: string;
  end;

function Ag4LibraryVersion: string;
function Ag4StatusName(Status: Integer): string;
// Identifies a file from its first bytes, without reading its tags.
function Ag4ProbeFile(const Path: string): TAg4Identity;
// Repairs what interrupted saves left in a directory. Returns a line for each file that was kept.
function Ag4RecoverDirectory(const Directory: string): TAg4Strings;

implementation

const
  FIRST_BUFFER = 256;

function ToUtf8(const Text: string): UTF8String;
begin
  if Pos(#0, Text) > 0 then
    raise EArgumentException.Create('a text for AudioGenie4 cannot hold a zero character');
  Result := UTF8Encode(Text);
end;

// An optional text: nil when it is empty.  The text has to be a variable, which lives as long as the pointer is used.
function OrNil(const Text: UTF8String): PAnsiChar;
begin
  if Text = '' then Result := nil else Result := PAnsiChar(Text);
end;

function FromUtf8(const Buffer: TAg4Bytes; Needed: Integer): string;
var
  S: UTF8String;
begin
  if Needed <= 1 then Exit('');
  SetLength(S, Needed - 1);
  Move(Buffer[0], S[1], Needed - 1);
  Result := UTF8ToString(S);
end;

constructor EAudioGenie.Create(AStatus: Integer; const AMessage: string; APosition: Int64);
begin
  inherited Create(AMessage);
  FStatus := AStatus;
  FFilePosition := APosition;
end;

function Ag4StatusName(Status: Integer): string;
begin
  Result := UTF8ToString(UTF8String(ag4_status_name(Status)));
end;

function Ag4LibraryVersion: string;
var
  V: Integer;
begin
  V := ag4_version;
  Result := Format('%d.%d.%d', [V div 10000, V div 100 mod 100, V mod 100]);
end;

// Frees the error object, raises an exception for an error and returns the warnings otherwise.
function Check(Status: Integer; Err: Pointer): TAg4Strings;
var
  Info: TAg4ErrorInfo;
  Buffer: TAg4Bytes;
  Message: string;
  Position: Int64;
  I, Needed: Integer;
begin
  Result := nil;
  Message := '';
  Position := -1;
  if Err <> nil then
  try
    Needed := 0;
    FillChar(Info, SizeOf(Info), 0);
    Info.struct_size := SizeOf(Info);
    if ag4_error_get(Err, @Info) >= 0 then Position := Info.file_position;
    if (ag4_error_message(Err, nil, 0, @Needed) >= 0) and (Needed > 1) then
    begin
      SetLength(Buffer, Needed);
      if ag4_error_message(Err, @Buffer[0], Needed, @Needed) >= 0 then Message := FromUtf8(Buffer, Needed);
    end;
    SetLength(Result, Info.warning_count);
    for I := 0 to Info.warning_count - 1 do
      if (ag4_error_warning(Err, I, nil, 0, @Needed) >= 0) and (Needed > 1) then
      begin
        SetLength(Buffer, Needed);
        if ag4_error_warning(Err, I, @Buffer[0], Needed, @Needed) >= 0 then Result[I] := FromUtf8(Buffer, Needed);
      end;
  finally
    ag4_error_free(Err);
  end;
  if Status < 0 then
  begin
    if Message <> '' then Message := ': ' + Message;
    raise EAudioGenie.Create(Status, Ag4StatusName(Status) + Message, Position);
  end;
end;

// The two calls of every function that returns a text: `Grow` is true when the buffer was too small and the call has to be repeated; `Finish` gives the text.
function Grow(Status: Integer; var Buffer: TAg4Bytes; Needed: Integer; var Err: Pointer): Boolean;
begin
  Result := (Status = AG4_BUFFER_TOO_SMALL) and (Needed > Length(Buffer));
  if Result then
  begin
    ag4_error_free(Err);
    Err := nil;
    SetLength(Buffer, Needed);
  end;
end;

function Finish(Status: Integer; const Buffer: TAg4Bytes; Needed: Integer; Err: Pointer; out Value: string): Boolean;
begin
  Value := '';
  Result := Status <> AG4_NOT_FOUND;
  if Result then
  begin
    Check(Status, Err);
    Value := FromUtf8(Buffer, Needed);
  end
  else
    ag4_error_free(Err);
end;

procedure Start(out Buffer: TAg4Bytes; out Needed: Integer; out Err: Pointer);
begin
  SetLength(Buffer, FIRST_BUFFER);
  Needed := 0;
  Err := nil;
end;

function MakeOptions(Config: TAudioConfig; out Options: TAg4CallOptions): PAg4CallOptions;
begin
  if Config = nil then Exit(nil);
  FillChar(Options, SizeOf(Options), 0);
  Options.struct_size := SizeOf(Options);
  Options.config := Config.Handle;
  Result := @Options;
end;

function Ag4ProbeFile(const Path: string): TAg4Identity;
var
  Err: Pointer;
  Status: Integer;
  Utf8Path: UTF8String;
begin
  Utf8Path := ToUtf8(Path);
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_probe(PAnsiChar(Utf8Path), nil, @Result, @Err);
  Check(Status, Err);
end;

function Ag4RecoverDirectory(const Directory: string): TAg4Strings;
var
  Err: Pointer;
  Status: Integer;
  Utf8Directory: UTF8String;
begin
  Utf8Directory := ToUtf8(Directory);
  Err := nil;
  Status := ag4_recover(PAnsiChar(Utf8Directory), nil, @Err);
  Result := Check(Status, Err);
end;

{ TAudioConfig }

constructor TAudioConfig.Create;
var
  Err: Pointer;
  Status: Integer;
begin
  inherited Create;
  Err := nil;
  Status := ag4_config_create(@FHandle, @Err);
  Check(Status, Err);
end;

destructor TAudioConfig.Destroy;
begin
  if FHandle <> nil then ag4_config_free(FHandle);
  inherited;
end;

function TAudioConfig.Load(const Text: string): TAg4Strings;
var
  Err: Pointer;
  Status: Integer;
  Utf8Text: UTF8String;
begin
  Utf8Text := ToUtf8(Text);
  Err := nil;
  Status := ag4_config_load(FHandle, PAnsiChar(Utf8Text), -1, @Err);
  Result := Check(Status, Err);
end;

function TAudioConfig.Save: string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_config_save(FHandle, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

procedure TAudioConfig.SetInt(Option: Integer; Value: Int64);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_config_set_int(FHandle, Option, Value, @Err);
  Check(Status, Err);
end;

function TAudioConfig.GetInt(Option: Integer): Int64;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Result := 0;
  Status := ag4_config_get_int(FHandle, Option, @Result, @Err);
  Check(Status, Err);
end;

procedure TAudioConfig.SetString(Option: Integer; const Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Value: UTF8String;
begin
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_config_set_string(FHandle, Option, PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

function TAudioConfig.GetString(Option: Integer): string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_config_get_string(FHandle, Option, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

{ TAudioFile }

constructor TAudioFile.Create(const Path: string; Config: TAudioConfig);
var
  Err: Pointer;
  Options: TAg4CallOptions;
  Status: Integer;
  Utf8Path: UTF8String;
begin
  Utf8Path := ToUtf8(Path);
  inherited Create;
  Err := nil;
  Status := ag4_open(PAnsiChar(Utf8Path), MakeOptions(Config, Options), @FHandle, @Err);
  Check(Status, Err);
end;

constructor TAudioFile.CreateFromHandle(AHandle: Pointer);
begin
  inherited Create;
  FHandle := AHandle;
end;

destructor TAudioFile.Destroy;
begin
  if FHandle <> nil then ag4_close(FHandle);
  inherited;
end;

class function TAudioFile.OpenAll(const Paths: array of string; Config: TAudioConfig): TAg4BatchResults;
var
  Texts: array of UTF8String;
  List, Files: array of Pointer;
  Statuses: array of Integer;
  Options: TAg4CallOptions;
  Err: Pointer;
  I, Count, Status: Integer;
begin
  Count := Length(Paths);
  SetLength(Result, Count);
  if Count = 0 then Exit;
  SetLength(Texts, Count);
  SetLength(List, Count);
  SetLength(Files, Count);
  SetLength(Statuses, Count);
  for I := 0 to Count - 1 do
  begin
    Texts[I] := ToUtf8(Paths[I]);
    List[I] := PAnsiChar(Texts[I]);
  end;
  Err := nil;
  Status := ag4_batch_analyze(@List[0], Count, MakeOptions(Config, Options), @Files[0], @Statuses[0], @Err);
  Check(Status, Err);
  for I := 0 to Count - 1 do
  begin
    Result[I].Path := Paths[I];
    Result[I].Status := Statuses[I];
    if Files[I] <> nil then Result[I].File_ := TAudioFile.CreateFromHandle(Files[I]) else Result[I].File_ := nil;
  end;
end;

function TAudioFile.Identity: TAg4Identity;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_get_identity(FHandle, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.AudioProperties: TAg4AudioProperties;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_get_audio_properties(FHandle, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.Diagnostics: string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_diagnostics(FHandle, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

function TAudioFile.AudioDigest(Algorithm: Integer): TAg4Bytes;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  if Algorithm = AG4_DIGEST_SHA256 then SetLength(Result, 32) else SetLength(Result, 16);
  Status := ag4_audio_digest(FHandle, Algorithm, nil, @Result[0], Length(Result), nil, @Err);
  Check(Status, Err);
end;

function TAudioFile.TryGetField(Field: Integer; out Value: string): Boolean;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_field(FHandle, Field, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Result := Finish(S, B, N, E, Value);
end;

function TAudioFile.TryGetField(const Name: string; out Value: string): Boolean;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
  Utf8Name: UTF8String;
begin
  Utf8Name := ToUtf8(Name);
  Start(B, N, E);
  repeat S := ag4_get_named_field(FHandle, PAnsiChar(Utf8Name), @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Result := Finish(S, B, N, E, Value);
end;

function TAudioFile.GetField(Field: Integer): string;
begin
  TryGetField(Field, Result);
end;

function TAudioFile.GetField(const Name: string): string;
begin
  TryGetField(Name, Result);
end;

function TAudioFile.GetFieldValues(Field: Integer): TAg4Strings;
var
  B: TAg4Bytes; N, S, I, Count: Integer; E: Pointer;
begin
  E := nil;
  Count := 0;
  S := ag4_get_field_count(FHandle, Field, @Count, @E);
  Check(S, E);
  SetLength(Result, Count);
  for I := 0 to Count - 1 do
  begin
    Start(B, N, E);
    repeat S := ag4_get_field_value(FHandle, Field, I, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
    Finish(S, B, N, E, Result[I]);
  end;
end;

procedure TAudioFile.SetField(Field: Integer; const Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Value: UTF8String;
begin
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_set_field(FHandle, Field, PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

procedure TAudioFile.SetField(const Name, Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Name, Utf8Value: UTF8String;
begin
  Utf8Name := ToUtf8(Name);
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_set_named_field(FHandle, PAnsiChar(Utf8Name), PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemoveField(Field: Integer);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_remove_field(FHandle, Field, @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemoveField(const Name: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Name: UTF8String;
begin
  Utf8Name := ToUtf8(Name);
  Err := nil;
  Status := ag4_remove_named_field(FHandle, PAnsiChar(Utf8Name), @Err);
  Check(Status, Err);
end;

function TAudioFile.GetEditedField(Field: Integer): string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_edited_field(FHandle, Field, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

procedure TAudioFile.SetTagRules(Config: TAudioConfig);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_set_tag_rules(FHandle, Config.Handle, @Err);
  Check(Status, Err);
end;

function TAudioFile.TagIds: TAg4Ids;
var
  Err: Pointer;
  Status, Count: Integer;
begin
  Err := nil;
  Count := 0;
  Status := ag4_list_tags(FHandle, nil, 0, @Count, @Err);
  Check(Status, Err);
  SetLength(Result, Count);
  if Count = 0 then Exit;
  Status := ag4_list_tags(FHandle, @Result[0], Count, @Count, @Err);
  Check(Status, Err);
end;

function TAudioFile.TagInfo(TagId: Int64): TAg4TagInfo;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_get_tag_info(FHandle, TagId, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.AddTag(TagType: Integer): Int64;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Result := 0;
  Status := ag4_add_tag(FHandle, TagType, @Result, @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemoveTag(TagId: Int64);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_remove_tag(FHandle, TagId, @Err);
  Check(Status, Err);
end;

function TAudioFile.GetTagField(TagId: Int64; Field: Integer): string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_tag_field(FHandle, TagId, Field, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

procedure TAudioFile.SetTagField(TagId: Int64; Field: Integer; const Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Value: UTF8String;
begin
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_set_tag_field(FHandle, TagId, Field, PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemoveTagField(TagId: Int64; Field: Integer);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_remove_tag_field(FHandle, TagId, Field, @Err);
  Check(Status, Err);
end;

function TAudioFile.ItemIds(TagId: Int64): TAg4Ids;
var
  Err: Pointer;
  Status, Count: Integer;
begin
  Err := nil;
  Count := 0;
  Status := ag4_list_items(FHandle, TagId, nil, 0, @Count, @Err);
  Check(Status, Err);
  SetLength(Result, Count);
  if Count = 0 then Exit;
  Status := ag4_list_items(FHandle, TagId, @Result[0], Count, @Count, @Err);
  Check(Status, Err);
end;

function TAudioFile.ChildItemIds(ItemId: Int64): TAg4Ids;
var
  Err: Pointer;
  Status, Count: Integer;
begin
  Err := nil;
  Count := 0;
  Status := ag4_list_child_items(FHandle, ItemId, nil, 0, @Count, @Err);
  Check(Status, Err);
  SetLength(Result, Count);
  if Count = 0 then Exit;
  Status := ag4_list_child_items(FHandle, ItemId, @Result[0], Count, @Count, @Err);
  Check(Status, Err);
end;

function TAudioFile.ItemInfo(ItemId: Int64): TAg4ItemInfo;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_get_item_info(FHandle, ItemId, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.ItemString(ItemId: Int64; Which: Integer): string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_item_string(FHandle, ItemId, Which, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

function TAudioFile.ItemTexts(ItemId: Int64): TAg4Strings;
var
  B: TAg4Bytes; N, S, I: Integer; E: Pointer;
begin
  SetLength(Result, ItemInfo(ItemId).text_count);
  for I := 0 to High(Result) do
  begin
    Start(B, N, E);
    repeat S := ag4_get_item_text(FHandle, ItemId, I, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
    Finish(S, B, N, E, Result[I]);
  end;
end;

function TAudioFile.ItemNumber(ItemId: Int64; Index: Integer): Int64;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Result := 0;
  Status := ag4_get_item_number(FHandle, ItemId, Index, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.ReadItemValue(ItemId: Int64): TAg4Bytes;
var
  Err: Pointer;
  Status, Needed: Integer;
begin
  Err := nil;
  Needed := 0;
  Status := ag4_read_item_value(FHandle, ItemId, nil, nil, 0, @Needed, nil, @Err);
  Check(Status, Err);
  SetLength(Result, Needed);
  if Needed = 0 then Exit;
  Status := ag4_read_item_value(FHandle, ItemId, nil, @Result[0], Needed, @Needed, nil, @Err);
  Check(Status, Err);
end;

function TAudioFile.SetItemText(TagId: Int64; const Key, Value: string; const Description: string; const Language: string): Int64;
var
  Err: Pointer;
  Status: Integer;
  Utf8Key, Utf8Description, Utf8Language, Utf8Value: UTF8String;
begin
  Utf8Key := ToUtf8(Key);
  Utf8Description := ToUtf8(Description);
  Utf8Language := ToUtf8(Language);
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Result := 0;
  Status := ag4_set_item_text(FHandle, TagId, PAnsiChar(Utf8Key), OrNil(Utf8Description), OrNil(Utf8Language), PAnsiChar(Utf8Value), @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.SetItemBytes(TagId: Int64; const Key: string; const Value: TAg4Bytes; const Description: string): Int64;
var
  Err: Pointer;
  Status: Integer;
  Utf8Key, Utf8Description: UTF8String;
begin
  Utf8Key := ToUtf8(Key);
  Utf8Description := ToUtf8(Description);
  Err := nil;
  Result := 0;
  Status := ag4_set_item_bytes(FHandle, TagId, PAnsiChar(Utf8Key), OrNil(Utf8Description), Pointer(Value), Length(Value), @Result, @Err);
  Check(Status, Err);
end;

procedure TAudioFile.AppendItemText(ItemId: Int64; const Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Value: UTF8String;
begin
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_append_item_text(FHandle, ItemId, PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

procedure TAudioFile.ReplaceItemText(ItemId: Int64; const Value: string);
var
  Err: Pointer;
  Status: Integer;
  Utf8Value: UTF8String;
begin
  Utf8Value := ToUtf8(Value);
  Err := nil;
  Status := ag4_replace_item_text(FHandle, ItemId, PAnsiChar(Utf8Value), @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemoveItem(ItemId: Int64);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_remove_item(FHandle, ItemId, @Err);
  Check(Status, Err);
end;

function TAudioFile.PictureIds: TAg4Ids;
var
  Err: Pointer;
  Status, Count: Integer;
begin
  Err := nil;
  Count := 0;
  Status := ag4_list_pictures(FHandle, nil, 0, @Count, @Err);
  Check(Status, Err);
  SetLength(Result, Count);
  if Count = 0 then Exit;
  Status := ag4_list_pictures(FHandle, @Result[0], Count, @Count, @Err);
  Check(Status, Err);
end;

function TAudioFile.PictureInfo(PictureId: Int64): TAg4PictureInfo;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_get_picture_info(FHandle, PictureId, @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.PictureString(PictureId: Int64; Which: Integer): string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_picture_string(FHandle, PictureId, Which, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

function TAudioFile.ReadPicture(PictureId: Int64): TAg4Bytes;
var
  Err: Pointer;
  Status, Needed: Integer;
begin
  Err := nil;
  Needed := 0;
  Status := ag4_read_picture(FHandle, PictureId, nil, nil, 0, @Needed, @Err);
  Check(Status, Err);
  SetLength(Result, Needed);
  if Needed = 0 then Exit;
  Status := ag4_read_picture(FHandle, PictureId, nil, @Result[0], Needed, @Needed, @Err);
  Check(Status, Err);
end;

function TAudioFile.AddPicture(TagId: Int64; PictureType: Integer; const Image: TAg4Bytes; const Description: string): Int64;
var
  Err: Pointer;
  Status: Integer;
  Utf8Description: UTF8String;
begin
  Utf8Description := ToUtf8(Description);
  Err := nil;
  Result := 0;
  Status := ag4_add_picture(FHandle, TagId, PictureType, OrNil(Utf8Description), Pointer(Image), Length(Image), @Result, @Err);
  Check(Status, Err);
end;

procedure TAudioFile.RemovePicture(PictureId: Int64);
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_remove_picture(FHandle, PictureId, @Err);
  Check(Status, Err);
end;

procedure TAudioFile.DiscardChanges;
var
  Err: Pointer;
  Status: Integer;
begin
  Err := nil;
  Status := ag4_discard_changes(FHandle, @Err);
  Check(Status, Err);
end;

function TAudioFile.HasChanges: Boolean;
var
  Changed: Integer;
begin
  Changed := 0;
  Check(ag4_has_changes(FHandle, @Changed), nil);
  Result := Changed <> 0;
end;

function TAudioFile.Save(Config: TAudioConfig): TAg4SaveReport;
var
  Err: Pointer;
  Options: TAg4CallOptions;
  Status: Integer;
begin
  Err := nil;
  FillChar(Result, SizeOf(Result), 0);
  Result.struct_size := SizeOf(Result);
  Status := ag4_save_changes(FHandle, MakeOptions(Config, Options), @Result, @Err);
  Check(Status, Err);
end;

function TAudioFile.SaveMessages: string;
var
  B: TAg4Bytes; N, S: Integer; E: Pointer;
begin
  Start(B, N, E);
  repeat S := ag4_get_save_messages(FHandle, @B[0], Length(B), @N, @E) until not Grow(S, B, N, E);
  Finish(S, B, N, E, Result);
end;

end.
