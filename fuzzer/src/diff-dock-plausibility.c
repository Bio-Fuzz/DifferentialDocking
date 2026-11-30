/* Is the molecule in this input physically possible?
 *
 * The dockers we wrap validate syntax, not physics: they assume their input came from a
 * preparation pipeline that already did the chemistry, so a molecule with an atom at
 * infinity parses cleanly and runs all the way through the numeric code. That is fine for
 * the crash oracle (a parser must not segfault on any input, possible or not) but fatal for
 * the divergence oracles: if the molecule cannot exist, there is no correct binding score,
 * so two dockers disagreeing about it tells us nothing. This check is the gate.
 *
 * It must never reject a real molecule, so every threshold sits outside the range real
 * chemistry can reach, and diff-dock warns if a seed fails. Use `diff-dock -V <file>` to
 * see the verdict for one file.
 *
 * Only the mutated ligand is checked. The receptor and config are fixed for a campaign and
 * come from a real structure, so they are plausible by construction. */
#include "diff-dock.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Thresholds, in angstrom (1 A = 0.1 nm; a C-C bond is ~1.5 A).
 * Each is set beyond what real chemistry produces, so a legitimate input cannot trip it. */
#define MIN_SEP     0.7       /* the shortest bond that exists is H-H in H2 at 0.74 A */
#define MAX_BOND    2.2       /* the longest common single bonds are ~2.05-2.14 (S-S, C-I) */
#define MAX_COORD   9999.999  /* PDB's own limit: an 8-char field with 3 decimals holds no more */
#define MAX_SPAN    200.0     /* a whole protein is <= 100 A across; our seeds span <= 34 A */
#define MAX_ATOMS   5000      /* our seeds have 40 and 558; bounds the O(n^2) geometry pass */

static void fail(struct plaus *p, const char *why)
{
    p->ok = 0;
    snprintf(p->why, sizeof p->why, "%s", why);
}

/* Parse one coordinate out of a fixed-column field. Returns 0 on success. */
static int field(const char *line, int col, double *out)
{
    char buf[9];
    memcpy(buf, line + col, 8);
    buf[8] = '\0';
    char *end;
    *out = strtod(buf, &end);
    return end == buf ? -1 : 0;   /* all blank or non-numeric */
}

/* Geometry: no two atoms on top of each other, and no atom flung off on its own.
 * O(n^2), but n is bounded by MAX_ATOMS, so this costs well under a millisecond
 * against a docking run measured in seconds. */
static void check_geometry(const double *xyz, size_t n, struct plaus *p)
{
    static const double min_sep2 = MIN_SEP * MIN_SEP, max_bond2 = MAX_BOND * MAX_BOND;

    /* A lone atom has no neighbour to be too close to or too far from. */
    if (n < 2)
        return;

    char *bonded = calloc(n, 1);
    if (!bonded)
        die("out of memory");

    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            double dx = xyz[i * 3] - xyz[j * 3];
            double dy = xyz[i * 3 + 1] - xyz[j * 3 + 1];
            double dz = xyz[i * 3 + 2] - xyz[j * 3 + 2];
            double d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < min_sep2) {
                fail(p, "atom-clash");
                free(bonded);
                return;
            }
            if (d2 <= max_bond2)
                bonded[i] = bonded[j] = 1;
        }
    }
    for (size_t i = 0; i < n; i++)
        if (!bonded[i]) {
            /* Nothing within bonding distance: the atom is off in space on its own.
             * (A lone metal ion would legitimately look like this, but no such file is
             * in our corpus; see AGENTS.md.) */
            fail(p, "stranded-atom");
            break;
        }
    free(bonded);
}

void plausibility_check(const struct buf *in, const char *ext, struct plaus *p)
{
    p->ok = 1;
    p->why[0] = '\0';

    int pdbqt = !strcmp(ext, ".pdbqt");
    int root = 0, endroot = 0, depth = 0, bad_nesting = 0;
    double lo[3] = {0}, hi[3] = {0};
    double *xyz = NULL;
    size_t n = 0, cap = 0;

    const char *q = in->d, *end = in->d + in->len;
    while (q < end && p->ok) {
        const char *nl = memchr(q, '\n', (size_t)(end - q));
        size_t len = nl ? (size_t)(nl - q) : (size_t)(end - q);
        const char *line = q;
        q = nl ? nl + 1 : end;
        if (len && line[len - 1] == '\r')
            len--;

        if (pdbqt) {
            /* The torsion tree says which bonds may rotate. If it is malformed the
             * molecule's flexibility is undefined, so a score for it is meaningless. */
            if (len >= 4 && !memcmp(line, "ROOT", 4))
                root++;
            else if (len >= 7 && !memcmp(line, "ENDROOT", 7))
                endroot++;
            else if (len >= 6 && !memcmp(line, "BRANCH", 6))
                depth++;
            else if (len >= 9 && !memcmp(line, "ENDBRANCH", 9)) {
                if (--depth < 0)
                    bad_nesting = 1;
            }
        }

        if (len < 6 || (memcmp(line, "ATOM  ", 6) && memcmp(line, "HETATM", 6)))
            continue;
        if (len < 54) {
            fail(p, "short-atom-line");
            break;
        }
        if (n == MAX_ATOMS) {
            fail(p, "too-many-atoms");
            break;
        }
        if (n == cap) {
            cap = cap ? cap * 2 : 256;
            double *t = realloc(xyz, cap * 3 * sizeof *t);
            if (!t)
                die("out of memory");
            xyz = t;
        }
        for (int k = 0; k < 3; k++) {
            double v;
            if (field(line, 30 + 8 * k, &v) < 0) {
                fail(p, "bad-coord");
                break;
            }
            if (!isfinite(v)) {
                fail(p, "nonfinite-coord");
                break;
            }
            if (fabs(v) > MAX_COORD) {
                fail(p, "coord-range");
                break;
            }
            if (n == 0 || v < lo[k])
                lo[k] = v;
            if (n == 0 || v > hi[k])
                hi[k] = v;
            xyz[n * 3 + k] = v;
        }
        n++;
    }

    if (p->ok && n == 0)
        fail(p, "no-atoms");
    if (p->ok && pdbqt && (root != 1 || endroot != 1))
        fail(p, "missing-root");
    if (p->ok && pdbqt && (depth != 0 || bad_nesting))
        fail(p, "unbalanced-branch");
    for (int k = 0; k < 3 && p->ok; k++)
        if (hi[k] - lo[k] > MAX_SPAN)
            fail(p, "span-too-large");
    if (p->ok)
        check_geometry(xyz, n, p);

    free(xyz);
}
