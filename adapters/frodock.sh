#!/usr/bin/env bash
# FRODOCK adapter (non-MPI gcc build). Receptor and ligand are PDB.
# Receptor maps (van der Waals, electrostatics) depend only on the fixed receptor, so they are
# computed once and cached in $DD_CACHE (default: <workdir>/../cache), keyed by receptor hash.
# Minimal search: --bw 4 (coarse rotations), no desolvation term, one cluster.
set -uo pipefail
source "$(dirname "$0")/lib.sh"
F="${FRODOCK_DIR:-$DOCKERS/protein-protein/FRODOCK}"
B="$F/bin"

cache="${DD_CACHE:-$W/../cache}/frodock-$(sha1sum <"$REC" | cut -c1-16)"
if [ ! -f "$cache/rec_E.mrc" ]; then
    mkdir -p "$(dirname "$cache")"
    tmp=$(mktemp -d "$cache.XXXXXX") || adapter_die "cannot create cache dir"
    # frodockgrid exits 1 even on success: check the output files instead.
    "$B/frodockgrid_gcc" "$REC" -o "$tmp/rec_W.mrc" >"$tmp/log" 2>&1
    "$B/frodockgrid_gcc" "$REC" -o "$tmp/rec_E.mrc" -m 1 -t A >>"$tmp/log" 2>&1
    [ -s "$tmp/rec_W.mrc" ] && [ -s "$tmp/rec_E.mrc" ] || adapter_die "receptor maps failed, see $tmp/log"
    mv -T "$tmp" "$cache" 2>/dev/null || rm -rf "$tmp"   # lost a race: another run cached it
fi

cd "$W" || adapter_die "cannot cd to $W"
cp "$LIG" lig.pdb

# FRODOCK logs progress (with input-dependent numbers) to both stdout and stderr: keep it all
# in a log file and forward only error/warning lines, so the fuzzer's stderr hash stays stable.
forward_errors() { tr '\r' '\n' <log | grep -iE "error|can't|cannot|invalid|warning" | sed 's/^/frodock: /' >&2; }

"$F/src/frodock/Release_gcc/frodock_gcc" "$REC" lig.pdb -w "$cache/rec_W.mrc" -e "$cache/rec_E.mrc" \
    -t A -s "$B/soap.bin" --bw 4 -o dock.dat >log 2>&1
st=$(status_from_rc $? dock.dat)
[ "$st" = ok ] || { forward_errors; report "$st"; }
poses=$(tr '\r' '\n' <log | awk '/Number of solutions:/ { print $NF }')

"$B/frodockcluster_gcc" dock.dat lig.pdb --nc 1 -o clust.dat >>log 2>&1
st=$(status_from_rc $? clust.dat)
[ "$st" = ok ] || { forward_errors; report "$st" "" "$poses"; }

# frodockview prints "<rank> <euler angles> <position> <score>"; -p writes lig_1.pdb.
score=$("$B/frodockview_gcc" clust.dat -r 1-1 2>>log | awk '$1 == 1 { print $NF }')
"$B/frodockview_gcc" clust.dat -r 1-1 -p lig.pdb >>log 2>&1
st=$(status_from_rc $? lig_1.pdb)
forward_errors
[ "$st" = ok ] || report "$st" "$score" "$poses"
report ok "$score" "$poses" "$(count_atoms lig_1.pdb)" "$W/lig_1.pdb"
