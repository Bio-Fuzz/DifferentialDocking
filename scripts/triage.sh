#!/usr/bin/env bash
# Re-run a finding and show the per-docker results next to the recorded ones.
#   scripts/triage.sh out/<campaign>/findings/<id>
# A result that differs from the recorded one means the finding is not reproducible.
#
# For a score/rmsd finding, re-run with a deeper search to tell a real divergence from search
# noise: DD_EXHAUSTIVENESS=32 DD_CPU=16 scripts/triage.sh <finding>. If the gap collapses, the
# tools did agree and the campaign's exhaustiveness was too low.
set -uo pipefail

[ $# -eq 1 ] && [ -f "$1/results.txt" ] || { echo "usage: $0 <finding dir>" >&2; exit 2; }
f="$(cd "$1" && pwd)"
rec=$(sed -n 's/^# receptor=//p' "$f/results.txt")
cfg=$(sed -n 's/^# config=//p' "$f/results.txt")
input=$(ls "$f"/input* | head -n 1)
work=$(mktemp -d "${TMPDIR:-/tmp}/triage.XXXXXX")
trap 'rm -rf "$work"' EXIT

echo "finding: $f"
sed -n 's/^reason=/reason:  /p' "$f/results.txt"
# Impossible molecule => treat it as a parser/memory-safety bug, not a numerics one.
sed -n 's/^plausible=/possible molecule: /p' "$f/results.txt"

# Docker sections in results.txt: "[name]" followed by "adapter=<path>".
awk '/^\[/ { n = substr($0, 2, length($0) - 2) } /^adapter=/ { print n, substr($0, 9) }' \
    "$f/results.txt" | while read -r name adapter; do
    mkdir -p "$work/$name"
    "$adapter" "$rec" "$input" "$cfg" "$work/$name" >"$work/$name.out" 2>"$work/$name.err"
    rc=$?
    echo
    echo "== $name (adapter exit $rc)"
    # recorded vs. now, for the keys both sides have
    for key in status score poses atoms; do
        old=$(awk -v n="[$name]" -v k="$key=" '$0 == n { on = 1; next } /^\[/ { on = 0 }
              on && index($0, k) == 1 { print substr($0, length(k) + 1) }' "$f/results.txt")
        new=$(sed -n "s/^$key=//p" "$work/$name.out")
        mark=$([ "$old" = "$new" ] && echo " " || echo "!")
        printf '%s %-7s recorded=%-14s now=%s\n' "$mark" "$key" "$old" "$new"
    done
    [ -s "$work/$name.err" ] && { echo "  stderr:"; head -n 5 "$work/$name.err" | sed 's/^/    /'; }
done
