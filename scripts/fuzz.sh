#!/usr/bin/env bash
# Launch a campaign: scripts/fuzz.sh <category> [campaign name] [extra diff-dock options]
# Reads corpus/<category>/campaign.conf, writes to out/<campaign name>/.
# Several instances (different names and -s seeds) can run side by side.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

[ $# -ge 1 ] || { echo "usage: $0 <category> [campaign name] [diff-dock options]" >&2; exit 2; }
cat="$1"; shift
name="${1:-$cat}"; [ $# -gt 0 ] && shift
conf="$ROOT/corpus/$cat/campaign.conf"
[ -f "$conf" ] || { echo "fuzz: no $conf" >&2; exit 1; }

RECEPTOR= CONFIG= SEEDS= DOCKERS= TIMEOUT=120 SCORE_DELTA=0 RMSD=0 ALLOW_IMPLAUSIBLE=0
source "$conf"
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
