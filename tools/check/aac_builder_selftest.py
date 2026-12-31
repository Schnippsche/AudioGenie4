"""The check of the C++ AAC test builder (tests/support/aac_builder.hpp) against the independent Python reference, ffprobe and mutagen.

  python -I tools/check/aac_builder_selftest.py <export-dir>

The hidden test `[.aac-builder-export]` of tests/test_aac_builder.cpp writes every example as NAME.aac (ADTS) or NAME.adif (ADIF) and a NAME.json with
the values the builder expects.  tools/check/aac_reference.py (written from docs/formats/aac-sources.md alone) must agree with the sidecar in every
value; ffprobe and mutagen are compared only where they accept the file and only on the values they define (see the notes in the code).  The audio
payload is opaque filler, so a tool that decodes can refuse a file: that is a known limit (listed, not a failure).  A tool that is not installed is
skipped with a note.  Every difference that is not a listed tool limit is a FAIL.
"""
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("aac_reference", os.path.join(HERE, "aac_reference.py"))
ref = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ref)

EXTS = (".aac", ".adif")

# the builder's diagnostic categories -> a text the reference's diagnostics must contain
CATEGORIES = {
    "junk": "junk bytes",
    "fixed_header_change": "fixed header differs",
    "damaged": "damaged region",
    "cut_frame": "runs past the region",
    "id3v2_inside": "ID3v2 tag inside the stream",
    "pce_missing": "no PCE",
    "pce_multi_block": "raw data blocks in the first frame",
    "pce_truncated": "does not fit",
    "adif_bitrate_zero": "bit rate 0",
}

# Known differences, by file name: the reason is printed, the difference is not a FAIL.
# The reference looks for a chain of three frames at the first position behind the tags; a tag inside the first three frames breaks it, so the
# reference finds the first frame behind that tag.  The plan's rule asks for "an ADTS frame" at that position and a chain only in the bounded search;
# the builder follows the plan (reported to the owner as a disagreement between the plan and the reference).
KNOWN_REFERENCE = {}
PROFILE_NAMES = {0: "Main", 1: "LC", 2: "SSR", 3: "LTP"}


def ffprobe_packets(ffprobe, path):
    """(profile, rate, channels, [packet sizes]) from ffprobe, or None when it refuses the file."""
    res = ref.run([ffprobe, "-v", "quiet", "-show_entries", "packet=size:stream=profile,sample_rate,channels", "-of", "json", path])
    if res.returncode != 0 or not res.stdout.strip():
        return None
    try:
        j = json.loads(res.stdout)
        st = j["streams"][0]
    except (ValueError, KeyError, IndexError):
        return None
    return {"profile": st.get("profile"), "sample_rate": int(st.get("sample_rate", 0)), "channels": int(st.get("channels", 0)),
            "sizes": [int(p["size"]) for p in j.get("packets", [])]}


def tags_of(r, key):
    return [(t["kind"], t["offset"], t["size"], t.get("version", 0)) for t in r[key]]


def exp_tags(lst):
    return [(t["kind"], t["offset"], t["size"], t["version"]) for t in lst]


def tags_equal(want, got):
    """The reference gives no version for ID3v1 (the builder: 0)."""
    if len(want) != len(got):
        return False
    return all(w[:3] == g[:3] and (w[0] == "id3v1" or w[3] == g[3]) for w, g in zip(want, got))


def compare_reference(exp, a):
    bad = []

    def chk(what, want, got):
        if want != got:
            bad.append("%s: builder %r, reference %r" % (what, want, got))

    chk("file_size", exp["file_size"], a["file_size"])
    chk("container", exp["container"], a["container"])
    if a["container"] != exp["container"]:
        return bad
    chk("first_frame", exp["first_frame"], a.get("first_frame"))
    chk("audio_range", [exp["first_frame"], exp["audio_end"]], list(a.get("audio_range", ())))
    if not tags_equal(exp_tags(exp["tags_front"]), tags_of(a, "tags_start")):
        bad.append("tags_front: builder %r, reference %r" % (exp_tags(exp["tags_front"]), tags_of(a, "tags_start")))
    if not tags_equal(exp_tags(exp["tags_back"]), tags_of(a, "tags_end")):
        bad.append("tags_back: builder %r, reference %r" % (exp_tags(exp["tags_back"]), tags_of(a, "tags_end")))
    chk("profile", exp["profile"], a.get("profile"))
    chk("mpeg_version", exp["mpeg_version"], a.get("mpeg_version"))
    chk("sample_rate", exp["sample_rate"], a.get("sample_rate"))
    chk("channels", exp["channels"], a.get("channels"))
    chk("vbr", exp["vbr"], bool(a.get("vbr")))
    if exp["container"] == "adts":
        chk("frames", exp["frames"], a.get("frames"))
        chk("samples", exp["samples"], a.get("samples_exact"))
        chk("channel_config", exp["channel_config"], a.get("channel_config"))
        chk("crc", exp["crc"], a.get("crc"))
        chk("id3v2_inside", [(t["offset"], t["size"]) for t in exp["id3v2_inside"]], [(t["offset"], t["size"]) for t in a.get("id3v2_inside", [])])
        if exp["samples"] and abs(a["duration_exact"] - exp["samples"] / float(exp["sample_rate"])) > 1e-9:
            bad.append("duration_exact: builder %r, reference %r" % (exp["samples"] / float(exp["sample_rate"]), a["duration_exact"]))
    else:
        chk("copyright_id", exp["copyright_id"], a.get("copyright_id"))
        chk("bitstream_type", exp["bitstream_type"], a.get("bitstream_type"))
        chk("adif_bit_rate", exp["adif_bit_rate"], a.get("adif_bit_rate"))
        chk("pce_count", exp["pce_count"], len(a.get("pces", [])))
        chk("adif_header_size", exp["adif_header_size"], a.get("header_size"))
        chk("body_size", exp["body_size"], a.get("body_size"))
        want = exp["body_size"] * 8 / float(exp["adif_bit_rate"]) if exp["adif_bit_rate"] else None
        got = a.get("duration_estimate")
        if (want is None) != (got is None) or (want is not None and abs(want - got) > 1e-9):
            bad.append("duration_estimate: builder %r, reference %r" % (want, got))
    texts = [d[1] for d in a["diagnostics"]]
    for cat in exp["diagnostics"]:
        if not any(CATEGORIES[cat] in t for t in texts):
            bad.append("diagnostic %s (%r) missing (reference: %r)" % (cat, CATEGORIES[cat], texts))
    wanted = [CATEGORIES[c] for c in exp["diagnostics"]]
    for t in texts:
        if not any(w in t for w in wanted):
            bad.append("unexpected diagnostic %r" % (t,))
    return bad


def main(argv):
    if not argv or not os.path.isdir(argv[0]):
        print(__doc__)
        return 2
    directory = argv[0]
    ffprobe = ref.find_tool("ffprobe")
    try:
        import mutagen  # noqa: F401
        have_mutagen = True
    except Exception:
        have_mutagen = False
    names = sorted(f[:-5] for f in os.listdir(directory) if f.endswith(".json"))
    if not names:
        print("FAIL: no .json sidecars in %s" % directory)
        return 1
    fails = 0
    counts = {"ff_ok": 0, "ff_rej": 0, "ff_na": 0, "ff_rate0": 0, "mg_ok": 0, "mg_rej": 0, "mg_na": 0, "mg_cfg0": 0, "known": 0}
    ff_rejected, mg_rejected = [], []
    print("%-48s %-5s %-9s %-9s %s" % ("file", "ref", "ffprobe", "mutagen", "notes"))
    for name in names:
        path = next((os.path.join(directory, name + e) for e in EXTS if os.path.exists(os.path.join(directory, name + e))), None)
        with open(os.path.join(directory, name + ".json"), encoding="utf-8") as fh:
            exp = json.load(fh)
        with open(path, "rb") as fh:
            data = fh.read()
        a = ref.analyze(data)
        bad = compare_reference(exp, a)
        notes = []
        if name in KNOWN_REFERENCE:
            notes.append("known: " + KNOWN_REFERENCE[name] + (" (%d differences)" % len(bad) if bad else " (no difference any more)"))
            counts["known"] += 1
            bad = []
        ffs = mgs = "-"
        adts = exp["container"] == "adts"
        # clean = nothing that makes an independent tool see something else than the builder's stream
        clean = not exp["diagnostics"] and not exp["id3v2_inside"]
        # ffprobe: ADTS only (FFmpeg has no ADIF demuxer).  The payload is filler, so FFmpeg's decoder cannot start and reports the sample rate 0
        # (known limit, counted below); what the demuxer and parser define stays comparable: the profile, the channels of a header with a channel
        # configuration, and the size of every packet (= frame_length) where it sees the stream the builder wrote (no change of parameters, no cut).
        if ffprobe and adts:
            p = ffprobe_packets(ffprobe, path)
            if p is None:
                ffs = "reject"
                counts["ff_rej"] += 1
                ff_rejected.append(name)
            else:
                ffs = "ok"
                counts["ff_ok"] += 1
                if p["sample_rate"] == 0:
                    counts["ff_rate0"] += 1
                elif single_params and p["sample_rate"] != exp["sample_rate"]:
                    bad.append("ffprobe rate %s vs %s" % (p["sample_rate"], exp["sample_rate"]))
                # a concatenation of other parameters: FFmpeg's parser follows the changes, so the stream-level values are those of the last frames
                single_params = "fixed_header_change" not in exp["diagnostics"]
                if single_params and p["profile"] != PROFILE_NAMES[exp["profile"] - 1]:
                    bad.append("ffprobe profile %s vs %s" % (p["profile"], PROFILE_NAMES[exp["profile"] - 1]))
                if single_params and exp["channel_config"] != 0 and p["channels"] != exp["channels"]:
                    bad.append("ffprobe channels %s vs %s" % (p["channels"], exp["channels"]))
                same_stream = not (set(exp["diagnostics"]) - {"id3v2_inside", "junk"})
                if same_stream and p["sizes"] != exp["frame_lengths"]:
                    bad.append("ffprobe packet sizes differ (%d vs %d packets)" % (len(p["sizes"]), len(exp["frame_lengths"])))
        elif ffprobe:
            ffs = "n/a"
            counts["ff_na"] += 1
        # mutagen: rate and channels everywhere it accepts; the length (an estimate from the first 100 frames) where the frames all have one length
        if have_mutagen:
            m = ref.mutagen_info(path)
            if "error" in m:
                mgs = "reject"
                counts["mg_rej"] += 1
                mg_rejected.append("%s (%s)" % (name, m["error"]))
            else:
                mgs = "ok"
                counts["mg_ok"] += 1
                if m["sample_rate"] != exp["sample_rate"]:
                    bad.append("mutagen rate %s vs %s" % (m["sample_rate"], exp["sample_rate"]))
                if adts and exp["channel_config"] == 0:
                    # known limit: mutagen never reads the PCE of an ADTS stream (digest), the channels are 0
                    if m["channels"] != 0:
                        bad.append("mutagen channels %s, expected 0 for channel configuration 0" % m["channels"])
                    counts["mg_cfg0"] += 1
                elif m["channels"] != exp["channels"]:
                    bad.append("mutagen channels %s vs %s" % (m["channels"], exp["channels"]))
        status = "PASS" if not bad else "FAIL"
        if bad:
            fails += 1
        print("%-48s %-5s %-9s %-9s %s" % (name, status, ffs, mgs, "; ".join(bad + notes)))
    print("%d files; ffprobe: %s (accepted %d, rejected %d, ADIF not applicable %d), mutagen: %s (accepted %d, rejected %d)" % (
        len(names), "yes" if ffprobe else "SKIP (not on the PATH)", counts["ff_ok"], counts["ff_rej"], counts["ff_na"],
        "yes" if have_mutagen else "SKIP (not installed)", counts["mg_ok"], counts["mg_rej"]))
    print("known limit, ffprobe reports the sample rate 0 (its decoder cannot start on the filler payload): %d of %d ADTS files; mutagen reads no PCE of an ADTS stream: %d files with channel configuration 0 (channels 0)" % (
        counts["ff_rate0"], counts["ff_ok"], counts["mg_cfg0"]))
    if counts["known"]:
        print("known difference of the reference (see KNOWN_REFERENCE): %d file(s)" % counts["known"])
    if ff_rejected:
        print("known limit, ffprobe refuses (opaque filler / no usable header chain): %s" % ", ".join(ff_rejected))
    if mg_rejected:
        print("known limit, mutagen refuses: %s" % "; ".join(mg_rejected))
    print("RESULT: %s (%d of %d files differ)" % ("FAIL" if fails else "PASS", fails, len(names)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
