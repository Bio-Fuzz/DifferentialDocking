# Shared adapter helpers. Sourced by adapters/<docker>.sh, never run directly.
# Adapter contract (see STRUCTURE.md): <receptor> <ligand> <config> <workdir>,
# prints key=value results on stdout, exit 0 unless the adapter itself is broken.
DOCKERS="$(cd "$(dirname "${BASH_SOURCE[0]}")/../dockers" && pwd)"

# Determinism: never let OpenMP pick a thread count. This stays at 1 regardless of DD_CPU,
# because MEGADOCK's and FRODOCK's threaded reductions are not guaranteed to be reproducible;
# only the Vina family takes a --cpu we can pin.
export OMP_NUM_THREADS=1

# Search settings, overridable per campaign (CPU/EXHAUSTIVENESS in campaign.conf) or on the
# command line (scripts/fuzz.sh --cpu N --exhaustiveness N). Fixed within a campaign, which is
# what determinism needs: the same values always give the same result, but a different --cpu
# gives a different (still reproducible) one.
#
# Exhaustiveness is the number of independent searches Vina runs from random starting points,
# not a quality dial, so 8 is upstream's own default and the level at which QVina's agreement
# with Vina was measured (r=0.967). At 1 each tool gets a single roll of the dice, and the two
# disagreeing by >3 kcal/mol on a valid molecule is then search noise, not a bug.
: "${DD_CPU:=1}"
: "${DD_EXHAUSTIVENESS:=8}"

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
# Fixed seed and one output mode; search depth and CPUs come from DD_EXHAUSTIVENESS/DD_CPU.
vina_like() {
    local out="$W/out.pdbqt"
    "$1" --receptor "$REC" --ligand "$LIG" --config "$CFG" --seed 1 \
        --cpu "$DD_CPU" --exhaustiveness "$DD_EXHAUSTIVENESS" \
        --num_modes 1 --out "$out" >"$W/stdout" 2>"$W/stderr"
    local st; st=$(status_from_rc $? "$out")
    # Vina echoes the offending input line as " > <line>": drop it, the message is enough.
    grep -v '^ > ' "$W/stderr" >&2
    [ "$st" = ok ] || report "$st"
    local score poses
    score=$(awk '/^REMARK VINA RESULT:/ { print $4; exit }' "$out")
    poses=$(grep -c '^MODEL' "$out")
    report ok "$score" "$poses" "$(count_atoms "$out")" "$out"
}
