#include "http.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void set_error(request_t *r, int status)
{
    r->type = REQ_ERROR;
    r->status = status;
    r->size = 0;
}

static long parse_ms(const char *query)
{
    while (query && *query) {
        if (strncmp(query, "ms=", 3) == 0) {
            const char *p = query + 3;
            long v = 0;
            if (*p < '0' || *p > '9')
                return -1;
            for (; *p >= '0' && *p <= '9'; p++) {
                v = v * 10 + (*p - '0');
                if (v > INT_MAX)
                    return -1;
            }
            return (*p == '\0' || *p == '&') ? v : -1;
        }
        query = strchr(query, '&');
        if (query)
            query++;
    }
    return -1;
}

static void normalize(const char *in, char *out)
{
    size_t n = 0;
    while (*in) {
        while (*in == '/')
            in++;
        size_t len = strcspn(in, "/");
        if (len > 0 && !(len == 1 && in[0] == '.')) {
            out[n++] = '/';
            memcpy(out + n, in, len);
            n += len;
        }
        in += len;
        if (*in == '/' && in[strspn(in, "/")] == '\0') {
            out[n++] = '/';
            break;
        }
    }
    if (n == 0)
        out[n++] = '/';
    out[n] = '\0';
}

void http_parse(const server_t *srv, const char *header, request_t *r)
{
    char method[16], uri[MAX_URI], version[16];

    r->size = 0;
    r->path[0] = '\0';

    size_t mlen = strcspn(header, " \r\n");
    if (mlen == 0 || header[mlen] != ' ') {
        set_error(r, 400);
        return;
    }
    if (mlen != 3 || strncmp(header, "GET", 3) != 0) {
        set_error(r, 501);
        return;
    }
    if (sscanf(header, "%15s %4095s %15s", method, uri, version) != 3 ||
        uri[0] != '/' || strncmp(version, "HTTP/", 5) != 0) {
        set_error(r, 400);
        return;
    }

    char *query = strchr(uri, '?');
    if (query)
        *query++ = '\0';

    if (strstr(uri, "..")) { 
        set_error(r, 403);
        return;
    }
    if (strcmp(uri, "/stats") == 0) {
        r->type = REQ_STATS;
        return;
    }
    if (strcmp(uri, "/spin") == 0) {
        r->spin_ms = parse_ms(query);
        if (r->spin_ms < 0)
            set_error(r, 400);
        else
            r->type = REQ_SPIN;
        return;
    }

    normalize(uri, r->path);

    char full[PATH_MAX];
    struct stat st;
    if (snprintf(full, sizeof full, "%s%s", srv->basedir, r->path) >= (int)sizeof full ||
        stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
        set_error(r, 404);
        return;
    }
    r->type = REQ_FILE;
    r->size = st.st_size;
}


static int send_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1; 
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int send_header(int fd, int status, const char *type, size_t length)
{
    const char *reason = status == 200 ? "OK"
                       : status == 400 ? "Bad Request"
                       : status == 403 ? "Forbidden"
                       : status == 404 ? "Not Found"
                       : status == 501 ? "Not Implemented"
                                       : "Internal Server Error";
    char h[256];
    int n = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                     status, reason, type, length);
    return send_all(fd, h, (size_t)n);
}

static void send_text(int fd, int status, const char *body)
{
    if (send_header(fd, status, "text/plain; charset=utf-8", strlen(body)) == 0)
        send_all(fd, body, strlen(body));
}

static void send_error(int fd, int status)
{
    char body[32];
    snprintf(body, sizeof body, "Error %d\n", status);
    send_text(fd, status, body);
}

static const char *content_type(const char *path)
{
    static const char *types[][2] = {
        {".html", "text/html"}, {".htm", "text/html"}, {".txt", "text/plain"},
        {".css", "text/css"},   {".js", "text/javascript"}, {".json", "application/json"},
        {".png", "image/png"},  {".jpg", "image/jpeg"}, {".gif", "image/gif"},
    };
    const char *dot = strrchr(path, '.');
    if (dot)
        for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
            if (strcmp(dot, types[i][0]) == 0)
                return types[i][1];
    return "application/octet-stream";
}

static ssize_t read_some(int fd, char *buf, size_t len)
{
    ssize_t n;
    do
        n = read(fd, buf, len);
    while (n < 0 && errno == EINTR);
    return n;
}

static void serve_file(server_t *srv, const request_t *r)
{
    const char *type = content_type(r->path);

    if (srv->cache_enabled) {
        entry_t *e = cache_get(&srv->cache, r->path);
        if (e) {
            stats_hit(&srv->stats);
            if (send_header(r->fd, 200, type, e->size) == 0)
                send_all(r->fd, e->data, e->size);
            cache_release(e);
            return;
        }
        stats_miss(&srv->stats);
    }

    char full[PATH_MAX];
    snprintf(full, sizeof full, "%s%s", srv->basedir, r->path);
    int file = open(full, O_RDONLY | O_NONBLOCK);
    if (file < 0) {
        send_error(r->fd, errno == EACCES ? 403 : errno == ENOENT ? 404 : 500);
        return;
    }
    struct stat st;
    if (fstat(file, &st) != 0 || !S_ISREG(st.st_mode)) {
        send_error(r->fd, 404);
        close(file);
        return;
    }
    size_t size = (size_t)st.st_size;

    if (srv->cache_enabled && size <= srv->cache.capacity) {
        char *data = malloc(size ? size : 1);
        if (data) {
            size_t got = 0;
            ssize_t n;
            while (got < size && (n = read_some(file, data + got, size - got)) > 0)
                got += (size_t)n;
            close(file);
            if (send_header(r->fd, 200, type, got) == 0)
                send_all(r->fd, data, got);
            if (got == size)
                stats_evictions(&srv->stats, cache_put(&srv->cache, r->path, data, size));
            else
                free(data); 
            return;
        }
    }

    if (send_header(r->fd, 200, type, size) == 0) {
        char chunk[16384];
        ssize_t n;
        while (size > 0 &&
               (n = read_some(file, chunk, size < sizeof chunk ? size : sizeof chunk)) > 0) {
            if (send_all(r->fd, chunk, (size_t)n) != 0)
                break;
            size -= (size_t)n;
        }
    }
    close(file);
}

static void spin(long ms)
{
    struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&t, &t) != 0 && errno == EINTR);
}

static void close_connection(int fd)
{
    char junk[4096];
    shutdown(fd, SHUT_WR);
    for (int i = 0; i < 64 && recv(fd, junk, sizeof junk, MSG_DONTWAIT) > 0; i++)
        ;
    close(fd);
}

void http_handle(server_t *srv, const request_t *r)
{
    switch (r->type) {
    case REQ_FILE:
        serve_file(srv, r);
        break;
    case REQ_STATS: {
        int cur, max;
        queue_lengths(&srv->queue, &cur, &max);
        char *body = stats_report(&srv->stats, cur, max);
        if (body)
            send_text(r->fd, 200, body);
        else
            send_error(r->fd, 500);
        free(body);
        break;
    }
    case REQ_SPIN:
        spin(r->spin_ms);
        send_text(r->fd, 200, "done\n");
        break;
    case REQ_ERROR:
        send_error(r->fd, r->status);
        break;
    }
    close_connection(r->fd);
}

