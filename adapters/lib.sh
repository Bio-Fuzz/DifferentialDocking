# Shared adapter helpers. Sourced by adapters/<docker>.sh, never run directly.
# Adapter contract (see STRUCTURE.md): <receptor> <ligand> <config> <workdir>,
# prints key=value results on stdout, exit 0 unless the adapter itself is broken.
DOCKERS="$(cd "$(dirname "${BASH_SOURCE[0]}")/../dockers" && pwd)"

# Determinism: never let OpenMP pick a thread count.
export OMP_NUM_THREADS=1

adapter_die() { echo "adapter: $*" >&2; exit 2; }

[ $# -eq 4 ] || adapter_die "usage: $0 <receptor> <ligand> <config> <workdir>"
REC="$(realpath "$1")" LIG="$(realpath "$2")" CFG="$(realpath "$3")" W="$(realpath "$4")"
[ -d "$W" ] || adapter_die "workdir $W does not exist"

# status_from_rc <rc> <output-file>: crash if killed by a signal,
# parse_error if the docker failed or wrote no output, ok otherwise.
status_from_rc() {
    if [ "$1" -gt 128 ]; then echo crash
    elif [ "$1" -ne 0 ] || [ ! -s "$2" ]; then echo parse_error
    else echo ok
    fi
}

# count_atoms <pdb-or-pdbqt>: ATOM/HETATM records up to the first ENDMDL (= first pose).
count_atoms() {
    awk '/^ENDMDL/ { exit } /^(ATOM|HETATM)/ { n++ } END { print n + 0 }' "$1"
}

# report <status> [score] [poses] [atoms] [pose-file]: print the common output format.
report() {
    echo "status=$1"
    [ -n "${2:-}" ] && echo "score=$2"
    [ -n "${3:-}" ] && echo "poses=$3"
    [ -n "${4:-}" ] && echo "atoms=$4"
    [ -n "${5:-}" ] && echo "pose=$5"
    exit 0
}

# vina_like <binary>: Vina and its forks (QVina) share the CLI and the output format.
# Minimal search: exhaustiveness 1, one output mode, fixed seed, one CPU.
vina_like() {
    local out="$W/out.pdbqt"
    "$1" --receptor "$REC" --ligand "$LIG" --config "$CFG" \
        --seed 1 --cpu 1 --exhaustiveness 1 --num_modes 1 --out "$out" >"$W/stdout" 2>"$W/stderr"
    local st; st=$(status_from_rc $? "$out")
    # Vina echoes the offending input line as " > <line>": drop it, the message is enough.
    grep -v '^ > ' "$W/stderr" >&2
    [ "$st" = ok ] || report "$st"
    local score poses
    score=$(awk '/^REMARK VINA RESULT:/ { print $4; exit }' "$out")
    poses=$(grep -c '^MODEL' "$out")
    report ok "$score" "$poses" "$(count_atoms "$out")" "$out"
}
