/* diff-dock: differential fuzzer for protein docking tools. */
#ifndef DIFF_DOCK_H
#define DIFF_DOCK_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_DOCKERS   8
#define DD_MAX_INPUT     (1 << 20)        /* largest fuzz input we keep, bytes */
#define MAP_SIZE      (1 << 16)        /* novelty map entries (feature IDs are hashed into it) */
#define MAX_FEATURES  256              /* features produced by one execution */
#define ERR_CAP       (64 * 1024)      /* stderr bytes read per docker */

enum status { ST_NONE, ST_OK, ST_PARSE_ERROR, ST_CRASH, ST_TIMEOUT, ST_ADAPTER_ERROR };

/* Growable byte buffer; one fuzz input. */
struct buf {
    char *d;
    size_t len, cap;
};

/* One docker = one adapter script. */
struct docker {
    char name[64];
    char adapter[PATH_MAX];
    int group;                 /* score group: raw scores compared only within a group (>0) */
    char workdir[PATH_MAX];    /* out/.work/<name>/ */
    char out_path[PATH_MAX];   /* out/.work/<name>.stdout */
    char err_path[PATH_MAX];   /* out/.work/<name>.stderr */
};

/* Parsed adapter output for one docker on one input. */
struct result {
    enum status st;
    int has_score;
    double score;
    long poses, atoms;         /* -1 = not reported */
    char pose[PATH_MAX];       /* "" = no pose */
    uint32_t err_hash;         /* hash of normalized stderr, 0 = empty */
    char err_line[160];        /* first stderr line, for humans */
    double secs;
};

/* Verdict on whether one input's molecule is physically possible. Crashes are reported
 * either way; score/RMSD divergence is only reported when ok, because an impossible
 * molecule has no correct score to disagree about. */
struct plaus {
    int ok;
    char why[64];              /* "" when ok, else e.g. "atom-clash" */
};

struct queue_entry {
    char path[PATH_MAX];
    char ext[16];              /* file extension incl. dot, e.g. ".pdbqt" */
    uint32_t id, parent;
    uint64_t fuzzed;           /* times picked as a parent */
};

struct state {
    /* config */
    char in_dir[PATH_MAX], receptor[PATH_MAX], config[PATH_MAX];
    char out_dir[PATH_MAX / 2];   /* half: every path derived from it fits in PATH_MAX */
    struct docker dockers[MAX_DOCKERS];
    int ndockers;
    unsigned timeout_s;
    uint64_t rng;
    double score_thresh;       /* oracle: |score delta| within a group, 0 = off */
    double rmsd_thresh;        /* oracle: pose RMSD between any pair, 0 = off */
    uint64_t max_execs;        /* 0 = unlimited */
    int mutants_per_pick;
    int require_plausible;     /* default 1; -a runs impossible molecules too */

    /* queue */
    struct queue_entry *queue;
    size_t nqueue, qcap;

    /* novelty maps: features (feedback) and finding signatures (dedup) */
    uint8_t map[MAP_SIZE];
    uint8_t sigs[MAP_SIZE];

    /* stats */
    uint64_t execs, findings, dup_findings, features, adapter_errors, implausible;
    uint64_t start_ms, last_find_ms, last_new_ms;
    unsigned st_count[ST_ADAPTER_ERROR + 1];
};

extern volatile int stop_requested;

/* diff-dock.c */
void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
void warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint64_t now_ms(void);
uint64_t rnd(struct state *s, uint64_t n);                 /* uniform in [0, n) */
uint32_t hash32(const void *p, size_t n, uint32_t seed);   /* FNV-1a */

/* diff-dock-init.c */
void init_parse_args(struct state *s, int argc, char **argv);
void init_dirs(struct state *s);
void init_load_seeds(struct state *s);
int  buf_read_file(struct buf *b, const char *path);
int  buf_write_file(const struct buf *b, const char *path);
void buf_reserve(struct buf *b, size_t n);
int  copy_file(const char *src, const char *dst);
int  rm_rf(const char *path);
const char *file_ext(const char *path);
struct queue_entry *queue_add(struct state *s, const struct buf *b, const char *ext,
                              uint32_t parent, const char *tag);

/* diff-dock-mutate.c */
void mutate(struct state *s, struct buf *b);

/* diff-dock-run.c */
void run_all(struct state *s, const char *input, struct result *res);
const char *status_name(enum status st);

/* diff-dock-parse.c */
void parse_result(const struct docker *d, struct result *r);
int  read_pose(const char *path, double **xyz, size_t *n);

/* diff-dock-plausibility.c */
void plausibility_check(const struct buf *in, const char *ext, struct plaus *p);

/* diff-dock-feedback.c */
size_t feedback_features(const struct state *s, const struct result *res,
                         const struct plaus *p, uint32_t *feat);
double pose_rmsd(const struct result *a, const struct result *b);   /* <0 = not comparable */

/* diff-dock-bitmap.c */
int  bitmap_add(uint8_t *map, const uint32_t *ids, size_t n);       /* returns # new IDs */
int  bitmap_test_and_set(uint8_t *map, uint32_t id);                /* 1 if newly set */

/* diff-dock-oracle.c */
int  oracle_check(struct state *s, const struct buf *input, const char *ext,
                  const struct result *res, const struct plaus *p);

/* diff-dock-stats.c */
void stats_show(struct state *s, const struct result *res, int force);
void stats_write(const struct state *s);
void stats_final(const struct state *s);

#endif
