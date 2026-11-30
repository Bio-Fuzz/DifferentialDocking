# Differential Docking

Differential fuzz testing of protein docking tools. A docking tool predicts how a small molecule
(protein-ligand) or a second protein (protein-protein) binds to a target protein, the *receptor*.
We feed several tools the same mutated input and flag crashes, hangs, and disagreements.

Layout and design: [STRUCTURE.md](STRUCTURE.md). Rules and decisions: [AGENTS.md](AGENTS.md).

## Quick start

```sh
dockers/protein-protein/build.sh      # fftw, MEGADOCK, FRODOCK
dockers/protein-ligand/build.sh       # AutoDock-Vina, QVina
make -C fuzzer

scripts/fuzz.sh protein-protein       # MEGADOCK vs FRODOCK  -> out/protein-protein/
scripts/fuzz.sh protein-ligand        # Vina vs QVina        -> out/protein-ligand/
scripts/triage.sh out/protein-protein/findings/<id>   # re-run a finding
```

`scripts/fuzz.sh <category> [name] [diff-dock options]` reads `corpus/<category>/campaign.conf`.
Extra options go to the fuzzer, e.g. `-n 100` (stop after 100 executions) or `-s 2` (RNG seed).
Each campaign processes one input at a time, so run several instances with different names and seeds
to use more cores.

## Output

```
out/<name>/
    queue/      inputs that produced new behaviour (the corpus grows here)
    findings/   id:<n>,<reason>/  input, results.txt, each docker's stdout/stderr/pose
    stats       key=value counters, rewritten every few seconds
```

Finding reasons: `crash-<docker>`, `timeout-<docker>`, `reject-<dockers>` (some dockers accepted
the input, these rejected it), `badscore-<docker>` (NaN/inf score), `noverify-<docker>` (reported
success for a physically impossible molecule), `score-<a>-<b>` (related tools disagree by more
than `-S`), `rmsd-<a>-<b>` (poses differ by more than `-R` Å).

## Possible vs impossible molecules

About half of all mutants are not physically possible (overlapping atoms, an atom flung into
space, an `inf` coordinate). A *disagreement* about such a molecule means nothing, because it
has no correct answer, so by default they are re-mutated instead of docked — each one would
otherwise cost a full docking run. Impossible input is still how parser and memory-safety bugs
are found, so `-a` runs them anyway; `ALLOW_IMPLAUSIBLE` in `campaign.conf` sets this per
campaign (on for protein-protein, off for protein-ligand).

Either way, crashes are reported whatever the input was, while score/RMSD divergence is only
reported for a molecule that could exist. Every finding records `plausible=yes|no (<why>)`.

```sh
fuzzer/diff-dock -V corpus/protein-ligand/seeds/1iep_ligand.pdbqt   # verdict for one file
scripts/fuzz.sh protein-ligand hunt -a                              # include impossible ones
```
