// SPDX-License-Identifier: LGPL-2.1-or-later
// The C# caller of the C ABI (plan M1.8): prints the lines of tests/abi/expected.txt.  C# 5, .NET Framework 4 (csc.exe of Windows) and
// newer compilers; no ?., no string interpolation, no nameof.
using System;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class Native
{
    private const string Dll = "ag4";  // no extension: .NET finds ag4.dll, libag4.so and libag4.dylib
    private const CallingConvention Cc = CallingConvention.StdCall;

    [StructLayout(LayoutKind.Sequential)]
    public struct ErrorInfo { public int StructSize; public int Status; public long FilePosition; public int WarningCount; public int Reserved; }

    [StructLayout(LayoutKind.Sequential)]
    public struct Capabilities { public int StructSize; public int Flags; public int Formats; public int Reserved; }

    [StructLayout(LayoutKind.Sequential)]
    public struct Identity { public int StructSize; public int Container; public int Codec; public int Confidence; public int RawCodecId; public int Version; public int Layer; public int Profile; }

    [StructLayout(LayoutKind.Sequential)]
    public struct CallOptions { public int StructSize; public int Reserved; public IntPtr Config; public IntPtr Io; public IntPtr Progress; public IntPtr User; }

    [StructLayout(LayoutKind.Sequential)]
    public struct SaveReport { public int StructSize; public int Strategy; public long BytesWritten; public int WarningCount; public int InfoCount; }

    [UnmanagedFunctionPointer(Cc)]
    public delegate void LogFn(IntPtr user, int level, IntPtr messageUtf8);

    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern IntPtr ag4_status_name(int status);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_abi_version();
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_version();
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_capabilities(ref Capabilities caps);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_capabilities(IntPtr caps);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_create(out IntPtr config, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_set_int(IntPtr config, int option, long value, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_set_string(IntPtr config, int option, byte[] valueUtf8, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_get_int(IntPtr config, int option, out long value, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_get_string(IntPtr config, int option, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_set_log_callback(IntPtr config, LogFn fn, IntPtr user, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_set_log_callback(IntPtr config, IntPtr fn, IntPtr user, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_load(IntPtr config, byte[] textUtf8, int length, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_save(IntPtr config, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_config_free(IntPtr config);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_set_tag_rules(IntPtr file, IntPtr config, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_field_tag(IntPtr file, int field, out long tagId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_named_field(IntPtr file, byte[] name, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_named_field_count(IntPtr file, byte[] name, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_named_field_value(IntPtr file, byte[] name, int index, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_edited_field(IntPtr file, int field, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_edited_named_field(IntPtr file, byte[] name, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_set_named_field(IntPtr file, byte[] name, byte[] value, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_remove_named_field(IntPtr file, byte[] name, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_close(IntPtr file);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_error_get(IntPtr e, ref ErrorInfo info);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_error_message(IntPtr e, byte[] buf, int size, out int needed);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_error_warning(IntPtr e, int index, byte[] buf, int size, out int needed);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern void ag4_error_free(IntPtr e);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_recover(byte[] directoryUtf8, IntPtr options, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_recover(byte[] directoryUtf8, ref CallOptions options, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_recover(IntPtr directoryUtf8, IntPtr options, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_probe(byte[] pathUtf8, IntPtr options, ref Identity identity, out IntPtr err);

    [StructLayout(LayoutKind.Sequential)]
    public struct AudioProperties
    {
        public int StructSize; public int SampleRate; public int Channels; public int ChannelMode; public int SpeakerMask; public int BitsPerSample;
        public int BitrateNominal; public int BitrateAverage; public int Vbr; public int SamplesExact; public int EncoderDelay; public int EncoderPadding;
        public long Samples; public long DurationMs; public long AudioStart; public long AudioEnd;
        public int RateMultiplier; public int Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct TagInfo
    {
        public int StructSize; public int Type; public int Position; public int VersionMajor; public int VersionMinor; public int Damaged;
        public int ItemCount; public int PictureCount; public long Offset; public long Length;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct ItemInfo
    {
        public int StructSize; public int Kind; public int Encoding; public int Transform; public int TextCount; public int NumberCount;
        public int ChildCount; public int ValueType; public long TagId; public long ParentId; public long RawOffset; public long RawLength; public long ValueSize;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct PictureInfo
    {
        public int StructSize; public int Type; public int ImageFormat; public int Width; public int Height; public int Depth; public int Linked;
        public int Reserved; public long TagId; public long ItemId; public long Size;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Io { public int StructSize; public int Reserved; public IntPtr User; public IntPtr Size; public IntPtr ReadAt; public IntPtr ExtensionHint; }

    [UnmanagedFunctionPointer(Cc)]
    public delegate int SizeFn(IntPtr user, out long size);
    [UnmanagedFunctionPointer(Cc)]
    public delegate int ReadFn(IntPtr user, long offset, IntPtr buf, int length);

    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_open(byte[] pathUtf8, IntPtr options, out IntPtr file, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_open(IntPtr pathUtf8, ref CallOptions options, out IntPtr file, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_identity(IntPtr file, ref Identity identity, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_audio_properties(IntPtr file, ref AudioProperties p, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_diagnostics(IntPtr file, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_audio_ranges(IntPtr file, IntPtr options, long[] pairs, int max, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_field(IntPtr file, int field, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_field_count(IntPtr file, int field, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_list_tags(IntPtr file, long[] ids, int max, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_tag_info(IntPtr file, long id, ref TagInfo info, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_list_items(IntPtr file, long tagId, long[] ids, int max, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_item_info(IntPtr file, long id, ref ItemInfo info, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_item_string(IntPtr file, long id, int which, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_item_text(IntPtr file, long id, int index, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_list_pictures(IntPtr file, long[] ids, int max, out int count, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_picture_info(IntPtr file, long id, ref PictureInfo info, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_picture_string(IntPtr file, long id, int which, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_read_picture(IntPtr file, long id, IntPtr options, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_batch_analyze(IntPtr[] paths, int count, IntPtr options, IntPtr[] files, int[] statuses, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_audio_digest(IntPtr file, int algorithm, IntPtr options, byte[] output, int size, out int scheme, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_set_field(IntPtr file, int field, byte[] valueUtf8, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_has_changes(IntPtr file, out int changed);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_discard_changes(IntPtr file, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_remove_tag(IntPtr file, long tagId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_add_tag(IntPtr file, int tagType, out long tagId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_set_tag_field(IntPtr file, long tagId, int field, byte[] valueUtf8, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_set_item_text(IntPtr file, long tagId, byte[] key, byte[] description, byte[] language, byte[] value, out long itemId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_remove_item(IntPtr file, long itemId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_tag_field(IntPtr file, long tagId, int field, byte[] buf, int size, out int needed, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_get_state(IntPtr file, out int state);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_save_changes(IntPtr file, IntPtr options, ref SaveReport report, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_add_picture(IntPtr file, long tagId, int pictureType, byte[] description, byte[] data, int size, out long pictureId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_add_picture_as(IntPtr file, long tagId, int pictureType, byte[] mimeType, byte[] description, int width, int height, int depth, int colors, byte[] data, int size, out long pictureId, out IntPtr err);
    [DllImport(Dll, CallingConvention = Cc, ExactSpelling = true)] public static extern int ag4_remove_picture(IntPtr file, long pictureId, out IntPtr err);
}

public static class AbiCaller
{
    private const int OptLinks = 200;
    private const int OptLinkBaseDirectory = 202;
    private const int OptReadBlockSize = 500;
    private const int OptCopyBlockSize = 501;
    private const int OptDigestAlgorithm = 600;
    private const int OptLogLevel = 601;
    private const int OptMaxPicturesPerFile = 102;
    private const int OptId3v2Version = 402;
    private const int OptId3v2Encoding = 403;
    private const int Id3v2Utf8 = 4;

    private static readonly Stream Stdout = Console.OpenStandardOutput();
    private static Native.LogFn logCallback = delegate(IntPtr user, int level, IntPtr message) { };  // alive for the whole run

    private static void Emit(string text)
    {
        byte[] bytes = new UTF8Encoding(false).GetBytes(text);
        Stdout.Write(bytes, 0, bytes.Length);
    }

    private static void Line(string name, long value) { Emit(name + "=" + value.ToString(CultureInfo.InvariantCulture) + "\n"); }

    // An ID3v2.3 tag of 82 bytes, built from the ID3v2.3.0 structure: TIT2 "Title" (ISO-8859-1) and an APIC (image/png, front cover, no
    // description) whose image is the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked).
    // The image of the picture calls: the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked).
    private static readonly byte[] Png2x3 = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 2, 0, 0, 0, 3, 8, 2, 0, 0, 0, 0, 0, 0, 0 };

    private static readonly byte[] TaggedHeader = {
        0x49, 0x44, 0x33, 3, 0, 0, 0, 0, 0, 72,
        0x54, 0x49, 0x54, 0x32, 0, 0, 0, 6, 0, 0, 0, 0x54, 0x69, 0x74, 0x6C, 0x65,
        0x41, 0x50, 0x49, 0x43, 0, 0, 0, 46, 0, 0, 0, 0x69, 0x6D, 0x61, 0x67, 0x65, 0x2F, 0x70, 0x6E, 0x67, 0, 3, 0,
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 2, 0, 0, 0, 3, 8, 2, 0, 0, 0, 0, 0, 0, 0 };

    // A RIFF/WAVE file of 4,086 bytes, built from the RIFF 1.0 structure (little endian, a pad byte behind a chunk of odd size): the RIFF chunk
    // (size 4,078) with "fmt " (PCM, 2 channels, 8,000 Hz, 32,000 bytes per second, block align 4, 16 bits), "data" (4,000 bytes, which follow
    // the head) and LIST/INFO (34 bytes) with INAM "Title" and IART "Artist" (NUL-terminated; the 7 bytes of IART are followed by a pad byte).
    private static readonly byte[] WavHead = {
        0x52, 0x49, 0x46, 0x46, 0xEE, 0x0F, 0, 0, 0x57, 0x41, 0x56, 0x45,
        0x66, 0x6D, 0x74, 0x20, 16, 0, 0, 0, 1, 0, 2, 0, 0x40, 0x1F, 0, 0, 0x00, 0x7D, 0, 0, 4, 0, 16, 0,
        0x64, 0x61, 0x74, 0x61, 0xA0, 0x0F, 0, 0 };
    private static readonly byte[] WavTail = {
        0x4C, 0x49, 0x53, 0x54, 34, 0, 0, 0, 0x49, 0x4E, 0x46, 0x4F,
        0x49, 0x4E, 0x41, 0x4D, 6, 0, 0, 0, 0x54, 0x69, 0x74, 0x6C, 0x65, 0,
        0x49, 0x41, 0x52, 0x54, 7, 0, 0, 0, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0, 0 };

    // An AIFF file of 4,082 bytes, built from AIFF 1.3 (big endian, a pad byte behind a chunk of odd size): the FORM chunk (size 4,074) with COMM
    // (2 channels, 1,000 frames, 16 bits, 8,000 Hz as the 80-bit extended 400B FA00 0000 0000 0000), NAME "Title" (a pad byte), AUTH "Artist" and SSND
    // (offset 0, block size 0, 4,000 bytes of silence, which follow the head).
    private static readonly byte[] AiffHead = {
        0x46, 0x4F, 0x52, 0x4D, 0, 0, 0x0F, 0xEA, 0x41, 0x49, 0x46, 0x46,
        0x43, 0x4F, 0x4D, 0x4D, 0, 0, 0, 18, 0, 2, 0, 0, 0x03, 0xE8, 0, 16, 0x40, 0x0B, 0xFA, 0, 0, 0, 0, 0, 0, 0,
        0x4E, 0x41, 0x4D, 0x45, 0, 0, 0, 5, 0x54, 0x69, 0x74, 0x6C, 0x65, 0,
        0x41, 0x55, 0x54, 0x48, 0, 0, 0, 6, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74,
        0x53, 0x53, 0x4E, 0x44, 0, 0, 0x0F, 0xA8, 0, 0, 0, 0, 0, 0, 0, 0 };

    // A native FLAC file of 113 bytes, built from RFC 9639: "fLaC", STREAMINFO (not last; block sizes 16 / 16, frame sizes 0, 8,000 Hz, 1 channel,
    // 16 bits, 32 samples, MD5 0), VORBIS_COMMENT (last; vendor "ag4", TITLE=Title and ARTIST=Artist), then two frames of 16 samples each (fixed
    // block size, block size code 0b0110 = the 8-bit value 15 behind the frame number, sample rate code 0b0100 = 8 kHz, mono, 16 bits, one CONSTANT
    // subframe of the value 0): the header bytes FF F8 64 08 <frame number> 0F with their CRC-8 (x^8 + x^2 + x + 1), the subframe, the CRC-16 of the
    // frame (x^16 + x^15 + x^2 + 1), both computed here.
    private static readonly byte[] FlacHead = {
        0x66, 0x4C, 0x61, 0x43, 0x00, 0, 0, 34,
        0, 16, 0, 16, 0, 0, 0, 0, 0, 0, 0x01, 0xF4, 0x00, 0xF0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0x84, 0, 0, 43,
        3, 0, 0, 0, 0x61, 0x67, 0x34, 2, 0, 0, 0,
        11, 0, 0, 0, 0x54, 0x49, 0x54, 0x4C, 0x45, 0x3D, 0x54, 0x69, 0x74, 0x6C, 0x65,
        13, 0, 0, 0, 0x41, 0x52, 0x54, 0x49, 0x53, 0x54, 0x3D, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74 };

    // An ASF (.wma) file of 908 bytes, built from the ASF specification revision 01.20.03 (docs/formats/asf-sources.md) by tests/support/asf_builder.hpp and
    // checked with tools/check/asf_reference.py, ffprobe and mutagen: the Header Object (File Properties, one audio Stream Properties Object, WMA 0x0161, 1 channel,
    // 8,000 Hz, block alignment 100; an empty Header Extension Object; a Content Description Object with Title "Title" and Author "Artist"), then the Data Object
    // with four data packets of 128 bytes (each holds one media object of 100 zero bytes; 100 ms per object, no preroll): 400 ms, 3,200 samples.
    private static readonly byte[] WmaFile = {
        0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C, 0x5A, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x04, 0x00, 0x00, 0x00, 0x01, 0x02, 0xA1, 0xDC, 0xAB, 0x8C, 0x47, 0xA9, 0xCF, 0x11, 0x8E, 0xE4, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65, 0x68, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE9, 0x38, 0x91, 0x0C, 0x1B, 0xBD, 0x81, 0x49, 0x81, 0xC5, 0x3A, 0xAB, 0x1D, 0x9F, 0x2E, 0x76, 0x8C, 0x03,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3E, 0xD5, 0xDE, 0xB1, 0x9D, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
        0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
        0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x3E, 0x00, 0x00, 0x91, 0x07, 0xDC, 0xB7, 0xB7, 0xA9, 0xCF, 0x11, 0x8E, 0xE6,
        0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65, 0x6A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x9E, 0x69, 0xF8, 0x4D, 0x5B, 0xCF, 0x11, 0xA8, 0xFD,
        0x00, 0x80, 0x5F, 0x5C, 0x44, 0x2B, 0x00, 0x57, 0xFB, 0x20, 0x55, 0x5B, 0xCF, 0x11, 0xA8, 0xFD, 0x00, 0x80, 0x5F, 0x5C, 0x44, 0x2B, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x61, 0x01, 0x01, 0x00,
        0x40, 0x1F, 0x00, 0x00, 0xD0, 0x07, 0x00, 0x00, 0x64, 0x00, 0x10, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xB5, 0x03, 0xBF, 0x5F, 0x2E, 0xA9, 0xCF, 0x11, 0x8E, 0xE3, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65, 0x2E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x11, 0xD2, 0xD3, 0xAB, 0xBA, 0xA9, 0xCF, 0x11, 0x8E, 0xE6, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33, 0x26,
        0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x00,
        0x0E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x00, 0x69, 0x00, 0x74, 0x00, 0x6C, 0x00, 0x65, 0x00, 0x00, 0x00, 0x41, 0x00, 0x72, 0x00,
        0x74, 0x00, 0x69, 0x00, 0x73, 0x00, 0x74, 0x00, 0x00, 0x00, 0x36, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11, 0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62,
        0xCE, 0x6C, 0x32, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE9, 0x38, 0x91, 0x0C, 0x1B, 0xBD, 0x81, 0x49, 0x81, 0xC5, 0x3A, 0xAB, 0x1D, 0x9F,
        0x2E, 0x76, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x08, 0x5D, 0x04, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00, 0x81, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x08, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x5D, 0x04, 0x64,
        0x00, 0x00, 0x00, 0x64, 0x00, 0x81, 0x01, 0x00, 0x00, 0x00, 0x00, 0x08, 0x64, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x08, 0x5D, 0x04, 0xC8, 0x00, 0x00, 0x00, 0x64, 0x00, 0x81, 0x02, 0x00, 0x00, 0x00, 0x00, 0x08, 0x64, 0x00, 0x00, 0x00,
        0xC8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x5D, 0x04, 0x2C, 0x01, 0x00, 0x00, 0x64, 0x00, 0x81, 0x03, 0x00,
        0x00, 0x00, 0x00, 0x08, 0x64, 0x00, 0x00, 0x00, 0x2C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

    // A Monkey's Audio (.ape) file of 200 bytes, built from docs/formats/monkeys-audio-sources.md by tests/support/ape_builder.hpp (the export
    // "abi_caller") and checked with tools/check/ape_audio_reference.py, ffprobe and mutagen: version 3.99, APE_DESCRIPTOR (52 bytes), APE_HEADER (level
    // 2000, 73,728 blocks per frame, 4,000 blocks in the final frame, one frame, 16 bits, 1 channel, 8,000 Hz), a seek table of one entry, one frame of 16
    // bytes, then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist": 4,000 samples, 500 ms.
    private static readonly byte[] ApeFile = {
        0x4D, 0x41, 0x43, 0x20, 0x96, 0x0F, 0x00, 0x00, 0x34, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x81, 0x7D, 0x6D, 0x31, 0xCA, 0xEB, 0xA3, 0xA5, 0xCA, 0x9B, 0xB6, 0xC0,
        0x9B, 0xBD, 0x0B, 0x8A, 0xD0, 0x07, 0x00, 0x00, 0x00, 0x20, 0x01, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x10, 0x00, 0x01, 0x00,
        0x40, 0x1F, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x38, 0x3F, 0xFF, 0xFA, 0xCE, 0xE7, 0xCA, 0x0D, 0x1C, 0xCC, 0x25, 0x83, 0x59, 0x92, 0x4D, 0xEE,
        0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x00, 0x54, 0x69,
        0x74, 0x6C, 0x65, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74,
        0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

    // A WavPack (.wv) file of 154 bytes, built from docs/formats/wavpack-sources.md by tests/support/wavpack_builder.hpp (the export "abi_caller")
    // and checked with tools/check/wavpack_reference.py, ffprobe and mutagen: one stereo block (version 0x410, lossless, 16 bits, 44,100 Hz, 4,000
    // samples, a bitstream of 16 bytes; the block is 50 bytes), then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist".
    private static readonly byte[] WvFile = {
        0x77, 0x76, 0x70, 0x6B, 0x2A, 0x00, 0x00, 0x00, 0x10, 0x04, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00,
        0x01, 0x18, 0xBC, 0x04, 0xDE, 0xC0, 0xDE, 0xC0, 0x0A, 0x08, 0xEA, 0xC1, 0x82, 0x0E, 0xB0, 0x87, 0x34, 0xEA, 0x1A, 0xF8, 0x69, 0x5B, 0xB5, 0x7D,
        0xDF, 0xB3, 0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x00,
        0x54, 0x69, 0x74, 0x6C, 0x65, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x00, 0x41, 0x72, 0x74, 0x69,
        0x73, 0x74, 0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

    // A WavPack DSD file of 68 bytes (the export "abi_caller_dsd"): one stereo block of 4,000 samples whose header says 44,100 Hz and carries the
    // DSD flag, with the sub-block 0x0e (the shift 3): rate_multiplier 8, so the DSD data runs at 8 x 44,100 Hz.  No tag.
    private static readonly byte[] WvDsdFile = {
        0x77, 0x76, 0x70, 0x6B, 0x3C, 0x00, 0x00, 0x00, 0x10, 0x04, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00,
        0x00, 0x18, 0x9C, 0x84, 0xDE, 0xC0, 0xDE, 0xC0, 0x0E, 0x08, 0x03, 0xBD, 0x5F, 0x58, 0x50, 0xCF, 0x75, 0xD4, 0x62, 0x7F, 0xA9, 0x40, 0x34, 0xAE,
        0x25, 0x33, 0x0A, 0x08, 0xAB, 0x92, 0x9D, 0x8E, 0x44, 0xEB, 0xEA, 0xDD, 0xAD, 0x78, 0x19, 0xB3, 0x13, 0xDC, 0x3F, 0x87 };

    // An Ogg Opus file of 161 bytes (M2.6g), built with the pages of tools/check/ogg_reference.py (written from docs/formats/ogg-sources.md) and
    // checked with it, ffprobe and mutagen: OpusHead (version 1, 1 channel, pre-skip 312, input rate 48,000 Hz, family 0) alone on the bos page,
    // OpusTags (vendor "ag4", TITLE=Title, ARTIST=Artist) on the second page, two audio packets of 3 bytes on the eos page with the granule
    // 312 + 2 x 960.
    private static readonly byte[] OggFile = {
        0x4F, 0x67, 0x67, 0x53, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41, 0x00, 0x00, 0x00, 0x00, 0x43, 0x6F,
        0x8F, 0x03, 0x01, 0x13, 0x4F, 0x70, 0x75, 0x73, 0x48, 0x65, 0x61, 0x64, 0x01, 0x01, 0x38, 0x01, 0x80, 0xBB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4F,
        0x67, 0x67, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41, 0x01, 0x00, 0x00, 0x00, 0x53, 0x30, 0x5E,
        0xC9, 0x01, 0x33, 0x4F, 0x70, 0x75, 0x73, 0x54, 0x61, 0x67, 0x73, 0x03, 0x00, 0x00, 0x00, 0x61, 0x67, 0x34, 0x02, 0x00, 0x00, 0x00, 0x0B, 0x00,
        0x00, 0x00, 0x54, 0x49, 0x54, 0x4C, 0x45, 0x3D, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x0D, 0x00, 0x00, 0x00, 0x41, 0x52, 0x54, 0x49, 0x53, 0x54, 0x3D,
        0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x4F, 0x67, 0x67, 0x53, 0x00, 0x04, 0xB8, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41,
        0x02, 0x00, 0x00, 0x00, 0xB2, 0xD4, 0xC7, 0x28, 0x02, 0x03, 0x03, 0xF8, 0xFF, 0xFE, 0xF8, 0xFF, 0xFE };

    // A raw AAC (ADTS) file of 202 bytes (M2.6h), built here byte by byte from docs/formats/aac-sources.md and checked with tools/check/aac_reference.py,
    // ffprobe (aac LC, 2 channels, 3 packets; the title and the artist of the ID3v1 tag) and mutagen (ADTS, 44,100 Hz, 2 channels, the ID3v2 TIT2):
    // an ID3v2.3 tag of 26 bytes (TIT2 "Title"), three ADTS frames of 16 bytes (MPEG-4, LC, 44,100 Hz, channel configuration 2, no CRC, buffer
    // fullness 0x7FF, one raw data block of 9 zero bytes: FF F1 50 80 02 1F FC) and an ID3v1 tag (title "V1title", artist "Artist", genre 255).
    private static byte[] AacFile() {
        byte[] b = new byte[202];
        byte[] id3 = { 0x49, 0x44, 0x33, 3, 0, 0, 0, 0, 0, 16, 0x54, 0x49, 0x54, 0x32, 0, 0, 0, 6, 0, 0, 0, 0x54, 0x69, 0x74, 0x6C, 0x65 };
        byte[] header = { 0xFF, 0xF1, 0x50, 0x80, 0x02, 0x1F, 0xFC };
        Array.Copy(id3, 0, b, 0, id3.Length);
        for (int i = 0; i < 3; ++i) Array.Copy(header, 0, b, 26 + 16 * i, header.Length);
        byte[] tag = Encoding.ASCII.GetBytes("TAG");
        byte[] title = Encoding.ASCII.GetBytes("V1title");
        byte[] artist = Encoding.ASCII.GetBytes("Artist");
        Array.Copy(tag, 0, b, 74, tag.Length);
        Array.Copy(title, 0, b, 77, title.Length);
        Array.Copy(artist, 0, b, 107, artist.Length);
        b[201] = 0xFF;
        return b;
    }

    // An MP4 (.m4a) file of 2,653 bytes, built from the QuickTime File Format Specification and the ISO box layouts of docs/formats/mp4-sources.md:
    // ftyp (major brand "M4A "), moov with mvhd, one trak (tkhd, mdia with mdhd 8,000 Hz, hdlr soun, minf with smhd, dinf/dref and stbl: one ISO
    // AudioSampleEntry "twos" (1 channel, 16 bits, 8,000 Hz), 1,000 samples of 2 bytes in one chunk at offset 653) and udta/meta (handler mdir) with
    // the iTunes items (c)nam "Title" and (c)ART "Artist" (data type 1, UTF-8), then mdat with 2,000 zero bytes.  The head up to the mdat payload:
    private static readonly byte[] M4aHead = {
        // ftyp: major brand M4A , minor 0, compatible M4A  isom
        0, 0, 0, 0x18, 0x66, 0x74, 0x79, 0x70, 0x4D, 0x34, 0x41, 0x20, 0, 0, 0, 0, 0x4D, 0x34, 0x41, 0x20, 0x69, 0x73, 0x6F, 0x6D,
        // moov
        0, 0, 2, 0x6D, 0x6D, 0x6F, 0x6F, 0x76,
        // mvhd: timescale 8000, duration 1000, rate 1.0, volume 1.0, matrix, next track 2
        0, 0, 0, 0x6C, 0x6D, 0x76, 0x68, 0x64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1F, 0x40, 0, 0, 3, 0xE8, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
        // trak
        0, 0, 1, 0x81, 0x74, 0x72, 0x61, 0x6B,
        // tkhd: enabled, track 1, duration 1000
        0, 0, 0, 0x5C, 0x74, 0x6B, 0x68, 0x64, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 0xE8, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0,
        // mdia
        0, 0, 1, 0x1D, 0x6D, 0x64, 0x69, 0x61,
        // mdhd: timescale 8000, duration 1000, language und
        0, 0, 0, 0x20, 0x6D, 0x64, 0x68, 0x64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1F, 0x40, 0, 0, 3, 0xE8, 0x55, 0xC4, 0, 0,
        // hdlr: soun (ISO form, empty name)
        0, 0, 0, 0x21, 0x68, 0x64, 0x6C, 0x72, 0, 0, 0, 0, 0, 0, 0, 0, 0x73, 0x6F, 0x75, 0x6E, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        // minf
        0, 0, 0, 0xD4, 0x6D, 0x69, 0x6E, 0x66,
        // smhd
        0, 0, 0, 0x10, 0x73, 0x6D, 0x68, 0x64, 0, 0, 0, 0, 0, 0, 0, 0,
        // dinf/dref: one url  entry with the self flag
        0, 0, 0, 0x24, 0x64, 0x69, 0x6E, 0x66, 0, 0, 0, 0x1C, 0x64, 0x72, 0x65, 0x66, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0x0C, 0x75, 0x72, 0x6C, 0x20,
        0, 0, 0, 1,
        // stbl
        0, 0, 0, 0x98, 0x73, 0x74, 0x62, 0x6C,
        // stsd: one twos entry (AudioSampleEntry: 1 channel, 16 bits, 8000 Hz)
        0, 0, 0, 0x34, 0x73, 0x74, 0x73, 0x64, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0x24, 0x74, 0x77, 0x6F, 0x73, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 1, 0, 0x10, 0, 0, 0, 0, 0x1F, 0x40, 0, 0,
        // stts: 1000 samples of duration 1
        0, 0, 0, 0x18, 0x73, 0x74, 0x74, 0x73, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 3, 0xE8, 0, 0, 0, 1,
        // stsc: chunk 1, 1000 samples, description 1
        0, 0, 0, 0x1C, 0x73, 0x74, 0x73, 0x63, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 3, 0xE8, 0, 0, 0, 1,
        // stsz: every sample 2 bytes, 1000 samples
        0, 0, 0, 0x14, 0x73, 0x74, 0x73, 0x7A, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 3, 0xE8,
        // stco: one chunk at 653
        0, 0, 0, 0x14, 0x73, 0x74, 0x63, 0x6F, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 2, 0x8D,
        // udta/meta (ISO full box)
        0, 0, 0, 0x78, 0x75, 0x64, 0x74, 0x61, 0, 0, 0, 0x70, 0x6D, 0x65, 0x74, 0x61, 0, 0, 0, 0,
        // hdlr: mdir appl
        0, 0, 0, 0x21, 0x68, 0x64, 0x6C, 0x72, 0, 0, 0, 0, 0, 0, 0, 0, 0x6D, 0x64, 0x69, 0x72, 0x61, 0x70, 0x70, 0x6C, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        // ilst: (c)nam data(1) Title, (c)ART data(1) Artist
        0, 0, 0, 0x43, 0x69, 0x6C, 0x73, 0x74, 0, 0, 0, 0x1D, 0xA9, 0x6E, 0x61, 0x6D, 0, 0, 0, 0x15, 0x64, 0x61, 0x74, 0x61, 0, 0, 0, 1, 0, 0, 0, 0,
        0x54, 0x69, 0x74, 0x6C, 0x65, 0, 0, 0, 0x1E, 0xA9, 0x41, 0x52, 0x54, 0, 0, 0, 0x16, 0x64, 0x61, 0x74, 0x61, 0, 0, 0, 1, 0, 0, 0, 0, 0x41,
        0x72, 0x74, 0x69, 0x73, 0x74,
        // mdat: 2000 bytes of silence follow
        0, 0, 7, 0xD8, 0x6D, 0x64, 0x61, 0x74 };

    private static uint FlacCrc8(byte[] p, int offset, int count)
    {
        uint crc = 0;
        for (int k = 0; k < count; ++k)
        {
            crc ^= p[offset + k];
            for (int i = 0; i < 8; ++i) crc = (crc & 0x80u) != 0 ? ((crc << 1) ^ 0x07u) & 0xFFu : (crc << 1) & 0xFFu;
        }
        return crc;
    }

    private static uint FlacCrc16(byte[] p, int offset, int count)
    {
        uint crc = 0;
        for (int k = 0; k < count; ++k)
        {
            crc ^= (uint)p[offset + k] << 8;
            for (int i = 0; i < 8; ++i) crc = (crc & 0x8000u) != 0 ? ((crc << 1) ^ 0x8005u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
        }
        return crc;
    }

    // One frame of 12 bytes at p[offset]: the frame number n.
    private static void FlacFrame(byte[] p, int offset, byte n)
    {
        p[offset] = 0xFF; p[offset + 1] = 0xF8; p[offset + 2] = 0x64; p[offset + 3] = 0x08; p[offset + 4] = n; p[offset + 5] = 0x0F;
        p[offset + 6] = (byte)FlacCrc8(p, offset, 6);
        p[offset + 7] = 0; p[offset + 8] = 0; p[offset + 9] = 0;
        uint crc = FlacCrc16(p, offset, 10);
        p[offset + 10] = (byte)(crc >> 8); p[offset + 11] = (byte)(crc & 0xFF);
    }

    private static byte[] tagged;
    private static int reads;
    private static Native.SizeFn sizeCallback = delegate(IntPtr user, out long size) { size = tagged.Length; return 0; };   // alive while the handle exists
    private static Native.ReadFn readCallback = delegate(IntPtr user, long offset, IntPtr buf, int length)
    {
        reads++;
        if (offset < 0 || offset >= tagged.Length) return 0;
        int n = (int)Math.Min((long)length, tagged.Length - offset);
        Marshal.Copy(tagged, (int)offset, buf, n);
        return n;
    };

    // The write path of M3 on a copy of the tagged file: Title and Track are set, the tag grows (a rebuild), the audio stays the same bytes.
    private static string Md5Of(IntPtr f)
    {
        byte[] digest = new byte[32];
        int scheme;
        IntPtr err;
        Native.ag4_audio_digest(f, 1, IntPtr.Zero, digest, digest.Length, out scheme, out err);
        Native.ag4_error_free(err);
        return BitConverter.ToString(digest, 0, 16).Replace("-", "").ToLowerInvariant();
    }

    private static void WalkSave(string savedPath, byte[] bytes)
    {
        IntPtr err;
        IntPtr f;
        IntPtr again;
        int changed;
        int state;
        int needed;
        byte[] buf = new byte[64];
        File.WriteAllBytes(savedPath, bytes);
        Line("save.open", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
        Line("save.null_value", Native.ag4_set_field(f, 1, null, out err));
        Native.ag4_error_free(err);
        Line("save.field_none", Native.ag4_set_field(f, 0, Utf8z("x"), out err));
        Native.ag4_error_free(err);
        Line("save.set_title", Native.ag4_set_field(f, 1, Utf8z("Saved"), out err));
        Line("save.set_track", Native.ag4_set_field(f, 9, Utf8z("5"), out err));
        Native.ag4_has_changes(f, out changed);
        Line("save.has_changes", changed);
        Native.ag4_get_state(f, out state);
        Line("save.state", state);
        StringOrStatus("save.title_before", Native.ag4_get_field(f, 1, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        Native.SaveReport report = new Native.SaveReport();
        report.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
        report.Strategy = -1;
        Line("save.status", Native.ag4_save_changes(f, IntPtr.Zero, ref report, out err));
        Native.ag4_error_free(err);
        Line("save.strategy", report.Strategy);
        Line("save.bytes_written_positive", report.BytesWritten > 0 ? 1 : 0);
        Line("save.warnings", report.WarningCount);
        Native.ag4_get_state(f, out state);
        Line("save.state_after", state);
        Native.ag4_has_changes(f, out changed);
        Line("save.has_changes_after", changed);
        StringOrStatus("save.title", Native.ag4_get_field(f, 1, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        StringOrStatus("save.track", Native.ag4_get_field(f, 9, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        Text("save.digest.md5", Md5Of(f));
        Line("save.reopen", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out again, out err));
        StringOrStatus("save.reopen.title", Native.ag4_get_field(again, 1, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        StringOrStatus("save.reopen.track", Native.ag4_get_field(again, 9, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        Native.ag4_close(again);
        report.Strategy = -1;
        Line("save.no_change.status", Native.ag4_save_changes(f, IntPtr.Zero, ref report, out err));
        Native.ag4_error_free(err);
        Line("save.no_change.strategy", report.Strategy);
        Line("save.discard", Native.ag4_discard_changes(f, out err));
        Native.ag4_error_free(err);
        Line("save.close", Native.ag4_close(f));
        // writing per tag: a fresh copy of the same bytes; the refusals of the calls per tag and per item
        long id;
        File.WriteAllBytes(savedPath, bytes);
        Line("tagedit.open", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
        Line("tagedit.null", Native.ag4_remove_tag(IntPtr.Zero, 1, out err));
        Native.ag4_error_free(err);
        Line("tagedit.unknown", Native.ag4_remove_tag(f, 999999, out err));
        Native.ag4_error_free(err);
        Line("tagedit.add_v2_2", Native.ag4_add_tag(f, 2, out id, out err));
        Native.ag4_error_free(err);
        Line("tagedit.set_field_unknown_tag", Native.ag4_set_tag_field(f, 999999, 1, Utf8z("x"), out err));
        Native.ag4_error_free(err);
        Line("tagedit.set_item_unknown_tag", Native.ag4_set_item_text(f, 999999, Utf8z("TXXX"), Utf8z("d"), null, Utf8z("x"), out id, out err));
        Native.ag4_error_free(err);
        Line("tagedit.remove_item_unknown", Native.ag4_remove_item(f, 999999, out err));
        Native.ag4_error_free(err);
        StringOrStatus("tagedit.field_unknown_tag", Native.ag4_get_tag_field(f, 999999, 1, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        long item;
        Line("tagedit.add_ape1", Native.ag4_add_tag(f, 5, out id, out err));
        Native.ag4_error_free(err);
        Line("tagedit.add_ape2", Native.ag4_add_tag(f, 6, out id, out err));
        Native.ag4_error_free(err);
        Line("tagedit.ape_item_language", Native.ag4_set_item_text(f, id, Utf8z("Title"), null, Utf8z("eng"), Utf8z("x"), out item, out err));
        Native.ag4_error_free(err);
        Line("tagedit.ape_item_empty", Native.ag4_set_item_text(f, id, Utf8z("Title"), null, null, Utf8z(""), out item, out err));
        Native.ag4_error_free(err);
        Line("tagedit.ape_item_key", Native.ag4_set_item_text(f, id, Utf8z("TAG"), null, null, Utf8z("x"), out item, out err));
        Native.ag4_error_free(err);
        Line("tagedit.close", Native.ag4_close(f));
        // the picture calls on a fresh copy: its ID3v2 tag holds an APIC with an empty description
        File.WriteAllBytes(savedPath, bytes);
        {
            long[] picTags = new long[4];
            long[] picIds = new long[4];
            int picCount;
            long added, ignored;
            byte[] zeros = new byte[16];
            byte[] image = new byte[64];
            byte[] picBuf = new byte[256];
            int picNeeded;
            Native.PictureInfo pinfo = new Native.PictureInfo();
            pinfo.StructSize = Marshal.SizeOf(typeof(Native.PictureInfo));
            Line("tagedit.pic.open", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
            Line("tagedit.pic.list_tags", Native.ag4_list_tags(f, picTags, 4, out picCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.tags", picCount);
            Line("tagedit.pic.list", Native.ag4_list_pictures(f, picIds, 4, out picCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.count", picCount);
            long oldPicture = picIds[0];
            Line("tagedit.pic.add_empty", Native.ag4_add_picture(f, picTags[0], 3, Utf8z(""), Png2x3, 33, out added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_x", Native.ag4_add_picture(f, picTags[0], 3, Utf8z("x"), Png2x3, 33, out added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_x_again", Native.ag4_add_picture(f, picTags[0], 3, Utf8z("x"), Png2x3, 33, out ignored, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_type21", Native.ag4_add_picture(f, picTags[0], 21, Utf8z("y"), Png2x3, 33, out ignored, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_zeros", Native.ag4_add_picture(f, picTags[0], 3, Utf8z("y"), zeros, 16, out added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.remove_zeros", Native.ag4_remove_picture(f, added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_as_bad", Native.ag4_add_picture_as(f, picTags[0], 3, Utf8z("image/x"), Utf8z("y"), -2, -1, -1, -1, zeros, 16, out ignored, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.add_as", Native.ag4_add_picture_as(f, picTags[0], 3, Utf8z("image/x"), Utf8z("y"), 1, 2, 3, 4, zeros, 16, out added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.remove_as", Native.ag4_remove_picture(f, added, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.info_added", Native.ag4_get_picture_info(f, added, ref pinfo, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.remove_old", Native.ag4_remove_picture(f, oldPicture, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.remove_old_again", Native.ag4_remove_picture(f, oldPicture, out err));
            Native.ag4_error_free(err);
            Native.SaveReport picReport = new Native.SaveReport();
            picReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
            picReport.Strategy = -1;
            Line("tagedit.pic.save", Native.ag4_save_changes(f, IntPtr.Zero, ref picReport, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.close", Native.ag4_close(f));
            Line("tagedit.pic.reopen", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
            Line("tagedit.pic.reopen.list", Native.ag4_list_pictures(f, picIds, 4, out picCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.reopen.count", picCount);
            pinfo = new Native.PictureInfo();
            pinfo.StructSize = Marshal.SizeOf(typeof(Native.PictureInfo));
            Line("tagedit.pic.reopen.info", Native.ag4_get_picture_info(f, picIds[0], ref pinfo, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.reopen.type", pinfo.Type);
            Line("tagedit.pic.reopen.width", pinfo.Width);
            Line("tagedit.pic.reopen.height", pinfo.Height);
            StringOrStatus("tagedit.pic.reopen.mime", Native.ag4_get_picture_string(f, picIds[0], 1, picBuf, picBuf.Length, out picNeeded, out err), picBuf);
            Native.ag4_error_free(err);
            StringOrStatus("tagedit.pic.reopen.description", Native.ag4_get_picture_string(f, picIds[0], 2, picBuf, picBuf.Length, out picNeeded, out err), picBuf);
            Native.ag4_error_free(err);
            Line("tagedit.pic.reopen.read", Native.ag4_read_picture(f, picIds[0], IntPtr.Zero, image, image.Length, out picNeeded, out err));
            Native.ag4_error_free(err);
            Line("tagedit.pic.reopen.bytes", picNeeded);
            bool same = true;
            for (int i = 0; i < 33; ++i) if (image[i] != Png2x3[i]) same = false;
            Line("tagedit.pic.reopen.same", same ? 1 : 0);
            Line("tagedit.pic.reopen.close", Native.ag4_close(f));
        }
        // a general field and an item per tag in one set of changes, on a fresh copy: both are written
        File.WriteAllBytes(savedPath, bytes);
        {
            long[] mixTags = new long[4];
            long[] mixItems = new long[4];
            int mixCount;
            long mixItem;
            Line("tagedit.mix.open", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
            Line("tagedit.mix.list_tags", Native.ag4_list_tags(f, mixTags, 4, out mixCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.mix.set_field", Native.ag4_set_field(f, 1, Utf8z("Mixed title"), out err));
            Native.ag4_error_free(err);
            Line("tagedit.mix.set_item", Native.ag4_set_item_text(f, mixTags[0], Utf8z("TXXX"), Utf8z("d"), null, Utf8z("x"), out mixItem, out err));
            Native.ag4_error_free(err);
            Native.SaveReport mixReport = new Native.SaveReport();
            mixReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
            Line("tagedit.mix.save", Native.ag4_save_changes(f, IntPtr.Zero, ref mixReport, out err));
            Native.ag4_error_free(err);
            Line("tagedit.mix.close", Native.ag4_close(f));
            Line("tagedit.mix.reopen", Native.ag4_open(Utf8z(savedPath), IntPtr.Zero, out f, out err));
            StringOrStatus("tagedit.mix.reopen.title", Native.ag4_get_field(f, 1, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            Line("tagedit.mix.reopen.list_tags", Native.ag4_list_tags(f, mixTags, 4, out mixCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.mix.reopen.list_items", Native.ag4_list_items(f, mixTags[0], mixItems, 4, out mixCount, out err));
            Native.ag4_error_free(err);
            Line("tagedit.mix.reopen.items", mixCount);
            StringOrStatus("tagedit.mix.reopen.key", Native.ag4_get_item_string(f, mixItems[2], 1, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            StringOrStatus("tagedit.mix.reopen.description", Native.ag4_get_item_string(f, mixItems[2], 2, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            StringOrStatus("tagedit.mix.reopen.text", Native.ag4_get_item_text(f, mixItems[2], 0, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            Line("rating.set", Native.ag4_set_field(f, 20, Utf8z("196"), out err));
            Native.ag4_error_free(err);
            Line("rating.gain_set", Native.ag4_set_field(f, 21, Utf8z("-6.50 dB"), out err));
            Native.ag4_error_free(err);
            Line("rating.no_byte", Native.ag4_set_tag_field(f, mixTags[0], 20, Utf8z("256"), out err));
            Native.ag4_error_free(err);
            Line("rating.save", Native.ag4_save_changes(f, IntPtr.Zero, ref mixReport, out err));
            Native.ag4_error_free(err);
            StringOrStatus("rating.value", Native.ag4_get_field(f, 20, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            StringOrStatus("rating.gain", Native.ag4_get_field(f, 21, buf, buf.Length, out needed, out err), buf);
            Native.ag4_error_free(err);
            Line("tagedit.mix.reopen.close", Native.ag4_close(f));
        }
        File.Delete(savedPath);
    }

    private static void StringOrStatus(string name, int status, byte[] buf)
    {
        if (status == 0) Text(name, FromBuffer(buf));
        else Line(name, status);
    }

    // The walk through the read path on one handle (the expected values come from the bytes above and the 200 frames behind them).
    private static void WalkHandle(string prefix, IntPtr f)
    {
        IntPtr err;
        int needed;
        int count;
        byte[] buf = new byte[256];
        Native.AudioProperties p = new Native.AudioProperties();
        p.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
        Native.ag4_get_audio_properties(f, ref p, out err);
        Line(prefix + ".props.sample_rate", p.SampleRate);
        Line(prefix + ".props.channels", p.Channels);
        Line(prefix + ".props.channel_mode", p.ChannelMode);
        Line(prefix + ".props.bitrate_nominal", p.BitrateNominal);
        Line(prefix + ".props.samples", p.Samples);
        Line(prefix + ".props.samples_exact", p.SamplesExact);
        Line(prefix + ".props.duration_ms", p.DurationMs);
        Line(prefix + ".props.audio_start", p.AudioStart);
        Line(prefix + ".props.audio_end", p.AudioEnd);
        Native.Identity id = new Native.Identity();
        id.StructSize = Marshal.SizeOf(typeof(Native.Identity));
        Native.ag4_get_identity(f, ref id, out err);
        Line(prefix + ".identity.container", id.Container);
        Line(prefix + ".identity.codec", id.Codec);
        Native.ag4_get_diagnostics(f, buf, buf.Length, out needed, out err);
        Line(prefix + ".diagnostics.mention_padding", FromBuffer(buf).Contains("padding") ? 1 : 0);
        long[] pairs = new long[4];
        Line(prefix + ".ranges.status", Native.ag4_get_audio_ranges(f, IntPtr.Zero, pairs, 2, out count, out err));
        Line(prefix + ".ranges.count", count);
        Line(prefix + ".ranges.offset", pairs[0]);
        Line(prefix + ".ranges.length", pairs[1]);
        StringOrStatus(prefix + ".field.title", Native.ag4_get_field(f, 1, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        StringOrStatus(prefix + ".field.artist", Native.ag4_get_field(f, 2, buf, buf.Length, out needed, out err), buf);
        Native.ag4_error_free(err);
        Native.ag4_get_field_count(f, 1, out count, out err);
        Line(prefix + ".field.title_count", count);
        long[] ids = new long[4];
        Native.ag4_list_tags(f, ids, 4, out count, out err);
        Line(prefix + ".tags.count", count);
        Native.TagInfo tag = new Native.TagInfo();
        tag.StructSize = Marshal.SizeOf(typeof(Native.TagInfo));
        Native.ag4_get_tag_info(f, ids[0], ref tag, out err);
        Line(prefix + ".tag.type", tag.Type);
        Line(prefix + ".tag.position", tag.Position);
        Line(prefix + ".tag.items", tag.ItemCount);
        Line(prefix + ".tag.pictures", tag.PictureCount);
        Line(prefix + ".tag.length", tag.Length);
        Native.ag4_list_items(f, ids[0], ids, 4, out count, out err);
        Line(prefix + ".items.count", count);
        long first = ids[0];
        long second = ids[1];
        Native.ItemInfo item = new Native.ItemInfo();
        item.StructSize = Marshal.SizeOf(typeof(Native.ItemInfo));
        Native.ag4_get_item_info(f, first, ref item, out err);
        StringOrStatus(prefix + ".item0.key", Native.ag4_get_item_string(f, first, 1, buf, buf.Length, out needed, out err), buf);
        Line(prefix + ".item0.kind", item.Kind);
        StringOrStatus(prefix + ".item0.text", Native.ag4_get_item_text(f, first, 0, buf, buf.Length, out needed, out err), buf);
        Native.ag4_get_item_info(f, second, ref item, out err);
        StringOrStatus(prefix + ".item1.key", Native.ag4_get_item_string(f, second, 1, buf, buf.Length, out needed, out err), buf);
        Line(prefix + ".item1.kind", item.Kind);
        Native.ag4_list_pictures(f, ids, 4, out count, out err);
        Line(prefix + ".pictures.count", count);
        Native.PictureInfo pic = new Native.PictureInfo();
        pic.StructSize = Marshal.SizeOf(typeof(Native.PictureInfo));
        Native.ag4_get_picture_info(f, ids[0], ref pic, out err);
        Line(prefix + ".picture.type", pic.Type);
        Line(prefix + ".picture.format", pic.ImageFormat);
        Line(prefix + ".picture.width", pic.Width);
        Line(prefix + ".picture.height", pic.Height);
        Line(prefix + ".picture.depth", pic.Depth);
        Line(prefix + ".picture.size", pic.Size);
        StringOrStatus(prefix + ".picture.mime", Native.ag4_get_picture_string(f, ids[0], 1, buf, buf.Length, out needed, out err), buf);
        byte[] image = new byte[64];
        Line(prefix + ".picture.read", Native.ag4_read_picture(f, ids[0], IntPtr.Zero, image, image.Length, out needed, out err));
        Line(prefix + ".picture.bytes", needed);
        Line(prefix + ".picture.first_byte", image[0]);
        byte[] digest = new byte[32];
        for (int i = 0; i < digest.Length; ++i) digest[i] = 0xAA;
        int scheme;
        Line(prefix + ".digest.small", Native.ag4_audio_digest(f, 1, IntPtr.Zero, digest, 15, out scheme, out err));
        Native.ag4_error_free(err);
        Line(prefix + ".digest.small_untouched", digest[0] == 0xAA ? 1 : 0);
        Line(prefix + ".digest.status", Native.ag4_audio_digest(f, 1, IntPtr.Zero, digest, digest.Length, out scheme, out err));
        Line(prefix + ".digest.scheme", scheme);
        Text(prefix + ".digest.md5", BitConverter.ToString(digest, 0, 16).Replace("-", "").ToLowerInvariant());
    }
    private static void Text(string name, string value) { Emit(name + "=" + value + "\n"); }

    private static byte[] Utf8z(string s) { return Encoding.UTF8.GetBytes(s + "\0"); }

    private static string FromBuffer(byte[] buf)
    {
        int end = Array.IndexOf(buf, (byte)0);
        return Encoding.UTF8.GetString(buf, 0, end < 0 ? buf.Length : end);
    }

    private static bool MessageNotEmpty(IntPtr e)
    {
        int needed;
        if (Native.ag4_error_message(e, null, 0, out needed) != 0 || needed <= 1) return false;
        byte[] buf = new byte[needed];
        return Native.ag4_error_message(e, buf, needed, out needed) == 0 && buf[0] != 0;
    }

    private static string Warning(IntPtr e, int index)
    {
        if (e == IntPtr.Zero) return "";
        byte[] buf = new byte[256];
        int needed;
        if (Native.ag4_error_warning(e, index, buf, buf.Length, out needed) != 0) return "";
        return FromBuffer(buf);
    }

    public static int Main()
    {
        IntPtr err;
        IntPtr cfg;
        IntPtr cfg2;
        long value;

        Line("abi_version", Native.ag4_abi_version());
        Line("version", Native.ag4_version());
        int[] statuses = { 0, 1, -100, -205, -207, -301, -308, -900, -1, 12345 };
        foreach (int status in statuses)
            Text("status." + status.ToString(CultureInfo.InvariantCulture), Marshal.PtrToStringAnsi(Native.ag4_status_name(status)));

        {
            Native.Capabilities caps = new Native.Capabilities();
            caps.StructSize = Marshal.SizeOf(typeof(Native.Capabilities));
            Line("caps.status", Native.ag4_capabilities(ref caps));
            int expectedFlags = (Environment.OSVersion.Platform == PlatformID.Unix && File.Exists("/proc/version")) ? 1 : 0;  // OFD locks: Linux only
            Line("caps.flags_match_platform", caps.Flags == expectedFlags ? 1 : 0);
            Line("caps.formats", caps.Formats);
            caps.StructSize = 8;
            Line("caps.small_struct", Native.ag4_capabilities(ref caps));
            Line("caps.null", Native.ag4_capabilities(IntPtr.Zero));
        }

        Line("cfg.create", Native.ag4_config_create(out cfg, out err));
        int[] defaultOptions = { OptId3v2Version, OptLinks, OptReadBlockSize, OptCopyBlockSize, OptDigestAlgorithm, OptLogLevel, OptMaxPicturesPerFile };
        foreach (int option in defaultOptions)
        {
            value = -1;
            Native.ag4_config_get_int(cfg, option, out value, out err);
            Line("default." + option.ToString(CultureInfo.InvariantCulture), value);
        }

        Line("set.402.4", Native.ag4_config_set_int(cfg, OptId3v2Version, 4, out err));
        Native.ag4_config_get_int(cfg, OptId3v2Version, out value, out err);
        Line("get.402", value);
        {
            Native.ErrorInfo info = new Native.ErrorInfo();
            info.StructSize = Marshal.SizeOf(typeof(Native.ErrorInfo));
            Line("set.402.5", Native.ag4_config_set_int(cfg, OptId3v2Version, 5, out err));
            if (err != IntPtr.Zero && Native.ag4_error_get(err, ref info) == 0)
            {
                Line("error.status", info.Status);
                Line("error.info_size", info.StructSize);
                Line("error.position", info.FilePosition);
                Line("error.warnings", info.WarningCount);
                Line("error.message_nonempty", MessageNotEmpty(err) ? 1 : 0);
            }
            else
            {
                Text("error.status", "no error object");
            }
            Native.ag4_error_free(err);
        }
        Line("set.402.3", Native.ag4_config_set_int(cfg, OptId3v2Version, 3, out err));
        Line("combo.utf8_with_v3", Native.ag4_config_set_int(cfg, OptId3v2Encoding, Id3v2Utf8, out err));
        Native.ag4_error_free(err);
        Line("set.402.4_again", Native.ag4_config_set_int(cfg, OptId3v2Version, 4, out err));
        Line("combo.utf8_with_v4", Native.ag4_config_set_int(cfg, OptId3v2Encoding, Id3v2Utf8, out err));

        {
            string utf8 = "Käse/日本語";  // Kase with an a-umlaut, a slash and three Japanese characters: 15 bytes in UTF-8
            int needed;
            byte[] small = new byte[8];
            byte[] exact = new byte[16];
            int untouched = 1;
            Line("string.set", Native.ag4_config_set_string(cfg, OptLinkBaseDirectory, Utf8z(utf8), out err));
            Native.ag4_config_get_string(cfg, OptLinkBaseDirectory, null, 0, out needed, out err);
            Line("string.needed", needed);
            for (int i = 0; i < small.Length; i++) small[i] = 0x55;
            Line("string.small", Native.ag4_config_get_string(cfg, OptLinkBaseDirectory, small, small.Length, out needed, out err));
            Native.ag4_error_free(err);
            for (int i = 0; i < small.Length; i++) if (small[i] != 0x55) untouched = 0;
            Line("string.small_untouched", untouched);
            Line("string.exact", Native.ag4_config_get_string(cfg, OptLinkBaseDirectory, exact, exact.Length, out needed, out err));
            Line("string.roundtrip", FromBuffer(exact) == utf8 ? 1 : 0);
        }

        Line("cfg2.create", Native.ag4_config_create(out cfg2, out err));
        {
            byte[] textIn = Encoding.UTF8.GetBytes("Id3v2Version = 4\nLinks = LocalFiles\n");
            int needed;
            Line("load.status", Native.ag4_config_load(cfg2, textIn, textIn.Length, out err));
            Native.ag4_config_get_int(cfg2, OptId3v2Version, out value, out err);
            Line("load.402", value);
            Native.ag4_config_get_int(cfg2, OptLinks, out value, out err);
            Line("load.200", value);
            Line("save.status", Native.ag4_config_save(cfg2, null, 0, out needed, out err));
            byte[] saved = new byte[needed];
            Native.ag4_config_save(cfg2, saved, needed, out needed, out err);
            Line("save.mentions_version", FromBuffer(saved).Contains("Id3v2Version = 4") ? 1 : 0);
        }
        {
            byte[] bad = Encoding.UTF8.GetBytes("NoSuchOption = 1\n");
            Native.ErrorInfo info = new Native.ErrorInfo();
            info.StructSize = Marshal.SizeOf(typeof(Native.ErrorInfo));
            Line("unknown_key.status", Native.ag4_config_load(cfg2, bad, bad.Length, out err));
            if (err != IntPtr.Zero && Native.ag4_error_get(err, ref info) == 0) Line("unknown_key.warnings", info.WarningCount);
            Text("unknown_key.warning0", Warning(err, 0));
            Native.ag4_error_free(err);
        }

        Line("log.set", Native.ag4_config_set_log_callback(cfg, logCallback, IntPtr.Zero, out err));
        Line("log.clear", Native.ag4_config_set_log_callback(cfg, IntPtr.Zero, IntPtr.Zero, out err));
        Line("cfg.free", Native.ag4_config_free(cfg));
        Line("cfg2.free", Native.ag4_config_free(cfg2));
        Line("close.null", Native.ag4_close(IntPtr.Zero));

        {
            string dir = Path.Combine(Path.GetTempPath(), "ag4-abi-" + System.Diagnostics.Process.GetCurrentProcess().Id.ToString(CultureInfo.InvariantCulture) + "-Musik-ä");
            string original = Path.Combine(dir, "a.mp3");
            string temp = Path.Combine(dir, ".a.mp3.ag4-00ff.tmp");
            string orphan = Path.Combine(dir, ".c.mp3.ag4-00ff.tmp");
            Directory.CreateDirectory(dir);
            File.WriteAllBytes(original, new byte[32]);
            File.WriteAllBytes(temp, new byte[32]);
            Line("recover.clean", Native.ag4_recover(Utf8z(dir), IntPtr.Zero, out err));
            Line("recover.temp_removed", File.Exists(temp) ? 0 : 1);
            Line("recover.original_kept", File.Exists(original) ? 1 : 0);
            File.WriteAllBytes(orphan, new byte[32]);
            Line("recover.keep", Native.ag4_recover(Utf8z(dir), IntPtr.Zero, out err));
            Line("recover.kept_file_still_there", File.Exists(orphan) ? 1 : 0);
            Line("recover.keep_warning_ok", Warning(err, 0).StartsWith(".c.mp3.ag4-00ff.tmp", StringComparison.Ordinal) ? 1 : 0);
            Native.ag4_error_free(err);
            Line("recover.null_directory", Native.ag4_recover(IntPtr.Zero, IntPtr.Zero, out err));
            Native.ag4_error_free(err);
            Native.CallOptions options = new Native.CallOptions();
            options.StructSize = 8;
            Line("recover.small_options", Native.ag4_recover(Utf8z(dir), ref options, out err));
            Native.ag4_error_free(err);

            // 200 frames of MPEG 1 Layer III, 128 kbit/s, 44.1 kHz, no padding: 417 bytes each, header FF FB 90 00
            string song = Path.Combine(dir, "probe.mp3");
            string zero = Path.Combine(dir, "zero.bin");
            byte[] frames = new byte[200 * 417];
            for (int k = 0; k < 200; k++) { frames[k * 417] = 0xFF; frames[k * 417 + 1] = 0xFB; frames[k * 417 + 2] = 0x90; }
            File.WriteAllBytes(song, frames);
            File.WriteAllBytes(zero, new byte[4096]);
            Native.Identity id = new Native.Identity();
            id.StructSize = Marshal.SizeOf(typeof(Native.Identity));
            Line("probe.status", Native.ag4_probe(Utf8z(song), IntPtr.Zero, ref id, out err));
            Line("probe.container", id.Container);
            Line("probe.codec", id.Codec);
            Line("probe.version", id.Version);
            Line("probe.layer", id.Layer);
            Line("probe.profile", id.Profile);
            Line("probe.confidence", id.Confidence);
            id = new Native.Identity();
            id.StructSize = Marshal.SizeOf(typeof(Native.Identity));
            Line("probe.zero.status", Native.ag4_probe(Utf8z(zero), IntPtr.Zero, ref id, out err));
            Line("probe.zero.container", id.Container);
            Line("probe.zero.confidence", id.Confidence);
            Line("probe.missing", Native.ag4_probe(Utf8z(Path.Combine(dir, "missing.mp3")), IntPtr.Zero, ref id, out err));
            Native.ag4_error_free(err);
            id.StructSize = 8;
            Line("probe.small_struct", Native.ag4_probe(Utf8z(song), IntPtr.Zero, ref id, out err));
            Native.ag4_error_free(err);

            // the read path: the tag in front of the same frames, through the file and through custom I/O
            tagged = new byte[82 + 200 * 417];
            Array.Copy(TaggedHeader, tagged, 82);
            Array.Copy(frames, 0, tagged, 82, frames.Length);
            string taggedPath = Path.Combine(dir, "tagged.mp3");
            File.WriteAllBytes(taggedPath, tagged);
            IntPtr handle;
            Line("open.status", Native.ag4_open(Utf8z(taggedPath), IntPtr.Zero, out handle, out err));
            WalkHandle("open", handle);
            Line("open.close", Native.ag4_close(handle));
            Line("open.missing", Native.ag4_open(Utf8z(Path.Combine(dir, "missing.mp3")), IntPtr.Zero, out handle, out err));
            Native.ag4_error_free(err);
            Line("open.missing_out_null", handle == IntPtr.Zero ? 1 : 0);
            {
                byte[][] utf8 = { Utf8z(taggedPath), Utf8z(Path.Combine(dir, "missing.mp3")) };
                GCHandle[] pins = { GCHandle.Alloc(utf8[0], GCHandleType.Pinned), GCHandle.Alloc(utf8[1], GCHandleType.Pinned) };
                IntPtr[] paths = { pins[0].AddrOfPinnedObject(), pins[1].AddrOfPinnedObject() };
                IntPtr[] files = new IntPtr[2];
                int[] batch_statuses = { 12345, 12345 };
                Line("batch.status", Native.ag4_batch_analyze(paths, 2, IntPtr.Zero, files, batch_statuses, out err));
                Native.ag4_error_free(err);
                pins[0].Free();
                pins[1].Free();
                Line("batch.0.status", batch_statuses[0]);
                byte[] title = new byte[64];
                int titleNeeded;
                StringOrStatus("batch.0.title", Native.ag4_get_field(files[0], 1, title, title.Length, out titleNeeded, out err), title);
                Native.ag4_error_free(err);
                Line("batch.1.status", batch_statuses[1]);
                Line("batch.1.null", files[1] == IntPtr.Zero ? 1 : 0);
                Line("batch.close", Native.ag4_close(files[0]));
            }
            IntPtr hint = Marshal.AllocHGlobal(4);
            Marshal.Copy(new byte[] { 0x6D, 0x70, 0x33, 0 }, 0, hint, 4);
            Native.Io io = new Native.Io();
            io.StructSize = Marshal.SizeOf(typeof(Native.Io));
            io.Size = Marshal.GetFunctionPointerForDelegate(sizeCallback);
            io.ReadAt = Marshal.GetFunctionPointerForDelegate(readCallback);
            io.ExtensionHint = hint;
            IntPtr ioMemory = Marshal.AllocHGlobal(io.StructSize);
            Marshal.StructureToPtr(io, ioMemory, false);
            Native.CallOptions ioOptions = new Native.CallOptions();
            ioOptions.StructSize = Marshal.SizeOf(typeof(Native.CallOptions));
            ioOptions.Io = ioMemory;
            Line("io.status", Native.ag4_open(IntPtr.Zero, ref ioOptions, out handle, out err));
            WalkHandle("io", handle);
            Line("io.callbacks_called", reads > 0 ? 1 : 0);
            Line("io.close", Native.ag4_close(handle));
            {   // a WAV file next to the tagged MP3: PCM, 1,000 frames of silence, LIST/INFO
                byte[] wavBytes = new byte[4086];
                Array.Copy(WavHead, wavBytes, 44);
                Array.Copy(WavTail, 0, wavBytes, 4044, 42);
                string wavPath = Path.Combine(dir, "silence.wav");
                File.WriteAllBytes(wavPath, wavBytes);
                IntPtr wav;
                Native.ag4_open(Utf8z(wavPath), IntPtr.Zero, out wav, out err);
                Native.Identity wavId = new Native.Identity();
                wavId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(wav, ref wavId, out err);
                Line("wav.container", wavId.Container);
                Line("wav.codec", wavId.Codec);
                Native.AudioProperties wavProps = new Native.AudioProperties();
                wavProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(wav, ref wavProps, out err);
                Line("wav.samples", wavProps.Samples);
                byte[] wavBuf = new byte[64];
                int wavNeeded;
                StringOrStatus("wav.title", Native.ag4_get_field(wav, 1, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                Native.ag4_error_free(err);
                StringOrStatus("wav.artist", Native.ag4_get_field(wav, 2, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                Native.ag4_error_free(err);
                // the write path of M4 on the same file: "Title" to "Saved title" grows the INFO list, which has no room behind it, so the file is rebuilt
                Line("wav.save.set_title", Native.ag4_set_field(wav, 1, Utf8z("Saved title"), out err));
                Native.ag4_error_free(err);
                Native.SaveReport wavReport = new Native.SaveReport();
                wavReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                wavReport.Strategy = -1;
                Line("wav.save.status", Native.ag4_save_changes(wav, IntPtr.Zero, ref wavReport, out err));
                Native.ag4_error_free(err);
                Line("wav.save.strategy", wavReport.Strategy);
                IntPtr wavAgain;
                Line("wav.save.reopen", Native.ag4_open(Utf8z(wavPath), IntPtr.Zero, out wavAgain, out err));
                Native.ag4_error_free(err);
                StringOrStatus("wav.save.title", Native.ag4_get_field(wavAgain, 1, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                Native.ag4_error_free(err);
                StringOrStatus("wav.save.artist", Native.ag4_get_field(wavAgain, 2, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                Native.ag4_error_free(err);
                {   // the rules of the general fields: no tag to read, then the INFO list; the tag a field comes from
                    byte[] none = Utf8z("Wav.Read = None"), info = Utf8z("Wav.Read = Info"), both = Utf8z("Wav.Write = Info\nWav.Remove = Info");
                    IntPtr rules;
                    long[] first = new long[1];
                    long from;
                    int tagCount;
                    Native.ag4_config_create(out rules, out err);
                    Line("wav.rules.load", Native.ag4_config_load(rules, none, none.Length - 1, out err));
                    Native.ag4_error_free(err);
                    Line("wav.rules.set", Native.ag4_set_tag_rules(wavAgain, rules, out err));
                    Native.ag4_error_free(err);
                    StringOrStatus("wav.rules.title_none", Native.ag4_get_field(wavAgain, 1, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    Line("wav.rules.tag_none", Native.ag4_get_field_tag(wavAgain, 1, out from, out err));
                    Native.ag4_error_free(err);
                    Line("wav.rules.both", Native.ag4_config_load(rules, both, both.Length - 1, out err));
                    Native.ag4_error_free(err);
                    Native.ag4_config_load(rules, info, info.Length - 1, out err);
                    Native.ag4_error_free(err);
                    Native.ag4_set_tag_rules(wavAgain, rules, out err);
                    Native.ag4_error_free(err);
                    StringOrStatus("wav.rules.title", Native.ag4_get_field(wavAgain, 1, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    Native.ag4_list_tags(wavAgain, first, 1, out tagCount, out err);
                    Native.ag4_error_free(err);
                    Line("wav.rules.tag", Native.ag4_get_field_tag(wavAgain, 1, out from, out err));
                    Native.ag4_error_free(err);
                    Line("wav.rules.tag_is_info", from == first[0] && from != 0 ? 1 : 0);
                    // a map, a field by its name, and the value that waits for the save; nothing is saved
                    byte[] map = Utf8z("Maps =\nMap.Info.Mood = IMOO\nMap.Info.AlbumArtist = IART"), bad = Utf8z("Map.Info.Mood = MOODS");
                    int valueCount;
                    Line("wav.map.bad", Native.ag4_config_load(rules, bad, bad.Length - 1, out err));
                    Native.ag4_error_free(err);
                    Line("wav.map.load", Native.ag4_config_load(rules, map, map.Length - 1, out err));
                    Native.ag4_error_free(err);
                    Line("wav.map.set", Native.ag4_set_tag_rules(wavAgain, rules, out err));
                    Native.ag4_error_free(err);
                    StringOrStatus("wav.map.by_name", Native.ag4_get_named_field(wavAgain, Utf8z("albumartist"), wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    Line("wav.map.set_mood", Native.ag4_set_named_field(wavAgain, Utf8z("Mood"), Utf8z("calm"), out err));
                    Native.ag4_error_free(err);
                    StringOrStatus("wav.map.edited", Native.ag4_get_edited_named_field(wavAgain, Utf8z("mood"), wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    StringOrStatus("wav.map.edited_title", Native.ag4_get_edited_field(wavAgain, 1, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    Line("wav.map.count", Native.ag4_get_named_field_count(wavAgain, Utf8z("Mood"), out valueCount, out err));
                    Native.ag4_error_free(err);
                    Line("wav.map.values", valueCount);
                    StringOrStatus("wav.map.value", Native.ag4_get_named_field_value(wavAgain, Utf8z("Artist"), 0, wavBuf, wavBuf.Length, out wavNeeded, out err), wavBuf);
                    Native.ag4_error_free(err);
                    Line("wav.map.remove_mood", Native.ag4_remove_named_field(wavAgain, Utf8z("Mood"), out err));
                    Native.ag4_error_free(err);
                    Line("wav.map.removed", Native.ag4_get_edited_named_field(wavAgain, Utf8z("Mood"), wavBuf, wavBuf.Length, out wavNeeded, out err));
                    Native.ag4_error_free(err);
                    Line("wav.map.discard", Native.ag4_discard_changes(wavAgain, out err));
                    Native.ag4_error_free(err);
                    Native.ag4_config_free(rules);
                }
                {   // writing per tag on the reopened file: the INFO list, no ID3v1 tag, a key of three bytes, a field, the save
                    long[] wavTags = new long[4];
                    int wavCount;
                    long wavTid, wavIid;
                    Line("wav.tagedit.list", Native.ag4_list_tags(wavAgain, wavTags, 4, out wavCount, out err));
                    Native.ag4_error_free(err);
                    long infoId = wavTags[0];
                    Line("wav.tagedit.add_v1", Native.ag4_add_tag(wavAgain, 1, out wavTid, out err));
                    Native.ag4_error_free(err);
                    Line("wav.tagedit.key", Native.ag4_set_item_text(wavAgain, infoId, Utf8z("ABC"), null, null, Utf8z("x"), out wavIid, out err));
                    Native.ag4_error_free(err);
                    Line("wav.tagedit.set", Native.ag4_set_tag_field(wavAgain, infoId, 2, Utf8z("Per tag"), out err));
                    Native.ag4_error_free(err);
                    Line("wav.tagedit.save", Native.ag4_save_changes(wavAgain, IntPtr.Zero, ref wavReport, out err));
                    Native.ag4_error_free(err);
                }
                Native.ag4_close(wavAgain);
                Native.ag4_close(wav);
            }
            {   // an AIFF file next to the tagged MP3: 1,000 frames of silence, NAME and AUTH
                byte[] aiffBytes = new byte[4082];
                Array.Copy(AiffHead, aiffBytes, 82);
                string aiffPath = Path.Combine(dir, "silence.aiff");
                File.WriteAllBytes(aiffPath, aiffBytes);
                IntPtr aiff;
                Native.ag4_open(Utf8z(aiffPath), IntPtr.Zero, out aiff, out err);
                Native.Identity aiffId = new Native.Identity();
                aiffId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(aiff, ref aiffId, out err);
                Line("aiff.container", aiffId.Container);
                Line("aiff.codec", aiffId.Codec);
                Native.AudioProperties aiffProps = new Native.AudioProperties();
                aiffProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(aiff, ref aiffProps, out err);
                Line("aiff.samples", aiffProps.Samples);
                byte[] aiffBuf = new byte[64];
                int aiffNeeded;
                StringOrStatus("aiff.title", Native.ag4_get_field(aiff, 1, aiffBuf, aiffBuf.Length, out aiffNeeded, out err), aiffBuf);
                Native.ag4_error_free(err);
                StringOrStatus("aiff.artist", Native.ag4_get_field(aiff, 2, aiffBuf, aiffBuf.Length, out aiffNeeded, out err), aiffBuf);
                Native.ag4_error_free(err);
                // the write path of M4 on the same file: "Title" to "Saved title" grows the NAME chunk, which has no room behind it, so the file is rebuilt
                Line("aiff.save.set_title", Native.ag4_set_field(aiff, 1, Utf8z("Saved title"), out err));
                Native.ag4_error_free(err);
                Native.SaveReport aiffReport = new Native.SaveReport();
                aiffReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                aiffReport.Strategy = -1;
                Line("aiff.save.status", Native.ag4_save_changes(aiff, IntPtr.Zero, ref aiffReport, out err));
                Native.ag4_error_free(err);
                Line("aiff.save.strategy", aiffReport.Strategy);
                IntPtr aiffAgain;
                Line("aiff.save.reopen", Native.ag4_open(Utf8z(aiffPath), IntPtr.Zero, out aiffAgain, out err));
                Native.ag4_error_free(err);
                StringOrStatus("aiff.save.title", Native.ag4_get_field(aiffAgain, 1, aiffBuf, aiffBuf.Length, out aiffNeeded, out err), aiffBuf);
                Native.ag4_error_free(err);
                StringOrStatus("aiff.save.artist", Native.ag4_get_field(aiffAgain, 2, aiffBuf, aiffBuf.Length, out aiffNeeded, out err), aiffBuf);
                Native.ag4_error_free(err);
                {   // writing per tag on the reopened file: the run of NAME and AUTH, no second run, a key that is no text chunk, a field without a chunk, a non-ASCII value, a field, the save
                    long[] aiffTags = new long[4];
                    int aiffCount;
                    long aiffTid, aiffIid;
                    Line("aiff.tagedit.list", Native.ag4_list_tags(aiffAgain, aiffTags, 4, out aiffCount, out err));
                    Native.ag4_error_free(err);
                    long textId = aiffTags[0];
                    Line("aiff.tagedit.add_text", Native.ag4_add_tag(aiffAgain, 19, out aiffTid, out err));
                    Native.ag4_error_free(err);
                    Line("aiff.tagedit.key", Native.ag4_set_item_text(aiffAgain, textId, Utf8z("ABCD"), null, null, Utf8z("x"), out aiffIid, out err));
                    Native.ag4_error_free(err);
                    Line("aiff.tagedit.album", Native.ag4_set_tag_field(aiffAgain, textId, 3, Utf8z("x"), out err));
                    Native.ag4_error_free(err);
                    Line("aiff.tagedit.ascii", Native.ag4_set_tag_field(aiffAgain, textId, 2, Utf8z("Caf\u00e9"), out err));
                    Native.ag4_error_free(err);
                    Line("aiff.tagedit.set", Native.ag4_set_tag_field(aiffAgain, textId, 2, Utf8z("Per tag"), out err));
                    Native.ag4_error_free(err);
                    Line("aiff.tagedit.save", Native.ag4_save_changes(aiffAgain, IntPtr.Zero, ref aiffReport, out err));
                    Native.ag4_error_free(err);
                }
                Native.ag4_close(aiffAgain);
                Native.ag4_close(aiff);
            }
            {   // a native FLAC file: two frames of 16 samples, a Vorbis comment with TITLE and ARTIST
                byte[] flacBytes = new byte[113];
                Array.Copy(FlacHead, flacBytes, 89);
                FlacFrame(flacBytes, 89, 0);
                FlacFrame(flacBytes, 101, 1);
                string flacPath = Path.Combine(dir, "silence.flac");
                File.WriteAllBytes(flacPath, flacBytes);
                IntPtr flac;
                Native.ag4_open(Utf8z(flacPath), IntPtr.Zero, out flac, out err);
                Native.Identity flacId = new Native.Identity();
                flacId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(flac, ref flacId, out err);
                Line("flac.container", flacId.Container);
                Line("flac.codec", flacId.Codec);
                Native.AudioProperties flacProps = new Native.AudioProperties();
                flacProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(flac, ref flacProps, out err);
                Line("flac.samples", flacProps.Samples);
                byte[] flacBuf = new byte[64];
                int flacNeeded;
                StringOrStatus("flac.title", Native.ag4_get_field(flac, 1, flacBuf, flacBuf.Length, out flacNeeded, out err), flacBuf);
                Native.ag4_error_free(err);
                StringOrStatus("flac.artist", Native.ag4_get_field(flac, 2, flacBuf, flacBuf.Length, out flacNeeded, out err), flacBuf);
                Native.ag4_error_free(err);
                // the write path of M4 on the same file: "Title" to "Saved title" grows the tag, which has no padding, so the file is rebuilt
                Line("flac.save.set_title", Native.ag4_set_field(flac, 1, Utf8z("Saved title"), out err));
                Native.ag4_error_free(err);
                Native.SaveReport flacReport = new Native.SaveReport();
                flacReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                flacReport.Strategy = -1;
                Line("flac.save.status", Native.ag4_save_changes(flac, IntPtr.Zero, ref flacReport, out err));
                Native.ag4_error_free(err);
                Line("flac.save.strategy", flacReport.Strategy);
                IntPtr flacAgain;
                Line("flac.save.reopen", Native.ag4_open(Utf8z(flacPath), IntPtr.Zero, out flacAgain, out err));
                Native.ag4_error_free(err);
                StringOrStatus("flac.save.title", Native.ag4_get_field(flacAgain, 1, flacBuf, flacBuf.Length, out flacNeeded, out err), flacBuf);
                Native.ag4_error_free(err);
                {   // writing per tag on the reopened file: the comment, no other tag type, a key that is no Vorbis field name, a field, the save
                    long[] flacTags = new long[4];
                    int flacCount;
                    long flacTid, flacIid;
                    Line("flac.tagedit.list", Native.ag4_list_tags(flacAgain, flacTags, 4, out flacCount, out err));
                    Native.ag4_error_free(err);
                    long commentId = flacTags[0];
                    Line("flac.tagedit.add_v1", Native.ag4_add_tag(flacAgain, 1, out flacTid, out err));
                    Native.ag4_error_free(err);
                    Line("flac.tagedit.key", Native.ag4_set_item_text(flacAgain, commentId, Utf8z("A=B"), null, null, Utf8z("x"), out flacIid, out err));
                    Native.ag4_error_free(err);
                    Line("flac.tagedit.set", Native.ag4_set_tag_field(flacAgain, commentId, 2, Utf8z("Per tag"), out err));
                    Native.ag4_error_free(err);
                    Line("flac.tagedit.save", Native.ag4_save_changes(flacAgain, IntPtr.Zero, ref flacReport, out err));
                    Native.ag4_error_free(err);
                }
                Native.ag4_close(flacAgain);
                {   // pictures: a run of PICTURE blocks is created, one picture is added and read back
                    IntPtr fpic;
                    long run, pid, ignoredId;
                    long[] pids = new long[4];
                    int pcount, pneeded;
                    byte[] pbuf = new byte[64];
                    Native.PictureInfo fpi = new Native.PictureInfo();
                    fpi.StructSize = Marshal.SizeOf(typeof(Native.PictureInfo));
                    Line("flac.pic.open", Native.ag4_open(Utf8z(flacPath), IntPtr.Zero, out fpic, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.add_tag", Native.ag4_add_tag(fpic, 20, out run, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.add_tag_again", Native.ag4_add_tag(fpic, 20, out ignoredId, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.add", Native.ag4_add_picture(fpic, run, 3, Utf8z("front"), Png2x3, 33, out pid, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.save", Native.ag4_save_changes(fpic, IntPtr.Zero, ref flacReport, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.close", Native.ag4_close(fpic));
                    Line("flac.pic.reopen", Native.ag4_open(Utf8z(flacPath), IntPtr.Zero, out fpic, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.list", Native.ag4_list_pictures(fpic, pids, 4, out pcount, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.count", pcount);
                    Line("flac.pic.info", Native.ag4_get_picture_info(fpic, pids[0], ref fpi, out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.type", fpi.Type);
                    Line("flac.pic.width", fpi.Width);
                    Line("flac.pic.height", fpi.Height);
                    StringOrStatus("flac.pic.description", Native.ag4_get_picture_string(fpic, pids[0], 2, pbuf, pbuf.Length, out pneeded, out err), pbuf);
                    Native.ag4_error_free(err);
                    Line("flac.pic.remove", Native.ag4_remove_picture(fpic, pids[0], out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.remove_again", Native.ag4_remove_picture(fpic, pids[0], out err));
                    Native.ag4_error_free(err);
                    Line("flac.pic.close2", Native.ag4_close(fpic));
                }
                Native.ag4_close(flac);
            }
            {   // an MP4 file: one PCM track of 1,000 samples, the iTunes items (c)nam and (c)ART
                byte[] m4aBytes = new byte[2653];
                Array.Copy(M4aHead, m4aBytes, 653);
                string m4aPath = Path.Combine(dir, "silence.m4a");
                File.WriteAllBytes(m4aPath, m4aBytes);
                IntPtr m4a;
                Native.ag4_open(Utf8z(m4aPath), IntPtr.Zero, out m4a, out err);
                Native.Identity m4aId = new Native.Identity();
                m4aId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(m4a, ref m4aId, out err);
                Line("mp4.container", m4aId.Container);
                Line("mp4.codec", m4aId.Codec);
                Native.AudioProperties m4aProps = new Native.AudioProperties();
                m4aProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(m4a, ref m4aProps, out err);
                Line("mp4.samples", m4aProps.Samples);
                byte[] m4aBuf = new byte[64];
                int m4aNeeded;
                StringOrStatus("mp4.title", Native.ag4_get_field(m4a, 1, m4aBuf, m4aBuf.Length, out m4aNeeded, out err), m4aBuf);
                Native.ag4_error_free(err);
                StringOrStatus("mp4.artist", Native.ag4_get_field(m4a, 2, m4aBuf, m4aBuf.Length, out m4aNeeded, out err), m4aBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(m4a);
            }
            {   // an ASF file: one WMA stream of 3,200 samples, the Title and Author of the Content Description Object
                string wmaPath = Path.Combine(dir, "silence.wma");
                File.WriteAllBytes(wmaPath, WmaFile);
                IntPtr wma;
                Native.ag4_open(Utf8z(wmaPath), IntPtr.Zero, out wma, out err);
                Native.Identity wmaId = new Native.Identity();
                wmaId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(wma, ref wmaId, out err);
                Line("asf.container", wmaId.Container);
                Line("asf.codec", wmaId.Codec);
                Native.AudioProperties wmaProps = new Native.AudioProperties();
                wmaProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(wma, ref wmaProps, out err);
                Line("asf.samples", wmaProps.Samples);
                byte[] wmaBuf = new byte[64];
                int wmaNeeded;
                StringOrStatus("asf.title", Native.ag4_get_field(wma, 1, wmaBuf, wmaBuf.Length, out wmaNeeded, out err), wmaBuf);
                Native.ag4_error_free(err);
                StringOrStatus("asf.artist", Native.ag4_get_field(wma, 2, wmaBuf, wmaBuf.Length, out wmaNeeded, out err), wmaBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(wma);
            }
            {   // a Monkey's Audio file: one frame, 4,000 samples, the Title and Artist of the APEv2 tag
                string apePath = Path.Combine(dir, "silence.ape");
                File.WriteAllBytes(apePath, ApeFile);
                IntPtr ape;
                Native.ag4_open(Utf8z(apePath), IntPtr.Zero, out ape, out err);
                Native.Identity apeId = new Native.Identity();
                apeId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(ape, ref apeId, out err);
                Line("ape.container", apeId.Container);
                Line("ape.codec", apeId.Codec);
                Native.AudioProperties apeProps = new Native.AudioProperties();
                apeProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(ape, ref apeProps, out err);
                Line("ape.sample_rate", apeProps.SampleRate);
                Line("ape.channels", apeProps.Channels);
                Line("ape.bits_per_sample", apeProps.BitsPerSample);
                Line("ape.samples", apeProps.Samples);
                Line("ape.duration_ms", apeProps.DurationMs);
                byte[] apeBuf = new byte[64];
                int apeNeeded;
                StringOrStatus("ape.title", Native.ag4_get_field(ape, 1, apeBuf, apeBuf.Length, out apeNeeded, out err), apeBuf);
                Native.ag4_error_free(err);
                StringOrStatus("ape.artist", Native.ag4_get_field(ape, 2, apeBuf, apeBuf.Length, out apeNeeded, out err), apeBuf);
                Native.ag4_error_free(err);
                // the Title goes into the APE tag (step 7a)
                Native.SaveReport apeReport = new Native.SaveReport();
                apeReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                Line("ape.save.set_field", Native.ag4_set_field(ape, 1, Utf8z("New title"), out err));
                Native.ag4_error_free(err);
                Line("ape.save.status", Native.ag4_save_changes(ape, IntPtr.Zero, ref apeReport, out err));
                Native.ag4_error_free(err);
                Line("ape.save.strategy", apeReport.Strategy);
                StringOrStatus("ape.save.title", Native.ag4_get_field(ape, 1, apeBuf, apeBuf.Length, out apeNeeded, out err), apeBuf);
                Native.ag4_error_free(err);
                StringOrStatus("ape.save.artist", Native.ag4_get_field(ape, 2, apeBuf, apeBuf.Length, out apeNeeded, out err), apeBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(ape);
            }
            {   // a WavPack file (lossless, tagged) and a WavPack DSD file (the multiplier of sub-block 0x0e)
                string wvPath = Path.Combine(dir, "silence.wv");
                File.WriteAllBytes(wvPath, WvFile);
                IntPtr wv;
                Native.ag4_open(Utf8z(wvPath), IntPtr.Zero, out wv, out err);
                Native.Identity wvId = new Native.Identity();
                wvId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(wv, ref wvId, out err);
                Line("wv.container", wvId.Container);
                Line("wv.codec", wvId.Codec);
                Line("wv.version", wvId.Version);
                Line("wv.profile", wvId.Profile);
                Native.AudioProperties wvProps = new Native.AudioProperties();
                wvProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(wv, ref wvProps, out err);
                Line("wv.sample_rate", wvProps.SampleRate);
                Line("wv.channels", wvProps.Channels);
                Line("wv.bits_per_sample", wvProps.BitsPerSample);
                Line("wv.samples", wvProps.Samples);
                Line("wv.duration_ms", wvProps.DurationMs);
                Line("wv.audio_start", wvProps.AudioStart);
                Line("wv.audio_end", wvProps.AudioEnd);
                Line("wv.rate_multiplier", wvProps.RateMultiplier);
                byte[] wvBuf = new byte[64];
                int wvNeeded;
                StringOrStatus("wv.title", Native.ag4_get_field(wv, 1, wvBuf, wvBuf.Length, out wvNeeded, out err), wvBuf);
                Native.ag4_error_free(err);
                StringOrStatus("wv.artist", Native.ag4_get_field(wv, 2, wvBuf, wvBuf.Length, out wvNeeded, out err), wvBuf);
                Native.ag4_error_free(err);
                // the Title goes into the APE tag (step 7a)
                Native.SaveReport wvReport = new Native.SaveReport();
                wvReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                Line("wv.save.set_field", Native.ag4_set_field(wv, 1, Utf8z("New title"), out err));
                Native.ag4_error_free(err);
                Line("wv.save.status", Native.ag4_save_changes(wv, IntPtr.Zero, ref wvReport, out err));
                Native.ag4_error_free(err);
                Line("wv.save.strategy", wvReport.Strategy);
                StringOrStatus("wv.save.title", Native.ag4_get_field(wv, 1, wvBuf, wvBuf.Length, out wvNeeded, out err), wvBuf);
                Native.ag4_error_free(err);
                StringOrStatus("wv.save.artist", Native.ag4_get_field(wv, 2, wvBuf, wvBuf.Length, out wvNeeded, out err), wvBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(wv);
                File.Delete(wvPath);
                string dsdPath = Path.Combine(dir, "dsd.wv");
                File.WriteAllBytes(dsdPath, WvDsdFile);
                IntPtr dsd;
                Native.ag4_open(Utf8z(dsdPath), IntPtr.Zero, out dsd, out err);
                Native.Identity dsdId = new Native.Identity();
                dsdId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(dsd, ref dsdId, out err);
                Line("wvdsd.container", dsdId.Container);
                Line("wvdsd.codec", dsdId.Codec);
                Line("wvdsd.profile", dsdId.Profile);
                Native.AudioProperties dsdProps = new Native.AudioProperties();
                dsdProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(dsd, ref dsdProps, out err);
                Line("wvdsd.sample_rate", dsdProps.SampleRate);
                Line("wvdsd.channels", dsdProps.Channels);
                Line("wvdsd.bits_per_sample", dsdProps.BitsPerSample);
                Line("wvdsd.samples", dsdProps.Samples);
                Line("wvdsd.rate_multiplier", dsdProps.RateMultiplier);
                Native.ag4_close(dsd);
                File.Delete(dsdPath);
            }
            {   // an Ogg Opus file (M2.6g)
                string oggPath = Path.Combine(dir, "silence.opus");
                File.WriteAllBytes(oggPath, OggFile);
                IntPtr og;
                Native.ag4_open(Utf8z(oggPath), IntPtr.Zero, out og, out err);
                Native.Identity ogId = new Native.Identity();
                ogId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(og, ref ogId, out err);
                Line("ogg.container", ogId.Container);
                Line("ogg.codec", ogId.Codec);
                Line("ogg.version", ogId.Version);
                Native.AudioProperties ogProps = new Native.AudioProperties();
                ogProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(og, ref ogProps, out err);
                Line("ogg.sample_rate", ogProps.SampleRate);
                Line("ogg.channels", ogProps.Channels);
                Line("ogg.samples", ogProps.Samples);
                Line("ogg.duration_ms", ogProps.DurationMs);
                Line("ogg.encoder_delay", ogProps.EncoderDelay);
                byte[] ogBuf = new byte[64];
                int ogNeeded;
                StringOrStatus("ogg.title", Native.ag4_get_field(og, 1, ogBuf, ogBuf.Length, out ogNeeded, out err), ogBuf);
                Native.ag4_error_free(err);
                StringOrStatus("ogg.artist", Native.ag4_get_field(og, 2, ogBuf, ogBuf.Length, out ogNeeded, out err), ogBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(og);
                File.Delete(oggPath);
            }
            {   // a raw AAC (ADTS) file (M2.6h)
                string aacPath = Path.Combine(dir, "silence.aac");
                File.WriteAllBytes(aacPath, AacFile());
                IntPtr ac;
                Native.ag4_open(Utf8z(aacPath), IntPtr.Zero, out ac, out err);
                Native.Identity acId = new Native.Identity();
                acId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(ac, ref acId, out err);
                Line("aac.container", acId.Container);
                Line("aac.codec", acId.Codec);
                Line("aac.version", acId.Version);
                Line("aac.profile", acId.Profile);
                Native.AudioProperties acProps = new Native.AudioProperties();
                acProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(ac, ref acProps, out err);
                Line("aac.sample_rate", acProps.SampleRate);
                Line("aac.channels", acProps.Channels);
                Line("aac.bits_per_sample", acProps.BitsPerSample);
                Line("aac.vbr", acProps.Vbr);
                Line("aac.samples", acProps.Samples);
                Line("aac.samples_exact", acProps.SamplesExact);
                Line("aac.duration_ms", acProps.DurationMs);
                Line("aac.audio_start", acProps.AudioStart);
                Line("aac.audio_end", acProps.AudioEnd);
                byte[] acBuf = new byte[64];
                int acNeeded;
                StringOrStatus("aac.title", Native.ag4_get_field(ac, 1, acBuf, acBuf.Length, out acNeeded, out err), acBuf);
                Native.ag4_error_free(err);
                StringOrStatus("aac.artist", Native.ag4_get_field(ac, 2, acBuf, acBuf.Length, out acNeeded, out err), acBuf);
                Native.ag4_error_free(err);
                Native.ag4_close(ac);
                File.Delete(aacPath);
            }
            {   // writing per tag in a raw AAC file (step 7b): a copy of the file above; the general field calls are refused there
                string awPath = Path.Combine(dir, "aac_write.aac");
                File.WriteAllBytes(awPath, AacFile());
                IntPtr aw;
                Line("aac_write.open", Native.ag4_open(Utf8z(awPath), IntPtr.Zero, out aw, out err));
                Line("aac_write.set_field", Native.ag4_set_field(aw, 1, Utf8z("New title"), out err));
                Native.ag4_error_free(err);
                long[] awTags = new long[4];
                int awCount;
                Line("aac_write.list", Native.ag4_list_tags(aw, awTags, 4, out awCount, out err));
                Line("aac_write.tags", awCount);
                Line("aac_write.remove_id3v2", Native.ag4_remove_tag(aw, awTags[0], out err));
                long id3Id;
                long apeId;
                Line("aac_write.add_id3v2", Native.ag4_add_tag(aw, 3, out id3Id, out err));
                Line("aac_write.set_title", Native.ag4_set_tag_field(aw, id3Id, 1, Utf8z("F\u00fcr AAC"), out err));
                Line("aac_write.add_ape2", Native.ag4_add_tag(aw, 6, out apeId, out err));
                Line("aac_write.ape_title", Native.ag4_set_tag_field(aw, apeId, 1, Utf8z("APE title"), out err));
                Native.SaveReport awReport = new Native.SaveReport();
                awReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                Line("aac_write.save", Native.ag4_save_changes(aw, IntPtr.Zero, ref awReport, out err));
                Line("aac_write.save.strategy", awReport.Strategy);
                Line("aac_write.close", Native.ag4_close(aw));
                Line("aac_write.reopen", Native.ag4_open(Utf8z(awPath), IntPtr.Zero, out aw, out err));
                awTags = new long[4];
                Line("aac_write.reopen.list", Native.ag4_list_tags(aw, awTags, 4, out awCount, out err));
                Line("aac_write.reopen.tags", awCount);
                byte[] awBuf = new byte[64];
                int awNeeded;
                for (int k = 0; k < 3; k++) {
                    Native.TagInfo awInfo = new Native.TagInfo();
                    awInfo.StructSize = Marshal.SizeOf(typeof(Native.TagInfo));
                    Native.ag4_get_tag_info(aw, awTags[k], ref awInfo, out err);
                    Line("aac_write.reopen.tag" + k + ".type", awInfo.Type);
                    StringOrStatus("aac_write.reopen.tag" + k + ".title", Native.ag4_get_tag_field(aw, awTags[k], 1, awBuf, awBuf.Length, out awNeeded, out err), awBuf);
                    Native.ag4_error_free(err);
                }
                Line("aac_write.reopen.close", Native.ag4_close(aw));
                File.Delete(awPath);
            }
            {   // a TTA file of one frame (step 11): "one_sample" of tools/check/tta_reference.py; a general field makes an APE tag there
                string ttaPath = Path.Combine(dir, "song.tta");
                File.WriteAllBytes(ttaPath, new byte[] {
                    0x54, 0x54, 0x41, 0x31, 0x01, 0x00, 0x02, 0x00, 0x10, 0x00, 0x40, 0x1f, 0x00, 0x00,
                    0x01, 0x00, 0x00, 0x00, 0x89, 0x45, 0xe5, 0x62, 0x28, 0x00, 0x00, 0x00, 0xcd, 0x58,
                    0xc2, 0x44, 0x0b, 0x30, 0x55, 0x7a, 0x9f, 0xc4, 0xe9, 0x13, 0x38, 0x5d, 0x82, 0xa7,
                    0xcc, 0xf1, 0x1b, 0x40, 0x65, 0x8a, 0xaf, 0xd4, 0xf9, 0x23, 0x48, 0x6d, 0x92, 0xb7,
                    0xdc, 0x06, 0x2b, 0x50, 0x75, 0x9a, 0xbf, 0xe4, 0x0e, 0x33, 0xb1, 0xe5, 0x94, 0x69});
                IntPtr tt;
                Line("tta.open", Native.ag4_open(Utf8z(ttaPath), IntPtr.Zero, out tt, out err));
                Native.Identity ttId = new Native.Identity();
                ttId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(tt, ref ttId, out err);
                Line("tta.container", ttId.Container);
                Line("tta.codec", ttId.Codec);
                Native.AudioProperties ttProps = new Native.AudioProperties();
                ttProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(tt, ref ttProps, out err);
                Line("tta.sample_rate", ttProps.SampleRate);
                Line("tta.samples", ttProps.Samples);
                Line("tta.audio_end", ttProps.AudioEnd);
                Line("tta.set_field", Native.ag4_set_field(tt, 1, Utf8z("TTA title"), out err));
                Native.SaveReport ttReport = new Native.SaveReport();
                ttReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                Line("tta.save", Native.ag4_save_changes(tt, IntPtr.Zero, ref ttReport, out err));
                Line("tta.close", Native.ag4_close(tt));
                Line("tta.reopen", Native.ag4_open(Utf8z(ttaPath), IntPtr.Zero, out tt, out err));
                long[] ttTags = new long[2];
                int ttCount;
                Native.ag4_list_tags(tt, ttTags, 2, out ttCount, out err);
                Line("tta.reopen.tags", ttCount);
                Native.TagInfo ttInfo = new Native.TagInfo();
                ttInfo.StructSize = Marshal.SizeOf(typeof(Native.TagInfo));
                Native.ag4_get_tag_info(tt, ttTags[0], ref ttInfo, out err);
                Line("tta.reopen.type", ttInfo.Type);
                byte[] ttBuf = new byte[64];
                int ttNeeded;
                StringOrStatus("tta.reopen.title", Native.ag4_get_field(tt, 1, ttBuf, ttBuf.Length, out ttNeeded, out err), ttBuf);
                Line("tta.reopen.close", Native.ag4_close(tt));
                File.Delete(ttaPath);
            }
            {   // a Musepack file (step 12): "sv8_small" of tools/check/musepack_reference.py, with a gain value and a chapter; a general field makes an APE tag there
                string mpcPath = Path.Combine(dir, "song.mpc");
                File.WriteAllBytes(mpcPath, new byte[] {
                    0x4d, 0x50, 0x43, 0x4b, 0x53, 0x48, 0x0e, 0xb5, 0x66, 0x8e, 0xf6, 0x08, 0x86, 0x8d,
                    0x20, 0x00, 0x1a, 0x1b, 0x52, 0x47, 0x0c, 0x01, 0x4e, 0x8f, 0x59, 0xf5, 0x3c, 0x00,
                    0x60, 0xc1, 0x45, 0x49, 0x07, 0xa0, 0x01, 0x1e, 0x01, 0x53, 0x4f, 0x09, 0x80, 0x80,
                    0x80, 0x80, 0x80, 0x20, 0x41, 0x50, 0x17, 0x0b, 0x30, 0x55, 0x7a, 0x9f, 0xc4, 0xe9,
                    0x13, 0x38, 0x5d, 0x82, 0xa7, 0xcc, 0xf1, 0x1b, 0x40, 0x65, 0x8a, 0xaf, 0xd4, 0x53,
                    0x54, 0x0e, 0x01, 0x00, 0xdf, 0x09, 0x2e, 0x53, 0x78, 0x9d, 0xc2, 0xe7, 0x11, 0x43,
                    0x54, 0x33, 0x87, 0x68, 0x00, 0x00, 0x00, 0x00, 0xd0, 0x07, 0x00, 0x00, 0x12, 0x00,
                    0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x00, 0x00,
                    0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69,
                    0x74, 0x6c, 0x65, 0x00, 0x50, 0x61, 0x72, 0x74, 0x53, 0x45, 0x03});
                IntPtr mc;
                Line("mpc.open", Native.ag4_open(Utf8z(mpcPath), IntPtr.Zero, out mc, out err));
                Native.Identity mcId = new Native.Identity();
                mcId.StructSize = Marshal.SizeOf(typeof(Native.Identity));
                Native.ag4_get_identity(mc, ref mcId, out err);
                Line("mpc.container", mcId.Container);
                Line("mpc.codec", mcId.Codec);
                Native.AudioProperties mcProps = new Native.AudioProperties();
                mcProps.StructSize = Marshal.SizeOf(typeof(Native.AudioProperties));
                Native.ag4_get_audio_properties(mc, ref mcProps, out err);
                Line("mpc.sample_rate", mcProps.SampleRate);
                Line("mpc.samples", mcProps.Samples);
                Line("mpc.audio_end", mcProps.AudioEnd);
                Line("mpc.set_field", Native.ag4_set_field(mc, 1, Utf8z("Musepack title"), out err));
                Native.SaveReport mcReport = new Native.SaveReport();
                mcReport.StructSize = Marshal.SizeOf(typeof(Native.SaveReport));
                Line("mpc.save", Native.ag4_save_changes(mc, IntPtr.Zero, ref mcReport, out err));
                Line("mpc.close", Native.ag4_close(mc));
                Line("mpc.reopen", Native.ag4_open(Utf8z(mpcPath), IntPtr.Zero, out mc, out err));
                long[] mcTags = new long[4];
                int mcCount;
                Native.ag4_list_tags(mc, mcTags, 4, out mcCount, out err);
                Line("mpc.reopen.tags", mcCount);
                for (int i = 0; i < mcCount; ++i) {
                    Native.TagInfo mcInfo = new Native.TagInfo();
                    mcInfo.StructSize = Marshal.SizeOf(typeof(Native.TagInfo));
                    Native.ag4_get_tag_info(mc, mcTags[i], ref mcInfo, out err);
                    Line("mpc.reopen.type." + i, mcInfo.Type);
                }
                byte[] mcBuf = new byte[64];
                int mcNeeded;
                StringOrStatus("mpc.reopen.title", Native.ag4_get_field(mc, 1, mcBuf, mcBuf.Length, out mcNeeded, out err), mcBuf);
                StringOrStatus("mpc.reopen.gain", Native.ag4_get_field(mc, 21, mcBuf, mcBuf.Length, out mcNeeded, out err), mcBuf);
                Line("mpc.reopen.close", Native.ag4_close(mc));
                File.Delete(mpcPath);
            }
            WalkSave(Path.Combine(dir, "saved.mp3"), tagged);
            Marshal.FreeHGlobal(ioMemory);
            Marshal.FreeHGlobal(hint);
            Directory.Delete(dir, true);
        }

        {
            long sink = 0;
            IntPtr loopConfig;
            Native.ag4_config_create(out loopConfig, out err);
            for (int k = 0; k < 20000; k++) Native.ag4_config_get_int(loopConfig, OptId3v2Version, out sink, out err);
            Line("stack.balanced", (Native.ag4_abi_version() == 1 && sink == 3) ? 1 : 0);
            Native.ag4_config_free(loopConfig);
        }
        Line("done", 1);
        Stdout.Flush();
        return 0;
    }
}
