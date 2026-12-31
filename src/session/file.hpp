// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The handle object behind `ag4_file` (concept 4.2 and 4.3): the configuration, the identity and the FileModel of the analysis, and where
// the data come from for the reads after it.  M3 adds the EditSet and makes the model replaceable after a save.

#include "config/values.hpp"
#include "images/image_info.hpp"
#include "io/identity.hpp"
#include "model/model.hpp"
#include "session/edit_set.hpp"
#include "session/handle_state.hpp"
#include "session/ids.hpp"
#include "session/tag_edits.hpp"
#include "session/lazy.hpp"

#include <ag4/ag4.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace ag4 {

// Where a handle's data come from.  Custom I/O is used again for every reopen: the application keeps its callbacks and their `user` valid,
// and the stream unchanged, while the handle exists (a changed stream is caught by the identity check).
struct SourceSpec {
    std::string path;                 // UTF-8; empty with custom I/O
    std::optional<ag4_io> io;         // a copy of the application's structure (its extension_hint pointer is not kept)
    std::string extension_hint;       // from the path or from the custom I/O
};

}  // namespace ag4

struct ag4_file {
    ag4_file(ag4::ConfigValues config_, std::string path_, ag4::Identity identity_)
        : config(std::move(config_)), path(std::move(path_)), identity(std::move(identity_)) {}
    ag4_file(ag4::ConfigValues config_, std::string path_, ag4::Identity identity_, ag4::SourceSpec source_, ag4::FileModel model_)
        : config(std::move(config_)), path(std::move(path_)), identity(std::move(identity_)), source(std::move(source_)),
          model(std::move(model_)), image_infos(std::make_unique<ag4::Lazy<ag4::ImageInfo>[]>(model.pictures.size())) {}

    uint64_t take_id();   // the next unused ID of the handle
    uint64_t largest_model_id() const;   // the largest ID the model uses; an ID above it is provisional

    mutable ag4::HandleState access;      // the state word; mutable because entering a shared scope is allowed on a const handle
    ag4::ConfigValues config;             // the copy made when the handle was opened (concept 5.3); only ag4_set_tag_rules changes it, in the exclusive scope
    const std::string path;               // the path the file was opened with (UTF-8)
    ag4::Identity identity;               // recorded at the analysis (concept 4.4); replaced only by install_written_state
    const ag4::SourceSpec source;         // for the reads after the analysis
    ag4::FileModel model;                 // the result of the analysis; replaced only by install_written_state, inside the exclusive scope
    uint64_t id_base = 0;                 // the IDs of the model are id_base + 1 and up; the index is relative to it
    uint64_t next_id = 0;                 // the first ID nothing has used, set by the first use; provisional IDs of new tags and items come from it
    ag4::Lazy<ag4::AudioRanges> exact_ranges;        // computed on the first ag4_get_audio_ranges when the model's ranges are not exact
    ag4::Lazy<std::vector<ag4::IdEntry>> id_index;   // what the IDs of the model name, built on the first lookup
    std::unique_ptr<ag4::Lazy<ag4::ImageInfo>[]> image_infos;   // per picture of the model: its format and size, read on first use
    ag4::TagEdits tag_edits;              // the pending changes, of the general fields and per tag; exclusive scope only
    std::string save_messages;            // the warnings and infos of the last save, as ag4_get_save_messages gives them; set inside the exclusive scope
};

namespace ag4 {

// What ag4_open will call after the analysis (M2).
std::unique_ptr<ag4_file> new_file(ConfigValues config, std::string path, Identity identity);

// After a successful save: the handle holds the identity and the model of the written file.  The lazy members are reset (the exact audio ranges,
// the ID index), `image_infos` is sized for the pictures of the new model and the pending edits are cleared.  Only inside the exclusive scope
// (no reader can run then); IDs from before are not valid afterwards.
void install_written_state(ag4_file& file, Identity identity, FileModel model);

// The items that hold a picture after the changes per tag so far (P15, R4 of the plan 2026-12-24), each once, sorted: those of the model that are not removed (by
// their item, or with their tag), the added ones that are not withdrawn, the APIC frames and APE cover items written as bytes, and in a changed Vorbis comment
// the fields a reader takes for pictures.
std::vector<uint64_t> picture_items_after_changes(const ag4_file& file);

// Their number, file-wide as the reader counts them.
uint64_t pictures_after_changes(const ag4_file& file);

// Runs a reading operation under a shared scope.
template <class F>
decltype(auto) with_shared(const ag4_file& file, F&& fn) {
    auto scope = file.access.enter_shared();
    return std::forward<F>(fn)(file);
}

// Runs a changing operation under the exclusive scope; `fn(file, scope)` can run application callbacks through scope.callback(...).
template <class F>
decltype(auto) with_exclusive(ag4_file& file, F&& fn) {
    auto scope = file.access.enter_exclusive();
    return std::forward<F>(fn)(file, scope);
}

}  // namespace ag4
