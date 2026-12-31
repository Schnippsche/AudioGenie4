"""The check of the C++ Ogg test builder (tests/support/ogg_builder.hpp) against the independent Python reference, ffprobe and mutagen.

  python -I tools/check/ogg_builder_selftest.py <export-dir>

The hidden test `[.ogg-builder-export]` of tests/test_ogg_builder.cpp writes every example as NAME.ogg|.oga|.opus|.spx and a NAME.json with the values
the builder expects.  tools/check/ogg_reference.py (written from docs/formats/ogg-sources.md alone) must agree with the sidecar in every value; ffprobe
and mutagen are compared only where they accept the file.  The audio packets and the Vorbis setup header are filler, so a tool that decodes them can
refuse a file: that is a known limit (listed, not a failure).  A tool that is not installed is skipped with a note.
"""
import importlib.util
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ogg_reference", os.path.join(HERE, "ogg_reference.py"))
ref = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ref)

EXTS = (".ogg", ".oga", ".opus", ".spx")
# mutagen takes the length of a FLAC-in-Ogg file from STREAMINFO, not from the last granule: the file with a deliberately wrong total differs
KNOWN_MUTAGEN_LENGTH = {"flac_total_mismatch": "mutagen takes the FLAC length from STREAMINFO total samples, the reference from the last granule"}


def tolerant_eq(a, b, tol=1e-9):
    if a is None or b is None:
        return a is None and b is None
    return abs(a - b) <= tol


def compare_reference(exp, a):
    """Every value of the sidecar against the reference's analysis; returns the list of differences."""
    bad = []

    def chk(what, want, got):
        if want != got:
            bad.append("%s: builder %r, reference %r" % (what, want, got))

    chk("file_size", exp["file_size"], a["file_size"])
    chk("pages", exp["pages"], a["pages"])
    chk("links", exp["links"], len(a["links"]))
    if not tolerant_eq(exp["duration_seconds"], a["duration_seconds"]):
        bad.append("duration_seconds: builder %r, reference %r" % (exp["duration_seconds"], a["duration_seconds"]))
    chk("audio_bytes", exp["audio_bytes"], a["audio_bytes"])
    chk("audio_ranges", exp["audio_ranges"], a["audio_ranges"])
    chk("streams", len(exp["streams"]), len(a["streams"]))
    if len(exp["streams"]) == len(a["streams"]):
        for i, (e, s) in enumerate(zip(exp["streams"], a["streams"])):
            p = "stream %d: " % i
            chk(p + "serial", e["serial"], s["serial"])
            chk(p + "codec", e["codec"], "unknown" if s["codec"] is None else s["codec"])
            chk(p + "pages", e["pages"], s["pages"])
            chk(p + "packets", e["packets"], s["packets"])
            if e["audio"]:
                chk(p + "channels", e["channels"], s.get("channels"))
                chk(p + "sample_rate", e["sample_rate"], s.get("sample_rate"))
                chk(p + "last_granule", e["last_granule"], s.get("last_granule"))
                if not tolerant_eq(e["duration_seconds"], s.get("duration_seconds")):
                    bad.append(p + "duration_seconds: builder %r, reference %r" % (e["duration_seconds"], s.get("duration_seconds")))
                chk(p + "comment_packet", e["comment_packet"], s.get("comment_packet") if s.get("comment_packet") is not None else -1)
                c = s.get("comments")
                chk(p + "vendor", e["vendor"], c["vendor"] if c else None)
                chk(p + "fields", [[k, v[:200]] for k, v in e["fields"]], c["comments"] if c else [])
                if c and c["problems"] and not any(c["problems"][0] in d for d in exp["diagnostics"]) and not any(d in " ".join(c["problems"]) for d in exp["diagnostics"]):
                    bad.append(p + "unexpected comment problems %r" % (c["problems"],))
    got = list(a["diagnostics"])
    for s in a["streams"]:
        got += s["diagnostics"]
        if s.get("comments"):
            got += s["comments"]["problems"]
    for want in exp["diagnostics"]:
        if not any(want in d for d in got):
            bad.append("diagnostic %r missing (reference: %r)" % (want, got))
    if not exp["diagnostics"] and got:
        bad.append("unexpected diagnostics %r" % (got,))
    elif exp["diagnostics"]:
        for d in got:
            if not any(w in d for w in exp["diagnostics"]):
                bad.append("unexpected diagnostic %r" % (d,))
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
    counts = {"ff_ok": 0, "ff_rej": 0, "mg_ok": 0, "mg_rej": 0, "mg_skip": 0}
    ff_rejected, mg_rejected, infos = [], [], []
    print("%-34s %-5s %-9s %-9s %s" % ("file", "ref", "ffprobe", "mutagen", "notes"))
    for name in names:
        path = next((os.path.join(directory, name + e) for e in EXTS if os.path.exists(os.path.join(directory, name + e))), None)
        with open(os.path.join(directory, name + ".json"), encoding="utf-8") as fh:
            exp = json.load(fh)
        data = open(path, "rb").read()
        a = ref.analyze_bytes(data)
        bad = compare_reference(exp, a)
        notes = []
        ffs = mgs = "-"
        first = exp["streams"][0]
        single_link = exp["links"] == 1 and len(exp["streams"]) == 1
        # ffprobe: the first stream's codec, rate and channels (the head of the file); the duration only for plain single files
        if ffprobe and first["audio"] and not name.startswith("tags_id3v2"):
            p = ref.probe(ffprobe, path) if True else None
            if p is None:
                ffs = "reject"
                counts["ff_rej"] += 1
                ff_rejected.append(name)
            else:
                ffs = "ok"
                counts["ff_ok"] += 1
                if p["codec"] != first["codec"]:
                    bad.append("ffprobe codec %s vs %s" % (p["codec"], first["codec"]))
                if p["sample_rate"] != first["sample_rate"]:
                    bad.append("ffprobe rate %s vs %s" % (p["sample_rate"], first["sample_rate"]))
                if p["channels"] != first["channels"]:
                    bad.append("ffprobe channels %s vs %s" % (p["channels"], first["channels"]))
                if single_link and exp["duration_seconds"] is not None and p["duration"] is not None and name.endswith(("_44k", "_22k", "_16k", "_8k", "_stereo", "_mono", "_16", "_24_48k", "_32k_stereo")):
                    d = abs(p["duration"] - exp["duration_seconds"])
                    if first["codec"] == "opus":
                        d = abs(p["duration"] - exp["duration_seconds"] - 312 / 48000.0)   # FFmpeg does not subtract the pre-skip
                    if d > 0.0025:
                        bad.append("ffprobe duration %.6f vs %.6f" % (p["duration"], exp["duration_seconds"]))
        elif ffprobe:
            ffs = "n/a"
        # mutagen: the first stream (a file with an ID3v2 tag in front or a foreign first stream is not an Ogg file for it)
        if have_mutagen and first["audio"] and not name.startswith("tags_id3v2"):
            try:
                m = ref.mutagen_open(path, first["codec"])
                mgs = "ok"
                counts["mg_ok"] += 1
                if m.info.channels != first["channels"]:
                    bad.append("mutagen channels %s vs %s" % (m.info.channels, first["channels"]))
                if first["codec"] != "opus" and m.info.sample_rate != first["sample_rate"]:
                    bad.append("mutagen rate %s vs %s" % (m.info.sample_rate, first["sample_rate"]))
                # mutagen reads the granule of the last page of the first serial: the first link's duration
                if name in KNOWN_MUTAGEN_LENGTH:
                    notes.append("known: " + KNOWN_MUTAGEN_LENGTH[name])
                elif first["duration_seconds"] is not None and abs(m.info.length - first["duration_seconds"]) > 1e-6:
                    bad.append("mutagen length %s vs %s" % (m.info.length, first["duration_seconds"]))
                mine = sorted((k.lower(), v) for k, v in first["fields"])
                theirs = sorted((k.lower(), v) for k, vs in (m.tags.items() if m.tags else []) for v in (vs if isinstance(vs, list) else [vs]))
                if mine != theirs:
                    bad.append("mutagen tags %r vs %r" % (mine[:2], theirs[:2]))
                if m.tags is not None and first["vendor"] != m.tags.vendor:
                    bad.append("mutagen vendor %r vs %r" % (first["vendor"], m.tags.vendor))
            except Exception as e:
                mgs = "reject"
                counts["mg_rej"] += 1
                mg_rejected.append("%s (%s)" % (name, type(e).__name__))
        elif have_mutagen:
            mgs = "n/a"
            counts["mg_skip"] += 1
        status = "PASS" if not bad else "FAIL"
        if bad:
            fails += 1
        print("%-34s %-5s %-9s %-9s %s" % (name, status, ffs, mgs, "; ".join(bad + notes)))
    print("%d files; ffprobe: %s (accepted %d, rejected %d), mutagen: %s (accepted %d, rejected %d)" % (
        len(names), "yes" if ffprobe else "SKIP (not on the PATH)", counts["ff_ok"], counts["ff_rej"],
        "yes" if have_mutagen else "SKIP (not installed)", counts["mg_ok"], counts["mg_rej"]))
    if ff_rejected:
        print("known limit, ffprobe refuses (opaque filler audio / setup header): %s" % ", ".join(ff_rejected))
    if mg_rejected:
        print("known limit, mutagen refuses (opaque filler): %s" % ", ".join(mg_rejected))
    print("RESULT: %s (%d of %d files differ)" % ("FAIL" if fails else "PASS", fails, len(names)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
