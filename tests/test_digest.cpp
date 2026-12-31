// SPDX-License-Identifier: LGPL-2.1-or-later
// ag4_audio_digest (concept 8): the hash of exactly the bytes of the audio frames, which the test builder knows; the same with other tags or
// another header frame, another with one byte of the audio changed; the algorithm, the progress and the identity check.
#include "catch2/catch_amalgamated.hpp"

#include "digest/hashes.hpp"
#include "support/flac_builder.hpp"
#include "support/id3v2_builder.hpp"
#include "support/memory_io.hpp"
#include "support/mp4_builder.hpp"
#include "support/mpeg_builder.hpp"
#include "support/riff_builder.hpp"

#include <ag4/ag4.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace testsupport;
namespace mb = testsupport::mpegb;
namespace ib = id3v2_builder;
namespace rb = testsupport::riffb;
namespace fb = testsupport::flacb;
namespace m4 = testsupport::mp4b;
using Bytes = std::vector<std::byte>;

namespace {

struct Handle {
    ag4_file* file = nullptr;
    ~Handle() { ag4_close(file); }
};

struct Opened {
    MemoryStream stream;
    ag4_io io{};
    Handle h;
    explicit Opened(Bytes data, const ag4_config* config = nullptr) {
        stream.data = std::move(data);
        io = memory_io(stream, "mp3");
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        o.config = config;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    }
};

Bytes digest(const ag4_file* f, int32_t algorithm = AG4_DIGEST_MD5, const ag4_call_options* options = nullptr) {
    std::vector<uint8_t> out(64, 0);
    int32_t scheme = 0;
    REQUIRE(ag4_audio_digest(f, algorithm, options, out.data(), static_cast<int32_t>(out.size()), &scheme, nullptr) == AG4_OK);
    CHECK(scheme == AG4_DIGEST_SCHEME);
    const size_t size = algorithm == AG4_DIGEST_SHA256 ? 32 : 16;
    Bytes r;
    for (size_t i = 0; i < size; ++i) r.push_back(static_cast<std::byte>(out[i]));
    return r;
}

Bytes hash_of(ag4::DigestAlgorithm a, const Bytes& data) {
    const auto h = ag4::make_hasher(a);
    h->update(data);
    return h->finish();
}

const Bytes kAudio = mb::cbr(300, mb::FrameSpec{});

ag4_config* config_with(int32_t option, int64_t value) {
    ag4_config* c = nullptr;
    REQUIRE(ag4_config_create(&c, nullptr) == AG4_OK);
    REQUIRE(ag4_config_set_int(c, option, value, nullptr) == AG4_OK);
    return c;
}

}  // namespace

TEST_CASE("ag4_audio_digest: the hash of the audio frames, in every algorithm") {
    Opened o(mb::cat({ib::tag_bytes(3, 0, ib::frame("TIT2", ib::b({0, 'T'}), 0, 3), 100), kAudio, mb::id3v1()}));
    CHECK(digest(o.h.file, AG4_DIGEST_MD5) == hash_of(ag4::DigestAlgorithm::Md5, kAudio));
    CHECK(digest(o.h.file, AG4_DIGEST_SHA256) == hash_of(ag4::DigestAlgorithm::Sha256, kAudio));
    CHECK(digest(o.h.file, AG4_DIGEST_XXHASH3_128) == hash_of(ag4::DigestAlgorithm::XxHash3_128, kAudio));
}

TEST_CASE("ag4_audio_digest: tags and header frames do not change it, the audio does") {
    Opened plain(kAudio);
    const Bytes reference = digest(plain.h.file);
    // other tags around the same audio
    Opened tagged(mb::cat({ib::tag_bytes(4, 0, ib::frame("TIT2", ib::b({3, 'X', 'Y'})), 5000), kAudio, mb::id3v1()}));
    CHECK(digest(tagged.h.file) == reference);
    // two Xing headers that say different things: the header frame is not audio
    mb::XingSpec x1;
    x1.frames = 300;
    x1.bytes = static_cast<uint32_t>(417 + kAudio.size());
    mb::XingSpec x2 = x1;
    x2.quality = 77;
    x2.lame = true;
    Opened h1(mb::cat({mb::xing_frame(mb::FrameSpec{}, x1), kAudio}));
    Opened h2(mb::cat({mb::xing_frame(mb::FrameSpec{}, x2), kAudio}));
    CHECK(digest(h1.h.file) == reference);
    CHECK(digest(h2.h.file) == reference);
    // a last frame cut by the end of the file: the analysis estimates the end behind it, the digest takes the exact ranges (the walk), which
    // end with the last whole frame; the builder's 299 frames are the first 299 of its 300
    Bytes cut = kAudio;
    cut.resize(cut.size() - 100);
    Opened cut_file(cut);
    CHECK(digest(cut_file.h.file) == hash_of(ag4::DigestAlgorithm::Md5, mb::cbr(299, mb::FrameSpec{})));
    // one byte inside a frame
    Bytes changed = kAudio;
    changed[kAudio.size() / 2] ^= std::byte{0x01};
    Opened c(changed);
    CHECK(digest(c.h.file) != reference);
    // ExactFrameScan does not change it
    ag4_config* exact = config_with(AG4_OPT_EXACT_FRAME_SCAN, 1);
    Opened e(kAudio, exact);
    ag4_config_free(exact);
    CHECK(digest(e.h.file) == reference);
}

// An RF64 or BW64 file whose ds64 carries the real RIFF size (the first pass builds the file, the second writes its size into ds64).
static rb::Bytes rf64_file(rb::Form form, const rb::Bytes& pcm, const std::vector<rb::Chunk>& extra = {}) {
    std::vector<rb::Chunk> chunks = {rb::ds64(0, pcm.size(), pcm.size() / 4), rb::fmt_pcm(2, 8000, 16), rb::data(pcm)};
    chunks.insert(chunks.end(), extra.begin(), extra.end());
    rb::Bytes f = rb::file(form, chunks);
    chunks[0] = rb::ds64(f.size() - 8, pcm.size(), pcm.size() / 4);
    return rb::file(form, chunks);
}

TEST_CASE("ag4_audio_digest: WAV, RF64 and AIFF hash the payload of data / SSND, and tags do not change it") {
    const Bytes pcm = rb::pcm_payload(1000, 2, 16);
    const Bytes expected = hash_of(ag4::DigestAlgorithm::Md5, pcm);   // the payload bytes alone, hashed by the test
    const Bytes plain = rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 8000, 16), rb::data(pcm)});
    Opened a(plain);
    CHECK(digest(a.h.file) == expected);
    const Bytes sha_expected = hash_of(ag4::DigestAlgorithm::Sha256, pcm);
    CHECK(digest(a.h.file, AG4_DIGEST_SHA256) == sha_expected);
    // INFO in front of and behind the data, an id3 chunk and an odd chunk: the digest stays
    Opened b(rb::file(rb::Form::Riff, {rb::list("INFO", {rb::zstr("INAM", "Title")}), rb::fmt_pcm(2, 8000, 16), rb::data(pcm),
                                       rb::list("INFO", {rb::zstr("IART", "Another artist, longer"), rb::zstr("ICMT", "odd")})}));
    CHECK(digest(b.h.file) == expected);
    Opened c(rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 8000, 16), rb::data(pcm), rb::list("INFO", {rb::zstr("INAM", "X")})}));
    CHECK(digest(c.h.file) == expected);
    // one byte of the payload changes it
    Bytes changed = pcm;
    changed[pcm.size() / 2] ^= std::byte{0x01};
    Opened d(rb::file(rb::Form::Riff, {rb::fmt_pcm(2, 8000, 16), rb::data(changed)}));
    CHECK(digest(d.h.file) != expected);
    // RIFX and RF64 / BW64: the same payload (the byte order of the headers does not matter, the payload is hashed as it is)
    Opened x(rb::file(rb::Form::Rifx, {rb::fmt_pcm(2, 8000, 16, 1, true), rb::data(pcm)}));
    CHECK(digest(x.h.file) == expected);
    Opened r(rf64_file(rb::Form::Rf64, pcm));
    CHECK(digest(r.h.file) == expected);
    // AIFF: the sound data behind the offset
    const Bytes sound = rb::pcm_payload(1000, 2, 16, true, true);
    const Bytes aiff_expected = hash_of(ag4::DigestAlgorithm::Md5, sound);
    Opened f(rb::file(rb::Form::Aiff, {rb::comm(2, 1000, 16, 8000), rb::ssnd(sound, 64, 0), rb::text("NAME", "Name")}));
    CHECK(digest(f.h.file) == aiff_expected);
    Opened g(rb::file(rb::Form::Aiff, {rb::text("NAME", "A much longer name"), rb::comm(2, 1000, 16, 8000), rb::ssnd(sound, 64, 0)}));
    CHECK(digest(g.h.file) == aiff_expected);
}

TEST_CASE("ag4_audio_digest: FLAC hashes the frames up to the exact end of the last one") {
    fb::StreamSpec spec;
    spec.total_samples = 10000;
    spec.block_size = 4096;   // three frames
    const fb::Audio a = fb::audio(spec);
    REQUIRE(a.frame_offsets.size() == 3);
    const Bytes expected = hash_of(ag4::DigestAlgorithm::Md5, a.frames);   // [first frame, end of the last frame), hashed by the test
    const fb::Block comment = fb::vorbis_comment("ag4", {"TITLE=Title"});
    Opened plain(fb::stream_of(a, {comment}));
    CHECK(digest(plain.h.file) == expected);
    CHECK(digest(plain.h.file, AG4_DIGEST_SHA256) == hash_of(ag4::DigestAlgorithm::Sha256, a.frames));
    // another Vorbis comment, padding: not part of the audio
    Opened other(fb::stream_of(a, {fb::vorbis_comment("another vendor, longer", {"TITLE=Other", "ARTIST=A", "ARTIST=B"}), fb::padding(777)}));
    CHECK(digest(other.h.file) == expected);
    Opened bare(fb::stream_of(a));
    CHECK(digest(bare.h.file) == expected);
    // 100 bytes behind the last frame are not audio: the end of the last frame is found exactly
    for (const std::byte fill : {std::byte{0x55}, std::byte{0}}) {
        Bytes longer = fb::stream_of(a, {comment});
        longer.insert(longer.end(), 100, fill);
        Opened o(longer);
        CHECK(digest(o.h.file) == expected);
    }
    // one byte inside the audio changes it
    fb::Audio changed = a;
    changed.frames[a.frame_offsets[1] + 20] ^= std::byte{0x01};
    Opened c(fb::stream_of(changed, {comment}));
    CHECK(digest(c.h.file) == hash_of(ag4::DigestAlgorithm::Md5, changed.frames));
    CHECK(digest(c.h.file) != expected);
}

TEST_CASE("ag4_audio_digest: MP4 hashes the samples of the audio tracks in sample order", "[mp4]") {
    // two AAC tracks whose chunks alternate in two mdats; the digest is track 2's samples, then track 9's (track ID order, M2.6c Decision 7)
    const auto spec_of = [](const m4::Part& tags, bool mdat_first) {
        m4::tracks::Aac a;
        a.track_id = 9;
        a.frames = 17;
        m4::tracks::Aac b;
        b.track_id = 2;
        b.frames = 11;
        b.config.channel_config = 1;
        b.channels = 1;
        m4::MovieSpec spec;
        spec.tracks = {m4::tracks::aac(a), m4::tracks::aac(b)};
        spec.interleave = true;
        spec.mdat_count = 2;
        spec.mdat_first = mdat_first;
        spec.moov_extra = tags;
        return spec;
    };
    // the hash of the samples, computed here from the ranges the builder laid out
    const auto expected_of = [](const m4::Built& built, ag4::DigestAlgorithm a) {
        Bytes samples;
        for (const uint32_t id : {2u, 9u})
            for (const m4::ManifestTrack& t : built.manifest.tracks)
                if (t.id == id)
                    for (const m4::Range& r : t.ranges)
                        samples.insert(samples.end(), built.bytes.begin() + static_cast<std::ptrdiff_t>(r.offset),
                                       built.bytes.begin() + static_cast<std::ptrdiff_t>(r.offset + r.size));
        return hash_of(a, samples);
    };
    const m4::Part title = m4::udta({m4::itunes_meta({m4::text_item(m4::cc("nam"), "Title")})});
    const m4::Built plain = m4::file_of(spec_of(title, false));
    const Bytes expected = expected_of(plain, ag4::DigestAlgorithm::Md5);
    Opened o(plain.bytes);
    CHECK(digest(o.h.file) == expected);
    CHECK(digest(o.h.file, AG4_DIGEST_SHA256) == expected_of(plain, ag4::DigestAlgorithm::Sha256));
    // other tags (the moov grows, every chunk moves) and the mdats in front of the moov: the same samples, the same digest
    const m4::Part more = m4::udta({m4::itunes_meta({m4::text_item(m4::cc("nam"), "A much longer title"), m4::text_item(m4::cc("ART"), "Artist")}, 3000)});
    for (const bool mdat_first : {false, true}) {
        const m4::Built other = m4::file_of(spec_of(more, mdat_first));
        Opened p(other.bytes);
        CHECK(digest(p.h.file) == expected);
    }
    // one byte of a sample changed: another digest
    Bytes changed = plain.bytes;
    changed[static_cast<size_t>(plain.manifest.tracks[1].ranges.front().offset) + 2] ^= std::byte{0x01};
    Opened c(changed);
    CHECK(digest(c.h.file) != expected);
    // an audio track whose data are in another file: no digest (Decision 14)
    m4::MovieSpec external = spec_of(title, false);
    external.tracks[0].data_self = false;
    Opened e(m4::file_of(external).bytes);
    std::vector<uint8_t> out(16, 0);
    int32_t scheme = 0;
    CHECK(ag4_audio_digest(e.h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, &scheme, nullptr) == AG4_UNSUPPORTED);
}

TEST_CASE("ag4_audio_digest: the algorithm of the configuration") {
    ag4_config* sha = config_with(AG4_OPT_DIGEST_ALGORITHM, AG4_DIGEST_SHA256);
    Opened o(kAudio, sha);
    ag4_config_free(sha);
    std::vector<uint8_t> out(32, 0);
    int32_t scheme = 0;
    REQUIRE(ag4_audio_digest(o.h.file, AG4_DIGEST_FROM_CONFIG, nullptr, out.data(), 32, &scheme, nullptr) == AG4_OK);   // the handle's
    CHECK(Bytes(reinterpret_cast<const std::byte*>(out.data()), reinterpret_cast<const std::byte*>(out.data()) + 32) ==
          hash_of(ag4::DigestAlgorithm::Sha256, kAudio));
    ag4_config* xxh = config_with(AG4_OPT_DIGEST_ALGORITHM, AG4_DIGEST_XXHASH3_128);
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.config = xxh;
    std::vector<uint8_t> small(16, 0);
    REQUIRE(ag4_audio_digest(o.h.file, AG4_DIGEST_FROM_CONFIG, &options, small.data(), 16, &scheme, nullptr) == AG4_OK);   // the call's
    ag4_config_free(xxh);
    CHECK(Bytes(reinterpret_cast<const std::byte*>(small.data()), reinterpret_cast<const std::byte*>(small.data()) + 16) ==
          hash_of(ag4::DigestAlgorithm::XxHash3_128, kAudio));
}

TEST_CASE("ag4_audio_digest: the arguments and the buffer") {
    Opened o(kAudio);
    std::vector<uint8_t> out(31, 0xAB);
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_SHA256, nullptr, out.data(), 31, nullptr, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(out == std::vector<uint8_t>(31, 0xAB));
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, nullptr, nullptr, 16, nullptr, nullptr) == AG4_BUFFER_TOO_SMALL);
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_XXHASH3_128 + 1, nullptr, out.data(), 31, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_audio_digest(o.h.file, -1, nullptr, out.data(), 31, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    CHECK(ag4_audio_digest(nullptr, AG4_DIGEST_MD5, nullptr, out.data(), 31, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
    ag4_call_options small{};
    small.struct_size = 4;
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, &small, out.data(), 31, nullptr, nullptr) == AG4_INVALID_ARGUMENT);
}

namespace {

struct Progress {
    int calls = 0;
    int cancel_at = -1;                 // the call that returns non-zero
    int64_t last_done = -1, last_total = -1;
    MemoryStream* change_at_first = nullptr;   // a stream to change in the first call
};

int32_t AG4_CALL on_progress(void* user, int64_t done, int64_t total) {
    auto* p = static_cast<Progress*>(user);
    ++p->calls;
    p->last_done = done;
    p->last_total = total;
    if (p->change_at_first && p->calls == 1) p->change_at_first->data[100] ^= std::byte{0x01};
    return p->calls == p->cancel_at ? 1 : 0;
}

}  // namespace

TEST_CASE("ag4_audio_digest: progress per block, cancellation, a file that changes while it is read") {
    ag4_config* small_blocks = config_with(AG4_OPT_COPY_BLOCK_SIZE, 4096);
    Opened o(kAudio, small_blocks);
    ag4_config_free(small_blocks);
    Progress p;
    ag4_call_options options{};
    options.struct_size = sizeof options;
    options.progress = &on_progress;
    options.user = &p;
    std::vector<uint8_t> out(16, 0);
    REQUIRE(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, &options, out.data(), 16, nullptr, nullptr) == AG4_OK);
    const int64_t blocks = (static_cast<int64_t>(kAudio.size()) + 4095) / 4096;
    CHECK(p.calls == blocks + 1);   // the start and every block
    CHECK(p.last_done == static_cast<int64_t>(kAudio.size()));
    CHECK(p.last_total == static_cast<int64_t>(kAudio.size()));

    Progress cancel;
    cancel.cancel_at = 3;
    options.user = &cancel;
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, &options, out.data(), 16, nullptr, nullptr) == AG4_CANCELLED);
    CHECK(cancel.calls == 3);

    Progress change;
    change.change_at_first = &o.stream;   // a byte of the head changes after the identity was checked
    options.user = &change;
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, &options, out.data(), 16, nullptr, nullptr) == AG4_FILE_CHANGED);
    int32_t state = 0;
    CHECK(ag4_get_state(o.h.file, &state) == AG4_OK);
    CHECK(state == AG4_STATE_INVALID);
}

TEST_CASE("ag4_audio_digest: a file that changed after the analysis") {
    Opened o(kAudio);
    o.stream.data.push_back(std::byte{0});
    std::vector<uint8_t> out(16, 0);
    CHECK(ag4_audio_digest(o.h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, nullptr, nullptr) == AG4_FILE_CHANGED);
}

TEST_CASE("ag4_audio_digest: the fixtures agree with the Python definition (tools/check/mpeg_reference.py --digest)") {
    // The values of the Python reference, which finds the audio range with its own walk and hashes it with hashlib.  Seven fixtures are the same
    // second of a sine tone that ffmpeg encoded, with no tags, ID3v1, ID3v2.3, ID3v2.4, a cover, with and without an Info frame: one digest.
    const std::string tone_md5 = "3c978929da91f5767d240856d048718f";
    const std::string tone_sha256 = "24a1ae38b020755d1e3a86b3b4e84179428a404c8639b3d90af82cfb7fe073b6";
    struct Expected {
        const char* name;
        std::string md5, sha256;
    };
    for (const Expected& e : {Expected{"tagged.mp3", tone_md5, tone_sha256}, Expected{"with_cover.mp3", tone_md5, tone_sha256},
                              Expected{"id3v1_only.mp3", tone_md5, tone_sha256}, Expected{"id3v23_comm.mp3", tone_md5, tone_sha256},
                              Expected{"id3v24_comm.mp3", tone_md5, tone_sha256}, Expected{"no_tags_cbr.mp3", tone_md5, tone_sha256},
                              Expected{"no_tags_xing.mp3", tone_md5, tone_sha256},
                              Expected{"mono_22k.mp3", "fc636f5882ecc225cc24085ea180e50d", "d93f15644efce8d9b060132f488c6c42a4561efe33644e83663300fa4c838f54"}}) {
        INFO(e.name);
        Handle h;
        REQUIRE(ag4_open((std::string(AG4_TEST_DATA_DIR) + "/mp3/" + e.name).c_str(), nullptr, &h.file, nullptr) == AG4_OK);
        auto hex = [](const Bytes& v) {
            std::string s;
            char buf[3];
            for (std::byte x : v) {
                std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>(x));
                s += buf;
            }
            return s;
        };
        CHECK(hex(digest(h.file, AG4_DIGEST_MD5)) == e.md5);
        CHECK(hex(digest(h.file, AG4_DIGEST_SHA256)) == e.sha256);
    }
}

namespace {

// Custom I/O that notes the thread of every read and fails every read from `fail_from` on (counted from the arm call).
struct WatchedStream {
    MemoryStream memory;
    std::mutex mutex;
    std::set<std::thread::id> threads;
    std::atomic<int> reads_since_arm{0};
    std::atomic<int> fail_from{-1};
    void arm(int from) {
        reads_since_arm = 0;
        fail_from = from;
    }
};

int32_t AG4_CALL watched_read(void* user, int64_t offset, uint8_t* buf, int32_t length) {
    auto* s = static_cast<WatchedStream*>(user);
    {
        const std::lock_guard<std::mutex> lock(s->mutex);
        s->threads.insert(std::this_thread::get_id());
    }
    const int n = s->reads_since_arm++;
    if (s->fail_from >= 0 && n >= s->fail_from) return AG4_IO_ERROR;
    return memory_read(&s->memory, offset, buf, length);
}

ag4_status AG4_CALL watched_size(void* user, int64_t* out) {
    return memory_size(&static_cast<WatchedStream*>(user)->memory, out);
}

struct ThreadOfProgress {
    std::set<std::thread::id> threads;
};

int32_t AG4_CALL note_progress_thread(void* user, int64_t, int64_t) {
    static_cast<ThreadOfProgress*>(user)->threads.insert(std::this_thread::get_id());
    return 0;
}

}  // namespace

TEST_CASE("ag4_audio_digest: the same digest for every block size, the callbacks on the calling thread") {
    // concept 4: the reads of custom I/O and the progress run on the thread that called the library
    WatchedStream s;
    s.memory.data = mb::cat({kAudio, mb::junk(3000), mb::id3v1()});
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &watched_size;
    io.read_at = &watched_read;
    io.extension_hint = "mp3";
    for (const int64_t block : {int64_t{4096}, int64_t{5000}, int64_t{65536}, int64_t{1} << 20}) {
        INFO(block);
        ag4_config* c = config_with(AG4_OPT_COPY_BLOCK_SIZE, block);
        ag4_call_options o{};
        o.struct_size = sizeof o;
        o.io = &io;
        o.config = c;
        Handle h;
        REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
        ag4_config_free(c);
        s.threads.clear();
        ThreadOfProgress progress;
        ag4_call_options call{};
        call.struct_size = sizeof call;
        call.progress = &note_progress_thread;
        call.user = &progress;
        for (const auto& [algorithm, a] : {std::pair{AG4_DIGEST_MD5, ag4::DigestAlgorithm::Md5}, std::pair{AG4_DIGEST_SHA256, ag4::DigestAlgorithm::Sha256},
                                           std::pair{AG4_DIGEST_XXHASH3_128, ag4::DigestAlgorithm::XxHash3_128}})
            CHECK(digest(h.file, algorithm, &call) == hash_of(a, kAudio));
        CHECK(s.threads == std::set<std::thread::id>{std::this_thread::get_id()});
        CHECK(progress.threads == std::set<std::thread::id>{std::this_thread::get_id()});
    }
}

TEST_CASE("ag4_audio_digest: a read that fails in the middle ends the call with its status") {
    WatchedStream s;
    s.memory.data = kAudio;
    ag4_io io{};
    io.struct_size = sizeof io;
    io.user = &s;
    io.size = &watched_size;
    io.read_at = &watched_read;
    io.extension_hint = "mp3";
    ag4_config* c = config_with(AG4_OPT_COPY_BLOCK_SIZE, 4096);
    ag4_call_options o{};
    o.struct_size = sizeof o;
    o.io = &io;
    o.config = c;
    Handle h;
    REQUIRE(ag4_open(nullptr, &o, &h.file, nullptr) == AG4_OK);
    ag4_config_free(c);
    std::vector<uint8_t> out(16, 0);
    for (const int from : {0, 3, 10, 25}) {   // the identity check, the first blocks, the middle
        INFO(from);
        s.arm(from);
        CHECK(ag4_audio_digest(h.file, AG4_DIGEST_MD5, nullptr, out.data(), 16, nullptr, nullptr) == AG4_IO_ERROR);
    }
    s.arm(-1);
    CHECK(digest(h.file) == hash_of(ag4::DigestAlgorithm::Md5, kAudio));   // the handle still works
}
