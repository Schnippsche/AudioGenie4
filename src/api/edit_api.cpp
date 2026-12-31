// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_set_field, ag4_remove_field, ag4_has_changes, ag4_discard_changes, ag4_save_changes and ag4_get_save_messages (concept 10.2, M3).
#include "abi/guard.hpp"
#include "abi/strings.hpp"
#include "core/utf8.hpp"
#include "io/native_vfs.hpp"
#include "session/analyze.hpp"
#include "session/call_context.hpp"
#include "session/file.hpp"
#include "tags/aiff_text_write.hpp"
#include "write/aac_plan.hpp"
#include "write/tta_plan.hpp"
#include "write/aiff_tag_plan.hpp"
#include "write/ape_audio_plan.hpp"
#include "write/executor.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/mp4_tag_plan.hpp"
#include "write/asf_tag_plan.hpp"
#include "write/ogg_tag_plan.hpp"
#include "write/mpeg_tag_plan.hpp"
#include "write/musepack_plan.hpp"
#include "write/resolve_fields.hpp"
#include "write/resolve_rules.hpp"
#include "write/verify_mp4.hpp"
#include "write/wav_plan.hpp"
#include "write/wav_tag_plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using ag4::Failure;

ag4::Field field_of(int32_t field) {
    if (field <= AG4_FIELD_NONE || field > AG4_FIELD_REPLAYGAIN_ALBUM)
        throw Failure(AG4_INVALID_ARGUMENT, "the field " + std::to_string(field) + " is not one of AG4_FIELD_*");
    return static_cast<ag4::Field>(field);
}

bool is_riff_wave(ag4::Container c) {
    return c == ag4::Container::Wav || c == ag4::Container::Rifx || c == ag4::Container::Rf64 || c == ag4::Container::Bw64;
}

// MPEG audio files, native FLAC files, WAV files (RIFF, RIFX, RF64, BW64), AIFF files, Monkey's Audio files, WavPack files, TTA files, Musepack files, raw AAC files, MP4 files, Ogg files and ASF files have a writer.
bool has_writer(const ag4_file& file) {
    const ag4::Container c = file.model.format.container;
    return c == ag4::Container::MpegAudio || c == ag4::Container::Flac || is_riff_wave(c) || c == ag4::Container::Aiff || ag4::is_ape_audio(c) || ag4::is_aac(c) || c == ag4::Container::Tta || c == ag4::Container::Musepack || c == ag4::Container::Mp4 || c == ag4::Container::Ogg || c == ag4::Container::Asf;
}

void require_writable(const ag4_file& file) {
    if (file.source.io) throw Failure(AG4_UNSUPPORTED, "a handle with custom I/O cannot be saved: the library never writes into the application's stream");
    if (!has_writer(file))
        throw Failure(AG4_UNSUPPORTED, "files of this type cannot be written (only MPEG audio files, '.mp3', FLAC files, '.flac', WAV files, '.wav', AIFF files, '.aiff', Monkey's Audio files, '.ape', WavPack files, '.wv', TTA files, '.tta', Musepack files, '.mpc', raw AAC files, '.aac', MP4 files, '.m4a', '.mp4', Ogg files, '.ogg', '.opus', and ASF files, '.wma', can)");
}

// A field by its name (config/field_map.hpp).
ag4::Field field_named(ag4::FieldNames& names, const char* name) {
    if (!name) throw Failure(AG4_INVALID_ARGUMENT, "name must not be null");
    ag4::check_field_name(name);
    return names.of(name);
}

// ag4_set_field and ag4_remove_field: a Write list without a tag makes the general fields read-only.
void require_field_writable(const ag4_file& file, ag4::Field field) {
    require_writable(file);
    if (!ag4::general_fields_writable(file.model.format.container, file.config, ag4::FieldView{&file.config.field_setup(), &file.tag_edits.names()}, field))
        throw Failure(AG4_UNSUPPORTED, "the rules of this handle write no general field in files of this type (the Write list names no tag)");
}

ag4::WritePlan plan_changes(const ag4_file& file, const ag4::ByteSource& src, const ag4::ConfigValues& config) {
    const ag4::Container c = file.model.format.container;
    if (ag4::ResolvedEdits(file.tag_edits).per_tag()) {   // only a container with a writer gets there: require_tag_writable
        // P15: the pictures after the changes, against the limit of the save (its options can lower the one the calls were checked with), before any planner;
        // a set of general fields alone is not counted, as before step 6 (also not one beside a picture added and removed again: review I1)
        const uint64_t pictures = ag4::pictures_after_changes(file);
        if (pictures > config.limits().max_pictures_per_file)
            throw Failure(AG4_LIMIT_EXCEEDED, "the file would hold " + std::to_string(pictures) + " pictures after the changes, above MaxPicturesPerFile (" +
                                                  std::to_string(config.limits().max_pictures_per_file) + ")");
    }
    // P1: the resolver runs here, with the save's configuration and the reopened source; the handle is not changed.  The general
    // fields and the changes per tag of every container go through its resolver and its planner per tag.
    if (!file.tag_edits.segments().empty() && ag4::written_by_rules(c, config, file.tag_edits)) return ag4::plan_by_rules(file.model, src, file.tag_edits, config, ag4::aiff_time_stamp(std::chrono::system_clock::now()));
    if (c == ag4::Container::Flac) return ag4::plan_flac_tags(file.model, src, ag4::resolve_flac(file.model, src, file.tag_edits, config), config);
    if (c == ag4::Container::MpegAudio) return ag4::plan_mpeg_tags(file.model, src, ag4::resolve_mpeg(file.model, src, file.tag_edits, config), config);
    if (is_riff_wave(c)) return ag4::plan_wav_tags(file.model, src, ag4::resolve_wav(file.model, src, file.tag_edits, config), config);
    // P2d: every new comment of COMT gets the time of the save, taken
    // once here (plan_save runs once per ag4_save_changes)
    if (c == ag4::Container::Aiff)
        return ag4::plan_aiff_tags(file.model, src, ag4::resolve_aiff(file.model, src, file.tag_edits, config), config, ag4::aiff_time_stamp(std::chrono::system_clock::now()));
    if (ag4::is_ape_audio(c)) return ag4::plan_ape_audio_tags(file.model, src, ag4::resolve_ape_audio(file.model, src, file.tag_edits, config), config);
    if (ag4::is_aac(c)) return ag4::plan_aac_tags(file.model, src, file.tag_edits, config);
    if (c == ag4::Container::Tta) return ag4::plan_tta_tags(file.model, src, file.tag_edits, config);
    if (c == ag4::Container::Musepack) return ag4::plan_musepack_tags(file.model, src, file.tag_edits, config);
    if (c == ag4::Container::Mp4) return ag4::plan_mp4_tags(file.model, src, file.tag_edits, config);
    if (c == ag4::Container::Ogg) return ag4::plan_ogg_tags(file.model, src, file.tag_edits, config);
    if (c == ag4::Container::Asf) return ag4::plan_asf_tags(file.model, src, file.tag_edits, config);
    throw Failure(AG4_INTERNAL, "a container without a planner");   // has_writer: every container with a writer has a route above
}

// Whether this set writes other bytes over the picture `added`.
bool bytes_over(const ag4::TagEdit& e, const ag4::ItemChange& added) {
    return std::any_of(e.changes.begin(), e.changes.end(), [&](const ag4::TagChange& change) {
        const auto* c = std::get_if<ag4::ItemChange>(&change);
        return c && c->op == ag4::ItemOp::SetBytes && c->target == added.target;
    });
}

ag4::WritePlan plan_save(const ag4_file& file, const ag4::ByteSource& src, const ag4::ConfigValues& config) {
    ag4::WritePlan plan = plan_changes(file, src, config);
    for (const ag4::TagEdit& e : file.tag_edits.tags())   // what the calls had to say about a picture that is written, once each
        if (!e.removed)
            for (const ag4::TagChange& change : e.changes)
                if (const auto* c = std::get_if<ag4::ItemChange>(&change); c && !c->withdrawn && !c->notes.empty() && !bytes_over(e, *c))
                    for (const std::string& note : c->notes)
                        if (std::find(plan.infos.begin(), plan.infos.end(), note) == plan.infos.end()) plan.infos.push_back(note);
    return plan;
}

void require_not_invalid(const ag4_file& file) {
    if (file.access.state() == ag4::FileState::Invalid) throw Failure(AG4_WRONG_STATE, "the handle is invalid: the file changed, or a save failed; only reading and close are left");
}

void check_value(const ag4_file& file, const char* value) {
    if (!value) throw Failure(AG4_INVALID_ARGUMENT, "value must not be null");
    const std::string utf8(value);
    if (utf8.size() > file.config.limits().max_tag_size)
        throw Failure(AG4_LIMIT_EXCEEDED, "the value of " + std::to_string(utf8.size()) + " bytes is above MaxTagSize");
    try {
        (void)ag4::utf8_to_utf16(utf8);
    } catch (const std::exception&) {
        throw Failure(AG4_INVALID_ARGUMENT, "the value is not valid UTF-8");
    }
}

void note_change(ag4_file& file) {
    if (file.access.state() == ag4::FileState::Analyzed) file.access.transition(ag4::FileState::Modified);
}

int32_t save_kind_value(ag4::SaveKind kind) {
    switch (kind) {
        case ag4::SaveKind::None: return AG4_SAVE_NONE;
        case ag4::SaveKind::InPlace: return AG4_SAVE_IN_PLACE;
        case ag4::SaveKind::Rebuild: return AG4_SAVE_REBUILD;
    }
    return AG4_SAVE_NONE;
}

std::string messages_text(const ag4::SaveReport& r) {
    std::string out;
    for (const std::string& w : r.warnings) out += "warning\t" + w + "\n";
    for (const std::string& i : r.infos) out += "info\t" + i + "\n";
    return out;
}

// The progress callback of the application runs through the scope's callback(), so that it may read the handle from the same thread
// (concept 4.2) while every other call on the handle, from any thread, still finds it busy.
struct ProgressRelay {
    ag4_progress_fn fn;
    void* user;
    ag4::HandleState::Exclusive* scope;
};

int32_t AG4_CALL relay_progress(void* user, int64_t done, int64_t total) {
    ProgressRelay& r = *static_cast<ProgressRelay*>(user);
    return r.scope->callback([&] { return r.fn(r.user, done, total); });
}

// The save of a handle in the exclusive scope.  The order matters for the state: everything that can fail without touching the file (the
// checks, the reopen, the plan) runs while the handle is Modified; then Saving; a failure of the executor puts the handle back to Modified
// (the file is as it was, the edits are kept) - except when the file is not the analyzed one, or an in-place write failed (the bytes were touched
// and written back; the identity no longer matches), which is Invalid.
ag4_status save(ag4_file& file, ag4::HandleState::Exclusive& scope, const ag4_call_options* options, ag4_save_report* report, ag4_error** err) {
    ProgressRelay relay{options ? options->progress : nullptr, options ? options->user : nullptr, &scope};
    ag4_call_options relayed{};
    if (options && options->progress && options->struct_size >= static_cast<int32_t>(sizeof(ag4_call_options))) {
        relayed = *options;
        relayed.progress = &relay_progress;
        relayed.user = &relay;
        options = &relayed;
    }
    ag4::CallContext context(options);   // checks struct_size
    require_not_invalid(file);
    if (file.tag_edits.empty()) {   // nothing to write; also true for a type without a writer
        if (report) *report = ag4_save_report{report->struct_size, AG4_SAVE_NONE, 0, 0, 0};
        file.save_messages.clear();
        return AG4_OK;
    }
    require_writable(file);
    const ag4::ConfigValues config = options && options->config ? context.config() : file.config;
    ag4::AudioRanges exact = ag4::exact_audio_ranges(file);   // a copy: install_written_state resets the lazy value
    const std::unique_ptr<ag4::ByteSource> src = ag4::reopen(file);
    if (exact.ranges.empty()) exact = ag4::ranges_to_protect(*src, file.model, file.config.limits());   // an MP4 file without sound: its media data
    const ag4::WritePlan plan = plan_save(file, *src, config);
    if (file.model.format.container == ag4::Container::Mp4) ag4::refuse_changed_audio(plan, exact);

    file.access.transition(ag4::FileState::Saving);
    ag4::FileModel model;
    ag4::Identity identity;
    ag4::SaveReport result;
    try {
        const std::unique_ptr<ag4::Vfs> vfs = ag4::make_native_vfs();
        result = ag4::execute_save(*vfs, file.path, file.identity, file.model, exact, plan, config, context, model, identity);
    } catch (const Failure& f) {
        const bool touched = plan.mode == ag4::PlanMode::InPlace && (f.status() == AG4_WRITE_FAILED || f.status() == AG4_VERIFICATION_FAILED);
        if (f.status() == AG4_FILE_CHANGED || touched) file.access.invalidate();
        else file.access.transition(ag4::FileState::Modified);
        throw;
    } catch (...) {
        file.access.transition(ag4::FileState::Modified);
        throw;
    }
    if (result.kind == ag4::SaveKind::None) {   // the file is the one analyzed: the model and its IDs stand; IDs given to changes are not used again
        file.tag_edits.clear();
    } else {
        ag4::install_written_state(file, std::move(identity), std::move(model));
    }
    file.access.transition(ag4::FileState::Analyzed);
    file.save_messages = messages_text(result);
    if (report) {
        report->strategy = save_kind_value(result.kind);
        report->bytes_written = static_cast<int64_t>(result.bytes_written);
        report->warning_count = static_cast<int32_t>(result.warnings.size());
        report->info_count = static_cast<int32_t>(result.infos.size());
    }
    if (result.warnings.empty()) return AG4_OK;
    return ag4::report_warnings(err, std::move(result.warnings));
}

}  // namespace

extern "C" {

ag4_status AG4_CALL ag4_set_field(ag4_file* file, int32_t field, const char* value_utf8, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_not_invalid(h);
            require_field_writable(h, f);
            check_value(h, value_utf8);
            h.tag_edits.set_field(f, value_utf8);   // the journal (P1)
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_remove_field(ag4_file* file, int32_t field, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        const ag4::Field f = field_of(field);
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_not_invalid(h);
            require_field_writable(h, f);
            h.tag_edits.remove_field(f);
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_set_named_field(ag4_file* file, const char* name_utf8, const char* value_utf8, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_not_invalid(h);
            const ag4::Field f = field_named(h.tag_edits.names(), name_utf8);
            require_field_writable(h, f);
            check_value(h, value_utf8);
            h.tag_edits.set_field(f, value_utf8);
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_remove_named_field(ag4_file* file, const char* name_utf8, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_not_invalid(h);
            const ag4::Field f = field_named(h.tag_edits.names(), name_utf8);
            require_field_writable(h, f);
            h.tag_edits.remove_field(f);
            note_change(h);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_has_changes(const ag4_file* file, int32_t* changed) {
    return ag4::guard(nullptr, [&]() -> ag4_status {
        if (!file || !changed) return AG4_INVALID_ARGUMENT;
        ag4::with_shared(*file, [&](const ag4_file& h) { *changed = h.tag_edits.empty() ? 0 : 1; });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_discard_changes(ag4_file* file, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        ag4::with_exclusive(*file, [&](ag4_file& h, auto&) {
            require_not_invalid(h);
            h.tag_edits.clear();
            if (h.access.state() == ag4::FileState::Modified) h.access.transition(ag4::FileState::Analyzed);
        });
        return AG4_OK;
    });
}

ag4_status AG4_CALL ag4_save_changes(ag4_file* file, const ag4_call_options* options, ag4_save_report* report, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        if (report && report->struct_size < static_cast<int32_t>(sizeof(ag4_save_report)))
            throw Failure(AG4_INVALID_ARGUMENT, "report->struct_size is too small");
        return ag4::with_exclusive(*file, [&](ag4_file& h, ag4::HandleState::Exclusive& scope) { return save(h, scope, options, report, err); });
    });
}

ag4_status AG4_CALL ag4_get_save_messages(const ag4_file* file, char* buf, int32_t buf_size, int32_t* needed, ag4_error** err) {
    return ag4::guard(err, [&]() -> ag4_status {
        if (!file) throw Failure(AG4_INVALID_ARGUMENT, "file must not be null");
        return ag4::with_shared(*file, [&](const ag4_file& h) { return ag4::copy_out(h.save_messages, buf, buf_size, needed); });
    });
}

}  // extern "C"
