/* Decide whether an execution is a finding (a likely bug), and save it.
 *
 * Reasons: a docker crashed or timed out; dockers disagree on accepting the input
 * (some ok, some parse_error); a docker accepted the input but reported a non-finite
 * score; a docker reported success for a physically impossible molecule; related dockers'
 * scores differ by more than -S; poses differ by more than -R.
 *
 * The plausibility verdict gates only the last two. A crash, a hang or an accept/reject
 * split is a bug whatever the input was, but "these two scores disagree" means nothing
 * when the molecule cannot exist, so those findings need a possible molecule first.
 *
 * Findings are deduplicated by signature (reason + the culprit's stderr hash), so the
 * same crash hit by many inputs is saved once and counted as a duplicate after that. */
#include "diff-dock.h"

#include <math.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_REASONS 16

struct reason {
    char text[96];
    uint32_t sig;
};

static void add(struct reason *r, int *n, uint32_t sig, const char *fmt, const char *a, const char *b)
{
    if (*n == MAX_REASONS)
        return;
    snprintf(r[*n].text, sizeof r[*n].text, fmt, a, b);
    r[*n].sig = hash32(r[*n].text, strlen(r[*n].text), sig);
    (*n)++;
}

static void save_finding(struct state *s, const struct buf *input, const char *ext,
                         const struct result *res, const struct reason *rs, int nr,
                         const struct plaus *pl)
{
    char dir[PATH_MAX], p[2 * PATH_MAX];
    snprintf(dir, sizeof dir, "%s/findings/id:%06llu,%s", s->out_dir,
             (unsigned long long)s->findings, rs[0].text);
    if (mkdir(dir, 0755) < 0) {
        warn("cannot create %s", dir);
        return;
    }
    snprintf(p, sizeof p, "%s/input%s", dir, ext);
    buf_write_file(input, p);

    snprintf(p, sizeof p, "%s/results.txt", dir);
    FILE *f = fopen(p, "w");
    if (!f)
        return;
    fprintf(f, "# receptor=%s\n# config=%s\n", s->receptor, s->config);
    for (int k = 0; k < nr; k++)
        fprintf(f, "reason=%s\n", rs[k].text);
    /* Tells the reader at a glance whether this is a parser bug (impossible input) or a
     * numerics bug (possible input), which decides how to triage it. */
    if (pl->ok)
        fprintf(f, "plausible=yes\n");
    else
        fprintf(f, "plausible=no (%s)\n", pl->why);
    for (int i = 0; i < s->ndockers; i++) {
        const struct docker *d = &s->dockers[i];
        const struct result *r = &res[i];
        fprintf(f, "\n[%s]\nadapter=%s\nstatus=%s\n", d->name, d->adapter, status_name(r->st));
        if (r->has_score)
            fprintf(f, "score=%g\n", r->score);
        if (r->poses >= 0)
            fprintf(f, "poses=%ld\n", r->poses);
        if (r->atoms >= 0)
            fprintf(f, "atoms=%ld\n", r->atoms);
        fprintf(f, "secs=%.2f\nstderr_hash=%08x\nstderr=%s\n", r->secs, r->err_hash, r->err_line);

        snprintf(p, sizeof p, "%s/%s.stdout", dir, d->name);
        copy_file(d->out_path, p);
        snprintf(p, sizeof p, "%s/%s.stderr", dir, d->name);
        copy_file(d->err_path, p);
        if (r->pose[0]) {
            snprintf(p, sizeof p, "%s/%s.pose%s", dir, d->name, file_ext(r->pose));
            copy_file(r->pose, p);
        }
    }
    for (int i = 0; i < s->ndockers; i++)
        for (int j = i + 1; j < s->ndockers; j++) {
            double rmsd = pose_rmsd(&res[i], &res[j]);
            if (rmsd >= 0)
                fprintf(f, "\nrmsd(%s,%s)=%.3f", s->dockers[i].name, s->dockers[j].name, rmsd);
        }
    fputc('\n', f);
    fclose(f);
}

int oracle_check(struct state *s, const struct buf *input, const char *ext,
                 const struct result *res, const struct plaus *p)
{
    struct reason rs[MAX_REASONS];
    int nr = 0, nd = s->ndockers, n_ok = 0, n_rej = 0;
    /* Dedup impossible-input findings per kind of impossibility, not per input. */
    uint32_t why_sig = hash32(p->why, strlen(p->why), 0);

    for (int i = 0; i < nd; i++) {
        const char *name = s->dockers[i].name;
        const struct result *r = &res[i];
        if (r->st == ST_CRASH)
            add(rs, &nr, r->err_hash, "crash-%s%s", name, "");
        else if (r->st == ST_TIMEOUT)
            add(rs, &nr, 0, "timeout-%s%s", name, "");
        else if (r->st == ST_OK && r->has_score && !isfinite(r->score))
            add(rs, &nr, 0, "badscore-%s%s", name, "");
        else if (r->st == ST_OK && !p->ok)
            /* Missing input validation: it reported success for a molecule that cannot
             * exist, so its score is confident nonsense. Silent wrong answers are harder
             * to notice downstream than crashes. */
            add(rs, &nr, why_sig, "noverify-%s%s", name, "");
        n_ok += r->st == ST_OK;
        n_rej += r->st == ST_PARSE_ERROR;
    }

    if (n_ok && n_rej) {
        /* Accept/reject mismatch: name the dockers that rejected. */
        char who[64] = "";
        uint32_t sig = 0;
        for (int i = 0; i < nd; i++)
            if (res[i].st == ST_PARSE_ERROR) {
                strncat(who, "-", sizeof who - strlen(who) - 1);
                strncat(who, s->dockers[i].name, sizeof who - strlen(who) - 1);
                sig = hash32(&res[i].err_hash, sizeof res[i].err_hash, sig);
            }
        add(rs, &nr, sig, "reject%s%s", who, "");
    }

    /* Divergence oracles: only meaningful if the molecule could exist (see the header). */
    for (int i = 0; p->ok && i < nd; i++)
        for (int j = i + 1; j < nd; j++) {
            const struct result *a = &res[i], *b = &res[j];
            if (a->st != ST_OK || b->st != ST_OK)
                continue;
            const char *na = s->dockers[i].name, *nb = s->dockers[j].name;
            int related = s->dockers[i].group > 0 && s->dockers[i].group == s->dockers[j].group;
            if (related && s->score_thresh > 0 && a->has_score && b->has_score &&
                fabs(a->score - b->score) > s->score_thresh)
                add(rs, &nr, 0, "score-%s-%s", na, nb);
            if (s->rmsd_thresh > 0) {
                double rmsd = pose_rmsd(a, b);
                if (rmsd > s->rmsd_thresh)
                    add(rs, &nr, 0, "rmsd-%s-%s", na, nb);
            }
        }

    if (!nr)
        return 0;

    int fresh = 0;
    for (int k = 0; k < nr; k++)
        fresh += bitmap_test_and_set(s->sigs, rs[k].sig);
    if (!fresh) {
        s->dup_findings++;
        return 0;
    }
    save_finding(s, input, ext, res, rs, nr, p);
    s->findings++;
    s->last_find_ms = now_ms();
    return 1;
}
