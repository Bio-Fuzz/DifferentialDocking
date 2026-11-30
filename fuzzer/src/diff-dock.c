/* diff-dock main loop: pick an input, mutate it, run every docker, evaluate. */
#include "diff-dock.h"

#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

volatile int stop_requested;

#define PLAUS_RETRIES 16   /* attempts to mutate into a possible molecule before giving up */

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("diff-dock: error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

void warn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("diff-dock: warning: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* xorshift64*: fast, seeded from -s, so a campaign is reproducible. */
uint64_t rnd(struct state *s, uint64_t n)
{
    s->rng ^= s->rng >> 12;
    s->rng ^= s->rng << 25;
    s->rng ^= s->rng >> 27;
    return n ? (s->rng * 0x2545F4914F6CDD1DULL) % n : 0;
}

uint32_t hash32(const void *p, size_t n, uint32_t seed)
{
    const unsigned char *c = p;
    uint32_t h = 2166136261u ^ seed;
    for (size_t i = 0; i < n; i++) {
        h ^= c[i];
        h *= 16777619u;
    }
    return h;
}

static void on_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

/* Run one input through all dockers and evaluate it.
 * Returns 1 if it produced new features (=> worth keeping). */
static int evaluate(struct state *s, const struct buf *in, const char *ext,
                    struct result *res, const struct plaus *pl)
{
    char path[PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/.work/input%s", s->out_dir, ext);
    if (buf_write_file(in, path) < 0)
        die("cannot write %s", path);

    run_all(s, path, res);
    if (stop_requested)
        return 0;
    s->execs++;

    for (int i = 0; i < s->ndockers; i++) {
        s->st_count[res[i].st]++;
        if (res[i].st == ST_ADAPTER_ERROR) {
            s->adapter_errors++;
            warn("adapter %s failed (exit != 0); see %s", s->dockers[i].name,
                 s->dockers[i].err_path);
            return 0;   /* the adapter is broken, not the docker: no feedback, no finding */
        }
    }

    uint32_t feat[MAX_FEATURES];
    size_t nf = feedback_features(s, res, pl, feat);
    int fresh = bitmap_add(s->map, feat, nf);
    s->features += fresh;
    if (fresh)
        s->last_new_ms = now_ms();

    oracle_check(s, in, ext, res, pl);
    return fresh > 0;
}

/* Run each seed twice: seeds go into the queue unconditionally, and any
 * difference between the two runs means an adapter is not deterministic. */
static void calibrate_seeds(struct state *s)
{
    struct result a[MAX_DOCKERS], b[MAX_DOCKERS];
    struct buf in = {0};
    size_t nseeds = s->nqueue;

    for (size_t q = 0; q < nseeds && !stop_requested; q++) {
        struct queue_entry *e = &s->queue[q];
        if (buf_read_file(&in, e->path) < 0)
            die("cannot read %s", e->path);
        fprintf(stderr, "diff-dock: seed %s\n", e->path);

        /* A seed is a real molecule, so it must pass the plausibility check. If it does
         * not, the check is too strict and would wrongly suppress divergence findings. */
        struct plaus pl;
        plausibility_check(&in, e->ext, &pl);
        if (!pl.ok)
            warn("seed %s is implausible (%s): the check is too strict, divergence "
                 "findings will be suppressed", e->path, pl.why);

        evaluate(s, &in, e->ext, a, &pl);
        stats_show(s, a, 1);

        char path[PATH_MAX + 32];
        snprintf(path, sizeof path, "%s/.work/input%s", s->out_dir, e->ext);
        run_all(s, path, b);
        for (int i = 0; i < s->ndockers && !stop_requested; i++) {
            if (a[i].st != b[i].st || a[i].has_score != b[i].has_score ||
                (a[i].has_score && a[i].score != b[i].score) || a[i].atoms != b[i].atoms)
                warn("%s is NOT deterministic on %s (run 1: %s score=%g, run 2: %s score=%g)",
                     s->dockers[i].name, e->path, status_name(a[i].st), a[i].score,
                     status_name(b[i].st), b[i].score);
        }
    }
    free(in.d);
}

static void fuzz_loop(struct state *s)
{
    struct result res[MAX_DOCKERS];
    struct buf parent = {0}, child = {0};
    size_t cur = 0;

    while (!stop_requested && (!s->max_execs || s->execs < s->max_execs)) {
        /* Round-robin over the queue; new entries get their turn as the loop wraps. */
        struct queue_entry *e = &s->queue[cur++ % s->nqueue];
        e->fuzzed++;
        uint32_t parent_id = e->id;
        char ext[sizeof e->ext];
        memcpy(ext, e->ext, sizeof ext);   /* queue_add may realloc the queue */
        if (buf_read_file(&parent, e->path) < 0)
            die("cannot read %s", e->path);

        for (int m = 0; m < s->mutants_per_pick && !stop_requested; m++) {
            if (s->max_execs && s->execs >= s->max_execs)
                break;

            /* By default, keep re-mutating until the molecule is possible: an impossible
             * one costs a full docking run and can only produce findings the divergence
             * oracles have to throw away. Since every queue entry is then possible too,
             * most mutants pass first try. Under -a the first mutant is used as-is,
             * because impossible input is how parser bugs are found. */
            struct plaus pl;
            for (int try = 0; try < PLAUS_RETRIES; try++) {
                buf_reserve(&child, parent.len);
                memcpy(child.d, parent.d, parent.len);
                child.len = parent.len;
                mutate(s, &child);
                plausibility_check(&child, ext, &pl);
                if (pl.ok)
                    break;
                s->implausible++;
                if (!s->require_plausible)
                    break;
            }
            if (!pl.ok && s->require_plausible)
                continue;   /* this parent keeps producing impossible mutants; move on */

            if (evaluate(s, &child, ext, res, &pl))
                queue_add(s, &child, ext, parent_id, "new");
            stats_show(s, res, 0);
        }
    }
    free(parent.d);
    free(child.d);
}

int main(int argc, char **argv)
{
    static struct state s;   /* large (maps): keep it off the stack */

    init_parse_args(&s, argc, argv);
    init_dirs(&s);
    init_load_seeds(&s);

    struct sigaction sa = {.sa_handler = on_signal};
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    s.start_ms = s.last_new_ms = now_ms();
    calibrate_seeds(&s);
    fuzz_loop(&s);

    stats_write(&s);
    stats_final(&s);
    return 0;
}
