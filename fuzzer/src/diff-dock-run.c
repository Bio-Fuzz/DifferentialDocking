/* Run every adapter on one input, in parallel, each in its own process group.
 * On timeout (or once an adapter exits) the whole group is killed, so stray
 * docker processes never outlive their run. */
#include "diff-dock.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *status_name(enum status st)
{
    switch (st) {
    case ST_OK: return "ok";
    case ST_PARSE_ERROR: return "parse_error";
    case ST_CRASH: return "crash";
    case ST_TIMEOUT: return "timeout";
    case ST_ADAPTER_ERROR: return "adapter_error";
    default: return "none";
    }
}

static pid_t spawn(const struct state *s, const struct docker *d, const char *input)
{
    if (rm_rf(d->workdir) < 0 || mkdir(d->workdir, 0755) < 0)
        die("cannot reset workdir %s: %s", d->workdir, strerror(errno));

    pid_t pid = fork();
    if (pid < 0)
        die("fork: %s", strerror(errno));
    if (pid == 0) {
        setpgid(0, 0);
        int in = open("/dev/null", O_RDONLY);
        int out = open(d->out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int err = open(d->err_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in < 0 || out < 0 || err < 0)
            _exit(127);
        dup2(in, 0);
        dup2(out, 1);
        dup2(err, 2);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        execl(d->adapter, d->adapter, s->receptor, input, s->config, d->workdir, (char *)NULL);
        _exit(127);
    }
    setpgid(pid, pid);   /* also in the parent: no race with the kill below */
    return pid;
}

void run_all(struct state *s, const char *input, struct result *res)
{
    pid_t pids[MAX_DOCKERS];
    uint64_t t0 = now_ms(), deadline = t0 + (uint64_t)s->timeout_s * 1000;
    int running = s->ndockers;

    for (int i = 0; i < s->ndockers; i++) {
        memset(&res[i], 0, sizeof res[i]);
        pids[i] = spawn(s, &s->dockers[i], input);
    }

    while (running > 0) {
        int wst;
        pid_t pid = waitpid(-1, &wst, WNOHANG);
        if (pid < 0 && errno != EINTR)
            die("waitpid: %s", strerror(errno));

        if (pid > 0) {
            for (int i = 0; i < s->ndockers; i++) {
                if (pids[i] != pid)
                    continue;
                kill(-pid, SIGKILL);   /* reap anything the adapter left behind */

                /* Status from the adapter's own exit: timeout (we killed it), crash
                 * (killed by a signal), adapter error (non-zero exit), else as printed. */
                enum status forced = ST_NONE;
                if (res[i].st == ST_TIMEOUT)
                    forced = ST_TIMEOUT;
                else if (WIFSIGNALED(wst))
                    forced = ST_CRASH;
                else if (WEXITSTATUS(wst) != 0)
                    forced = ST_ADAPTER_ERROR;
                parse_result(&s->dockers[i], &res[i]);   /* stderr hash is useful in all cases */
                if (forced != ST_NONE) {
                    res[i].st = forced;
                    res[i].has_score = 0;
                    res[i].pose[0] = '\0';
                }
                res[i].secs = (double)(now_ms() - t0) / 1000.0;
                pids[i] = 0;
                running--;
            }
            continue;
        }

        if (stop_requested || now_ms() >= deadline) {
            for (int i = 0; i < s->ndockers; i++)
                if (pids[i] > 0 && res[i].st != ST_TIMEOUT) {
                    kill(-pids[i], SIGKILL);
                    res[i].st = ST_TIMEOUT;
                }
        }
        struct timespec ts = {0, 5 * 1000 * 1000};   /* 5 ms: dockers run for seconds */
        nanosleep(&ts, NULL);
    }
}
