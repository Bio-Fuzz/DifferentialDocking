#!/usr/bin/env bash
# QVina 2.1 adapter (upstream prebuilt binary). Same interface as Vina.
set -uo pipefail
source "$(dirname "$0")/lib.sh"
vina_like "${QVINA:-$DOCKERS/protein-ligand/qvina/bin/qvina2.1}"
