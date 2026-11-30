#!/usr/bin/env bash
# MEGADOCK adapter (CPU build). Receptor and ligand are PDB.
# Minimal search: 24 rotations (-r 24), one prediction (-N 1); decoygen writes the pose.
set -uo pipefail
source "$(dirname "$0")/lib.sh"
M="${MEGADOCK_DIR:-$DOCKERS/protein-protein/MEGADOCK}"

cp "$LIG" "$W/lig.pdb"
"$M/megadock" -R "$REC" -L "$W/lig.pdb" -o "$W/out.out" -N 1 -r 24 >"$W/stdout"
st=$(status_from_rc $? "$W/out.out")
[ "$st" = ok ] || report "$st"

# out.out: 4 header lines, then one line per prediction ending with the score.
score=$(awk 'NR == 5 { print $NF }' "$W/out.out")
poses=$(awk 'NR > 4 && NF' "$W/out.out" | wc -l)
"$M/decoygen" "$W/pose.pdb" "$W/lig.pdb" "$W/out.out" 1 >>"$W/stdout"
st=$(status_from_rc $? "$W/pose.pdb")
[ "$st" = ok ] || report "$st" "$score" "$poses"
report ok "$score" "$poses" "$(count_atoms "$W/pose.pdb")" "$W/pose.pdb"
