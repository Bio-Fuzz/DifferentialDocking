/* Parse adapter output (key=value lines) and stderr into a result struct. */
#include "diff-dock.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static enum status parse_status(const char *v)
{
    if (!strcmp(v, "ok")) return ST_OK;
    if (!strcmp(v, "parse_error")) return ST_PARSE_ERROR;
    if (!strcmp(v, "crash")) return ST_CRASH;
    if (!strcmp(v, "timeout")) return ST_TIMEOUT;
    return ST_ADAPTER_ERROR;
}

/* Normalize stderr so that the same message with different numbers, paths or PIDs hashes
 * the same: digit runs become '#', tokens starting with '/' become "<path>", and quoted
 * strings (usually echoed input values) become "<q>". */
static void hash_stderr(const char *path, struct result *r)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    static char raw[ERR_CAP + 1], norm[ERR_CAP + 1];
    size_t n = fread(raw, 1, ERR_CAP, f), m = 0;
    fclose(f);
    raw[n] = '\0';

    for (size_t i = 0; i < n; i++) {
        char c = raw[i];
        if (c == '"') {
            size_t close = i + 1;
            while (close < n && raw[close] != '"' && raw[close] != '\n')
                close++;
            if (close < n && raw[close] == '"') {
                memcpy(norm + m, "\"<q>\"", 5);
                m += 5;
                i = close;
                continue;
            }
            norm[m++] = c;
        } else if (isdigit((unsigned char)c)) {
            while (i + 1 < n && isdigit((unsigned char)raw[i + 1]))
                i++;
            norm[m++] = '#';
        } else if (c == '/' && (i == 0 || isspace((unsigned char)raw[i - 1]) || raw[i - 1] == '\'' ||
                                raw[i - 1] == '"' || raw[i - 1] == '-' || raw[i - 1] == '=')) {
            while (i + 1 < n && !isspace((unsigned char)raw[i + 1]) && raw[i + 1] != '\'' &&
                   raw[i + 1] != '"')
                i++;
            memcpy(norm + m, "<path>", 6);
            m += 6;
        } else {
            norm[m++] = c;
        }
        if (m > ERR_CAP - 8)
            break;
    }
    r->err_hash = m ? hash32(norm, m, 0x5eed) : 0;

    /* First non-empty line, for status output and reports. */
    const char *line = raw;
    while (*line == '\n')
        line++;
    size_t len = strcspn(line, "\n");
    if (len >= sizeof r->err_line)
        len = sizeof r->err_line - 1;
    memcpy(r->err_line, line, len);
    r->err_line[len] = '\0';
}

void parse_result(const struct docker *d, struct result *r)
{
    memset(r, 0, sizeof *r);
    r->st = ST_ADAPTER_ERROR;   /* no status line = broken adapter */
    r->poses = r->atoms = -1;
    hash_stderr(d->err_path, r);

    FILE *f = fopen(d->out_path, "r");
    if (!f)
        return;
    char line[PATH_MAX + 64];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        char *end;
        if (!strcmp(k, "status")) {
            r->st = parse_status(v);
        } else if (!strcmp(k, "score")) {
            r->score = strtod(v, &end);
            r->has_score = end != v;
        } else if (!strcmp(k, "poses")) {
            r->poses = strtol(v, &end, 10);
            if (end == v) r->poses = -1;
        } else if (!strcmp(k, "atoms")) {
            r->atoms = strtol(v, &end, 10);
            if (end == v) r->atoms = -1;
        } else if (!strcmp(k, "pose") && strlen(v) < sizeof r->pose) {
            strcpy(r->pose, v);
        }
    }
    fclose(f);
}

/* Read x/y/z of every ATOM/HETATM record up to the first ENDMDL (the best pose).
 * PDB and PDBQT both keep coordinates in fixed columns 31-38, 39-46, 47-54.
 * Returns 0 on success, -1 if the file is missing or a record is malformed. */
int read_pose(const char *path, double **xyz, size_t *n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t cap = 256, cnt = 0;
    double *p = malloc(cap * 3 * sizeof *p);
    char line[512];
    int rc = 0;
    while (p && fgets(line, sizeof line, f)) {
        if (!strncmp(line, "ENDMDL", 6))
            break;
        if (strncmp(line, "ATOM  ", 6) && strncmp(line, "HETATM", 6))
            continue;
        if (strlen(line) < 54) {
            rc = -1;
            break;
        }
        if (cnt == cap) {
            cap *= 2;
            double *q = realloc(p, cap * 3 * sizeof *p);
            if (!q) {
                rc = -1;
                break;
            }
            p = q;
        }
        for (int k = 0; k < 3; k++) {
            char col[9];
            memcpy(col, line + 30 + 8 * k, 8);
            col[8] = '\0';
            char *end;
            p[cnt * 3 + k] = strtod(col, &end);
            if (end == col)
                rc = -1;
        }
        cnt++;
    }
    fclose(f);
    if (!p || rc < 0) {
        free(p);
        return -1;
    }
    *xyz = p;
    *n = cnt;
    return 0;
}
