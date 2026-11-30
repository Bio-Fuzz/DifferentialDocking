#!/usr/bin/env bash
# Fetch, pin, patch and build the protein-protein dockers. Idempotent.
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/../common.sh"

fetch_category protein-protein "$HERE"
FFTW="$(build_fftw)" || exit 1
JOBS="$(nproc)"

# MEGADOCK (CPU-only via patch; links libfftw3f statically). Also builds decoygen.
info "building MEGADOCK"
logged make -C "$HERE/MEGADOCK" -j"$JOBS" FFTW_INSTALL_PATH="$FFTW" || die "MEGADOCK build failed"

# FRODOCK: its makefiles hardcode g++; fftw is found via CPATH/LIBRARY_PATH.
# Order matters: libraries first. Only the non-MPI gcc configurations are built
# (Rel*_gcc: upstream misspells one of them as "Relase_gcc").
info "building FRODOCK"
export CPATH="$FFTW/include" LIBRARY_PATH="$FFTW/lib"
for d in libtools libpdb libvolume libfrm libbessel libfrodock libfrodockcluster libprotprot \
         libsas frodock frodockgrid frodockcluster frodockview; do
    for cfg in "$HERE/FRODOCK/src/$d"/Rel*_gcc; do
        logged make -C "$cfg" -j"$JOBS" || die "FRODOCK $d (${cfg##*/}) build failed"
    done
done

for b in MEGADOCK/megadock MEGADOCK/decoygen FRODOCK/src/frodock/Release_gcc/frodock_gcc \
         FRODOCK/bin/frodockgrid_gcc FRODOCK/bin/frodockcluster_gcc FRODOCK/bin/frodockview_gcc; do
    [ -x "$HERE/$b" ] || die "missing $b"
done
info "protein-protein: ok"
