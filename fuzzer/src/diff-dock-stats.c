/* Status line on stderr and a key=value stats file in the output directory. */
#include "diff-dock.h"

#include <stdio.h>
#include <string.h>

static double elapsed_s(const struct state *s)
{
    return (double)(now_ms() - s->start_ms) / 1000.0;
}

void stats_write(const struct state *s)
{
    char p[PATH_MAX + 16], tmp[PATH_MAX + 16];
    snprintf(p, sizeof p, "%s/stats", s->out_dir);
    snprintf(tmp, sizeof tmp, "%s/.stats.tmp", s->out_dir);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    double t = elapsed_s(s);
    fprintf(f, "run_time=%.0f\nexecs=%llu\nexecs_per_min=%.2f\nqueue=%zu\nfeatures=%llu\n"
               "findings=%llu\ndup_findings=%llu\nadapter_errors=%llu\nimplausible=%llu\n",
            t, (unsigned long long)s->execs, t > 0 ? (double)s->execs * 60.0 / t : 0, s->nqueue,
            (unsigned long long)s->features, (unsigned long long)s->findings,
            (unsigned long long)s->dup_findings, (unsigned long long)s->adapter_errors,
            (unsigned long long)s->implausible);
    for (int st = ST_OK; st <= ST_ADAPTER_ERROR; st++)
        fprintf(f, "results_%s=%u\n", status_name((enum status)st), s->st_count[st]);
    for (int i = 0; i < s->ndockers; i++)
        fprintf(f, "docker=%s %s group=%d\n", s->dockers[i].name, s->dockers[i].adapter,
                s->dockers[i].group);
    fclose(f);
    rename(tmp, p);   /* atomic: readers never see a half-written file */
}

/* One status line per execution (dockers take seconds, so this is cheap).
 * The stats file is rewritten at most every 5 seconds unless forced. */
void stats_show(struct state *s, const struct result *res, int force)
{
    static uint64_t last_write;
    double t = elapsed_s(s);
    fprintf(stderr, "[%6.0fs] execs %llu (%.1f/min) queue %zu features %llu findings %llu (+%llu dup) |",
            t, (unsigned long long)s->execs, t > 0 ? (double)s->execs * 60.0 / t : 0, s->nqueue,
            (unsigned long long)s->features, (unsigned long long)s->findings,
            (unsigned long long)s->dup_findings);
    for (int i = 0; i < s->ndockers; i++) {
        fprintf(stderr, " %s=%s", s->dockers[i].name, status_name(res[i].st));
        if (res[i].has_score)
            fprintf(stderr, "(%g)", res[i].score);
    }
    fputc('\n', stderr);

    if (force || now_ms() - last_write >= 5000) {
        stats_write(s);
        last_write = now_ms();
    }
}

void stats_final(const struct state *s)
{
    fprintf(stderr, "diff-dock: done. %llu execs, %zu queue entries, %llu findings in %s/findings\n"
                    "diff-dock: %llu mutants were physically impossible (%s)\n",
            (unsigned long long)s->execs, s->nqueue, (unsigned long long)s->findings, s->out_dir,
            (unsigned long long)s->implausible,
            s->require_plausible ? "skipped before docking" : "run anyway, -a");
}
