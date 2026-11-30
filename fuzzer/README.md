# diff-dock

A small AFL-inspired fuzzer (C11, libc only). Instead of code coverage, its feedback comes from what
the dockers *output*.

```
make            # ./diff-dock (-O2)
make debug      # ./diff-dock-debug (ASan + UBSan)

diff-dock -i <seeds> -o <out> -r <receptor> -c <config> -d name=adapter[:group] -d ... [options]
```

Run without arguments to see all options. Usually you start it through `scripts/fuzz.sh`.

## Loop

1. **Calibrate** (`diff-dock.c`): run every seed twice. Seeds always enter the queue, and a
   difference between the two runs is reported as a nondeterministic adapter.
2. **Pick** a queue entry (round-robin) and create `-m` mutants of it (`diff-dock-mutate.c`).
   Mutations: nudge a number while keeping its column width (most of them), swap in an
   interesting value (`nan`, `1e38`, empty, ...), delete/duplicate/swap/truncate lines, splice in
   a line from another entry, and byte edits.
3. **Run** (`diff-dock-run.c`): all adapters run in parallel on the same input, each in its own
   process group with one shared deadline (`-t`). Each workdir is emptied before every run.
4. **Parse** (`diff-dock-parse.c`): the adapter's `key=value` stdout, plus a hash of its
   normalized stderr (digits become `#`, absolute paths `<path>`, quoted strings `"<q>"`).
5. **Feedback** (`diff-dock-feedback.c`, `diff-dock-bitmap.c`): features are hashed into a 64K map,
   and an input that sets a new entry joins the queue. The features are: the outcome tuple;
   per docker, its status, stderr hash, and bucketed pose/atom counts; per pair, the bucketed
   score delta (same group only), the bucketed pose RMSD, and any atom-count mismatch.
6. **Oracle** (`diff-dock-oracle.c`): flags crashes, timeouts, accept/reject mismatches, non-finite
   scores, and score/RMSD divergence above `-S`/`-R`. A finding is saved only if its
   signature (reason + the culprit's stderr hash) is new; repeats are counted as `dup`.

Pose RMSD matches atoms by their order in the file. The wrapped dockers write the ligand's atoms back
in input order. When atom counts differ, the poses are "not comparable", which is itself a feature.
