#!/usr/bin/env bash
# Launch a campaign: scripts/fuzz.sh <category> [campaign name] [options]
# Reads corpus/<category>/campaign.conf, writes to out/<campaign name>/.
# Several instances (different names and -s seeds) can run side by side.
#
# Own options, which override campaign.conf; everything else goes to diff-dock:
#   --cpu N             CPUs per Vina-family docker (default 1)
#   --exhaustiveness N  independent searches per docking run (default 8)
# Both are fixed for the whole campaign, so results stay reproducible.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

[ $# -ge 1 ] || { echo "usage: $0 <category> [campaign name] [diff-dock options]" >&2; exit 2; }
cat="$1"; shift
name="${1:-$cat}"; [ $# -gt 0 ] && shift
conf="$ROOT/corpus/$cat/campaign.conf"
[ -f "$conf" ] || { echo "fuzz: no $conf" >&2; exit 1; }

RECEPTOR= CONFIG= SEEDS= DOCKERS= TIMEOUT=120 SCORE_DELTA=0 RMSD=0 ALLOW_IMPLAUSIBLE=0
CPU= EXHAUSTIVENESS=
source "$conf"

# Pull out our own options; the rest is passed through to diff-dock untouched.
rest=()
while [ $# -gt 0 ]; do
    case "$1" in
    --cpu)            CPU="${2:-}"; shift 2 || exit 2 ;;
    --exhaustiveness) EXHAUSTIVENESS="${2:-}"; shift 2 || exit 2 ;;
    *)                rest+=("$1"); shift ;;
    esac
done
set -- "${rest[@]+"${rest[@]}"}"
# The adapters read these; unset means the adapter's own default.
[ -n "$CPU" ] && export DD_CPU="$CPU"
[ -n "$EXHAUSTIVENESS" ] && export DD_EXHAUSTIVENESS="$EXHAUSTIVENESS"
# Campaigns whose divergence oracles are off have nothing left to find on valid molecules,
# so they opt back in to impossible ones (see campaign.conf).
[ "$ALLOW_IMPLAUSIBLE" = 1 ] && set -- -a "$@"

make -s -C "$ROOT/fuzzer" || exit 1
mkdir -p "$ROOT/out"

args=()
for d in $DOCKERS; do
    args+=(-d "${d%%=*}=$ROOT/adapters/${d#*=}")
done

dir="$ROOT/corpus/$cat"
exec "$ROOT/fuzzer/diff-dock" -i "$dir/$SEEDS" -o "$ROOT/out/$name" -r "$dir/$RECEPTOR" \
    -c "$dir/$CONFIG" -t "$TIMEOUT" -S "$SCORE_DELTA" -R "$RMSD" "${args[@]}" "$@"
