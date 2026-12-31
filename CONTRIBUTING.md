# Contributing

Bug reports and pull requests are welcome. The code, its comments and the documentation are in English.

## Reporting a problem

Name the version or commit, the platform, the calls, and the status and message of the error object. For a problem with one file, the output of `ag4_get_diagnostics` helps. Please do not
attach copyrighted music; often the first and last few kilobytes are enough. Security problems: see [SECURITY.md](SECURITY.md).

## Working on the code

- Build and test as described in the [README](README.md#build). On Windows with WSL, `tools\build\check-all.bat -Quick` runs the whole suite on x64, x86 and Linux; without `-Quick` it adds the
  sanitizers, the callers of the C interface, the file system tests and the fuzz targets.
- The audio data are never changed. Anything that writes goes through the planner, the verifier and the executor (`src/write/`), see chapter 6 of the
  [concept](docs/concept/AudioGenie4-Concept.md).
- A format is implemented from its published specification first. The rules AG4 follows, and where real files differ, are in `docs/formats/`.
- Every bug fix comes with a test that fails without it. Checksums and bit layouts are tested against published values or an independent implementation, not against the library itself: the
  scripts in `tools/check/` are such implementations in Python, and the vectors in `tests/data/` come from them.
- The C interface is stable: numbers never change, structures only grow at their end. After a change of `include/ag4/ag4.h` run `py bindings/generate.py`.

## Names in comments and documents

Comments and documents name milestones, steps and rules by short labels (`M2.6h`, `step 8a`, `G3`, `D1`, "decided by the owner"). They come from the design notes of the development, which are
not part of this repository. The text next to a label says what the rule is; the label only ties places together that belong to the same rule.
