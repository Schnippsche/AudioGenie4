// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The tags of the FileModel (concept 5.2 "Tags" and "Pictures"): every tag instance with its items, every picture of every tag, all with IDs
// that stay valid until the next successful save and are never used twice.  An item keeps the byte range of its raw form, so that M3 can write an unchanged item back
// byte-identically (concept 9); a large value keeps only its range (concept 5.2).

#include "core/enums.hpp"
#include "model/range.hpp"
#include "text/encoding.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag4 {

struct FileModel;

enum class ItemKind : uint8_t { Text, Url, Comment, Lyrics, Picture, Number, Binary, Chapter, Opaque };

// What has to be undone to get a value from its bytes in the file: the unsynchronisation (FF 00 -> FF) and the zlib compression of ID3v2, the
// base64 of a picture in a Vorbis comment field (METADATA_BLOCK_PICTURE, COVERART; RFC 4648 section 4, strict: text/base64.hpp), the page
// headers of Ogg inside a value that runs over several pages (M2.6g: the range in the file is the hull of the value's bytes; read_ogg_stream_bytes
// takes the headers and the pages of other streams out, before the other transforms).
enum ValueTransform : uint8_t { kTransformNone = 0, kTransformUnsync = 1, kTransformZlib = 2, kTransformBase64 = 4, kTransformOggPages = 8 };

struct Item {
    uint64_t id = 0;
    std::string key;                    // the frame ID, the APE key, the ID3v1 or Lyrics3 field name
    ItemKind kind = ItemKind::Opaque;
    ByteRange raw;                      // the item as it is stored: header and payload
    std::string description;            // COMM, USLT, TXXX, WXXX, APIC: the description (UTF-8)
    std::string language;               // COMM, USLT: three letters; ASF Metadata Library: the RFC 1766 id of the language list ("en-US")
    std::vector<std::string> texts;     // the values as UTF-8 (several where the tag allows a list)
    std::string mime;                   // APIC, PIC, GEOB: the MIME type (PIC: from its three-letter image format)
    std::vector<uint64_t> numbers;      // the numbers of the frame: PCNT {count}, POPM {rating, count}, CHAP {start ms, end ms, start
                                        // offset, end offset}, CTOC {flags}
    std::optional<ByteRange> payload;   // a value that is not copied (picture data, binary data): its bytes in the file
    uint8_t transform = kTransformNone;  // what reading the payload has to undo (ValueTransform bits)
    uint64_t value_offset = 0;          // with kTransformZlib or kTransformBase64: where the value begins in the decoded payload
                                        // (otherwise 0: the payload holds the value alone)
    uint64_t value_size = 0;            // the size of the value once the transform is undone
    Encoding encoding = Encoding::Latin1;
    bool encrypted = false;             // ID3v2: the frame is encrypted; its stored bytes say nothing about its content
    uint16_t stream = 0;                // ASF: the stream an attribute of the Metadata or Metadata Library Object is bound to (1 to 127); 0 = the whole file
    std::vector<Item> children;         // CHAP and CTOC: their subframes
};

struct TagInstance {
    uint64_t id = 0;
    TagType type = TagType::None;
    TagPosition position = TagPosition::Unknown;
    ByteRange range;
    uint8_t version_major = 0;
    uint8_t version_minor = 0;
    std::vector<Item> items;
    bool opus = false;                  // a Vorbis comment in an Opus stream (OpusTags), whose gain has names of its own
    bool damaged = false;               // the walk of the items ended early; the items read so far are kept
    std::optional<uint64_t> invalid_tail;   // ID3v2: damaged because bytes where a frame header should begin are no frame header: their file offset
                                            // (the frames before it were read; an old tool wrote filler text where the padding belongs)
    std::optional<uint64_t> padding_start;  // ID3v2: the file offset where the frames ended normally in front of the end of the tag
};

struct PictureInfo {
    uint64_t id = 0;
    uint64_t tag_id = 0;
    uint64_t item_id = 0;
    size_t tag_index = 0;               // the tag in FileModel::tags
    size_t item_index = 0;              // the item of that tag, counted depth-first (children after their parent)
    PictureType type = PictureType::Other;
    std::string mime;
    std::string description;
    ByteRange data;                     // the image in the file (empty for a linked picture); with kTransformZlib the compressed frame
                                        // data that hold it, with kTransformBase64 the base64 text of the Vorbis comment field
    uint8_t transform = kTransformNone;  // what reading the data has to undo (ValueTransform bits)
    uint64_t value_offset = 0;          // with kTransformZlib or kTransformBase64: where the image begins in the decoded data
    uint64_t size = 0;                  // the size of the image once the transform is undone
    bool linked = false;                // the MIME type "-->": the data are a reference, never opened at the analysis (concept 7.2)
};

// One counter from 1, in file order: each tag, then its items depth-first, then the next tag; the pictures after all tags.  Fills tag_id and
// item_id of the pictures from their indexes.
void assign_ids(FileModel& model);

// Adds `base` to every ID of the model, and to the IDs its pictures hold, so that a handle never uses an ID twice (concept 5.2).  Returns the largest ID afterwards (`base` for a model without one).
uint64_t shift_ids(FileModel& model, uint64_t base);

// Tags inside the file and not overlapping; items inside their tag, children inside their parent; every picture refers to a picture item of its
// tag, and its data lie inside that item (unless it is linked).
bool tags_consistent(const FileModel& model, uint64_t file_size);

}  // namespace ag4
