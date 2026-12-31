// SPDX-License-Identifier: LGPL-2.1-or-later
#include "config/options.hpp"

#include "core/limits.hpp"

#include <iterator>

namespace ag4 {
namespace {

constexpr Limits kL = Limits::defaults();
constexpr int64_t kU32Max = 4294967295LL;
constexpr int64_t kI32Max = 2147483647LL;
constexpr int64_t kTiB = 1099511627776LL;
constexpr int64_t kPaddingMax = 1073741824LL;  // 1 GiB

constexpr EnumName kLinkNames[] = {{AG4_LINKS_OFF, "Off"}, {AG4_LINKS_LOCAL_FILES, "LocalFiles"}, {AG4_LINKS_ANY, "Any"}};
constexpr EnumName kTextFallbackNames[] = {
    {AG4_TEXT_FALLBACK_WINDOWS1252, "Windows1252"}, {AG4_TEXT_FALLBACK_LATIN1, "Latin1"}, {AG4_TEXT_FALLBACK_UTF8_STRICT, "Utf8Strict"}};
constexpr EnumName kWriteNames[] = {
    {AG4_WRITE_AUTO, "Auto"}, {AG4_WRITE_ALWAYS_REBUILD, "AlwaysRebuild"}, {AG4_WRITE_IN_PLACE_ONLY, "InPlaceOnly"}};
constexpr EnumName kSecondaryNames[] = {
    {AG4_SECONDARY_SYNC_EXISTING, "SyncExisting"}, {AG4_SECONDARY_LEAVE, "Leave"}, {AG4_SECONDARY_REMOVE, "Remove"}};
constexpr EnumName kId3v2EncodingNames[] = {
    {AG4_ID3V2_LATIN1, "Latin1"}, {AG4_ID3V2_UTF16, "Utf16"}, {AG4_ID3V2_UTF16BE, "Utf16Be"}, {AG4_ID3V2_UTF8, "Utf8"}};
constexpr EnumName kVerifyNames[] = {{AG4_VERIFY_FULL, "Full"}, {AG4_VERIFY_STRUCTURE, "Structure"}};
// DigestAlgorithm::FromConfig (0) is a per-call value, not a configuration value, so it is not listed.
constexpr EnumName kDigestNames[] = {{AG4_DIGEST_MD5, "Md5"}, {AG4_DIGEST_SHA256, "Sha256"}, {AG4_DIGEST_XXHASH3_128, "XxHash3_128"}};
constexpr EnumName kLogNames[] = {
    {AG4_LOG_OFF, "Off"}, {AG4_LOG_ERROR, "Error"}, {AG4_LOG_WARNING, "Warning"}, {AG4_LOG_INFO, "Info"}, {AG4_LOG_DEBUG, "Debug"}};

constexpr OptionInfo int_option(int32_t id, const char* key, int64_t def, int64_t lo, int64_t hi) {
    return {id, key, OptionType::Int, def, lo, hi, {}};
}
constexpr OptionInfo bool_option(int32_t id, const char* key, bool def) {
    return {id, key, OptionType::Bool, def ? 1 : 0, 0, 1, {}};
}
template <size_t N>
constexpr OptionInfo enum_option(int32_t id, const char* key, int64_t def, const EnumName (&names)[N]) {
    return {id, key, OptionType::Enum, def, names[0].value, names[N - 1].value, std::span<const EnumName>(names)};
}
constexpr OptionInfo string_option(int32_t id, const char* key) {
    return {id, key, OptionType::String, 0, 0, kMaxStringOption, {}};
}

constexpr OptionInfo kOptions[] = {
    // work budgets and limits; the defaults come from Limits::defaults()
    int_option(AG4_OPT_MAX_TAG_SIZE, "MaxTagSize", static_cast<int64_t>(kL.max_tag_size), 1024, kU32Max),
    int_option(AG4_OPT_MAX_PICTURE_SIZE, "MaxPictureSize", static_cast<int64_t>(kL.max_picture_size), 1024, kU32Max),
    int_option(AG4_OPT_MAX_PICTURES_PER_FILE, "MaxPicturesPerFile", kL.max_pictures_per_file, 0, 1048576),
    int_option(AG4_OPT_MAX_TAGS_PER_FILE, "MaxTagsPerFile", kL.max_tags_per_file, 1, 1024),
    int_option(AG4_OPT_MAX_ITEMS_PER_TAG, "MaxItemsPerTag", kL.max_items_per_tag, 1, 16777216),
    int_option(AG4_OPT_MAX_DECOMPRESSED_PER_TAG, "MaxDecompressedPerTag", static_cast<int64_t>(kL.max_decompressed_per_tag), 1024, kU32Max),
    int_option(AG4_OPT_MAX_NESTING_DEPTH, "MaxNestingDepth", kL.max_nesting_depth, 1, 256),
    int_option(AG4_OPT_MAX_CHAPTER_NODES, "MaxChapterNodes", kL.max_chapter_nodes, 1, 1000000),
    int_option(AG4_OPT_MAX_MEMORY_PER_HANDLE, "MaxMemoryPerHandle", static_cast<int64_t>(kL.max_memory_per_handle), 1048576, kTiB),
    int_option(AG4_OPT_MAX_SCAN_WITHOUT_STRUCTURE, "MaxScanWithoutStructure", static_cast<int64_t>(kL.max_scan_without_structure), 1, kU32Max),
    int_option(AG4_OPT_MAX_SCAN_BYTES_PER_ANALYSIS, "MaxScanBytesPerAnalysis", static_cast<int64_t>(kL.max_scan_bytes_per_analysis), 1, kTiB),
    int_option(AG4_OPT_MAX_MP4_SAMPLE_RANGES, "MaxMp4SampleRanges", static_cast<int64_t>(kL.max_mp4_sample_ranges), 1, 1000000000),
    int_option(AG4_OPT_MAX_OGG_PAGES, "MaxOggPages", static_cast<int64_t>(kL.max_ogg_pages), 1, 1000000000),
    int_option(AG4_OPT_CANCEL_AFTER_MS, "CancelAfterMs", 0, 0, kI32Max),
    // links
    enum_option(AG4_OPT_LINKS, "Links", AG4_LINKS_OFF, kLinkNames),
    int_option(AG4_OPT_MAX_LINKED_FILE_SIZE, "MaxLinkedFileSize", static_cast<int64_t>(64 * Limits::kMiB), 0, kU32Max),
    string_option(AG4_OPT_LINK_BASE_DIRECTORY, "LinkBaseDirectory"),
    // reading
    enum_option(AG4_OPT_TEXT_FALLBACK, "TextFallback", AG4_TEXT_FALLBACK_WINDOWS1252, kTextFallbackNames),
    bool_option(AG4_OPT_EXACT_FRAME_SCAN, "ExactFrameScan", false),
    // writing
    enum_option(AG4_OPT_WRITE, "Write", AG4_WRITE_AUTO, kWriteNames),
    enum_option(AG4_OPT_SECONDARY_TAGS, "SecondaryTags", AG4_SECONDARY_SYNC_EXISTING, kSecondaryNames),
    int_option(AG4_OPT_ID3V2_VERSION, "Id3v2Version", 3, 3, 4),
    enum_option(AG4_OPT_ID3V2_ENCODING, "Id3v2Encoding", AG4_ID3V2_UTF16, kId3v2EncodingNames),
    int_option(AG4_OPT_PADDING_ID3V2, "PaddingId3v2", 4096, 0, kPaddingMax),
    int_option(AG4_OPT_PADDING_MP4, "PaddingMp4", 4096, 0, kPaddingMax),
    int_option(AG4_OPT_PADDING_FLAC, "PaddingFlac", 4096, 0, kPaddingMax),
    int_option(AG4_OPT_PADDING_ASF, "PaddingAsf", 4096, 0, kPaddingMax),
    int_option(AG4_OPT_PADDING_OPUS_TAGS, "PaddingOpusTags", 0, 0, kPaddingMax),
    int_option(AG4_OPT_MAX_PADDING, "MaxPadding", static_cast<int64_t>(16 * Limits::kMiB), 0, kPaddingMax),
    enum_option(AG4_OPT_VERIFY, "Verify", AG4_VERIFY_FULL, kVerifyNames),
    bool_option(AG4_OPT_SYNC_TO_DISK, "SyncToDisk", true),
    bool_option(AG4_OPT_KEEP_MODIFICATION_TIME, "KeepModificationTime", false),
    bool_option(AG4_OPT_ALLOW_BREAKING_HARD_LINKS, "AllowBreakingHardLinks", false),
    int_option(AG4_OPT_LOCK_TIMEOUT_MS, "LockTimeoutMs", 0, 0, kI32Max),
    bool_option(AG4_OPT_ALIGN_FOR_BLOCK_CLONING, "AlignForBlockCloning", false),
    int_option(AG4_OPT_PADDING_RIFF, "PaddingRiff", 4096, 0, kPaddingMax),
    // performance
    int_option(AG4_OPT_READ_BLOCK_SIZE, "ReadBlockSize", 16 * 1024, 512, 16777216),
    int_option(AG4_OPT_COPY_BLOCK_SIZE, "CopyBlockSize", static_cast<int64_t>(Limits::kMiB), 4096, 268435456),
    bool_option(AG4_OPT_USE_BLOCK_CLONING, "UseBlockCloning", false),
    int_option(AG4_OPT_BATCH_THREADS, "BatchThreads", 0, 0, 1024),
    // digest and logging
    enum_option(AG4_OPT_DIGEST_ALGORITHM, "DigestAlgorithm", AG4_DIGEST_MD5, kDigestNames),
    enum_option(AG4_OPT_LOG_LEVEL, "LogLevel", AG4_LOG_OFF, kLogNames),
    // the rules of the general fields
    string_option(AG4_OPT_TAGS_MP3_READ, "Mp3.Read"),
    string_option(AG4_OPT_TAGS_MP3_WRITE, "Mp3.Write"),
    string_option(AG4_OPT_TAGS_MP3_REMOVE, "Mp3.Remove"),
    string_option(AG4_OPT_TAGS_AAC_READ, "Aac.Read"),
    string_option(AG4_OPT_TAGS_AAC_WRITE, "Aac.Write"),
    string_option(AG4_OPT_TAGS_AAC_REMOVE, "Aac.Remove"),
    string_option(AG4_OPT_TAGS_APE_READ, "Ape.Read"),
    string_option(AG4_OPT_TAGS_APE_WRITE, "Ape.Write"),
    string_option(AG4_OPT_TAGS_APE_REMOVE, "Ape.Remove"),
    string_option(AG4_OPT_TAGS_WAVPACK_READ, "WavPack.Read"),
    string_option(AG4_OPT_TAGS_WAVPACK_WRITE, "WavPack.Write"),
    string_option(AG4_OPT_TAGS_WAVPACK_REMOVE, "WavPack.Remove"),
    string_option(AG4_OPT_TAGS_FLAC_READ, "Flac.Read"),
    string_option(AG4_OPT_TAGS_FLAC_WRITE, "Flac.Write"),
    string_option(AG4_OPT_TAGS_FLAC_REMOVE, "Flac.Remove"),
    string_option(AG4_OPT_TAGS_OGG_READ, "Ogg.Read"),
    string_option(AG4_OPT_TAGS_OGG_WRITE, "Ogg.Write"),
    string_option(AG4_OPT_TAGS_OGG_REMOVE, "Ogg.Remove"),
    string_option(AG4_OPT_TAGS_WAV_READ, "Wav.Read"),
    string_option(AG4_OPT_TAGS_WAV_WRITE, "Wav.Write"),
    string_option(AG4_OPT_TAGS_WAV_REMOVE, "Wav.Remove"),
    string_option(AG4_OPT_TAGS_AIFF_READ, "Aiff.Read"),
    string_option(AG4_OPT_TAGS_AIFF_WRITE, "Aiff.Write"),
    string_option(AG4_OPT_TAGS_AIFF_REMOVE, "Aiff.Remove"),
    string_option(AG4_OPT_TAGS_MP4_READ, "Mp4.Read"),
    string_option(AG4_OPT_TAGS_MP4_WRITE, "Mp4.Write"),
    string_option(AG4_OPT_TAGS_MP4_REMOVE, "Mp4.Remove"),
    string_option(AG4_OPT_TAGS_ASF_READ, "Asf.Read"),
    string_option(AG4_OPT_TAGS_ASF_WRITE, "Asf.Write"),
    string_option(AG4_OPT_TAGS_ASF_REMOVE, "Asf.Remove"),
    string_option(AG4_OPT_TAGS_TTA_READ, "Tta.Read"),
    string_option(AG4_OPT_TAGS_TTA_WRITE, "Tta.Write"),
    string_option(AG4_OPT_TAGS_TTA_REMOVE, "Tta.Remove"),
    string_option(AG4_OPT_TAGS_MUSEPACK_READ, "Musepack.Read"),
    string_option(AG4_OPT_TAGS_MUSEPACK_WRITE, "Musepack.Write"),
    string_option(AG4_OPT_TAGS_MUSEPACK_REMOVE, "Musepack.Remove"),
};

static_assert(std::size(kOptions) == kOptionCount);

}  // namespace

std::span<const OptionInfo> all_options() noexcept {
    return kOptions;
}

const OptionInfo* find_option(int32_t id) noexcept {
    for (const OptionInfo& o : kOptions)
        if (o.id == id) return &o;
    return nullptr;
}

const OptionInfo* find_option(std::string_view key) noexcept {
    for (const OptionInfo& o : kOptions)
        if (key == o.key) return &o;
    return nullptr;
}

size_t option_index(const OptionInfo& info) noexcept {
    return static_cast<size_t>(&info - kOptions);
}

const char* enum_name(const OptionInfo& info, int64_t v) noexcept {
    for (const EnumName& n : info.names)
        if (n.value == v) return n.name;
    return nullptr;
}

std::string check_value(const OptionInfo& info, int64_t v) {
    const std::string key = info.key;
    switch (info.type) {
        case OptionType::Int:
            if (v < info.min || v > info.max)
                return key + " must be in " + std::to_string(info.min) + ".." + std::to_string(info.max);
            return {};
        case OptionType::Bool:
            return (v == 0 || v == 1) ? std::string() : key + " must be 0 or 1";
        case OptionType::Enum:
            return enum_name(info, v) ? std::string() : key + " has no value " + std::to_string(v);
        case OptionType::String:
            return key + " is a string option";
    }
    return key + " has an unknown type";
}

}  // namespace ag4
