/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* The reference caller of the C ABI (plan M1.8): prints the lines of tests/abi/expected.txt. */
#include <ag4/ag4.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define FLAGS_OF_PLATFORM 0
#else
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#define FLAGS_OF_PLATFORM AG4_CAP_OFD_LOCKS /* open file description locks exist on Linux only; macOS uses flock */
#else
#define FLAGS_OF_PLATFORM 0
#endif
#endif

static void number(const char *name, long long value) {
    printf("%s=%lld\n", name, value);
}

static void text(const char *name, const char *value) {
    printf("%s=%s\n", name, value);
}

/* ---- files with UTF-8 names ---------------------------------------------------------------------------------------- */
#ifdef _WIN32
static wchar_t *wide(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    return w;
}
static int make_directory(const char *p) {
    wchar_t *w = wide(p);
    int ok = CreateDirectoryW(w, NULL) != 0;
    free(w);
    return ok;
}
static int remove_directory(const char *p) {
    wchar_t *w = wide(p);
    int ok = RemoveDirectoryW(w) != 0;
    free(w);
    return ok;
}
static int remove_file(const char *p) {
    wchar_t *w = wide(p);
    int ok = DeleteFileW(w) != 0;
    free(w);
    return ok;
}
static int exists(const char *p) {
    wchar_t *w = wide(p);
    int ok = GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
    free(w);
    return ok;
}
static int make_file_with(const char *p, const char *bytes, size_t size) {
    wchar_t *w = wide(p);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    int ok;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(h, bytes, (DWORD)size, &written, NULL) && written == size;
    CloseHandle(h);
    return ok;
}
static int make_file(const char *p, size_t size) {
    char *bytes = (char *)calloc(size, 1);
    int ok = make_file_with(p, bytes, size);
    free(bytes);
    return ok;
}
static const char *temp_directory(char *buf, size_t size) {
    wchar_t w[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, w);
    int bytes = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, (int)size - 1, NULL, NULL);
    buf[bytes] = 0;
    return buf;
}
static int process_id(void) {
    return (int)GetCurrentProcessId();
}
#define SEP "\\"
#else
static int make_directory(const char *p) {
    return mkdir(p, 0700) == 0;
}
static int remove_directory(const char *p) {
    return rmdir(p) == 0;
}
static int remove_file(const char *p) {
    return unlink(p) == 0;
}
static int exists(const char *p) {
    return access(p, F_OK) == 0;
}
static int make_file_with(const char *p, const char *bytes, size_t size) {
    FILE *f = fopen(p, "wbx");
    int ok;
    if (!f) return 0;
    ok = fwrite(bytes, 1, size, f) == size;
    fclose(f);
    return ok;
}
static int make_file(const char *p, size_t size) {
    char *bytes = (char *)calloc(size, 1);
    int ok = make_file_with(p, bytes, size);
    free(bytes);
    return ok;
}
static const char *temp_directory(char *buf, size_t size) {
    const char *t = getenv("TMPDIR");
    snprintf(buf, size, "%s/", t && *t ? t : "/tmp");
    return buf;
}
static int process_id(void) {
    return (int)getpid();
}
#define SEP "/"
#endif

/* ---- helpers for error objects ------------------------------------------------------------------------------------- */
static int message_not_empty(const ag4_error *e) {
    int32_t needed = 0;
    char *buf;
    int ok;
    if (ag4_error_message(e, NULL, 0, &needed) != AG4_OK || needed <= 1) return 0;
    buf = (char *)malloc((size_t)needed);
    ok = ag4_error_message(e, buf, needed, &needed) == AG4_OK && buf[0] != 0;
    free(buf);
    return ok;
}

#if defined(_M_IX86)
/* x86 only: a call through a pointer that is declared __stdcall BY HAND, not by the header, and the stack pointer before and after.  If the
   library were built with another calling convention than the one the header promises (__stdcall), the stack pointer would differ.
   The loop of 20,000 calls below cannot show that in C# or Python: the .NET runtime repairs the stack after a P/Invoke call. */
typedef const char *(__stdcall *status_name_stdcall_fn)(int32_t);
typedef int32_t(__stdcall *remove_tag_stdcall_fn)(void *, int64_t, void *);   /* ag4_remove_tag: the first call of writing per tag, with a 64-bit argument */
static int stdcall_leaves_the_stack_alone(void) {
    status_name_stdcall_fn f = (status_name_stdcall_fn)GetProcAddress(GetModuleHandleA("ag4.dll"), "ag4_status_name");
    remove_tag_stdcall_fn g = (remove_tag_stdcall_fn)GetProcAddress(GetModuleHandleA("ag4.dll"), "ag4_remove_tag");
    unsigned before = 0;
    unsigned after = 0;
    const char *name = NULL;
    int32_t status = 0;
    if (!f || !g) return 0;
    __asm { mov before, esp }
    name = f(0);
    __asm { mov after, esp }
    if (before != after || name == NULL || name[0] != 'O') return 0;
    __asm { mov before, esp }
    status = g(NULL, 1, NULL);   /* a NULL handle: AG4_INVALID_ARGUMENT (-300) */
    __asm { mov after, esp }
    return before == after && status == -300;
}
#else
static int stdcall_leaves_the_stack_alone(void) {
    return 1; /* there is no calling convention to get wrong on x64 and on Linux */
}
#endif

/* ---- custom I/O over a memory buffer (the library calls these across the ABI) ----------------------------------------- */
typedef struct {
    const unsigned char *data;
    int64_t size;
    int reads;
} memory_stream;

static ag4_status AG4_CALL memory_size(void *user, int64_t *out) {
    *out = ((memory_stream *)user)->size;
    return AG4_OK;
}

static int32_t AG4_CALL memory_read(void *user, int64_t offset, uint8_t *buf, int32_t length) {
    memory_stream *s = (memory_stream *)user;
    int64_t n;
    s->reads++;
    if (offset < 0 || offset >= s->size) return 0;
    n = s->size - offset < length ? s->size - offset : length;
    memcpy(buf, s->data + offset, (size_t)n);
    return (int32_t)n;
}

/* An ID3v2.3 tag of 82 bytes, built from the ID3v2.3.0 structure: TIT2 "Title" (ISO-8859-1) and an APIC (image/png, front cover, no
   description) whose image is the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked). */
static const unsigned char tagged_header[82] = {
    'I', 'D', '3', 3, 0, 0, 0, 0, 0, 72,
    'T', 'I', 'T', '2', 0, 0, 0, 6, 0, 0, 0, 'T', 'i', 't', 'l', 'e',
    'A', 'P', 'I', 'C', 0, 0, 0, 46, 0, 0, 0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0,
    0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 2, 0, 0, 0, 3, 8, 2, 0, 0, 0, 0, 0, 0, 0};

/* The image of the picture calls: the 33 bytes of a PNG signature and an IHDR chunk of 2 x 3 pixels, 8 bits, RGB (the CRC is not checked). */
static const unsigned char png_2x3[33] = {
    0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 2, 0, 0, 0, 3, 8, 2, 0, 0, 0, 0, 0, 0, 0};

/* A RIFF/WAVE file of 4,086 bytes, built from the RIFF 1.0 structure (little endian, a pad byte behind a chunk of odd size): the RIFF chunk (size
   4,078) with "fmt " (PCM, 2 channels, 8,000 Hz, 32,000 bytes per second, block align 4, 16 bits), "data" (4,000 bytes, which follow the head) and
   LIST/INFO (34 bytes) with INAM "Title" and IART "Artist" (NUL-terminated; the 7 bytes of IART are followed by a pad byte). */
static const unsigned char wav_head[44] = {
    'R', 'I', 'F', 'F', 0xEE, 0x0F, 0, 0, 'W', 'A', 'V', 'E',
    'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0, 0x40, 0x1F, 0, 0, 0x00, 0x7D, 0, 0, 4, 0, 16, 0,
    'd', 'a', 't', 'a', 0xA0, 0x0F, 0, 0};
static const unsigned char wav_tail[42] = {
    'L', 'I', 'S', 'T', 34, 0, 0, 0, 'I', 'N', 'F', 'O',
    'I', 'N', 'A', 'M', 6, 0, 0, 0, 'T', 'i', 't', 'l', 'e', 0,
    'I', 'A', 'R', 'T', 7, 0, 0, 0, 'A', 'r', 't', 'i', 's', 't', 0, 0};

/* An AIFF file of 4,082 bytes, built from AIFF 1.3 (big endian, a pad byte behind a chunk of odd size): the FORM chunk (size 4,074) with COMM
   (2 channels, 1,000 frames, 16 bits, 8,000 Hz as the 80-bit extended 400B FA00 0000 0000 0000), NAME "Title" (a pad byte), AUTH "Artist" and SSND
   (offset 0, block size 0, 4,000 bytes of silence, which follow the head). */
static const unsigned char aiff_head[82] = {
    'F', 'O', 'R', 'M', 0, 0, 0x0F, 0xEA, 'A', 'I', 'F', 'F',
    'C', 'O', 'M', 'M', 0, 0, 0, 18, 0, 2, 0, 0, 0x03, 0xE8, 0, 16, 0x40, 0x0B, 0xFA, 0, 0, 0, 0, 0, 0, 0,
    'N', 'A', 'M', 'E', 0, 0, 0, 5, 'T', 'i', 't', 'l', 'e', 0,
    'A', 'U', 'T', 'H', 0, 0, 0, 6, 'A', 'r', 't', 'i', 's', 't',
    'S', 'S', 'N', 'D', 0, 0, 0x0F, 0xA8, 0, 0, 0, 0, 0, 0, 0, 0};

/* A native FLAC file of 113 bytes, built from RFC 9639: "fLaC", STREAMINFO (not last; block sizes 16 / 16, frame sizes 0, 8,000 Hz, 1 channel, 16 bits,
   32 samples, MD5 0), VORBIS_COMMENT (last; vendor "ag4", TITLE=Title and ARTIST=Artist), then two frames of 16 samples each (fixed block size,
   block size code 0b0110 = the 8-bit value 15 behind the frame number, sample rate code 0b0100 = 8 kHz, mono, 16 bits, one CONSTANT subframe of
   the value 0): the header bytes FF F8 64 08 <frame number> 0F with their CRC-8 (x^8 + x^2 + x + 1), the subframe, the CRC-16 of the frame
   (x^16 + x^15 + x^2 + 1), both computed here. */
static const unsigned char flac_head[89] = {
    'f', 'L', 'a', 'C', 0x00, 0, 0, 34,
    0, 16, 0, 16, 0, 0, 0, 0, 0, 0, 0x01, 0xF4, 0x00, 0xF0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x84, 0, 0, 43,
    3, 0, 0, 0, 'a', 'g', '4', 2, 0, 0, 0,
    11, 0, 0, 0, 'T', 'I', 'T', 'L', 'E', '=', 'T', 'i', 't', 'l', 'e',
    13, 0, 0, 0, 'A', 'R', 'T', 'I', 'S', 'T', '=', 'A', 'r', 't', 'i', 's', 't'};

static unsigned flac_crc8(const unsigned char *p, size_t n) {
    unsigned crc = 0, i;
    size_t k;
    for (k = 0; k < n; ++k) {
        crc ^= p[k];
        for (i = 0; i < 8; ++i) crc = (crc & 0x80u) ? ((crc << 1) ^ 0x07u) & 0xFFu : (crc << 1) & 0xFFu;
    }
    return crc;
}

static unsigned flac_crc16(const unsigned char *p, size_t n) {
    unsigned crc = 0, i;
    size_t k;
    for (k = 0; k < n; ++k) {
        crc ^= (unsigned)p[k] << 8;
        for (i = 0; i < 8; ++i) crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x8005u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
    }
    return crc;
}

/* One frame of 12 bytes at p: the frame number n. */
static void flac_frame(unsigned char *p, unsigned n) {
    unsigned crc;
    p[0] = 0xFF, p[1] = 0xF8, p[2] = 0x64, p[3] = 0x08, p[4] = (unsigned char)n, p[5] = 0x0F;
    p[6] = (unsigned char)flac_crc8(p, 6);
    p[7] = 0, p[8] = 0, p[9] = 0;
    crc = flac_crc16(p, 10);
    p[10] = (unsigned char)(crc >> 8), p[11] = (unsigned char)(crc & 0xFF);
}

/* An ASF (.wma) file of 908 bytes, built from the ASF specification revision 01.20.03 (docs/formats/asf-sources.md) by tests/support/asf_builder.hpp and
   checked with tools/check/asf_reference.py, ffprobe and mutagen: the Header Object (File Properties, one audio Stream Properties Object, WMA 0x0161, 1 channel,
   8,000 Hz, block alignment 100; an empty Header Extension Object; a Content Description Object with Title "Title" and Author "Artist"), then the Data Object
   with four data packets of 128 bytes (each holds one media object of 100 zero bytes; 100 ms per object, no preroll): 400 ms, 3,200 samples. */
static const unsigned char wma_file[908] = {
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
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

/* A Monkey's Audio (.ape) file of 200 bytes, built from docs/formats/monkeys-audio-sources.md by tests/support/ape_builder.hpp (the export
   "abi_caller") and checked with tools/check/ape_audio_reference.py, ffprobe and mutagen: version 3.99, APE_DESCRIPTOR (52 bytes), APE_HEADER (level
   2000, 73,728 blocks per frame, 4,000 blocks in the final frame, one frame, 16 bits, 1 channel, 8,000 Hz), a seek table of one entry, one frame of 16
   bytes, then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist": 4,000 samples, 500 ms. */
static const unsigned char ape_file[200] = {
    0x4D, 0x41, 0x43, 0x20, 0x96, 0x0F, 0x00, 0x00, 0x34, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x81, 0x7D, 0x6D, 0x31, 0xCA, 0xEB, 0xA3, 0xA5, 0xCA, 0x9B, 0xB6, 0xC0,
    0x9B, 0xBD, 0x0B, 0x8A, 0xD0, 0x07, 0x00, 0x00, 0x00, 0x20, 0x01, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x10, 0x00, 0x01, 0x00,
    0x40, 0x1F, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x38, 0x3F, 0xFF, 0xFA, 0xCE, 0xE7, 0xCA, 0x0D, 0x1C, 0xCC, 0x25, 0x83, 0x59, 0x92, 0x4D, 0xEE,
    0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x00, 0x54, 0x69,
    0x74, 0x6C, 0x65, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74,
    0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

/* A WavPack (.wv) file of 154 bytes, built from docs/formats/wavpack-sources.md by tests/support/wavpack_builder.hpp (the export "abi_caller")
   and checked with tools/check/wavpack_reference.py, ffprobe and mutagen: one stereo block (version 0x410, lossless, 16 bits, 44,100 Hz, 4,000
   samples, a bitstream of 16 bytes; the block is 50 bytes), then an APEv2 tag with header and footer and the items Title "Title" and Artist "Artist". */
static const unsigned char wv_file[154] = {
    0x77, 0x76, 0x70, 0x6B, 0x2A, 0x00, 0x00, 0x00, 0x10, 0x04, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00,
    0x01, 0x18, 0xBC, 0x04, 0xDE, 0xC0, 0xDE, 0xC0, 0x0A, 0x08, 0xEA, 0xC1, 0x82, 0x0E, 0xB0, 0x87, 0x34, 0xEA, 0x1A, 0xF8, 0x69, 0x5B, 0xB5, 0x7D,
    0xDF, 0xB3, 0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x00,
    0x54, 0x69, 0x74, 0x6C, 0x65, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x00, 0x41, 0x72, 0x74, 0x69,
    0x73, 0x74, 0x41, 0x50, 0x45, 0x54, 0x41, 0x47, 0x45, 0x58, 0xD0, 0x07, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

/* A WavPack DSD file of 68 bytes (the export "abi_caller_dsd"): one stereo block of 4,000 samples whose header says 44,100 Hz and carries the
   DSD flag, with the sub-block 0x0e (the shift 3): rate_multiplier 8, so the DSD data runs at 8 x 44,100 Hz.  No tag. */
static const unsigned char wvdsd_file[68] = {
    0x77, 0x76, 0x70, 0x6B, 0x3C, 0x00, 0x00, 0x00, 0x10, 0x04, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x0F, 0x00, 0x00,
    0x00, 0x18, 0x9C, 0x84, 0xDE, 0xC0, 0xDE, 0xC0, 0x0E, 0x08, 0x03, 0xBD, 0x5F, 0x58, 0x50, 0xCF, 0x75, 0xD4, 0x62, 0x7F, 0xA9, 0x40, 0x34, 0xAE,
    0x25, 0x33, 0x0A, 0x08, 0xAB, 0x92, 0x9D, 0x8E, 0x44, 0xEB, 0xEA, 0xDD, 0xAD, 0x78, 0x19, 0xB3, 0x13, 0xDC, 0x3F, 0x87
};

/* An Ogg Opus file of 161 bytes (M2.6g), built with the pages of tools/check/ogg_reference.py (written from docs/formats/ogg-sources.md) and
   checked with it, ffprobe and mutagen: OpusHead (version 1, 1 channel, pre-skip 312, input rate 48,000 Hz, family 0) alone on the bos page,
   OpusTags (vendor "ag4", TITLE=Title, ARTIST=Artist) on the second page, two audio packets of 3 bytes on the eos page with the granule
   312 + 2 x 960. */
static const unsigned char ogg_file[161] = {
    0x4F, 0x67, 0x67, 0x53, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41, 0x00, 0x00, 0x00, 0x00, 0x43, 0x6F,
    0x8F, 0x03, 0x01, 0x13, 0x4F, 0x70, 0x75, 0x73, 0x48, 0x65, 0x61, 0x64, 0x01, 0x01, 0x38, 0x01, 0x80, 0xBB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4F,
    0x67, 0x67, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41, 0x01, 0x00, 0x00, 0x00, 0x53, 0x30, 0x5E,
    0xC9, 0x01, 0x33, 0x4F, 0x70, 0x75, 0x73, 0x54, 0x61, 0x67, 0x73, 0x03, 0x00, 0x00, 0x00, 0x61, 0x67, 0x34, 0x02, 0x00, 0x00, 0x00, 0x0B, 0x00,
    0x00, 0x00, 0x54, 0x49, 0x54, 0x4C, 0x45, 0x3D, 0x54, 0x69, 0x74, 0x6C, 0x65, 0x0D, 0x00, 0x00, 0x00, 0x41, 0x52, 0x54, 0x49, 0x53, 0x54, 0x3D,
    0x41, 0x72, 0x74, 0x69, 0x73, 0x74, 0x4F, 0x67, 0x67, 0x53, 0x00, 0x04, 0xB8, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x34, 0x47, 0x41,
    0x02, 0x00, 0x00, 0x00, 0xB2, 0xD4, 0xC7, 0x28, 0x02, 0x03, 0x03, 0xF8, 0xFF, 0xFE, 0xF8, 0xFF, 0xFE
};

/* A raw AAC (ADTS) file of 202 bytes (M2.6h), built here byte by byte from docs/formats/aac-sources.md and checked with tools/check/aac_reference.py,
   ffprobe (aac LC, 2 channels, 3 packets; the title and the artist of the ID3v1 tag) and mutagen (ADTS, 44,100 Hz, 2 channels, the ID3v2 TIT2):
   an ID3v2.3 tag of 26 bytes (TIT2 "Title"), three ADTS frames of 16 bytes (MPEG-4, LC, 44,100 Hz, channel configuration 2, no CRC, buffer
   fullness 0x7FF, one raw data block of 9 zero bytes: FF F1 50 80 02 1F FC) and an ID3v1 tag (title "V1title", artist "Artist", genre 255). */
static void build_aac_file(unsigned char out[202]) {
    static const unsigned char header[7] = {0xFF, 0xF1, 0x50, 0x80, 0x02, 0x1F, 0xFC};
    static const unsigned char id3[26] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 16, 'T', 'I', 'T', '2', 0, 0, 0, 6, 0, 0, 0, 'T', 'i', 't', 'l', 'e'};
    int i;
    memset(out, 0, 202);
    memcpy(out, id3, sizeof id3);
    for (i = 0; i < 3; ++i) memcpy(out + 26 + 16 * i, header, sizeof header);
    memcpy(out + 74, "TAG", 3);
    memcpy(out + 77, "V1title", 7);
    memcpy(out + 107, "Artist", 6);
    out[201] = 0xFF;
}

/* An MP4 (.m4a) file of 2,653 bytes, built from the QuickTime File Format Specification and the ISO box layouts of docs/formats/mp4-sources.md:
   ftyp (major brand "M4A "), moov with mvhd, one trak (tkhd, mdia with mdhd 8,000 Hz, hdlr soun, minf with smhd, dinf/dref and stbl: one ISO
   AudioSampleEntry "twos" (1 channel, 16 bits, 8,000 Hz), 1,000 samples of 2 bytes in one chunk at offset 653) and udta/meta (handler mdir) with
   the iTunes items (c)nam "Title" and (c)ART "Artist" (data type 1, UTF-8), then mdat with 2,000 zero bytes.  The head up to the mdat payload: */
static const unsigned char m4a_head[653] = {
    /* ftyp: major brand M4A , minor 0, compatible M4A  isom */
    0, 0, 0, 0x18, 'f', 't', 'y', 'p', 'M', '4', 'A', ' ', 0, 0, 0, 0, 'M', '4', 'A', ' ', 'i', 's', 'o', 'm',
    /* moov */
    0, 0, 2, 0x6D, 'm', 'o', 'o', 'v',
    /* mvhd: timescale 8000, duration 1000, rate 1.0, volume 1.0, matrix, next track 2 */
    0, 0, 0, 0x6C, 'm', 'v', 'h', 'd', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1F, 0x40, 0, 0, 3, 0xE8, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
    /* trak */
    0, 0, 1, 0x81, 't', 'r', 'a', 'k',
    /* tkhd: enabled, track 1, duration 1000 */
    0, 0, 0, 0x5C, 't', 'k', 'h', 'd', 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 0xE8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0,
    /* mdia */
    0, 0, 1, 0x1D, 'm', 'd', 'i', 'a',
    /* mdhd: timescale 8000, duration 1000, language und */
    0, 0, 0, 0x20, 'm', 'd', 'h', 'd', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1F, 0x40, 0, 0, 3, 0xE8, 0x55, 0xC4, 0, 0,
    /* hdlr: soun (ISO form, empty name) */
    0, 0, 0, 0x21, 'h', 'd', 'l', 'r', 0, 0, 0, 0, 0, 0, 0, 0, 's', 'o', 'u', 'n', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* minf */
    0, 0, 0, 0xD4, 'm', 'i', 'n', 'f',
    /* smhd */
    0, 0, 0, 0x10, 's', 'm', 'h', 'd', 0, 0, 0, 0, 0, 0, 0, 0,
    /* dinf/dref: one url  entry with the self flag */
    0, 0, 0, 0x24, 'd', 'i', 'n', 'f', 0, 0, 0, 0x1C, 'd', 'r', 'e', 'f', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0x0C, 'u', 'r', 'l', ' ', 0, 0, 0, 1,
    /* stbl */
    0, 0, 0, 0x98, 's', 't', 'b', 'l',
    /* stsd: one twos entry (AudioSampleEntry: 1 channel, 16 bits, 8000 Hz) */
    0, 0, 0, 0x34, 's', 't', 's', 'd', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0x24, 't', 'w', 'o', 's', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0x10, 0, 0, 0, 0, 0x1F, 0x40, 0, 0,
    /* stts: 1000 samples of duration 1 */
    0, 0, 0, 0x18, 's', 't', 't', 's', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 3, 0xE8, 0, 0, 0, 1,
    /* stsc: chunk 1, 1000 samples, description 1 */
    0, 0, 0, 0x1C, 's', 't', 's', 'c', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 3, 0xE8, 0, 0, 0, 1,
    /* stsz: every sample 2 bytes, 1000 samples */
    0, 0, 0, 0x14, 's', 't', 's', 'z', 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 3, 0xE8,
    /* stco: one chunk at 653 */
    0, 0, 0, 0x14, 's', 't', 'c', 'o', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 2, 0x8D,
    /* udta/meta (ISO full box) */
    0, 0, 0, 0x78, 'u', 'd', 't', 'a', 0, 0, 0, 0x70, 'm', 'e', 't', 'a', 0, 0, 0, 0,
    /* hdlr: mdir appl */
    0, 0, 0, 0x21, 'h', 'd', 'l', 'r', 0, 0, 0, 0, 0, 0, 0, 0, 'm', 'd', 'i', 'r', 'a', 'p', 'p', 'l', 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* ilst: (c)nam data(1) Title, (c)ART data(1) Artist */
    0, 0, 0, 0x43, 'i', 'l', 's', 't', 0, 0, 0, 0x1D, 0xA9, 'n', 'a', 'm', 0, 0, 0, 0x15, 'd', 'a', 't', 'a', 0, 0, 0, 1, 0, 0, 0, 0, 'T', 'i', 't',
    'l', 'e', 0, 0, 0, 0x1E, 0xA9, 'A', 'R', 'T', 0, 0, 0, 0x16, 'd', 'a', 't', 'a', 0, 0, 0, 1, 0, 0, 0, 0, 'A', 'r', 't', 'i', 's', 't',
    /* mdat: 2000 bytes of silence follow */
    0, 0, 7, 0xD8, 'm', 'd', 'a', 't'};

static void print_string(const char *name, ag4_status status, const char *value) {
    if (status == AG4_OK) text(name, value);
    else number(name, status);
}

/* The walk through the read path on one handle (the expected values come from the bytes above and the 200 frames behind them). */
static void walk_handle(const char *prefix, ag4_file *f) {
    char name[128];
    char buf[256];
    int32_t needed = 0;
    int32_t count = 0;
    int64_t ids[4];
    int64_t pairs[4];
    ag4_audio_properties p;
    ag4_identity id;
    ag4_tag_info tag;
    ag4_picture_info pic;
    unsigned char image[64];
#define LINE(suffix) (snprintf(name, sizeof name, "%s.%s", prefix, suffix), name)
    memset(&p, 0, sizeof p);
    p.struct_size = (int32_t)sizeof p;
    (void)ag4_get_audio_properties(f, &p, NULL);
    number(LINE("props.sample_rate"), p.sample_rate);
    number(LINE("props.channels"), p.channels);
    number(LINE("props.channel_mode"), p.channel_mode);
    number(LINE("props.bitrate_nominal"), p.bitrate_nominal);
    number(LINE("props.samples"), p.samples);
    number(LINE("props.samples_exact"), p.samples_exact);
    number(LINE("props.duration_ms"), p.duration_ms);
    number(LINE("props.audio_start"), p.audio_start);
    number(LINE("props.audio_end"), p.audio_end);
    memset(&id, 0, sizeof id);
    id.struct_size = (int32_t)sizeof id;
    (void)ag4_get_identity(f, &id, NULL);
    number(LINE("identity.container"), id.container);
    number(LINE("identity.codec"), id.codec);
    buf[0] = 0;
    (void)ag4_get_diagnostics(f, buf, (int32_t)sizeof buf, &needed, NULL);
    number(LINE("diagnostics.mention_padding"), strstr(buf, "padding") != NULL);
    number(LINE("ranges.status"), ag4_get_audio_ranges(f, NULL, pairs, 2, &count, NULL));
    number(LINE("ranges.count"), count);
    number(LINE("ranges.offset"), pairs[0]);
    number(LINE("ranges.length"), pairs[1]);
    print_string(LINE("field.title"), ag4_get_field(f, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    print_string(LINE("field.artist"), ag4_get_field(f, AG4_FIELD_ARTIST, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    (void)ag4_get_field_count(f, AG4_FIELD_TITLE, &count, NULL);
    number(LINE("field.title_count"), count);
    (void)ag4_list_tags(f, ids, 4, &count, NULL);
    number(LINE("tags.count"), count);
    memset(&tag, 0, sizeof tag);
    tag.struct_size = (int32_t)sizeof tag;
    (void)ag4_get_tag_info(f, ids[0], &tag, NULL);
    number(LINE("tag.type"), tag.type);
    number(LINE("tag.position"), tag.position);
    number(LINE("tag.items"), tag.item_count);
    number(LINE("tag.pictures"), tag.picture_count);
    number(LINE("tag.length"), tag.length);
    (void)ag4_list_items(f, ids[0], ids, 4, &count, NULL);
    number(LINE("items.count"), count);
    {
        ag4_item_info item;
        int64_t first = ids[0], second = ids[1];
        memset(&item, 0, sizeof item);
        item.struct_size = (int32_t)sizeof item;
        (void)ag4_get_item_info(f, first, &item, NULL);
        print_string(LINE("item0.key"), ag4_get_item_string(f, first, AG4_ITEM_KEY, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number(LINE("item0.kind"), item.kind);
        print_string(LINE("item0.text"), ag4_get_item_text(f, first, 0, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        (void)ag4_get_item_info(f, second, &item, NULL);
        print_string(LINE("item1.key"), ag4_get_item_string(f, second, AG4_ITEM_KEY, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number(LINE("item1.kind"), item.kind);
    }
    (void)ag4_list_pictures(f, ids, 4, &count, NULL);
    number(LINE("pictures.count"), count);
    memset(&pic, 0, sizeof pic);
    pic.struct_size = (int32_t)sizeof pic;
    (void)ag4_get_picture_info(f, ids[0], &pic, NULL);
    number(LINE("picture.type"), pic.type);
    number(LINE("picture.format"), pic.image_format);
    number(LINE("picture.width"), pic.width);
    number(LINE("picture.height"), pic.height);
    number(LINE("picture.depth"), pic.depth);
    number(LINE("picture.size"), pic.size);
    print_string(LINE("picture.mime"), ag4_get_picture_string(f, ids[0], AG4_PICTURE_TEXT_MIME, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    number(LINE("picture.read"), ag4_read_picture(f, ids[0], NULL, image, (int32_t)sizeof image, &needed, NULL));
    number(LINE("picture.bytes"), needed);
    number(LINE("picture.first_byte"), image[0]);
    {
        uint8_t digest[32];
        char hex[65];
        int32_t scheme = 0;
        int i;
        memset(digest, 0xAA, sizeof digest);
        number(LINE("digest.small"), ag4_audio_digest(f, AG4_DIGEST_MD5, NULL, digest, 15, &scheme, NULL));
        number(LINE("digest.small_untouched"), digest[0] == 0xAA);
        number(LINE("digest.status"), ag4_audio_digest(f, AG4_DIGEST_MD5, NULL, digest, (int32_t)sizeof digest, &scheme, NULL));
        number(LINE("digest.scheme"), scheme);
        for (i = 0; i < 16; ++i) {
            hex[2 * i] = "0123456789abcdef"[digest[i] >> 4];
            hex[2 * i + 1] = "0123456789abcdef"[digest[i] & 15];
        }
        hex[32] = 0;
        text(LINE("digest.md5"), hex);
    }
#undef LINE
}

/* The write path of M3 on a copy of the tagged file (82-byte tag without padding, then the 200 frames): Title and Track are set, so the tag grows
   (a rebuild); the audio is the same bytes afterwards (the MD5 of open.digest.md5), the handle and a reopen read the new values. */
static void md5_hex(ag4_file *f, char *hex) {
    uint8_t digest[32];
    int32_t scheme = 0;
    int i;
    memset(digest, 0, sizeof digest);
    (void)ag4_audio_digest(f, AG4_DIGEST_MD5, NULL, digest, (int32_t)sizeof digest, &scheme, NULL);
    for (i = 0; i < 16; ++i) {
        hex[2 * i] = "0123456789abcdef"[digest[i] >> 4];
        hex[2 * i + 1] = "0123456789abcdef"[digest[i] & 15];
    }
    hex[32] = 0;
}

static void walk_save(const char *saved, const unsigned char *bytes, size_t size) {
    ag4_file *f = NULL;
    ag4_file *again = NULL;
    ag4_save_report report;
    int32_t state = 0;
    int32_t changed = -1;
    char buf[64];
    char hex[33];
    int32_t needed = 0;
    (void)make_file_with(saved, (const char *)bytes, size);
    number("save.open", ag4_open(saved, NULL, &f, NULL));
    number("save.null_value", ag4_set_field(f, AG4_FIELD_TITLE, NULL, NULL));
    number("save.field_none", ag4_set_field(f, AG4_FIELD_NONE, "x", NULL));
    number("save.set_title", ag4_set_field(f, AG4_FIELD_TITLE, "Saved", NULL));
    number("save.set_track", ag4_set_field(f, AG4_FIELD_TRACK, "5", NULL));
    (void)ag4_has_changes(f, &changed);
    number("save.has_changes", changed);
    (void)ag4_get_state(f, &state);
    number("save.state", state);
    print_string("save.title_before", ag4_get_field(f, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    memset(&report, 0, sizeof report);
    report.struct_size = (int32_t)sizeof report;
    report.strategy = -1;
    number("save.status", ag4_save_changes(f, NULL, &report, NULL));
    number("save.strategy", report.strategy);
    number("save.bytes_written_positive", report.bytes_written > 0);
    number("save.warnings", report.warning_count);
    (void)ag4_get_state(f, &state);
    number("save.state_after", state);
    changed = -1;
    (void)ag4_has_changes(f, &changed);
    number("save.has_changes_after", changed);
    print_string("save.title", ag4_get_field(f, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    print_string("save.track", ag4_get_field(f, AG4_FIELD_TRACK, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    md5_hex(f, hex);
    text("save.digest.md5", hex);
    number("save.reopen", ag4_open(saved, NULL, &again, NULL));
    print_string("save.reopen.title", ag4_get_field(again, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    print_string("save.reopen.track", ag4_get_field(again, AG4_FIELD_TRACK, buf, (int32_t)sizeof buf, &needed, NULL), buf);
    (void)ag4_close(again);
    report.strategy = -1;
    number("save.no_change.status", ag4_save_changes(f, NULL, &report, NULL));
    number("save.no_change.strategy", report.strategy);
    number("save.discard", ag4_discard_changes(f, NULL));
    number("save.close", ag4_close(f));

    /* writing per tag: a fresh copy of the same bytes; the refusals of the calls per tag and per item */
    {
        int64_t id = 0;
        int64_t item = 0;
        (void)remove_file(saved);   /* make_file_with only makes new files */
        (void)make_file_with(saved, (const char *)bytes, size);
        f = NULL;
        number("tagedit.open", ag4_open(saved, NULL, &f, NULL));
        number("tagedit.null", ag4_remove_tag(NULL, 1, NULL));
        number("tagedit.unknown", ag4_remove_tag(f, 999999, NULL));
        number("tagedit.add_v2_2", ag4_add_tag(f, AG4_TAG_ID3V2_2, &id, NULL));
        number("tagedit.set_field_unknown_tag", ag4_set_tag_field(f, 999999, AG4_FIELD_TITLE, "x", NULL));
        number("tagedit.set_item_unknown_tag", ag4_set_item_text(f, 999999, "TXXX", "d", NULL, "x", &id, NULL));
        number("tagedit.remove_item_unknown", ag4_remove_item(f, 999999, NULL));
        print_string("tagedit.field_unknown_tag", ag4_get_tag_field(f, 999999, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number("tagedit.add_ape1", ag4_add_tag(f, AG4_TAG_APE1, &id, NULL));
        number("tagedit.add_ape2", ag4_add_tag(f, AG4_TAG_APE2, &id, NULL));
        number("tagedit.ape_item_language", ag4_set_item_text(f, id, "Title", NULL, "eng", "x", &item, NULL));
        number("tagedit.ape_item_empty", ag4_set_item_text(f, id, "Title", NULL, NULL, "", &item, NULL));
        number("tagedit.ape_item_key", ag4_set_item_text(f, id, "TAG", NULL, NULL, "x", &item, NULL));
        number("tagedit.close", ag4_close(f));
    }

    /* the picture calls on a fresh copy: its ID3v2 tag holds an APIC with an empty description */
    {
        int64_t tags[4] = {0, 0, 0, 0};
        int64_t pics[4] = {0, 0, 0, 0};
        int64_t added = 0;
        int64_t old_id;
        int32_t n = 0;
        uint8_t image[64];
        ag4_picture_info pi;
        ag4_save_report pr;
        uint8_t zeros[16];
        memset(zeros, 0, sizeof zeros);
        memset(image, 0, sizeof image);
        (void)remove_file(saved);   /* make_file_with only makes new files */
        (void)make_file_with(saved, (const char *)bytes, size);
        f = NULL;
        number("tagedit.pic.open", ag4_open(saved, NULL, &f, NULL));
        number("tagedit.pic.list_tags", ag4_list_tags(f, tags, 4, &n, NULL));
        number("tagedit.pic.tags", n);
        number("tagedit.pic.list", ag4_list_pictures(f, pics, 4, &n, NULL));
        number("tagedit.pic.count", n);
        old_id = pics[0];
        number("tagedit.pic.add_empty", ag4_add_picture(f, tags[0], 3, "", png_2x3, 33, &added, NULL));
        number("tagedit.pic.add_x", ag4_add_picture(f, tags[0], 3, "x", png_2x3, 33, &added, NULL));
        number("tagedit.pic.add_x_again", ag4_add_picture(f, tags[0], 3, "x", png_2x3, 33, NULL, NULL));
        number("tagedit.pic.add_type21", ag4_add_picture(f, tags[0], 21, "y", png_2x3, 33, NULL, NULL));
        number("tagedit.pic.add_zeros", ag4_add_picture(f, tags[0], 3, "y", zeros, 16, &added, NULL));
        number("tagedit.pic.remove_zeros", ag4_remove_picture(f, added, NULL));
        number("tagedit.pic.add_as_bad", ag4_add_picture_as(f, tags[0], 3, "image/x", "y", -2, -1, -1, -1, zeros, 16, NULL, NULL));
        number("tagedit.pic.add_as", ag4_add_picture_as(f, tags[0], 3, "image/x", "y", 1, 2, 3, 4, zeros, 16, &added, NULL));
        number("tagedit.pic.remove_as", ag4_remove_picture(f, added, NULL));
        memset(&pi, 0, sizeof pi);
        pi.struct_size = (int32_t)sizeof pi;
        number("tagedit.pic.info_added", ag4_get_picture_info(f, added, &pi, NULL));
        number("tagedit.pic.remove_old", ag4_remove_picture(f, old_id, NULL));
        number("tagedit.pic.remove_old_again", ag4_remove_picture(f, old_id, NULL));
        memset(&pr, 0, sizeof pr);
        pr.struct_size = (int32_t)sizeof pr;
        number("tagedit.pic.save", ag4_save_changes(f, NULL, &pr, NULL));
        number("tagedit.pic.close", ag4_close(f));
        f = NULL;
        number("tagedit.pic.reopen", ag4_open(saved, NULL, &f, NULL));
        number("tagedit.pic.reopen.list", ag4_list_pictures(f, pics, 4, &n, NULL));
        number("tagedit.pic.reopen.count", n);
        memset(&pi, 0, sizeof pi);
        pi.struct_size = (int32_t)sizeof pi;
        number("tagedit.pic.reopen.info", ag4_get_picture_info(f, pics[0], &pi, NULL));
        number("tagedit.pic.reopen.type", pi.type);
        number("tagedit.pic.reopen.width", pi.width);
        number("tagedit.pic.reopen.height", pi.height);
        print_string("tagedit.pic.reopen.mime", ag4_get_picture_string(f, pics[0], AG4_PICTURE_TEXT_MIME, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        print_string("tagedit.pic.reopen.description", ag4_get_picture_string(f, pics[0], AG4_PICTURE_TEXT_DESCRIPTION, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number("tagedit.pic.reopen.read", ag4_read_picture(f, pics[0], NULL, image, (int32_t)sizeof image, &needed, NULL));
        number("tagedit.pic.reopen.bytes", needed);
        number("tagedit.pic.reopen.same", memcmp(image, png_2x3, 33) == 0);
        number("tagedit.pic.reopen.close", ag4_close(f));
    }

    /* a general field and an item per tag in one set of changes, on a fresh copy: both are written */
    {
        int64_t tags[4] = {0, 0, 0, 0};
        int64_t items[4] = {0, 0, 0, 0};
        int64_t item = 0;
        int32_t n = 0;
        ag4_save_report mr;
        (void)remove_file(saved);   /* make_file_with only makes new files */
        (void)make_file_with(saved, (const char *)bytes, size);
        f = NULL;
        number("tagedit.mix.open", ag4_open(saved, NULL, &f, NULL));
        number("tagedit.mix.list_tags", ag4_list_tags(f, tags, 4, &n, NULL));
        number("tagedit.mix.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "Mixed title", NULL));
        number("tagedit.mix.set_item", ag4_set_item_text(f, tags[0], "TXXX", "d", NULL, "x", &item, NULL));
        memset(&mr, 0, sizeof mr);
        mr.struct_size = (int32_t)sizeof mr;
        number("tagedit.mix.save", ag4_save_changes(f, NULL, &mr, NULL));
        number("tagedit.mix.close", ag4_close(f));
        f = NULL;
        number("tagedit.mix.reopen", ag4_open(saved, NULL, &f, NULL));
        print_string("tagedit.mix.reopen.title", ag4_get_field(f, AG4_FIELD_TITLE, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number("tagedit.mix.reopen.list_tags", ag4_list_tags(f, tags, 4, &n, NULL));
        number("tagedit.mix.reopen.list_items", ag4_list_items(f, tags[0], items, 4, &n, NULL));
        number("tagedit.mix.reopen.items", n);
        print_string("tagedit.mix.reopen.key", ag4_get_item_string(f, items[2], AG4_ITEM_KEY, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        print_string("tagedit.mix.reopen.description", ag4_get_item_string(f, items[2], AG4_ITEM_DESCRIPTION, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        print_string("tagedit.mix.reopen.text", ag4_get_item_text(f, items[2], 0, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number("rating.set", ag4_set_field(f, AG4_FIELD_RATING, "196", NULL));
        number("rating.gain_set", ag4_set_field(f, AG4_FIELD_REPLAYGAIN_TRACK, "-6.50 dB", NULL));
        number("rating.no_byte", ag4_set_tag_field(f, tags[0], AG4_FIELD_RATING, "256", NULL));
        number("rating.save", ag4_save_changes(f, NULL, &mr, NULL));
        print_string("rating.value", ag4_get_field(f, AG4_FIELD_RATING, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        print_string("rating.gain", ag4_get_field(f, AG4_FIELD_REPLAYGAIN_TRACK, buf, (int32_t)sizeof buf, &needed, NULL), buf);
        number("tagedit.mix.reopen.close", ag4_close(f));
    }
}

static void AG4_CALL on_log(void *user, int32_t level, const char *message) {
    (void)user;
    (void)level;
    (void)message;
}

int main(void) {
    char name[64];
    const int32_t statuses[] = {0, 1, -100, -205, -207, -301, -308, -900, -1, 12345};
    size_t i;
    ag4_error *err = NULL;
    ag4_config *cfg = NULL;
    ag4_config *cfg2 = NULL;
    int64_t value = 0;

#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); /* lines end with \n, as in expected.txt */
#endif

    number("abi_version", ag4_abi_version());
    number("version", ag4_version());
    for (i = 0; i < sizeof statuses / sizeof statuses[0]; ++i) {
        snprintf(name, sizeof name, "status.%d", (int)statuses[i]);
        text(name, ag4_status_name(statuses[i]));
    }

    {
        ag4_capabilities_info caps;
        memset(&caps, 0, sizeof caps);
        caps.struct_size = (int32_t)sizeof caps;
        number("caps.status", ag4_capabilities(&caps));
        number("caps.flags_match_platform", caps.flags == FLAGS_OF_PLATFORM);
        number("caps.formats", caps.formats);
        caps.struct_size = 8;
        number("caps.small_struct", ag4_capabilities(&caps));
        number("caps.null", ag4_capabilities(NULL));
    }

    number("cfg.create", ag4_config_create(&cfg, &err));
    {
        static const struct {
            int32_t option;
            const char *label;
        } defaults[] = {{AG4_OPT_ID3V2_VERSION, "default.402"},        {AG4_OPT_LINKS, "default.200"},
                        {AG4_OPT_READ_BLOCK_SIZE, "default.500"},      {AG4_OPT_COPY_BLOCK_SIZE, "default.501"},
                        {AG4_OPT_DIGEST_ALGORITHM, "default.600"},     {AG4_OPT_LOG_LEVEL, "default.601"},
                        {AG4_OPT_MAX_PICTURES_PER_FILE, "default.102"}};
        for (i = 0; i < sizeof defaults / sizeof defaults[0]; ++i) {
            value = -1;
            (void)ag4_config_get_int(cfg, defaults[i].option, &value, NULL);
            number(defaults[i].label, value);
        }
    }

    number("set.402.4", ag4_config_set_int(cfg, AG4_OPT_ID3V2_VERSION, 4, NULL));
    (void)ag4_config_get_int(cfg, AG4_OPT_ID3V2_VERSION, &value, NULL);
    number("get.402", value);
    {
        ag4_error_info info;
        memset(&info, 0, sizeof info);
        info.struct_size = (int32_t)sizeof info;
        err = NULL;
        number("set.402.5", ag4_config_set_int(cfg, AG4_OPT_ID3V2_VERSION, 5, &err));
        if (err && ag4_error_get(err, &info) == AG4_OK) {
            number("error.status", info.status);
            number("error.info_size", info.struct_size);
            number("error.position", info.file_position);
            number("error.warnings", info.warning_count);
            number("error.message_nonempty", message_not_empty(err));
        } else {
            text("error.status", "no error object");
        }
        ag4_error_free(err);
    }
    number("set.402.3", ag4_config_set_int(cfg, AG4_OPT_ID3V2_VERSION, 3, NULL));
    number("combo.utf8_with_v3", ag4_config_set_int(cfg, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8, NULL));
    number("set.402.4_again", ag4_config_set_int(cfg, AG4_OPT_ID3V2_VERSION, 4, NULL));
    number("combo.utf8_with_v4", ag4_config_set_int(cfg, AG4_OPT_ID3V2_ENCODING, AG4_ID3V2_UTF8, NULL));

    {
        const char *utf8 = "K\xC3\xA4se/\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"; /* K"a"se/ and three Japanese characters: 15 bytes */
        int32_t needed = 0;
        char small[8];
        char exact[16];
        int untouched = 1;
        number("string.set", ag4_config_set_string(cfg, AG4_OPT_LINK_BASE_DIRECTORY, utf8, NULL));
        (void)ag4_config_get_string(cfg, AG4_OPT_LINK_BASE_DIRECTORY, NULL, 0, &needed, NULL);
        number("string.needed", needed);
        memset(small, 0x55, sizeof small);
        number("string.small", ag4_config_get_string(cfg, AG4_OPT_LINK_BASE_DIRECTORY, small, (int32_t)sizeof small, &needed, NULL));
        for (i = 0; i < sizeof small; ++i) untouched = untouched && (unsigned char)small[i] == 0x55;
        number("string.small_untouched", untouched);
        memset(exact, 0, sizeof exact);
        number("string.exact", ag4_config_get_string(cfg, AG4_OPT_LINK_BASE_DIRECTORY, exact, (int32_t)sizeof exact, &needed, NULL));
        number("string.roundtrip", strcmp(exact, utf8) == 0);
    }

    number("cfg2.create", ag4_config_create(&cfg2, NULL));
    {
        const char *text_in = "Id3v2Version = 4\nLinks = LocalFiles\n";
        int32_t needed = 0;
        char *saved;
        number("load.status", ag4_config_load(cfg2, text_in, (int32_t)strlen(text_in), NULL));
        (void)ag4_config_get_int(cfg2, AG4_OPT_ID3V2_VERSION, &value, NULL);
        number("load.402", value);
        (void)ag4_config_get_int(cfg2, AG4_OPT_LINKS, &value, NULL);
        number("load.200", value);
        number("save.status", ag4_config_save(cfg2, NULL, 0, &needed, NULL));
        saved = (char *)calloc((size_t)needed + 1, 1);
        (void)ag4_config_save(cfg2, saved, needed, &needed, NULL);
        number("save.mentions_version", strstr(saved, "Id3v2Version = 4") != NULL);
        free(saved);
    }
    {
        const char *bad = "NoSuchOption = 1\n";
        ag4_error_info info;
        char warning[128];
        int32_t needed = 0;
        memset(&info, 0, sizeof info);
        info.struct_size = (int32_t)sizeof info;
        err = NULL;
        number("unknown_key.status", ag4_config_load(cfg2, bad, (int32_t)strlen(bad), &err));
        if (err && ag4_error_get(err, &info) == AG4_OK) number("unknown_key.warnings", info.warning_count);
        warning[0] = 0;
        if (err) (void)ag4_error_warning(err, 0, warning, (int32_t)sizeof warning, &needed);
        text("unknown_key.warning0", warning);
        ag4_error_free(err);
    }

    number("log.set", ag4_config_set_log_callback(cfg, on_log, NULL, NULL));
    number("log.clear", ag4_config_set_log_callback(cfg, NULL, NULL, NULL));
    number("cfg.free", ag4_config_free(cfg));
    number("cfg2.free", ag4_config_free(cfg2));
    number("close.null", ag4_close(NULL));

    {
        char base[400];
        char dir[512];
        char a[600];
        char tmp[700];
        char orphan[700];
        ag4_call_options options;
        char warning[256];
        int32_t needed = 0;
        snprintf(dir, sizeof dir, "%sag4-abi-%d-Musik-\xC3\xA4", temp_directory(base, sizeof base), process_id());
        snprintf(a, sizeof a, "%s" SEP "a.mp3", dir);
        snprintf(tmp, sizeof tmp, "%s" SEP ".a.mp3.ag4-00ff.tmp", dir);
        snprintf(orphan, sizeof orphan, "%s" SEP ".c.mp3.ag4-00ff.tmp", dir);
        if (!make_directory(dir) || !make_file(a, 32) || !make_file(tmp, 32)) {
            fprintf(stderr, "cannot prepare '%s'\n", dir);
            return 2;
        }
        number("recover.clean", ag4_recover(dir, NULL, NULL));
        number("recover.temp_removed", !exists(tmp));
        number("recover.original_kept", exists(a));
        (void)make_file(orphan, 32);
        err = NULL;
        number("recover.keep", ag4_recover(dir, NULL, &err));
        number("recover.kept_file_still_there", exists(orphan));
        warning[0] = 0;
        if (err) (void)ag4_error_warning(err, 0, warning, (int32_t)sizeof warning, &needed);
        number("recover.keep_warning_ok", strncmp(warning, ".c.mp3.ag4-00ff.tmp", 19) == 0);
        ag4_error_free(err);
        number("recover.null_directory", ag4_recover(NULL, NULL, NULL));
        memset(&options, 0, sizeof options);
        options.struct_size = 8;
        number("recover.small_options", ag4_recover(dir, &options, NULL));

        {   /* 200 frames of MPEG 1 Layer III, 128 kbit/s, 44.1 kHz, no padding: 417 bytes each, header FF FB 90 00 */
            char song[700];
            char zero[700];
            char missing[700];
            unsigned char *frames = (unsigned char *)calloc(200 * 417, 1);
            ag4_identity id;
            int k;
            for (k = 0; k < 200; ++k) {
                frames[k * 417] = 0xFF;
                frames[k * 417 + 1] = 0xFB;
                frames[k * 417 + 2] = 0x90;
            }
            snprintf(song, sizeof song, "%s" SEP "probe.mp3", dir);
            snprintf(zero, sizeof zero, "%s" SEP "zero.bin", dir);
            snprintf(missing, sizeof missing, "%s" SEP "missing.mp3", dir);
            (void)make_file_with(song, (const char *)frames, 200 * 417);
            (void)make_file(zero, 4096);
            memset(&id, 0, sizeof id);
            id.struct_size = (int32_t)sizeof id;
            number("probe.status", ag4_probe(song, NULL, &id, NULL));
            number("probe.container", id.container);
            number("probe.codec", id.codec);
            number("probe.version", id.version);
            number("probe.layer", id.layer);
            number("probe.profile", id.profile);
            number("probe.confidence", id.confidence);
            memset(&id, 0, sizeof id);
            id.struct_size = (int32_t)sizeof id;
            number("probe.zero.status", ag4_probe(zero, NULL, &id, NULL));
            number("probe.zero.container", id.container);
            number("probe.zero.confidence", id.confidence);
            number("probe.missing", ag4_probe(missing, NULL, &id, NULL));
            id.struct_size = 8;
            number("probe.small_struct", ag4_probe(song, NULL, &id, NULL));
            {   /* the read path: the tag in front of the same frames, through the file and through custom I/O */
                char tagged[700];
                unsigned char *bytes = (unsigned char *)malloc(82 + 200 * 417);
                ag4_file *f = NULL;
                memory_stream stream;
                ag4_io io;
                memcpy(bytes, tagged_header, 82);
                memcpy(bytes + 82, frames, 200 * 417);
                snprintf(tagged, sizeof tagged, "%s" SEP "tagged.mp3", dir);
                (void)make_file_with(tagged, (const char *)bytes, 82 + 200 * 417);
                number("open.status", ag4_open(tagged, NULL, &f, NULL));
                walk_handle("open", f);
                number("open.close", ag4_close(f));
                f = (ag4_file *)1;
                number("open.missing", ag4_open(missing, NULL, &f, NULL));
                number("open.missing_out_null", f == NULL);
                {   /* a batch of the tagged file and the missing path */
                    const char *paths[2];
                    ag4_file *files[2] = {NULL, NULL};
                    ag4_status batch_statuses[2] = {12345, 12345};
                    char title[64];
                    int32_t title_needed = 0;
                    paths[0] = tagged;
                    paths[1] = missing;
                    number("batch.status", ag4_batch_analyze(paths, 2, NULL, files, batch_statuses, NULL));
                    number("batch.0.status", batch_statuses[0]);
                    print_string("batch.0.title", ag4_get_field(files[0], AG4_FIELD_TITLE, title, (int32_t)sizeof title, &title_needed, NULL), title);
                    number("batch.1.status", batch_statuses[1]);
                    number("batch.1.null", files[1] == NULL);
                    number("batch.close", ag4_close(files[0]));
                }
                stream.data = bytes;
                stream.size = 82 + 200 * 417;
                stream.reads = 0;
                memset(&io, 0, sizeof io);
                io.struct_size = (int32_t)sizeof io;
                io.user = &stream;
                io.size = memory_size;
                io.read_at = memory_read;
                io.extension_hint = "mp3";
                memset(&options, 0, sizeof options);
                options.struct_size = (int32_t)sizeof options;
                options.io = &io;
                f = NULL;
                number("io.status", ag4_open(NULL, &options, &f, NULL));
                walk_handle("io", f);
                number("io.callbacks_called", stream.reads > 0);
                number("io.close", ag4_close(f));
                {   /* a WAV file next to the tagged MP3: PCM, 1,000 frames of silence, LIST/INFO */
                    char wav[700];
                    unsigned char *wav_bytes = (unsigned char *)calloc(4086, 1);
                    ag4_audio_properties wp;
                    ag4_identity wi;
                    char wbuf[64];
                    int32_t wneeded = 0;
                    memcpy(wav_bytes, wav_head, 44);
                    memcpy(wav_bytes + 4044, wav_tail, 42);
                    snprintf(wav, sizeof wav, "%s" SEP "silence.wav", dir);
                    (void)make_file_with(wav, (const char *)wav_bytes, 4086);
                    f = NULL;
                    (void)ag4_open(wav, NULL, &f, NULL);
                    memset(&wi, 0, sizeof wi);
                    wi.struct_size = (int32_t)sizeof wi;
                    (void)ag4_get_identity(f, &wi, NULL);
                    number("wav.container", wi.container);
                    number("wav.codec", wi.codec);
                    memset(&wp, 0, sizeof wp);
                    wp.struct_size = (int32_t)sizeof wp;
                    (void)ag4_get_audio_properties(f, &wp, NULL);
                    number("wav.samples", wp.samples);
                    print_string("wav.title", ag4_get_field(f, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                    print_string("wav.artist", ag4_get_field(f, AG4_FIELD_ARTIST, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                    {   /* the write path of M4 on the same file: "Title" to "Saved title" grows the INFO list, which has no room behind it, so the file is rebuilt */
                        ag4_save_report wr;
                        ag4_file *wagain = NULL;
                        memset(&wr, 0, sizeof wr);
                        wr.struct_size = (int32_t)sizeof wr;
                        wr.strategy = -1;
                        number("wav.save.set_title", ag4_set_field(f, AG4_FIELD_TITLE, "Saved title", NULL));
                        number("wav.save.status", ag4_save_changes(f, NULL, &wr, NULL));
                        number("wav.save.strategy", wr.strategy);
                        number("wav.save.reopen", ag4_open(wav, NULL, &wagain, NULL));
                        print_string("wav.save.title", ag4_get_field(wagain, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                        print_string("wav.save.artist", ag4_get_field(wagain, AG4_FIELD_ARTIST, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                        {   /* the rules of the general fields: no tag to read, then the INFO list; the tag a field comes from */
                            static const char none[] = "Wav.Read = None", info[] = "Wav.Read = Info", both[] = "Wav.Write = Info\nWav.Remove = Info";
                            ag4_config *rules = NULL;
                            int64_t first = 0, from = 0;
                            int32_t tag_count = 0;
                            (void)ag4_config_create(&rules, NULL);
                            number("wav.rules.load", ag4_config_load(rules, none, (int32_t)strlen(none), NULL));
                            number("wav.rules.set", ag4_set_tag_rules(wagain, rules, NULL));
                            print_string("wav.rules.title_none", ag4_get_field(wagain, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                            number("wav.rules.tag_none", ag4_get_field_tag(wagain, AG4_FIELD_TITLE, &from, NULL));
                            number("wav.rules.both", ag4_config_load(rules, both, (int32_t)strlen(both), NULL));
                            (void)ag4_config_load(rules, info, (int32_t)strlen(info), NULL);
                            (void)ag4_set_tag_rules(wagain, rules, NULL);
                            print_string("wav.rules.title", ag4_get_field(wagain, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                            (void)ag4_list_tags(wagain, &first, 1, &tag_count, NULL);
                            number("wav.rules.tag", ag4_get_field_tag(wagain, AG4_FIELD_TITLE, &from, NULL));
                            number("wav.rules.tag_is_info", from == first && from != 0);
                            {   /* a map, a field by its name, and the value that waits for the save; nothing is saved */
                                static const char map[] = "Maps =\nMap.Info.Mood = IMOO\nMap.Info.AlbumArtist = IART", bad[] = "Map.Info.Mood = MOODS";
                                int32_t value_count = -1;
                                number("wav.map.bad", ag4_config_load(rules, bad, (int32_t)strlen(bad), NULL));
                                number("wav.map.load", ag4_config_load(rules, map, (int32_t)strlen(map), NULL));
                                number("wav.map.set", ag4_set_tag_rules(wagain, rules, NULL));
                                print_string("wav.map.by_name", ag4_get_named_field(wagain, "albumartist", wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                                number("wav.map.set_mood", ag4_set_named_field(wagain, "Mood", "calm", NULL));
                                print_string("wav.map.edited", ag4_get_edited_named_field(wagain, "mood", wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                                print_string("wav.map.edited_title", ag4_get_edited_field(wagain, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                                number("wav.map.count", ag4_get_named_field_count(wagain, "Mood", &value_count, NULL));
                                number("wav.map.values", value_count);
                                print_string("wav.map.value", ag4_get_named_field_value(wagain, "Artist", 0, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                                number("wav.map.remove_mood", ag4_remove_named_field(wagain, "Mood", NULL));
                                number("wav.map.removed", ag4_get_edited_named_field(wagain, "Mood", wbuf, (int32_t)sizeof wbuf, &wneeded, NULL));
                                number("wav.map.discard", ag4_discard_changes(wagain, NULL));
                            }
                            (void)ag4_config_free(rules);
                        }
                        {   /* writing per tag on the reopened file: the INFO list, no ID3v1 tag, a key of three bytes, a field, the save */
                            int64_t wtags[4] = {0, 0, 0, 0};
                            int32_t wcount = 0;
                            int64_t tid = 0;
                            int64_t iid = 0;
                            int64_t info_id;
                            number("wav.tagedit.list", ag4_list_tags(wagain, wtags, 4, &wcount, NULL));
                            info_id = wtags[0];
                            number("wav.tagedit.add_v1", ag4_add_tag(wagain, AG4_TAG_ID3V1, &tid, NULL));
                            number("wav.tagedit.key", ag4_set_item_text(wagain, info_id, "ABC", NULL, NULL, "x", &iid, NULL));
                            number("wav.tagedit.set", ag4_set_tag_field(wagain, info_id, AG4_FIELD_ARTIST, "Per tag", NULL));
                            number("wav.tagedit.save", ag4_save_changes(wagain, NULL, &wr, NULL));
                        }
                        (void)ag4_close(wagain);
                    }
                    (void)ag4_close(f);
                    (void)remove_file(wav);
                    free(wav_bytes);
                }
                {   /* an AIFF file next to the tagged MP3: 1,000 frames of silence, NAME and AUTH */
                    char aiff[700];
                    unsigned char *aiff_bytes = (unsigned char *)calloc(4082, 1);
                    ag4_audio_properties ap;
                    ag4_identity ai;
                    char abuf[64];
                    int32_t aneeded = 0;
                    memcpy(aiff_bytes, aiff_head, 82);
                    snprintf(aiff, sizeof aiff, "%s" SEP "silence.aiff", dir);
                    (void)make_file_with(aiff, (const char *)aiff_bytes, 4082);
                    f = NULL;
                    (void)ag4_open(aiff, NULL, &f, NULL);
                    memset(&ai, 0, sizeof ai);
                    ai.struct_size = (int32_t)sizeof ai;
                    (void)ag4_get_identity(f, &ai, NULL);
                    number("aiff.container", ai.container);
                    number("aiff.codec", ai.codec);
                    memset(&ap, 0, sizeof ap);
                    ap.struct_size = (int32_t)sizeof ap;
                    (void)ag4_get_audio_properties(f, &ap, NULL);
                    number("aiff.samples", ap.samples);
                    print_string("aiff.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    print_string("aiff.artist", ag4_get_field(f, AG4_FIELD_ARTIST, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    {   /* the write path of M4 on the same file: "Title" to "Saved title" grows the NAME chunk, which has no room behind it, so the file is rebuilt */
                        ag4_save_report ar;
                        ag4_file *aagain = NULL;
                        memset(&ar, 0, sizeof ar);
                        ar.struct_size = (int32_t)sizeof ar;
                        ar.strategy = -1;
                        number("aiff.save.set_title", ag4_set_field(f, AG4_FIELD_TITLE, "Saved title", NULL));
                        number("aiff.save.status", ag4_save_changes(f, NULL, &ar, NULL));
                        number("aiff.save.strategy", ar.strategy);
                        number("aiff.save.reopen", ag4_open(aiff, NULL, &aagain, NULL));
                        print_string("aiff.save.title", ag4_get_field(aagain, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                        print_string("aiff.save.artist", ag4_get_field(aagain, AG4_FIELD_ARTIST, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                        {   /* writing per tag on the reopened file: the run of NAME and AUTH, no second run, a key that is no text chunk, a field without a chunk, a non-ASCII value, a field, the save */
                            int64_t atags[4] = {0, 0, 0, 0};
                            int32_t acount = 0;
                            int64_t tid = 0;
                            int64_t iid = 0;
                            int64_t text_id;
                            number("aiff.tagedit.list", ag4_list_tags(aagain, atags, 4, &acount, NULL));
                            text_id = atags[0];
                            number("aiff.tagedit.add_text", ag4_add_tag(aagain, AG4_TAG_AIFF_TEXT, &tid, NULL));
                            number("aiff.tagedit.key", ag4_set_item_text(aagain, text_id, "ABCD", NULL, NULL, "x", &iid, NULL));
                            number("aiff.tagedit.album", ag4_set_tag_field(aagain, text_id, AG4_FIELD_ALBUM, "x", NULL));
                            number("aiff.tagedit.ascii", ag4_set_tag_field(aagain, text_id, AG4_FIELD_ARTIST, "Caf\xC3\xA9", NULL));
                            number("aiff.tagedit.set", ag4_set_tag_field(aagain, text_id, AG4_FIELD_ARTIST, "Per tag", NULL));
                            number("aiff.tagedit.save", ag4_save_changes(aagain, NULL, &ar, NULL));
                        }
                        (void)ag4_close(aagain);
                    }
                    (void)ag4_close(f);
                    (void)remove_file(aiff);
                    free(aiff_bytes);
                }
                {   /* a native FLAC file: two frames of 16 samples, a Vorbis comment with TITLE and ARTIST */
                    char flac[700];
                    unsigned char flac_bytes[113];
                    ag4_audio_properties fp;
                    ag4_identity fi;
                    char fbuf[64];
                    int32_t fneeded = 0;
                    memcpy(flac_bytes, flac_head, 89);
                    flac_frame(flac_bytes + 89, 0);
                    flac_frame(flac_bytes + 101, 1);
                    snprintf(flac, sizeof flac, "%s" SEP "silence.flac", dir);
                    (void)make_file_with(flac, (const char *)flac_bytes, 113);
                    f = NULL;
                    (void)ag4_open(flac, NULL, &f, NULL);
                    memset(&fi, 0, sizeof fi);
                    fi.struct_size = (int32_t)sizeof fi;
                    (void)ag4_get_identity(f, &fi, NULL);
                    number("flac.container", fi.container);
                    number("flac.codec", fi.codec);
                    memset(&fp, 0, sizeof fp);
                    fp.struct_size = (int32_t)sizeof fp;
                    (void)ag4_get_audio_properties(f, &fp, NULL);
                    number("flac.samples", fp.samples);
                    print_string("flac.title", ag4_get_field(f, AG4_FIELD_TITLE, fbuf, (int32_t)sizeof fbuf, &fneeded, NULL), fbuf);
                    print_string("flac.artist", ag4_get_field(f, AG4_FIELD_ARTIST, fbuf, (int32_t)sizeof fbuf, &fneeded, NULL), fbuf);
                    {   /* the write path of M4 on the same file: "Title" to "Saved title" grows the tag, which has no padding, so the file is rebuilt */
                        ag4_save_report fr;
                        ag4_file *fagain = NULL;
                        memset(&fr, 0, sizeof fr);
                        fr.struct_size = (int32_t)sizeof fr;
                        fr.strategy = -1;
                        number("flac.save.set_title", ag4_set_field(f, AG4_FIELD_TITLE, "Saved title", NULL));
                        number("flac.save.status", ag4_save_changes(f, NULL, &fr, NULL));
                        number("flac.save.strategy", fr.strategy);
                        number("flac.save.reopen", ag4_open(flac, NULL, &fagain, NULL));
                        print_string("flac.save.title", ag4_get_field(fagain, AG4_FIELD_TITLE, fbuf, (int32_t)sizeof fbuf, &fneeded, NULL), fbuf);
                        {   /* writing per tag on the reopened file: the comment, no other tag type, a key that is no Vorbis field name, a field, the save */
                            int64_t ftags[4] = {0, 0, 0, 0};
                            int32_t fcount = 0;
                            int64_t tid = 0;
                            int64_t iid = 0;
                            int64_t comment_id;
                            number("flac.tagedit.list", ag4_list_tags(fagain, ftags, 4, &fcount, NULL));
                            comment_id = ftags[0];
                            number("flac.tagedit.add_v1", ag4_add_tag(fagain, AG4_TAG_ID3V1, &tid, NULL));
                            number("flac.tagedit.key", ag4_set_item_text(fagain, comment_id, "A=B", NULL, NULL, "x", &iid, NULL));
                            number("flac.tagedit.set", ag4_set_tag_field(fagain, comment_id, AG4_FIELD_ARTIST, "Per tag", NULL));
                            number("flac.tagedit.save", ag4_save_changes(fagain, NULL, &fr, NULL));
                        }
                        (void)ag4_close(fagain);
                        {   /* pictures: a run of PICTURE blocks is created, one picture is added and read back */
                            ag4_file *fpic = NULL;
                            ag4_file *fpic2 = NULL;
                            int64_t run = 0;
                            int64_t pid = 0;
                            int64_t pids[4] = {0, 0, 0, 0};
                            int32_t pcount = 0;
                            ag4_picture_info fpi;
                            number("flac.pic.open", ag4_open(flac, NULL, &fpic, NULL));
                            number("flac.pic.add_tag", ag4_add_tag(fpic, AG4_TAG_FLAC_PICTURES, &run, NULL));
                            number("flac.pic.add_tag_again", ag4_add_tag(fpic, AG4_TAG_FLAC_PICTURES, &pid, NULL));
                            number("flac.pic.add", ag4_add_picture(fpic, run, 3, "front", png_2x3, 33, &pid, NULL));
                            number("flac.pic.save", ag4_save_changes(fpic, NULL, &fr, NULL));
                            number("flac.pic.close", ag4_close(fpic));
                            number("flac.pic.reopen", ag4_open(flac, NULL, &fpic2, NULL));
                            number("flac.pic.list", ag4_list_pictures(fpic2, pids, 4, &pcount, NULL));
                            number("flac.pic.count", pcount);
                            memset(&fpi, 0, sizeof fpi);
                            fpi.struct_size = (int32_t)sizeof fpi;
                            number("flac.pic.info", ag4_get_picture_info(fpic2, pids[0], &fpi, NULL));
                            number("flac.pic.type", fpi.type);
                            number("flac.pic.width", fpi.width);
                            number("flac.pic.height", fpi.height);
                            print_string("flac.pic.description", ag4_get_picture_string(fpic2, pids[0], AG4_PICTURE_TEXT_DESCRIPTION, fbuf, (int32_t)sizeof fbuf, &fneeded, NULL), fbuf);
                            number("flac.pic.remove", ag4_remove_picture(fpic2, pids[0], NULL));
                            number("flac.pic.remove_again", ag4_remove_picture(fpic2, pids[0], NULL));
                            number("flac.pic.close2", ag4_close(fpic2));
                        }
                    }
                    (void)ag4_close(f);
                    (void)remove_file(flac);
                }
                {   /* an MP4 file: one PCM track of 1,000 samples, the iTunes items (c)nam and (c)ART */
                    char m4a[700];
                    unsigned char *m4a_bytes = (unsigned char *)calloc(2653, 1);
                    ag4_audio_properties mp;
                    ag4_identity mi;
                    char mbuf[64];
                    int32_t mneeded = 0;
                    memcpy(m4a_bytes, m4a_head, 653);
                    snprintf(m4a, sizeof m4a, "%s" SEP "silence.m4a", dir);
                    (void)make_file_with(m4a, (const char *)m4a_bytes, 2653);
                    f = NULL;
                    (void)ag4_open(m4a, NULL, &f, NULL);
                    memset(&mi, 0, sizeof mi);
                    mi.struct_size = (int32_t)sizeof mi;
                    (void)ag4_get_identity(f, &mi, NULL);
                    number("mp4.container", mi.container);
                    number("mp4.codec", mi.codec);
                    memset(&mp, 0, sizeof mp);
                    mp.struct_size = (int32_t)sizeof mp;
                    (void)ag4_get_audio_properties(f, &mp, NULL);
                    number("mp4.samples", mp.samples);
                    print_string("mp4.title", ag4_get_field(f, AG4_FIELD_TITLE, mbuf, (int32_t)sizeof mbuf, &mneeded, NULL), mbuf);
                    print_string("mp4.artist", ag4_get_field(f, AG4_FIELD_ARTIST, mbuf, (int32_t)sizeof mbuf, &mneeded, NULL), mbuf);
                    (void)ag4_close(f);
                    (void)remove_file(m4a);
                    free(m4a_bytes);
                }
                {   /* an ASF file: one WMA stream of 3,200 samples, the Title and Author of the Content Description Object */
                    char wma[700];
                    ag4_audio_properties wp;
                    ag4_identity wi;
                    char wbuf[64];
                    int32_t wneeded = 0;
                    snprintf(wma, sizeof wma, "%s" SEP "silence.wma", dir);
                    (void)make_file_with(wma, (const char *)wma_file, 908);
                    f = NULL;
                    (void)ag4_open(wma, NULL, &f, NULL);
                    memset(&wi, 0, sizeof wi);
                    wi.struct_size = (int32_t)sizeof wi;
                    (void)ag4_get_identity(f, &wi, NULL);
                    number("asf.container", wi.container);
                    number("asf.codec", wi.codec);
                    memset(&wp, 0, sizeof wp);
                    wp.struct_size = (int32_t)sizeof wp;
                    (void)ag4_get_audio_properties(f, &wp, NULL);
                    number("asf.samples", wp.samples);
                    print_string("asf.title", ag4_get_field(f, AG4_FIELD_TITLE, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                    print_string("asf.artist", ag4_get_field(f, AG4_FIELD_ARTIST, wbuf, (int32_t)sizeof wbuf, &wneeded, NULL), wbuf);
                    (void)ag4_close(f);
                    (void)remove_file(wma);
                }
                {   /* a Monkey's Audio file: one frame, 4,000 samples, the Title and Artist of the APEv2 tag */
                    char ape[700];
                    ag4_audio_properties ap;
                    ag4_identity ai;
                    char abuf[64];
                    int32_t aneeded = 0;
                    snprintf(ape, sizeof ape, "%s" SEP "silence.ape", dir);
                    (void)make_file_with(ape, (const char *)ape_file, 200);
                    f = NULL;
                    (void)ag4_open(ape, NULL, &f, NULL);
                    memset(&ai, 0, sizeof ai);
                    ai.struct_size = (int32_t)sizeof ai;
                    (void)ag4_get_identity(f, &ai, NULL);
                    number("ape.container", ai.container);
                    number("ape.codec", ai.codec);
                    memset(&ap, 0, sizeof ap);
                    ap.struct_size = (int32_t)sizeof ap;
                    (void)ag4_get_audio_properties(f, &ap, NULL);
                    number("ape.sample_rate", ap.sample_rate);
                    number("ape.channels", ap.channels);
                    number("ape.bits_per_sample", ap.bits_per_sample);
                    number("ape.samples", ap.samples);
                    number("ape.duration_ms", ap.duration_ms);
                    print_string("ape.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    print_string("ape.artist", ag4_get_field(f, AG4_FIELD_ARTIST, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    {   /* the Title goes into the APE tag (step 7a) */
                        ag4_save_report report;
                        memset(&report, 0, sizeof report);
                        report.struct_size = (int32_t)sizeof report;
                        number("ape.save.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "New title", NULL));
                        number("ape.save.status", ag4_save_changes(f, NULL, &report, NULL));
                        number("ape.save.strategy", report.strategy);
                        print_string("ape.save.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                        print_string("ape.save.artist", ag4_get_field(f, AG4_FIELD_ARTIST, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    }
                    (void)ag4_close(f);
                    (void)remove_file(ape);
                }
                {   /* a WavPack file (lossless, tagged) and a WavPack DSD file (the multiplier of sub-block 0x0e) */
                    char wvp[700];
                    ag4_audio_properties vp;
                    ag4_identity vi;
                    char vbuf[64];
                    int32_t vneeded = 0;
                    snprintf(wvp, sizeof wvp, "%s" SEP "silence.wv", dir);
                    (void)make_file_with(wvp, (const char *)wv_file, 154);
                    f = NULL;
                    (void)ag4_open(wvp, NULL, &f, NULL);
                    memset(&vi, 0, sizeof vi);
                    vi.struct_size = (int32_t)sizeof vi;
                    (void)ag4_get_identity(f, &vi, NULL);
                    number("wv.container", vi.container);
                    number("wv.codec", vi.codec);
                    number("wv.version", vi.version);
                    number("wv.profile", vi.profile);
                    memset(&vp, 0, sizeof vp);
                    vp.struct_size = (int32_t)sizeof vp;
                    (void)ag4_get_audio_properties(f, &vp, NULL);
                    number("wv.sample_rate", vp.sample_rate);
                    number("wv.channels", vp.channels);
                    number("wv.bits_per_sample", vp.bits_per_sample);
                    number("wv.samples", vp.samples);
                    number("wv.duration_ms", vp.duration_ms);
                    number("wv.audio_start", vp.audio_start);
                    number("wv.audio_end", vp.audio_end);
                    number("wv.rate_multiplier", vp.rate_multiplier);
                    print_string("wv.title", ag4_get_field(f, AG4_FIELD_TITLE, vbuf, (int32_t)sizeof vbuf, &vneeded, NULL), vbuf);
                    print_string("wv.artist", ag4_get_field(f, AG4_FIELD_ARTIST, vbuf, (int32_t)sizeof vbuf, &vneeded, NULL), vbuf);
                    {   /* the Title goes into the APE tag (step 7a) */
                        ag4_save_report report;
                        memset(&report, 0, sizeof report);
                        report.struct_size = (int32_t)sizeof report;
                        number("wv.save.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "New title", NULL));
                        number("wv.save.status", ag4_save_changes(f, NULL, &report, NULL));
                        number("wv.save.strategy", report.strategy);
                        print_string("wv.save.title", ag4_get_field(f, AG4_FIELD_TITLE, vbuf, (int32_t)sizeof vbuf, &vneeded, NULL), vbuf);
                        print_string("wv.save.artist", ag4_get_field(f, AG4_FIELD_ARTIST, vbuf, (int32_t)sizeof vbuf, &vneeded, NULL), vbuf);
                    }
                    (void)ag4_close(f);
                    (void)remove_file(wvp);
                    snprintf(wvp, sizeof wvp, "%s" SEP "dsd.wv", dir);
                    (void)make_file_with(wvp, (const char *)wvdsd_file, 68);
                    f = NULL;
                    (void)ag4_open(wvp, NULL, &f, NULL);
                    memset(&vi, 0, sizeof vi);
                    vi.struct_size = (int32_t)sizeof vi;
                    (void)ag4_get_identity(f, &vi, NULL);
                    number("wvdsd.container", vi.container);
                    number("wvdsd.codec", vi.codec);
                    number("wvdsd.profile", vi.profile);
                    memset(&vp, 0, sizeof vp);
                    vp.struct_size = (int32_t)sizeof vp;
                    (void)ag4_get_audio_properties(f, &vp, NULL);
                    number("wvdsd.sample_rate", vp.sample_rate);
                    number("wvdsd.channels", vp.channels);
                    number("wvdsd.bits_per_sample", vp.bits_per_sample);
                    number("wvdsd.samples", vp.samples);
                    number("wvdsd.rate_multiplier", vp.rate_multiplier);
                    (void)ag4_close(f);
                    (void)remove_file(wvp);
                }
                {   /* an Ogg Opus file (M2.6g) */
                    char op[700];
                    ag4_audio_properties pp;
                    ag4_identity pi;
                    char pbuf[64];
                    int32_t pneeded = 0;
                    snprintf(op, sizeof op, "%s" SEP "silence.opus", dir);
                    (void)make_file_with(op, (const char *)ogg_file, 161);
                    f = NULL;
                    (void)ag4_open(op, NULL, &f, NULL);
                    memset(&pi, 0, sizeof pi);
                    pi.struct_size = (int32_t)sizeof pi;
                    (void)ag4_get_identity(f, &pi, NULL);
                    number("ogg.container", pi.container);
                    number("ogg.codec", pi.codec);
                    number("ogg.version", pi.version);
                    memset(&pp, 0, sizeof pp);
                    pp.struct_size = (int32_t)sizeof pp;
                    (void)ag4_get_audio_properties(f, &pp, NULL);
                    number("ogg.sample_rate", pp.sample_rate);
                    number("ogg.channels", pp.channels);
                    number("ogg.samples", pp.samples);
                    number("ogg.duration_ms", pp.duration_ms);
                    number("ogg.encoder_delay", pp.encoder_delay);
                    print_string("ogg.title", ag4_get_field(f, AG4_FIELD_TITLE, pbuf, (int32_t)sizeof pbuf, &pneeded, NULL), pbuf);
                    print_string("ogg.artist", ag4_get_field(f, AG4_FIELD_ARTIST, pbuf, (int32_t)sizeof pbuf, &pneeded, NULL), pbuf);
                    (void)ag4_close(f);
                    (void)remove_file(op);
                }
                {   /* a raw AAC (ADTS) file (M2.6h) */
                    char ap[700];
                    unsigned char aac_file[202];
                    ag4_audio_properties ap_props;
                    ag4_identity ai;
                    char abuf[64];
                    int32_t aneeded = 0;
                    build_aac_file(aac_file);
                    snprintf(ap, sizeof ap, "%s" SEP "silence.aac", dir);
                    (void)make_file_with(ap, (const char *)aac_file, sizeof aac_file);
                    f = NULL;
                    (void)ag4_open(ap, NULL, &f, NULL);
                    memset(&ai, 0, sizeof ai);
                    ai.struct_size = (int32_t)sizeof ai;
                    (void)ag4_get_identity(f, &ai, NULL);
                    number("aac.container", ai.container);
                    number("aac.codec", ai.codec);
                    number("aac.version", ai.version);
                    number("aac.profile", ai.profile);
                    memset(&ap_props, 0, sizeof ap_props);
                    ap_props.struct_size = (int32_t)sizeof ap_props;
                    (void)ag4_get_audio_properties(f, &ap_props, NULL);
                    number("aac.sample_rate", ap_props.sample_rate);
                    number("aac.channels", ap_props.channels);
                    number("aac.bits_per_sample", ap_props.bits_per_sample);
                    number("aac.vbr", ap_props.vbr);
                    number("aac.samples", ap_props.samples);
                    number("aac.samples_exact", ap_props.samples_exact);
                    number("aac.duration_ms", ap_props.duration_ms);
                    number("aac.audio_start", ap_props.audio_start);
                    number("aac.audio_end", ap_props.audio_end);
                    print_string("aac.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    print_string("aac.artist", ag4_get_field(f, AG4_FIELD_ARTIST, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    (void)ag4_close(f);
                    (void)remove_file(ap);
                }
                {   /* writing per tag in a raw AAC file (step 7b): a copy of the file above; the general field calls are refused there */
                    char ap[700];
                    unsigned char aac_file[202];
                    int64_t atags[4] = {0, 0, 0, 0};
                    int64_t id3_id = 0;
                    int64_t ape_id = 0;
                    int32_t acount = 0;
                    ag4_save_report report;
                    ag4_tag_info ti;
                    char abuf[64];
                    int32_t aneeded = 0;
                    int t;
                    build_aac_file(aac_file);
                    snprintf(ap, sizeof ap, "%s" SEP "aac_write.aac", dir);
                    (void)make_file_with(ap, (const char *)aac_file, sizeof aac_file);
                    f = NULL;
                    number("aac_write.open", ag4_open(ap, NULL, &f, NULL));
                    number("aac_write.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "New title", NULL));
                    number("aac_write.list", ag4_list_tags(f, atags, 4, &acount, NULL));
                    number("aac_write.tags", acount);
                    number("aac_write.remove_id3v2", ag4_remove_tag(f, atags[0], NULL));
                    number("aac_write.add_id3v2", ag4_add_tag(f, AG4_TAG_ID3V2_3, &id3_id, NULL));
                    number("aac_write.set_title", ag4_set_tag_field(f, id3_id, AG4_FIELD_TITLE, "F\xC3\xBCr AAC", NULL));
                    number("aac_write.add_ape2", ag4_add_tag(f, AG4_TAG_APE2, &ape_id, NULL));
                    number("aac_write.ape_title", ag4_set_tag_field(f, ape_id, AG4_FIELD_TITLE, "APE title", NULL));
                    memset(&report, 0, sizeof report);
                    report.struct_size = (int32_t)sizeof report;
                    number("aac_write.save", ag4_save_changes(f, NULL, &report, NULL));
                    number("aac_write.save.strategy", report.strategy);
                    number("aac_write.close", ag4_close(f));
                    f = NULL;
                    number("aac_write.reopen", ag4_open(ap, NULL, &f, NULL));
                    memset(atags, 0, sizeof atags);
                    number("aac_write.reopen.list", ag4_list_tags(f, atags, 4, &acount, NULL));
                    number("aac_write.reopen.tags", acount);
                    for (t = 0; t < 3; ++t) {
                        char line[64];
                        memset(&ti, 0, sizeof ti);
                        ti.struct_size = (int32_t)sizeof ti;
                        (void)ag4_get_tag_info(f, atags[t], &ti, NULL);
                        snprintf(line, sizeof line, "aac_write.reopen.tag%d.type", t);
                        number(line, ti.type);
                        snprintf(line, sizeof line, "aac_write.reopen.tag%d.title", t);
                        print_string(line, ag4_get_tag_field(f, atags[t], AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    }
                    number("aac_write.reopen.close", ag4_close(f));
                    (void)remove_file(ap);
                }
                {   /* a TTA file of one frame (step 11): "one_sample" of tools/check/tta_reference.py; a general field makes an APE tag there */
                    static const unsigned char tta_file[70] = {
                        0x54, 0x54, 0x41, 0x31, 0x01, 0x00, 0x02, 0x00, 0x10, 0x00, 0x40, 0x1f, 0x00, 0x00,
                        0x01, 0x00, 0x00, 0x00, 0x89, 0x45, 0xe5, 0x62, 0x28, 0x00, 0x00, 0x00, 0xcd, 0x58,
                        0xc2, 0x44, 0x0b, 0x30, 0x55, 0x7a, 0x9f, 0xc4, 0xe9, 0x13, 0x38, 0x5d, 0x82, 0xa7,
                        0xcc, 0xf1, 0x1b, 0x40, 0x65, 0x8a, 0xaf, 0xd4, 0xf9, 0x23, 0x48, 0x6d, 0x92, 0xb7,
                        0xdc, 0x06, 0x2b, 0x50, 0x75, 0x9a, 0xbf, 0xe4, 0x0e, 0x33, 0xb1, 0xe5, 0x94, 0x69};
                    char ap[700];
                    char abuf[64];
                    int64_t tta_tags[2] = {0, 0};
                    int32_t tta_count = 0;
                    int32_t aneeded = 0;
                    ag4_identity ti_id;
                    ag4_audio_properties tta_props;
                    ag4_tag_info ti;
                    snprintf(ap, sizeof ap, "%s" SEP "song.tta", dir);
                    (void)make_file_with(ap, (const char *)tta_file, sizeof tta_file);
                    f = NULL;
                    number("tta.open", ag4_open(ap, NULL, &f, NULL));
                    memset(&ti_id, 0, sizeof ti_id);
                    ti_id.struct_size = (int32_t)sizeof ti_id;
                    (void)ag4_get_identity(f, &ti_id, NULL);
                    number("tta.container", ti_id.container);
                    number("tta.codec", ti_id.codec);
                    memset(&tta_props, 0, sizeof tta_props);
                    tta_props.struct_size = (int32_t)sizeof tta_props;
                    (void)ag4_get_audio_properties(f, &tta_props, NULL);
                    number("tta.sample_rate", tta_props.sample_rate);
                    number("tta.samples", tta_props.samples);
                    number("tta.audio_end", tta_props.audio_end);
                    number("tta.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "TTA title", NULL));
                    number("tta.save", ag4_save_changes(f, NULL, NULL, NULL));
                    number("tta.close", ag4_close(f));
                    f = NULL;
                    number("tta.reopen", ag4_open(ap, NULL, &f, NULL));
                    (void)ag4_list_tags(f, tta_tags, 2, &tta_count, NULL);
                    number("tta.reopen.tags", tta_count);
                    memset(&ti, 0, sizeof ti);
                    ti.struct_size = (int32_t)sizeof ti;
                    (void)ag4_get_tag_info(f, tta_tags[0], &ti, NULL);
                    number("tta.reopen.type", ti.type);
                    print_string("tta.reopen.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    number("tta.reopen.close", ag4_close(f));
                    (void)remove_file(ap);
                }
                {   /* a Musepack file (step 12): "sv8_small" of tools/check/musepack_reference.py, with a gain value and a chapter; a general field makes an APE tag there */
                    static const unsigned char mpc_file[137] = {
                        0x4d, 0x50, 0x43, 0x4b, 0x53, 0x48, 0x0e, 0xb5, 0x66, 0x8e, 0xf6, 0x08, 0x86, 0x8d,
                        0x20, 0x00, 0x1a, 0x1b, 0x52, 0x47, 0x0c, 0x01, 0x4e, 0x8f, 0x59, 0xf5, 0x3c, 0x00,
                        0x60, 0xc1, 0x45, 0x49, 0x07, 0xa0, 0x01, 0x1e, 0x01, 0x53, 0x4f, 0x09, 0x80, 0x80,
                        0x80, 0x80, 0x80, 0x20, 0x41, 0x50, 0x17, 0x0b, 0x30, 0x55, 0x7a, 0x9f, 0xc4, 0xe9,
                        0x13, 0x38, 0x5d, 0x82, 0xa7, 0xcc, 0xf1, 0x1b, 0x40, 0x65, 0x8a, 0xaf, 0xd4, 0x53,
                        0x54, 0x0e, 0x01, 0x00, 0xdf, 0x09, 0x2e, 0x53, 0x78, 0x9d, 0xc2, 0xe7, 0x11, 0x43,
                        0x54, 0x33, 0x87, 0x68, 0x00, 0x00, 0x00, 0x00, 0xd0, 0x07, 0x00, 0x00, 0x12, 0x00,
                        0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x00, 0x00,
                        0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x69,
                        0x74, 0x6c, 0x65, 0x00, 0x50, 0x61, 0x72, 0x74, 0x53, 0x45, 0x03};
                    char ap[700];
                    char abuf[64];
                    int64_t mpc_tags[4] = {0, 0, 0, 0};
                    int32_t mpc_count = 0;
                    int32_t aneeded = 0;
                    int32_t mpc_i;
                    char mpc_key[32];
                    ag4_identity ti_id;
                    ag4_audio_properties mpc_props;
                    ag4_tag_info ti;
                    snprintf(ap, sizeof ap, "%s" SEP "song.mpc", dir);
                    (void)make_file_with(ap, (const char *)mpc_file, sizeof mpc_file);
                    f = NULL;
                    number("mpc.open", ag4_open(ap, NULL, &f, NULL));
                    memset(&ti_id, 0, sizeof ti_id);
                    ti_id.struct_size = (int32_t)sizeof ti_id;
                    (void)ag4_get_identity(f, &ti_id, NULL);
                    number("mpc.container", ti_id.container);
                    number("mpc.codec", ti_id.codec);
                    memset(&mpc_props, 0, sizeof mpc_props);
                    mpc_props.struct_size = (int32_t)sizeof mpc_props;
                    (void)ag4_get_audio_properties(f, &mpc_props, NULL);
                    number("mpc.sample_rate", mpc_props.sample_rate);
                    number("mpc.samples", mpc_props.samples);
                    number("mpc.audio_end", mpc_props.audio_end);
                    number("mpc.set_field", ag4_set_field(f, AG4_FIELD_TITLE, "Musepack title", NULL));
                    number("mpc.save", ag4_save_changes(f, NULL, NULL, NULL));
                    number("mpc.close", ag4_close(f));
                    f = NULL;
                    number("mpc.reopen", ag4_open(ap, NULL, &f, NULL));
                    (void)ag4_list_tags(f, mpc_tags, 4, &mpc_count, NULL);
                    number("mpc.reopen.tags", mpc_count);
                    for (mpc_i = 0; mpc_i < mpc_count && mpc_i < 4; ++mpc_i) {
                        memset(&ti, 0, sizeof ti);
                        ti.struct_size = (int32_t)sizeof ti;
                        (void)ag4_get_tag_info(f, mpc_tags[mpc_i], &ti, NULL);
                        snprintf(mpc_key, sizeof mpc_key, "mpc.reopen.type.%d", (int)mpc_i);
                        number(mpc_key, ti.type);
                    }
                    print_string("mpc.reopen.title", ag4_get_field(f, AG4_FIELD_TITLE, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    print_string("mpc.reopen.gain", ag4_get_field(f, AG4_FIELD_REPLAYGAIN_TRACK, abuf, (int32_t)sizeof abuf, &aneeded, NULL), abuf);
                    number("mpc.reopen.close", ag4_close(f));
                    (void)remove_file(ap);
                }
                {   /* the write path: a copy of the tagged file */
                    char saved[700];
                    snprintf(saved, sizeof saved, "%s" SEP "saved.mp3", dir);
                    walk_save(saved, bytes, 82 + 200 * 417);
                    (void)remove_file(saved);
                }
                (void)remove_file(tagged);
                free(bytes);
            }
            (void)remove_file(song);
            (void)remove_file(zero);
            free(frames);
        }
        (void)remove_file(a);
        (void)remove_file(orphan);
        (void)remove_file(tmp);
        (void)remove_directory(dir);
    }

    {
        int k;
        int64_t sink = 0;
        cfg = NULL;
        (void)ag4_config_create(&cfg, NULL);
        for (k = 0; k < 20000; ++k) (void)ag4_config_get_int(cfg, AG4_OPT_ID3V2_VERSION, &sink, NULL);
        number("stack.balanced", ag4_abi_version() == 1 && sink == 3 && stdcall_leaves_the_stack_alone());
        (void)ag4_config_free(cfg);
    }
    number("done", 1);
    return 0;
}
