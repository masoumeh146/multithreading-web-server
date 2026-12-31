#ifndef HTTP_H
#define HTTP_H

#include "cache.h"
#include "queue.h"
#include "stats.h"

#define MAX_HEADER 8192


typedef struct {
    const char *basedir;
    int cache_enabled;
    queue_t queue;
    cache_t cache;
    stats_t stats;
} server_t;

void http_parse(const server_t *srv, const char *header, request_t *r);
void http_handle(server_t *srv, const request_t *r);

#endif
