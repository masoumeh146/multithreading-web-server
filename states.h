#ifndef STATS_H
#define STATS_H

#include <pthread.h>
#include <stddef.h>

typedef struct {
    pthread_mutex_t lock;
    int nthreads;
    unsigned long total;
    unsigned long *per_thread;
    double total_wait_ms;
    unsigned long hits, misses, evictions;
} stats_t;

int stats_init(stats_t *s, int nthreads);
void stats_request(stats_t *s, int worker, double wait_ms);
void stats_hit(stats_t *s);
void stats_miss(stats_t *s);
void stats_evictions(stats_t *s, int n);
/* Returns a malloc'd text report (NULL on allocation failure). */
char *stats_report(stats_t *s, int queue_len, int queue_max);

#endif
