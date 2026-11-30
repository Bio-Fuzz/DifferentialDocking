This is Differential Docking, a tool for differential fuzz testing of protein docking simulators. The contributor of this project has a security background and limited knowledge in biology or chemistry.

When working on this project, follow these rules:
1. Do not stage, commit, or push unless explicitly told to.
2. Show diffs for any changed code, as well as clear and concise explanations.
3. Keep it simple.
4. Explain biology/chemistry concepts in plain terms when they come up; security analogies are welcome.
5. Never modify upstream sources in `dockers/*/` directly; apply patches from `build.sh`.
6. Adapters must be deterministic (fixed seed, 1 thread). Nondeterminism = false positives.
7. Ask before downloading or installing anything new.
8. When a design decision is made, record it in AGENTS.md (decisions) or STRUCTURE.md (layout).

## Design decisions (do not revisit without asking)
- Custom fuzzer inspired by AFL++, NOT afl-fuzz itself. AFL++ is not vendored.
- Feedback is output-based only (outcome tuples, score/RMSD buckets, stderr hashes), no code
  coverage: it saturates quickly in docking tools (mostly numeric code). No instrumented builds.
- Differential comparisons only within a category (protein-ligand vs protein-protein).
- Raw scores are only compared between related tools (Vina/QVina/gnina); otherwise compare poses.
- Adapters use a minimal search for throughput: Vina/QVina `--exhaustiveness 1 --num_modes 1`;
  MEGADOCK `-r 24 -N 1`; FRODOCK `--bw 4`, no desolvation term, one cluster.
- FRODOCK receptor maps are cached per receptor hash in `out/<campaign>/.work/cache/` (`$DD_CACHE`).
- Adapters keep docker progress logs out of stderr and forward only error lines, so stderr
  hashes stay stable. The fuzzer then normalizes digits, absolute paths, and quoted strings.
- All adapters run in parallel on one input; one input at a time per fuzzer instance.
  Use more cores by running several instances (different `-o` and `-s`).
- Seeds run twice at startup, and a difference is reported as nondeterminism.
- Pose RMSD matches atoms by file order; different atom counts mean "not comparable".
- Findings are deduplicated by signature (reason + the culprit's normalized stderr hash).
- Seeds must be accepted by every docker in the campaign (e.g. no macrocycle `G0`/`CG0` atoms:
  QVina 2.1 does not support them).

## Conventions
Priorities: throughput first, then ease of use. No Python in the fuzzing loop.
- **Fuzzer:** C11 with GNU extensions (`-std=gnu11`), built with the system `gcc` (13.x) via one `fuzzer/Makefile`.
  - Default flags: `-O2 -Wall -Wextra`. A `make debug` target adds `-O0 -g -fsanitize=address,undefined`.
  - libc/POSIX only; no third-party libraries.
- **Adapters and scripts:** bash 5, starting with `set -uo pipefail`.
  - Don't use `set -e` in adapters: a failing docker is a result to report, not a reason to stop.
  - Parse docker output with `grep`/`awk`/`sed`. The adapter overhead is negligible next to the docking runtime.
- **build.sh:** bash. Paths are relative to the script's own directory (`$(dirname "$0")`), never hardcoded absolute paths.

## Status
- Built by `build.sh`: fftw (`dockers/deps/`), MEGADOCK (CPU-only), FRODOCK, AutoDock-Vina
  (system Boost), rDock (system libpopt; run with `LD_LIBRARY_PATH=rDock/lib RBT_ROOT=rDock`).
  QVina uses the upstream prebuilt `qvina/bin/qvina2.1`.
- Adapters: vina, qvina, megadock, frodock. Fuzzer, `fuzz.sh`, and `triage.sh` work end to end.
- Patches: MEGADOCK `USE_GPU=0`. FRODOCK: two upstream buffer overflows fixed (`char sym[2]` in
  `Atomo.h`; 5-char atom names in `ResIni.cpp`), so FRODOCK runs with fortify on and still aborts on new overflows.
- No rDock adapter yet. Not yet built: gnina (needs CUDA, OpenBabel, libmolgrid).
  rDock reads SDF/MOL2, not PDBQT: its campaign setup (separate SDF campaign or a converter)
  must be decided first.
