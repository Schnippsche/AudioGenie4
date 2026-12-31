/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* AudioGenie4 - public C API.  Valid C11 and C++.  See docs/concept/AudioGenie4-Concept.md, chapter 10. */
#ifndef AG4_H
#define AG4_H

#include <stdint.h>

/* Calling convention: __stdcall on 32-bit Windows (VB6, XProfan), the platform default elsewhere.
   Every export and every callback type is declared with AG4_CALL. */
#if defined(_WIN32) && !defined(_WIN64)
#  define AG4_CALL __stdcall
#else
#  define AG4_CALL
#endif

/* Export macro.  AG4_STATIC: static library or tests.  AG4_EXPORTS_BY_DEF: the export names come from src/abi/ag4.def. */
#if defined(_WIN32)
#  if defined(AG4_STATIC) || defined(AG4_EXPORTS_BY_DEF)
#    define AG4_API
#  elif defined(AG4_BUILDING)
#    define AG4_API __declspec(dllexport)
#  else
#    define AG4_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__)
#  define AG4_API __attribute__((visibility("default")))
#else
#  define AG4_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- status codes --------------------------------------------------------------------------------------------------- */

typedef int32_t ag4_status;

/* 0 is success; positive values are "succeeded with warnings" (details in the error object); negative values are errors.
   The numbers are part of the ABI and never change; new codes are only appended to a group. */
enum {
    AG4_OK = 0,
    AG4_OK_WITH_WARNINGS = 1,

    /* input */
    AG4_NOT_FOUND = -100,
    AG4_ACCESS_DENIED = -101,
    AG4_SHARING_VIOLATION = -102,
    AG4_LOCKED = -103,
    AG4_FILE_CHANGED = -104,
    AG4_NOT_REGULAR_FILE = -105,
    AG4_UNSUPPORTED_FORMAT = -106,
    AG4_INVALID_STRUCTURE = -107,
    AG4_TRUNCATED = -108,
    AG4_UNSUPPORTED = -109,          /* external data references, a type of file or tag that is not written */
    AG4_ENCRYPTED = -110,
    AG4_LIMIT_EXCEEDED = -111,
    AG4_WORK_BUDGET_EXCEEDED = -112,
    AG4_LINK_REFUSED = -113,
    AG4_IO_ERROR = -114,

    /* writing */
    AG4_DISK_FULL = -200,
    AG4_QUOTA_EXCEEDED = -201,
    AG4_WRITE_FAILED = -202,
    AG4_DIRECTORY_NOT_WRITABLE = -203,
    AG4_READ_ONLY_FILE = -204,
    AG4_HARD_LINKED = -205,
    AG4_REPLACE_FAILED = -206,       /* the original is unchanged */
    AG4_REPLACE_INCOMPLETE = -207,   /* recovery needed (ag4_recover) */
    AG4_NEEDS_REBUILD = -208,
    AG4_VERIFICATION_FAILED = -209,
    AG4_VALUE_TOO_LARGE = -210,
    AG4_VALUE_NOT_REPRESENTABLE = -211,

    /* usage */
    AG4_INVALID_ARGUMENT = -300,
    AG4_BUFFER_TOO_SMALL = -301,
    AG4_WRONG_STATE = -302,
    AG4_BUSY = -303,
    AG4_CANCELLED = -304,
    AG4_TIMEOUT = -305,
    AG4_OUT_OF_MEMORY = -306,
    AG4_NOT_AVAILABLE = -307,        /* a capability that this build or system lacks */
    AG4_ALREADY_EXISTS = -308,       /* the place is taken: a picture with this description or of this cover key is in the tag (ag4_add_picture) */

    /* internal */
    AG4_INTERNAL = -900              /* a bug of the library; the original file is unchanged */
};

#define AG4_FAILED(status) ((status) < 0)
#define AG4_SUCCEEDED(status) ((status) >= 0)

/* The name of a status ("NotFound"), a static string; "Unknown" for a value that is not assigned. */
AG4_API const char *AG4_CALL ag4_status_name(ag4_status status);

/* ---- error objects -------------------------------------------------------------------------------------------------- */

/* Created by a failing (or warning) call when the caller passes an `ag4_error **`; freed with ag4_error_free.
   There is no "last error" on a handle or in a thread. */
typedef struct ag4_error ag4_error;

typedef struct {
    int32_t struct_size;     /* set by the caller to sizeof(ag4_error_info) */
    int32_t status;
    int64_t file_position;   /* -1 if there is none */
    int32_t warning_count;
    int32_t reserved;
} ag4_error_info;

AG4_API ag4_status AG4_CALL ag4_error_get(const ag4_error *e, ag4_error_info *out);
/* The string functions follow the size-query protocol: `needed` receives the length plus the terminating NUL; buf == NULL is a size
   query; a buffer that is too small gives AG4_BUFFER_TOO_SMALL and is left untouched. */
AG4_API ag4_status AG4_CALL ag4_error_message(const ag4_error *e, char *buf, int32_t buf_size, int32_t *needed);
AG4_API ag4_status AG4_CALL ag4_error_structure_path(const ag4_error *e, char *buf, int32_t buf_size, int32_t *needed);
AG4_API ag4_status AG4_CALL ag4_error_warning(const ag4_error *e, int32_t index, char *buf, int32_t buf_size, int32_t *needed);
AG4_API void AG4_CALL ag4_error_free(ag4_error *e);

/* ---- version -------------------------------------------------------------------------------------------------------- */

/* Library version as major*10000 + minor*100 + patch (0.1.0 is 100). */
AG4_API int32_t AG4_CALL ag4_version(void);
/* Incremented only on an incompatible change, which comes with a new major version and a new library name. */
AG4_API int32_t AG4_CALL ag4_abi_version(void);

/* ---- capabilities --------------------------------------------------------------------------------------------------- */

enum {
    AG4_CAP_OFD_LOCKS = 1,       /* open file description locks are used (Linux) */
    AG4_CAP_BLOCK_CLONING = 2    /* block cloning was detected on this system */
};

typedef struct {
    int32_t struct_size;         /* set by the caller to sizeof(ag4_capabilities_info) */
    int32_t flags;               /* AG4_CAP_* */
    int32_t formats;             /* AG4_CAP_FORMAT_*: the containers that have a reader */
    int32_t reserved;
} ag4_capabilities_info;

/* The bits of ag4_capabilities_info.formats; a reader that is added gets the next bit. */
enum {
    AG4_CAP_FORMAT_MPEG_AUDIO = 1,
    /* a bit is reported once its reader exists */
    AG4_CAP_FORMAT_WAV = 2,
    AG4_CAP_FORMAT_RF64 = 4,
    AG4_CAP_FORMAT_RIFX = 8,
    AG4_CAP_FORMAT_AIFF = 16,
    AG4_CAP_FORMAT_BW64 = 32,
    AG4_CAP_FORMAT_FLAC = 64,
    AG4_CAP_FORMAT_MP4 = 128,
    AG4_CAP_FORMAT_ASF = 256,
    AG4_CAP_FORMAT_MONKEYS_AUDIO = 512,
    AG4_CAP_FORMAT_WAVPACK = 1024,
    AG4_CAP_FORMAT_OGG = 2048,
    AG4_CAP_FORMAT_AAC = 4096,    /* raw AAC: ADTS and ADIF (M2.6h) */
    AG4_CAP_FORMAT_TTA = 8192,    /* True Audio, TTA1 */
    AG4_CAP_FORMAT_MUSEPACK = 16384   /* Musepack, stream versions 7 and 8 */
};

AG4_API ag4_status AG4_CALL ag4_capabilities(ag4_capabilities_info *out);

/* ---- custom I/O (concept 10.3) -------------------------------------------------------------------------------------- */

/* Lets an application analyze memory buffers and its own streams.  Both callbacks must be callable from several threads at once
   (or the application uses the handle from one thread only).  Callbacks never throw; they return a negative ag4_status on failure.
   Version 1 is read only; the replacement callbacks needed for saving are appended later and recognized by struct_size. */
typedef struct {
    int32_t struct_size;            /* set by the caller to sizeof(ag4_io) */
    int32_t reserved;               /* 0 */
    void *user;                     /* passed to every callback */
    /* The total size of the stream in bytes.  Called once.  Returns AG4_OK or a negative status. */
    ag4_status (AG4_CALL *size)(void *user, int64_t *out_size);
    /* Reads up to `length` bytes at `offset`.  Returns the number of bytes read (0 at or behind the end) or a negative status.  It may
       return fewer bytes than asked only at the end of the stream; it must never return more than `length`. */
    int32_t (AG4_CALL *read_at)(void *user, int64_t offset, uint8_t *buf, int32_t length);
    const char *extension_hint;     /* optional, UTF-8, for example ".mp3" (concept 10.4); NULL = none */
} ag4_io;

/* ---- configuration: option identifiers and values (concept chapter 5.3) -------------------------------------------------- */

/* Option identifiers.  The numbers are part of the ABI. */
enum {
    /* work budgets and limits */
    AG4_OPT_MAX_TAG_SIZE = 100,
    AG4_OPT_MAX_PICTURE_SIZE = 101,
    AG4_OPT_MAX_PICTURES_PER_FILE = 102,
    AG4_OPT_MAX_TAGS_PER_FILE = 103,
    AG4_OPT_MAX_ITEMS_PER_TAG = 104,
    AG4_OPT_MAX_DECOMPRESSED_PER_TAG = 105,
    AG4_OPT_MAX_NESTING_DEPTH = 106,
    AG4_OPT_MAX_CHAPTER_NODES = 107,
    AG4_OPT_MAX_MEMORY_PER_HANDLE = 108,
    AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE = 109,
    AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS = 110,
    AG4_OPT_MAX_MP4_SAMPLE_RANGES = 111,
    AG4_OPT_MAX_OGG_PAGES = 112,
    AG4_OPT_CANCEL_AFTER_MS = 113,
    /* links */
    AG4_OPT_LINKS = 200,
    AG4_OPT_MAX_LINKED_FILE_SIZE = 201,
    AG4_OPT_LINK_BASE_DIRECTORY = 202,       /* string */
    /* reading */
    AG4_OPT_TEXT_FALLBACK = 300,
    AG4_OPT_EXACT_FRAME_SCAN = 301,
    /* writing */
    AG4_OPT_WRITE = 400,
    AG4_OPT_SECONDARY_TAGS = 401,
    AG4_OPT_ID3V2_VERSION = 402,
    AG4_OPT_ID3V2_ENCODING = 403,
    AG4_OPT_PADDING_ID3V2 = 404,
    AG4_OPT_PADDING_MP4 = 405,
    AG4_OPT_PADDING_FLAC = 406,
    AG4_OPT_PADDING_ASF = 407,
    AG4_OPT_PADDING_OPUS_TAGS = 408,
    AG4_OPT_MAX_PADDING = 409,
    AG4_OPT_VERIFY = 410,
    AG4_OPT_SYNC_TO_DISK = 411,
    AG4_OPT_KEEP_MODIFICATION_TIME = 412,
    AG4_OPT_ALLOW_BREAKING_HARD_LINKS = 413,
    AG4_OPT_LOCK_TIMEOUT_MS = 414,
    AG4_OPT_ALIGN_FOR_BLOCK_CLONING = 415,
    AG4_OPT_PADDING_RIFF = 416,
    /* performance */
    AG4_OPT_READ_BLOCK_SIZE = 500,
    AG4_OPT_COPY_BLOCK_SIZE = 501,
    AG4_OPT_USE_BLOCK_CLONING = 502,
    AG4_OPT_BATCH_THREADS = 503,
    /* digest and logging */
    AG4_OPT_DIGEST_ALGORITHM = 600,
    AG4_OPT_LOG_LEVEL = 601,
    /* the rules of the general fields per format group (strings, see "the rules of the general fields" below) */
    AG4_OPT_TAGS_MP3_READ = 700, AG4_OPT_TAGS_MP3_WRITE = 701, AG4_OPT_TAGS_MP3_REMOVE = 702,
    AG4_OPT_TAGS_AAC_READ = 710, AG4_OPT_TAGS_AAC_WRITE = 711, AG4_OPT_TAGS_AAC_REMOVE = 712,
    AG4_OPT_TAGS_APE_READ = 720, AG4_OPT_TAGS_APE_WRITE = 721, AG4_OPT_TAGS_APE_REMOVE = 722,
    AG4_OPT_TAGS_WAVPACK_READ = 730, AG4_OPT_TAGS_WAVPACK_WRITE = 731, AG4_OPT_TAGS_WAVPACK_REMOVE = 732,
    AG4_OPT_TAGS_FLAC_READ = 740, AG4_OPT_TAGS_FLAC_WRITE = 741, AG4_OPT_TAGS_FLAC_REMOVE = 742,
    AG4_OPT_TAGS_OGG_READ = 750, AG4_OPT_TAGS_OGG_WRITE = 751, AG4_OPT_TAGS_OGG_REMOVE = 752,
    AG4_OPT_TAGS_WAV_READ = 760, AG4_OPT_TAGS_WAV_WRITE = 761, AG4_OPT_TAGS_WAV_REMOVE = 762,
    AG4_OPT_TAGS_AIFF_READ = 770, AG4_OPT_TAGS_AIFF_WRITE = 771, AG4_OPT_TAGS_AIFF_REMOVE = 772,
    AG4_OPT_TAGS_MP4_READ = 780, AG4_OPT_TAGS_MP4_WRITE = 781, AG4_OPT_TAGS_MP4_REMOVE = 782,
    AG4_OPT_TAGS_ASF_READ = 790, AG4_OPT_TAGS_ASF_WRITE = 791, AG4_OPT_TAGS_ASF_REMOVE = 792,
    AG4_OPT_TAGS_TTA_READ = 800, AG4_OPT_TAGS_TTA_WRITE = 801, AG4_OPT_TAGS_TTA_REMOVE = 802,
    AG4_OPT_TAGS_MUSEPACK_READ = 810, AG4_OPT_TAGS_MUSEPACK_WRITE = 811, AG4_OPT_TAGS_MUSEPACK_REMOVE = 812
};

/* Values of the enum options (set with ag4_config_set_int).  Boolean options take 0 or 1. */
enum {
    AG4_LINKS_OFF = 1, AG4_LINKS_LOCAL_FILES = 2, AG4_LINKS_ANY = 3,
    AG4_TEXT_FALLBACK_WINDOWS1252 = 1, AG4_TEXT_FALLBACK_LATIN1 = 2, AG4_TEXT_FALLBACK_UTF8_STRICT = 3,
    AG4_WRITE_AUTO = 1, AG4_WRITE_ALWAYS_REBUILD = 2, AG4_WRITE_IN_PLACE_ONLY = 3,
    AG4_SECONDARY_SYNC_EXISTING = 1, AG4_SECONDARY_LEAVE = 2, AG4_SECONDARY_REMOVE = 3,
    AG4_ID3V2_LATIN1 = 1, AG4_ID3V2_UTF16 = 2, AG4_ID3V2_UTF16BE = 3, AG4_ID3V2_UTF8 = 4,
    AG4_VERIFY_FULL = 1, AG4_VERIFY_STRUCTURE = 2,
    AG4_DIGEST_FROM_CONFIG = 0, AG4_DIGEST_MD5 = 1, AG4_DIGEST_SHA256 = 2, AG4_DIGEST_XXHASH3_128 = 3,
    AG4_LOG_OFF = 0, AG4_LOG_ERROR = 1, AG4_LOG_WARNING = 2, AG4_LOG_INFO = 3, AG4_LOG_DEBUG = 4
};

/* Log callback (set with ag4_config_set_log_callback); level is one of AG4_LOG_*, the message is UTF-8. */
typedef void (AG4_CALL *ag4_log_fn)(void *user, int32_t level, const char *message_utf8);

typedef struct ag4_config ag4_config;

/* The rules of the general fields: from which tags ag4_get_field reads, into which ag4_set_field and ag4_remove_field write, and which go in such a save.  Three options per
   format group (AG4_OPT_TAGS_<group>_READ, _WRITE, _REMOVE), each a list as text; the keys of the text format are "Mp3.Read" and so on:
     Mp3.Read   = Id3v2, Ape, Id3v1               the first tag of the list that has a value for the field gives it; a tag that is not listed is not asked
     Mp3.Write  = Id3v2:create, Id3v1:existing    every tag of the list is written that has a place for the field; a missing one is made with "create", with "fallback" only
                                                  when the file holds no other tag of the list; "existing" is the mode without a word
     Mp3.Remove = Ape                             removed as a whole in a save that writes a general field; the general fields only it holds move into the written tags
   "" (the default) are the rules AG4 has by itself, "None" is a list without a tag.  The tags: Id3v2, Ape, Id3v1 and Lyrics3 (not written) in every group; VorbisComment (Flac, Ogg);
   Info, Id3v2Chunk and, to remove only, Bext, Cart, Disp (Wav); AiffText, Id3v2Chunk (Aiff); Ilst, Mdta, Udta, Gpp3, Id3v2Box (Mp4); AsfContent, AsfExtended, AsfMetadata, AsfLibrary
   (Asf); to read only, StreamGain, the gain in the stream (Musepack).  AG4_INVALID_ARGUMENT for an unknown or repeated name and for a tag in Write and Remove of one group; ag4_config_load checks the latter behind the last line.
   One field can have a list of its own (Read and Write), and a map says which entry of a kind of tag a field is; both are lines of the text alone (ag4_config_load, ag4_config_save):
     Mp3.Write.Comment = Id3v2:create             the tags of this field; one that is not listed is not touched for it
     Map.Id3v2.AlbumArtist = TPE2, TXXX:ALBUMARTIST   read from the first entry that has a value, written into the first the tag can hold, removed from all; "Default" is what
                                                  AG4 does by itself; the other entries hold plain text
     Maps =                                       takes all lines of both kinds away; an empty line that of one field
   The kinds of tag: Id3v2, Ape, Id3v1, VorbisComment, Info, AiffText, Ilst, Mdta, Udta, Gpp3, Asf.  The calls for a field of one tag go by the map too.
   An ag4_config is so a profile: an application keeps as many as it likes, as objects or as text, and switches an open handle with ag4_set_tag_rules. */

/* Configuration object (concept 5.3).  Every object has its own mutex; it may be shared by threads.  ag4_open copies it. */
AG4_API ag4_status AG4_CALL ag4_config_create(ag4_config **out, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_set_int(ag4_config *config, int32_t option, int64_t value, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_set_string(ag4_config *config, int32_t option, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_get_int(const ag4_config *config, int32_t option, int64_t *value, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_get_string(const ag4_config *config, int32_t option, char *buf, int32_t buf_size,
                                                  int32_t *needed, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_set_log_callback(ag4_config *config, ag4_log_fn fn, void *user, ag4_error **err);
/* Applies `key = value` lines (UTF-8; length < 0: NUL-terminated).  All or nothing.  Unknown keys: AG4_OK_WITH_WARNINGS. */
AG4_API ag4_status AG4_CALL ag4_config_load(ag4_config *config, const char *text_utf8, int32_t length, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_save(const ag4_config *config, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_config_free(ag4_config *config);

/* ---- identification (concept 5.1 and 10.4) --------------------------------------------------------------------------------- */

/* The container (file format) of a file.  Values are stable; new ones are only appended; unknown values mean "unknown". */
enum {
    AG4_CONTAINER_UNKNOWN = 0,
    AG4_CONTAINER_MPEG_AUDIO = 1,     /* MP1, MP2, MP3 */
    AG4_CONTAINER_MP4 = 2,
    AG4_CONTAINER_FLAC = 3,
    AG4_CONTAINER_OGG = 4,
    AG4_CONTAINER_WAV = 5,
    AG4_CONTAINER_RF64 = 6,
    AG4_CONTAINER_RIFX = 7,
    AG4_CONTAINER_ASF = 8,
    AG4_CONTAINER_MONKEYS_AUDIO = 9,
    AG4_CONTAINER_WAVPACK = 10,
    AG4_CONTAINER_TTA = 11,
    AG4_CONTAINER_MUSEPACK = 12,
    AG4_CONTAINER_AAC_ADTS = 13,
    AG4_CONTAINER_AAC_ADIF = 14,
    AG4_CONTAINER_AIFF = 15,          /* AIFF and AIFF-C; raw codec id = the AIFF-C compression type as a big-endian fourcc, 0 for
                                         plain AIFF; version 1 AIFF, 2 AIFF-C */
    AG4_CONTAINER_BW64 = 16           /* ITU-R BS.2088, the successor of RF64 */
};

/* The audio codec.  AG4_CODEC_OTHER: see the raw codec id (WAV format tag, MP4 sample entry, ASF codec id). */
enum {
    AG4_CODEC_UNKNOWN = 0,
    AG4_CODEC_OTHER = 1,
    AG4_CODEC_MP1 = 2,
    AG4_CODEC_MP2 = 3,
    AG4_CODEC_MP3 = 4,
    AG4_CODEC_AAC = 5,
    AG4_CODEC_ALAC = 6,
    AG4_CODEC_FLAC = 7,
    AG4_CODEC_VORBIS = 8,
    AG4_CODEC_OPUS = 9,
    AG4_CODEC_PCM = 10,
    AG4_CODEC_PCM_FLOAT = 11,
    AG4_CODEC_ALAW = 12,
    AG4_CODEC_MULAW = 13,
    AG4_CODEC_ADPCM = 14,
    AG4_CODEC_AC3 = 15,
    AG4_CODEC_WMA = 16,
    AG4_CODEC_WMA_PRO = 17,
    AG4_CODEC_WMA_LOSSLESS = 18,
    AG4_CODEC_APE = 19,
    AG4_CODEC_WAVPACK = 20,
    AG4_CODEC_TTA = 21,
    AG4_CODEC_MUSEPACK = 22,
    AG4_CODEC_EAC3 = 23,
    AG4_CODEC_SPEEX = 24              /* Speex in Ogg (M2.6g) */
};

/* The channel mode as coded (MPEG audio); the speaker layout is a separate mask. */
enum {
    AG4_CHANNEL_MODE_UNKNOWN = 0,
    AG4_CHANNEL_MODE_MONO = 1,
    AG4_CHANNEL_MODE_STEREO = 2,
    AG4_CHANNEL_MODE_JOINT_STEREO = 3,
    AG4_CHANNEL_MODE_DUAL_CHANNEL = 4,
    AG4_CHANNEL_MODE_MULTICHANNEL = 5
};

/* The type of a tag. */
enum {
    AG4_TAG_NONE = 0,
    AG4_TAG_ID3V1 = 1,
    AG4_TAG_ID3V2_2 = 2,
    AG4_TAG_ID3V2_3 = 3,
    AG4_TAG_ID3V2_4 = 4,
    AG4_TAG_APE1 = 5,
    AG4_TAG_APE2 = 6,
    AG4_TAG_LYRICS3V1 = 7,
    AG4_TAG_LYRICS3V2 = 8,
    AG4_TAG_VORBIS_COMMENT = 9,
    AG4_TAG_MP4_ILST = 10,
    AG4_TAG_ASF_CONTENT = 11,
    AG4_TAG_ASF_EXTENDED = 12,
    AG4_TAG_ASF_METADATA_LIBRARY = 13,
    AG4_TAG_RIFF_INFO = 14,
    AG4_TAG_RIFF_BEXT = 15,
    AG4_TAG_RIFF_CART = 16,
    AG4_TAG_RIFF_DISP = 17,
    AG4_TAG_ID3V2_IN_CONTAINER = 18,  /* the 'id3 ' chunk of WAV/RIFF, 'ID3 ' chunks of AIFF style */
    AG4_TAG_AIFF_TEXT = 19,           /* AIFF: NAME, AUTH, "(c) ", ANNO and the comments of COMT, one tag instance per run of adjacent text chunks */
    AG4_TAG_FLAC_PICTURES = 20,       /* FLAC: the PICTURE metadata blocks, one item each (they belong to no tag in RFC 9639; the instance
                                         lets the picture API address them) */
    AG4_TAG_MP4_MDTA = 21,            /* MP4/QuickTime: the `mdta` metadata (keys + ilst), items keyed by reverse-DNS names */
    AG4_TAG_MP4_UDTA = 22,            /* QuickTime user data: the text items of `udta` (the (c) atoms) */
    AG4_TAG_3GPP_ASSET = 23,          /* 3GPP asset boxes of `udta` (titl, dscp, cprt, perf, ...) */
    AG4_TAG_MP4_CHAPTERS = 24,        /* MP4 chapters (Nero `chpl`, the chapter track): Chapter items, one instance per source */
    AG4_TAG_ASF_METADATA = 25,        /* ASF: the Metadata Object (stream-bound attributes with 32-bit lengths; AG4_TAG_ASF_CONTENT is the Content
                                         Description Object, _EXTENDED the Extended Content Description Object, _METADATA_LIBRARY the Metadata Library Object) */
    AG4_TAG_MUSEPACK_CHAPTERS = 26,   /* Musepack, stream version 8: the chapters of the stream, Chapter items with the fields of each as children; read only, every save keeps them */
    AG4_TAG_MUSEPACK_GAIN = 27        /* Musepack: the ReplayGain values of the stream itself, as text items; read only, the last source of AG4_FIELD_REPLAYGAIN_TRACK and _ALBUM */
};

/* Where a tag lies in the file. */
enum {
    AG4_TAG_POSITION_UNKNOWN = 0,
    AG4_TAG_POSITION_START = 1,
    AG4_TAG_POSITION_END = 2,
    AG4_TAG_POSITION_INSIDE = 3
};

/* The general fields (concept 9), mapped per tag type. */
enum {
    AG4_FIELD_NONE = 0,
    AG4_FIELD_TITLE = 1,
    AG4_FIELD_ARTIST = 2,
    AG4_FIELD_ALBUM = 3,
    AG4_FIELD_ALBUM_ARTIST = 4,
    AG4_FIELD_COMPOSER = 5,
    AG4_FIELD_GENRE = 6,
    AG4_FIELD_YEAR = 7,
    AG4_FIELD_DATE = 8,
    AG4_FIELD_TRACK = 9,
    AG4_FIELD_TRACK_TOTAL = 10,
    AG4_FIELD_DISC = 11,
    AG4_FIELD_DISC_TOTAL = 12,
    AG4_FIELD_COMMENT = 13,
    AG4_FIELD_LYRICS = 14,
    AG4_FIELD_COPYRIGHT = 15,
    AG4_FIELD_ENCODER = 16,
    AG4_FIELD_BPM = 17,
    AG4_FIELD_ISRC = 18,
    AG4_FIELD_COMPILATION = 19,
    AG4_FIELD_RATING = 20, /* as it stands in the tag, no conversion: the scale is the matter of the program.  ID3v2: the byte of POPM, "0" to "255" (another value is AG4_VALUE_NOT_REPRESENTABLE); APE and Vorbis comment: any text */
    AG4_FIELD_REPLAYGAIN_TRACK = 21,
    AG4_FIELD_REPLAYGAIN_ALBUM = 22 /* in an Opus stream both are read from and written as R128_TRACK_GAIN and R128_ALBUM_GAIN (RFC 7845), converted to dB against -18 LUFS */
};

/* The picture types of ID3v2, FLAC and ASF (0 to 20). */
enum {
    AG4_PICTURE_OTHER = 0,
    AG4_PICTURE_FILE_ICON_32 = 1,
    AG4_PICTURE_OTHER_FILE_ICON = 2,
    AG4_PICTURE_FRONT_COVER = 3,
    AG4_PICTURE_BACK_COVER = 4,
    AG4_PICTURE_LEAFLET = 5,
    AG4_PICTURE_MEDIA = 6,
    AG4_PICTURE_LEAD_ARTIST = 7,
    AG4_PICTURE_ARTIST = 8,
    AG4_PICTURE_CONDUCTOR = 9,
    AG4_PICTURE_BAND = 10,
    AG4_PICTURE_COMPOSER = 11,
    AG4_PICTURE_LYRICIST = 12,
    AG4_PICTURE_RECORDING_LOCATION = 13,
    AG4_PICTURE_DURING_RECORDING = 14,
    AG4_PICTURE_DURING_PERFORMANCE = 15,
    AG4_PICTURE_SCREEN_CAPTURE = 16,
    AG4_PICTURE_BRIGHT_FISH = 17,
    AG4_PICTURE_ILLUSTRATION = 18,
    AG4_PICTURE_BAND_LOGO = 19,
    AG4_PICTURE_PUBLISHER_LOGO = 20
};

/* The format of a picture, detected from its bytes; LINK: a picture that is a reference (MIME type "-->"). */
enum {
    AG4_IMAGE_UNKNOWN = 0,
    AG4_IMAGE_JPEG = 1,
    AG4_IMAGE_PNG = 2,
    AG4_IMAGE_GIF = 3,
    AG4_IMAGE_BMP = 4,
    AG4_IMAGE_TIFF = 5,
    AG4_IMAGE_WEBP = 6,
    AG4_IMAGE_AVIF = 7,
    AG4_IMAGE_HEIF = 8,
    AG4_IMAGE_LINK = 9
};

/* What a file is, from its signatures (ag4_probe) or from its analysis. */
typedef struct {
    int32_t struct_size;     /* set by the caller to sizeof(ag4_identity) */
    int32_t container;       /* AG4_CONTAINER_* */
    int32_t codec;           /* AG4_CODEC_* */
    int32_t confidence;      /* 0 to 100 */
    int32_t raw_codec_id;    /* the codec id of the container where there is one (WAV format tag, MP4 sample entry fourcc big-endian, ...), else 0 */
    int32_t version;         /* MPEG audio: 10 (MPEG 1), 20 (MPEG 2), 25 (MPEG 2.5); MP4: the major brand (fourcc big-endian, 0 without ftyp);
                                Monkey's Audio: the version x 1000 (3990 = 3.99; from the analysis); WavPack: the stream version (0x402 to 0x410);
                                AAC: 20 (MPEG-2 AAC: the ADTS ID bit 1, and ADIF) or 40 (MPEG-4 AAC: the ID bit 0; from the analysis);
                                0 where a format has none */
    int32_t layer;           /* MPEG audio: 1 to 3; 0 where a format has none */
    int32_t profile;         /* MP4 `mp4a`: the MPEG-4 audio object type (2 AAC LC, 5 SBR, 29 PS, ...); Monkey's Audio: the compression level
                                (1000 fast, 2000 normal, 3000 high, 4000 extra high, 5000 insane; from the analysis); WavPack: 1 lossless or
                                2 hybrid, plus 0x10 floating point and 0x20 DSD (from the analysis); AAC: the audio object type (1 Main, 2 LC,
                                3 SSR, 4 LTP; from the analysis); 0 elsewhere */
} ag4_identity;

/* ---- handles (concept chapter 4) ------------------------------------------------------------------------------------------ */

typedef struct ag4_file ag4_file;

/* The state of a handle (ag4_get_state). */
enum {
    AG4_STATE_ANALYZED = 1,   /* the model is valid, no changes */
    AG4_STATE_MODIFIED = 2,   /* changes are waiting to be saved */
    AG4_STATE_SAVING = 3,     /* a save runs */
    AG4_STATE_INVALID = 4     /* the file changed on disk or a save failed after the replacement: only reading and close */
};

/* Progress callback of long operations; return non-zero to cancel the operation. */
typedef int32_t (AG4_CALL *ag4_progress_fn)(void *user, int64_t done, int64_t total);

/* Passed to every long operation (open, digest, save, batch).  Every field except struct_size is optional (NULL / 0 = default). */
typedef struct {
    int32_t struct_size;            /* set by the caller to sizeof(ag4_call_options) */
    int32_t reserved;               /* 0 */
    const ag4_config *config;       /* the configuration of this call, copied when the call starts; NULL = defaults */
    const ag4_io *io;               /* custom I/O (chapter 10.3); NULL = the file system */
    ag4_progress_fn progress;
    void *user;                     /* passed to progress */
} ag4_call_options;

/* Closes a handle.  NULL is fine.  AG4_BUSY if another call runs on the handle (the handle stays valid then). */
AG4_API ag4_status AG4_CALL ag4_close(ag4_file *file);
/* The state of the handle (AG4_STATE_*); can be read at any time, also while a save runs. */
AG4_API ag4_status AG4_CALL ag4_get_state(const ag4_file *file, int32_t *state);
/* A copy of the configuration the handle was opened with; free it with ag4_config_free. */
AG4_API ag4_status AG4_CALL ag4_get_config(const ag4_file *file, ag4_config **copy, ag4_error **err);
/* Gives the handle the rules of the general fields of `config`: the lists AG4_OPT_TAGS_* and AG4_OPT_SECONDARY_TAGS, no other option.  The file is not read again.  Changes that wait
   to be saved stay and are written by the new rules.  AG4_BUSY if another call runs on the handle. */
AG4_API ag4_status AG4_CALL ag4_set_tag_rules(ag4_file *file, const ag4_config *config, ag4_error **err);

/* Looks for the leftovers of interrupted saves in a directory (".<name>.ag4-<token>.tmp" and ".bak") and repairs what is safe: a temporary
   file next to an intact original is removed, a backup without its original is renamed back.  Nothing is deleted that may be the only copy
   of a file.  AG4_OK_WITH_WARNINGS if files were kept (one warning per file in the error object). */
AG4_API ag4_status AG4_CALL ag4_recover(const char *directory_utf8, const ag4_call_options *options, ag4_error **err);

/* Identifies a file from its signatures (concept 10.4): reads only the head, behind leading ID3v2/APE tags; never the tags and never the end.
   The source is options->io if it is set, else the file at path_utf8 (whose extension is the hint).  out->struct_size must be at least
   sizeof(ag4_identity).  A file that matches nothing gives AG4_OK with AG4_CONTAINER_UNKNOWN and confidence 0. */
AG4_API ag4_status AG4_CALL ag4_probe(const char *path_utf8, const ag4_call_options *options, ag4_identity *out, ag4_error **err);

/* ---- the read path (concept 10.2) ----------------------------------------------------------------------------------------- */

/* Analyzes a file and returns a handle (close it with ag4_close).  The source is options->io if it is set (path_utf8 may be NULL then),
   else the file at path_utf8.  A format the library does not read gives AG4_UNSUPPORTED_FORMAT.  The file is closed when
   ag4_open returns; reads after it (item values, pictures, audio ranges, the digest) open it again and check that it is still the file that
   was analyzed (AG4_FILE_CHANGED and the state AG4_STATE_INVALID otherwise).  With custom I/O the same callbacks are used for these reads:
   keep them and their `user` valid, and the stream unchanged, until the handle is closed.  *out is NULL on failure. */
AG4_API ag4_status AG4_CALL ag4_open(const char *path_utf8, const ag4_call_options *options, ag4_file **out, ag4_error **err);
/* As ag4_open, with a NUL-terminated UTF-16 path (the native form on Windows).  A path with an unpaired surrogate is AG4_INVALID_ARGUMENT. */
AG4_API ag4_status AG4_CALL ag4_open_w(const uint16_t *path_utf16, const ag4_call_options *options, ag4_file **out, ag4_error **err);

/* What the analysis found the file to be (the reader's view; ag4_probe gives the signatures' view). */
AG4_API ag4_status AG4_CALL ag4_get_identity(const ag4_file *file, ag4_identity *out, ag4_error **err);

/* The properties of the audio stream.  Bit rates in bit/s, sample counts per channel. */
typedef struct {
    int32_t struct_size;      /* set by the caller to sizeof(ag4_audio_properties) */
    int32_t sample_rate;      /* Hz */
    int32_t channels;
    int32_t channel_mode;     /* AG4_CHANNEL_MODE_* */
    int32_t speaker_mask;     /* the WAVE speaker positions where a format has them, else 0 */
    int32_t bits_per_sample;  /* 0 for coded formats */
    int32_t bitrate_nominal;  /* bit/s */
    int32_t bitrate_average;  /* bit/s */
    int32_t vbr;              /* 1 if the bit rate varies */
    int32_t samples_exact;    /* 0: the number of samples is estimated from the size (AG4_OPT_EXACT_FRAME_SCAN counts them) */
    int32_t encoder_delay;    /* samples to skip at the start (LAME tag), 0 if unknown */
    int32_t encoder_padding;  /* samples to drop at the end, 0 if unknown */
    int64_t samples;          /* per channel */
    int64_t duration_ms;      /* samples * 1000 / sample_rate, rounded down */
    int64_t audio_start;      /* the first byte of the audio data */
    int64_t audio_end;        /* the end of the audio data as the analysis knows it (exact with ag4_get_audio_ranges) */
    /* appended (M2.6f): a caller whose struct_size ends in front of them (80 bytes) gets the fields above only */
    int32_t rate_multiplier;  /* WavPack DSD: the multiplier of the DSD data (1 << shift), sample_rate is the header rate x rate_multiplier (the native 1-bit rate is sample_rate x 8); 0 elsewhere */
    int32_t reserved;         /* 0 */
} ag4_audio_properties;

AG4_API ag4_status AG4_CALL ag4_get_audio_properties(const ag4_file *file, ag4_audio_properties *out, ag4_error **err);

/* What the analysis noticed (data behind the audio, damaged tags, values that were clamped), as text: one line per entry,
   "info|warning <TAB> file position <TAB> structure path <TAB> text", lines ended by "\n"; when the list was capped a last line
   "<N> more".  Empty if there is nothing.  The size-query protocol of the strings.  Once ag4_get_audio_ranges or ag4_audio_digest has
   computed the exact audio ranges, the lines of what that computation found are appended (Ogg: the damage the analysis does not read,
   such as checksum errors and sequence gaps in the middle of the file); the analysis's lines stay first and unchanged. */
AG4_API ag4_status AG4_CALL ag4_get_diagnostics(const ag4_file *file, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);

/* The exact byte ranges of the audio data (concept 8), as offset/length pairs in pairs[2 * i], pairs[2 * i + 1].  Where the analysis
   gave only their start (the frames were not walked), they are computed once by reading the file again (AG4_FILE_CHANGED if it changed)
   and kept.  *count receives the number of ranges; pairs == NULL is a size query; a max_pairs below *count gives AG4_BUFFER_TOO_SMALL and
   leaves pairs untouched.  options may be NULL. */
AG4_API ag4_status AG4_CALL ag4_get_audio_ranges(const ag4_file *file, const ag4_call_options *options, int64_t *pairs, int32_t max_pairs,
                                                 int32_t *count, ag4_error **err);

/* ---- the general fields (concept 9) --------------------------------------------------------------------------------------- */
/* A field (AG4_FIELD_*) is read from the first tag that has a value for it, in the order of AG4_OPT_TAGS_<group>_READ, else of the container (MPEG audio: ID3v2, APE,
   ID3v1, Lyrics3).  Some tags hold several values for one field (ID3v2.4 text frames, APE lists). */

/* The first value of the field.  AG4_NOT_FOUND if the file has none; the size-query protocol of the strings. */
AG4_API ag4_status AG4_CALL ag4_get_field(const ag4_file *file, int32_t field, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
/* The number of values of the field (0 if it has none). */
AG4_API ag4_status AG4_CALL ag4_get_field_count(const ag4_file *file, int32_t field, int32_t *count, ag4_error **err);
/* The value at index (0 to count - 1); AG4_NOT_FOUND for another index. */
AG4_API ag4_status AG4_CALL ag4_get_field_value(const ag4_file *file, int32_t field, int32_t index, char *buf, int32_t buf_size,
                                                int32_t *needed, ag4_error **err);

/* The ID of the tag the field is read from; AG4_NOT_FOUND if the file has no value for it. */
AG4_API ag4_status AG4_CALL ag4_get_field_tag(const ag4_file *file, int32_t field, int64_t *tag_id, ag4_error **err);

/* A field by its name.  The name of an AG4_FIELD_* ("Title", "AlbumArtist", as in the lines "Map." of the configuration) is that field, without regard to case; any other name is a
   field of the caller ("Mood").  It stands where the map of the handle says, else in the free entry of this name: TXXX:<name> in ID3v2, <name> in APE, Vorbis comments, QuickTime
   metadata and ASF, ----:com.apple.iTunes:<name> in iTunes metadata; the other tags have none.  The protocol and the order of the tags are those of ag4_get_field.
   AG4_INVALID_ARGUMENT for a name that is NULL, empty, longer than 255 bytes, no UTF-8, with a control character or a blank at an end. */
AG4_API ag4_status AG4_CALL ag4_get_named_field(const ag4_file *file, const char *name_utf8, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_named_field_count(const ag4_file *file, const char *name_utf8, int32_t *count, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_named_field_value(const ag4_file *file, const char *name_utf8, int32_t index, char *buf, int32_t buf_size,
                                                      int32_t *needed, ag4_error **err);

/* The value of a field with the changes that wait for the save: the text given to ag4_set_field or ag4_set_named_field, AG4_NOT_FOUND after ag4_remove_field, else what
   ag4_get_field gives.  Year and Date, Track and TrackTotal, Disc and DiscTotal answer together: after Track = "3/12" the total is "12".  Of a Year and a Date
   set in one save Date decides, in MP4 and ASF files the later call; a Year set after Date was removed is the value of both.  Changes made for one tag or one item are not seen, and whether a tag can hold the value only the save says. */
AG4_API ag4_status AG4_CALL ag4_get_edited_field(const ag4_file *file, int32_t field, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_edited_named_field(const ag4_file *file, const char *name_utf8, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);

/* The general fields of one tag, by the map of its type and without the priority: the same protocol as ag4_get_field, ag4_get_field_count and
   ag4_get_field_value.  AG4_NOT_FOUND for an unknown tag ID, and when the tag has no value for the field (ag4_get_tag_field). */
AG4_API ag4_status AG4_CALL ag4_get_tag_field(const ag4_file *file, int64_t tag_id, int32_t field, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_tag_field_count(const ag4_file *file, int64_t tag_id, int32_t field, int32_t *count, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_tag_field_value(const ag4_file *file, int64_t tag_id, int32_t field, int32_t index, char *buf, int32_t buf_size,
                                                    int32_t *needed, ag4_error **err);

/* ---- tags and their native items (concept 9) ------------------------------------------------------------------------------ */
/* Tags, items and pictures have IDs (int64) that stay valid until the next successful save and are never used twice in the life of a handle; an unknown ID is AG4_NOT_FOUND.  The lists use the
   protocol of ag4_get_audio_ranges: *count receives the number, ids == NULL is a size query, a max below *count gives
   AG4_BUFFER_TOO_SMALL and leaves ids untouched. */

/* The kind of an item. */
enum {
    AG4_ITEM_TEXT = 1,      /* text values (ID3v2 T***, TXXX, USER; APE text; ID3v1 and Lyrics3 fields) */
    AG4_ITEM_URL = 2,       /* W***, WXXX, APE locators */
    AG4_ITEM_COMMENT = 3,   /* COMM: language, description, texts */
    AG4_ITEM_LYRICS = 4,    /* USLT: language, description, text */
    AG4_ITEM_PICTURE = 5,   /* APIC, PIC, APE cover art: see the pictures */
    AG4_ITEM_NUMBER = 6,    /* PCNT, POPM, ID3v1 track and genre: numbers (ag4_get_item_number) and their text */
    AG4_ITEM_BINARY = 7,    /* UFID, PRIV, GEOB, APE binary items: a value of bytes (ag4_read_item_value) */
    AG4_ITEM_CHAPTER = 8,   /* CHAP and CTOC: element ID (description), times or flags (numbers), child IDs (texts), subframes (children) */
    AG4_ITEM_OPAQUE = 9     /* not decoded (unknown, encrypted, damaged, or without a decoder such as SYLT): its bytes with ag4_read_item_value */
};

/* The text encoding an item declares. */
enum {
    AG4_ENCODING_LATIN1 = 1, AG4_ENCODING_WINDOWS1252 = 2, AG4_ENCODING_UTF16 = 3 /* with a byte order mark; little-endian without */,
    AG4_ENCODING_UTF16BE = 4, AG4_ENCODING_UTF8 = 5,
    AG4_ENCODING_FALLBACK = 6   /* the tag declares none: UTF-8 where the bytes are valid UTF-8 beyond ASCII, else read with AG4_OPT_TEXT_FALLBACK (ag4_decode_text: Windows-1252) */
};

/* What the stored bytes of a value need before they are the value (bits). */
enum {
    AG4_TRANSFORM_UNSYNC = 1, AG4_TRANSFORM_ZLIB = 2, AG4_TRANSFORM_BASE64 = 4 /* a picture in a Vorbis comment field (RFC 4648) */,
    AG4_TRANSFORM_OGG_PAGES = 8   /* Ogg: the stored bytes run over several pages; the page headers (and the pages of other streams) in between are
                                     not part of them and are taken out first, before any other transform */
};

/* What ag4_read_item_value returns. */
enum {
    AG4_VALUE_BYTES = 1,   /* the value (picture data, binary data, the data of an opaque frame) with the transform undone */
    AG4_VALUE_RAW = 2      /* the item as it is stored, header included (text items: their texts are in ag4_get_item_text) */
};

/* The strings of an item (ag4_get_item_string).  AG4_ITEM_KEY of a Vorbis comment item is the field name as stored; the vendor string
   of the comment is the first item of the instance, a Text item with an empty key (a field name cannot be empty). */
enum { AG4_ITEM_KEY = 1, AG4_ITEM_DESCRIPTION = 2, AG4_ITEM_LANGUAGE = 3, AG4_ITEM_MIME = 4 };

typedef struct {
    int32_t struct_size;      /* set by the caller to sizeof(ag4_tag_info) */
    int32_t type;             /* AG4_TAG_* */
    int32_t position;         /* AG4_TAG_POSITION_* */
    int32_t version_major;    /* ID3v2: 2 to 4; APE: 1 or 2; ID3v1: 1 */
    int32_t version_minor;
    int32_t damaged;          /* 1: the walk over the items ended early; the items read so far are there */
    int32_t item_count;       /* the items of the top level */
    int32_t picture_count;
    int64_t offset;           /* the tag in the file */
    int64_t length;
} ag4_tag_info;

typedef struct {
    int32_t struct_size;      /* set by the caller to sizeof(ag4_item_info) */
    int32_t kind;             /* AG4_ITEM_* */
    int32_t encoding;         /* AG4_ENCODING_* the item declares, 0 if it has no text */
    int32_t transform;        /* AG4_TRANSFORM_* bits of its value */
    int32_t text_count;
    int32_t number_count;
    int32_t child_count;
    int32_t value_type;       /* AG4_VALUE_* that ag4_read_item_value gives */
    int64_t tag_id;
    int64_t parent_id;        /* the item this one is a subframe of, 0 at the top level */
    int64_t raw_offset;       /* the item as it is stored: header and value */
    int64_t raw_length;
    int64_t value_size;       /* the size of the value once its transform is undone; 0 if that is known only by reading it */
} ag4_item_info;

AG4_API ag4_status AG4_CALL ag4_list_tags(const ag4_file *file, int64_t *tag_ids, int32_t max, int32_t *count, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_tag_info(const ag4_file *file, int64_t tag_id, ag4_tag_info *out, ag4_error **err);
/* Removes one tag of the file at the next save, and every change made to it; nothing else changes (concept 9).  An ID3v2 tag in front goes as long as its size field says: when bytes behind its frames are
   no padding (a size field too large holds the first bytes of the audio), the save warns and names their offset.  AG4_NOT_FOUND for an ID that names no tag, or a tag removed before (changes of general fields
   go into one set with the calls per tag in every file type that takes them, see ag4_set_field); AG4_UNSUPPORTED for a file type without this writer (MPEG audio, FLAC, WAV, AIFF, Monkey's Audio, WavPack, TTA, Musepack, raw AAC, MP4, Ogg and ASF files have one) and a handle with custom I/O.  The chapters and the gain in the stream of a Musepack file
   (AG4_TAG_MUSEPACK_CHAPTERS, _GAIN) are AG4_UNSUPPORTED here and in every other call that changes a tag or an item.  In an MP4 file every tag but the chapters
   (AG4_TAG_MP4_CHAPTERS, AG4_UNSUPPORTED) can be removed: the iTunes and the QuickTime metadata, the user data, the 3GPP boxes and ID32, of the movie, a track or the file, and the tags around the boxes.  In an Ogg file the comment of the first audio stream
   can be removed (its packet stays with the vendor text and no field, because every codec requires it; an info says so), a run of PICTURE blocks of a FLAC stream and the tags around the pages.  In a FLAC file the Vorbis comment, a run of PICTURE blocks and the ID3v2, APE, Lyrics3 and ID3v1 tags around the stream can be removed;
   the block of a removed comment or picture run becomes padding when the save is in place; a rebuild removes the block.  In a WAV file (RIFF, RIFX, RF64, BW64) every tag can be removed: an INFO list, an 'id3 ' chunk (listed as AG4_TAG_ID3V2_IN_CONTAINER), 'bext', 'cart' and 'DISP', and
   the ID3v2 tag in front of the form and the ID3v1, APE and Lyrics3 tags behind it; a chunk and the room behind it become one JUNK chunk when the save is in place, else the chunk goes and the form size is patched.
   In an AIFF or AIFF-C file a run of text chunks (AG4_TAG_AIFF_TEXT), an 'ID3 ' or 'id3 ' chunk (AG4_TAG_ID3V2_IN_CONTAINER) and the tags around the form can be removed, the same way (JUNK and the filler '    ' count as room);
   removing the first NAME, AUTH, "(c) " or COMT of the file while a further chunk of that ID stays makes that further chunk a run of its own, a new tag, with a warning at the save (its offset in the file as read):
   where it would stand directly next to the text chunks of another run, an empty JUNK chunk keeps it apart, so that no run gains it or is lost.
   The save is in place only when the chunk and the JUNK or PAD run behind it (the window) hold an even number of bytes, at least 8, with a payload of at most AG4_OPT_MAX_PADDING bytes, and the strategy is not AG4_WRITE_ALWAYS_REBUILD; else it is a rebuild.
   In an AIFF file two more cases force a rebuild, or AG4_UNSUPPORTED under AG4_WRITE_IN_PLACE_ONLY: runs that the in-place layout would put side by side (they would be read as one run), and an empty JUNK chunk
   that the further chunk above needs beside it. */
AG4_API ag4_status AG4_CALL ag4_remove_tag(ag4_file *file, int64_t tag_id, ag4_error **err);
/* Creates a tag at the next save, at the place the format says, and gives its ID for the changes that follow.  In MPEG audio, Monkey's Audio, WavPack, TTA, Musepack and raw AAC files (ADTS, ADIF): AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_ID3V1,
   AG4_TAG_APE2 (APE v2, with header and footer) and AG4_TAG_APE1 (APE v1: version 1000, no header, all flags 0, at the same place as APE v2; its text is ASCII, AG4_VALUE_NOT_REPRESENTABLE else,
   and it takes no binary item and no picture, AG4_UNSUPPORTED, because version 1 has no flag that marks them).  In MP4 files the same types around the boxes (many programs do not open such a file with an ID3v2 tag in front: a warning at the save)
   and, in the movie, AG4_TAG_MP4_ILST (moov/udta/meta), AG4_TAG_MP4_UDTA and AG4_TAG_3GPP_ASSET (moov/udta), AG4_TAG_MP4_MDTA and AG4_TAG_ID3V2_IN_CONTAINER (an ID32 box; both in moov/meta, so only one of the two): AG4_UNSUPPORTED while the movie
   holds one of the type that is not removed in this set, or a 'meta' of another handler with content that stays is there; an ID3v2 tag in front of a file that is only written in place
   (with several 'moov') and a tag behind a last box that reaches to the end of the file (size 0) are AG4_UNSUPPORTED too.  In Ogg files AG4_TAG_VORBIS_COMMENT
   where the comment was removed in this set (AG4_UNSUPPORTED for a stream without a comment packet), AG4_TAG_FLAC_PICTURES in a FLAC stream as in a FLAC file, and AG4_TAG_ID3V2_3, AG4_TAG_ID3V2_4, AG4_TAG_APE2, AG4_TAG_APE1 and AG4_TAG_ID3V1 around the pages (Ogg has no place for them: an info at the save).
   In ASF files AG4_TAG_ASF_CONTENT, AG4_TAG_ASF_EXTENDED, AG4_TAG_ASF_METADATA and AG4_TAG_ASF_METADATA_LIBRARY, each while the file holds none of the type or it was removed in this set, and the same types around the objects as in MP4 files
   (AG4_UNSUPPORTED at the save behind a Data Object that has no end by its size).
   In FLAC files AG4_TAG_VORBIS_COMMENT, behind STREAMINFO, or where the removed comment stood, and AG4_TAG_FLAC_PICTURES, a run of PICTURE blocks for ag4_add_picture
   (behind the Vorbis comment, else behind STREAMINFO, or where the removed runs stood; refused while the file holds a run that is not removed, and a run that holds no block at the save is not written,
   with an info), and around the stream AG4_TAG_ID3V2_3 and AG4_TAG_ID3V2_4 in front, AG4_TAG_APE2, AG4_TAG_APE1 and AG4_TAG_ID3V1 behind, as in an MP3 file; every other type is AG4_UNSUPPORTED there.
   The FLAC format has no place for a tag behind the stream: the flac program refuses to decode such a file, other programs play it; the save writes the tag and says so in an info.  In WAV files AG4_TAG_RIFF_INFO (a LIST/INFO chunk) and an 'id3 ' chunk (AG4_TAG_ID3V2_3 and AG4_TAG_ID3V2_4 give it that version, AG4_TAG_ID3V2_IN_CONTAINER the version of AG4_OPT_ID3V2_VERSION), each directly in front of the wave data;
   and behind the form AG4_TAG_APE2, AG4_TAG_APE1 and AG4_TAG_ID3V1 (the size of the form does not count them; the ID3v2 types always mean the chunk, a new ID3v2 tag in front of the form is not made);
   every other type, AG4_TAG_ID3V2_2, 'bext', 'cart' and 'DISP' included, is AG4_UNSUPPORTED there.  AG4_UNSUPPORTED for another type, and for a type the file holds (all ID3v2 versions count as one type, and the APE versions one; in a WAV file the 'id3 ' chunk and the ID3v2 tag in front of the form are two types)
   unless that tag was removed in this set of changes; an 'id3 ' chunk that holds no readable ID3v2 tag refuses a new 'id3 ' chunk.
   Many programs do not open a Monkey's Audio or WavPack file that begins with an ID3v2 tag (FFmpeg opens none, WavPack's own tool none behind a large tag); the save writes it and says so in an info.
   In Monkey's Audio and WavPack files a tag written behind audio that is cut off comes with a warning at the save, and one that would stand where a header cut off by the end of the file goes on is AG4_VALUE_NOT_REPRESENTABLE at the save.
   An APE tag at the start of a file takes every call an APE tag at the end takes and is rewritten where it stands, with header and footer (a change of its length needs a rebuild; a tag whose header says version 2 and whose footer version 1 can only be removed, AG4_UNSUPPORTED); the APE specification advises
   against a tag there, many programs look for one at the end only, and some (FFmpeg) take its bytes for audio data.
   In a WAV file a new tag of a type that the same set removed takes the place of the removed one (the first of them, when several go); the others become JUNK.  The calls on a new 'id3 ' chunk check a value against the version of the handle
   (AG4_OPT_ID3V2_VERSION of the open call) while the save writes the chunk with the version of the save options (known limit: they can differ; AG4_TAG_ID3V2_3 and AG4_TAG_ID3V2_4 give the version themselves and are not affected).
   In AIFF and AIFF-C files AG4_TAG_AIFF_TEXT (a run of text chunks) and an 'ID3 ' chunk (the three ID3v2 types as in WAV), the run first, then the chunk, directly in front of the first SSND chunk (behind the last chunk without one),
   and behind the form AG4_TAG_APE2, AG4_TAG_APE1 and AG4_TAG_ID3V1 as in WAV; every other type, AG4_TAG_ID3V2_2 included, is AG4_UNSUPPORTED there, and so is a new run while the file holds a run of text chunks and a new chunk while it holds an 'ID3 ' or 'id3 ' chunk, unless every one
   of them was removed in this set of changes (the new one then takes the place of the first removed one); an 'ID3 ' chunk that holds no readable ID3v2 tag refuses a new chunk.  A new run or chunk that holds nothing is not written, with an info. */
AG4_API ag4_status AG4_CALL ag4_add_tag(ag4_file *file, int32_t tag_type, int64_t *tag_id, ag4_error **err);
/* Sets or removes a general field in the named tag alone (concept 9).  A value is written exactly or refused: AG4_UNSUPPORTED for a field the tag type does not hold, AG4_VALUE_TOO_LARGE and
   AG4_VALUE_NOT_REPRESENTABLE for a value it cannot hold, at the call where that depends only on the tag, else at the save; in an ID3v1 tag a value that ends with a blank is AG4_VALUE_NOT_REPRESENTABLE, since it would read back without it.
   AG4_INVALID_ARGUMENT for an unknown field or a NULL or invalid UTF-8 value, AG4_LIMIT_EXCEEDED for a value above AG4_OPT_MAX_TAG_SIZE, AG4_NOT_FOUND for an unknown tag (changes of general fields go into one set with the calls per tag, see ag4_set_field).  "" is a value, where the tag type allows it.
   In an ID3v2.3 tag a date is written as TYER, TDAT and TIME (year, day and month, hour and minute); a date they cannot hold ("2001-05", or one with seconds) is AG4_VALUE_TOO_LARGE.
   A set or removal of AG4_FIELD_YEAR or AG4_FIELD_DATE in an ID3v2 tag leaves the frame of the other version (TYER, TDRC) there, with a warning at the save.  A change that leaves the frames of an ID3v2 tag as they were read copies the tag byte for byte, with an info; if nothing else
   is left, the save writes nothing.  A Vorbis comment (FLAC): AG4_UNSUPPORTED for a damaged comment (it can only be removed) and for the tag of the pictures; AG4_INVALID_ARGUMENT for a slash in a total or a second slash in a track or disc number; "" gives an empty field that reads no value, except for Track, Disc and their totals, where it removes the field (the pair rule).  An INFO list (WAV): only the fields Title (INAM), Artist (IART), Album (IPRD), Year and Date (ICRD), Genre (IGNR), Comment (ICMT), Copyright (ICOP), Encoder (ISFT), Track and TrackTotal (one subchunk "number/total": IPRT, or the ITRK that is there) are AG4_OK, every other field is
   AG4_UNSUPPORTED, and so is a damaged list (ag4_remove_item on a damaged list is accepted at the call and refused at the save, and so is ag4_replace_item_text on a subchunk that a field call of the same set dropped); the first subchunk of the ID changes where it stands and the others go, a removal drops every subchunk of the ID, "" gives an empty subchunk; Year and Date share ICRD and the later call decides (a year over a date that begins with a year keeps the rest of the date).
   The 'id3 ' chunk of a WAV file (AG4_TAG_ID3V2_IN_CONTAINER) takes the fields of an ID3v2 tag; 'bext', 'cart' and 'DISP' take no field (AG4_UNSUPPORTED).
   A run of AIFF text chunks (AG4_TAG_AIFF_TEXT; an AIFF file can hold several runs, each its own tag): Title (NAME), Artist (AUTH), Copyright ("(c) ") and Comment, every other field is AG4_UNSUPPORTED, and so is a damaged run
   (it can only be removed); the text is ASCII, a value with a byte outside 0x01 to 0x7F is AG4_VALUE_NOT_REPRESENTABLE at the call.  NAME, AUTH, "(c) " and COMT are once per file: a Title, Artist or Copyright set on a run while another run holds
   that chunk after the changes so far is AG4_UNSUPPORTED at the call, which names the other run's tag (a removal is never refused so).  Title, Artist and Copyright change the chunk where it stands, else a chunk is appended to the run.
   The Comment changes the first comment of the run's COMT, which keeps its time stamp and marker, else the first ANNO that does not read empty, else it appends an ANNO; every other comment and ANNO of the run goes; a comment above
   65,535 bytes is AG4_VALUE_TOO_LARGE at the save.  "" gives a chunk of size 0 (or a comment of count 0) that reads no value.  The 'ID3 ' chunk of an AIFF file takes the fields of an ID3v2 tag.
   A COMM or USLT that cannot be decoded (encrypted, damaged) is named by no field: a set makes a further frame, a removal leaves it, both with a warning at the save; ag4_remove_item removes it. */
AG4_API ag4_status AG4_CALL ag4_set_tag_field(ag4_file *file, int64_t tag_id, int32_t field, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_remove_tag_field(ag4_file *file, int64_t tag_id, int32_t field, ag4_error **err);
/* Native items of a tag (concept 9).  ag4_set_item_text and ag4_set_item_bytes change the item of this identity (the uniqueness rule of the tag type: the key, in ID3v2 also the description, and for COMM and USLT the language) or create
   it, and give its ID in *item_id, which may be NULL; a NULL description or language is empty.  COMM and USLT without a language: the first frame of the description in any language, which keeps its language, or a new one with the
   language XXX.  WOAR and WCOM, also with ag4_set_item_text, go by their URL as the changes so far left it: another URL is a further frame.  A frame that cannot be decoded (encrypted, for example) never matches by a description, a language or a URL it does not show.
   ag4_set_item_bytes: the bytes behind the header of the item (the frame body in ID3v2), at least one in ID3v2; an item of an APE tag may be empty, by bytes, by text and by field (ag4_get_tag_field gives AG4_NOT_FOUND
   for an empty value, the item calls show it; an empty Track, Disc or total leaves the other part, and with neither part left no item), only a further value of ag4_append_item_text may not (AG4_VALUE_NOT_REPRESENTABLE).  In ID3v2 the identity is read from these bytes, by the standard of the version of the tag: language and descriptor (COMM, USLT, SYLT), description, owner, e-mail address or identification (TXXX, APIC, WXXX, UFID, POPM, GEOB, AENC, RVA2, EQU2), element ID (CHAP, CTOC), language
   (USER in ID3v2.4), owner and symbol (ENCR, GRID: a body whose owner matches one frame and whose symbol another is AG4_INVALID_ARGUMENT); a description may be NULL, one that contradicts the bytes is AG4_INVALID_ARGUMENT, and so are bytes that cannot be read as the frame.  A frame of one instance in a tag (the other text frames, MCDI, ETCO, MLLT, SYTC, RVRB, PCNT, RBUF, POSS, OWNE, the other URL frames;
   USER, RVAD, EQUA, IPLS in ID3v2.3; SEEK, ASPI in ID3v2.4) is replaced.  PRIV, LINK, COMR, SIGN and a frame the version does not define: identical bytes change nothing, the call gives the ID of the frame that is there, other bytes make a further frame, never an overwrite; a frame the stored bytes of which cannot be read because of encryption or compression matches nothing.
   These frames have no description, and one given is AG4_INVALID_ARGUMENT, except PRIV: its description is the owner in the bytes, one that contradicts it is AG4_INVALID_ARGUMENT, and so are bytes without the terminator of the owner.  The bytes of a text frame are written as given, also where no text can be read from them; ag4_append_item_text goes behind the values a reader finds in them and is AG4_UNSUPPORTED where it
   finds none.  An APIC frame and an APE cover item ("Cover Art (...)": the file name, a zero byte, the image) by bytes replace the picture of their identity, count for AG4_OPT_MAX_PICTURES_PER_FILE (not for AG4_OPT_MAX_PICTURE_SIZE: an image above it is written, and ag4_read_picture
   refuses it with that limit) and are removed by ag4_remove_picture with the item ID too.  ag4_replace_item_text changes exactly this item,
   ag4_append_item_text adds a further value where the format has a list (ID3v2.4), ag4_remove_item removes it.  AG4_NOT_FOUND for an unknown ID or an item removed before; AG4_UNSUPPORTED for a subframe (CHAP, CTOC) and a tag type that
   cannot be written yet; AG4_INVALID_ARGUMENT for an invalid key; AG4_LIMIT_EXCEEDED for a value above AG4_OPT_MAX_TAG_SIZE; a value is written exactly or refused (AG4_VALUE_TOO_LARGE, AG4_VALUE_NOT_REPRESENTABLE).  A frame of another ID3v2 version is written with a warning at the save.
   A frame that writing the tag again discards (an unknown frame with the tag alter preservation flag, an ID3v2.2 frame without an equivalent) can be removed, by ag4_remove_item or by the removal of its field: the tag is written without it. ag4_replace_item_text and
   ag4_append_item_text on such a frame return AG4_OK and refuse at the save with AG4_UNSUPPORTED, which names the frame: the value cannot be written into a frame the writing discards, and nothing is written.
   An ID3v1 tag: the keys are TITLE, ARTIST, ALBUM, YEAR, COMMENT, TRACK and GENRE; a value that ends with a blank is AG4_VALUE_NOT_REPRESENTABLE, since it would read back without it; ag4_set_item_bytes and ag4_append_item_text are AG4_UNSUPPORTED, and so is a description or a language (AG4_INVALID_ARGUMENT); its slots are fixed and a slot never goes, so a replace by ID after a removal of the field
   writes the slot.
   A Vorbis comment: the key is a field name (0x20 to 0x7D, not '='; AG4_INVALID_ARGUMENT otherwise), compared without regard to case; the first field of the key changes and keeps its name, with a warning at the save when further fields of the key stay, else a field is appended under the key as given.  A description or a language is AG4_INVALID_ARGUMENT;
   METADATA_BLOCK_PICTURE and COVERART are fields like any other, whatever the value is: a value that is no picture reads back as text.  ag4_set_item_bytes and a key whose first field
   has no '=' are AG4_UNSUPPORTED.  The vendor string (the first item) can be replaced, not removed or appended to; ag4_append_item_text adds a field behind the last one of the name.  ag4_remove_item of a COVERART field removes that field alone; when the COVERARTMIME of its rank stays, an info at the
   save says so: readers pair the two by their rank, so that a later COVERART may be read with another media type.  The item of a PICTURE block of a FLAC file can be removed by ag4_remove_item (as by ag4_remove_picture), not changed; on any picture item but the fields of a Vorbis comment ag4_replace_item_text
   and ag4_append_item_text are AG4_UNSUPPORTED (a picture is replaced by ag4_remove_picture and ag4_add_picture).
   An INFO list (WAV): the key is the subchunk ID, exactly four bytes from 0x20 to 0x7E with blanks only at the end (AG4_INVALID_ARGUMENT otherwise), compared byte for byte; the ID of a new subchunk takes ASCII letters and digits (blanks at the end), else AG4_INVALID_ARGUMENT;
   the first subchunk of the key changes where it stands, with a warning at the save when further subchunks of the key stay, else a subchunk is appended, with a warning when RIFF 1.0 does not register the ID.  A description or a language is AG4_INVALID_ARGUMENT; ag4_set_item_bytes and
   ag4_append_item_text are AG4_UNSUPPORTED (a subchunk holds one text); ag4_replace_item_text on a subchunk that a field removal or a field set of the same changes dropped is AG4_UNSUPPORTED; a list without a subchunk is removed at the save.  The items of 'bext', 'cart' and 'DISP' cannot be changed.
   The frames of an 'id3 ' chunk as those of an ID3v2 tag.
   The metadata of an MP4 file: the keys are those the reader shows, and no item has a description.  The iTunes metadata: four characters, 0x and eight hexadecimal digits, or ----:<mean>:<name>.  QuickTime metadata: any text but an empty one and #<number>.
   User data: (c) and three characters, or 0xA9 and six hexadecimal digits; 3GPP boxes: titl, dscp, cprt, perf, auth, gnre, coll, albm, kywd, yrrc, urat, rtng, clsf, loci (the last three are changed by text and made by bytes).  In the user data and the 3GPP boxes the
   language is a part of the identity (three letters, in the user data also mac:<number> and mac:unspecified; none: the first text of the key in any language, or a new one of the language und), elsewhere one is AG4_INVALID_ARGUMENT.  ag4_set_item_bytes gives the value of
   one data atom, in the user data the language code and the text, in a 3GPP box what stands behind its version and flags.
   The attributes of an ASF file: the key is the name of the attribute (Title, Author, Copyright, Description and Rating in the Content Description Object); an attribute keeps its type, a new one gets the type Microsoft lists for its name, else a text.  A
   language is taken in the Metadata Library Object alone (none: the first attribute of the key in any language); AG4_UNSUPPORTED for one that the file does not list and has no list for.  The Content Description Object takes no bytes and no further value.
   A run of AIFF text chunks: the key is the chunk ID, NAME, AUTH, "(c) " (with its blank), ANNO or COMT, byte for byte (AG4_INVALID_ARGUMENT otherwise), and the item is one chunk, or one comment of COMT; a description or a language is
   AG4_INVALID_ARGUMENT, ag4_set_item_bytes is AG4_UNSUPPORTED, a value with a byte outside 0x01 to 0x7F is AG4_VALUE_NOT_REPRESENTABLE and a comment above 65,535 bytes AG4_VALUE_TOO_LARGE at the call, and a damaged run takes no change but
   its removal.  The first item of the key changes where it stands (a comment keeps its time stamp and marker), with a warning at the save when further ANNO chunks or comments stay; a COMT without a comment takes it; else a chunk is
   appended to the run.  A NAME, AUTH, "(c) " or COMT that the run lacks while another run holds one after the changes so far is AG4_UNSUPPORTED at the call.  ag4_append_item_text on a comment adds a comment behind the last one of the
   COMT, on an ANNO an ANNO behind the last ANNO of the run; on NAME, AUTH and "(c) " it is AG4_UNSUPPORTED.  A new comment has the time of the save (seconds since 1904-01-01 UTC, 0xFFFFFFFF from 2040-02-06 on) and marker 0.  The
   removal of the last comment removes the COMT, the removal of the last chunk the run, with an info; the removal of the first NAME, AUTH, "(c) " or COMT of the file (also by a field removal) while a
   further chunk of that ID stays makes that chunk a run of its own, as at ag4_remove_tag.  ag4_replace_item_text and ag4_append_item_text on an item that a field call of the same set dropped are AG4_OK at the call and
   AG4_UNSUPPORTED at the save; ag4_remove_item of it changes nothing; ag4_remove_item on a damaged run is AG4_OK at the call and refused at the save.  The frames of an 'ID3 ' chunk as those of an ID3v2 tag. */
AG4_API ag4_status AG4_CALL ag4_set_item_text(ag4_file *file, int64_t tag_id, const char *key_utf8, const char *description_utf8, const char *language, const char *value_utf8, int64_t *item_id, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_set_item_bytes(ag4_file *file, int64_t tag_id, const char *key_utf8, const char *description_utf8, const uint8_t *value, int32_t size, int64_t *item_id, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_append_item_text(ag4_file *file, int64_t item_id, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_replace_item_text(ag4_file *file, int64_t item_id, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_remove_item(ag4_file *file, int64_t item_id, ag4_error **err);
/* The items of the top level of a tag, in file order. */
AG4_API ag4_status AG4_CALL ag4_list_items(const ag4_file *file, int64_t tag_id, int64_t *item_ids, int32_t max, int32_t *count, ag4_error **err);
/* The subframes of an item (CHAP, CTOC). */
AG4_API ag4_status AG4_CALL ag4_list_child_items(const ag4_file *file, int64_t item_id, int64_t *item_ids, int32_t max, int32_t *count,
                                                 ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_get_item_info(const ag4_file *file, int64_t item_id, ag4_item_info *out, ag4_error **err);
/* A string of an item (AG4_ITEM_KEY, _DESCRIPTION, _LANGUAGE, _MIME), UTF-8; empty if the item has none. */
AG4_API ag4_status AG4_CALL ag4_get_item_string(const ag4_file *file, int64_t item_id, int32_t which, char *buf, int32_t buf_size,
                                                int32_t *needed, ag4_error **err);
/* A text value of an item, 0 to text_count - 1; AG4_NOT_FOUND for another index. */
AG4_API ag4_status AG4_CALL ag4_get_item_text(const ag4_file *file, int64_t item_id, int32_t index, char *buf, int32_t buf_size,
                                              int32_t *needed, ag4_error **err);
/* A number of an item, 0 to number_count - 1 (PCNT {count}, POPM {rating, count}, CHAP {start ms, end ms, start offset, end offset},
   CTOC {flags}); AG4_NOT_FOUND for another index. */
AG4_API ag4_status AG4_CALL ag4_get_item_number(const ag4_file *file, int64_t item_id, int32_t index, int64_t *value, ag4_error **err);
/* The value of an item (*value_type: AG4_VALUE_*), read from the file again (AG4_FILE_CHANGED if it changed) with its transform undone,
   within the limits of the configuration.  The size-query protocol with bytes: *needed is the size, buf == NULL a query.  options may be
   NULL. */
AG4_API ag4_status AG4_CALL ag4_read_item_value(const ag4_file *file, int64_t item_id, const ag4_call_options *options, uint8_t *buf,
                                                int32_t buf_size, int32_t *needed, int32_t *value_type, ag4_error **err);
/* ---- pictures (concept 9) ------------------------------------------------------------------------------------------------- */

typedef struct {
    int32_t struct_size;      /* set by the caller to sizeof(ag4_picture_info) */
    int32_t type;             /* AG4_PICTURE_* (front cover, ...) */
    int32_t image_format;     /* AG4_IMAGE_*, detected from the bytes of the image; AG4_IMAGE_LINK for a linked picture */
    int32_t width;            /* pixels; 0 if not known */
    int32_t height;
    int32_t depth;            /* bits per pixel (JPEG precision x components, PNG bit depth x channels, GIF the colour table bits); 0 if not known */
    int32_t linked;           /* 1: the picture is a reference (MIME type "-->"); its target is AG4_PICTURE_TEXT_LINK and is never opened */
    int32_t reserved;
    int64_t tag_id;
    int64_t item_id;          /* the item that holds the picture */
    int64_t size;             /* the size of the image in bytes (0 for a linked picture) */
} ag4_picture_info;

/* The strings of a picture (ag4_get_picture_string). */
enum { AG4_PICTURE_TEXT_MIME = 1, AG4_PICTURE_TEXT_DESCRIPTION = 2, AG4_PICTURE_TEXT_LINK = 3 };

/* The pictures of all tags, in file order. */
AG4_API ag4_status AG4_CALL ag4_list_pictures(const ag4_file *file, int64_t *picture_ids, int32_t max, int32_t *count, ag4_error **err);
/* The first call for a picture reads the head of the image from the file (AG4_FILE_CHANGED if it changed) to detect its format and size;
   the result is kept. */
AG4_API ag4_status AG4_CALL ag4_get_picture_info(const ag4_file *file, int64_t picture_id, ag4_picture_info *out, ag4_error **err);
/* The MIME type, the description, or the target of a linked picture (a path or URL from the file: untrusted text), UTF-8; empty if none. */
AG4_API ag4_status AG4_CALL ag4_get_picture_string(const ag4_file *file, int64_t picture_id, int32_t which, char *buf, int32_t buf_size,
                                                   int32_t *needed, ag4_error **err);
/* The bytes of the image, read from the file again with the transform undone, within AG4_OPT_MAX_PICTURE_SIZE.  The size-query protocol
   with bytes.  A linked picture is AG4_LINK_REFUSED (its target is not read).  options may be NULL. */
AG4_API ag4_status AG4_CALL ag4_read_picture(const ag4_file *file, int64_t picture_id, const ag4_call_options *options, uint8_t *buf,
                                             int32_t buf_size, int32_t *needed, ag4_error **err);
/* Adds a picture to a tag at the next save (writing per tag, concept 9); the bytes are copied and never re-encoded, and the picture ID of the added picture, which
   names its item too, is given in *picture_id (may be NULL).  The format and the MIME type come from the bytes (JPEG, PNG, GIF, BMP, TIFF, WebP, AVIF, HEIF: image/heic for
   the HEVC brands, image/heif for mif1); bytes of another format are written too, with what the standards give for "not known" (the media type "image/" in ID3v2, "application/octet-stream" and the
   numbers 0 in a FLAC file, the file name "cover" in an APE tag) and an info at the save; ag4_add_picture_as names the media type.  picture_type is AG4_PICTURE_* (0 to 20); a NULL description is empty.
   Where a picture goes: an ID3v2 tag in front of the audio, in every file type with this call (APIC, in the encoding of AG4_OPT_ID3V2_ENCODING as the text frames; a description it cannot hold is
   AG4_VALUE_NOT_REPRESENTABLE at the call and at the save), an APE v2 tag at the start or the end of such a file (the item "Cover Art (<type>)" with the description as its file
   name, "cover.<extension>" when it is empty, so such a picture reads back with that description), the 'id3 ' or 'ID3 ' chunk of a WAV or AIFF file, the Vorbis comment of an Ogg
   file (the field METADATA_BLOCK_PICTURE, the base64 of a FLAC picture block, with the type and the description), and a run of PICTURE blocks of a FLAC file or of a FLAC stream in
   an Ogg file (many programs, FFmpeg among them, read the pictures of FLAC in Ogg from the comment alone: an info at the save) (AG4_TAG_FLAC_PICTURES; ag4_add_tag makes one where the file has none; the width, the height and the depth are
   written as read from the bytes, 0 where they are not known, and the colour count is 0; a block above 16,777,215 bytes is AG4_VALUE_TOO_LARGE).  In MP4 files
   the iTunes metadata (AG4_TAG_MP4_ILST) take covers: a further one stands behind the last one of 'covr', JPEG, PNG and BMP with their type number, another format without one (an info at the save);
   'covr' has no field for a picture type, a description or a link, so only AG4_PICTURE_FRONT_COVER without a description is AG4_OK there, everything else AG4_UNSUPPORTED; the QuickTime metadata (AG4_TAG_MP4_MDTA)
   take covers by the same rules (com.apple.quicktime.artwork), the 3GPP boxes (AG4_TAG_3GPP_ASSET) a thumbnail ('thmb': a JPEG of AG4_PICTURE_OTHER without a description), and an ID3v2 tag in ID32 every picture of an ID3v2 tag.  In ASF files the Extended Content Description, the Metadata
   and the Metadata Library Object take WM/Picture, with type, media type and description; above 65,535 bytes only the last one (AG4_VALUE_TOO_LARGE elsewhere).  Which of
   its tags a player looks at is the caller's matter: in a FLAC file most look for the PICTURE blocks alone, in a WAV or AIFF file for the chunk.  Every other tag is
   AG4_UNSUPPORTED (an APE v1 tag, ID3v1, Lyrics3, INFO, the AIFF text chunks, 'bext', 'cart',
   'DISP', the Vorbis comment of a FLAC file), and so is a damaged tag.  AG4_ALREADY_EXISTS for a second picture in an ID3v2 tag with the description of a picture there (exactly,
   with regard to case; "" counts, and a frame that cannot be decoded matches nothing), and in an APE tag for an item of the cover key there (of any kind, without regard
   to case); both are judged after the changes so far, so that removing a picture and adding one with its description in one set works.  The types 1 and 2 (file
   icons) are not limited, and a FLAC run takes pictures of one description.  AG4_INVALID_ARGUMENT for NULL data, a size below 1, another picture type, an invalid UTF-8
   description; AG4_LIMIT_EXCEEDED for bytes above AG4_OPT_MAX_PICTURE_SIZE, a description above AG4_OPT_MAX_TAG_SIZE, more pictures in the file after the changes than
   AG4_OPT_MAX_PICTURES_PER_FILE (checked again at the save with its options), and pictures held for the save above AG4_OPT_MAX_MEMORY_PER_HANDLE (only the added
   pictures count: their bytes and descriptions, released at their removal, at ag4_remove_tag of their tag, at ag4_discard_changes and at a successful save).
   AG4_NOT_FOUND for an unknown or removed tag (changes of general fields go into one set with the calls per tag, see ag4_set_field).  A new picture goes behind the items of its tag (in a
   new APE tag the items are sorted by size).  The reading calls show the file as analysed until the save: an added picture is not listed, and its ID is AG4_NOT_FOUND there. */
AG4_API ag4_status AG4_CALL ag4_add_picture(ag4_file *file, int64_t tag_id, int32_t picture_type, const char *description_utf8, const uint8_t *data, int32_t size,
                                            int64_t *picture_id, ag4_error **err);
/* ag4_add_picture for a caller who names what the bytes do not say: the media type and, for a PICTURE block of a FLAC file, the width, the height, the depth in bits per pixel and the number of
   colours of an indexed image.  mime_type NULL and a number of -1 mean "from the bytes", as ag4_add_picture has them (the colours 0).  What is given is written as it is, also where the bytes say
   otherwise.  The media type "-->" makes a linked picture: the data are the URI (ID3v2 and FLAC; in an APE tag AG4_UNSUPPORTED, a cover item has no form for it).  What the tag has no place for (ID3v2:
   the numbers; APE: the media type and the numbers) is left out, with an info at the save.  AG4_VALUE_NOT_REPRESENTABLE for a media type with a byte outside 0x20 to 0x7E, AG4_INVALID_ARGUMENT for a
   number below -1; everything else as for ag4_add_picture. */
AG4_API ag4_status AG4_CALL ag4_add_picture_as(ag4_file *file, int64_t tag_id, int32_t picture_type, const char *mime_type, const char *description_utf8, int32_t width, int32_t height,
                                               int32_t depth, int32_t colors, const uint8_t *data, int32_t size, int64_t *picture_id, ag4_error **err);
/* Removes a picture at the next save: a picture of the file by its picture ID, which does what ag4_remove_item of its item does (afterwards both IDs are AG4_NOT_FOUND),
   in every writable tag that holds one, the tags around a form or stream and the Vorbis comment included (of a COVERART picture the field alone goes, with an info at the
   save when the COVERARTMIME of its rank stays); the single PICTURE block of a FLAC run, and the run with its last block.  A damaged tag is no exception, but it is refused at different
   places: the damaged run of PICTURE blocks of a FLAC file is AG4_UNSUPPORTED at this call, a damaged ID3v2 tag, APE tag or comment is accepted here and refused at the
   save (AG4_UNSUPPORTED, as for ag4_remove_item), so that nothing is written.  A picture added in this set, by the ID ag4_add_picture gave,
   simply does not happen (ag4_remove_item of that ID does the same).  AG4_NOT_FOUND for an unknown ID, a picture removed before and a picture of a removed tag;
   AG4_UNSUPPORTED for a file type without this writer and a handle with custom I/O (changes of general fields go into one set with the calls per tag, see ag4_set_field). */
AG4_API ag4_status AG4_CALL ag4_remove_picture(ag4_file *file, int64_t picture_id, ag4_error **err);

/* ---- changes and saving (concept 10.2) ------------------------------------------------------------------------------------ */

/* What ag4_save_changes did (ag4_save_report.strategy). */
enum {
    AG4_SAVE_NONE = 0,       /* nothing was written: there were no changes, or they changed no byte of the file */
    AG4_SAVE_IN_PLACE = 1,   /* the changed regions were written into the file */
    AG4_SAVE_REBUILD = 2     /* a new file was written next to the original and replaced it */
};

typedef struct {
    int32_t struct_size;      /* set by the caller to sizeof(ag4_save_report) */
    int32_t strategy;         /* AG4_SAVE_* */
    int64_t bytes_written;    /* in place: the bytes of the changed regions; rebuild: the size of the new file; 0 for AG4_SAVE_NONE */
    int32_t warning_count;
    int32_t info_count;
} ag4_save_report;

/* Sets a general field (AG4_FIELD_*) to a UTF-8 value, "" included, or removes it.  The change is kept in the handle (AG4_STATE_MODIFIED) until
   ag4_save_changes or ag4_discard_changes; ag4_get_field still reads the file as it was analyzed.  A later change of the same field replaces
   the earlier one.  Year and Date are one value in a tag: Date decides when both are set (in MP4 and ASF files the later call), and a Year set after Date
   was removed is written; a removal of Date after it takes both.  AG4_INVALID_ARGUMENT for AG4_FIELD_NONE, an unknown field, a NULL or invalid UTF-8 value; AG4_LIMIT_EXCEEDED for a value above
   AG4_OPT_MAX_TAG_SIZE; AG4_UNSUPPORTED for a file type that cannot be written (only MPEG audio, FLAC, WAV, AIFF, Monkey's Audio, WavPack, TTA, Musepack, raw AAC, MP4, Ogg and ASF files can) and
   while the Write list of the handle's rules names no tag; AG4_BUSY if another call runs on the handle; AG4_WRONG_STATE for an invalid handle.  The field calls and the calls per tag
   go into one set of changes, and the later call wins (concept 9).
   Which tags take the field, the rules say (AG4_OPT_TAGS_*), those of the configuration the save uses.  While their lists are empty, raw AAC files write the APE tag and the ID3v1 tag that
   are there, and a new ID3v2 tag when there is none of the three; TTA and Musepack files the APE, ID3v2 and ID3v1 tags that are there, and a new APE tag when there is none of the three
   (the gain in the stream of a Musepack file stays: a set of a ReplayGain field gives an info when there is one); Ogg files the comment; MP4 files every kind of metadata the movie holds, and new iTunes metadata when it holds none; ASF
   files the Content Description and the Extended Content Description Object, made where missing, and the two metadata objects that are there.  By a list, and in these six file types,
   the save is AG4_UNSUPPORTED when no tag of the list takes a field; a value only some of the tags can hold is left out of the others, with a warning.
   In Monkey's Audio and WavPack files the fields go into the APE tag at the end, else into a new APE v2 tag (removals alone make none); the ID3v1 tag follows AG4_OPT_SECONDARY_TAGS; an ID3v2 tag in front and a
   Lyrics3 tag stay, with a warning when they still hold a removed field.  The save is AG4_UNSUPPORTED while an APE tag at the start of the file (also when a call per tag changes it), a damaged or an unreadable APE tag stays
   (ag4_remove_tag of it in the same set lifts that), and AG4_VALUE_NOT_REPRESENTABLE for "" and, in an APE v1 tag, for a value that is not ASCII. */
AG4_API ag4_status AG4_CALL ag4_set_field(ag4_file *file, int32_t field, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_remove_field(ag4_file *file, int32_t field, ag4_error **err);
/* The same for a field by its name (ag4_get_named_field); both kinds go into one set and one save. */
AG4_API ag4_status AG4_CALL ag4_set_named_field(ag4_file *file, const char *name_utf8, const char *value_utf8, ag4_error **err);
AG4_API ag4_status AG4_CALL ag4_remove_named_field(ag4_file *file, const char *name_utf8, ag4_error **err);
/* *changed is 1 if changes are waiting to be saved.  Can be called on an invalid handle. */
AG4_API ag4_status AG4_CALL ag4_has_changes(const ag4_file *file, int32_t *changed);
/* Drops the changes (back to AG4_STATE_ANALYZED); no changes is fine. */
AG4_API ag4_status AG4_CALL ag4_discard_changes(ag4_file *file, ag4_error **err);
/* Writes the changes into the file the handle analyzed (the only file it can write), checks the result with the reader of the format, and
   leaves the handle in AG4_STATE_ANALYZED with the model of the written file (IDs of before are not valid).  Without changes, or with changes that change no byte, it writes nothing
   and reports AG4_SAVE_NONE: the IDs of the file stay valid, those of tags and items the changes created are gone.  report may be NULL (else report->struct_size is checked).  AG4_OK_WITH_WARNINGS if the save worked and left
   warnings (in the error object; ag4_get_save_messages has them all).  A save that fails before the replacement leaves the file as it was and
   the changes in the handle (AG4_STATE_MODIFIED); AG4_FILE_CHANGED (the file is not the one that was analyzed), or a failed in-place write,
   makes the handle AG4_STATE_INVALID.  AG4_UNSUPPORTED for a handle with custom I/O (it cannot be saved) and for a file type that cannot be
   written; AG4_LOCKED, AG4_HARD_LINKED, AG4_READ_ONLY_FILE, AG4_VERIFICATION_FAILED, AG4_WRITE_FAILED, AG4_CANCELLED as the failures of the
   writing say.  The save uses options->config if it is set, else the configuration of the handle.  options may be NULL. */
AG4_API ag4_status AG4_CALL ag4_save_changes(ag4_file *file, const ag4_call_options *options, ag4_save_report *report, ag4_error **err);
/* The warnings and infos of the last save of the handle as text, one per line "warning	<text>" or "info	<text>" (the size-query protocol of
   the strings).  Empty before the first save. */
AG4_API ag4_status AG4_CALL ag4_get_save_messages(const ag4_file *file, char *buf, int32_t buf_size, int32_t *needed, ag4_error **err);

/* ---- the audio digest (concept 8) ---------------------------------------------------------------------------------------- */

/* The scheme of the definition of the audio ranges the digest covers; a change of a definition increments it. */
enum { AG4_DIGEST_SCHEME = 1 };

/* The hash of the bytes that carry the coded audio (the exact audio ranges, concept 8): tags, padding and header frames are not part of it.
   algorithm: AG4_DIGEST_MD5 (16 bytes), _SHA256 (32), _XXHASH3_128 (16, the canonical byte order); 0 takes AG4_OPT_DIGEST_ALGORITHM from
   options->config if it is set, else from the configuration of the handle.  The file is read again with AG4_OPT_COPY_BLOCK_SIZE blocks; its
   identity is checked before and after (AG4_FILE_CHANGED); options->progress is called after every block (AG4_CANCELLED if it returns non-zero,
   or after AG4_OPT_CANCEL_AFTER_MS).  out_size below the size of the value gives AG4_BUFFER_TOO_SMALL and leaves out untouched.  *scheme
   receives AG4_DIGEST_SCHEME (scheme may be NULL).  options may be NULL. */
AG4_API ag4_status AG4_CALL ag4_audio_digest(const ag4_file *file, int32_t algorithm, const ag4_call_options *options, uint8_t *out,
                                             int32_t out_size, int32_t *scheme, ag4_error **err);

/* Analyzes count files (UTF-8 paths) on AG4_OPT_BATCH_THREADS threads (0 = the number of cores, never more than count).  files[i] and
   statuses[i] receive the handle (or NULL) and the status that ag4_open would give for paths_utf8[i]; each handle is closed by the caller.
   Returns AG4_OK if every file was analyzed, AG4_OK_WITH_WARNINGS if at least one status is a failure, AG4_CANCELLED if options->progress
   returned non-zero or AG4_OPT_CANCEL_AFTER_MS passed: the files finished before keep their handles, the others are NULL with AG4_CANCELLED.
   options->progress is called on the calling thread only, with done = the files finished and total = count, first (0, count).  options->io
   must be NULL (AG4_INVALID_ARGUMENT).  AG4_INVALID_ARGUMENT for count < 0 or null arrays leaves files and statuses untouched; count 0 is
   AG4_OK.  options may be NULL. */
AG4_API ag4_status AG4_CALL ag4_batch_analyze(const char *const *paths_utf8, int32_t count, const ag4_call_options *options, ag4_file **files,
                                              ag4_status *statuses, ag4_error **err);

/* Decodes bytes in an encoding (AG4_ENCODING_*) to UTF-8, as the tag codecs do: invalid sequences become U+FFFD, a byte order mark is
   removed.  The size-query protocol of the strings. */
AG4_API ag4_status AG4_CALL ag4_decode_text(const uint8_t *bytes, int32_t size, int32_t encoding, char *buf, int32_t buf_size, int32_t *needed,
                                            ag4_error **err);

#ifdef __cplusplus
}
#endif

#endif /* AG4_H */
