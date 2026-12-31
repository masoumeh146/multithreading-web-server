#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "http.h"

#define MAX_PENDING 128          
#define HEADER_TIMEOUT_MS 5000
#define SEND_TIMEOUT_S 10

typedef struct {
    int fd;
    long long deadline_ms;
    size_t len;
    char buf[MAX_HEADER + 1];
} pending_t;

typedef struct {
    server_t *srv;
    int id;
} worker_arg_t;

static server_t server;

static void die(const char *msg)
{
    fprintf(stderr, "wserver: %s\n", msg);
    exit(EXIT_FAILURE);
}

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static long parse_number(const char *s, const char *name, long min, long max)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || end == s || *end != '\0' || v < min || v > max) {
        fprintf(stderr, "wserver: invalid %s '%s' (allowed: %ld..%ld)\n", name, s, min, max);
        exit(EXIT_FAILURE);
    }
    return v;
}

static void *worker(void *p)
{
    worker_arg_t *arg = p;
    server_t *srv = arg->srv;
    for (;;) {
        request_t *r = queue_pop(&srv->queue);
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        double wait_ms = (double)(t.tv_sec - r->enqueued.tv_sec) * 1e3 +
                         (double)(t.tv_nsec - r->enqueued.tv_nsec) / 1e6;
        stats_request(&srv->stats, arg->id, wait_ms);
        http_handle(srv, r);
        free(r);
    }
    return NULL;
}

static int open_listener(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0)
        die("cannot create socket");
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in addr = { .sin_family = AF_INET,
                                .sin_port = htons((unsigned short)port),
                                .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("wserver: bind");
        exit(EXIT_FAILURE);
    }
    if (listen(fd, SOMAXCONN) < 0)
        die("cannot listen");
    return fd;
}

static int read_header(pending_t *p)
{
    ssize_t n = recv(p->fd, p->buf + p->len, MAX_HEADER - p->len, MSG_DONTWAIT);
    if (n < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    if (n == 0)
        return -1;
    p->len += (size_t)n;
    p->buf[p->len] = '\0';
    if (strstr(p->buf, "\r\n\r\n") || strstr(p->buf, "\n\n"))
        return 1;
    if (p->len == MAX_HEADER) {
        p->buf[0] = '\0';
        return 1;
    }
    return 0;
}


static void dispatch(server_t *srv, const pending_t *p)
{
    request_t *r = malloc(sizeof *r);
    if (!r) {
        close(p->fd);
        return;
    }
    r->fd = p->fd;
    http_parse(srv, p->buf, r);
    queue_push(&srv->queue, r);
}


static void accept_loop(server_t *srv, int listener)
{
    static pending_t *pending[MAX_PENDING];
    static struct pollfd fds[MAX_PENDING + 1];
    int count = 0;
    int accept_paused = 0;

    for (;;) {
        long long now = now_ms();
        int timeout = accept_paused ? 100 : -1;
        for (int i = 0; i < count; i++) {
            long long left = pending[i]->deadline_ms - now;
            if (left < 0)
                left = 0;
            if (timeout < 0 || left < timeout)
                timeout = (int)left;
            fds[i + 1] = (struct pollfd){ .fd = pending[i]->fd, .events = POLLIN };
        }
        fds[0] = (struct pollfd){
            .fd = (count < MAX_PENDING && !accept_paused) ? listener : -1,
            .events = POLLIN };
        accept_paused = 0;

        if (poll(fds, (nfds_t)count + 1, timeout) < 0) {
            if (errno == EINTR)
                continue;
            die("poll failed");
        }

        now = now_ms();
        int kept = 0;
        for (int i = 0; i < count; i++) { 
            pending_t *p = pending[i];
            int state = fds[i + 1].revents ? read_header(p) : 0;
            if (state == 0 && now >= p->deadline_ms)
                state = -1;
            if (state == 0) {
                pending[kept++] = p;
                continue;
            }
            if (state > 0)
                dispatch(srv, p);
            else
                close(p->fd);
            free(p);
        }
        count = kept;

        if (!(fds[0].revents & POLLIN))
            continue;
        while (count < MAX_PENDING) {
            int fd = accept(listener, NULL, NULL);
            if (fd < 0) {
                if (errno == EMFILE || errno == ENFILE || errno == ENOMEM)
                    accept_paused = 1; 
                break;
            }
            pending_t *p = malloc(sizeof *p);
            if (!p) {
                close(fd);
                break;
            }
            struct timeval tv = { .tv_sec = SEND_TIMEOUT_S };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            p->fd = fd;
            p->len = 0;
            p->buf[0] = '\0';
            p->deadline_ms = now_ms() + HEADER_TIMEOUT_MS;
            pending[count++] = p;
        }
    }
}

static void usage(void)
{
    die("usage: wserver [-d basedir] [-p port] [-t threads] [-b buffers] "
        "[-s FIFO|SFF] [-c cachekb]");
}

int main(int argc, char *argv[])
{
    const char *basedir = ".";
    int port = 10000, threads = 1, buffers = 1;
    long cache_kb = 0;
    policy_t policy = POLICY_FIFO;

    int opt;
    while ((opt = getopt(argc, argv, "d:p:t:b:s:c:")) != -1) {
        switch (opt) {
        case 'd': basedir = optarg; break;
        case 'p': port = (int)parse_number(optarg, "port", 1024, 65535); break;
        case 't': threads = (int)parse_number(optarg, "thread count", 1, 1024); break;
        case 'b': buffers = (int)parse_number(optarg, "buffer size", 1, 65536); break;
        case 'c': cache_kb = parse_number(optarg, "cache size", 0, 4L * 1024 * 1024); break;
        case 's':
            if (strcmp(optarg, "FIFO") == 0) policy = POLICY_FIFO;
            else if (strcmp(optarg, "SFF") == 0) policy = POLICY_SFF;
            else die("unknown policy (use FIFO or SFF)");
            break;
        default: usage();
        }
    }
    if (optind != argc)
        usage();

    struct stat st;
    if (stat(basedir, &st) != 0 || !S_ISDIR(st.st_mode))
        die("base directory does not exist");

    signal(SIGPIPE, SIG_IGN);

    server.basedir = basedir;
    server.cache_enabled = cache_kb > 0;
    if (queue_init(&server.queue, buffers, policy) != 0 ||
        cache_init(&server.cache, (size_t)cache_kb * 1024) != 0 ||
        stats_init(&server.stats, threads) != 0)
        die("initialization failed");

    int listener = open_listener(port);

    worker_arg_t *args = calloc((size_t)threads, sizeof *args);
    if (!args)
        die("out of memory");
    for (int i = 0; i < threads; i++) {
        args[i] = (worker_arg_t){ &server, i };
        pthread_t tid;
        if (pthread_create(&tid, NULL, worker, &args[i]) != 0)
            die("cannot create worker thread");
        pthread_detach(tid);
    }

    accept_loop(&server, listener); 
}
