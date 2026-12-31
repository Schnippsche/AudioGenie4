' SPDX-License-Identifier: LGPL-2.1-or-later
' AudioGenie4 for VB.NET: one source file, .NET Framework 4.5 or newer and every .NET.  Add it to a project and put ag4.dll of the same architecture next to the
' program.  AudioFile is the class to start with; Native has every function of ag4.h, where all of them are described.
Option Strict On
Option Explicit On
Option Infer On

Imports System
Imports System.Collections.Generic
Imports System.Runtime.InteropServices
Imports System.Text
Imports Microsoft.Win32.SafeHandles

Namespace AudioGenie4
    ' AG4-GENERATED-BEGIN (bindings/generate.py)
    ''' <summary>The constants of ag4.h without the prefix AG4_.</summary>
    Public NotInheritable Class Ag4
        Private Sub New()
        End Sub
        Public Const OK As Integer = 0
        Public Const OK_WITH_WARNINGS As Integer = 1
        Public Const NOT_FOUND As Integer = -100
        Public Const ACCESS_DENIED As Integer = -101
        Public Const SHARING_VIOLATION As Integer = -102
        Public Const LOCKED As Integer = -103
        Public Const FILE_CHANGED As Integer = -104
        Public Const NOT_REGULAR_FILE As Integer = -105
        Public Const UNSUPPORTED_FORMAT As Integer = -106
        Public Const INVALID_STRUCTURE As Integer = -107
        Public Const TRUNCATED As Integer = -108
        Public Const UNSUPPORTED As Integer = -109
        Public Const ENCRYPTED As Integer = -110
        Public Const LIMIT_EXCEEDED As Integer = -111
        Public Const WORK_BUDGET_EXCEEDED As Integer = -112
        Public Const LINK_REFUSED As Integer = -113
        Public Const IO_ERROR As Integer = -114
        Public Const DISK_FULL As Integer = -200
        Public Const QUOTA_EXCEEDED As Integer = -201
        Public Const WRITE_FAILED As Integer = -202
        Public Const DIRECTORY_NOT_WRITABLE As Integer = -203
        Public Const READ_ONLY_FILE As Integer = -204
        Public Const HARD_LINKED As Integer = -205
        Public Const REPLACE_FAILED As Integer = -206
        Public Const REPLACE_INCOMPLETE As Integer = -207
        Public Const NEEDS_REBUILD As Integer = -208
        Public Const VERIFICATION_FAILED As Integer = -209
        Public Const VALUE_TOO_LARGE As Integer = -210
        Public Const VALUE_NOT_REPRESENTABLE As Integer = -211
        Public Const INVALID_ARGUMENT As Integer = -300
        Public Const BUFFER_TOO_SMALL As Integer = -301
        Public Const WRONG_STATE As Integer = -302
        Public Const BUSY As Integer = -303
        Public Const CANCELLED As Integer = -304
        Public Const TIMEOUT As Integer = -305
        Public Const OUT_OF_MEMORY As Integer = -306
        Public Const NOT_AVAILABLE As Integer = -307
        Public Const ALREADY_EXISTS As Integer = -308
        Public Const INTERNAL As Integer = -900
        Public Const CAP_OFD_LOCKS As Integer = 1
        Public Const CAP_BLOCK_CLONING As Integer = 2
        Public Const CAP_FORMAT_MPEG_AUDIO As Integer = 1
        Public Const CAP_FORMAT_WAV As Integer = 2
        Public Const CAP_FORMAT_RF64 As Integer = 4
        Public Const CAP_FORMAT_RIFX As Integer = 8
        Public Const CAP_FORMAT_AIFF As Integer = 16
        Public Const CAP_FORMAT_BW64 As Integer = 32
        Public Const CAP_FORMAT_FLAC As Integer = 64
        Public Const CAP_FORMAT_MP4 As Integer = 128
        Public Const CAP_FORMAT_ASF As Integer = 256
        Public Const CAP_FORMAT_MONKEYS_AUDIO As Integer = 512
        Public Const CAP_FORMAT_WAVPACK As Integer = 1024
        Public Const CAP_FORMAT_OGG As Integer = 2048
        Public Const CAP_FORMAT_AAC As Integer = 4096
        Public Const CAP_FORMAT_TTA As Integer = 8192
        Public Const CAP_FORMAT_MUSEPACK As Integer = 16384
        Public Const OPT_MAX_TAG_SIZE As Integer = 100
        Public Const OPT_MAX_PICTURE_SIZE As Integer = 101
        Public Const OPT_MAX_PICTURES_PER_FILE As Integer = 102
        Public Const OPT_MAX_TAGS_PER_FILE As Integer = 103
        Public Const OPT_MAX_ITEMS_PER_TAG As Integer = 104
        Public Const OPT_MAX_DECOMPRESSED_PER_TAG As Integer = 105
        Public Const OPT_MAX_NESTING_DEPTH As Integer = 106
        Public Const OPT_MAX_CHAPTER_NODES As Integer = 107
        Public Const OPT_MAX_MEMORY_PER_HANDLE As Integer = 108
        Public Const OPT_MAX_SCAN_WITHOUT_STRUCTURE As Integer = 109
        Public Const OPT_MAX_SCAN_BYTES_PER_ANALYSIS As Integer = 110
        Public Const OPT_MAX_MP4_SAMPLE_RANGES As Integer = 111
        Public Const OPT_MAX_OGG_PAGES As Integer = 112
        Public Const OPT_CANCEL_AFTER_MS As Integer = 113
        Public Const OPT_LINKS As Integer = 200
        Public Const OPT_MAX_LINKED_FILE_SIZE As Integer = 201
        Public Const OPT_LINK_BASE_DIRECTORY As Integer = 202
        Public Const OPT_TEXT_FALLBACK As Integer = 300
        Public Const OPT_EXACT_FRAME_SCAN As Integer = 301
        Public Const OPT_WRITE As Integer = 400
        Public Const OPT_SECONDARY_TAGS As Integer = 401
        Public Const OPT_ID3V2_VERSION As Integer = 402
        Public Const OPT_ID3V2_ENCODING As Integer = 403
        Public Const OPT_PADDING_ID3V2 As Integer = 404
        Public Const OPT_PADDING_MP4 As Integer = 405
        Public Const OPT_PADDING_FLAC As Integer = 406
        Public Const OPT_PADDING_ASF As Integer = 407
        Public Const OPT_PADDING_OPUS_TAGS As Integer = 408
        Public Const OPT_MAX_PADDING As Integer = 409
        Public Const OPT_VERIFY As Integer = 410
        Public Const OPT_SYNC_TO_DISK As Integer = 411
        Public Const OPT_KEEP_MODIFICATION_TIME As Integer = 412
        Public Const OPT_ALLOW_BREAKING_HARD_LINKS As Integer = 413
        Public Const OPT_LOCK_TIMEOUT_MS As Integer = 414
        Public Const OPT_ALIGN_FOR_BLOCK_CLONING As Integer = 415
        Public Const OPT_PADDING_RIFF As Integer = 416
        Public Const OPT_READ_BLOCK_SIZE As Integer = 500
        Public Const OPT_COPY_BLOCK_SIZE As Integer = 501
        Public Const OPT_USE_BLOCK_CLONING As Integer = 502
        Public Const OPT_BATCH_THREADS As Integer = 503
        Public Const OPT_DIGEST_ALGORITHM As Integer = 600
        Public Const OPT_LOG_LEVEL As Integer = 601
        Public Const OPT_TAGS_MP3_READ As Integer = 700
        Public Const OPT_TAGS_MP3_WRITE As Integer = 701
        Public Const OPT_TAGS_MP3_REMOVE As Integer = 702
        Public Const OPT_TAGS_AAC_READ As Integer = 710
        Public Const OPT_TAGS_AAC_WRITE As Integer = 711
        Public Const OPT_TAGS_AAC_REMOVE As Integer = 712
        Public Const OPT_TAGS_APE_READ As Integer = 720
        Public Const OPT_TAGS_APE_WRITE As Integer = 721
        Public Const OPT_TAGS_APE_REMOVE As Integer = 722
        Public Const OPT_TAGS_WAVPACK_READ As Integer = 730
        Public Const OPT_TAGS_WAVPACK_WRITE As Integer = 731
        Public Const OPT_TAGS_WAVPACK_REMOVE As Integer = 732
        Public Const OPT_TAGS_FLAC_READ As Integer = 740
        Public Const OPT_TAGS_FLAC_WRITE As Integer = 741
        Public Const OPT_TAGS_FLAC_REMOVE As Integer = 742
        Public Const OPT_TAGS_OGG_READ As Integer = 750
        Public Const OPT_TAGS_OGG_WRITE As Integer = 751
        Public Const OPT_TAGS_OGG_REMOVE As Integer = 752
        Public Const OPT_TAGS_WAV_READ As Integer = 760
        Public Const OPT_TAGS_WAV_WRITE As Integer = 761
        Public Const OPT_TAGS_WAV_REMOVE As Integer = 762
        Public Const OPT_TAGS_AIFF_READ As Integer = 770
        Public Const OPT_TAGS_AIFF_WRITE As Integer = 771
        Public Const OPT_TAGS_AIFF_REMOVE As Integer = 772
        Public Const OPT_TAGS_MP4_READ As Integer = 780
        Public Const OPT_TAGS_MP4_WRITE As Integer = 781
        Public Const OPT_TAGS_MP4_REMOVE As Integer = 782
        Public Const OPT_TAGS_ASF_READ As Integer = 790
        Public Const OPT_TAGS_ASF_WRITE As Integer = 791
        Public Const OPT_TAGS_ASF_REMOVE As Integer = 792
        Public Const OPT_TAGS_TTA_READ As Integer = 800
        Public Const OPT_TAGS_TTA_WRITE As Integer = 801
        Public Const OPT_TAGS_TTA_REMOVE As Integer = 802
        Public Const OPT_TAGS_MUSEPACK_READ As Integer = 810
        Public Const OPT_TAGS_MUSEPACK_WRITE As Integer = 811
        Public Const OPT_TAGS_MUSEPACK_REMOVE As Integer = 812
        Public Const LINKS_OFF As Integer = 1
        Public Const LINKS_LOCAL_FILES As Integer = 2
        Public Const LINKS_ANY As Integer = 3
        Public Const TEXT_FALLBACK_WINDOWS1252 As Integer = 1
        Public Const TEXT_FALLBACK_LATIN1 As Integer = 2
        Public Const TEXT_FALLBACK_UTF8_STRICT As Integer = 3
        Public Const WRITE_AUTO As Integer = 1
        Public Const WRITE_ALWAYS_REBUILD As Integer = 2
        Public Const WRITE_IN_PLACE_ONLY As Integer = 3
        Public Const SECONDARY_SYNC_EXISTING As Integer = 1
        Public Const SECONDARY_LEAVE As Integer = 2
        Public Const SECONDARY_REMOVE As Integer = 3
        Public Const ID3V2_LATIN1 As Integer = 1
        Public Const ID3V2_UTF16 As Integer = 2
        Public Const ID3V2_UTF16BE As Integer = 3
        Public Const ID3V2_UTF8 As Integer = 4
        Public Const VERIFY_FULL As Integer = 1
        Public Const VERIFY_STRUCTURE As Integer = 2
        Public Const DIGEST_FROM_CONFIG As Integer = 0
        Public Const DIGEST_MD5 As Integer = 1
        Public Const DIGEST_SHA256 As Integer = 2
        Public Const DIGEST_XXHASH3_128 As Integer = 3
        Public Const LOG_OFF As Integer = 0
        Public Const LOG_ERROR As Integer = 1
        Public Const LOG_WARNING As Integer = 2
        Public Const LOG_INFO As Integer = 3
        Public Const LOG_DEBUG As Integer = 4
        Public Const CONTAINER_UNKNOWN As Integer = 0
        Public Const CONTAINER_MPEG_AUDIO As Integer = 1
        Public Const CONTAINER_MP4 As Integer = 2
        Public Const CONTAINER_FLAC As Integer = 3
        Public Const CONTAINER_OGG As Integer = 4
        Public Const CONTAINER_WAV As Integer = 5
        Public Const CONTAINER_RF64 As Integer = 6
        Public Const CONTAINER_RIFX As Integer = 7
        Public Const CONTAINER_ASF As Integer = 8
        Public Const CONTAINER_MONKEYS_AUDIO As Integer = 9
        Public Const CONTAINER_WAVPACK As Integer = 10
        Public Const CONTAINER_TTA As Integer = 11
        Public Const CONTAINER_MUSEPACK As Integer = 12
        Public Const CONTAINER_AAC_ADTS As Integer = 13
        Public Const CONTAINER_AAC_ADIF As Integer = 14
        Public Const CONTAINER_AIFF As Integer = 15
        Public Const CONTAINER_BW64 As Integer = 16
        Public Const CODEC_UNKNOWN As Integer = 0
        Public Const CODEC_OTHER As Integer = 1
        Public Const CODEC_MP1 As Integer = 2
        Public Const CODEC_MP2 As Integer = 3
        Public Const CODEC_MP3 As Integer = 4
        Public Const CODEC_AAC As Integer = 5
        Public Const CODEC_ALAC As Integer = 6
        Public Const CODEC_FLAC As Integer = 7
        Public Const CODEC_VORBIS As Integer = 8
        Public Const CODEC_OPUS As Integer = 9
        Public Const CODEC_PCM As Integer = 10
        Public Const CODEC_PCM_FLOAT As Integer = 11
        Public Const CODEC_ALAW As Integer = 12
        Public Const CODEC_MULAW As Integer = 13
        Public Const CODEC_ADPCM As Integer = 14
        Public Const CODEC_AC3 As Integer = 15
        Public Const CODEC_WMA As Integer = 16
        Public Const CODEC_WMA_PRO As Integer = 17
        Public Const CODEC_WMA_LOSSLESS As Integer = 18
        Public Const CODEC_APE As Integer = 19
        Public Const CODEC_WAVPACK As Integer = 20
        Public Const CODEC_TTA As Integer = 21
        Public Const CODEC_MUSEPACK As Integer = 22
        Public Const CODEC_EAC3 As Integer = 23
        Public Const CODEC_SPEEX As Integer = 24
        Public Const CHANNEL_MODE_UNKNOWN As Integer = 0
        Public Const CHANNEL_MODE_MONO As Integer = 1
        Public Const CHANNEL_MODE_STEREO As Integer = 2
        Public Const CHANNEL_MODE_JOINT_STEREO As Integer = 3
        Public Const CHANNEL_MODE_DUAL_CHANNEL As Integer = 4
        Public Const CHANNEL_MODE_MULTICHANNEL As Integer = 5
        Public Const TAG_NONE As Integer = 0
        Public Const TAG_ID3V1 As Integer = 1
        Public Const TAG_ID3V2_2 As Integer = 2
        Public Const TAG_ID3V2_3 As Integer = 3
        Public Const TAG_ID3V2_4 As Integer = 4
        Public Const TAG_APE1 As Integer = 5
        Public Const TAG_APE2 As Integer = 6
        Public Const TAG_LYRICS3V1 As Integer = 7
        Public Const TAG_LYRICS3V2 As Integer = 8
        Public Const TAG_VORBIS_COMMENT As Integer = 9
        Public Const TAG_MP4_ILST As Integer = 10
        Public Const TAG_ASF_CONTENT As Integer = 11
        Public Const TAG_ASF_EXTENDED As Integer = 12
        Public Const TAG_ASF_METADATA_LIBRARY As Integer = 13
        Public Const TAG_RIFF_INFO As Integer = 14
        Public Const TAG_RIFF_BEXT As Integer = 15
        Public Const TAG_RIFF_CART As Integer = 16
        Public Const TAG_RIFF_DISP As Integer = 17
        Public Const TAG_ID3V2_IN_CONTAINER As Integer = 18
        Public Const TAG_AIFF_TEXT As Integer = 19
        Public Const TAG_FLAC_PICTURES As Integer = 20
        Public Const TAG_MP4_MDTA As Integer = 21
        Public Const TAG_MP4_UDTA As Integer = 22
        Public Const TAG_3GPP_ASSET As Integer = 23
        Public Const TAG_MP4_CHAPTERS As Integer = 24
        Public Const TAG_ASF_METADATA As Integer = 25
        Public Const TAG_MUSEPACK_CHAPTERS As Integer = 26
        Public Const TAG_MUSEPACK_GAIN As Integer = 27
        Public Const TAG_POSITION_UNKNOWN As Integer = 0
        Public Const TAG_POSITION_START As Integer = 1
        Public Const TAG_POSITION_END As Integer = 2
        Public Const TAG_POSITION_INSIDE As Integer = 3
        Public Const FIELD_NONE As Integer = 0
        Public Const FIELD_TITLE As Integer = 1
        Public Const FIELD_ARTIST As Integer = 2
        Public Const FIELD_ALBUM As Integer = 3
        Public Const FIELD_ALBUM_ARTIST As Integer = 4
        Public Const FIELD_COMPOSER As Integer = 5
        Public Const FIELD_GENRE As Integer = 6
        Public Const FIELD_YEAR As Integer = 7
        Public Const FIELD_DATE As Integer = 8
        Public Const FIELD_TRACK As Integer = 9
        Public Const FIELD_TRACK_TOTAL As Integer = 10
        Public Const FIELD_DISC As Integer = 11
        Public Const FIELD_DISC_TOTAL As Integer = 12
        Public Const FIELD_COMMENT As Integer = 13
        Public Const FIELD_LYRICS As Integer = 14
        Public Const FIELD_COPYRIGHT As Integer = 15
        Public Const FIELD_ENCODER As Integer = 16
        Public Const FIELD_BPM As Integer = 17
        Public Const FIELD_ISRC As Integer = 18
        Public Const FIELD_COMPILATION As Integer = 19
        Public Const FIELD_RATING As Integer = 20
        Public Const FIELD_REPLAYGAIN_TRACK As Integer = 21
        Public Const FIELD_REPLAYGAIN_ALBUM As Integer = 22
        Public Const PICTURE_OTHER As Integer = 0
        Public Const PICTURE_FILE_ICON_32 As Integer = 1
        Public Const PICTURE_OTHER_FILE_ICON As Integer = 2
        Public Const PICTURE_FRONT_COVER As Integer = 3
        Public Const PICTURE_BACK_COVER As Integer = 4
        Public Const PICTURE_LEAFLET As Integer = 5
        Public Const PICTURE_MEDIA As Integer = 6
        Public Const PICTURE_LEAD_ARTIST As Integer = 7
        Public Const PICTURE_ARTIST As Integer = 8
        Public Const PICTURE_CONDUCTOR As Integer = 9
        Public Const PICTURE_BAND As Integer = 10
        Public Const PICTURE_COMPOSER As Integer = 11
        Public Const PICTURE_LYRICIST As Integer = 12
        Public Const PICTURE_RECORDING_LOCATION As Integer = 13
        Public Const PICTURE_DURING_RECORDING As Integer = 14
        Public Const PICTURE_DURING_PERFORMANCE As Integer = 15
        Public Const PICTURE_SCREEN_CAPTURE As Integer = 16
        Public Const PICTURE_BRIGHT_FISH As Integer = 17
        Public Const PICTURE_ILLUSTRATION As Integer = 18
        Public Const PICTURE_BAND_LOGO As Integer = 19
        Public Const PICTURE_PUBLISHER_LOGO As Integer = 20
        Public Const IMAGE_UNKNOWN As Integer = 0
        Public Const IMAGE_JPEG As Integer = 1
        Public Const IMAGE_PNG As Integer = 2
        Public Const IMAGE_GIF As Integer = 3
        Public Const IMAGE_BMP As Integer = 4
        Public Const IMAGE_TIFF As Integer = 5
        Public Const IMAGE_WEBP As Integer = 6
        Public Const IMAGE_AVIF As Integer = 7
        Public Const IMAGE_HEIF As Integer = 8
        Public Const IMAGE_LINK As Integer = 9
        Public Const STATE_ANALYZED As Integer = 1
        Public Const STATE_MODIFIED As Integer = 2
        Public Const STATE_SAVING As Integer = 3
        Public Const STATE_INVALID As Integer = 4
        Public Const ITEM_TEXT As Integer = 1
        Public Const ITEM_URL As Integer = 2
        Public Const ITEM_COMMENT As Integer = 3
        Public Const ITEM_LYRICS As Integer = 4
        Public Const ITEM_PICTURE As Integer = 5
        Public Const ITEM_NUMBER As Integer = 6
        Public Const ITEM_BINARY As Integer = 7
        Public Const ITEM_CHAPTER As Integer = 8
        Public Const ITEM_OPAQUE As Integer = 9
        Public Const ENCODING_LATIN1 As Integer = 1
        Public Const ENCODING_WINDOWS1252 As Integer = 2
        Public Const ENCODING_UTF16 As Integer = 3
        Public Const ENCODING_UTF16BE As Integer = 4
        Public Const ENCODING_UTF8 As Integer = 5
        Public Const ENCODING_FALLBACK As Integer = 6
        Public Const TRANSFORM_UNSYNC As Integer = 1
        Public Const TRANSFORM_ZLIB As Integer = 2
        Public Const TRANSFORM_BASE64 As Integer = 4
        Public Const TRANSFORM_OGG_PAGES As Integer = 8
        Public Const VALUE_BYTES As Integer = 1
        Public Const VALUE_RAW As Integer = 2
        Public Const ITEM_KEY As Integer = 1
        Public Const ITEM_DESCRIPTION As Integer = 2
        Public Const ITEM_LANGUAGE As Integer = 3
        Public Const ITEM_MIME As Integer = 4
        Public Const PICTURE_TEXT_MIME As Integer = 1
        Public Const PICTURE_TEXT_DESCRIPTION As Integer = 2
        Public Const PICTURE_TEXT_LINK As Integer = 3
        Public Const SAVE_NONE As Integer = 0
        Public Const SAVE_IN_PLACE As Integer = 1
        Public Const SAVE_REBUILD As Integer = 2
        Public Const DIGEST_SCHEME As Integer = 1
    End Class

    <StructLayout(LayoutKind.Sequential)>
    Public Structure ErrorInfo
        Public [StructSize] As Integer
        Public [Status] As Integer
        Public [FilePosition] As Long
        Public [WarningCount] As Integer
        Public [Reserved] As Integer
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure CapabilitiesInfo
        Public [StructSize] As Integer
        Public [Flags] As Integer
        Public [Formats] As Integer
        Public [Reserved] As Integer
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure Identity
        Public [StructSize] As Integer
        Public [Container] As Integer
        Public [Codec] As Integer
        Public [Confidence] As Integer
        Public [RawCodecId] As Integer
        Public [Version] As Integer
        Public [Layer] As Integer
        Public [Profile] As Integer
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Class CallOptions
        Public [StructSize] As Integer
        Public [Reserved] As Integer
        Public [Config] As IntPtr
        Public [Io] As IntPtr
        Public [Progress] As IntPtr
        Public [User] As IntPtr
    End Class

    <StructLayout(LayoutKind.Sequential)>
    Public Structure AudioProperties
        Public [StructSize] As Integer
        Public [SampleRate] As Integer
        Public [Channels] As Integer
        Public [ChannelMode] As Integer
        Public [SpeakerMask] As Integer
        Public [BitsPerSample] As Integer
        Public [BitrateNominal] As Integer
        Public [BitrateAverage] As Integer
        Public [Vbr] As Integer
        Public [SamplesExact] As Integer
        Public [EncoderDelay] As Integer
        Public [EncoderPadding] As Integer
        Public [Samples] As Long
        Public [DurationMs] As Long
        Public [AudioStart] As Long
        Public [AudioEnd] As Long
        Public [RateMultiplier] As Integer
        Public [Reserved] As Integer
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure TagInfo
        Public [StructSize] As Integer
        Public [Type] As Integer
        Public [Position] As Integer
        Public [VersionMajor] As Integer
        Public [VersionMinor] As Integer
        Public [Damaged] As Integer
        Public [ItemCount] As Integer
        Public [PictureCount] As Integer
        Public [Offset] As Long
        Public [Length] As Long
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure ItemInfo
        Public [StructSize] As Integer
        Public [Kind] As Integer
        Public [Encoding] As Integer
        Public [Transform] As Integer
        Public [TextCount] As Integer
        Public [NumberCount] As Integer
        Public [ChildCount] As Integer
        Public [ValueType] As Integer
        Public [TagId] As Long
        Public [ParentId] As Long
        Public [RawOffset] As Long
        Public [RawLength] As Long
        Public [ValueSize] As Long
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure PictureInfo
        Public [StructSize] As Integer
        Public [Type] As Integer
        Public [ImageFormat] As Integer
        Public [Width] As Integer
        Public [Height] As Integer
        Public [Depth] As Integer
        Public [Linked] As Integer
        Public [Reserved] As Integer
        Public [TagId] As Long
        Public [ItemId] As Long
        Public [Size] As Long
    End Structure

    <StructLayout(LayoutKind.Sequential)>
    Public Structure SaveReport
        Public [StructSize] As Integer
        Public [Strategy] As Integer
        Public [BytesWritten] As Long
        Public [WarningCount] As Integer
        Public [InfoCount] As Integer
    End Structure

    ''' <summary>The functions of ag4.h.  Text is UTF-8 with a terminating zero.</summary>
    Public NotInheritable Class Native
        Private Sub New()
        End Sub
        Private Const Dll As String = "ag4"

        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_status_name(ByVal [status] As Integer) As IntPtr
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_error_get(ByVal [e] As IntPtr, ByRef [result] As ErrorInfo) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_error_message(ByVal [e] As IntPtr, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_error_structure_path(ByVal [e] As IntPtr, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_error_warning(ByVal [e] As IntPtr, ByVal [index] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Sub ag4_error_free(ByVal [e] As IntPtr)
        End Sub
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_version() As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_abi_version() As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_capabilities(ByRef [result] As CapabilitiesInfo) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_create(ByRef [result] As IntPtr, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_set_int(ByVal [config] As ConfigHandle, ByVal [option] As Integer, ByVal [value] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_set_string(ByVal [config] As ConfigHandle, ByVal [option] As Integer, ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_get_int(ByVal [config] As ConfigHandle, ByVal [option] As Integer, ByRef [value] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_get_string(ByVal [config] As ConfigHandle, ByVal [option] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_set_log_callback(ByVal [config] As ConfigHandle, ByVal [fn] As IntPtr, ByVal [user] As IntPtr, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_load(ByVal [config] As ConfigHandle, ByVal [textUtf8] As Byte(), ByVal [length] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_save(ByVal [config] As ConfigHandle, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_config_free(ByVal [config] As ConfigHandle) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_close(ByVal [file] As FileHandle) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_state(ByVal [file] As FileHandle, ByRef [state] As Integer) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_config(ByVal [file] As FileHandle, ByRef [copy] As IntPtr, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_tag_rules(ByVal [file] As FileHandle, ByVal [config] As ConfigHandle, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_recover(ByVal [directoryUtf8] As Byte(), ByVal [options] As CallOptions, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_probe(ByVal [pathUtf8] As Byte(), ByVal [options] As CallOptions, ByRef [result] As Identity, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_open(ByVal [pathUtf8] As Byte(), ByVal [options] As CallOptions, ByRef [result] As IntPtr, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_open_w(<MarshalAs(UnmanagedType.LPWStr)> ByVal [pathUtf16] As String, ByVal [options] As CallOptions, ByRef [result] As IntPtr, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_identity(ByVal [file] As FileHandle, ByRef [result] As Identity, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_audio_properties(ByVal [file] As FileHandle, ByRef [result] As AudioProperties, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_diagnostics(ByVal [file] As FileHandle, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_audio_ranges(ByVal [file] As FileHandle, ByVal [options] As CallOptions, <[In], Out> ByVal [pairs] As Long(), ByVal [maxPairs] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_field(ByVal [file] As FileHandle, ByVal [field] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_field_count(ByVal [file] As FileHandle, ByVal [field] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_field_value(ByVal [file] As FileHandle, ByVal [field] As Integer, ByVal [index] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_field_tag(ByVal [file] As FileHandle, ByVal [field] As Integer, ByRef [tagId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_named_field(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_named_field_count(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_named_field_value(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), ByVal [index] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_edited_field(ByVal [file] As FileHandle, ByVal [field] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_edited_named_field(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_tag_field(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [field] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_tag_field_count(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [field] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_tag_field_value(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [field] As Integer, ByVal [index] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_list_tags(ByVal [file] As FileHandle, <[In], Out> ByVal [tagIds] As Long(), ByVal [max] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_tag_info(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByRef [result] As TagInfo, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_tag(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_add_tag(ByVal [file] As FileHandle, ByVal [tagType] As Integer, ByRef [tagId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_tag_field(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [field] As Integer, ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_tag_field(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [field] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_item_text(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [keyUtf8] As Byte(), ByVal [descriptionUtf8] As Byte(), ByVal [language] As Byte(), ByVal [valueUtf8] As Byte(), ByRef [itemId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_item_bytes(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [keyUtf8] As Byte(), ByVal [descriptionUtf8] As Byte(), ByVal [value] As Byte(), ByVal [size] As Integer, ByRef [itemId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_append_item_text(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_replace_item_text(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_item(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_list_items(ByVal [file] As FileHandle, ByVal [tagId] As Long, <[In], Out> ByVal [itemIds] As Long(), ByVal [max] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_list_child_items(ByVal [file] As FileHandle, ByVal [itemId] As Long, <[In], Out> ByVal [itemIds] As Long(), ByVal [max] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_item_info(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByRef [result] As ItemInfo, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_item_string(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [which] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_item_text(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [index] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_item_number(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [index] As Integer, ByRef [value] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_read_item_value(ByVal [file] As FileHandle, ByVal [itemId] As Long, ByVal [options] As CallOptions, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [valueType] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_list_pictures(ByVal [file] As FileHandle, <[In], Out> ByVal [pictureIds] As Long(), ByVal [max] As Integer, ByRef [count] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_picture_info(ByVal [file] As FileHandle, ByVal [pictureId] As Long, ByRef [result] As PictureInfo, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_picture_string(ByVal [file] As FileHandle, ByVal [pictureId] As Long, ByVal [which] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_read_picture(ByVal [file] As FileHandle, ByVal [pictureId] As Long, ByVal [options] As CallOptions, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_add_picture(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [pictureType] As Integer, ByVal [descriptionUtf8] As Byte(), ByVal [data] As Byte(), ByVal [size] As Integer, ByRef [pictureId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_add_picture_as(ByVal [file] As FileHandle, ByVal [tagId] As Long, ByVal [pictureType] As Integer, ByVal [mimeType] As Byte(), ByVal [descriptionUtf8] As Byte(), ByVal [width] As Integer, ByVal [height] As Integer, ByVal [depth] As Integer, ByVal [colors] As Integer, ByVal [data] As Byte(), ByVal [size] As Integer, ByRef [pictureId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_picture(ByVal [file] As FileHandle, ByVal [pictureId] As Long, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_field(ByVal [file] As FileHandle, ByVal [field] As Integer, ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_field(ByVal [file] As FileHandle, ByVal [field] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_set_named_field(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), ByVal [valueUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_remove_named_field(ByVal [file] As FileHandle, ByVal [nameUtf8] As Byte(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_has_changes(ByVal [file] As FileHandle, ByRef [changed] As Integer) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_discard_changes(ByVal [file] As FileHandle, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_save_changes(ByVal [file] As FileHandle, ByVal [options] As CallOptions, ByRef [report] As SaveReport, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_get_save_messages(ByVal [file] As FileHandle, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_audio_digest(ByVal [file] As FileHandle, ByVal [algorithm] As Integer, ByVal [options] As CallOptions, <[In], Out> ByVal [result] As Byte(), ByVal [outSize] As Integer, ByRef [scheme] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_batch_analyze(<[In], Out> ByVal [pathsUtf8] As IntPtr(), ByVal [count] As Integer, ByVal [options] As CallOptions, <[In], Out> ByVal [files] As IntPtr(), <[In], Out> ByVal [statuses] As Integer(), ByRef [err] As IntPtr) As Integer
        End Function
        <DllImport(Dll, ExactSpelling:=True)>
        Public Shared Function ag4_decode_text(ByVal [bytes] As Byte(), ByVal [size] As Integer, ByVal [encoding] As Integer, <[In], Out> ByVal [buf] As Byte(), ByVal [bufSize] As Integer, ByRef [needed] As Integer, ByRef [err] As IntPtr) As Integer
        End Function
    End Class
    ' AG4-GENERATED-END

    Friend NotInheritable Class Release
        Private Sub New()
        End Sub
        <DllImport("ag4", ExactSpelling:=True)>
        Friend Shared Function ag4_close(ByVal file As IntPtr) As Integer
        End Function
        <DllImport("ag4", ExactSpelling:=True)>
        Friend Shared Function ag4_config_free(ByVal config As IntPtr) As Integer
        End Function
    End Class

    Public NotInheritable Class FileHandle
        Inherits SafeHandleZeroOrMinusOneIsInvalid
        Public Sub New(ByVal value As IntPtr)
            MyBase.New(True)
            SetHandle(value)
        End Sub
        Protected Overrides Function ReleaseHandle() As Boolean
            Return Release.ag4_close(handle) >= 0
        End Function
    End Class

    Public NotInheritable Class ConfigHandle
        Inherits SafeHandleZeroOrMinusOneIsInvalid
        Public Sub New(ByVal value As IntPtr)
            MyBase.New(True)
            SetHandle(value)
        End Sub
        Protected Overrides Function ReleaseHandle() As Boolean
            Return Release.ag4_config_free(handle) >= 0
        End Function
    End Class

    ''' <summary>A call failed.  Status is one of the codes of Ag4 (Ag4.NOT_FOUND, ...), FilePosition the place in the file or -1.</summary>
    Public Class AudioGenieException
        Inherits Exception
        Public ReadOnly Status As Integer
        Public ReadOnly FilePosition As Long
        Public Sub New(ByVal status As Integer, ByVal message As String, ByVal position As Long)
            MyBase.New(message)
            Me.Status = status
            Me.FilePosition = position
        End Sub
    End Class

    ''' <summary>A tag of a file.  The ID is valid until the next save.</summary>
    Public NotInheritable Class Tag
        Public Id As Long
        Public Info As TagInfo
    End Class

    ''' <summary>An entry of a tag, as the format names it.</summary>
    Public NotInheritable Class Item
        Public Id As Long
        Public Info As ItemInfo
        Public Key, Description, Language As String
        Public Texts As String()
    End Class

    Public NotInheritable Class Picture
        Public Id As Long
        Public Info As PictureInfo
        Public MimeType, Description As String
    End Class

    ''' <summary>File is Nothing when Status is an error.</summary>
    Public NotInheritable Class BatchResult
        Public Path As String
        Public File As AudioFile
        Public Status As Integer
    End Class

    ''' <summary>Settings and rules for the general fields.  Can be used for many files.</summary>
    Public NotInheritable Class AudioConfig
        Implements IDisposable
        Friend ReadOnly Handle As ConfigHandle

        Public Sub New()
            Dim config, e As IntPtr
            Helper.Check(Native.ag4_config_create(config, e), e)
            Handle = New ConfigHandle(config)
        End Sub

        ''' <summary>Applies lines "key = value".  Returns the warnings, for example about unknown keys.</summary>
        Public Function Load(ByVal text As String) As String()
            Dim e As IntPtr
            Return Helper.Check(Native.ag4_config_load(Handle, Helper.Utf8(text), -1, e), e)
        End Function

        Public Function Save() As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_config_save(Handle, b, n, needed, e))
        End Function

        Public Sub SetInt(ByVal [option] As Integer, ByVal value As Long)
            Dim e As IntPtr
            Helper.Check(Native.ag4_config_set_int(Handle, [option], value, e), e)
        End Sub

        Public Function GetInt(ByVal [option] As Integer) As Long
            Dim e As IntPtr, value As Long
            Helper.Check(Native.ag4_config_get_int(Handle, [option], value, e), e)
            Return value
        End Function

        Public Sub SetString(ByVal [option] As Integer, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_config_set_string(Handle, [option], Helper.Utf8(value), e), e)
        End Sub

        Public Function GetString(ByVal [option] As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_config_get_string(Handle, [option], b, n, needed, e))
        End Function

        Public Sub Dispose() Implements IDisposable.Dispose
            Handle.Dispose()
        End Sub
    End Class

    ''' <summary>An analyzed audio file.  Changes are collected and written by Save(); until then the reading functions show the file as it was opened.</summary>
    Public NotInheritable Class AudioFile
        Implements IDisposable
        Private ReadOnly _handle As FileHandle

        Public Sub New(ByVal path As String, Optional ByVal config As AudioConfig = Nothing)
            If path Is Nothing Then Throw New ArgumentNullException("path")
            Dim file, e As IntPtr
            Dim status As Integer = Native.ag4_open(Helper.Utf8(path), Helper.Options(config), file, e)
            GC.KeepAlive(config)
            Helper.Check(status, e)
            _handle = New FileHandle(file)
        End Sub

        Private Sub New(ByVal file As IntPtr)
            _handle = New FileHandle(file)
        End Sub

        ''' <summary>The handle for the functions of Native.</summary>
        Public ReadOnly Property Handle As FileHandle
            Get
                Return _handle
            End Get
        End Property

        Public Sub Dispose() Implements IDisposable.Dispose
            _handle.Dispose()
        End Sub

        ' ---- the library

        ''' <summary>The version of the library, for example 0.1.0.</summary>
        Public Shared ReadOnly Property LibraryVersion As Version
            Get
                Dim v As Integer = Native.ag4_version()
                Return New Version(v \ 10000, (v \ 100) Mod 100, v Mod 100)
            End Get
        End Property

        Public Shared Function StatusName(ByVal status As Integer) As String
            Return Marshal.PtrToStringAnsi(Native.ag4_status_name(status))
        End Function

        ''' <summary>Identifies a file from its first bytes, without reading its tags.</summary>
        Public Shared Function Probe(ByVal path As String) As Identity
            Dim e As IntPtr, result As New Identity
            result.StructSize = Marshal.SizeOf(GetType(Identity))
            Helper.Check(Native.ag4_probe(Helper.Utf8(path), Nothing, result, e), e)
            Return result
        End Function

        ''' <summary>Repairs what interrupted saves left in a directory.  Returns a line for each file that was kept.</summary>
        Public Shared Function Recover(ByVal directory As String) As String()
            Dim e As IntPtr
            Return Helper.Check(Native.ag4_recover(Helper.Utf8(directory), Nothing, e), e)
        End Function

        ''' <summary>Opens many files on all cores.  Dispose the files; pass large collections in parts of a few hundred.</summary>
        Public Shared Function OpenAll(ByVal paths As IList(Of String), Optional ByVal config As AudioConfig = Nothing) As BatchResult()
            Dim n As Integer = paths.Count
            Dim texts(n - 1), files(n - 1) As IntPtr
            Dim statuses(n - 1) As Integer
            Dim results(n - 1) As BatchResult
            Try
                For i As Integer = 0 To n - 1
                    Dim bytes As Byte() = Helper.Utf8(paths(i))
                    If bytes Is Nothing Then Throw New ArgumentNullException("paths")
                    texts(i) = Marshal.AllocHGlobal(bytes.Length)
                    Marshal.Copy(bytes, 0, texts(i), bytes.Length)
                Next
                Dim e As IntPtr
                Dim status As Integer = Native.ag4_batch_analyze(texts, n, Helper.Options(config), files, statuses, e)
                GC.KeepAlive(config)
                Helper.Check(status, e)
                For i As Integer = 0 To n - 1
                    results(i) = New BatchResult With {.Path = paths(i), .Status = statuses(i)}
                    If files(i) <> IntPtr.Zero Then results(i).File = New AudioFile(files(i))
                Next
            Finally
                For Each t As IntPtr In texts
                    Marshal.FreeHGlobal(t)
                Next
            End Try
            Return results
        End Function

        ' ---- the file

        Public ReadOnly Property Identity As Identity
            Get
                Dim e As IntPtr, result As New Identity
                result.StructSize = Marshal.SizeOf(GetType(Identity))
                Helper.Check(Native.ag4_get_identity(_handle, result, e), e)
                Return result
            End Get
        End Property

        Public ReadOnly Property AudioProperties As AudioProperties
            Get
                Dim e As IntPtr, result As New AudioProperties
                result.StructSize = Marshal.SizeOf(GetType(AudioProperties))
                Helper.Check(Native.ag4_get_audio_properties(_handle, result, e), e)
                Return result
            End Get
        End Property

        ''' <summary>What the analysis noticed, one line per entry.</summary>
        Public ReadOnly Property Diagnostics As String
            Get
                Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_diagnostics(_handle, b, n, needed, e))
            End Get
        End Property

        ''' <summary>A hash of the audio data alone, which stays the same when tags change (Ag4.DIGEST_MD5, DIGEST_SHA256, DIGEST_XXHASH3_128).</summary>
        Public Function AudioDigest(ByVal algorithm As Integer) As Byte()
            Dim e As IntPtr, scheme As Integer
            Dim result(If(algorithm = Ag4.DIGEST_SHA256, 31, 15)) As Byte
            Helper.Check(Native.ag4_audio_digest(_handle, algorithm, Nothing, result, result.Length, scheme, e), e)
            Return result
        End Function

        ' ---- the general fields: the library finds the right tags

        ''' <summary>The value of a field (Ag4.FIELD_TITLE, ...), Nothing if the file has none.</summary>
        Public Function GetField(ByVal field As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_field(_handle, field, b, n, needed, e))
        End Function

        ''' <summary>All values of a field.</summary>
        Public Function GetFieldValues(ByVal field As Integer) As String()
            Dim count As Integer, failure As IntPtr
            Helper.Check(Native.ag4_get_field_count(_handle, field, count, failure), failure)
            Dim result(count - 1) As String
            For i As Integer = 0 To count - 1
                Dim index As Integer = i
                result(i) = Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_field_value(_handle, field, index, b, n, needed, e))
            Next
            Return result
        End Function

        Public Sub SetField(ByVal field As Integer, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_set_field(_handle, field, Helper.Utf8(value), e), e)
        End Sub

        Public Sub RemoveField(ByVal field As Integer)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_field(_handle, field, e), e)
        End Sub

        ''' <summary>The value a field will have after the save.</summary>
        Public Function GetEditedField(ByVal field As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_edited_field(_handle, field, b, n, needed, e))
        End Function

        ''' <summary>A field by its name, also one without a constant ("MOOD").</summary>
        Public Function GetField(ByVal name As String) As String
            Dim key As Byte() = Helper.Utf8(name)
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_named_field(_handle, key, b, n, needed, e))
        End Function

        Public Sub SetField(ByVal name As String, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_set_named_field(_handle, Helper.Utf8(name), Helper.Utf8(value), e), e)
        End Sub

        Public Sub RemoveField(ByVal name As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_named_field(_handle, Helper.Utf8(name), e), e)
        End Sub

        ''' <summary>Gives the open file the rules of the general fields of a configuration.</summary>
        Public Sub SetTagRules(ByVal config As AudioConfig)
            Dim e As IntPtr
            Helper.Check(Native.ag4_set_tag_rules(_handle, config.Handle, e), e)
        End Sub

        ' ---- single tags and their entries

        Public Function GetTags() As Tag()
            Dim ids As Long() = Helper.List(Function(l As Long(), max As Integer, ByRef count As Integer, ByRef e As IntPtr) Native.ag4_list_tags(_handle, l, max, count, e))
            Dim result(ids.Length - 1) As Tag
            For i As Integer = 0 To ids.Length - 1
                Dim failure As IntPtr
                Dim t As New Tag With {.Id = ids(i)}
                t.Info.StructSize = Marshal.SizeOf(GetType(TagInfo))
                Helper.Check(Native.ag4_get_tag_info(_handle, ids(i), t.Info, failure), failure)
                result(i) = t
            Next
            Return result
        End Function

        ''' <summary>Makes a new tag (Ag4.TAG_ID3V2_4, ...) and returns its ID.</summary>
        Public Function AddTag(ByVal type As Integer) As Long
            Dim e As IntPtr, id As Long
            Helper.Check(Native.ag4_add_tag(_handle, type, id, e), e)
            Return id
        End Function

        Public Sub RemoveTag(ByVal tagId As Long)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_tag(_handle, tagId, e), e)
        End Sub

        Public Function GetTagField(ByVal tagId As Long, ByVal field As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_tag_field(_handle, tagId, field, b, n, needed, e))
        End Function

        Public Sub SetTagField(ByVal tagId As Long, ByVal field As Integer, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_set_tag_field(_handle, tagId, field, Helper.Utf8(value), e), e)
        End Sub

        Public Sub RemoveTagField(ByVal tagId As Long, ByVal field As Integer)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_tag_field(_handle, tagId, field, e), e)
        End Sub

        Public Function GetItems(ByVal tagId As Long) As Item()
            Return Items(Helper.List(Function(l As Long(), max As Integer, ByRef count As Integer, ByRef e As IntPtr) Native.ag4_list_items(_handle, tagId, l, max, count, e)))
        End Function

        ''' <summary>The entries inside an entry (chapters).</summary>
        Public Function GetChildItems(ByVal itemId As Long) As Item()
            Return Items(Helper.List(Function(l As Long(), max As Integer, ByRef count As Integer, ByRef e As IntPtr) Native.ag4_list_child_items(_handle, itemId, l, max, count, e)))
        End Function

        Private Function Items(ByVal ids As Long()) As Item()
            Dim result(ids.Length - 1) As Item
            For i As Integer = 0 To ids.Length - 1
                Dim failure As IntPtr
                Dim id As Long = ids(i)
                Dim entry As New Item With {.Id = id}
                entry.Info.StructSize = Marshal.SizeOf(GetType(ItemInfo))
                Helper.Check(Native.ag4_get_item_info(_handle, id, entry.Info, failure), failure)
                entry.Key = ItemString(id, Ag4.ITEM_KEY)
                entry.Description = ItemString(id, Ag4.ITEM_DESCRIPTION)
                entry.Language = ItemString(id, Ag4.ITEM_LANGUAGE)
                Dim texts(entry.Info.TextCount - 1) As String
                For k As Integer = 0 To texts.Length - 1
                    Dim index As Integer = k
                    texts(k) = Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_item_text(_handle, id, index, b, n, needed, e))
                Next
                entry.Texts = texts
                result(i) = entry
            Next
            Return result
        End Function

        Private Function ItemString(ByVal id As Long, ByVal which As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_item_string(_handle, id, which, b, n, needed, e))
        End Function

        Public Function GetItemNumber(ByVal itemId As Long, ByVal index As Integer) As Long
            Dim e As IntPtr, value As Long
            Helper.Check(Native.ag4_get_item_number(_handle, itemId, index, value, e), e)
            Return value
        End Function

        ''' <summary>The bytes of an entry, read from the file.</summary>
        Public Function ReadItemValue(ByVal itemId As Long) As Byte()
            Dim type As Integer
            Return Helper.Bytes(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_read_item_value(_handle, itemId, Nothing, b, n, needed, type, e))
        End Function

        ''' <summary>Changes or makes the entry with this key ("TPE4"; "TXXX" with a description) and returns its ID.</summary>
        Public Function SetItemText(ByVal tagId As Long, ByVal key As String, ByVal value As String, Optional ByVal description As String = Nothing, Optional ByVal language As String = Nothing) As Long
            Dim e As IntPtr, id As Long
            Helper.Check(Native.ag4_set_item_text(_handle, tagId, Helper.Utf8(key), Helper.Utf8(description), Helper.Utf8(language), Helper.Utf8(value), id, e), e)
            Return id
        End Function

        Public Function SetItemBytes(ByVal tagId As Long, ByVal key As String, ByVal value As Byte(), Optional ByVal description As String = Nothing) As Long
            Dim e As IntPtr, id As Long
            Helper.Check(Native.ag4_set_item_bytes(_handle, tagId, Helper.Utf8(key), Helper.Utf8(description), value, value.Length, id, e), e)
            Return id
        End Function

        Public Sub AppendItemText(ByVal itemId As Long, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_append_item_text(_handle, itemId, Helper.Utf8(value), e), e)
        End Sub

        Public Sub ReplaceItemText(ByVal itemId As Long, ByVal value As String)
            Dim e As IntPtr
            Helper.Check(Native.ag4_replace_item_text(_handle, itemId, Helper.Utf8(value), e), e)
        End Sub

        Public Sub RemoveItem(ByVal itemId As Long)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_item(_handle, itemId, e), e)
        End Sub

        ' ---- pictures

        Public Function GetPictures() As Picture()
            Dim ids As Long() = Helper.List(Function(l As Long(), max As Integer, ByRef count As Integer, ByRef e As IntPtr) Native.ag4_list_pictures(_handle, l, max, count, e))
            Dim result(ids.Length - 1) As Picture
            For i As Integer = 0 To ids.Length - 1
                Dim failure As IntPtr
                Dim p As New Picture With {.Id = ids(i)}
                p.Info.StructSize = Marshal.SizeOf(GetType(PictureInfo))
                Helper.Check(Native.ag4_get_picture_info(_handle, ids(i), p.Info, failure), failure)
                p.MimeType = PictureString(ids(i), Ag4.PICTURE_TEXT_MIME)
                p.Description = PictureString(ids(i), Ag4.PICTURE_TEXT_DESCRIPTION)
                result(i) = p
            Next
            Return result
        End Function

        Private Function PictureString(ByVal id As Long, ByVal which As Integer) As String
            Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_picture_string(_handle, id, which, b, n, needed, e))
        End Function

        ''' <summary>The bytes of the image, read from the file.</summary>
        Public Function ReadPicture(ByVal pictureId As Long) As Byte()
            Return Helper.Bytes(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_read_picture(_handle, pictureId, Nothing, b, n, needed, e))
        End Function

        ''' <summary>Adds a picture to a tag; the bytes are stored as they are.  type: Ag4.PICTURE_FRONT_COVER, ...</summary>
        Public Function AddPicture(ByVal tagId As Long, ByVal type As Integer, ByVal image As Byte(), Optional ByVal description As String = Nothing) As Long
            Dim e As IntPtr, id As Long
            Helper.Check(Native.ag4_add_picture(_handle, tagId, type, Helper.Utf8(description), image, image.Length, id, e), e)
            Return id
        End Function

        Public Sub RemovePicture(ByVal pictureId As Long)
            Dim e As IntPtr
            Helper.Check(Native.ag4_remove_picture(_handle, pictureId, e), e)
        End Sub

        ' ---- saving

        Public ReadOnly Property HasChanges As Boolean
            Get
                Dim changed As Integer
                Helper.Check(Native.ag4_has_changes(_handle, changed), IntPtr.Zero)
                Return changed <> 0
            End Get
        End Property

        Public Sub DiscardChanges()
            Dim e As IntPtr
            Helper.Check(Native.ag4_discard_changes(_handle, e), e)
        End Sub

        ''' <summary>Writes the changes.  The audio data stay as they are.  Afterwards the IDs of tags, items and pictures are new.</summary>
        Public Function Save(Optional ByVal config As AudioConfig = Nothing) As SaveReport
            Dim e As IntPtr, report As New SaveReport
            report.StructSize = Marshal.SizeOf(GetType(SaveReport))
            Dim status As Integer = Native.ag4_save_changes(_handle, Helper.Options(config), report, e)
            GC.KeepAlive(config)
            Helper.Check(status, e)
            Return report
        End Function

        ''' <summary>The warnings and infos of the last save, one per line.</summary>
        Public ReadOnly Property SaveMessages As String
            Get
                Return Helper.Text(Function(b As Byte(), n As Integer, ByRef needed As Integer, ByRef e As IntPtr) Native.ag4_get_save_messages(_handle, b, n, needed, e))
            End Get
        End Property
    End Class

    Friend NotInheritable Class Helper
        Private Sub New()
        End Sub

        Friend Delegate Function BufferCall(ByVal buffer As Byte(), ByVal size As Integer, ByRef needed As Integer, ByRef e As IntPtr) As Integer
        Friend Delegate Function ListCall(ByVal ids As Long(), ByVal max As Integer, ByRef count As Integer, ByRef e As IntPtr) As Integer
        Private Delegate Function ErrorCall(ByVal buffer As Byte(), ByVal size As Integer, ByRef needed As Integer) As Integer

        Friend Shared Function Utf8(ByVal value As String) As Byte()
            If value Is Nothing Then Return Nothing
            If value.IndexOf(ChrW(0)) >= 0 Then Throw New ArgumentException("a text for AudioGenie4 cannot hold a zero character")
            Return New UTF8Encoding(False, True).GetBytes(value & ChrW(0))
        End Function

        Friend Shared Function Options(ByVal config As AudioConfig) As CallOptions
            If config Is Nothing Then Return Nothing
            Return New CallOptions With {.StructSize = Marshal.SizeOf(GetType(CallOptions)), .Config = config.Handle.DangerousGetHandle()}
        End Function

        ''' <summary>Frees the error object, throws for an error and returns the warnings otherwise.</summary>
        Friend Shared Function Check(ByVal status As Integer, ByVal e As IntPtr) As String()
            Dim message As String = "", position As Long = -1
            Dim warnings As New List(Of String)
            If e <> IntPtr.Zero Then
                Try
                    Dim info As New ErrorInfo
                    info.StructSize = Marshal.SizeOf(GetType(ErrorInfo))
                    If Native.ag4_error_get(e, info) >= 0 Then position = info.FilePosition
                    message = ErrorText(Function(b As Byte(), n As Integer, ByRef needed As Integer) Native.ag4_error_message(e, b, n, needed))
                    For i As Integer = 0 To info.WarningCount - 1
                        Dim index As Integer = i
                        warnings.Add(ErrorText(Function(b As Byte(), n As Integer, ByRef needed As Integer) Native.ag4_error_warning(e, index, b, n, needed)))
                    Next
                Finally
                    Native.ag4_error_free(e)
                End Try
            End If
            If status < 0 Then Throw New AudioGenieException(status, AudioFile.StatusName(status) & If(message.Length > 0, ": " & message, ""), position)
            Return warnings.ToArray()
        End Function

        Private Shared Function ErrorText(ByVal [call] As ErrorCall) As String
            Dim needed As Integer
            If [call](Nothing, 0, needed) < 0 OrElse needed < 1 Then Return ""
            Dim buffer(needed - 1) As Byte
            If [call](buffer, needed, needed) < 0 Then Return ""
            Return Encoding.UTF8.GetString(buffer, 0, needed - 1)
        End Function

        ''' <summary>A text; Nothing when there is none (AG4_NOT_FOUND).</summary>
        Friend Shared Function Text(ByVal [call] As BufferCall) As String
            Dim buffer(255) As Byte
            Dim needed As Integer, e As IntPtr
            Dim status As Integer = [call](buffer, buffer.Length, needed, e)
            If status = Ag4.BUFFER_TOO_SMALL Then
                Native.ag4_error_free(e)
                buffer = New Byte(needed - 1) {}
                status = [call](buffer, buffer.Length, needed, e)
            End If
            If status = Ag4.NOT_FOUND Then
                Native.ag4_error_free(e)
                Return Nothing
            End If
            Check(status, e)
            Return Encoding.UTF8.GetString(buffer, 0, needed - 1)
        End Function

        Friend Shared Function Bytes(ByVal [call] As BufferCall) As Byte()
            Dim needed As Integer, e As IntPtr
            Check([call](Nothing, 0, needed, e), e)
            Dim buffer(needed - 1) As Byte
            If needed > 0 Then Check([call](buffer, needed, needed, e), e)
            Return buffer
        End Function

        Friend Shared Function List(ByVal [call] As ListCall) As Long()
            Dim count As Integer, e As IntPtr
            Check([call](Nothing, 0, count, e), e)
            Dim ids(count - 1) As Long
            If count > 0 Then Check([call](ids, count, count, e), e)
            Return ids
        End Function
    End Class
End Namespace
