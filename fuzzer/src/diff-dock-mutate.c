/* Mutators for text structure files (PDB / PDBQT).
 *
 * These formats are line-oriented with fixed columns (e.g. x/y/z coordinates live in
 * columns 31-54 of ATOM/HETATM lines), so besides byte-level havoc we mutate whole lines
 * and numbers. Numbers are either nudged (keeping the column width, so the file still
 * parses but the molecule changes shape) or replaced by "interesting" values. */
#include "diff-dock.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char *interesting_nums[] = {
    "0", "-0", "1", "-1", "0.000", "nan", "-nan", "inf", "-inf", "1e38", "-1e38", "1e-45",
    "99999.999", "-9999.999", "2147483647", "-2147483648", "4294967296", "", " ", "1e", ".",
};
static const char interesting_chars[] = " -.0+9eE\n\t\r#X";

/* Replace b[off, off+len) with rep[0, rlen). */
static void splice(struct buf *b, size_t off, size_t len, const char *rep, size_t rlen)
{
    if (b->len - len + rlen > DD_MAX_INPUT)
        return;
    buf_reserve(b, b->len - len + rlen);
    memmove(b->d + off + rlen, b->d + off + len, b->len - off - len);
    memcpy(b->d + off, rep, rlen);
    b->len = b->len - len + rlen;
}

/* Byte range [*start, *end) of the line containing offset 'at' (end includes '\n'). */
static void line_at(const struct buf *b, size_t at, size_t *start, size_t *end)
{
    size_t s = at, e = at;
    while (s > 0 && b->d[s - 1] != '\n')
        s--;
    while (e < b->len && b->d[e] != '\n')
        e++;
    if (e < b->len)
        e++;
    *start = s;
    *end = e;
}

static void random_line(struct state *s, const struct buf *b, size_t *start, size_t *end)
{
    line_at(b, rnd(s, b->len), start, end);
}

static int is_num_char(char c)
{
    return isdigit((unsigned char)c) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E';
}

/* Find a number at or after a random offset. Returns 0 if none. */
static int random_number(struct state *s, const struct buf *b, size_t *start, size_t *end)
{
    size_t i = rnd(s, b->len), tries = 0;
    while (tries++ < b->len && !isdigit((unsigned char)b->d[i]))
        i = (i + 1) % b->len;
    if (!isdigit((unsigned char)b->d[i]))
        return 0;
    size_t st = i, en = i;
    while (st > 0 && is_num_char(b->d[st - 1]))
        st--;
    while (en < b->len && is_num_char(b->d[en]))
        en++;
    *start = st;
    *end = en;
    return 1;
}

static void mut_number(struct state *s, struct buf *b)
{
    size_t st, en;
    if (!random_number(s, b, &st, &en))
        return;
    char rep[64];
    size_t width = en - st;

    if (rnd(s, 5)) {
        /* Nudge, keeping the width so fixed-column parsers still accept the line. */
        char tmp[64];
        size_t n = width < sizeof tmp - 1 ? width : sizeof tmp - 1;
        memcpy(tmp, b->d + st, n);
        tmp[n] = '\0';
        double v = strtod(tmp, NULL);
        const char *dot = memchr(tmp, '.', n);
        int prec = dot ? (int)(n - (size_t)(dot - tmp) - 1) : 0;
        static const double deltas[] = {0.001, 0.01, 0.1, 0.5, 1, 2, 5, 10, 100, 1000};
        double d = deltas[rnd(s, sizeof deltas / sizeof *deltas)];
        switch (rnd(s, 4)) {
        case 0: v += d; break;
        case 1: v -= d; break;
        case 2: v *= -1; break;
        default: v *= (double)(rnd(s, 2001)) / 1000.0; break;   /* scale by [0, 2] */
        }
        snprintf(rep, sizeof rep, "%*.*f", (int)width, prec, v);
    } else {
        const char *r = interesting_nums[rnd(s, sizeof interesting_nums / sizeof *interesting_nums)];
        /* Pad to the old width half of the time (keeps columns aligned). */
        if (rnd(s, 2))
            snprintf(rep, sizeof rep, "%*s", (int)width, r);
        else
            snprintf(rep, sizeof rep, "%s", r);
    }
    splice(b, st, width, rep, strlen(rep));
}

static void mut_line(struct state *s, struct buf *b, const struct buf *other)
{
    size_t s1, e1, s2, e2;
    random_line(s, b, &s1, &e1);
    switch (rnd(s, 5)) {
    case 0:   /* delete line */
        splice(b, s1, e1 - s1, "", 0);
        break;
    case 1: { /* duplicate line */
        char *copy = malloc(e1 - s1);
        if (!copy)
            die("out of memory");
        memcpy(copy, b->d + s1, e1 - s1);
        splice(b, e1, 0, copy, e1 - s1);
        free(copy);
        break;
    }
    case 2: { /* swap two lines (copy the lower one, then the upper one) */
        random_line(s, b, &s2, &e2);
        if (s2 == s1)
            break;
        if (s2 < s1) {
            size_t t = s1; s1 = s2; s2 = t;
            t = e1; e1 = e2; e2 = t;
        }
        size_t l1 = e1 - s1, l2 = e2 - s2;
        char *a = malloc(l1), *c = malloc(l2);
        if (!a || !c)
            die("out of memory");
        memcpy(a, b->d + s1, l1);
        memcpy(c, b->d + s2, l2);
        splice(b, s2, l2, a, l1);   /* upper first: offsets of the lower line stay valid */
        splice(b, s1, l1, c, l2);
        free(a);
        free(c);
        break;
    }
    case 3:   /* truncate the file at this line */
        b->len = s1;
        break;
    default:  /* insert a line from another queue entry (splicing) */
        if (other && other->len) {
            random_line(s, other, &s2, &e2);
            splice(b, s1, 0, other->d + s2, e2 - s2);
        }
        break;
    }
}

static void mut_bytes(struct state *s, struct buf *b)
{
    size_t i = rnd(s, b->len);
    switch (rnd(s, 4)) {
    case 0: b->d[i] ^= (char)(1u << rnd(s, 8)); break;
    case 1: b->d[i] = interesting_chars[rnd(s, sizeof interesting_chars - 1)]; break;
    case 2: splice(b, i, 1, "", 0); break;
    default: {
        char c = interesting_chars[rnd(s, sizeof interesting_chars - 1)];
        splice(b, i, 0, &c, 1);
        break;
    }
    }
}

void mutate(struct state *s, struct buf *b)
{
    /* A random other queue entry, for line splicing. */
    static struct buf other;
    other.len = 0;
    if (s->nqueue > 1 && !rnd(s, 4))
        buf_read_file(&other, s->queue[rnd(s, s->nqueue)].path);

    /* Usually 1-2 mutations, so most mutants still parse and reach the docking code;
     * sometimes stack up to 8 (AFL-style havoc) to shake out parser bugs. */
    unsigned n = rnd(s, 4) ? 1 + (unsigned)rnd(s, 2) : 1u << rnd(s, 4);
    for (unsigned k = 0; k < n; k++) {
        if (b->len == 0) {
            splice(b, 0, 0, "\n", 1);
            continue;
        }
        unsigned r = (unsigned)rnd(s, 10);
        if (r < 6)
            mut_number(s, b);
        else if (r < 9)
            mut_line(s, b, &other);
        else
            mut_bytes(s, b);
    }
}
