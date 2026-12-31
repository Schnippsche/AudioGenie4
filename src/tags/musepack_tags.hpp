// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// What a Musepack stream itself says about its content, as tags that are only read (step 12, O1 and O2 of docs/formats/musepack.md): its gain
// values, and the chapters of stream version 8, whose packets hold an APE tag each.

#include "core/budget.hpp"
#include "core/enums.hpp"
#include "core/limits.hpp"
#include "formats/musepack.hpp"
#include "io/source.hpp"
#include "model/model.hpp"
#include "model/tags.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ag4 {

// The gain as text items with the keys of ReplayGain (REPLAYGAIN_TRACK_GAIN, _TRACK_PEAK, _ALBUM_GAIN, _ALBUM_PEAK); a value of 0 is not computed and has no item.
// `range`: where the stream has them; `at`: the offsets of the title gain, the title peak, the album gain and the album peak, 2 bytes each.
TagInstance musepack_gain_tag(const MpcGain& gain, unsigned stream_version, ByteRange range, const std::array<uint64_t, 4>& at, Budget& budget);

struct MusepackChapters {
    TagInstance tag;
    std::vector<PictureInfo> pictures;   // the covers of the chapters; tag_index is set by the caller
};

// The chapters of the packets CT, in the order of the file, at least one packet: an item of the kind Chapter each, with its title, its start and end in ms (the start
// of the next one, for the last the end of the sound) and the items of its APE tag as children.  A packet that cannot be read is left out, with a warning.
// Failure(LimitExceeded) beyond the limits.
MusepackChapters read_musepack_chapters(const ByteSource& src, std::span<const Sv8Packet> packets, const AudioProperties& audio, TextFallback fallback, const Limits& limits, Budget& budget,
                                        Diagnostics& diagnostics);

}  // namespace ag4
