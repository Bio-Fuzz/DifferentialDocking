/* Turn one execution's results into feature IDs for the novelty map.
 *
 * Output-based feedback (instead of code coverage): an input is interesting when it makes
 * the dockers behave in a way we have not seen yet, e.g. a new combination of outcomes,
 * a new stderr message, or a new size of disagreement between two dockers. */
#include "diff-dock.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Feature kinds; mixed into the hash so different kinds never share an ID by design. */
enum { F_OUTCOME = 1, F_STATUS, F_STDERR, F_POSES, F_ATOMS, F_SCORE_CLASS,
       F_SCORE_DELTA, F_RMSD, F_RMSD_NA, F_ATOMS_MISMATCH, F_SCORE_MISSING, F_PLAUS };

static uint32_t feature(int kind, int a, int b, long v)
{
    long key[4] = {kind, a, b, v};
    return hash32(key, sizeof key, 0);
}

/* AFL-style log buckets for counts: 0, 1, 2, 3, 4-7, 8-15, 16-31, 32-127, 128+. */
static long bucket_count(long n)
{
    if (n < 0) return -1;
    if (n < 4) return n;
    if (n < 8) return 4;
    if (n < 16) return 5;
    if (n < 32) return 6;
    if (n < 128) return 7;
    return 8;
}

/* Buckets for a non-negative distance (score delta, RMSD): 0, <0.1, <0.5, <1, <2, <4 ... */
static long bucket_dist(double d)
{
    if (isnan(d)) return -1;
    if (d == 0) return 0;
    if (d < 0.1) return 1;
    if (d < 0.5) return 2;
    long b = 3;
    for (double lim = 1; d >= lim && b < 12; lim *= 2)
        b++;
    return b;
}

double pose_rmsd(const struct result *a, const struct result *b)
{
    double *pa = NULL, *pb = NULL;
    size_t na = 0, nb = 0;
    double r = -1;
    if (!a->pose[0] || !b->pose[0] || read_pose(a->pose, &pa, &na) < 0 ||
        read_pose(b->pose, &pb, &nb) < 0)
        goto out;
    /* Atoms are matched by order: the dockers we wrap write the ligand's atoms back in
     * input order. Different atom counts are not comparable. */
    if (na != nb || na == 0)
        goto out;
    double sum = 0;
    for (size_t i = 0; i < na * 3; i++) {
        double d = pa[i] - pb[i];
        sum += d * d;
    }
    r = sqrt(sum / (double)na);
out:
    free(pa);
    free(pb);
    return r;
}

size_t feedback_features(const struct state *s, const struct result *res,
                         const struct plaus *p, uint32_t *feat)
{
    size_t n = 0;
    int nd = s->ndockers;

    /* Outcome tuple, e.g. (vina=ok, qvina=parse_error). */
    long tuple = 0;
    for (int i = 0; i < nd; i++)
        tuple = tuple * 8 + res[i].st;
    feat[n++] = feature(F_OUTCOME, 0, 0, tuple);

    /* A new way of being impossible is new behaviour worth keeping, so the queue explores
     * both sides of the plausibility boundary. */
    feat[n++] = feature(F_PLAUS, 0, 0, p->ok ? 0 : (long)hash32(p->why, strlen(p->why), 0));

    for (int i = 0; i < nd; i++) {
        const struct result *r = &res[i];
        feat[n++] = feature(F_STATUS, i, 0, r->st);
        feat[n++] = feature(F_STDERR, i, 0, r->err_hash);
        feat[n++] = feature(F_POSES, i, 0, bucket_count(r->poses));
        feat[n++] = feature(F_ATOMS, i, 0, bucket_count(r->atoms));
        if (r->has_score)
            feat[n++] = feature(F_SCORE_CLASS, i, 0, fpclassify(r->score));
    }

    for (int i = 0; i < nd; i++) {
        for (int j = i + 1; j < nd; j++) {
            const struct result *a = &res[i], *b = &res[j];
            if (a->st != ST_OK || b->st != ST_OK)
                continue;
            if (a->atoms != b->atoms)
                feat[n++] = feature(F_ATOMS_MISMATCH, i, j, bucket_count(labs(a->atoms - b->atoms)));

            int related = s->dockers[i].group > 0 && s->dockers[i].group == s->dockers[j].group;
            if (related) {
                if (a->has_score && b->has_score)
                    feat[n++] = feature(F_SCORE_DELTA, i, j, bucket_dist(fabs(a->score - b->score)));
                else if (a->has_score != b->has_score)
                    feat[n++] = feature(F_SCORE_MISSING, i, j, a->has_score);
            }

            double rmsd = pose_rmsd(a, b);
            feat[n++] = rmsd < 0 ? feature(F_RMSD_NA, i, j, 0) : feature(F_RMSD, i, j, bucket_dist(rmsd));
        }
    }
    return n;   /* at most 2 + 5*8 + 3*28 = 126 < MAX_FEATURES */
}
