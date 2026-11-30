This is Differential Docking, a tool for differential fuzz testing of protein docking simulators. The contributor of this project has a security background and limited knowledge in biology or chemistry.

When working on this project, follow these rules:
1. Do not stage, commit, or push unless explicitly told to.
2. Show diffs for any changed code, as well as clear and concise explanations.
3. Keep it simple.
4. Explain biology/chemistry concepts in plain terms when they come up; security analogies are welcome.
5. Never modify upstream sources in `dockers/*/` directly; apply patches from `build.sh`.
6. Adapters must be deterministic: fixed seed, and a thread count pinned for the whole campaign
   (not necessarily 1 — see the search-settings decision). Nondeterminism = false positives.
7. Ask before downloading or installing anything new.
8. When a design decision is made, record it in AGENTS.md (decisions) or STRUCTURE.md (layout).

## Design decisions (do not revisit without asking)
- Custom fuzzer inspired by AFL++, NOT afl-fuzz itself. AFL++ is not vendored.
- Feedback is output-based only (outcome tuples, score/RMSD buckets, stderr hashes), no code
  coverage: it saturates quickly in docking tools (mostly numeric code). No instrumented builds.
- Differential comparisons only within a category (protein-ligand vs protein-protein).
- Raw scores are only compared between related tools (Vina/QVina/gnina); otherwise compare poses.
- Search settings: Vina/QVina `--exhaustiveness 8 --cpu 8 --num_modes 1` (`EXHAUSTIVENESS`/`CPU`
  in `campaign.conf`, or `--exhaustiveness`/`--cpu` on `fuzz.sh`, read as `DD_*` by `lib.sh`);
  MEGADOCK `-r 24 -N 1`; FRODOCK `--bw 4`, no desolvation term, one cluster.
  - Exhaustiveness is the **number of independent searches from random starts**, not a quality
    dial (Vina `docs/source/faq.rst:70`), so at 1 each tool gets a single roll of the dice.
    Measured: at 1, Vina under-searched our own clean seed by 2.4 kcal/mol (-10.857 vs -13.23)
    and produced a 3.07 kcal/mol Vina/QVina gap on a valid molecule that collapses to 0.06 at 8
    — a false positive that consumed the entire `SCORE_DELTA=3.0` budget. At 8 the measured
    gap on valid molecules is <= 0.11 kcal/mol across the corpus. 8 is also upstream's own
    default and the level at which QVina's agreement with Vina (r=0.967) was measured.
  - `--cpu 8` keeps the cost at ~12s instead of ~49s, since the 8 searches run in parallel.
    Verified deterministic (2 tools x 3 inputs x 2 runs: identical scores and pose bytes).
    Keep `CPU <= EXHAUSTIVENESS` or Vina warns on stderr every run.
  - `OMP_NUM_THREADS` stays 1 regardless: MEGADOCK/FRODOCK threaded reductions are not
    guaranteed reproducible, and only the Vina family has a `--cpu` we can pin.
  - Escalating exhaustiveness inside the fuzz loop (run low, re-run high when flagged) was
    considered and rejected for the loop: low exhaustiveness causes false *negatives* too (two
    tools that both under-search agree closely, and search error can cancel a real divergence),
    so it is a false-positive filter only, and at `--cpu 8` it buys too little to justify the
    complexity. Use it at triage instead: `DD_EXHAUSTIVENESS=32 scripts/triage.sh <finding>`.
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
- Plausibility (`diff-dock-plausibility.c`) does two separate jobs:
  - **Gates the oracle.** Crash/timeout/reject/`noverify` are reported whatever the input was;
    score/RMSD divergence is reported only for a possible molecule, since an impossible one has
    no correct score to disagree about. This gate is always on, in both modes.
  - **Gates the mutator**, by default: an impossible mutant is re-mutated rather than docked,
    because it costs a full docking run and can only yield findings the gate discards. Roughly
    half of all mutants are impossible, so this is a large throughput win, and it keeps the
    queue inside the valid region where it compounds.
  - `-a` turns the mutator gate off for parser and memory-safety hunting, where impossible
    input is the whole point. Set per campaign via `ALLOW_IMPLAUSIBLE` in `campaign.conf`:
    on for protein-protein (both divergence oracles are off there, so valid molecules would
    leave it with almost nothing to report), off for protein-ligand.
  - `noverify` can only fire under `-a`, since it needs an impossible input.
  - Thresholds are set outside what real chemistry reaches, so a legitimate input cannot trip
    them: 0.7 A min separation (shortest real bond is H-H at 0.74 A), 2.2 A bonding distance
    (longest common single bonds ~2.05-2.14 A), 9999.999 A coordinate limit (PDB's own
    8-char field), 200 A span, 5000 atoms (bounds the O(n^2) geometry pass; our seeds are
    40 and 558 atoms).
  - Known limits, acceptable for this corpus: a lone metal ion would look `stranded-atom`,
    metal coordination bonds reach 2.4 A, and the ROOT/BRANCH check applies to ligand PDBQT
    only (a rigid receptor PDBQT has no torsion tree). Only the mutated ligand is checked.
  - `diff-dock` warns if a *seed* is implausible, since that means the check is too strict.
- Coverage instrumentation was considered as an alternative and rejected: the dockers validate
  syntax, not physics, so an impossible molecule reaches the deepest numeric code and coverage
  would *reward* it (`out/test-pp/.../crash-frodock`: an `inf` coordinate, which MEGADOCK
  docked to completion). Coverage answers "what to keep" (feedback), not "what is a bug"
  (oracle), and it also saturates in mostly-numeric code.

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
- Plausibility check is in and verified: all 4 seeds pass, and all 8 previously saved findings
  are flagged impossible across 6 distinct reasons.
- Metamorphic mode (score must not change under transformations that preserve the molecule,
  e.g. reformatting a number or rotating the ligand) is designed but **not implemented**.
  It needs no plausibility check, because a transformation of a valid seed stays valid.
- Patches: MEGADOCK `USE_GPU=0`. FRODOCK: two upstream buffer overflows fixed (`char sym[2]` in
  `Atomo.h`; 5-char atom names in `ResIni.cpp`), so FRODOCK runs with fortify on and still aborts on new overflows.
- No rDock adapter yet. Not yet built: gnina (needs CUDA, OpenBabel, libmolgrid).
  rDock reads SDF/MOL2, not PDBQT: its campaign setup (separate SDF campaign or a converter)
  must be decided first.
