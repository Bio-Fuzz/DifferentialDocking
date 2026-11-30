# Shared helpers for dockers/*/build.sh. Source it, don't run it.
# DOCKERS = this directory (dockers/), resolved from this file's location.
DOCKERS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEPS="$DOCKERS/deps"

die()  { echo "build: error: $*" >&2; exit 1; }
info() { echo "build: $*" >&2; }

# logged <cmd...>: run a command, output appended to $BUILD_LOG; show its tail on failure.
BUILD_LOG="$DOCKERS/build.log"
logged() {
    "$@" >>"$BUILD_LOG" 2>&1 && return 0
    local rc=$?
    tail -n 20 "$BUILD_LOG" >&2
    echo "build: full log: $BUILD_LOG" >&2
    return $rc
}

# Print "name url ref" for every versions.txt entry in a category.
entries() {
    awk -v c="$1" '!/^#/ && NF == 4 && $2 == c { print $1, $3, $4 }' "$DOCKERS/versions.txt"
}

# Look up one entry by name: prints "category url ref".
entry() {
    awk -v n="$1" '!/^#/ && NF == 4 && $1 == n { print $2, $3, $4 }' "$DOCKERS/versions.txt"
}

# fetch <name> <url> <ref> <dest-dir>
# git: clone if missing, then check out the pinned commit.
# tarball: download if missing, verify sha256, extract into dirname(dest).
fetch() {
    local name=$1 url=$2 ref=$3 dest=$4
    case "$url" in
    *.git)
        if [ ! -d "$dest/.git" ]; then
            info "cloning $name"
            git clone -q "$url" "$dest" || die "clone $name failed"
        fi
        if [ "$(git -C "$dest" rev-parse HEAD)" != "$ref" ]; then
            git -C "$dest" cat-file -e "$ref^{commit}" 2>/dev/null || git -C "$dest" fetch -q origin \
                || die "fetch $name failed"
            git -C "$dest" checkout -q "$ref" || die "checkout $name@$ref failed (local changes?)"
        fi
        ;;
    *)
        local tarball="$(dirname "$dest")/${url##*/}"
        if [ ! -f "$tarball" ]; then
            info "downloading $name"
            wget -q -O "$tarball" "$url" || { rm -f "$tarball"; die "download $name failed"; }
        fi
        echo "$ref  $tarball" | sha256sum -c --quiet - || die "sha256 mismatch for $tarball"
        if [ ! -d "$dest" ]; then
            tar -xzf "$tarball" -C "$(dirname "$dest")" || die "extract $name failed"
        fi
        ;;
    esac
}

# apply_patches <name> <dir>: apply patches/<name>/*.patch, skipping applied ones.
apply_patches() {
    local name=$1 dir=$2 p
    for p in "$DOCKERS/patches/$name"/*.patch; do
        [ -f "$p" ] || continue
        if (cd "$dir" && git apply --reverse --check "$p" 2>/dev/null); then
            continue   # already applied
        fi
        info "patching $name: ${p##*/}"
        # Upstream makefiles don't track every dependency (e.g. FRODOCK doesn't relink
        # tools when a library changes), so drop old build outputs: rebuild from scratch.
        git -C "$dir" clean -fdxq
        (cd "$dir" && git apply "$p") || die "patch ${p##*/} does not apply to $name"
    done
}

# fetch_category <category> <dir>: fetch + patch every entry of a category into <dir>/<name>.
fetch_category() {
    local name url ref
    while read -r name url ref; do
        fetch "$name" "$url" "$ref" "$2/$name"
        apply_patches "$name" "$2/$name"
    done < <(entries "$1")
}

# build_fftw: single-precision fftw (libfftw3f), static, installed in deps/fftw-*/build.
# Prints the install prefix on stdout.
build_fftw() {
    local name=fftw-3.3.11 cat url ref
    read -r cat url ref < <(entry "$name")
    mkdir -p "$DEPS"
    fetch "$name" "$url" "$ref" "$DEPS/$name"
    local prefix="$DEPS/$name/build"
    if [ ! -f "$prefix/lib/libfftw3f.a" ]; then
        info "building $name"
        (cd "$DEPS/$name" && logged ./configure --enable-float --prefix="$prefix" \
            && logged make -j"$(nproc)" && logged make install) || die "fftw build failed"
    fi
    echo "$prefix"
}
