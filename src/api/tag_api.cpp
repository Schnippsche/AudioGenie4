// SPDX-License-Identifier: LGPL-2.1-or-later
// Tags and native items (concept 9 and 10.2): lists, info structures, strings, texts, numbers, the value bytes, and text decoding.
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"
#include "session/ids.hpp"
#include "tags/values.hpp"
#include "text/encoding.hpp"

#include <ag4/ag4.h>

#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace ag4 {

namespace {

// The list protocol: *count is the number, ids == NULL a query, too small a buffer is refused and left untouched.
ag4_status list_out(const std::vector<int64_t>& ids, int64_t* out, int32_t max, int32_t* count) {
    if (max < 0) throw Failure(AG4_INVALID_ARGUMENT, "max must not be negative");
    if (ids.size() > static_cast<size_t>(INT32_MAX)) throw Failure(AG4_VALUE_TOO_LARGE, "too many entries");
    *count = static_cast<int32_t>(ids.size());
    if (!out) return AG4_OK;
    if (max < *count) return AG4_BUFFER_TOO_SMALL;
    std::copy(ids.begin(), ids.end(), out);
    return AG4_OK;
}

std::vector<int64_t> ids_of(const std::vector<Item>& items) {
    std::vector<int64_t> ids;
    for (const Item& i : items) ids.push_back(static_cast<int64_t>(i.id));
    return ids;
}

bool has_text(const Item& i) {
    return i.kind == ItemKind::Text || i.kind == ItemKind::Url || i.kind == ItemKind::Comment || i.kind == ItemKind::Lyrics || !i.texts.empty() ||
           !i.description.empty();
}

int64_t to_int64(uint64_t v) { return v > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX : static_cast<int64_t>(v); }

Encoding encoding_of(int32_t e) {
    if (e < AG4_ENCODING_LATIN1 || e > AG4_ENCODING_FALLBACK) throw Failure(AG4_INVALID_ARGUMENT, "the encoding is not one of AG4_ENCODING_*");
    return static_cast<Encoding>(e - 1);
}

}  // namespace
}  // namespace ag4

extern "C" {

ag4_status AG4_CALL ag4_list_tags(const ag4_file* file, int64_t* tag_ids, int32_t max, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            std::vector<int64_t> ids;
            for (const ag4::TagInstance& t : f.model.tags) ids.push_back(static_cast<int64_t>(t.id));
            return ag4::list_out(ids, tag_ids, max, count);
        });
    });
}

ag4_status AG4_CALL ag4_get_tag_info(const ag4_file* file, int64_t tag_id, ag4_tag_info* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !out || out->struct_size < static_cast<int32_t>(sizeof(ag4_tag_info)))
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "file or out is null, or out->struct_size is too small");
        ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::IdEntry& e = ag4::lookup_id(f, tag_id, ag4::IdEntry::What::Tag, "tag");
            const ag4::TagInstance& t = f.model.tags[e.tag_index];
            int32_t pictures = 0;
            for (const ag4::PictureInfo& p : f.model.pictures)
                if (p.tag_index == e.tag_index) ++pictures;
            const int32_t size = out->struct_size;
            *out = ag4_tag_info{};
            out->struct_size = size;
            out->type = static_cast<int32_t>(t.type);
            out->position = static_cast<int32_t>(t.position);
            out->version_major = t.version_major;
            out->version_minor = t.version_minor;
            out->damaged = t.damaged ? 1 : 0;
            out->item_count = static_cast<int32_t>(t.items.size());
            out->picture_count = pictures;
            out->offset = ag4::to_int64(t.range.offset);
            out->length = ag4::to_int64(t.range.length);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_list_items(const ag4_file* file, int64_t tag_id, int64_t* item_ids, int32_t max, int32_t* count, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::IdEntry& e = ag4::lookup_id(f, tag_id, ag4::IdEntry::What::Tag, "tag");
            return ag4::list_out(ag4::ids_of(f.model.tags[e.tag_index].items), item_ids, max, count);
        });
    });
}

ag4_status AG4_CALL ag4_list_child_items(const ag4_file* file, int64_t item_id, int64_t* item_ids, int32_t max, int32_t* count,
                                         ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !count) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and count must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::IdEntry& e = ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item");
            return ag4::list_out(ag4::ids_of(e.item->children), item_ids, max, count);
        });
    });
}

ag4_status AG4_CALL ag4_get_item_info(const ag4_file* file, int64_t item_id, ag4_item_info* out, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !out || out->struct_size < static_cast<int32_t>(sizeof(ag4_item_info)))
            throw ag4::Failure(AG4_INVALID_ARGUMENT, "file or out is null, or out->struct_size is too small");
        ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::IdEntry& e = ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item");
            const ag4::Item& i = *e.item;
            const int32_t size = out->struct_size;
            *out = ag4_item_info{};
            out->struct_size = size;
            out->kind = static_cast<int32_t>(i.kind) + 1;
            out->encoding = ag4::has_text(i) ? static_cast<int32_t>(i.encoding) + 1 : 0;
            out->transform = i.transform;
            out->text_count = static_cast<int32_t>(i.texts.size());
            out->number_count = static_cast<int32_t>(i.numbers.size());
            out->child_count = static_cast<int32_t>(i.children.size());
            out->value_type = i.payload ? AG4_VALUE_BYTES : AG4_VALUE_RAW;
            out->tag_id = static_cast<int64_t>(f.model.tags[e.tag_index].id);
            out->parent_id = static_cast<int64_t>(e.parent_id);
            out->raw_offset = ag4::to_int64(i.raw.offset);
            out->raw_length = ag4::to_int64(i.raw.length);
            out->value_size = i.payload ? ag4::to_int64(i.value_size) : ag4::to_int64(i.raw.length);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_item_string(const ag4_file* file, int64_t item_id, int32_t which, char* buf, int32_t buf_size, int32_t* needed,
                                        ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) {
            const ag4::Item& i = *ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item").item;
            switch (which) {
                case AG4_ITEM_KEY: return ag4::copy_out(i.key, buf, buf_size, needed);
                case AG4_ITEM_DESCRIPTION: return ag4::copy_out(i.description, buf, buf_size, needed);
                case AG4_ITEM_LANGUAGE: return ag4::copy_out(i.language, buf, buf_size, needed);
                case AG4_ITEM_MIME: return ag4::copy_out(i.mime, buf, buf_size, needed);
                default: throw ag4::Failure(AG4_INVALID_ARGUMENT, "which is not one of AG4_ITEM_KEY, _DESCRIPTION, _LANGUAGE, _MIME");
            }
        });
    });
}

ag4_status AG4_CALL ag4_get_item_text(const ag4_file* file, int64_t item_id, int32_t index, char* buf, int32_t buf_size, int32_t* needed,
                                      ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            const ag4::Item& i = *ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item").item;
            if (index < 0 || static_cast<size_t>(index) >= i.texts.size())   // no exception: the end of a loop over the texts
                return err ? ag4::report(err, AG4_NOT_FOUND, ("the item has " + std::to_string(i.texts.size()) + " texts").c_str()) : AG4_NOT_FOUND;
            return ag4::copy_out(i.texts[static_cast<size_t>(index)], buf, buf_size, needed);
        });
    });
}

ag4_status AG4_CALL ag4_get_item_number(const ag4_file* file, int64_t item_id, int32_t index, int64_t* value, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !value) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and value must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            const ag4::Item& i = *ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item").item;
            if (index < 0 || static_cast<size_t>(index) >= i.numbers.size())
                return err ? ag4::report(err, AG4_NOT_FOUND, ("the item has " + std::to_string(i.numbers.size()) + " numbers").c_str()) : AG4_NOT_FOUND;
            *value = ag4::to_int64(i.numbers[static_cast<size_t>(index)]);
            return AG4_OK;
        });
    });
}

ag4_status AG4_CALL ag4_read_item_value(const ag4_file* file, int64_t item_id, const ag4_call_options* options, uint8_t* buf, int32_t buf_size,
                                        int32_t* needed, int32_t* value_type, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !needed) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and needed must not be null");
        const ag4::CallContext context(options);   // checks struct_size
        return ag4::with_shared(*file, [&](const ag4_file& f) -> ag4_status {
            const ag4::IdEntry& entry = ag4::lookup_id(f, item_id, ag4::IdEntry::What::Item, "item");
            const ag4::Item& i = *entry.item;
            ag4::StoredValue v;
            if (i.payload) {
                v.payload = *i.payload;
                v.transform = i.transform;
                v.value_offset = i.value_offset;
                v.value_size = i.value_size;
            } else {
                v.payload = i.raw;   // the item as it is stored
                // an item of an Ogg comment packet may run over several pages (M2.6g): its raw range is the hull, the page headers are taken out
                if (f.model.format.container == ag4::Container::Ogg && f.model.tags[entry.tag_index].position == ag4::TagPosition::Inside)
                    v.transform = ag4::kTransformOggPages;
            }
            const ag4::Limits limits = f.config.limits();
            const std::unique_ptr<ag4::ByteSource> src = ag4::reopen(f);
            const std::vector<std::byte> bytes = ag4::read_value(*src, v, limits, static_cast<uint64_t>(INT32_MAX));
            *needed = static_cast<int32_t>(bytes.size());
            if (value_type) *value_type = i.payload ? AG4_VALUE_BYTES : AG4_VALUE_RAW;
            if (!buf) return AG4_OK;
            if (buf_size < *needed) return AG4_BUFFER_TOO_SMALL;
            if (!bytes.empty()) std::memcpy(buf, bytes.data(), bytes.size());
            return AG4_OK;
        });
    });
}

ag4_status AG4_CALL ag4_decode_text(const uint8_t* bytes, int32_t size, int32_t encoding, char* buf, int32_t buf_size, int32_t* needed,
                                    ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if ((!bytes && size != 0) || size < 0) throw ag4::Failure(AG4_INVALID_ARGUMENT, "bytes is null or size is negative");
        const ag4::Encoding e = ag4::encoding_of(encoding);
        const std::span<const std::byte> data(reinterpret_cast<const std::byte*>(bytes), static_cast<size_t>(size));
        const ag4::DecodedText text = ag4::decode_text(data, e, ag4::TextFallback::Windows1252);
        return ag4::copy_out(text.utf8, buf, buf_size, needed);
    });
}

}  // extern "C"
