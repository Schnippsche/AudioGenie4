// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// A small file of every format without a tag of its own (the Ogg streams have the comment they must have): what the tests of several formats start from.
#include "support/aac_builder.hpp"
#include "support/ape_builder.hpp"
#include "support/asf_vectors.hpp"
#include "support/flac_write_checks.hpp"
#include "support/mp4_vectors.hpp"
#include "support/ogg_vectors.hpp"
#include "support/riff_builder.hpp"
#include "support/tag_save.hpp"
#include "support/tta_vectors.hpp"
#include "support/musepack_vectors.hpp"
#include "support/wavpack_builder.hpp"

#include <ag4/ag4.h>

#include <stdexcept>
#include <string>

namespace plainfiles {

using tagsave::Bytes;
using tagsave::TagFile;

inline Bytes aac() { return testsupport::aacb::build(testsupport::aacb::Params{}).bytes; }
inline const Bytes& plain_mp4() {   // a movie without a tag
    for (const auto& [name, bytes] : testsupport::mp4v::vectors_8b().inputs) {
        const TagFile s(bytes, "probe.m4a");
        int32_t n = 0;
        if (ag4_list_tags(s.h.file, nullptr, 0, &n, nullptr) == AG4_OK && n == 0) return bytes;
    }
    throw std::runtime_error("no movie without a tag");
}
inline Bytes flac() { return flacwrite::flac_stream({testsupport::flacb::padding(300)}); }
inline Bytes wave() {
    namespace rb = testsupport::riffb;
    return rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 44100, 16), rb::cset(1252), rb::data(rb::pcm_payload(600, 2, 16))});
}
inline Bytes aiff() {
    namespace rb = testsupport::riffb;
    return rb::file(rb::Form::Aiff, {rb::comm(2, 600, 16, 44100), rb::ssnd(rb::pcm_payload(600, 2, 16, true, true))});
}
inline const Bytes& tta() { return testsupport::ttab::file("plain"); }
inline const Bytes& musepack() { return testsupport::mpcb::file("sv8"); }
inline const Bytes& musepack7() { return testsupport::mpcb::file("sv7"); }
inline Bytes monkeys() { return testsupport::apeb::build(testsupport::apeb::Spec{}).bytes; }
inline Bytes wavpack() { return testsupport::wvb::build(testsupport::wvb::Params{}).bytes; }
inline const Bytes& asf(const std::string& name) { return testsupport::asfv::vectors().inputs.at(name); }
inline const Bytes& ogg(const std::string& name) { return testsupport::oggv::vectors().inputs.at(name); }

}  // namespace plainfiles
