// SPDX-License-Identifier: LGPL-2.1-or-later
// AudioGenie4 for C#: one source file, C# 5 or newer, .NET Framework 4.5 or newer and every .NET.  Add it to a project and put ag4.dll (libag4.so, libag4.dylib)
// of the same architecture next to the program.  AudioFile is the class to start with; Native has every function of ag4.h, where all of them are described.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace AudioGenie4
{
    // AG4-GENERATED-BEGIN (bindings/generate.py)
    /// <summary>The constants of ag4.h without the prefix AG4_.</summary>
    public static class Ag4
    {
        public const int OK = 0;
        public const int OK_WITH_WARNINGS = 1;
        public const int NOT_FOUND = -100;
        public const int ACCESS_DENIED = -101;
        public const int SHARING_VIOLATION = -102;
        public const int LOCKED = -103;
        public const int FILE_CHANGED = -104;
        public const int NOT_REGULAR_FILE = -105;
        public const int UNSUPPORTED_FORMAT = -106;
        public const int INVALID_STRUCTURE = -107;
        public const int TRUNCATED = -108;
        public const int UNSUPPORTED = -109;
        public const int ENCRYPTED = -110;
        public const int LIMIT_EXCEEDED = -111;
        public const int WORK_BUDGET_EXCEEDED = -112;
        public const int LINK_REFUSED = -113;
        public const int IO_ERROR = -114;
        public const int DISK_FULL = -200;
        public const int QUOTA_EXCEEDED = -201;
        public const int WRITE_FAILED = -202;
        public const int DIRECTORY_NOT_WRITABLE = -203;
        public const int READ_ONLY_FILE = -204;
        public const int HARD_LINKED = -205;
        public const int REPLACE_FAILED = -206;
        public const int REPLACE_INCOMPLETE = -207;
        public const int NEEDS_REBUILD = -208;
        public const int VERIFICATION_FAILED = -209;
        public const int VALUE_TOO_LARGE = -210;
        public const int VALUE_NOT_REPRESENTABLE = -211;
        public const int INVALID_ARGUMENT = -300;
        public const int BUFFER_TOO_SMALL = -301;
        public const int WRONG_STATE = -302;
        public const int BUSY = -303;
        public const int CANCELLED = -304;
        public const int TIMEOUT = -305;
        public const int OUT_OF_MEMORY = -306;
        public const int NOT_AVAILABLE = -307;
        public const int ALREADY_EXISTS = -308;
        public const int INTERNAL = -900;
        public const int CAP_OFD_LOCKS = 1;
        public const int CAP_BLOCK_CLONING = 2;
        public const int CAP_FORMAT_MPEG_AUDIO = 1;
        public const int CAP_FORMAT_WAV = 2;
        public const int CAP_FORMAT_RF64 = 4;
        public const int CAP_FORMAT_RIFX = 8;
        public const int CAP_FORMAT_AIFF = 16;
        public const int CAP_FORMAT_BW64 = 32;
        public const int CAP_FORMAT_FLAC = 64;
        public const int CAP_FORMAT_MP4 = 128;
        public const int CAP_FORMAT_ASF = 256;
        public const int CAP_FORMAT_MONKEYS_AUDIO = 512;
        public const int CAP_FORMAT_WAVPACK = 1024;
        public const int CAP_FORMAT_OGG = 2048;
        public const int CAP_FORMAT_AAC = 4096;
        public const int CAP_FORMAT_TTA = 8192;
        public const int CAP_FORMAT_MUSEPACK = 16384;
        public const int OPT_MAX_TAG_SIZE = 100;
        public const int OPT_MAX_PICTURE_SIZE = 101;
        public const int OPT_MAX_PICTURES_PER_FILE = 102;
        public const int OPT_MAX_TAGS_PER_FILE = 103;
        public const int OPT_MAX_ITEMS_PER_TAG = 104;
        public const int OPT_MAX_DECOMPRESSED_PER_TAG = 105;
        public const int OPT_MAX_NESTING_DEPTH = 106;
        public const int OPT_MAX_CHAPTER_NODES = 107;
        public const int OPT_MAX_MEMORY_PER_HANDLE = 108;
        public const int OPT_MAX_SCAN_WITHOUT_STRUCTURE = 109;
        public const int OPT_MAX_SCAN_BYTES_PER_ANALYSIS = 110;
        public const int OPT_MAX_MP4_SAMPLE_RANGES = 111;
        public const int OPT_MAX_OGG_PAGES = 112;
        public const int OPT_CANCEL_AFTER_MS = 113;
        public const int OPT_LINKS = 200;
        public const int OPT_MAX_LINKED_FILE_SIZE = 201;
        public const int OPT_LINK_BASE_DIRECTORY = 202;
        public const int OPT_TEXT_FALLBACK = 300;
        public const int OPT_EXACT_FRAME_SCAN = 301;
        public const int OPT_WRITE = 400;
        public const int OPT_SECONDARY_TAGS = 401;
        public const int OPT_ID3V2_VERSION = 402;
        public const int OPT_ID3V2_ENCODING = 403;
        public const int OPT_PADDING_ID3V2 = 404;
        public const int OPT_PADDING_MP4 = 405;
        public const int OPT_PADDING_FLAC = 406;
        public const int OPT_PADDING_ASF = 407;
        public const int OPT_PADDING_OPUS_TAGS = 408;
        public const int OPT_MAX_PADDING = 409;
        public const int OPT_VERIFY = 410;
        public const int OPT_SYNC_TO_DISK = 411;
        public const int OPT_KEEP_MODIFICATION_TIME = 412;
        public const int OPT_ALLOW_BREAKING_HARD_LINKS = 413;
        public const int OPT_LOCK_TIMEOUT_MS = 414;
        public const int OPT_ALIGN_FOR_BLOCK_CLONING = 415;
        public const int OPT_PADDING_RIFF = 416;
        public const int OPT_READ_BLOCK_SIZE = 500;
        public const int OPT_COPY_BLOCK_SIZE = 501;
        public const int OPT_USE_BLOCK_CLONING = 502;
        public const int OPT_BATCH_THREADS = 503;
        public const int OPT_DIGEST_ALGORITHM = 600;
        public const int OPT_LOG_LEVEL = 601;
        public const int OPT_TAGS_MP3_READ = 700;
        public const int OPT_TAGS_MP3_WRITE = 701;
        public const int OPT_TAGS_MP3_REMOVE = 702;
        public const int OPT_TAGS_AAC_READ = 710;
        public const int OPT_TAGS_AAC_WRITE = 711;
        public const int OPT_TAGS_AAC_REMOVE = 712;
        public const int OPT_TAGS_APE_READ = 720;
        public const int OPT_TAGS_APE_WRITE = 721;
        public const int OPT_TAGS_APE_REMOVE = 722;
        public const int OPT_TAGS_WAVPACK_READ = 730;
        public const int OPT_TAGS_WAVPACK_WRITE = 731;
        public const int OPT_TAGS_WAVPACK_REMOVE = 732;
        public const int OPT_TAGS_FLAC_READ = 740;
        public const int OPT_TAGS_FLAC_WRITE = 741;
        public const int OPT_TAGS_FLAC_REMOVE = 742;
        public const int OPT_TAGS_OGG_READ = 750;
        public const int OPT_TAGS_OGG_WRITE = 751;
        public const int OPT_TAGS_OGG_REMOVE = 752;
        public const int OPT_TAGS_WAV_READ = 760;
        public const int OPT_TAGS_WAV_WRITE = 761;
        public const int OPT_TAGS_WAV_REMOVE = 762;
        public const int OPT_TAGS_AIFF_READ = 770;
        public const int OPT_TAGS_AIFF_WRITE = 771;
        public const int OPT_TAGS_AIFF_REMOVE = 772;
        public const int OPT_TAGS_MP4_READ = 780;
        public const int OPT_TAGS_MP4_WRITE = 781;
        public const int OPT_TAGS_MP4_REMOVE = 782;
        public const int OPT_TAGS_ASF_READ = 790;
        public const int OPT_TAGS_ASF_WRITE = 791;
        public const int OPT_TAGS_ASF_REMOVE = 792;
        public const int OPT_TAGS_TTA_READ = 800;
        public const int OPT_TAGS_TTA_WRITE = 801;
        public const int OPT_TAGS_TTA_REMOVE = 802;
        public const int OPT_TAGS_MUSEPACK_READ = 810;
        public const int OPT_TAGS_MUSEPACK_WRITE = 811;
        public const int OPT_TAGS_MUSEPACK_REMOVE = 812;
        public const int LINKS_OFF = 1;
        public const int LINKS_LOCAL_FILES = 2;
        public const int LINKS_ANY = 3;
        public const int TEXT_FALLBACK_WINDOWS1252 = 1;
        public const int TEXT_FALLBACK_LATIN1 = 2;
        public const int TEXT_FALLBACK_UTF8_STRICT = 3;
        public const int WRITE_AUTO = 1;
        public const int WRITE_ALWAYS_REBUILD = 2;
        public const int WRITE_IN_PLACE_ONLY = 3;
        public const int SECONDARY_SYNC_EXISTING = 1;
        public const int SECONDARY_LEAVE = 2;
        public const int SECONDARY_REMOVE = 3;
        public const int ID3V2_LATIN1 = 1;
        public const int ID3V2_UTF16 = 2;
        public const int ID3V2_UTF16BE = 3;
        public const int ID3V2_UTF8 = 4;
        public const int VERIFY_FULL = 1;
        public const int VERIFY_STRUCTURE = 2;
        public const int DIGEST_FROM_CONFIG = 0;
        public const int DIGEST_MD5 = 1;
        public const int DIGEST_SHA256 = 2;
        public const int DIGEST_XXHASH3_128 = 3;
        public const int LOG_OFF = 0;
        public const int LOG_ERROR = 1;
        public const int LOG_WARNING = 2;
        public const int LOG_INFO = 3;
        public const int LOG_DEBUG = 4;
        public const int CONTAINER_UNKNOWN = 0;
        public const int CONTAINER_MPEG_AUDIO = 1;
        public const int CONTAINER_MP4 = 2;
        public const int CONTAINER_FLAC = 3;
        public const int CONTAINER_OGG = 4;
        public const int CONTAINER_WAV = 5;
        public const int CONTAINER_RF64 = 6;
        public const int CONTAINER_RIFX = 7;
        public const int CONTAINER_ASF = 8;
        public const int CONTAINER_MONKEYS_AUDIO = 9;
        public const int CONTAINER_WAVPACK = 10;
        public const int CONTAINER_TTA = 11;
        public const int CONTAINER_MUSEPACK = 12;
        public const int CONTAINER_AAC_ADTS = 13;
        public const int CONTAINER_AAC_ADIF = 14;
        public const int CONTAINER_AIFF = 15;
        public const int CONTAINER_BW64 = 16;
        public const int CODEC_UNKNOWN = 0;
        public const int CODEC_OTHER = 1;
        public const int CODEC_MP1 = 2;
        public const int CODEC_MP2 = 3;
        public const int CODEC_MP3 = 4;
        public const int CODEC_AAC = 5;
        public const int CODEC_ALAC = 6;
        public const int CODEC_FLAC = 7;
        public const int CODEC_VORBIS = 8;
        public const int CODEC_OPUS = 9;
        public const int CODEC_PCM = 10;
        public const int CODEC_PCM_FLOAT = 11;
        public const int CODEC_ALAW = 12;
        public const int CODEC_MULAW = 13;
        public const int CODEC_ADPCM = 14;
        public const int CODEC_AC3 = 15;
        public const int CODEC_WMA = 16;
        public const int CODEC_WMA_PRO = 17;
        public const int CODEC_WMA_LOSSLESS = 18;
        public const int CODEC_APE = 19;
        public const int CODEC_WAVPACK = 20;
        public const int CODEC_TTA = 21;
        public const int CODEC_MUSEPACK = 22;
        public const int CODEC_EAC3 = 23;
        public const int CODEC_SPEEX = 24;
        public const int CHANNEL_MODE_UNKNOWN = 0;
        public const int CHANNEL_MODE_MONO = 1;
        public const int CHANNEL_MODE_STEREO = 2;
        public const int CHANNEL_MODE_JOINT_STEREO = 3;
        public const int CHANNEL_MODE_DUAL_CHANNEL = 4;
        public const int CHANNEL_MODE_MULTICHANNEL = 5;
        public const int TAG_NONE = 0;
        public const int TAG_ID3V1 = 1;
        public const int TAG_ID3V2_2 = 2;
        public const int TAG_ID3V2_3 = 3;
        public const int TAG_ID3V2_4 = 4;
        public const int TAG_APE1 = 5;
        public const int TAG_APE2 = 6;
        public const int TAG_LYRICS3V1 = 7;
        public const int TAG_LYRICS3V2 = 8;
        public const int TAG_VORBIS_COMMENT = 9;
        public const int TAG_MP4_ILST = 10;
        public const int TAG_ASF_CONTENT = 11;
        public const int TAG_ASF_EXTENDED = 12;
        public const int TAG_ASF_METADATA_LIBRARY = 13;
        public const int TAG_RIFF_INFO = 14;
        public const int TAG_RIFF_BEXT = 15;
        public const int TAG_RIFF_CART = 16;
        public const int TAG_RIFF_DISP = 17;
        public const int TAG_ID3V2_IN_CONTAINER = 18;
        public const int TAG_AIFF_TEXT = 19;
        public const int TAG_FLAC_PICTURES = 20;
        public const int TAG_MP4_MDTA = 21;
        public const int TAG_MP4_UDTA = 22;
        public const int TAG_3GPP_ASSET = 23;
        public const int TAG_MP4_CHAPTERS = 24;
        public const int TAG_ASF_METADATA = 25;
        public const int TAG_MUSEPACK_CHAPTERS = 26;
        public const int TAG_MUSEPACK_GAIN = 27;
        public const int TAG_POSITION_UNKNOWN = 0;
        public const int TAG_POSITION_START = 1;
        public const int TAG_POSITION_END = 2;
        public const int TAG_POSITION_INSIDE = 3;
        public const int FIELD_NONE = 0;
        public const int FIELD_TITLE = 1;
        public const int FIELD_ARTIST = 2;
        public const int FIELD_ALBUM = 3;
        public const int FIELD_ALBUM_ARTIST = 4;
        public const int FIELD_COMPOSER = 5;
        public const int FIELD_GENRE = 6;
        public const int FIELD_YEAR = 7;
        public const int FIELD_DATE = 8;
        public const int FIELD_TRACK = 9;
        public const int FIELD_TRACK_TOTAL = 10;
        public const int FIELD_DISC = 11;
        public const int FIELD_DISC_TOTAL = 12;
        public const int FIELD_COMMENT = 13;
        public const int FIELD_LYRICS = 14;
        public const int FIELD_COPYRIGHT = 15;
        public const int FIELD_ENCODER = 16;
        public const int FIELD_BPM = 17;
        public const int FIELD_ISRC = 18;
        public const int FIELD_COMPILATION = 19;
        public const int FIELD_RATING = 20;
        public const int FIELD_REPLAYGAIN_TRACK = 21;
        public const int FIELD_REPLAYGAIN_ALBUM = 22;
        public const int PICTURE_OTHER = 0;
        public const int PICTURE_FILE_ICON_32 = 1;
        public const int PICTURE_OTHER_FILE_ICON = 2;
        public const int PICTURE_FRONT_COVER = 3;
        public const int PICTURE_BACK_COVER = 4;
        public const int PICTURE_LEAFLET = 5;
        public const int PICTURE_MEDIA = 6;
        public const int PICTURE_LEAD_ARTIST = 7;
        public const int PICTURE_ARTIST = 8;
        public const int PICTURE_CONDUCTOR = 9;
        public const int PICTURE_BAND = 10;
        public const int PICTURE_COMPOSER = 11;
        public const int PICTURE_LYRICIST = 12;
        public const int PICTURE_RECORDING_LOCATION = 13;
        public const int PICTURE_DURING_RECORDING = 14;
        public const int PICTURE_DURING_PERFORMANCE = 15;
        public const int PICTURE_SCREEN_CAPTURE = 16;
        public const int PICTURE_BRIGHT_FISH = 17;
        public const int PICTURE_ILLUSTRATION = 18;
        public const int PICTURE_BAND_LOGO = 19;
        public const int PICTURE_PUBLISHER_LOGO = 20;
        public const int IMAGE_UNKNOWN = 0;
        public const int IMAGE_JPEG = 1;
        public const int IMAGE_PNG = 2;
        public const int IMAGE_GIF = 3;
        public const int IMAGE_BMP = 4;
        public const int IMAGE_TIFF = 5;
        public const int IMAGE_WEBP = 6;
        public const int IMAGE_AVIF = 7;
        public const int IMAGE_HEIF = 8;
        public const int IMAGE_LINK = 9;
        public const int STATE_ANALYZED = 1;
        public const int STATE_MODIFIED = 2;
        public const int STATE_SAVING = 3;
        public const int STATE_INVALID = 4;
        public const int ITEM_TEXT = 1;
        public const int ITEM_URL = 2;
        public const int ITEM_COMMENT = 3;
        public const int ITEM_LYRICS = 4;
        public const int ITEM_PICTURE = 5;
        public const int ITEM_NUMBER = 6;
        public const int ITEM_BINARY = 7;
        public const int ITEM_CHAPTER = 8;
        public const int ITEM_OPAQUE = 9;
        public const int ENCODING_LATIN1 = 1;
        public const int ENCODING_WINDOWS1252 = 2;
        public const int ENCODING_UTF16 = 3;
        public const int ENCODING_UTF16BE = 4;
        public const int ENCODING_UTF8 = 5;
        public const int ENCODING_FALLBACK = 6;
        public const int TRANSFORM_UNSYNC = 1;
        public const int TRANSFORM_ZLIB = 2;
        public const int TRANSFORM_BASE64 = 4;
        public const int TRANSFORM_OGG_PAGES = 8;
        public const int VALUE_BYTES = 1;
        public const int VALUE_RAW = 2;
        public const int ITEM_KEY = 1;
        public const int ITEM_DESCRIPTION = 2;
        public const int ITEM_LANGUAGE = 3;
        public const int ITEM_MIME = 4;
        public const int PICTURE_TEXT_MIME = 1;
        public const int PICTURE_TEXT_DESCRIPTION = 2;
        public const int PICTURE_TEXT_LINK = 3;
        public const int SAVE_NONE = 0;
        public const int SAVE_IN_PLACE = 1;
        public const int SAVE_REBUILD = 2;
        public const int DIGEST_SCHEME = 1;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct ErrorInfo
    {
        public int StructSize;
        public int Status;
        public long FilePosition;
        public int WarningCount;
        public int Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct CapabilitiesInfo
    {
        public int StructSize;
        public int Flags;
        public int Formats;
        public int Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Identity
    {
        public int StructSize;
        public int Container;
        public int Codec;
        public int Confidence;
        public int RawCodecId;
        public int Version;
        public int Layer;
        public int Profile;
    }

    [StructLayout(LayoutKind.Sequential)]
    public class CallOptions
    {
        public int StructSize;
        public int Reserved;
        public IntPtr Config;
        public IntPtr Io;
        public IntPtr Progress;
        public IntPtr User;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct AudioProperties
    {
        public int StructSize;
        public int SampleRate;
        public int Channels;
        public int ChannelMode;
        public int SpeakerMask;
        public int BitsPerSample;
        public int BitrateNominal;
        public int BitrateAverage;
        public int Vbr;
        public int SamplesExact;
        public int EncoderDelay;
        public int EncoderPadding;
        public long Samples;
        public long DurationMs;
        public long AudioStart;
        public long AudioEnd;
        public int RateMultiplier;
        public int Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct TagInfo
    {
        public int StructSize;
        public int Type;
        public int Position;
        public int VersionMajor;
        public int VersionMinor;
        public int Damaged;
        public int ItemCount;
        public int PictureCount;
        public long Offset;
        public long Length;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct ItemInfo
    {
        public int StructSize;
        public int Kind;
        public int Encoding;
        public int Transform;
        public int TextCount;
        public int NumberCount;
        public int ChildCount;
        public int ValueType;
        public long TagId;
        public long ParentId;
        public long RawOffset;
        public long RawLength;
        public long ValueSize;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct PictureInfo
    {
        public int StructSize;
        public int Type;
        public int ImageFormat;
        public int Width;
        public int Height;
        public int Depth;
        public int Linked;
        public int Reserved;
        public long TagId;
        public long ItemId;
        public long Size;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct SaveReport
    {
        public int StructSize;
        public int Strategy;
        public long BytesWritten;
        public int WarningCount;
        public int InfoCount;
    }

    /// <summary>The functions of ag4.h.  Text is UTF-8 with a terminating zero.</summary>
    public static class Native
    {
        private const string Dll = "ag4";

        [DllImport(Dll, ExactSpelling = true)]
        public static extern IntPtr ag4_status_name(int status);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_error_get(IntPtr e, ref ErrorInfo result);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_error_message(IntPtr e, [In, Out] byte[] buf, int bufSize, out int needed);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_error_structure_path(IntPtr e, [In, Out] byte[] buf, int bufSize, out int needed);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_error_warning(IntPtr e, int index, [In, Out] byte[] buf, int bufSize, out int needed);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern void ag4_error_free(IntPtr e);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_version();
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_abi_version();
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_capabilities(ref CapabilitiesInfo result);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_create(out IntPtr result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_set_int(ConfigHandle config, int option, long value, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_set_string(ConfigHandle config, int option, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_get_int(ConfigHandle config, int option, out long value, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_get_string(ConfigHandle config, int option, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_set_log_callback(ConfigHandle config, IntPtr fn, IntPtr user, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_load(ConfigHandle config, byte[] textUtf8, int length, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_save(ConfigHandle config, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_config_free(ConfigHandle config);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_close(FileHandle file);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_state(FileHandle file, out int state);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_config(FileHandle file, out IntPtr copy, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_tag_rules(FileHandle file, ConfigHandle config, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_recover(byte[] directoryUtf8, CallOptions options, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_probe(byte[] pathUtf8, CallOptions options, ref Identity result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_open(byte[] pathUtf8, CallOptions options, out IntPtr result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_open_w([MarshalAs(UnmanagedType.LPWStr)] string pathUtf16, CallOptions options, out IntPtr result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_identity(FileHandle file, ref Identity result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_audio_properties(FileHandle file, ref AudioProperties result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_diagnostics(FileHandle file, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_audio_ranges(FileHandle file, CallOptions options, [In, Out] long[] pairs, int maxPairs, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_field(FileHandle file, int field, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_field_count(FileHandle file, int field, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_field_value(FileHandle file, int field, int index, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_field_tag(FileHandle file, int field, out long tagId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_named_field(FileHandle file, byte[] nameUtf8, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_named_field_count(FileHandle file, byte[] nameUtf8, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_named_field_value(FileHandle file, byte[] nameUtf8, int index, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_edited_field(FileHandle file, int field, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_edited_named_field(FileHandle file, byte[] nameUtf8, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_tag_field(FileHandle file, long tagId, int field, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_tag_field_count(FileHandle file, long tagId, int field, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_tag_field_value(FileHandle file, long tagId, int field, int index, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_list_tags(FileHandle file, [In, Out] long[] tagIds, int max, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_tag_info(FileHandle file, long tagId, ref TagInfo result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_tag(FileHandle file, long tagId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_add_tag(FileHandle file, int tagType, out long tagId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_tag_field(FileHandle file, long tagId, int field, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_tag_field(FileHandle file, long tagId, int field, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_item_text(FileHandle file, long tagId, byte[] keyUtf8, byte[] descriptionUtf8, byte[] language, byte[] valueUtf8, out long itemId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_item_bytes(FileHandle file, long tagId, byte[] keyUtf8, byte[] descriptionUtf8, byte[] value, int size, out long itemId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_append_item_text(FileHandle file, long itemId, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_replace_item_text(FileHandle file, long itemId, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_item(FileHandle file, long itemId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_list_items(FileHandle file, long tagId, [In, Out] long[] itemIds, int max, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_list_child_items(FileHandle file, long itemId, [In, Out] long[] itemIds, int max, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_item_info(FileHandle file, long itemId, ref ItemInfo result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_item_string(FileHandle file, long itemId, int which, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_item_text(FileHandle file, long itemId, int index, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_item_number(FileHandle file, long itemId, int index, out long value, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_read_item_value(FileHandle file, long itemId, CallOptions options, [In, Out] byte[] buf, int bufSize, out int needed, out int valueType, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_list_pictures(FileHandle file, [In, Out] long[] pictureIds, int max, out int count, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_picture_info(FileHandle file, long pictureId, ref PictureInfo result, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_picture_string(FileHandle file, long pictureId, int which, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_read_picture(FileHandle file, long pictureId, CallOptions options, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_add_picture(FileHandle file, long tagId, int pictureType, byte[] descriptionUtf8, byte[] data, int size, out long pictureId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_add_picture_as(FileHandle file, long tagId, int pictureType, byte[] mimeType, byte[] descriptionUtf8, int width, int height, int depth, int colors, byte[] data, int size, out long pictureId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_picture(FileHandle file, long pictureId, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_field(FileHandle file, int field, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_field(FileHandle file, int field, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_set_named_field(FileHandle file, byte[] nameUtf8, byte[] valueUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_remove_named_field(FileHandle file, byte[] nameUtf8, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_has_changes(FileHandle file, out int changed);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_discard_changes(FileHandle file, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_save_changes(FileHandle file, CallOptions options, ref SaveReport report, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_get_save_messages(FileHandle file, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_audio_digest(FileHandle file, int algorithm, CallOptions options, [In, Out] byte[] result, int outSize, out int scheme, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_batch_analyze([In, Out] IntPtr[] pathsUtf8, int count, CallOptions options, [In, Out] IntPtr[] files, [In, Out] int[] statuses, out IntPtr err);
        [DllImport(Dll, ExactSpelling = true)]
        public static extern int ag4_decode_text(byte[] bytes, int size, int encoding, [In, Out] byte[] buf, int bufSize, out int needed, out IntPtr err);
    }
    // AG4-GENERATED-END

    internal static class Release
    {
        [DllImport("ag4", ExactSpelling = true)] internal static extern int ag4_close(IntPtr file);
        [DllImport("ag4", ExactSpelling = true)] internal static extern int ag4_config_free(IntPtr config);
    }

    public sealed class FileHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        public FileHandle(IntPtr handle) : base(true) { SetHandle(handle); }
        protected override bool ReleaseHandle() { return Release.ag4_close(handle) >= 0; }
    }

    public sealed class ConfigHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        public ConfigHandle(IntPtr handle) : base(true) { SetHandle(handle); }
        protected override bool ReleaseHandle() { return Release.ag4_config_free(handle) >= 0; }
    }

    /// <summary>A call failed.  Status is one of the codes of Ag4 (Ag4.NOT_FOUND, ...).</summary>
    public class AudioGenieException : Exception
    {
        public int Status { get; private set; }
        /// <summary>The place in the file, -1 if there is none.</summary>
        public long FilePosition { get; private set; }
        public AudioGenieException(int status, string message, long position) : base(message) { Status = status; FilePosition = position; }
    }

    /// <summary>A tag of a file.  The ID is valid until the next save.</summary>
    public sealed class Tag
    {
        public long Id;
        public TagInfo Info;
    }

    /// <summary>An entry of a tag, as the format names it.</summary>
    public sealed class Item
    {
        public long Id;
        public ItemInfo Info;
        public string Key, Description, Language;
        public string[] Texts;
    }

    public sealed class Picture
    {
        public long Id;
        public PictureInfo Info;
        public string MimeType, Description;
    }

    public sealed class BatchResult
    {
        public string Path;
        /// <summary>null when Status is an error.</summary>
        public AudioFile File;
        public int Status;
    }

    /// <summary>Settings and rules for the general fields.  Can be used for many files.</summary>
    public sealed class AudioConfig : IDisposable
    {
        internal readonly ConfigHandle Handle;

        public AudioConfig()
        {
            IntPtr config, err;
            Helper.Check(Native.ag4_config_create(out config, out err), err);
            Handle = new ConfigHandle(config);
        }

        /// <summary>Applies lines "key = value".  Returns the warnings, for example about unknown keys.</summary>
        public string[] Load(string text)
        {
            IntPtr err;
            byte[] utf8 = Helper.Utf8(text);
            return Helper.Check(Native.ag4_config_load(Handle, utf8, -1, out err), err);
        }

        public string Save()
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_config_save(Handle, b, n, out needed, out err));
        }

        public void SetInt(int option, long value) { IntPtr err; Helper.Check(Native.ag4_config_set_int(Handle, option, value, out err), err); }
        public long GetInt(int option) { IntPtr err; long value; Helper.Check(Native.ag4_config_get_int(Handle, option, out value, out err), err); return value; }
        public void SetString(int option, string value) { IntPtr err; Helper.Check(Native.ag4_config_set_string(Handle, option, Helper.Utf8(value), out err), err); }
        public string GetString(int option)
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_config_get_string(Handle, option, b, n, out needed, out err));
        }

        public void Dispose() { Handle.Dispose(); }
    }

    /// <summary>An analyzed audio file.  Changes are collected and written by Save(); until then the reading functions show the file as it was opened.</summary>
    public sealed class AudioFile : IDisposable
    {
        private readonly FileHandle handle;

        public AudioFile(string path, AudioConfig config = null)
        {
            if (path == null) throw new ArgumentNullException("path");
            IntPtr file, err;
            int status = Native.ag4_open(Helper.Utf8(path), Helper.Options(config), out file, out err);
            GC.KeepAlive(config);
            Helper.Check(status, err);
            handle = new FileHandle(file);
        }

        private AudioFile(IntPtr file) { handle = new FileHandle(file); }

        /// <summary>The handle for the functions of Native.</summary>
        public FileHandle Handle { get { return handle; } }
        public void Dispose() { handle.Dispose(); }

        // ---- the library

        /// <summary>The version of the library, for example 0.1.0.</summary>
        public static Version LibraryVersion { get { int v = Native.ag4_version(); return new Version(v / 10000, v / 100 % 100, v % 100); } }
        public static string StatusName(int status) { return Marshal.PtrToStringAnsi(Native.ag4_status_name(status)); }

        /// <summary>Identifies a file from its first bytes, without reading its tags.</summary>
        public static Identity Probe(string path)
        {
            IntPtr err;
            Identity result = new Identity();
            result.StructSize = Marshal.SizeOf(typeof(Identity));
            Helper.Check(Native.ag4_probe(Helper.Utf8(path), null, ref result, out err), err);
            return result;
        }

        /// <summary>Repairs what interrupted saves left in a directory.  Returns a line for each file that was kept.</summary>
        public static string[] Recover(string directory)
        {
            IntPtr err;
            return Helper.Check(Native.ag4_recover(Helper.Utf8(directory), null, out err), err);
        }

        /// <summary>Opens many files on all cores.  Dispose the files; pass large collections in parts of a few hundred.</summary>
        public static BatchResult[] OpenAll(IList<string> paths, AudioConfig config = null)
        {
            int n = paths.Count;
            IntPtr[] texts = new IntPtr[n], files = new IntPtr[n];
            int[] statuses = new int[n];
            BatchResult[] results = new BatchResult[n];
            try
            {
                for (int i = 0; i < n; i++)
                {
                    byte[] utf8 = Helper.Utf8(paths[i]);
                    if (utf8 == null) throw new ArgumentNullException("paths");
                    texts[i] = Marshal.AllocHGlobal(utf8.Length);
                    Marshal.Copy(utf8, 0, texts[i], utf8.Length);
                }
                IntPtr err;
                int status = Native.ag4_batch_analyze(texts, n, Helper.Options(config), files, statuses, out err);
                GC.KeepAlive(config);
                Helper.Check(status, err);
                for (int i = 0; i < n; i++)
                    results[i] = new BatchResult { Path = paths[i], Status = statuses[i], File = files[i] == IntPtr.Zero ? null : new AudioFile(files[i]) };
            }
            finally
            {
                foreach (IntPtr t in texts) Marshal.FreeHGlobal(t);
            }
            return results;
        }

        // ---- the file

        public Identity Identity
        {
            get
            {
                IntPtr err;
                Identity result = new Identity();
                result.StructSize = Marshal.SizeOf(typeof(Identity));
                Helper.Check(Native.ag4_get_identity(handle, ref result, out err), err);
                return result;
            }
        }

        public AudioProperties AudioProperties
        {
            get
            {
                IntPtr err;
                AudioProperties result = new AudioProperties();
                result.StructSize = Marshal.SizeOf(typeof(AudioProperties));
                Helper.Check(Native.ag4_get_audio_properties(handle, ref result, out err), err);
                return result;
            }
        }

        /// <summary>What the analysis noticed, one line per entry.</summary>
        public string Diagnostics
        {
            get { return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_diagnostics(handle, b, n, out needed, out err)); }
        }

        /// <summary>A hash of the audio data alone, which stays the same when tags change (Ag4.DIGEST_MD5, DIGEST_SHA256, DIGEST_XXHASH3_128).</summary>
        public byte[] AudioDigest(int algorithm)
        {
            IntPtr err;
            int scheme;
            byte[] result = new byte[algorithm == Ag4.DIGEST_SHA256 ? 32 : 16];
            Helper.Check(Native.ag4_audio_digest(handle, algorithm, null, result, result.Length, out scheme, out err), err);
            return result;
        }

        // ---- the general fields: the library finds the right tags

        /// <summary>The value of a field (Ag4.FIELD_TITLE, ...), null if the file has none.</summary>
        public string GetField(int field)
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_field(handle, field, b, n, out needed, out err));
        }

        /// <summary>All values of a field.</summary>
        public string[] GetFieldValues(int field)
        {
            int count;
            IntPtr e;
            Helper.Check(Native.ag4_get_field_count(handle, field, out count, out e), e);
            string[] result = new string[count];
            for (int i = 0; i < count; i++)
            {
                int index = i;
                result[i] = Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_field_value(handle, field, index, b, n, out needed, out err));
            }
            return result;
        }

        public void SetField(int field, string value) { IntPtr err; Helper.Check(Native.ag4_set_field(handle, field, Helper.Utf8(value), out err), err); }
        public void RemoveField(int field) { IntPtr err; Helper.Check(Native.ag4_remove_field(handle, field, out err), err); }

        /// <summary>The value a field will have after the save.</summary>
        public string GetEditedField(int field)
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_edited_field(handle, field, b, n, out needed, out err));
        }

        /// <summary>A field by its name, also one without a constant ("MOOD").</summary>
        public string GetField(string name)
        {
            byte[] key = Helper.Utf8(name);
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_named_field(handle, key, b, n, out needed, out err));
        }

        public void SetField(string name, string value) { IntPtr err; Helper.Check(Native.ag4_set_named_field(handle, Helper.Utf8(name), Helper.Utf8(value), out err), err); }
        public void RemoveField(string name) { IntPtr err; Helper.Check(Native.ag4_remove_named_field(handle, Helper.Utf8(name), out err), err); }

        /// <summary>Gives the open file the rules of the general fields of a configuration.</summary>
        public void SetTagRules(AudioConfig config) { IntPtr err; Helper.Check(Native.ag4_set_tag_rules(handle, config.Handle, out err), err); }

        // ---- single tags and their entries

        public Tag[] GetTags()
        {
            long[] ids = Helper.List((long[] l, int max, out int count, out IntPtr err) => Native.ag4_list_tags(handle, l, max, out count, out err));
            return Array.ConvertAll(ids, id =>
            {
                IntPtr err;
                Tag tag = new Tag { Id = id };
                tag.Info.StructSize = Marshal.SizeOf(typeof(TagInfo));
                Helper.Check(Native.ag4_get_tag_info(handle, id, ref tag.Info, out err), err);
                return tag;
            });
        }

        /// <summary>Makes a new tag (Ag4.TAG_ID3V2_4, ...) and returns its ID.</summary>
        public long AddTag(int type) { IntPtr err; long id; Helper.Check(Native.ag4_add_tag(handle, type, out id, out err), err); return id; }
        public void RemoveTag(long tagId) { IntPtr err; Helper.Check(Native.ag4_remove_tag(handle, tagId, out err), err); }

        public string GetTagField(long tagId, int field)
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_tag_field(handle, tagId, field, b, n, out needed, out err));
        }

        public void SetTagField(long tagId, int field, string value) { IntPtr err; Helper.Check(Native.ag4_set_tag_field(handle, tagId, field, Helper.Utf8(value), out err), err); }
        public void RemoveTagField(long tagId, int field) { IntPtr err; Helper.Check(Native.ag4_remove_tag_field(handle, tagId, field, out err), err); }

        public Item[] GetItems(long tagId)
        {
            return Items(Helper.List((long[] l, int max, out int count, out IntPtr err) => Native.ag4_list_items(handle, tagId, l, max, out count, out err)));
        }

        /// <summary>The entries inside an entry (chapters).</summary>
        public Item[] GetChildItems(long itemId)
        {
            return Items(Helper.List((long[] l, int max, out int count, out IntPtr err) => Native.ag4_list_child_items(handle, itemId, l, max, out count, out err)));
        }

        private Item[] Items(long[] ids)
        {
            return Array.ConvertAll(ids, id =>
            {
                IntPtr e;
                Item item = new Item { Id = id };
                item.Info.StructSize = Marshal.SizeOf(typeof(ItemInfo));
                Helper.Check(Native.ag4_get_item_info(handle, id, ref item.Info, out e), e);
                item.Key = ItemString(id, Ag4.ITEM_KEY);
                item.Description = ItemString(id, Ag4.ITEM_DESCRIPTION);
                item.Language = ItemString(id, Ag4.ITEM_LANGUAGE);
                item.Texts = new string[item.Info.TextCount];
                for (int i = 0; i < item.Texts.Length; i++)
                {
                    int index = i;
                    item.Texts[i] = Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_item_text(handle, id, index, b, n, out needed, out err));
                }
                return item;
            });
        }

        private string ItemString(long id, int which)
        {
            return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_item_string(handle, id, which, b, n, out needed, out err));
        }

        public long GetItemNumber(long itemId, int index) { IntPtr err; long value; Helper.Check(Native.ag4_get_item_number(handle, itemId, index, out value, out err), err); return value; }

        /// <summary>The bytes of an entry, read from the file.</summary>
        public byte[] ReadItemValue(long itemId)
        {
            int type;
            return Helper.Bytes((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_read_item_value(handle, itemId, null, b, n, out needed, out type, out err));
        }

        /// <summary>Changes or makes the entry with this key ("TPE4"; "TXXX" with a description) and returns its ID.</summary>
        public long SetItemText(long tagId, string key, string value, string description = null, string language = null)
        {
            IntPtr err;
            long id;
            Helper.Check(Native.ag4_set_item_text(handle, tagId, Helper.Utf8(key), Helper.Utf8(description), Helper.Utf8(language), Helper.Utf8(value), out id, out err), err);
            return id;
        }

        public long SetItemBytes(long tagId, string key, byte[] value, string description = null)
        {
            IntPtr err;
            long id;
            Helper.Check(Native.ag4_set_item_bytes(handle, tagId, Helper.Utf8(key), Helper.Utf8(description), value, value.Length, out id, out err), err);
            return id;
        }

        public void AppendItemText(long itemId, string value) { IntPtr err; Helper.Check(Native.ag4_append_item_text(handle, itemId, Helper.Utf8(value), out err), err); }
        public void ReplaceItemText(long itemId, string value) { IntPtr err; Helper.Check(Native.ag4_replace_item_text(handle, itemId, Helper.Utf8(value), out err), err); }
        public void RemoveItem(long itemId) { IntPtr err; Helper.Check(Native.ag4_remove_item(handle, itemId, out err), err); }

        // ---- pictures

        public Picture[] GetPictures()
        {
            long[] ids = Helper.List((long[] l, int max, out int count, out IntPtr err) => Native.ag4_list_pictures(handle, l, max, out count, out err));
            return Array.ConvertAll(ids, id =>
            {
                IntPtr e;
                Picture p = new Picture { Id = id };
                p.Info.StructSize = Marshal.SizeOf(typeof(PictureInfo));
                Helper.Check(Native.ag4_get_picture_info(handle, id, ref p.Info, out e), e);
                p.MimeType = Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_picture_string(handle, id, Ag4.PICTURE_TEXT_MIME, b, n, out needed, out err));
                p.Description = Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_picture_string(handle, id, Ag4.PICTURE_TEXT_DESCRIPTION, b, n, out needed, out err));
                return p;
            });
        }

        /// <summary>The bytes of the image, read from the file.</summary>
        public byte[] ReadPicture(long pictureId)
        {
            return Helper.Bytes((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_read_picture(handle, pictureId, null, b, n, out needed, out err));
        }

        /// <summary>Adds a picture to a tag; the bytes are stored as they are.  type: Ag4.PICTURE_FRONT_COVER, ...</summary>
        public long AddPicture(long tagId, int type, byte[] image, string description = null)
        {
            IntPtr err;
            long id;
            Helper.Check(Native.ag4_add_picture(handle, tagId, type, Helper.Utf8(description), image, image.Length, out id, out err), err);
            return id;
        }

        public void RemovePicture(long pictureId) { IntPtr err; Helper.Check(Native.ag4_remove_picture(handle, pictureId, out err), err); }

        // ---- saving

        public bool HasChanges { get { int changed; Helper.Check(Native.ag4_has_changes(handle, out changed), IntPtr.Zero); return changed != 0; } }
        public void DiscardChanges() { IntPtr err; Helper.Check(Native.ag4_discard_changes(handle, out err), err); }

        /// <summary>Writes the changes.  The audio data stay as they are.  Afterwards the IDs of tags, items and pictures are new.</summary>
        public SaveReport Save(AudioConfig config = null)
        {
            IntPtr err;
            SaveReport report = new SaveReport();
            report.StructSize = Marshal.SizeOf(typeof(SaveReport));
            int status = Native.ag4_save_changes(handle, Helper.Options(config), ref report, out err);
            GC.KeepAlive(config);
            Helper.Check(status, err);
            return report;
        }

        /// <summary>The warnings and infos of the last save, one per line.</summary>
        public string SaveMessages
        {
            get { return Helper.Text((byte[] b, int n, out int needed, out IntPtr err) => Native.ag4_get_save_messages(handle, b, n, out needed, out err)); }
        }
    }

    internal static class Helper
    {
        internal delegate int BufferCall(byte[] buffer, int size, out int needed, out IntPtr err);
        internal delegate int ListCall(long[] ids, int max, out int count, out IntPtr err);

        internal static byte[] Utf8(string text)
        {
            if (text == null) return null;
            if (text.IndexOf('\0') >= 0) throw new ArgumentException("a text for AudioGenie4 cannot hold a zero character");
            return new UTF8Encoding(false, true).GetBytes(text + "\0");
        }

        internal static CallOptions Options(AudioConfig config)
        {
            if (config == null) return null;
            return new CallOptions { StructSize = Marshal.SizeOf(typeof(CallOptions)), Config = config.Handle.DangerousGetHandle() };
        }

        /// <summary>Frees the error object, throws for an error and returns the warnings otherwise.</summary>
        internal static string[] Check(int status, IntPtr err)
        {
            string message = "";
            long position = -1;
            List<string> warnings = new List<string>();
            if (err != IntPtr.Zero)
            {
                try
                {
                    ErrorInfo info = new ErrorInfo();
                    info.StructSize = Marshal.SizeOf(typeof(ErrorInfo));
                    if (Native.ag4_error_get(err, ref info) >= 0) position = info.FilePosition;
                    message = ErrorText((byte[] b, int n, out int needed) => Native.ag4_error_message(err, b, n, out needed));
                    for (int i = 0; i < info.WarningCount; i++)
                    {
                        int index = i;
                        warnings.Add(ErrorText((byte[] b, int n, out int needed) => Native.ag4_error_warning(err, index, b, n, out needed)));
                    }
                }
                finally { Native.ag4_error_free(err); }
            }
            if (status < 0) throw new AudioGenieException(status, AudioFile.StatusName(status) + (message.Length > 0 ? ": " + message : ""), position);
            return warnings.ToArray();
        }

        private delegate int ErrorCall(byte[] buffer, int size, out int needed);

        private static string ErrorText(ErrorCall call)
        {
            int needed;
            if (call(null, 0, out needed) < 0 || needed < 1) return "";
            byte[] buffer = new byte[needed];
            return call(buffer, needed, out needed) < 0 ? "" : Encoding.UTF8.GetString(buffer, 0, needed - 1);
        }

        /// <summary>A text; null when there is none (AG4_NOT_FOUND).</summary>
        internal static string Text(BufferCall call)
        {
            byte[] buffer = new byte[256];
            int needed;
            IntPtr err;
            int status = call(buffer, buffer.Length, out needed, out err);
            if (status == Ag4.BUFFER_TOO_SMALL)
            {
                Native.ag4_error_free(err);
                buffer = new byte[needed];
                status = call(buffer, buffer.Length, out needed, out err);
            }
            if (status == Ag4.NOT_FOUND) { Native.ag4_error_free(err); return null; }
            Check(status, err);
            return Encoding.UTF8.GetString(buffer, 0, needed - 1);
        }

        internal static byte[] Bytes(BufferCall call)
        {
            int needed;
            IntPtr err;
            Check(call(null, 0, out needed, out err), err);
            byte[] buffer = new byte[needed];
            if (needed > 0) Check(call(buffer, needed, out needed, out err), err);
            return buffer;
        }

        internal static long[] List(ListCall call)
        {
            int count;
            IntPtr err;
            Check(call(null, 0, out count, out err), err);
            long[] ids = new long[count];
            if (count > 0) Check(call(ids, count, out count, out err), err);
            return ids;
        }
    }
}
