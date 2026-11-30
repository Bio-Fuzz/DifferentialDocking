# Differential Docking

This file `STRUCTURE.md` contains the structural guidelines to building a tool that performs differential fuzz testing on various protein docking simulators.

```
dockers/                    > docker sources are fetched by build.sh, not committed
    versions.txt            > pinned name, category, url, commit (git) or sha256 (tarball)
    common.sh               > shared fetch / pin / patch / fftw helpers, sourced by build.sh
    build.log               > build output (not committed)
    patches/                > committed patches, applied by build.sh
        <docker>/*.patch
    deps/                   > shared dependency builds (fftw, boost, openbabel, ...) (not committed)
    protein-ligand/
        AutoDock-Vina/      > (not committed)
        gnina/              > (not committed)
        qvina/              > (not committed)
        rDock/              > (not committed)
        *others TBD*
        build.sh            > fetch, checkout pinned commit, patch, build
    protein-protein/
        MEGADOCK/           > (not committed)
        FRODOCK/            > (not committed)
        *others TBD*
        build.sh
    *others TBD*
adapters/                   > one wrapper per docker: fixed seed, pinned threads/search depth,
    lib.sh                    prints results in the common format (see below); lib.sh = shared helpers
    vina.sh
    qvina.sh
    gnina.sh
    rdock.sh
    megadock.sh
    frodock.sh
fuzzer/
    src/
        diff-dock.c         > main loop: pick input, mutate, run, evaluate
        diff-dock-init.c    > load config, corpus, set up output dirs
        diff-dock-mutate.c  > text-aware mutators (numbers, lines, bytes, splicing)
        diff-dock-run.c     > write input files, run each adapter (with timeout)
        diff-dock-parse.c   > parse adapter output into a result struct
        diff-dock-plausibility.c > is the input molecule physically possible? gates the
                              divergence oracles (see below)
        diff-dock-feedback.c> turn results into feature IDs (outcome tuple, buckets, stderr hashes)
        diff-dock-bitmap.c  > novelty map of feature IDs; "new feature" => keep input
        diff-dock-oracle.c  > decide if a divergence is a finding => save to out/<campaign>/findings/
        diff-dock-stats.c   > status output, stats file
    include/
        diff-dock.h
    Makefile
    README.md
corpus/                     > seed inputs, one campaign per category
    protein-ligand/         > fixed receptor + box, fuzzed ligand files
        campaign.conf       > receptor, config, seeds dir, dockers (name=adapter:group), thresholds
        receptor.pdbqt
        config.txt          > search box
        seeds/
    protein-protein/        > same layout (receptor.pdb)
out/                        > campaign output (not committed)
    <campaign>/
        queue/              > kept (interesting) inputs
        findings/           > inputs the oracle flagged, with per-docker results
        stats               > stats file
        .work/              > per-docker scratch dirs, current input, adapter caches
scripts/
    fuzz.sh                 > launch a campaign
    triage.sh               > re-run a finding, show per-docker diff
docs/                       > project notes and documentation
README.md
STRUCTURE.md
AGENTS.md
CLAUDE.md                   > imports AGENTS.md and STRUCTURE.md
```

## Fetching and building dockers

Each `build.sh` is idempotent and, for every entry in `versions.txt` in its category:
1. Clones the repo (or downloads the tarball and checks its sha256) if not present.
2. Checks out the pinned commit.
3. Applies `patches/<docker>/*.patch` (skipped if already applied).
4. Builds the binaries.

Every finding is tied to the exact versions in `versions.txt`.

## Fuzz input

One campaign = one category + one fixed receptor + one fixed config.
One fuzz input = one ligand file (protein-ligand) or one ligand protein file (protein-protein).
The receptor and config (search box, etc.) stay fixed for the whole campaign.

## Adapter interface

```
adapters/<docker>.sh <receptor> <ligand> <config> <workdir>
```

- `config`: per-campaign file (e.g. search box for protein-ligand); adapters may ignore it.
- `workdir`: empty scratch directory for this run; the adapter writes all files there.
- Exit code `0` = results printed (even if the docker failed). Non-zero = the adapter itself is broken.
- A docker killed by a signal (exit code > 128) is reported as `status=crash`.
- The fuzzer enforces the timeout: it runs each adapter in its own process group and kills the group,
  then records `status=timeout` itself.

## Common adapter output

Each adapter prints one `key=value` per line to stdout:

```
status=ok|parse_error|crash|timeout
score=<best score, tool units>
poses=<number of poses>
atoms=<atoms read from input>
pose=<path to best pose file>
```

stderr is kept separately and hashed (after normalization) as a feedback feature.

## Feedback vs. oracle

- **Feedback** (what inputs to keep): an input is interesting if it produces a feature not seen before:
  - per-docker outcome tuple, e.g. `(vina=ok, qvina=parse_error)`
  - bucketed score delta (only between related tools, e.g. Vina/QVina)
  - bucketed pose RMSD between dockers
  - normalized stderr message hashes
  - atom / pose count mismatches
- **Oracle** (what is a bug): crash, timeout, accept/reject mismatch, a docker reporting
  success for an impossible molecule, or divergence above a fixed threshold.

## Plausibility

The dockers validate syntax, not physics: they assume a preparation pipeline already did the
chemistry, so an impossible molecule parses fine and runs through all the numeric code.
`diff-dock-plausibility.c` decides whether an input could exist (finite coordinates in range,
no overlapping atoms, no atom stranded away from the rest, sane span, balanced PDBQT torsion
tree). It gates the oracle, not the mutator:

- crash / timeout / badscore / reject: reported either way. A parser must not crash on any
  input, possible or not, and that is where every bug so far has come from.
- `noverify-<docker>`: reported *because* the input is impossible and the docker still
  reported success — missing input validation, a silent wrong answer.
- score / RMSD divergence: reported only for a possible molecule. There is no correct score
  for a molecule that cannot exist, so a disagreement about one means nothing.

Every finding records `plausible=yes|no (<why>)`. By default an impossible mutant is re-mutated
rather than docked, since it costs a full run and can only produce findings the gate discards;
`-a` runs them anyway for parser hunting, set per campaign by `ALLOW_IMPLAUSIBLE` in
`campaign.conf`. `-V <file>` prints one file's verdict.
