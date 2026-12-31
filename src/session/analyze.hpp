// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The analysis behind ag4_open: the source (a path or the application's custom I/O), the probe, the reader of the format, and the identity
// of the file (concept 4.4), recorded from the bytes the analysis read anyway.  And the reopen that every later read goes through.

#include "config/values.hpp"
#include "io/source.hpp"
#include "session/file.hpp"

#include <ag4/ag4.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ag4 {

// `io` may be null (then `path_utf8` is opened).  Failure(InvalidArgument) for neither, Failure(InvalidArgument) for an ag4_io whose
// struct_size is too small.
SourceSpec make_source_spec(const char* path_utf8, const ag4_io* io);

// Opens the source, probes it and runs the reader of the format.  Failure(UnsupportedFormat) for a format without a reader (Ogg, ASF and the
// APE-style formats so far), and the failures of the reader.
std::unique_ptr<ag4_file> analyze(SourceSpec source, const ConfigValues& config);

// The probe and the reader of the format on `src`, as the analysis runs them (the executor of a save reads the written file with it).
// `source_is_cached`: `src` is a BlockCache already (ReaderOptions::source_is_cached).  Failure(UnsupportedFormat) and the failures of the reader.
FileModel read_model(const ByteSource& src, std::string_view extension_hint, const ConfigValues& config, bool source_is_cached);

// The exact audio ranges of `model`, read from `src` (the model's own if they are exact already), per container (concept 8).
AudioRanges compute_exact_audio_ranges(const ByteSource& src, const FileModel& model, const Limits& limits);

// The source of a handle opened again, its identity checked.  A file that changed (or is gone) gives Failure(FileChanged) and makes the
// handle Invalid (concept 4.4).
std::unique_ptr<ByteSource> reopen(const ag4_file& file);

// The exact audio ranges of a handle (concept 8): the model's if they are exact, else computed once through a reopen and kept.
const AudioRanges& exact_audio_ranges(const ag4_file& file);

}  // namespace ag4
