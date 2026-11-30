#!/usr/bin/env bash
# AutoDock-Vina adapter. Ligand and receptor are PDBQT; config holds the search box.
set -uo pipefail
source "$(dirname "$0")/lib.sh"
vina_like "${VINA:-$DOCKERS/protein-ligand/AutoDock-Vina/build/linux/release/vina}"
