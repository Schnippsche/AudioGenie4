// SPDX-License-Identifier: LGPL-2.1-or-later
// Pictures (concept 9 and 10.2): the list, the information with the format and size detected from the head of the image, the strings and
// the bytes.  A linked picture is reported, never opened (concept 7.2).
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "images/image_info.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"
#include "session/ids.hpp"
#include "tags/values.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr uint64_t kFirstHead = 4096;           // the head of an image that holds its size in the usual case
constexpr uint64_t kReadAhead = 4096;           // read beyond what image_info asked for, so that one more read is enough
constexpr uint64_t kMaxHead = 1024 * 1024;      // a size behind this (a JPEG with a huge segment in front) stays unknown

const ag4::PictureInfo& picture_of(const ag4_file& f, int64_t id) {
    return f.model.pictures[ag4::lookup_id(f, id, ag4::IdEntry::What::Picture, "picture").picture_index];
}

ag4::StoredValue stored(const ag4::PictureInfo& p) {
    ag4::StoredValue v;
    v.payload = p.data;
    v.transform = p.transform;
    v.value_offset = p.value_offset;
    v.value_size = p.size;
    return v;
}

// The format and size of a picture: from the head of the image in the file, or from the decoded image where the stored bytes need a transform.
ag4::ImageInfo detect(const ag4_file& f, const ag4::PictureInfo& p) {
    if (p.linked) {
        ag4::ImageInfo link;
        link.format = ag4::ImageFormat::Link;
        return link;
    }
    const std::unique_ptr<ag4::ByteSource> src = ag4::reopen(f);
    const ag4::Limits limits = f.config.limits();
    if (p.transform != ag4::kTransformNone) return ag4::image_info(ag4::read_value(*src, stored(p), limits, limits.max_picture_size));
    std::vector<std::byte> head = ag4::read_chunk(*src, p.data.offset, static_cast<size_t>(std::min(p.data.length, kFirstHead))).data;
    ag4::ImageInfo info = ag4::image_info(head);
    if (info.needed > head.size() && info.needed <= p.data.length && info.needed <= kMaxHead) {
        head = ag4::read_chunk(*src, p.data.offset, static_cast<size_t>(std::min(p.data.length, info.needed + kReadAhead))).data;
        info = ag4::image_info(head);
    }
    return info;
}

int32_t to_int32(uint64_t v) { return v > static_cast<uint64_t>(INT32_MAX) ? INT32_MAX : static_cast<int32_t>(v); }

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_list_pictures(const ag4_file* file, int64_t* picture_ids, int32_t max, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        if (max < 0) throw ag4::Failure(AG4_INVALID_ARGUMENT, "max must not be negative");
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            *count = static_cast<int32_t>(f.model.pictures.size());
            if (!picture_ids) return AG4_OK;
            if (max < *count) return AG4_BUFFER_TOO_SMALL;
            for (size_t i = 0; i < f.model.pictures.size(); ++i) picture_ids[i] = static_cast<int64_t>(f.model.pictures[i].id);
            return AG4_OK;
        });
    });
}

ag4_status AG4_CALL ag4_get_picture_info(const ag4_file* file, int64_t picture_id, ag4_picture_info* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !out || out->struct_size < static_cast<int32_t>(sizeof(ag4_picture_info)))
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "file or out is null, or out->struct_size is too small");
        ag4::with_shared(*file, [&](const ag4_file& f) {
            const size_t index = ag4::lookup_id(f, picture_id, ag4::IdEntry::What::Picture, "picture").picture_index;
            const ag4::PictureInfo& p = f.model.pictures[index];
            const ag4::ImageInfo& image = f.image_infos[index].get([&] { return detect(f, p); });
            const int32_t size = out->struct_size;
            *out = ag4_picture_info{};
            out->struct_size = size;
            out->type = static_cast<int32_t>(p.type);
            out->image_format = static_cast<int32_t>(image.format);
            out->width = to_int32(image.width);
            out->height = to_int32(image.height);
            out->depth = to_int32(image.depth);
            out->linked = p.linked ? 1 : 0;
            out->tag_id = static_cast<int64_t>(p.tag_id);
            out->item_id = static_cast<int64_t>(p.item_id);
            out->size = p.linked ? 0 : static_cast<int64_t>(p.size);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_picture_string(const ag4_file* file, int64_t picture_id, int32_t which, char* buf, int32_t buf_size,
                                           int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::PictureInfo& p = picture_of(f, picture_id);
            switch (which) {
                case AG4_PICTURE_TEXT_MIME: return ag4::copy_out(p.mime, buf, buf_size, needed);
                case AG4_PICTURE_TEXT_DESCRIPTION: return ag4::copy_out(p.description, buf, buf_size, needed);
                case AG4_PICTURE_TEXT_LINK: {
                    if (!p.linked) return ag4::copy_out("", buf, buf_size, needed);
                    const ag4::Item& item = *ag4::lookup_id(f, static_cast<int64_t>(p.item_id), ag4::IdEntry::What::Item, "item").item;
                    return ag4::copy_out(item.texts.empty() ? std::string() : item.texts.front(), buf, buf_size, needed);
                }
                default: throw ag4::Failure(AG4_INVALID_ARGUMENT, "which is not one of AG4_PICTURE_TEXT_*");
            }
        });
    });
}

ag4_status AG4_CALL ag4_read_picture(const ag4_file* file, int64_t picture_id, const ag4_call_options* options, uint8_t* buf,
                                     int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !needed) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and needed must not be null");
        const ag4::CallContext context(options);   // checks struct_size
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            const ag4::PictureInfo& p = picture_of(f, picture_id);
            if (p.linked)
                throw ag4::Failure(AG4_LINK_REFUSED, "the picture is a link: its target is not read (AG4_PICTURE_TEXT_LINK gives it)");
            const ag4::Limits limits = f.config.limits();
            const std::unique_ptr<ag4::ByteSource> src = ag4::reopen(f);
            const std::vector<std::byte> bytes =
                ag4::read_value(*src, stored(p), limits, std::min<uint64_t>(limits.max_picture_size, static_cast<uint64_t>(INT32_MAX)));
            *needed = static_cast<int32_t>(bytes.size());
            if (!buf) return AG4_OK;
            if (buf_size < *needed) return AG4_BUFFER_TOO_SMALL;
            if (!bytes.empty()) std::memcpy(buf, bytes.data(), bytes.size());
            return AG4_OK;
        });
    });
}

}  // extern "C"
