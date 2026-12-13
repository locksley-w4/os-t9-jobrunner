/* Worker and limits (Botir): connect and announce capacity, receive and run
 * jobs through fork/exec, capture output, enforce timeout/cancel on the whole
 * process group, report final status/output, reap children, and clean up on
 * SIGTERM. A worker may be restarted by hand after a server restart.
 */


/*
 * worker.c  --  Team 9 -- Component 3: Worker and Limits (Botirxo'ja Baxtiyorov)
 *
 * Usage: ./worker <server-host> <port> [K]
 *
 * One single-threaded poll() loop watches:
 *   - the TCP socket to the server        (JOB / CANCEL in, REPORT / replies out)
 *   - a self-pipe fed by signal handlers  (SIGCHLD, SIGTERM/SIGINT)
 *   - the read end of every running job's output pipe
 * and uses the poll() timeout as the timer for the earliest job deadline.
 * No threads -> no locks, and every signal is handled in ordinary code,
 * not inside the handler.
 *
 * Wire format (docs/protocol.md, Server-Worker):
 *   worker -> server : HELLO <K>\n
 *   server -> worker : JOB <id> <timeout> <priority> <command>\n
 *   server -> worker : CANCEL <id>\n          worker answers SUCCESS\n | FAIL\n
 *   worker -> server : REPORT <id> <state> <code> <len>\n<len bytes of output>
 *                      state = DONE | TIMEOUT | SIGNAL | CANCELLED
 *   worker -> server : BYE\n                  (clean exit)
 *   errors           : ERR INVALID_JOB | ERR BUSY | ERR INVALID_ARGUMENT
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__has_include)
#  if __has_include("common.h")
#    include "common.h"
#  endif
#endif
#ifndef MAX_LINE
#define MAX_LINE 8192
#endif
#ifndef MAX_OUT
#define MAX_OUT 65536          /* keep at most 64 KiB of a job's output */
#endif
#define MAX_K      256
#define ID_LEN     32
#define SHUTDOWN_SECONDS 2     /* SIGTERM -> exit budget (Details 1, 4.4) */

/* Why did WE kill a job?  waitpid() cannot tell us, so we remember it. */
enum reason { R_NONE = 0, R_TIMEOUT, R_CANCEL, R_SHUTDOWN };

struct slot {
    int         used;
    char        id[ID_LEN];
    pid_t       pid;
    int         fd;            /* read end of the output pipe, -1 once EOF */
    long long   deadline_ms;   /* CLOCK_MONOTONIC */
    enum reason reason;
    char       *out;           /* captured output (first MAX_OUT bytes) */
    size_t      len;
};

static struct slot *slots;
static int  K = 1;
static int  running = 0;
static int  sock = -1;         /* -1 once the server is gone */
static int  sigpipe[2];
static int  stopping = 0;

/* ------------------------------------------------------------ helpers */

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* write everything; best effort, never raises SIGPIPE */
static int send_all(const char *buf, size_t n)
{
    if (sock < 0) return -1;
    while (n > 0) {
        ssize_t w = send(sock, buf, n, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(sock);
            sock = -1;                 /* server unreachable */
            return -1;
        }
        buf += w;
        n   -= (size_t)w;
    }
    return 0;
}

static void send_str(const char *s) { send_all(s, strlen(s)); }

static void on_signal(int sig)
{
    int e = errno;
    unsigned char b = (sig == SIGCHLD) ? 'C' : 'T';
    (void)!write(sigpipe[1], &b, 1);
    errno = e;
}

/* ------------------------------------------------------------ report */

static void send_report(struct slot *s, int st)
{
    const char *state;
    int code;

    /* THE line that makes a timeout KILLED, not DONE 0: we check the reason
     * we recorded BEFORE we look at what waitpid() says. A SIGKILLed job
     * would otherwise only ever look like "signal 9". */
    if      (s->reason == R_TIMEOUT)  { state = "TIMEOUT";   code = 0; }
    else if (s->reason == R_CANCEL)   { state = "CANCELLED"; code = 0; }
    else if (s->reason == R_SHUTDOWN) { state = "SIGNAL";    code = 9; }
    else if (WIFEXITED(st))           { state = "DONE";      code = WEXITSTATUS(st); }
    else if (WIFSIGNALED(st))         { state = "SIGNAL";    code = WTERMSIG(st); }
    else                              { state = "SIGNAL";    code = 0; }

    char head[128];
    int hn = snprintf(head, sizeof head, "REPORT %s %s %d %zu\n",
                      s->id, state, code, s->len);
    if (send_all(head, (size_t)hn) == 0 && s->len > 0)
        send_all(s->out, s->len);
}

/* ------------------------------------------------------------ output */

/* Read what is available. Keep the first MAX_OUT bytes, but keep reading
 * (and discarding) beyond that so the job never blocks on a full pipe. */
static void drain_pipe(struct slot *s)
{
    char buf[4096];
    while (s->fd >= 0) {
        ssize_t n = read(s->fd, buf, sizeof buf);
        if (n > 0) {
            size_t room = MAX_OUT - s->len;
            size_t take = (size_t)n < room ? (size_t)n : room;
            memcpy(s->out + s->len, buf, take);
            s->len += take;
        } else if (n == 0) {                 /* EOF: every writer closed */
            close(s->fd);
            s->fd = -1;
        } else if (errno == EINTR) {
            continue;
        } else {                             /* EAGAIN: nothing more now */
            break;
        }
    }
}

/* ------------------------------------------------------------ jobs */

static void finish_job(struct slot *s, int st)
{
    /* sh is dead. Kill anything it left behind in the group first (so the
     * pipe can reach EOF), then collect the last bytes. ESRCH is harmless. */
    kill(-s->pid, SIGKILL);
    drain_pipe(s);
    if (s->fd >= 0) { close(s->fd); s->fd = -1; }

    send_report(s, st);

    free(s->out);
    s->out  = NULL;
    s->used = 0;
    running--;
}

/* SIGCHLD reaper: waitpid(-1, WNOHANG) loop -> zero zombies. */
static void reap_children(void)
{
    int st;
    pid_t p;
    while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
        for (int i = 0; i < K; i++)
            if (slots[i].used && slots[i].pid == p) {
                finish_job(&slots[i], st);
                break;
            }
    }
}

/* The ONLY place in the worker that calls fork(). Returns 0 on success. */
static int run_job(const char *id, int timeout_s, const char *cmd)
{
    struct slot *s = NULL;
    for (int i = 0; i < K; i++)
        if (!slots[i].used) { s = &slots[i]; break; }
    if (!s) return -1;

    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0) return -1;     /* no inherited copies */

    char *out = malloc(MAX_OUT);
    if (!out) { close(p[0]); close(p[1]); return -1; }

    pid_t pid = fork();
    if (pid < 0) { free(out); close(p[0]); close(p[1]); return -1; }

    if (pid == 0) {
        /* ---- child ---- */
        setpgid(0, 0);                          /* own process group */
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT,  SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        alarm(0);

        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, 0); if (devnull > 2) close(devnull); }
        dup2(p[1], 1);                          /* stdout and stderr -> same */
        dup2(p[1], 2);                          /* pipe: order is preserved  */
        /* socket, self-pipe and p[0],p[1] are CLOEXEC: closed by exec.   */
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    /* ---- parent ---- */
    setpgid(pid, pid);                          /* also here: closes the race */
    close(p[1]);
    set_nonblock(p[0]);

    memset(s, 0, sizeof *s);
    s->used = 1;
    snprintf(s->id, sizeof s->id, "%s", id);
    s->pid         = pid;
    s->fd          = p[0];
    s->deadline_ms = now_ms() + (long long)timeout_s * 1000;   /* timer starts */
    s->reason      = R_NONE;
    s->out         = out;
    s->len         = 0;
    running++;
    return 0;
}

static struct slot *find_job(const char *id)
{
    for (int i = 0; i < K; i++)
        if (slots[i].used && strcmp(slots[i].id, id) == 0)
            return &slots[i];
    return NULL;
}

/* ------------------------------------------------------------ server input */

static void handle_job(char *args)
{
    /* args = "<id> <timeout> <priority> <command>" */
    char *id = args, *sp;
    if (!(sp = strchr(id, ' ')))  { send_str("ERR INVALID_JOB\n"); return; }
    *sp++ = 0;
    char *t_s = sp;
    if (!(sp = strchr(t_s, ' '))) { send_str("ERR INVALID_JOB\n"); return; }
    *sp++ = 0;
    char *p_s = sp;
    if (!(sp = strchr(p_s, ' '))) { send_str("ERR INVALID_JOB\n"); return; }
    *sp++ = 0;
    char *cmd = sp;
    if (*id == 0 || strlen(id) >= ID_LEN || *cmd == 0) {
        send_str("ERR INVALID_JOB\n");
        return;
    }

    char *e1, *e2;
    long t = strtol(t_s, &e1, 10);
    long pr = strtol(p_s, &e2, 10);
    if (*t_s == 0 || *e1 || *p_s == 0 || *e2 ||
        t < 1 || t > 86400 || pr < 0 || pr > 9) {
        send_str("ERR INVALID_ARGUMENT\n");
        return;
    }
    if (stopping || running >= K || find_job(id)) {
        send_str("ERR BUSY\n");
        return;
    }
    if (run_job(id, (int)t, cmd) < 0)
        send_str("ERR BUSY\n");
}

static void handle_cancel(char *id)
{
    struct slot *s = find_job(id);
    if (!s || s->reason != R_NONE) { send_str("FAIL\n"); return; }
    s->reason = R_CANCEL;           /* remember WHY before killing */
    kill(-s->pid, SIGKILL);         /* whole group, not just sh    */
    send_str("SUCCESS\n");          /* REPORT ... CANCELLED follows after reap */
}

static void handle_line(char *line)
{
    if (strncmp(line, "JOB ", 4) == 0)         handle_job(line + 4);
    else if (strncmp(line, "CANCEL ", 7) == 0) handle_cancel(line + 7);
    else if (*line)                            send_str("ERR INVALID_JOB\n");
}

static char   rbuf[MAX_LINE];
static size_t rlen = 0;

/* returns 0 when the server has gone away */
static int read_server(void)
{
    ssize_t n = recv(sock, rbuf + rlen, sizeof rbuf - rlen - 1, 0);
    if (n == 0) return 0;
    if (n < 0) return (errno == EINTR || errno == EAGAIN) ? 1 : 0;
    rlen += (size_t)n;

    char *start = rbuf, *nl;
    rbuf[rlen] = 0;
    while ((nl = memchr(start, '\n', rlen - (size_t)(start - rbuf)))) {
        *nl = 0;
        if (nl > start && nl[-1] == '\r') nl[-1] = 0;
        handle_line(start);
        if (sock < 0) return 0;
        start = nl + 1;
    }
    rlen -= (size_t)(start - rbuf);
    memmove(rbuf, start, rlen);
    if (rlen >= sizeof rbuf - 1) {              /* line too long: drop it */
        rlen = 0;
        send_str("ERR INVALID_JOB\n");
    }
    return 1;
}

/* ------------------------------------------------------------ shutdown */

static void begin_shutdown(void)
{
    if (stopping) return;
    stopping = 1;
    alarm(SHUTDOWN_SECONDS);        /* hard stop: never hang (default action) */
    for (int i = 0; i < K; i++)
        if (slots[i].used) {
            slots[i].reason = R_SHUTDOWN;
            kill(-slots[i].pid, SIGKILL);
        }
}

/* ------------------------------------------------------------ main */

static int connect_to(const char *host, const char *port)
{
    struct addrinfo hints, *res, *ai;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) return -1;
    int fd = -1;
    for (ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: %s <server-host> <port> [K]\n", argv[0]);
        return 2;
    }
    if (argc == 4) {
        K = atoi(argv[3]);
        if (K < 1 || K > MAX_K) {
            fprintf(stderr, "worker: K must be 1..%d\n", MAX_K);
            return 2;
        }
    }

    if (pipe2(sigpipe, O_CLOEXEC | O_NONBLOCK) < 0) { perror("pipe"); return 1; }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    slots = calloc((size_t)K, sizeof *slots);
    if (!slots) return 1;
    for (int i = 0; i < K; i++) slots[i].fd = -1;

    sock = connect_to(argv[1], argv[2]);
    if (sock < 0) {
        fprintf(stderr, "worker: cannot connect to %s:%s\n", argv[1], argv[2]);
        return 3;
    }
    printf("worker: connected to %s:%s, K=%d\n", argv[1], argv[2], K);
    fflush(stdout);

    char hello[32];
    snprintf(hello, sizeof hello, "HELLO %d\n", K);
    send_str(hello);

    struct pollfd *pf = calloc((size_t)K + 2, sizeof *pf);
    if (!pf) return 1;

    for (;;) {
        long long now = now_ms();
        long long next = -1;

        /* timers: kill every job whose time is up */
        for (int i = 0; i < K; i++) {
            struct slot *s = &slots[i];
            if (!s->used || s->reason != R_NONE) continue;
            if (now >= s->deadline_ms) {
                s->reason = R_TIMEOUT;
                kill(-s->pid, SIGKILL);
            } else if (next < 0 || s->deadline_ms - now < next) {
                next = s->deadline_ms - now;
            }
        }

        reap_children();                   /* cheap; also catches lost wakeups */
        if (stopping && running == 0) break;

        pf[0].fd = sock;     pf[0].events = POLLIN;     /* -1 is ignored */
        pf[1].fd = sigpipe[0]; pf[1].events = POLLIN;
        for (int i = 0; i < K; i++) {
            pf[2 + i].fd = slots[i].used ? slots[i].fd : -1;
            pf[2 + i].events = POLLIN;
        }

        int r = poll(pf, (nfds_t)K + 2, next < 0 ? -1 : (int)(next + 1));
        if (r < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }

        if (pf[1].revents & POLLIN) {
            char b[64];
            ssize_t n = read(sigpipe[0], b, sizeof b);
            for (ssize_t i = 0; i < n; i++)
                if (b[i] == 'T') begin_shutdown();
            reap_children();
        }

        for (int i = 0; i < K; i++)
            if (slots[i].used && slots[i].fd >= 0 &&
                (pf[2 + i].revents & (POLLIN | POLLHUP | POLLERR)))
                drain_pipe(&slots[i]);

        if (sock >= 0 && (pf[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            if (!read_server()) {
                /* Server gone: no one to report to. Kill, reap, exit. */
                if (sock >= 0) { close(sock); sock = -1; }
                fprintf(stderr, "worker: server connection lost\n");
                begin_shutdown();
            }
        }
    }

    /* everything is killed and reaped; tell the server and leave */
    send_str("BYE\n");
    if (sock >= 0) close(sock);
    alarm(0);
    printf("worker: bye\n");
    return 0;
}
