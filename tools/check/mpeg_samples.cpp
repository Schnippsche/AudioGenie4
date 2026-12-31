// SPDX-License-Identifier: LGPL-2.1-or-later
// Writes the synthetic MPEG files of tests/support/mpeg_builder.hpp to a directory and a manifest, so that tools/check/mpeg_reference.py
// --selftest can decode them with FFmpeg and compare the packet count, the sample rate and the channels with what the builder meant.
//
// Usage: ag4_mpeg_samples <directory>      (the directory must exist)

#include "support/mpeg_builder.hpp"

#include <cstdio>
#include <fstream>
#include <string>

using namespace testsupport::mpegb;

namespace {

struct Sample {
    std::string name;
    Bytes data;
    size_t frames;
    unsigned sample_rate;
    int channels;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: ag4_mpeg_samples <directory>\n");
        return 2;
    }
    const std::string dir = argv[1];
    std::vector<Sample> samples;
    {
        FrameSpec s;
        samples.push_back({"mpeg1_l3_128_44100_stereo", cbr(60, s), 60, 44100, 2});
        s.sample_rate = 48000;
        samples.push_back({"mpeg1_l3_128_48000_stereo", cbr(60, s), 60, 48000, 2});
        s.sample_rate = 32000;
        samples.push_back({"mpeg1_l3_128_32000_stereo", cbr(60, s), 60, 32000, 2});
    }
    {
        FrameSpec s;
        s.kbps = 192;
        s.mode = 3;
        samples.push_back({"mpeg1_l3_192_44100_mono", cbr(40, s), 40, 44100, 1});
        s.mode = 1;
        s.crc = true;
        samples.push_back({"mpeg1_l3_192_44100_joint_crc", cbr(40, s), 40, 44100, 2});
    }
    {
        FrameSpec s;
        s.version = 2;
        s.kbps = 64;
        s.sample_rate = 22050;
        s.mode = 3;
        samples.push_back({"mpeg2_l3_64_22050_mono", cbr(50, s), 50, 22050, 1});
        s.version = 0;
        s.kbps = 32;
        s.sample_rate = 11025;
        samples.push_back({"mpeg25_l3_32_11025_mono", cbr(50, s), 50, 11025, 1});
    }
    {
        FrameSpec s;
        s.layer = 2;
        s.kbps = 192;
        samples.push_back({"mpeg1_l2_192_44100_stereo", cbr(50, s), 50, 44100, 2});
        s.layer = 1;
        s.kbps = 256;
        samples.push_back({"mpeg1_l1_256_44100_stereo", cbr(50, s), 50, 44100, 2});
    }
    {
        FrameSpec s;
        samples.push_back({"mpeg1_l3_vbr_44100_stereo", vbr({128, 160, 96, 192, 128, 64, 256, 128, 128, 320, 32, 128, 160, 96, 224, 128}, s), 16, 44100, 2});
    }
    {
        FrameSpec s;
        samples.push_back({"mpeg1_l3_128_with_id3v2_and_id3v1", cat({id3v2(3000), cbr(60, s), id3v1()}), 60, 44100, 2});
    }

    std::ofstream manifest(dir + "/manifest.txt");
    for (const Sample& s : samples) {
        std::ofstream out(dir + "/" + s.name + ".mp3", std::ios::binary);
        out.write(reinterpret_cast<const char*>(s.data.data()), static_cast<std::streamsize>(s.data.size()));
        manifest << s.name << ".mp3 " << s.frames << " " << s.sample_rate << " " << s.channels << "\n";
    }
    std::printf("%zu files\n", samples.size());
    return 0;
}
