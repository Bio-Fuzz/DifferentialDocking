/* Load config (command line), corpus, and set up the output directories. */
#include "diff-dock.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void usage(const char *argv0)
{
    fprintf(stderr,
        "usage: %s -i <seed dir> -o <out dir> -r <receptor> -c <config> -d <name>=<adapter> ...\n"
        "\n"
        "  -d name=path[:group]  docker adapter (repeat, up to %d). Dockers with the same\n"
        "                        group number > 0 are related: their raw scores are compared.\n"
        "  -t secs               per-input timeout for all adapters together (default 120)\n"
        "  -s seed               RNG seed (default 1)\n"
        "  -S delta              oracle: score delta within a group (default 3.0, 0 = off)\n"
        "  -R angstrom           oracle: pose RMSD between any two dockers (default 0 = off)\n"
        "  -m n                  mutants per queue pick (default 8)\n"
        "  -n execs              stop after this many executions (default 0 = never)\n"
        "  -a                    also run physically impossible molecules. Costs a full\n"
        "                        docking run each, but it is what finds parser and\n"
        "                        memory-safety bugs (default: skip them pre-dock)\n"
        "  -V file               print the plausibility verdict for one file and exit\n",
        argv0, MAX_DOCKERS);
    exit(2);
}

/* -V: report whether one file's molecule is possible. Exits 0 if it is, 1 if not, so it
 * can be used to check the corpus from a script. */
static void verdict_and_exit(const char *path)
{
    struct buf b = {0};
    if (buf_read_file(&b, path) < 0)
        die("cannot read %s", path);
    struct plaus p;
    plausibility_check(&b, file_ext(path), &p);
    printf("%s: %s%s%s\n", path, p.ok ? "plausible" : "implausible",
           p.ok ? "" : ": ", p.ok ? "" : p.why);
    free(b.d);
    exit(p.ok ? 0 : 1);
}

static void copy_str(char *dst, size_t cap, const char *src, const char *what)
{
    if (strlen(src) >= cap)
        die("%s too long: %s", what, src);
    strcpy(dst, src);
}

static void add_docker(struct state *s, char *spec)
{
    if (s->ndockers == MAX_DOCKERS)
        die("too many dockers (max %d)", MAX_DOCKERS);
    struct docker *d = &s->dockers[s->ndockers];
    char *eq = strchr(spec, '=');
    if (!eq || eq == spec)
        die("bad -d '%s', expected name=path[:group]", spec);
    *eq = '\0';
    char *path = eq + 1, *colon = strrchr(path, ':');
    if (colon) {
        *colon = '\0';
        d->group = atoi(colon + 1);
    }
    copy_str(d->name, sizeof d->name, spec, "docker name");
    for (const char *c = d->name; *c; c++)
        if (!strchr("abcdefghijklmnopqrstuvwxyz0123456789_-", *c))
            die("docker name '%s': use [a-z0-9_-] only", d->name);
    if (!realpath(path, d->adapter))
        die("adapter %s: %s", path, strerror(errno));
    if (access(d->adapter, X_OK) < 0)
        die("adapter %s is not executable", d->adapter);
    s->ndockers++;
}

void init_parse_args(struct state *s, int argc, char **argv)
{
    int opt;
    s->timeout_s = 120;
    s->rng = 1;
    s->score_thresh = 3.0;
    s->mutants_per_pick = 8;
    /* Default: don't waste a docking run on a molecule that cannot exist. -a turns that
     * off for parser and memory-safety hunting, where impossible input is the point. */
    s->require_plausible = 1;

    while ((opt = getopt(argc, argv, "i:o:r:c:d:t:s:S:R:m:n:aV:h")) != -1) {
        switch (opt) {
        case 'i': copy_str(s->in_dir, sizeof s->in_dir, optarg, "-i"); break;
        case 'o': copy_str(s->out_dir, sizeof s->out_dir, optarg, "-o"); break;
        case 'r': copy_str(s->receptor, sizeof s->receptor, optarg, "-r"); break;
        case 'c': copy_str(s->config, sizeof s->config, optarg, "-c"); break;
        case 'd': add_docker(s, optarg); break;
        case 't': s->timeout_s = (unsigned)strtoul(optarg, NULL, 10); break;
        case 's': s->rng = strtoull(optarg, NULL, 10); break;
        case 'S': s->score_thresh = strtod(optarg, NULL); break;
        case 'R': s->rmsd_thresh = strtod(optarg, NULL); break;
        case 'm': s->mutants_per_pick = atoi(optarg); break;
        case 'n': s->max_execs = strtoull(optarg, NULL, 10); break;
        case 'a': s->require_plausible = 0; break;
        case 'V': verdict_and_exit(optarg); break;
        default: usage(argv[0]);
        }
    }
    if (!*s->in_dir || !*s->out_dir || !*s->receptor || !*s->config || s->ndockers < 2)
        usage(argv[0]);
    if (!s->rng)
        s->rng = 1;   /* xorshift state must be non-zero */
    if (s->timeout_s == 0 || s->mutants_per_pick < 1)
        die("-t and -m must be positive");
    if (access(s->receptor, R_OK) < 0 || access(s->config, R_OK) < 0)
        die("cannot read receptor %s or config %s", s->receptor, s->config);
}

static void mkdir_or_die(const char *path)
{
    if (mkdir(path, 0755) < 0 && errno != EEXIST)
        die("mkdir %s: %s", path, strerror(errno));
}

void init_dirs(struct state *s)
{
    char p[PATH_MAX / 2 + 128];   /* out_dir + short suffixes */
    snprintf(p, sizeof p, "%s/queue", s->out_dir);
    if (access(p, F_OK) == 0)
        die("%s already holds a campaign; pick a new -o or remove it", s->out_dir);

    mkdir_or_die(s->out_dir);
    mkdir_or_die(p);
    snprintf(p, sizeof p, "%s/findings", s->out_dir);
    mkdir_or_die(p);
    snprintf(p, sizeof p, "%s/.work", s->out_dir);
    mkdir_or_die(p);

    for (int i = 0; i < s->ndockers; i++) {
        struct docker *d = &s->dockers[i];
        for (int j = 0; j < i; j++)
            if (!strcmp(d->name, s->dockers[j].name))
                die("docker name %s used twice", d->name);
        snprintf(p, sizeof p, "%s/.work/%s", s->out_dir, d->name);
        strcpy(d->workdir, p);
        snprintf(d->out_path, sizeof d->out_path, "%s.stdout", p);
        snprintf(d->err_path, sizeof d->err_path, "%s.stderr", p);
    }
}

/* ---- buffers and files ---- */

void buf_reserve(struct buf *b, size_t n)
{
    if (n <= b->cap)
        return;
    size_t cap = b->cap ? b->cap : 4096;
    while (cap < n)
        cap *= 2;
    char *d = realloc(b->d, cap);
    if (!d)
        die("out of memory");
    b->d = d;
    b->cap = cap;
}

int buf_read_file(struct buf *b, const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    b->len = 0;
    for (;;) {
        buf_reserve(b, b->len + 65536);
        ssize_t n = read(fd, b->d + b->len, b->cap - b->len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            close(fd);
            return n < 0 ? -1 : 0;
        }
        b->len += (size_t)n;
    }
}

int buf_write_file(const struct buf *b, const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    size_t off = 0;
    while (off < b->len) {
        ssize_t n = write(fd, b->d + off, b->len - off);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            close(fd);
            return -1;
        }
        off += (size_t)n;
    }
    return close(fd);
}

int copy_file(const char *src, const char *dst)
{
    struct buf b = {0};
    int rc = buf_read_file(&b, src);
    if (rc == 0)
        rc = buf_write_file(&b, dst);
    free(b.d);
    return rc;
}

static int rm_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st; (void)flag; (void)ftw;
    return remove(path) < 0 && errno != ENOENT ? -1 : 0;
}

int rm_rf(const char *path)
{
    if (access(path, F_OK) < 0)
        return 0;
    return nftw(path, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

const char *file_ext(const char *path)
{
    const char *base = strrchr(path, '/');
    const char *dot = strrchr(base ? base : path, '.');
    return dot && strlen(dot) < 16 ? dot : "";
}

/* ---- queue ---- */

struct queue_entry *queue_add(struct state *s, const struct buf *b, const char *ext,
                              uint32_t parent, const char *tag)
{
    if (s->nqueue == s->qcap) {
        s->qcap = s->qcap ? s->qcap * 2 : 64;
        s->queue = realloc(s->queue, s->qcap * sizeof *s->queue);
        if (!s->queue)
            die("out of memory");
    }
    struct queue_entry *e = &s->queue[s->nqueue];
    memset(e, 0, sizeof *e);
    e->id = (uint32_t)s->nqueue;
    e->parent = parent;
    strcpy(e->ext, ext);
    snprintf(e->path, sizeof e->path, "%s/queue/id:%06u,src:%06u,%s%s", s->out_dir, e->id,
             parent, tag, ext);
    if (buf_write_file(b, e->path) < 0)
        die("cannot write %s", e->path);
    s->nqueue++;
    return e;
}

void init_load_seeds(struct state *s)
{
    /* Sort names so the queue order (and thus the campaign) is reproducible. */
    struct dirent **names;
    int n = scandir(s->in_dir, &names, NULL, alphasort);
    if (n < 0)
        die("cannot open seed dir %s: %s", s->in_dir, strerror(errno));

    struct buf b = {0};
    for (int i = 0; i < n; i++) {
        char path[PATH_MAX + 256];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", s->in_dir, names[i]->d_name);
        if (names[i]->d_name[0] != '.' && stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            if (st.st_size == 0 || st.st_size > DD_MAX_INPUT)
                warn("skipping seed %s (empty or > %d bytes)", path, DD_MAX_INPUT);
            else if (buf_read_file(&b, path) == 0)
                queue_add(s, &b, file_ext(path), 0, "seed");
        }
        free(names[i]);
    }
    free(names);
    free(b.d);
    if (!s->nqueue)
        die("no seeds in %s", s->in_dir);
}
