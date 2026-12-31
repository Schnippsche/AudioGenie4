Attribute VB_Name = "modAudioGenie4"
' SPDX-License-Identifier: LGPL-2.1-or-later
' AudioGenie4 for Visual Basic 6: this module and the class clsAudioFile.cls.  Add both to the project and put the 32-bit ag4.dll next to the program.
' clsAudioFile is the class to start with; the functions below are those of ag4.h, where all of them are described.
' A 64-bit number (IDs, sizes, times) is a Currency that holds the number / 10000: Ag4ToNumber and Ag4FromNumber convert.  IDs are passed on as they are.
Option Explicit

' AG4-GENERATED-BEGIN (bindings/generate.py)
Public Const AG4_OK As Long = 0
Public Const AG4_OK_WITH_WARNINGS As Long = 1
Public Const AG4_NOT_FOUND As Long = -100
Public Const AG4_ACCESS_DENIED As Long = -101
Public Const AG4_SHARING_VIOLATION As Long = -102
Public Const AG4_LOCKED As Long = -103
Public Const AG4_FILE_CHANGED As Long = -104
Public Const AG4_NOT_REGULAR_FILE As Long = -105
Public Const AG4_UNSUPPORTED_FORMAT As Long = -106
Public Const AG4_INVALID_STRUCTURE As Long = -107
Public Const AG4_TRUNCATED As Long = -108
Public Const AG4_UNSUPPORTED As Long = -109
Public Const AG4_ENCRYPTED As Long = -110
Public Const AG4_LIMIT_EXCEEDED As Long = -111
Public Const AG4_WORK_BUDGET_EXCEEDED As Long = -112
Public Const AG4_LINK_REFUSED As Long = -113
Public Const AG4_IO_ERROR As Long = -114
Public Const AG4_DISK_FULL As Long = -200
Public Const AG4_QUOTA_EXCEEDED As Long = -201
Public Const AG4_WRITE_FAILED As Long = -202
Public Const AG4_DIRECTORY_NOT_WRITABLE As Long = -203
Public Const AG4_READ_ONLY_FILE As Long = -204
Public Const AG4_HARD_LINKED As Long = -205
Public Const AG4_REPLACE_FAILED As Long = -206
Public Const AG4_REPLACE_INCOMPLETE As Long = -207
Public Const AG4_NEEDS_REBUILD As Long = -208
Public Const AG4_VERIFICATION_FAILED As Long = -209
Public Const AG4_VALUE_TOO_LARGE As Long = -210
Public Const AG4_VALUE_NOT_REPRESENTABLE As Long = -211
Public Const AG4_INVALID_ARGUMENT As Long = -300
Public Const AG4_BUFFER_TOO_SMALL As Long = -301
Public Const AG4_WRONG_STATE As Long = -302
Public Const AG4_BUSY As Long = -303
Public Const AG4_CANCELLED As Long = -304
Public Const AG4_TIMEOUT As Long = -305
Public Const AG4_OUT_OF_MEMORY As Long = -306
Public Const AG4_NOT_AVAILABLE As Long = -307
Public Const AG4_ALREADY_EXISTS As Long = -308
Public Const AG4_INTERNAL As Long = -900
Public Const AG4_CAP_OFD_LOCKS As Long = 1
Public Const AG4_CAP_BLOCK_CLONING As Long = 2
Public Const AG4_CAP_FORMAT_MPEG_AUDIO As Long = 1
Public Const AG4_CAP_FORMAT_WAV As Long = 2
Public Const AG4_CAP_FORMAT_RF64 As Long = 4
Public Const AG4_CAP_FORMAT_RIFX As Long = 8
Public Const AG4_CAP_FORMAT_AIFF As Long = 16
Public Const AG4_CAP_FORMAT_BW64 As Long = 32
Public Const AG4_CAP_FORMAT_FLAC As Long = 64
Public Const AG4_CAP_FORMAT_MP4 As Long = 128
Public Const AG4_CAP_FORMAT_ASF As Long = 256
Public Const AG4_CAP_FORMAT_MONKEYS_AUDIO As Long = 512
Public Const AG4_CAP_FORMAT_WAVPACK As Long = 1024
Public Const AG4_CAP_FORMAT_OGG As Long = 2048
Public Const AG4_CAP_FORMAT_AAC As Long = 4096
Public Const AG4_CAP_FORMAT_TTA As Long = 8192
Public Const AG4_CAP_FORMAT_MUSEPACK As Long = 16384
Public Const AG4_OPT_MAX_TAG_SIZE As Long = 100
Public Const AG4_OPT_MAX_PICTURE_SIZE As Long = 101
Public Const AG4_OPT_MAX_PICTURES_PER_FILE As Long = 102
Public Const AG4_OPT_MAX_TAGS_PER_FILE As Long = 103
Public Const AG4_OPT_MAX_ITEMS_PER_TAG As Long = 104
Public Const AG4_OPT_MAX_DECOMPRESSED_PER_TAG As Long = 105
Public Const AG4_OPT_MAX_NESTING_DEPTH As Long = 106
Public Const AG4_OPT_MAX_CHAPTER_NODES As Long = 107
Public Const AG4_OPT_MAX_MEMORY_PER_HANDLE As Long = 108
Public Const AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE As Long = 109
Public Const AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS As Long = 110
Public Const AG4_OPT_MAX_MP4_SAMPLE_RANGES As Long = 111
Public Const AG4_OPT_MAX_OGG_PAGES As Long = 112
Public Const AG4_OPT_CANCEL_AFTER_MS As Long = 113
Public Const AG4_OPT_LINKS As Long = 200
Public Const AG4_OPT_MAX_LINKED_FILE_SIZE As Long = 201
Public Const AG4_OPT_LINK_BASE_DIRECTORY As Long = 202
Public Const AG4_OPT_TEXT_FALLBACK As Long = 300
Public Const AG4_OPT_EXACT_FRAME_SCAN As Long = 301
Public Const AG4_OPT_WRITE As Long = 400
Public Const AG4_OPT_SECONDARY_TAGS As Long = 401
Public Const AG4_OPT_ID3V2_VERSION As Long = 402
Public Const AG4_OPT_ID3V2_ENCODING As Long = 403
Public Const AG4_OPT_PADDING_ID3V2 As Long = 404
Public Const AG4_OPT_PADDING_MP4 As Long = 405
Public Const AG4_OPT_PADDING_FLAC As Long = 406
Public Const AG4_OPT_PADDING_ASF As Long = 407
Public Const AG4_OPT_PADDING_OPUS_TAGS As Long = 408
Public Const AG4_OPT_MAX_PADDING As Long = 409
Public Const AG4_OPT_VERIFY As Long = 410
Public Const AG4_OPT_SYNC_TO_DISK As Long = 411
Public Const AG4_OPT_KEEP_MODIFICATION_TIME As Long = 412
Public Const AG4_OPT_ALLOW_BREAKING_HARD_LINKS As Long = 413
Public Const AG4_OPT_LOCK_TIMEOUT_MS As Long = 414
Public Const AG4_OPT_ALIGN_FOR_BLOCK_CLONING As Long = 415
Public Const AG4_OPT_PADDING_RIFF As Long = 416
Public Const AG4_OPT_READ_BLOCK_SIZE As Long = 500
Public Const AG4_OPT_COPY_BLOCK_SIZE As Long = 501
Public Const AG4_OPT_USE_BLOCK_CLONING As Long = 502
Public Const AG4_OPT_BATCH_THREADS As Long = 503
Public Const AG4_OPT_DIGEST_ALGORITHM As Long = 600
Public Const AG4_OPT_LOG_LEVEL As Long = 601
Public Const AG4_OPT_TAGS_MP3_READ As Long = 700
Public Const AG4_OPT_TAGS_MP3_WRITE As Long = 701
Public Const AG4_OPT_TAGS_MP3_REMOVE As Long = 702
Public Const AG4_OPT_TAGS_AAC_READ As Long = 710
Public Const AG4_OPT_TAGS_AAC_WRITE As Long = 711
Public Const AG4_OPT_TAGS_AAC_REMOVE As Long = 712
Public Const AG4_OPT_TAGS_APE_READ As Long = 720
Public Const AG4_OPT_TAGS_APE_WRITE As Long = 721
Public Const AG4_OPT_TAGS_APE_REMOVE As Long = 722
Public Const AG4_OPT_TAGS_WAVPACK_READ As Long = 730
Public Const AG4_OPT_TAGS_WAVPACK_WRITE As Long = 731
Public Const AG4_OPT_TAGS_WAVPACK_REMOVE As Long = 732
Public Const AG4_OPT_TAGS_FLAC_READ As Long = 740
Public Const AG4_OPT_TAGS_FLAC_WRITE As Long = 741
Public Const AG4_OPT_TAGS_FLAC_REMOVE As Long = 742
Public Const AG4_OPT_TAGS_OGG_READ As Long = 750
Public Const AG4_OPT_TAGS_OGG_WRITE As Long = 751
Public Const AG4_OPT_TAGS_OGG_REMOVE As Long = 752
Public Const AG4_OPT_TAGS_WAV_READ As Long = 760
Public Const AG4_OPT_TAGS_WAV_WRITE As Long = 761
Public Const AG4_OPT_TAGS_WAV_REMOVE As Long = 762
Public Const AG4_OPT_TAGS_AIFF_READ As Long = 770
Public Const AG4_OPT_TAGS_AIFF_WRITE As Long = 771
Public Const AG4_OPT_TAGS_AIFF_REMOVE As Long = 772
Public Const AG4_OPT_TAGS_MP4_READ As Long = 780
Public Const AG4_OPT_TAGS_MP4_WRITE As Long = 781
Public Const AG4_OPT_TAGS_MP4_REMOVE As Long = 782
Public Const AG4_OPT_TAGS_ASF_READ As Long = 790
Public Const AG4_OPT_TAGS_ASF_WRITE As Long = 791
Public Const AG4_OPT_TAGS_ASF_REMOVE As Long = 792
Public Const AG4_OPT_TAGS_TTA_READ As Long = 800
Public Const AG4_OPT_TAGS_TTA_WRITE As Long = 801
Public Const AG4_OPT_TAGS_TTA_REMOVE As Long = 802
Public Const AG4_OPT_TAGS_MUSEPACK_READ As Long = 810
Public Const AG4_OPT_TAGS_MUSEPACK_WRITE As Long = 811
Public Const AG4_OPT_TAGS_MUSEPACK_REMOVE As Long = 812
Public Const AG4_LINKS_OFF As Long = 1
Public Const AG4_LINKS_LOCAL_FILES As Long = 2
Public Const AG4_LINKS_ANY As Long = 3
Public Const AG4_TEXT_FALLBACK_WINDOWS1252 As Long = 1
Public Const AG4_TEXT_FALLBACK_LATIN1 As Long = 2
Public Const AG4_TEXT_FALLBACK_UTF8_STRICT As Long = 3
Public Const AG4_WRITE_AUTO As Long = 1
Public Const AG4_WRITE_ALWAYS_REBUILD As Long = 2
Public Const AG4_WRITE_IN_PLACE_ONLY As Long = 3
Public Const AG4_SECONDARY_SYNC_EXISTING As Long = 1
Public Const AG4_SECONDARY_LEAVE As Long = 2
Public Const AG4_SECONDARY_REMOVE As Long = 3
Public Const AG4_ID3V2_LATIN1 As Long = 1
Public Const AG4_ID3V2_UTF16 As Long = 2
Public Const AG4_ID3V2_UTF16BE As Long = 3
Public Const AG4_ID3V2_UTF8 As Long = 4
Public Const AG4_VERIFY_FULL As Long = 1
Public Const AG4_VERIFY_STRUCTURE As Long = 2
Public Const AG4_DIGEST_FROM_CONFIG As Long = 0
Public Const AG4_DIGEST_MD5 As Long = 1
Public Const AG4_DIGEST_SHA256 As Long = 2
Public Const AG4_DIGEST_XXHASH3_128 As Long = 3
Public Const AG4_LOG_OFF As Long = 0
Public Const AG4_LOG_ERROR As Long = 1
Public Const AG4_LOG_WARNING As Long = 2
Public Const AG4_LOG_INFO As Long = 3
Public Const AG4_LOG_DEBUG As Long = 4
Public Const AG4_CONTAINER_UNKNOWN As Long = 0
Public Const AG4_CONTAINER_MPEG_AUDIO As Long = 1
Public Const AG4_CONTAINER_MP4 As Long = 2
Public Const AG4_CONTAINER_FLAC As Long = 3
Public Const AG4_CONTAINER_OGG As Long = 4
Public Const AG4_CONTAINER_WAV As Long = 5
Public Const AG4_CONTAINER_RF64 As Long = 6
Public Const AG4_CONTAINER_RIFX As Long = 7
Public Const AG4_CONTAINER_ASF As Long = 8
Public Const AG4_CONTAINER_MONKEYS_AUDIO As Long = 9
Public Const AG4_CONTAINER_WAVPACK As Long = 10
Public Const AG4_CONTAINER_TTA As Long = 11
Public Const AG4_CONTAINER_MUSEPACK As Long = 12
Public Const AG4_CONTAINER_AAC_ADTS As Long = 13
Public Const AG4_CONTAINER_AAC_ADIF As Long = 14
Public Const AG4_CONTAINER_AIFF As Long = 15
Public Const AG4_CONTAINER_BW64 As Long = 16
Public Const AG4_CODEC_UNKNOWN As Long = 0
Public Const AG4_CODEC_OTHER As Long = 1
Public Const AG4_CODEC_MP1 As Long = 2
Public Const AG4_CODEC_MP2 As Long = 3
Public Const AG4_CODEC_MP3 As Long = 4
Public Const AG4_CODEC_AAC As Long = 5
Public Const AG4_CODEC_ALAC As Long = 6
Public Const AG4_CODEC_FLAC As Long = 7
Public Const AG4_CODEC_VORBIS As Long = 8
Public Const AG4_CODEC_OPUS As Long = 9
Public Const AG4_CODEC_PCM As Long = 10
Public Const AG4_CODEC_PCM_FLOAT As Long = 11
Public Const AG4_CODEC_ALAW As Long = 12
Public Const AG4_CODEC_MULAW As Long = 13
Public Const AG4_CODEC_ADPCM As Long = 14
Public Const AG4_CODEC_AC3 As Long = 15
Public Const AG4_CODEC_WMA As Long = 16
Public Const AG4_CODEC_WMA_PRO As Long = 17
Public Const AG4_CODEC_WMA_LOSSLESS As Long = 18
Public Const AG4_CODEC_APE As Long = 19
Public Const AG4_CODEC_WAVPACK As Long = 20
Public Const AG4_CODEC_TTA As Long = 21
Public Const AG4_CODEC_MUSEPACK As Long = 22
Public Const AG4_CODEC_EAC3 As Long = 23
Public Const AG4_CODEC_SPEEX As Long = 24
Public Const AG4_CHANNEL_MODE_UNKNOWN As Long = 0
Public Const AG4_CHANNEL_MODE_MONO As Long = 1
Public Const AG4_CHANNEL_MODE_STEREO As Long = 2
Public Const AG4_CHANNEL_MODE_JOINT_STEREO As Long = 3
Public Const AG4_CHANNEL_MODE_DUAL_CHANNEL As Long = 4
Public Const AG4_CHANNEL_MODE_MULTICHANNEL As Long = 5
Public Const AG4_TAG_NONE As Long = 0
Public Const AG4_TAG_ID3V1 As Long = 1
Public Const AG4_TAG_ID3V2_2 As Long = 2
Public Const AG4_TAG_ID3V2_3 As Long = 3
Public Const AG4_TAG_ID3V2_4 As Long = 4
Public Const AG4_TAG_APE1 As Long = 5
Public Const AG4_TAG_APE2 As Long = 6
Public Const AG4_TAG_LYRICS3V1 As Long = 7
Public Const AG4_TAG_LYRICS3V2 As Long = 8
Public Const AG4_TAG_VORBIS_COMMENT As Long = 9
Public Const AG4_TAG_MP4_ILST As Long = 10
Public Const AG4_TAG_ASF_CONTENT As Long = 11
Public Const AG4_TAG_ASF_EXTENDED As Long = 12
Public Const AG4_TAG_ASF_METADATA_LIBRARY As Long = 13
Public Const AG4_TAG_RIFF_INFO As Long = 14
Public Const AG4_TAG_RIFF_BEXT As Long = 15
Public Const AG4_TAG_RIFF_CART As Long = 16
Public Const AG4_TAG_RIFF_DISP As Long = 17
Public Const AG4_TAG_ID3V2_IN_CONTAINER As Long = 18
Public Const AG4_TAG_AIFF_TEXT As Long = 19
Public Const AG4_TAG_FLAC_PICTURES As Long = 20
Public Const AG4_TAG_MP4_MDTA As Long = 21
Public Const AG4_TAG_MP4_UDTA As Long = 22
Public Const AG4_TAG_3GPP_ASSET As Long = 23
Public Const AG4_TAG_MP4_CHAPTERS As Long = 24
Public Const AG4_TAG_ASF_METADATA As Long = 25
Public Const AG4_TAG_MUSEPACK_CHAPTERS As Long = 26
Public Const AG4_TAG_MUSEPACK_GAIN As Long = 27
Public Const AG4_TAG_POSITION_UNKNOWN As Long = 0
Public Const AG4_TAG_POSITION_START As Long = 1
Public Const AG4_TAG_POSITION_END As Long = 2
Public Const AG4_TAG_POSITION_INSIDE As Long = 3
Public Const AG4_FIELD_NONE As Long = 0
Public Const AG4_FIELD_TITLE As Long = 1
Public Const AG4_FIELD_ARTIST As Long = 2
Public Const AG4_FIELD_ALBUM As Long = 3
Public Const AG4_FIELD_ALBUM_ARTIST As Long = 4
Public Const AG4_FIELD_COMPOSER As Long = 5
Public Const AG4_FIELD_GENRE As Long = 6
Public Const AG4_FIELD_YEAR As Long = 7
Public Const AG4_FIELD_DATE As Long = 8
Public Const AG4_FIELD_TRACK As Long = 9
Public Const AG4_FIELD_TRACK_TOTAL As Long = 10
Public Const AG4_FIELD_DISC As Long = 11
Public Const AG4_FIELD_DISC_TOTAL As Long = 12
Public Const AG4_FIELD_COMMENT As Long = 13
Public Const AG4_FIELD_LYRICS As Long = 14
Public Const AG4_FIELD_COPYRIGHT As Long = 15
Public Const AG4_FIELD_ENCODER As Long = 16
Public Const AG4_FIELD_BPM As Long = 17
Public Const AG4_FIELD_ISRC As Long = 18
Public Const AG4_FIELD_COMPILATION As Long = 19
Public Const AG4_FIELD_RATING As Long = 20
Public Const AG4_FIELD_REPLAYGAIN_TRACK As Long = 21
Public Const AG4_FIELD_REPLAYGAIN_ALBUM As Long = 22
Public Const AG4_PICTURE_OTHER As Long = 0
Public Const AG4_PICTURE_FILE_ICON_32 As Long = 1
Public Const AG4_PICTURE_OTHER_FILE_ICON As Long = 2
Public Const AG4_PICTURE_FRONT_COVER As Long = 3
Public Const AG4_PICTURE_BACK_COVER As Long = 4
Public Const AG4_PICTURE_LEAFLET As Long = 5
Public Const AG4_PICTURE_MEDIA As Long = 6
Public Const AG4_PICTURE_LEAD_ARTIST As Long = 7
Public Const AG4_PICTURE_ARTIST As Long = 8
Public Const AG4_PICTURE_CONDUCTOR As Long = 9
Public Const AG4_PICTURE_BAND As Long = 10
Public Const AG4_PICTURE_COMPOSER As Long = 11
Public Const AG4_PICTURE_LYRICIST As Long = 12
Public Const AG4_PICTURE_RECORDING_LOCATION As Long = 13
Public Const AG4_PICTURE_DURING_RECORDING As Long = 14
Public Const AG4_PICTURE_DURING_PERFORMANCE As Long = 15
Public Const AG4_PICTURE_SCREEN_CAPTURE As Long = 16
Public Const AG4_PICTURE_BRIGHT_FISH As Long = 17
Public Const AG4_PICTURE_ILLUSTRATION As Long = 18
Public Const AG4_PICTURE_BAND_LOGO As Long = 19
Public Const AG4_PICTURE_PUBLISHER_LOGO As Long = 20
Public Const AG4_IMAGE_UNKNOWN As Long = 0
Public Const AG4_IMAGE_JPEG As Long = 1
Public Const AG4_IMAGE_PNG As Long = 2
Public Const AG4_IMAGE_GIF As Long = 3
Public Const AG4_IMAGE_BMP As Long = 4
Public Const AG4_IMAGE_TIFF As Long = 5
Public Const AG4_IMAGE_WEBP As Long = 6
Public Const AG4_IMAGE_AVIF As Long = 7
Public Const AG4_IMAGE_HEIF As Long = 8
Public Const AG4_IMAGE_LINK As Long = 9
Public Const AG4_STATE_ANALYZED As Long = 1
Public Const AG4_STATE_MODIFIED As Long = 2
Public Const AG4_STATE_SAVING As Long = 3
Public Const AG4_STATE_INVALID As Long = 4
Public Const AG4_ITEM_TEXT As Long = 1
Public Const AG4_ITEM_URL As Long = 2
Public Const AG4_ITEM_COMMENT As Long = 3
Public Const AG4_ITEM_LYRICS As Long = 4
Public Const AG4_ITEM_PICTURE As Long = 5
Public Const AG4_ITEM_NUMBER As Long = 6
Public Const AG4_ITEM_BINARY As Long = 7
Public Const AG4_ITEM_CHAPTER As Long = 8
Public Const AG4_ITEM_OPAQUE As Long = 9
Public Const AG4_ENCODING_LATIN1 As Long = 1
Public Const AG4_ENCODING_WINDOWS1252 As Long = 2
Public Const AG4_ENCODING_UTF16 As Long = 3
Public Const AG4_ENCODING_UTF16BE As Long = 4
Public Const AG4_ENCODING_UTF8 As Long = 5
Public Const AG4_ENCODING_FALLBACK As Long = 6
Public Const AG4_TRANSFORM_UNSYNC As Long = 1
Public Const AG4_TRANSFORM_ZLIB As Long = 2
Public Const AG4_TRANSFORM_BASE64 As Long = 4
Public Const AG4_TRANSFORM_OGG_PAGES As Long = 8
Public Const AG4_VALUE_BYTES As Long = 1
Public Const AG4_VALUE_RAW As Long = 2
Public Const AG4_ITEM_KEY As Long = 1
Public Const AG4_ITEM_DESCRIPTION As Long = 2
Public Const AG4_ITEM_LANGUAGE As Long = 3
Public Const AG4_ITEM_MIME As Long = 4
Public Const AG4_PICTURE_TEXT_MIME As Long = 1
Public Const AG4_PICTURE_TEXT_DESCRIPTION As Long = 2
Public Const AG4_PICTURE_TEXT_LINK As Long = 3
Public Const AG4_SAVE_NONE As Long = 0
Public Const AG4_SAVE_IN_PLACE As Long = 1
Public Const AG4_SAVE_REBUILD As Long = 2
Public Const AG4_DIGEST_SCHEME As Long = 1

Public Type Ag4ErrorInfo
    struct_size As Long
    status As Long
    file_position As Currency
    warning_count As Long
    reserved As Long
End Type

Public Type Ag4CapabilitiesInfo
    struct_size As Long
    flags As Long
    formats As Long
    reserved As Long
End Type

Public Type Ag4Io
    struct_size As Long
    reserved As Long
    user As Long
    size As Long
    read_at As Long
    extension_hint As Long
End Type

Public Type Ag4Identity
    struct_size As Long
    container As Long
    codec As Long
    confidence As Long
    raw_codec_id As Long
    version As Long
    layer As Long
    profile As Long
End Type

Public Type Ag4CallOptions
    struct_size As Long
    reserved As Long
    config As Long
    io As Long
    progress As Long
    user As Long
End Type

Public Type Ag4AudioProperties
    struct_size As Long
    sample_rate As Long
    channels As Long
    channel_mode As Long
    speaker_mask As Long
    bits_per_sample As Long
    bitrate_nominal As Long
    bitrate_average As Long
    vbr As Long
    samples_exact As Long
    encoder_delay As Long
    encoder_padding As Long
    samples As Currency
    duration_ms As Currency
    audio_start As Currency
    audio_end As Currency
    rate_multiplier As Long
    reserved As Long
End Type

Public Type Ag4TagInfo
    struct_size As Long
    type_ As Long
    position_ As Long
    version_major As Long
    version_minor As Long
    damaged As Long
    item_count As Long
    picture_count As Long
    offset As Currency
    length As Currency
End Type

Public Type Ag4ItemInfo
    struct_size As Long
    kind As Long
    encoding As Long
    transform As Long
    text_count As Long
    number_count As Long
    child_count As Long
    value_type As Long
    tag_id As Currency
    parent_id As Currency
    raw_offset As Currency
    raw_length As Currency
    value_size As Currency
End Type

Public Type Ag4PictureInfo
    struct_size As Long
    type_ As Long
    image_format As Long
    width As Long
    height As Long
    depth As Long
    linked As Long
    reserved As Long
    tag_id As Currency
    item_id As Currency
    size As Currency
End Type

Public Type Ag4SaveReport
    struct_size As Long
    strategy As Long
    bytes_written As Currency
    warning_count As Long
    info_count As Long
End Type

' The functions of ag4.h.  Text and buffers are addresses (VarPtr); a 64-bit number is a Currency (the number / 10000).
Public Declare Function ag4_status_name Lib "ag4.dll" (ByVal status As Long) As Long
Public Declare Function ag4_error_get Lib "ag4.dll" (ByVal e As Long, ByRef out_ As Ag4ErrorInfo) As Long
Public Declare Function ag4_error_message Lib "ag4.dll" (ByVal e As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long) As Long
Public Declare Function ag4_error_structure_path Lib "ag4.dll" (ByVal e As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long) As Long
Public Declare Function ag4_error_warning Lib "ag4.dll" (ByVal e As Long, ByVal index As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long) As Long
Public Declare Sub ag4_error_free Lib "ag4.dll" (ByVal e As Long)
Public Declare Function ag4_version Lib "ag4.dll" () As Long
Public Declare Function ag4_abi_version Lib "ag4.dll" () As Long
Public Declare Function ag4_capabilities Lib "ag4.dll" (ByRef out_ As Ag4CapabilitiesInfo) As Long
Public Declare Function ag4_config_create Lib "ag4.dll" (ByRef out_ As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_set_int Lib "ag4.dll" (ByVal config As Long, ByVal option_ As Long, ByVal value As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_config_set_string Lib "ag4.dll" (ByVal config As Long, ByVal option_ As Long, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_get_int Lib "ag4.dll" (ByVal config As Long, ByVal option_ As Long, ByRef value As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_config_get_string Lib "ag4.dll" (ByVal config As Long, ByVal option_ As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_set_log_callback Lib "ag4.dll" (ByVal config As Long, ByVal fn As Long, ByVal user As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_load Lib "ag4.dll" (ByVal config As Long, ByVal text_utf8 As Long, ByVal length As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_save Lib "ag4.dll" (ByVal config As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_config_free Lib "ag4.dll" (ByVal config As Long) As Long
Public Declare Function ag4_close Lib "ag4.dll" (ByVal file_ As Long) As Long
Public Declare Function ag4_get_state Lib "ag4.dll" (ByVal file_ As Long, ByRef state As Long) As Long
Public Declare Function ag4_get_config Lib "ag4.dll" (ByVal file_ As Long, ByRef copy As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_set_tag_rules Lib "ag4.dll" (ByVal file_ As Long, ByVal config As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_recover Lib "ag4.dll" (ByVal directory_utf8 As Long, ByVal options As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_probe Lib "ag4.dll" (ByVal path_utf8 As Long, ByVal options As Long, ByRef out_ As Ag4Identity, ByRef err_ As Long) As Long
Public Declare Function ag4_open Lib "ag4.dll" (ByVal path_utf8 As Long, ByVal options As Long, ByRef out_ As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_open_w Lib "ag4.dll" (ByVal path_utf16 As Long, ByVal options As Long, ByRef out_ As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_identity Lib "ag4.dll" (ByVal file_ As Long, ByRef out_ As Ag4Identity, ByRef err_ As Long) As Long
Public Declare Function ag4_get_audio_properties Lib "ag4.dll" (ByVal file_ As Long, ByRef out_ As Ag4AudioProperties, ByRef err_ As Long) As Long
Public Declare Function ag4_get_diagnostics Lib "ag4.dll" (ByVal file_ As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_audio_ranges Lib "ag4.dll" (ByVal file_ As Long, ByVal options As Long, ByVal pairs As Long, ByVal max_pairs As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_field Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_field_count Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_field_value Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByVal index As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_field_tag Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByRef tag_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_get_named_field Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_named_field_count Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_named_field_value Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByVal index As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_edited_field Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_edited_named_field Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_tag_field Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal field As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_tag_field_count Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal field As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_tag_field_value Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal field As Long, ByVal index As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_list_tags Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_ids As Long, ByVal max As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_tag_info Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByRef out_ As Ag4TagInfo, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_tag Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_add_tag Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_type As Long, ByRef tag_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_set_tag_field Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal field As Long, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_tag_field Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal field As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_set_item_text Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal key_utf8 As Long, ByVal description_utf8 As Long, ByVal language As Long, ByVal value_utf8 As Long, ByRef item_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_set_item_bytes Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal key_utf8 As Long, ByVal description_utf8 As Long, ByVal value As Long, ByVal size As Long, ByRef item_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_append_item_text Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_replace_item_text Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_item Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_list_items Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal item_ids As Long, ByVal max As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_list_child_items Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal item_ids As Long, ByVal max As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_item_info Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByRef out_ As Ag4ItemInfo, ByRef err_ As Long) As Long
Public Declare Function ag4_get_item_string Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal which As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_item_text Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal index As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_item_number Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal index As Long, ByRef value As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_read_item_value Lib "ag4.dll" (ByVal file_ As Long, ByVal item_id As Currency, ByVal options As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef value_type As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_list_pictures Lib "ag4.dll" (ByVal file_ As Long, ByVal picture_ids As Long, ByVal max As Long, ByRef count As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_get_picture_info Lib "ag4.dll" (ByVal file_ As Long, ByVal picture_id As Currency, ByRef out_ As Ag4PictureInfo, ByRef err_ As Long) As Long
Public Declare Function ag4_get_picture_string Lib "ag4.dll" (ByVal file_ As Long, ByVal picture_id As Currency, ByVal which As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_read_picture Lib "ag4.dll" (ByVal file_ As Long, ByVal picture_id As Currency, ByVal options As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_add_picture Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal picture_type As Long, ByVal description_utf8 As Long, ByVal data As Long, ByVal size As Long, ByRef picture_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_add_picture_as Lib "ag4.dll" (ByVal file_ As Long, ByVal tag_id As Currency, ByVal picture_type As Long, ByVal mime_type As Long, ByVal description_utf8 As Long, ByVal width As Long, ByVal height As Long, ByVal depth As Long, ByVal colors As Long, ByVal data As Long, ByVal size As Long, ByRef picture_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_picture Lib "ag4.dll" (ByVal file_ As Long, ByVal picture_id As Currency, ByRef err_ As Long) As Long
Public Declare Function ag4_set_field Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_field Lib "ag4.dll" (ByVal file_ As Long, ByVal field As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_set_named_field Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByVal value_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_remove_named_field Lib "ag4.dll" (ByVal file_ As Long, ByVal name_utf8 As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_has_changes Lib "ag4.dll" (ByVal file_ As Long, ByRef changed As Long) As Long
Public Declare Function ag4_discard_changes Lib "ag4.dll" (ByVal file_ As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_save_changes Lib "ag4.dll" (ByVal file_ As Long, ByVal options As Long, ByRef report As Ag4SaveReport, ByRef err_ As Long) As Long
Public Declare Function ag4_get_save_messages Lib "ag4.dll" (ByVal file_ As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_audio_digest Lib "ag4.dll" (ByVal file_ As Long, ByVal algorithm As Long, ByVal options As Long, ByVal out_ As Long, ByVal out_size As Long, ByRef scheme As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_batch_analyze Lib "ag4.dll" (ByVal paths_utf8 As Long, ByVal count As Long, ByVal options As Long, ByVal files As Long, ByVal statuses As Long, ByRef err_ As Long) As Long
Public Declare Function ag4_decode_text Lib "ag4.dll" (ByVal bytes As Long, ByVal size As Long, ByVal encoding As Long, ByVal buf As Long, ByVal buf_size As Long, ByRef needed As Long, ByRef err_ As Long) As Long
' AG4-GENERATED-END

Private Declare Function MultiByteToWideChar Lib "kernel32" (ByVal CodePage As Long, ByVal dwFlags As Long, ByVal lpMultiByteStr As Long, ByVal cbMultiByte As Long, ByVal lpWideCharStr As Long, ByVal cchWideChar As Long) As Long
Private Declare Function WideCharToMultiByte Lib "kernel32" (ByVal CodePage As Long, ByVal dwFlags As Long, ByVal lpWideCharStr As Long, ByVal cchWideChar As Long, ByVal lpMultiByteStr As Long, ByVal cbMultiByte As Long, ByVal lpDefaultChar As Long, ByVal lpUsedDefaultChar As Long) As Long
Private Declare Function lstrlenA Lib "kernel32" (ByVal lpString As Long) As Long
Private Const CP_UTF8 As Long = 65001

' The base of the error numbers this binding raises: vbObjectError + AG4_ERROR_BASE - status.  Ag4LastStatus holds the status itself.
Public Const AG4_ERROR_BASE As Long = 4000
Public Ag4LastStatus As Long

' The number in a Currency that ag4 filled in.
Public Function Ag4ToNumber(ByVal value As Currency) As Variant
    Ag4ToNumber = CDec(value) * 10000
End Function

Public Function Ag4FromNumber(ByVal value As Variant) As Currency
    Ag4FromNumber = CCur(CDec(value) / 10000)
End Function

' A text as UTF-8 with a terminating zero.  Pass VarPtr(bytes(0)).
Public Function Ag4Utf8(ByVal text As String) As Byte()
    Dim bytes() As Byte, size As Long
    If InStr(text, vbNullChar) > 0 Then Err.Raise 5, "AudioGenie4", "a text for AudioGenie4 cannot hold a zero character"
    If Len(text) = 0 Then
        ReDim bytes(0)
    Else
        size = WideCharToMultiByte(CP_UTF8, 0, StrPtr(text), Len(text), 0, 0, 0, 0)
        ReDim bytes(size)
        WideCharToMultiByte CP_UTF8, 0, StrPtr(text), Len(text), VarPtr(bytes(0)), size, 0, 0
    End If
    Ag4Utf8 = bytes
End Function

' The text at an address, size bytes of UTF-8.
Public Function Ag4Text(ByVal address As Long, ByVal size As Long) As String
    Dim length As Long
    If address = 0 Or size <= 0 Then Exit Function
    length = MultiByteToWideChar(CP_UTF8, 0, address, size, 0, 0)
    Ag4Text = String$(length, vbNullChar)
    MultiByteToWideChar CP_UTF8, 0, address, size, StrPtr(Ag4Text), length
End Function

Public Function Ag4StatusName(ByVal status As Long) As String
    Dim address As Long
    address = ag4_status_name(status)
    Ag4StatusName = Ag4Text(address, lstrlenA(address))
End Function

Public Function Ag4LibraryVersion() As String
    Dim v As Long
    v = ag4_version()
    Ag4LibraryVersion = (v \ 10000) & "." & ((v \ 100) Mod 100) & "." & (v Mod 100)
End Function

' Frees the error object and raises an error when the status is one.
Public Sub Ag4Check(ByVal status As Long, ByVal errorHandle As Long)
    Dim buffer() As Byte, needed As Long, message As String
    Ag4LastStatus = status
    If errorHandle <> 0 Then
        If status < 0 Then
            If ag4_error_message(errorHandle, 0, 0, needed) >= 0 And needed > 1 Then
                ReDim buffer(needed - 1)
                If ag4_error_message(errorHandle, VarPtr(buffer(0)), needed, needed) >= 0 Then message = ": " & Ag4Text(VarPtr(buffer(0)), needed - 1)
            End If
        End If
        ag4_error_free errorHandle
    End If
    If status < 0 Then Err.Raise vbObjectError + AG4_ERROR_BASE - status, "AudioGenie4", Ag4StatusName(status) & message
End Sub
