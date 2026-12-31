// SPDX-License-Identifier: LGPL-2.1-or-later
#include "catch2/catch_amalgamated.hpp"

#include <ag4/ag4.h>

TEST_CASE("capabilities: fills the structure for the caller's size") {
    ag4_capabilities_info caps{};
    caps.struct_size = sizeof caps;
    caps.flags = -1;
    REQUIRE(ag4_capabilities(&caps) == AG4_OK);
    CHECK(caps.struct_size == static_cast<int32_t>(sizeof caps));
    CHECK((caps.flags & ~(AG4_CAP_OFD_LOCKS | AG4_CAP_BLOCK_CLONING)) == 0);
    CHECK(caps.reserved == 0);
    // the readers that exist: MPEG audio, since M2.6a WAV, RF64, RIFX, AIFF and BW64, since M2.6b FLAC, since M2.6c MP4, since M2.6d ASF, since M2.6e
    // Monkey's Audio, since M2.6f WavPack, since M2.6g Ogg, since M2.6h AAC, since step 11 TTA (one bit each)
    CHECK(caps.formats == (AG4_CAP_FORMAT_MPEG_AUDIO | AG4_CAP_FORMAT_WAV | AG4_CAP_FORMAT_RF64 | AG4_CAP_FORMAT_RIFX | AG4_CAP_FORMAT_AIFF |
                           AG4_CAP_FORMAT_BW64 | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF | AG4_CAP_FORMAT_MONKEYS_AUDIO |
                           AG4_CAP_FORMAT_WAVPACK | AG4_CAP_FORMAT_OGG | AG4_CAP_FORMAT_AAC | AG4_CAP_FORMAT_TTA | AG4_CAP_FORMAT_MUSEPACK));
    CHECK(caps.formats == 32767);
    // the bits of the readers of M2.6a: distinct powers of two above the MPEG audio bit
    const int32_t bits[] = {AG4_CAP_FORMAT_WAV, AG4_CAP_FORMAT_RF64, AG4_CAP_FORMAT_RIFX, AG4_CAP_FORMAT_AIFF, AG4_CAP_FORMAT_BW64};
    CHECK(AG4_CAP_FORMAT_WAV == 2);
    CHECK(AG4_CAP_FORMAT_RF64 == 4);
    CHECK(AG4_CAP_FORMAT_RIFX == 8);
    CHECK(AG4_CAP_FORMAT_AIFF == 16);
    CHECK(AG4_CAP_FORMAT_BW64 == 32);
    int32_t seen = AG4_CAP_FORMAT_MPEG_AUDIO;
    for (const int32_t bit : bits) {
        CHECK(bit > AG4_CAP_FORMAT_MPEG_AUDIO);
        CHECK((bit & (bit - 1)) == 0);
        CHECK((seen & bit) == 0);
        seen |= bit;
    }
    for (const int32_t bit : bits) CHECK((caps.formats & bit) == bit);
    CHECK(caps.formats ==
          (seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF | AG4_CAP_FORMAT_MONKEYS_AUDIO | AG4_CAP_FORMAT_WAVPACK | AG4_CAP_FORMAT_OGG |
           AG4_CAP_FORMAT_AAC | AG4_CAP_FORMAT_TTA | AG4_CAP_FORMAT_MUSEPACK));
    // the bit of the FLAC reader of M2.6b: a power of two distinct from the others
    CHECK(AG4_CAP_FORMAT_FLAC == 64);
    CHECK((AG4_CAP_FORMAT_FLAC & (AG4_CAP_FORMAT_FLAC - 1)) == 0);
    CHECK((seen & AG4_CAP_FORMAT_FLAC) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_FLAC) == AG4_CAP_FORMAT_FLAC);
    // the bit of the MP4 reader of M2.6c: a power of two distinct from the others
    CHECK(AG4_CAP_FORMAT_MP4 == 128);
    CHECK((AG4_CAP_FORMAT_MP4 & (AG4_CAP_FORMAT_MP4 - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC) & AG4_CAP_FORMAT_MP4) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_MP4) == AG4_CAP_FORMAT_MP4);
    // the bit of the ASF reader of M2.6d: a power of two distinct from the others
    CHECK(AG4_CAP_FORMAT_ASF == 256);
    CHECK((AG4_CAP_FORMAT_ASF & (AG4_CAP_FORMAT_ASF - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4) & AG4_CAP_FORMAT_ASF) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_ASF) == AG4_CAP_FORMAT_ASF);
    // the bit of the Monkey's Audio reader of M2.6e: a power of two distinct from the others
    CHECK(AG4_CAP_FORMAT_MONKEYS_AUDIO == 512);
    CHECK((AG4_CAP_FORMAT_MONKEYS_AUDIO & (AG4_CAP_FORMAT_MONKEYS_AUDIO - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF) & AG4_CAP_FORMAT_MONKEYS_AUDIO) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_MONKEYS_AUDIO) == AG4_CAP_FORMAT_MONKEYS_AUDIO);
    // the bit of the WavPack reader of M2.6f: a power of two distinct from the others
    CHECK(AG4_CAP_FORMAT_WAVPACK == 1024);
    CHECK((AG4_CAP_FORMAT_WAVPACK & (AG4_CAP_FORMAT_WAVPACK - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF | AG4_CAP_FORMAT_MONKEYS_AUDIO) & AG4_CAP_FORMAT_WAVPACK) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_WAVPACK) == AG4_CAP_FORMAT_WAVPACK);
    // the bit of the Ogg reader of M2.6g: a power of two distinct from the others, reported since the reader exists (Task 5)
    CHECK(AG4_CAP_FORMAT_OGG == 2048);
    CHECK((AG4_CAP_FORMAT_OGG & (AG4_CAP_FORMAT_OGG - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF | AG4_CAP_FORMAT_MONKEYS_AUDIO | AG4_CAP_FORMAT_WAVPACK) &
           AG4_CAP_FORMAT_OGG) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_OGG) == AG4_CAP_FORMAT_OGG);
    // the bit of the AAC reader of M2.6h: a power of two distinct from the others, reported since the reader exists (Task 5)
    CHECK(AG4_CAP_FORMAT_AAC == 4096);
    CHECK((AG4_CAP_FORMAT_AAC & (AG4_CAP_FORMAT_AAC - 1)) == 0);
    CHECK(((seen | AG4_CAP_FORMAT_FLAC | AG4_CAP_FORMAT_MP4 | AG4_CAP_FORMAT_ASF | AG4_CAP_FORMAT_MONKEYS_AUDIO | AG4_CAP_FORMAT_WAVPACK |
            AG4_CAP_FORMAT_OGG) &
           AG4_CAP_FORMAT_AAC) == 0);
    CHECK((caps.formats & AG4_CAP_FORMAT_AAC) == AG4_CAP_FORMAT_AAC);
#if defined(__linux__)
    CHECK((caps.flags & AG4_CAP_OFD_LOCKS) != 0);
#else
    CHECK((caps.flags & AG4_CAP_OFD_LOCKS) == 0);
#endif
}

TEST_CASE("capabilities: invalid arguments are refused") {
    CHECK(ag4_capabilities(nullptr) == AG4_INVALID_ARGUMENT);
    ag4_capabilities_info caps{};
    caps.struct_size = 4;
    CHECK(ag4_capabilities(&caps) == AG4_INVALID_ARGUMENT);
}
