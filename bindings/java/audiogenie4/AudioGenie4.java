// SPDX-License-Identifier: LGPL-2.1-or-later
// AudioGenie4 for Java 8 or newer: one source file and JNA (net.java.dev.jna:jna, 5.x).  ag4.dll, libag4.so or libag4.dylib of the same architecture as the JVM is
// found through the system property jna.library.path or the paths of the system.  AudioFile is the class to start with; LIB has every function of ag4.h, where all of
// them are described.
package audiogenie4;

import com.sun.jna.Function;
import com.sun.jna.Library;
import com.sun.jna.Memory;
import com.sun.jna.Native;
import com.sun.jna.Platform;
import com.sun.jna.Pointer;
import com.sun.jna.Structure;
import com.sun.jna.ptr.IntByReference;
import com.sun.jna.ptr.LongByReference;
import com.sun.jna.ptr.PointerByReference;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;

public final class AudioGenie4 {
    private AudioGenie4() { }

    // AG4-GENERATED-BEGIN (bindings/generate.py)
    /** The constants of ag4.h without the prefix AG4_. */
    public static final class Ag4 {
        private Ag4() { }
        public static final int OK = 0;
        public static final int OK_WITH_WARNINGS = 1;
        public static final int NOT_FOUND = -100;
        public static final int ACCESS_DENIED = -101;
        public static final int SHARING_VIOLATION = -102;
        public static final int LOCKED = -103;
        public static final int FILE_CHANGED = -104;
        public static final int NOT_REGULAR_FILE = -105;
        public static final int UNSUPPORTED_FORMAT = -106;
        public static final int INVALID_STRUCTURE = -107;
        public static final int TRUNCATED = -108;
        public static final int UNSUPPORTED = -109;
        public static final int ENCRYPTED = -110;
        public static final int LIMIT_EXCEEDED = -111;
        public static final int WORK_BUDGET_EXCEEDED = -112;
        public static final int LINK_REFUSED = -113;
        public static final int IO_ERROR = -114;
        public static final int DISK_FULL = -200;
        public static final int QUOTA_EXCEEDED = -201;
        public static final int WRITE_FAILED = -202;
        public static final int DIRECTORY_NOT_WRITABLE = -203;
        public static final int READ_ONLY_FILE = -204;
        public static final int HARD_LINKED = -205;
        public static final int REPLACE_FAILED = -206;
        public static final int REPLACE_INCOMPLETE = -207;
        public static final int NEEDS_REBUILD = -208;
        public static final int VERIFICATION_FAILED = -209;
        public static final int VALUE_TOO_LARGE = -210;
        public static final int VALUE_NOT_REPRESENTABLE = -211;
        public static final int INVALID_ARGUMENT = -300;
        public static final int BUFFER_TOO_SMALL = -301;
        public static final int WRONG_STATE = -302;
        public static final int BUSY = -303;
        public static final int CANCELLED = -304;
        public static final int TIMEOUT = -305;
        public static final int OUT_OF_MEMORY = -306;
        public static final int NOT_AVAILABLE = -307;
        public static final int ALREADY_EXISTS = -308;
        public static final int INTERNAL = -900;
        public static final int CAP_OFD_LOCKS = 1;
        public static final int CAP_BLOCK_CLONING = 2;
        public static final int CAP_FORMAT_MPEG_AUDIO = 1;
        public static final int CAP_FORMAT_WAV = 2;
        public static final int CAP_FORMAT_RF64 = 4;
        public static final int CAP_FORMAT_RIFX = 8;
        public static final int CAP_FORMAT_AIFF = 16;
        public static final int CAP_FORMAT_BW64 = 32;
        public static final int CAP_FORMAT_FLAC = 64;
        public static final int CAP_FORMAT_MP4 = 128;
        public static final int CAP_FORMAT_ASF = 256;
        public static final int CAP_FORMAT_MONKEYS_AUDIO = 512;
        public static final int CAP_FORMAT_WAVPACK = 1024;
        public static final int CAP_FORMAT_OGG = 2048;
        public static final int CAP_FORMAT_AAC = 4096;
        public static final int CAP_FORMAT_TTA = 8192;
        public static final int CAP_FORMAT_MUSEPACK = 16384;
        public static final int OPT_MAX_TAG_SIZE = 100;
        public static final int OPT_MAX_PICTURE_SIZE = 101;
        public static final int OPT_MAX_PICTURES_PER_FILE = 102;
        public static final int OPT_MAX_TAGS_PER_FILE = 103;
        public static final int OPT_MAX_ITEMS_PER_TAG = 104;
        public static final int OPT_MAX_DECOMPRESSED_PER_TAG = 105;
        public static final int OPT_MAX_NESTING_DEPTH = 106;
        public static final int OPT_MAX_CHAPTER_NODES = 107;
        public static final int OPT_MAX_MEMORY_PER_HANDLE = 108;
        public static final int OPT_MAX_SCAN_WITHOUT_STRUCTURE = 109;
        public static final int OPT_MAX_SCAN_BYTES_PER_ANALYSIS = 110;
        public static final int OPT_MAX_MP4_SAMPLE_RANGES = 111;
        public static final int OPT_MAX_OGG_PAGES = 112;
        public static final int OPT_CANCEL_AFTER_MS = 113;
        public static final int OPT_LINKS = 200;
        public static final int OPT_MAX_LINKED_FILE_SIZE = 201;
        public static final int OPT_LINK_BASE_DIRECTORY = 202;
        public static final int OPT_TEXT_FALLBACK = 300;
        public static final int OPT_EXACT_FRAME_SCAN = 301;
        public static final int OPT_WRITE = 400;
        public static final int OPT_SECONDARY_TAGS = 401;
        public static final int OPT_ID3V2_VERSION = 402;
        public static final int OPT_ID3V2_ENCODING = 403;
        public static final int OPT_PADDING_ID3V2 = 404;
        public static final int OPT_PADDING_MP4 = 405;
        public static final int OPT_PADDING_FLAC = 406;
        public static final int OPT_PADDING_ASF = 407;
        public static final int OPT_PADDING_OPUS_TAGS = 408;
        public static final int OPT_MAX_PADDING = 409;
        public static final int OPT_VERIFY = 410;
        public static final int OPT_SYNC_TO_DISK = 411;
        public static final int OPT_KEEP_MODIFICATION_TIME = 412;
        public static final int OPT_ALLOW_BREAKING_HARD_LINKS = 413;
        public static final int OPT_LOCK_TIMEOUT_MS = 414;
        public static final int OPT_ALIGN_FOR_BLOCK_CLONING = 415;
        public static final int OPT_PADDING_RIFF = 416;
        public static final int OPT_READ_BLOCK_SIZE = 500;
        public static final int OPT_COPY_BLOCK_SIZE = 501;
        public static final int OPT_USE_BLOCK_CLONING = 502;
        public static final int OPT_BATCH_THREADS = 503;
        public static final int OPT_DIGEST_ALGORITHM = 600;
        public static final int OPT_LOG_LEVEL = 601;
        public static final int OPT_TAGS_MP3_READ = 700;
        public static final int OPT_TAGS_MP3_WRITE = 701;
        public static final int OPT_TAGS_MP3_REMOVE = 702;
        public static final int OPT_TAGS_AAC_READ = 710;
        public static final int OPT_TAGS_AAC_WRITE = 711;
        public static final int OPT_TAGS_AAC_REMOVE = 712;
        public static final int OPT_TAGS_APE_READ = 720;
        public static final int OPT_TAGS_APE_WRITE = 721;
        public static final int OPT_TAGS_APE_REMOVE = 722;
        public static final int OPT_TAGS_WAVPACK_READ = 730;
        public static final int OPT_TAGS_WAVPACK_WRITE = 731;
        public static final int OPT_TAGS_WAVPACK_REMOVE = 732;
        public static final int OPT_TAGS_FLAC_READ = 740;
        public static final int OPT_TAGS_FLAC_WRITE = 741;
        public static final int OPT_TAGS_FLAC_REMOVE = 742;
        public static final int OPT_TAGS_OGG_READ = 750;
        public static final int OPT_TAGS_OGG_WRITE = 751;
        public static final int OPT_TAGS_OGG_REMOVE = 752;
        public static final int OPT_TAGS_WAV_READ = 760;
        public static final int OPT_TAGS_WAV_WRITE = 761;
        public static final int OPT_TAGS_WAV_REMOVE = 762;
        public static final int OPT_TAGS_AIFF_READ = 770;
        public static final int OPT_TAGS_AIFF_WRITE = 771;
        public static final int OPT_TAGS_AIFF_REMOVE = 772;
        public static final int OPT_TAGS_MP4_READ = 780;
        public static final int OPT_TAGS_MP4_WRITE = 781;
        public static final int OPT_TAGS_MP4_REMOVE = 782;
        public static final int OPT_TAGS_ASF_READ = 790;
        public static final int OPT_TAGS_ASF_WRITE = 791;
        public static final int OPT_TAGS_ASF_REMOVE = 792;
        public static final int OPT_TAGS_TTA_READ = 800;
        public static final int OPT_TAGS_TTA_WRITE = 801;
        public static final int OPT_TAGS_TTA_REMOVE = 802;
        public static final int OPT_TAGS_MUSEPACK_READ = 810;
        public static final int OPT_TAGS_MUSEPACK_WRITE = 811;
        public static final int OPT_TAGS_MUSEPACK_REMOVE = 812;
        public static final int LINKS_OFF = 1;
        public static final int LINKS_LOCAL_FILES = 2;
        public static final int LINKS_ANY = 3;
        public static final int TEXT_FALLBACK_WINDOWS1252 = 1;
        public static final int TEXT_FALLBACK_LATIN1 = 2;
        public static final int TEXT_FALLBACK_UTF8_STRICT = 3;
        public static final int WRITE_AUTO = 1;
        public static final int WRITE_ALWAYS_REBUILD = 2;
        public static final int WRITE_IN_PLACE_ONLY = 3;
        public static final int SECONDARY_SYNC_EXISTING = 1;
        public static final int SECONDARY_LEAVE = 2;
        public static final int SECONDARY_REMOVE = 3;
        public static final int ID3V2_LATIN1 = 1;
        public static final int ID3V2_UTF16 = 2;
        public static final int ID3V2_UTF16BE = 3;
        public static final int ID3V2_UTF8 = 4;
        public static final int VERIFY_FULL = 1;
        public static final int VERIFY_STRUCTURE = 2;
        public static final int DIGEST_FROM_CONFIG = 0;
        public static final int DIGEST_MD5 = 1;
        public static final int DIGEST_SHA256 = 2;
        public static final int DIGEST_XXHASH3_128 = 3;
        public static final int LOG_OFF = 0;
        public static final int LOG_ERROR = 1;
        public static final int LOG_WARNING = 2;
        public static final int LOG_INFO = 3;
        public static final int LOG_DEBUG = 4;
        public static final int CONTAINER_UNKNOWN = 0;
        public static final int CONTAINER_MPEG_AUDIO = 1;
        public static final int CONTAINER_MP4 = 2;
        public static final int CONTAINER_FLAC = 3;
        public static final int CONTAINER_OGG = 4;
        public static final int CONTAINER_WAV = 5;
        public static final int CONTAINER_RF64 = 6;
        public static final int CONTAINER_RIFX = 7;
        public static final int CONTAINER_ASF = 8;
        public static final int CONTAINER_MONKEYS_AUDIO = 9;
        public static final int CONTAINER_WAVPACK = 10;
        public static final int CONTAINER_TTA = 11;
        public static final int CONTAINER_MUSEPACK = 12;
        public static final int CONTAINER_AAC_ADTS = 13;
        public static final int CONTAINER_AAC_ADIF = 14;
        public static final int CONTAINER_AIFF = 15;
        public static final int CONTAINER_BW64 = 16;
        public static final int CODEC_UNKNOWN = 0;
        public static final int CODEC_OTHER = 1;
        public static final int CODEC_MP1 = 2;
        public static final int CODEC_MP2 = 3;
        public static final int CODEC_MP3 = 4;
        public static final int CODEC_AAC = 5;
        public static final int CODEC_ALAC = 6;
        public static final int CODEC_FLAC = 7;
        public static final int CODEC_VORBIS = 8;
        public static final int CODEC_OPUS = 9;
        public static final int CODEC_PCM = 10;
        public static final int CODEC_PCM_FLOAT = 11;
        public static final int CODEC_ALAW = 12;
        public static final int CODEC_MULAW = 13;
        public static final int CODEC_ADPCM = 14;
        public static final int CODEC_AC3 = 15;
        public static final int CODEC_WMA = 16;
        public static final int CODEC_WMA_PRO = 17;
        public static final int CODEC_WMA_LOSSLESS = 18;
        public static final int CODEC_APE = 19;
        public static final int CODEC_WAVPACK = 20;
        public static final int CODEC_TTA = 21;
        public static final int CODEC_MUSEPACK = 22;
        public static final int CODEC_EAC3 = 23;
        public static final int CODEC_SPEEX = 24;
        public static final int CHANNEL_MODE_UNKNOWN = 0;
        public static final int CHANNEL_MODE_MONO = 1;
        public static final int CHANNEL_MODE_STEREO = 2;
        public static final int CHANNEL_MODE_JOINT_STEREO = 3;
        public static final int CHANNEL_MODE_DUAL_CHANNEL = 4;
        public static final int CHANNEL_MODE_MULTICHANNEL = 5;
        public static final int TAG_NONE = 0;
        public static final int TAG_ID3V1 = 1;
        public static final int TAG_ID3V2_2 = 2;
        public static final int TAG_ID3V2_3 = 3;
        public static final int TAG_ID3V2_4 = 4;
        public static final int TAG_APE1 = 5;
        public static final int TAG_APE2 = 6;
        public static final int TAG_LYRICS3V1 = 7;
        public static final int TAG_LYRICS3V2 = 8;
        public static final int TAG_VORBIS_COMMENT = 9;
        public static final int TAG_MP4_ILST = 10;
        public static final int TAG_ASF_CONTENT = 11;
        public static final int TAG_ASF_EXTENDED = 12;
        public static final int TAG_ASF_METADATA_LIBRARY = 13;
        public static final int TAG_RIFF_INFO = 14;
        public static final int TAG_RIFF_BEXT = 15;
        public static final int TAG_RIFF_CART = 16;
        public static final int TAG_RIFF_DISP = 17;
        public static final int TAG_ID3V2_IN_CONTAINER = 18;
        public static final int TAG_AIFF_TEXT = 19;
        public static final int TAG_FLAC_PICTURES = 20;
        public static final int TAG_MP4_MDTA = 21;
        public static final int TAG_MP4_UDTA = 22;
        public static final int TAG_3GPP_ASSET = 23;
        public static final int TAG_MP4_CHAPTERS = 24;
        public static final int TAG_ASF_METADATA = 25;
        public static final int TAG_MUSEPACK_CHAPTERS = 26;
        public static final int TAG_MUSEPACK_GAIN = 27;
        public static final int TAG_POSITION_UNKNOWN = 0;
        public static final int TAG_POSITION_START = 1;
        public static final int TAG_POSITION_END = 2;
        public static final int TAG_POSITION_INSIDE = 3;
        public static final int FIELD_NONE = 0;
        public static final int FIELD_TITLE = 1;
        public static final int FIELD_ARTIST = 2;
        public static final int FIELD_ALBUM = 3;
        public static final int FIELD_ALBUM_ARTIST = 4;
        public static final int FIELD_COMPOSER = 5;
        public static final int FIELD_GENRE = 6;
        public static final int FIELD_YEAR = 7;
        public static final int FIELD_DATE = 8;
        public static final int FIELD_TRACK = 9;
        public static final int FIELD_TRACK_TOTAL = 10;
        public static final int FIELD_DISC = 11;
        public static final int FIELD_DISC_TOTAL = 12;
        public static final int FIELD_COMMENT = 13;
        public static final int FIELD_LYRICS = 14;
        public static final int FIELD_COPYRIGHT = 15;
        public static final int FIELD_ENCODER = 16;
        public static final int FIELD_BPM = 17;
        public static final int FIELD_ISRC = 18;
        public static final int FIELD_COMPILATION = 19;
        public static final int FIELD_RATING = 20;
        public static final int FIELD_REPLAYGAIN_TRACK = 21;
        public static final int FIELD_REPLAYGAIN_ALBUM = 22;
        public static final int PICTURE_OTHER = 0;
        public static final int PICTURE_FILE_ICON_32 = 1;
        public static final int PICTURE_OTHER_FILE_ICON = 2;
        public static final int PICTURE_FRONT_COVER = 3;
        public static final int PICTURE_BACK_COVER = 4;
        public static final int PICTURE_LEAFLET = 5;
        public static final int PICTURE_MEDIA = 6;
        public static final int PICTURE_LEAD_ARTIST = 7;
        public static final int PICTURE_ARTIST = 8;
        public static final int PICTURE_CONDUCTOR = 9;
        public static final int PICTURE_BAND = 10;
        public static final int PICTURE_COMPOSER = 11;
        public static final int PICTURE_LYRICIST = 12;
        public static final int PICTURE_RECORDING_LOCATION = 13;
        public static final int PICTURE_DURING_RECORDING = 14;
        public static final int PICTURE_DURING_PERFORMANCE = 15;
        public static final int PICTURE_SCREEN_CAPTURE = 16;
        public static final int PICTURE_BRIGHT_FISH = 17;
        public static final int PICTURE_ILLUSTRATION = 18;
        public static final int PICTURE_BAND_LOGO = 19;
        public static final int PICTURE_PUBLISHER_LOGO = 20;
        public static final int IMAGE_UNKNOWN = 0;
        public static final int IMAGE_JPEG = 1;
        public static final int IMAGE_PNG = 2;
        public static final int IMAGE_GIF = 3;
        public static final int IMAGE_BMP = 4;
        public static final int IMAGE_TIFF = 5;
        public static final int IMAGE_WEBP = 6;
        public static final int IMAGE_AVIF = 7;
        public static final int IMAGE_HEIF = 8;
        public static final int IMAGE_LINK = 9;
        public static final int STATE_ANALYZED = 1;
        public static final int STATE_MODIFIED = 2;
        public static final int STATE_SAVING = 3;
        public static final int STATE_INVALID = 4;
        public static final int ITEM_TEXT = 1;
        public static final int ITEM_URL = 2;
        public static final int ITEM_COMMENT = 3;
        public static final int ITEM_LYRICS = 4;
        public static final int ITEM_PICTURE = 5;
        public static final int ITEM_NUMBER = 6;
        public static final int ITEM_BINARY = 7;
        public static final int ITEM_CHAPTER = 8;
        public static final int ITEM_OPAQUE = 9;
        public static final int ENCODING_LATIN1 = 1;
        public static final int ENCODING_WINDOWS1252 = 2;
        public static final int ENCODING_UTF16 = 3;
        public static final int ENCODING_UTF16BE = 4;
        public static final int ENCODING_UTF8 = 5;
        public static final int ENCODING_FALLBACK = 6;
        public static final int TRANSFORM_UNSYNC = 1;
        public static final int TRANSFORM_ZLIB = 2;
        public static final int TRANSFORM_BASE64 = 4;
        public static final int TRANSFORM_OGG_PAGES = 8;
        public static final int VALUE_BYTES = 1;
        public static final int VALUE_RAW = 2;
        public static final int ITEM_KEY = 1;
        public static final int ITEM_DESCRIPTION = 2;
        public static final int ITEM_LANGUAGE = 3;
        public static final int ITEM_MIME = 4;
        public static final int PICTURE_TEXT_MIME = 1;
        public static final int PICTURE_TEXT_DESCRIPTION = 2;
        public static final int PICTURE_TEXT_LINK = 3;
        public static final int SAVE_NONE = 0;
        public static final int SAVE_IN_PLACE = 1;
        public static final int SAVE_REBUILD = 2;
        public static final int DIGEST_SCHEME = 1;
    }

    @Structure.FieldOrder({"structSize", "status", "filePosition", "warningCount", "reserved"})
    public static class ErrorInfo extends Structure {
        public int structSize;
        public int status;
        public long filePosition;
        public int warningCount;
        public int reserved;
        public ErrorInfo() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "flags", "formats", "reserved"})
    public static class CapabilitiesInfo extends Structure {
        public int structSize;
        public int flags;
        public int formats;
        public int reserved;
        public CapabilitiesInfo() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "container", "codec", "confidence", "rawCodecId", "version", "layer", "profile"})
    public static class Identity extends Structure {
        public int structSize;
        public int container;
        public int codec;
        public int confidence;
        public int rawCodecId;
        public int version;
        public int layer;
        public int profile;
        public Identity() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "reserved", "config", "io", "progress", "user"})
    public static class CallOptions extends Structure {
        public int structSize;
        public int reserved;
        public Pointer config;
        public Pointer io;
        public Pointer progress;
        public Pointer user;
        public CallOptions() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "sampleRate", "channels", "channelMode", "speakerMask", "bitsPerSample", "bitrateNominal", "bitrateAverage", "vbr", "samplesExact", "encoderDelay", "encoderPadding", "samples", "durationMs", "audioStart", "audioEnd", "rateMultiplier", "reserved"})
    public static class AudioProperties extends Structure {
        public int structSize;
        public int sampleRate;
        public int channels;
        public int channelMode;
        public int speakerMask;
        public int bitsPerSample;
        public int bitrateNominal;
        public int bitrateAverage;
        public int vbr;
        public int samplesExact;
        public int encoderDelay;
        public int encoderPadding;
        public long samples;
        public long durationMs;
        public long audioStart;
        public long audioEnd;
        public int rateMultiplier;
        public int reserved;
        public AudioProperties() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "type", "position", "versionMajor", "versionMinor", "damaged", "itemCount", "pictureCount", "offset", "length"})
    public static class TagInfo extends Structure {
        public int structSize;
        public int type;
        public int position;
        public int versionMajor;
        public int versionMinor;
        public int damaged;
        public int itemCount;
        public int pictureCount;
        public long offset;
        public long length;
        public TagInfo() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "kind", "encoding", "transform", "textCount", "numberCount", "childCount", "valueType", "tagId", "parentId", "rawOffset", "rawLength", "valueSize"})
    public static class ItemInfo extends Structure {
        public int structSize;
        public int kind;
        public int encoding;
        public int transform;
        public int textCount;
        public int numberCount;
        public int childCount;
        public int valueType;
        public long tagId;
        public long parentId;
        public long rawOffset;
        public long rawLength;
        public long valueSize;
        public ItemInfo() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "type", "imageFormat", "width", "height", "depth", "linked", "reserved", "tagId", "itemId", "size"})
    public static class PictureInfo extends Structure {
        public int structSize;
        public int type;
        public int imageFormat;
        public int width;
        public int height;
        public int depth;
        public int linked;
        public int reserved;
        public long tagId;
        public long itemId;
        public long size;
        public PictureInfo() { structSize = size(); }
    }

    @Structure.FieldOrder({"structSize", "strategy", "bytesWritten", "warningCount", "infoCount"})
    public static class SaveReport extends Structure {
        public int structSize;
        public int strategy;
        public long bytesWritten;
        public int warningCount;
        public int infoCount;
        public SaveReport() { structSize = size(); }
    }

    /** The functions of ag4.h.  Text is UTF-8 with a terminating zero. */
    public interface Api extends Library {
        Pointer ag4_status_name(int status);
        int ag4_error_get(Pointer e, ErrorInfo out);
        int ag4_error_message(Pointer e, byte[] buf, int bufSize, IntByReference needed);
        int ag4_error_structure_path(Pointer e, byte[] buf, int bufSize, IntByReference needed);
        int ag4_error_warning(Pointer e, int index, byte[] buf, int bufSize, IntByReference needed);
        void ag4_error_free(Pointer e);
        int ag4_version();
        int ag4_abi_version();
        int ag4_capabilities(CapabilitiesInfo out);
        int ag4_config_create(PointerByReference out, PointerByReference err);
        int ag4_config_set_int(Pointer config, int option, long value, PointerByReference err);
        int ag4_config_set_string(Pointer config, int option, byte[] valueUtf8, PointerByReference err);
        int ag4_config_get_int(Pointer config, int option, LongByReference value, PointerByReference err);
        int ag4_config_get_string(Pointer config, int option, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_config_set_log_callback(Pointer config, Pointer fn, Pointer user, PointerByReference err);
        int ag4_config_load(Pointer config, byte[] textUtf8, int length, PointerByReference err);
        int ag4_config_save(Pointer config, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_config_free(Pointer config);
        int ag4_close(Pointer file);
        int ag4_get_state(Pointer file, IntByReference state);
        int ag4_get_config(Pointer file, PointerByReference copy, PointerByReference err);
        int ag4_set_tag_rules(Pointer file, Pointer config, PointerByReference err);
        int ag4_recover(byte[] directoryUtf8, CallOptions options, PointerByReference err);
        int ag4_probe(byte[] pathUtf8, CallOptions options, Identity out, PointerByReference err);
        int ag4_open(byte[] pathUtf8, CallOptions options, PointerByReference out, PointerByReference err);
        int ag4_open_w(char[] pathUtf16, CallOptions options, PointerByReference out, PointerByReference err);
        int ag4_get_identity(Pointer file, Identity out, PointerByReference err);
        int ag4_get_audio_properties(Pointer file, AudioProperties out, PointerByReference err);
        int ag4_get_diagnostics(Pointer file, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_audio_ranges(Pointer file, CallOptions options, long[] pairs, int maxPairs, IntByReference count, PointerByReference err);
        int ag4_get_field(Pointer file, int field, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_field_count(Pointer file, int field, IntByReference count, PointerByReference err);
        int ag4_get_field_value(Pointer file, int field, int index, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_field_tag(Pointer file, int field, LongByReference tagId, PointerByReference err);
        int ag4_get_named_field(Pointer file, byte[] nameUtf8, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_named_field_count(Pointer file, byte[] nameUtf8, IntByReference count, PointerByReference err);
        int ag4_get_named_field_value(Pointer file, byte[] nameUtf8, int index, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_edited_field(Pointer file, int field, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_edited_named_field(Pointer file, byte[] nameUtf8, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_tag_field(Pointer file, long tagId, int field, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_tag_field_count(Pointer file, long tagId, int field, IntByReference count, PointerByReference err);
        int ag4_get_tag_field_value(Pointer file, long tagId, int field, int index, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_list_tags(Pointer file, long[] tagIds, int max, IntByReference count, PointerByReference err);
        int ag4_get_tag_info(Pointer file, long tagId, TagInfo out, PointerByReference err);
        int ag4_remove_tag(Pointer file, long tagId, PointerByReference err);
        int ag4_add_tag(Pointer file, int tagType, LongByReference tagId, PointerByReference err);
        int ag4_set_tag_field(Pointer file, long tagId, int field, byte[] valueUtf8, PointerByReference err);
        int ag4_remove_tag_field(Pointer file, long tagId, int field, PointerByReference err);
        int ag4_set_item_text(Pointer file, long tagId, byte[] keyUtf8, byte[] descriptionUtf8, byte[] language, byte[] valueUtf8, LongByReference itemId, PointerByReference err);
        int ag4_set_item_bytes(Pointer file, long tagId, byte[] keyUtf8, byte[] descriptionUtf8, byte[] value, int size, LongByReference itemId, PointerByReference err);
        int ag4_append_item_text(Pointer file, long itemId, byte[] valueUtf8, PointerByReference err);
        int ag4_replace_item_text(Pointer file, long itemId, byte[] valueUtf8, PointerByReference err);
        int ag4_remove_item(Pointer file, long itemId, PointerByReference err);
        int ag4_list_items(Pointer file, long tagId, long[] itemIds, int max, IntByReference count, PointerByReference err);
        int ag4_list_child_items(Pointer file, long itemId, long[] itemIds, int max, IntByReference count, PointerByReference err);
        int ag4_get_item_info(Pointer file, long itemId, ItemInfo out, PointerByReference err);
        int ag4_get_item_string(Pointer file, long itemId, int which, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_item_text(Pointer file, long itemId, int index, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_get_item_number(Pointer file, long itemId, int index, LongByReference value, PointerByReference err);
        int ag4_read_item_value(Pointer file, long itemId, CallOptions options, byte[] buf, int bufSize, IntByReference needed, IntByReference valueType, PointerByReference err);
        int ag4_list_pictures(Pointer file, long[] pictureIds, int max, IntByReference count, PointerByReference err);
        int ag4_get_picture_info(Pointer file, long pictureId, PictureInfo out, PointerByReference err);
        int ag4_get_picture_string(Pointer file, long pictureId, int which, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_read_picture(Pointer file, long pictureId, CallOptions options, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_add_picture(Pointer file, long tagId, int pictureType, byte[] descriptionUtf8, byte[] data, int size, LongByReference pictureId, PointerByReference err);
        int ag4_add_picture_as(Pointer file, long tagId, int pictureType, byte[] mimeType, byte[] descriptionUtf8, int width, int height, int depth, int colors, byte[] data, int size, LongByReference pictureId, PointerByReference err);
        int ag4_remove_picture(Pointer file, long pictureId, PointerByReference err);
        int ag4_set_field(Pointer file, int field, byte[] valueUtf8, PointerByReference err);
        int ag4_remove_field(Pointer file, int field, PointerByReference err);
        int ag4_set_named_field(Pointer file, byte[] nameUtf8, byte[] valueUtf8, PointerByReference err);
        int ag4_remove_named_field(Pointer file, byte[] nameUtf8, PointerByReference err);
        int ag4_has_changes(Pointer file, IntByReference changed);
        int ag4_discard_changes(Pointer file, PointerByReference err);
        int ag4_save_changes(Pointer file, CallOptions options, SaveReport report, PointerByReference err);
        int ag4_get_save_messages(Pointer file, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
        int ag4_audio_digest(Pointer file, int algorithm, CallOptions options, byte[] out, int outSize, IntByReference scheme, PointerByReference err);
        int ag4_batch_analyze(Pointer[] pathsUtf8, int count, CallOptions options, Pointer files, int[] statuses, PointerByReference err);
        int ag4_decode_text(byte[] bytes, int size, int encoding, byte[] buf, int bufSize, IntByReference needed, PointerByReference err);
    }
    // AG4-GENERATED-END

    /** __stdcall in a 32-bit JVM on Windows, the convention of the platform elsewhere. */
    private static final Map<String, ?> OPTIONS = Platform.isWindows() && !Platform.is64Bit()
            ? Collections.singletonMap(Library.OPTION_CALLING_CONVENTION, Function.ALT_CONVENTION) : Collections.<String, Object>emptyMap();
    public static final Api LIB = Native.load("ag4", Api.class, OPTIONS);

    /** A call failed.  status is one of the codes of Ag4 (Ag4.NOT_FOUND, ...), filePosition the place in the file or -1. */
    public static final class AudioGenieException extends RuntimeException {
        private static final long serialVersionUID = 1L;
        public final int status;
        public final long filePosition;

        AudioGenieException(int status, String message, long filePosition) {
            super(message);
            this.status = status;
            this.filePosition = filePosition;
        }
    }

    /** The version of the library, for example 0.1.0. */
    public static String version() {
        int v = LIB.ag4_version();
        return v / 10000 + "." + v / 100 % 100 + "." + v % 100;
    }

    public static String statusName(int status) { return LIB.ag4_status_name(status).getString(0, "UTF-8"); }

    /** Identifies a file from its first bytes, without reading its tags. */
    public static Identity probe(String path) {
        Identity result = new Identity();
        call(err -> LIB.ag4_probe(utf8(path), null, result, err));
        return result;
    }

    /** Repairs what interrupted saves left in a directory.  Returns a line for each file that was kept. */
    public static List<String> recover(String directory) { return call(err -> LIB.ag4_recover(utf8(directory), null, err)); }

    /** The result for one file of openAll; file is null when status is an error. */
    public static final class BatchResult {
        public final String path;
        public final int status;
        public final AudioFile file;

        BatchResult(String path, int status, AudioFile file) {
            this.path = path;
            this.status = status;
            this.file = file;
        }
    }

    /** Opens many files on all cores.  Close the files; pass large collections in parts of a few hundred.  config may be null. */
    public static List<BatchResult> openAll(List<String> paths, Config config) {
        int n = paths.size();
        List<BatchResult> results = new ArrayList<>(n);
        if (n == 0) return results;
        Memory[] texts = new Memory[n];
        for (int i = 0; i < n; i++) {
            byte[] bytes = utf8(paths.get(i));
            texts[i] = new Memory(bytes.length);
            texts[i].write(0, bytes, 0, bytes.length);
        }
        Pointer[] list = Arrays.copyOf(texts, n, Pointer[].class);
        Memory files = new Memory((long) n * Native.POINTER_SIZE);
        files.clear();
        int[] statuses = new int[n];
        PointerByReference err = new PointerByReference();
        int status = LIB.ag4_batch_analyze(list, n, options(config), files, statuses, err);
        keepAlive(texts, config);
        check(status, err.getValue());
        Pointer[] handles = files.getPointerArray(0, n);
        for (int i = 0; i < n; i++) results.add(new BatchResult(paths.get(i), statuses[i], handles[i] == null ? null : new AudioFile(handles[i])));
        return results;
    }

    /** Settings and rules for the general fields.  Can be used for many files. */
    public static final class Config implements AutoCloseable {
        private Pointer handle;

        public Config() {
            PointerByReference out = new PointerByReference();
            call(err -> LIB.ag4_config_create(out, err));
            handle = out.getValue();
        }

        /** The handle for the functions of LIB. */
        public Pointer handle() {
            if (handle == null) throw new IllegalStateException("the configuration is closed");
            return handle;
        }

        /** Applies lines "key = value".  Returns the warnings, for example about unknown keys. */
        public List<String> load(String text) { return call(err -> LIB.ag4_config_load(handle(), utf8(text), -1, err)); }
        public String save() { return text((b, n, needed, err) -> LIB.ag4_config_save(handle(), b, n, needed, err)); }
        public void setInt(int option, long value) { call(err -> LIB.ag4_config_set_int(handle(), option, value, err)); }
        public long getInt(int option) { return id((out, err) -> LIB.ag4_config_get_int(handle(), option, out, err)); }
        public void setString(int option, String value) { call(err -> LIB.ag4_config_set_string(handle(), option, utf8(value), err)); }
        public String getString(int option) { return text((b, n, needed, err) -> LIB.ag4_config_get_string(handle(), option, b, n, needed, err)); }

        @Override public void close() {
            Pointer h = handle;
            handle = null;
            if (h != null) LIB.ag4_config_free(h);
        }
    }

    /** A tag of a file.  The ID is valid until the next save. */
    public static final class Tag {
        public final long id;
        public final TagInfo info = new TagInfo();
        Tag(long id) { this.id = id; }
    }

    /** An entry of a tag, as the format names it. */
    public static final class Item {
        public final long id;
        public final ItemInfo info = new ItemInfo();
        public String key, description, language;
        public List<String> texts;
        Item(long id) { this.id = id; }
    }

    public static final class Picture {
        public final long id;
        public final PictureInfo info = new PictureInfo();
        public String mimeType, description;
        Picture(long id) { this.id = id; }
    }

    /** An analyzed audio file.  Changes are collected and written by save(); until then the reading methods show the file as it was opened. */
    public static final class AudioFile implements AutoCloseable {
        private Pointer handle;

        public AudioFile(String path) { this(path, null); }

        public AudioFile(String path, Config config) {
            PointerByReference out = new PointerByReference();
            call(err -> LIB.ag4_open(utf8(path), options(config), out, err));
            handle = out.getValue();
        }

        private AudioFile(Pointer handle) { this.handle = handle; }

        /** The handle for the functions of LIB. */
        public Pointer handle() {
            if (handle == null) throw new IllegalStateException("the file is closed");
            return handle;
        }

        @Override public void close() {
            Pointer h = handle;
            handle = null;
            if (h != null) LIB.ag4_close(h);
        }

        // ---- the file

        public Identity identity() {
            Identity result = new Identity();
            call(err -> LIB.ag4_get_identity(handle(), result, err));
            return result;
        }

        public AudioProperties audioProperties() {
            AudioProperties result = new AudioProperties();
            call(err -> LIB.ag4_get_audio_properties(handle(), result, err));
            return result;
        }

        /** What the analysis noticed, one line per entry. */
        public String diagnostics() { return text((b, n, needed, err) -> LIB.ag4_get_diagnostics(handle(), b, n, needed, err)); }

        /** A hash of the audio data alone, which stays the same when tags change (Ag4.DIGEST_MD5, DIGEST_SHA256, DIGEST_XXHASH3_128). */
        public byte[] audioDigest(int algorithm) {
            byte[] result = new byte[algorithm == Ag4.DIGEST_SHA256 ? 32 : 16];
            call(err -> LIB.ag4_audio_digest(handle(), algorithm, null, result, result.length, null, err));
            return result;
        }

        // ---- the general fields: the library finds the right tags

        /** The value of a field (Ag4.FIELD_TITLE, ...), null if the file has none. */
        public String getField(int field) { return text((b, n, needed, err) -> LIB.ag4_get_field(handle(), field, b, n, needed, err)); }

        /** All values of a field. */
        public List<String> getFieldValues(int field) {
            IntByReference count = new IntByReference();
            call(err -> LIB.ag4_get_field_count(handle(), field, count, err));
            List<String> result = new ArrayList<>();
            for (int i = 0; i < count.getValue(); i++) {
                int index = i;
                result.add(text((b, n, needed, err) -> LIB.ag4_get_field_value(handle(), field, index, b, n, needed, err)));
            }
            return result;
        }

        public void setField(int field, String value) { call(err -> LIB.ag4_set_field(handle(), field, utf8(value), err)); }
        public void removeField(int field) { call(err -> LIB.ag4_remove_field(handle(), field, err)); }

        /** The value a field will have after the save. */
        public String getEditedField(int field) { return text((b, n, needed, err) -> LIB.ag4_get_edited_field(handle(), field, b, n, needed, err)); }

        /** A field by its name, also one without a constant ("MOOD"). */
        public String getField(String name) { return text((b, n, needed, err) -> LIB.ag4_get_named_field(handle(), utf8(name), b, n, needed, err)); }
        public void setField(String name, String value) { call(err -> LIB.ag4_set_named_field(handle(), utf8(name), utf8(value), err)); }
        public void removeField(String name) { call(err -> LIB.ag4_remove_named_field(handle(), utf8(name), err)); }

        /** Gives the open file the rules of the general fields of a configuration. */
        public void setTagRules(Config config) { call(err -> LIB.ag4_set_tag_rules(handle(), config.handle(), err)); }

        // ---- single tags and their entries

        public List<Tag> tags() {
            List<Tag> result = new ArrayList<>();
            for (long id : ids((l, max, count, err) -> LIB.ag4_list_tags(handle(), l, max, count, err))) {
                Tag tag = new Tag(id);
                call(err -> LIB.ag4_get_tag_info(handle(), id, tag.info, err));
                result.add(tag);
            }
            return result;
        }

        /** Makes a new tag (Ag4.TAG_ID3V2_4, ...) and returns its ID. */
        public long addTag(int type) { return id((out, err) -> LIB.ag4_add_tag(handle(), type, out, err)); }
        public void removeTag(long tagId) { call(err -> LIB.ag4_remove_tag(handle(), tagId, err)); }
        public String getTagField(long tagId, int field) { return text((b, n, needed, err) -> LIB.ag4_get_tag_field(handle(), tagId, field, b, n, needed, err)); }
        public void setTagField(long tagId, int field, String value) { call(err -> LIB.ag4_set_tag_field(handle(), tagId, field, utf8(value), err)); }
        public void removeTagField(long tagId, int field) { call(err -> LIB.ag4_remove_tag_field(handle(), tagId, field, err)); }

        public List<Item> items(long tagId) { return items(ids((l, max, count, err) -> LIB.ag4_list_items(handle(), tagId, l, max, count, err))); }

        /** The entries inside an entry (chapters). */
        public List<Item> childItems(long itemId) { return items(ids((l, max, count, err) -> LIB.ag4_list_child_items(handle(), itemId, l, max, count, err))); }

        private List<Item> items(long[] ids) {
            List<Item> result = new ArrayList<>();
            for (long id : ids) {
                Item item = new Item(id);
                call(err -> LIB.ag4_get_item_info(handle(), id, item.info, err));
                item.key = itemString(id, Ag4.ITEM_KEY);
                item.description = itemString(id, Ag4.ITEM_DESCRIPTION);
                item.language = itemString(id, Ag4.ITEM_LANGUAGE);
                item.texts = new ArrayList<>();
                for (int i = 0; i < item.info.textCount; i++) {
                    int index = i;
                    item.texts.add(text((b, n, needed, err) -> LIB.ag4_get_item_text(handle(), id, index, b, n, needed, err)));
                }
                result.add(item);
            }
            return result;
        }

        private String itemString(long id, int which) { return text((b, n, needed, err) -> LIB.ag4_get_item_string(handle(), id, which, b, n, needed, err)); }
        public long getItemNumber(long itemId, int index) { return id((out, err) -> LIB.ag4_get_item_number(handle(), itemId, index, out, err)); }

        /** The bytes of an entry, read from the file. */
        public byte[] readItemValue(long itemId) { return bytes((b, n, needed, err) -> LIB.ag4_read_item_value(handle(), itemId, null, b, n, needed, null, err)); }

        /** Changes or makes the entry with this key ("TPE4"; "TXXX" with a description) and returns its ID.  description and language may be null. */
        public long setItemText(long tagId, String key, String value, String description, String language) {
            return id((out, err) -> LIB.ag4_set_item_text(handle(), tagId, utf8(key), utf8(description), utf8(language), utf8(value), out, err));
        }

        public long setItemBytes(long tagId, String key, byte[] value, String description) {
            return id((out, err) -> LIB.ag4_set_item_bytes(handle(), tagId, utf8(key), utf8(description), value, value.length, out, err));
        }

        public void appendItemText(long itemId, String value) { call(err -> LIB.ag4_append_item_text(handle(), itemId, utf8(value), err)); }
        public void replaceItemText(long itemId, String value) { call(err -> LIB.ag4_replace_item_text(handle(), itemId, utf8(value), err)); }
        public void removeItem(long itemId) { call(err -> LIB.ag4_remove_item(handle(), itemId, err)); }

        // ---- pictures

        public List<Picture> pictures() {
            List<Picture> result = new ArrayList<>();
            for (long id : ids((l, max, count, err) -> LIB.ag4_list_pictures(handle(), l, max, count, err))) {
                Picture p = new Picture(id);
                call(err -> LIB.ag4_get_picture_info(handle(), id, p.info, err));
                p.mimeType = text((b, n, needed, err) -> LIB.ag4_get_picture_string(handle(), id, Ag4.PICTURE_TEXT_MIME, b, n, needed, err));
                p.description = text((b, n, needed, err) -> LIB.ag4_get_picture_string(handle(), id, Ag4.PICTURE_TEXT_DESCRIPTION, b, n, needed, err));
                result.add(p);
            }
            return result;
        }

        /** The bytes of the image, read from the file. */
        public byte[] readPicture(long pictureId) { return bytes((b, n, needed, err) -> LIB.ag4_read_picture(handle(), pictureId, null, b, n, needed, err)); }

        /** Adds a picture to a tag; the bytes are stored as they are.  type: Ag4.PICTURE_FRONT_COVER, ...; description may be null. */
        public long addPicture(long tagId, int type, byte[] image, String description) {
            return id((out, err) -> LIB.ag4_add_picture(handle(), tagId, type, utf8(description), image, image.length, out, err));
        }

        public void removePicture(long pictureId) { call(err -> LIB.ag4_remove_picture(handle(), pictureId, err)); }

        // ---- saving

        public boolean hasChanges() {
            IntByReference changed = new IntByReference();
            check(LIB.ag4_has_changes(handle(), changed), null);
            return changed.getValue() != 0;
        }

        public void discardChanges() { call(err -> LIB.ag4_discard_changes(handle(), err)); }

        /** Writes the changes.  The audio data stay as they are.  Afterwards the IDs of tags, items and pictures are new. */
        public SaveReport save() { return save(null); }

        public SaveReport save(Config config) {
            SaveReport report = new SaveReport();
            call(err -> LIB.ag4_save_changes(handle(), options(config), report, err));
            return report;
        }

        /** The warnings and infos of the last save, one per line. */
        public String saveMessages() { return text((b, n, needed, err) -> LIB.ag4_get_save_messages(handle(), b, n, needed, err)); }
    }

    // ---- helpers

    private interface Call { int run(PointerByReference err); }
    private interface IdCall { int run(LongByReference out, PointerByReference err); }
    private interface BufferCall { int run(byte[] buffer, int size, IntByReference needed, PointerByReference err); }
    private interface ListCall { int run(long[] ids, int max, IntByReference count, PointerByReference err); }

    private static byte[] utf8(String text) {
        if (text == null) return null;
        if (text.indexOf('\0') >= 0) throw new IllegalArgumentException("a text for AudioGenie4 cannot hold a zero character");
        return (text + "\0").getBytes(StandardCharsets.UTF_8);
    }

    private static CallOptions options(Config config) {
        if (config == null) return null;
        CallOptions options = new CallOptions();
        options.config = config.handle();
        return options;
    }

    /** Keeps memory that only native code uses from being freed before this point. */
    private static void keepAlive(Memory[] texts, Object other) {
        long total = other == null ? 0 : 1;
        for (Memory m : texts) total += m.size();
        if (total < 0) throw new IllegalStateException();
    }

    private static List<String> call(Call call) {
        PointerByReference err = new PointerByReference();
        int status = call.run(err);
        return check(status, err.getValue());
    }

    private static long id(IdCall call) {
        LongByReference out = new LongByReference();
        call(err -> call.run(out, err));
        return out.getValue();
    }

    /** Frees the error object, throws for an error and returns the warnings otherwise. */
    private static List<String> check(int status, Pointer err) {
        String message = "";
        long position = -1;
        List<String> warnings = new ArrayList<>();
        if (err != null) {
            try {
                ErrorInfo info = new ErrorInfo();
                if (LIB.ag4_error_get(err, info) >= 0) position = info.filePosition;
                message = errorText((b, n, needed, unused) -> LIB.ag4_error_message(err, b, n, needed));
                for (int i = 0; i < info.warningCount; i++) {
                    int index = i;
                    warnings.add(errorText((b, n, needed, unused) -> LIB.ag4_error_warning(err, index, b, n, needed)));
                }
            } finally {
                LIB.ag4_error_free(err);
            }
        }
        if (status < 0) throw new AudioGenieException(status, statusName(status) + (message.isEmpty() ? "" : ": " + message), position);
        return warnings;
    }

    private static String errorText(BufferCall call) {
        IntByReference needed = new IntByReference();
        if (call.run(null, 0, needed, null) < 0 || needed.getValue() < 1) return "";
        byte[] buffer = new byte[needed.getValue()];
        return call.run(buffer, buffer.length, needed, null) < 0 ? "" : new String(buffer, 0, buffer.length - 1, StandardCharsets.UTF_8);
    }

    /** A text; null when there is none (AG4_NOT_FOUND). */
    private static String text(BufferCall call) {
        byte[] buffer = new byte[256];
        IntByReference needed = new IntByReference();
        PointerByReference err = new PointerByReference();
        int status = call.run(buffer, buffer.length, needed, err);
        if (status == Ag4.BUFFER_TOO_SMALL) {
            LIB.ag4_error_free(err.getValue());
            err.setValue(null);
            buffer = new byte[needed.getValue()];
            status = call.run(buffer, buffer.length, needed, err);
        }
        if (status == Ag4.NOT_FOUND) {
            LIB.ag4_error_free(err.getValue());
            return null;
        }
        check(status, err.getValue());
        return new String(buffer, 0, needed.getValue() - 1, StandardCharsets.UTF_8);
    }

    private static byte[] bytes(BufferCall call) {
        IntByReference needed = new IntByReference();
        call(err -> call.run(null, 0, needed, err));
        byte[] buffer = new byte[needed.getValue()];
        if (buffer.length > 0) call(err -> call.run(buffer, buffer.length, needed, err));
        return buffer;
    }

    private static long[] ids(ListCall call) {
        IntByReference count = new IntByReference();
        call(err -> call.run(null, 0, count, err));
        long[] ids = new long[count.getValue()];
        if (ids.length > 0) call(err -> call.run(ids, ids.length, count, err));
        return ids;
    }
}
