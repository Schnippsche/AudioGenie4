// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// The gain of an Opus stream (RFC 7845, 5.2.1): R128_TRACK_GAIN and R128_ALBUM_GAIN hold a whole number from -32768 to 32767 in 1/256 dB (Q7.8) that
// brings the sound to -23 LUFS.  The general fields give the ReplayGain, whose reference is -18 LUFS (ReplayGain 2.0): 5 dB more, as "-6.50 dB".
#include <optional>
#include <string>
#include <string_view>

namespace ag4 {

// The ReplayGain of a value of R128_*_GAIN; nothing for one that is no whole number of 16 bits.
std::optional<std::string> replaygain_of_r128(std::string_view value);
// The value of R128_*_GAIN nearest to a ReplayGain ("-6.50 dB", "+1.2", the unit may be left out); AG4_VALUE_NOT_REPRESENTABLE for a text that is no gain
// or one beyond 16 bits (-123.00 dB to 132.99 dB).
std::string r128_of_replaygain(std::string_view gain);

}  // namespace ag4
