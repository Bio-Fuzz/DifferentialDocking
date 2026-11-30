#!/usr/bin/env bash
# Fetch, pin, patch and build the protein-ligand dockers. Idempotent.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/../common.sh"

fetch_category protein-ligand "$HERE"
JOBS="$(nproc)"

# AutoDock-Vina: plain makefile build against the system Boost.
info "building AutoDock-Vina"
logged make -C "$HERE/AutoDock-Vina/build/linux/release" -j"$JOBS" vina || die "AutoDock-Vina build failed"

# QVina: upstream ships prebuilt static binaries in the repo (git does not keep the +x bit).
chmod +x "$HERE/qvina/bin/"*

# rDock: upstream makefile (needs system libpopt-dev). Binaries in rDock/bin, libRbt.so in rDock/lib.
info "building rDock"
logged make -C "$HERE/rDock" -j"$JOBS" build || die "rDock build failed"

# Not built yet (see AGENTS.md status): gnina needs CUDA + OpenBabel + libmolgrid.
info "skipping gnina (not supported yet)"

for b in AutoDock-Vina/build/linux/release/vina qvina/bin/qvina2.1 rDock/bin/rbdock rDock/bin/rbcavity; do
    [ -x "$HERE/$b" ] || die "missing $b"
done
info "protein-ligand: ok"
