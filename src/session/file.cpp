// SPDX-License-Identifier: LGPL-2.1-or-later
#include "session/file.hpp"

#include "abi/guard.hpp"
#include "config/config.hpp"
#include "model/tags.hpp"
#include "session/ids.hpp"
#include "tags/ape.hpp"
#include "tags/vorbis_comment_write.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

uint64_t ag4_file::largest_model_id() const {
    return id_base + id_index.get([&] { return ag4::build_id_index(model, id_base); }).size() - 1;
}

uint64_t ag4_file::take_id() {
    if (next_id == 0) next_id = largest_model_id() + 1;
    return next_id++;
}

namespace ag4 {

std::unique_ptr<ag4_file> new_file(ConfigValues config, std::string path, Identity identity) {
    return std::make_unique<ag4_file>(std::move(config), std::move(path), std::move(identity));
}

namespace {

// A Lazy holds a mutex and an atomic and cannot be assigned: it is reset by building a new one in its place.  Safe only in the exclusive
// scope, where no reader holds a reference into it.
template <class T>
void reset_lazy(Lazy<T>& lazy) {
    std::destroy_at(&lazy);
    std::construct_at(&lazy);
}

}  // namespace

void install_written_state(ag4_file& file, Identity identity, FileModel model) {
    // Strong guarantee: the only step that can throw (the allocation) comes first; everything after it cannot fail, so a throw leaves the
    // old identity, model, image slots, lazy values and edits untouched.
    const uint64_t base = file.next_id ? file.next_id - 1 : file.id_base + build_id_index(file.model, file.id_base).size() - 1;
    const uint64_t largest = shift_ids(model, base);
    std::unique_ptr<Lazy<ImageInfo>[]> infos = std::make_unique<Lazy<ImageInfo>[]>(model.pictures.size());
    static_assert(std::is_nothrow_move_assignable_v<Identity> && std::is_nothrow_move_assignable_v<FileModel>);
    file.identity = std::move(identity);
    file.model = std::move(model);
    file.id_base = base;
    file.next_id = largest + 1;
    file.image_infos = std::move(infos);
    reset_lazy(file.exact_ranges);
    reset_lazy(file.id_index);
    file.tag_edits.clear();
}

std::vector<uint64_t> picture_items_after_changes(const ag4_file& file) {
    std::vector<uint64_t> items;
    const auto comment_pictures = [&](uint64_t tag_id) -> std::optional<std::vector<uint64_t>> {   // a changed Vorbis comment: a text can make a picture field, or end one
        const TagEdit* e = file.tag_edits.find(tag_id);
        const auto tag = std::find_if(file.model.tags.begin(), file.model.tags.end(), [&](const TagInstance& t) { return t.id == tag_id; });
        const bool comment = tag != file.model.tags.end() ? tag->type == TagType::VorbisComment : e && e->new_type == TagType::VorbisComment;
        if (!e || e->removed || !comment) return std::nullopt;
        try {
            return vorbis_picture_items(tag != file.model.tags.end() ? &*tag : nullptr, e->changes, file.config.limits());
        } catch (const Failure&) {
            return std::nullopt;   // changes that cannot be replayed are refused at the save
        }
    };
    for (const PictureInfo& p : file.model.pictures) {
        const TagEdit* e = file.tag_edits.find(p.tag_id);
        if ((e && e->removed) || file.tag_edits.item_removed(p.item_id) || file.tag_edits.item_removed(p.id)) continue;
        if (!comment_pictures(p.tag_id)) items.push_back(p.item_id);
    }
    for (const TagEdit& e : file.tag_edits.tags()) {
        if (e.removed) continue;
        const auto tag = std::find_if(file.model.tags.begin(), file.model.tags.end(), [&](const TagInstance& t) { return t.id == e.tag_id; });
        const TagType type = tag != file.model.tags.end() ? tag->type : e.new_type;
        const bool ape = type == TagType::Ape1 || type == TagType::Ape2;   // an APE item may have the key APIC, and is no picture then
        const bool is_asf = type == TagType::AsfExtended || type == TagType::AsfMetadata || type == TagType::AsfMetadataLibrary;
        // bytes over a cover name its item, which is counted once
        const char* const key = type == TagType::Mp4Ilst ? "covr" : type == TagType::Mp4Mdta ? "com.apple.quicktime.artwork" : type == TagType::Asset3gpp ? "thmb" : is_asf ? "WM/Picture" : "APIC";
        if (const auto fields = comment_pictures(e.tag_id)) items.insert(items.end(), fields->begin(), fields->end());
        for (const TagChange& change : e.changes)
            if (const auto* c = std::get_if<ItemChange>(&change); c && !file.tag_edits.item_removed(c->target))
                if ((c->op == ItemOp::AddPicture && !c->withdrawn) || (c->op == ItemOp::SetBytes && (ape ? ape_is_cover_key(c->key) : c->key == key))) items.push_back(c->target);
    }
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end(), [](uint64_t a, uint64_t b) { return a == b && a != 0; }), items.end());   // 0: a field without an ID, each one a picture
    return items;
}

uint64_t pictures_after_changes(const ag4_file& file) { return picture_items_after_changes(file).size(); }

}  // namespace ag4

extern "C" {

ag4_status AG4_CALL ag4_close(ag4_file* file) {
    return ag4::guard(nullptr, [&]() -> ag4_status {
        if (!file) return AG4_OK;
        file->access.begin_close();  // Failure(Busy) while another call runs, the handle stays valid then
        delete file;
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_state(const ag4_file* file, int32_t* state) {
    return ag4::guard(nullptr, [&]() -> ag4_status {
        if (!file || !state) return AG4_INVALID_ARGUMENT;
        *state = static_cast<int32_t>(file->access.state());
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_get_config(const ag4_file* file, ag4_config** copy, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !copy) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and copy must not be null");
        *copy = nullptr;
        ag4::with_shared(*file, [&](const ag4_file& f) {
            auto result = std::make_unique<ag4_config>();
            result->values = f.config;
            *copy = result.release();
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_set_tag_rules(ag4_file* file, const ag4_config* config, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file || !config) throw ag4::Failure(AG4_INVALID_ARGUMENT, "file and config must not be null");
        const ag4::ConfigValues rules = ag4::snapshot(*config);
        ag4::with_exclusive(*file, [&](ag4_file& f, auto&) { f.config.take_tag_rules(rules); });
        return AG4_OK;
    });
}

}  // extern "C"
