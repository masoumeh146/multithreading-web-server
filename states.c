#include "stats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int stats_init(stats_t *s, int nthreads)
{
    memset(s, 0, sizeof *s);
    s->nthreads = nthreads;
    s->per_thread = calloc((size_t)nthreads, sizeof *s->per_thread);
    if (!s->per_thread || pthread_mutex_init(&s->lock, NULL))
        return -1;
    return 0;
}

void stats_request(stats_t *s, int worker, double wait_ms)
{
    pthread_mutex_lock(&s->lock);
    s->total++;
    s->per_thread[worker]++;
    s->total_wait_ms += wait_ms;
    pthread_mutex_unlock(&s->lock);
}

void stats_hit(stats_t *s)
{
    pthread_mutex_lock(&s->lock);
    s->hits++;
    pthread_mutex_unlock(&s->lock);
}

void stats_miss(stats_t *s)
{
    pthread_mutex_lock(&s->lock);
    s->misses++;
    pthread_mutex_unlock(&s->lock);
}

void stats_evictions(stats_t *s, int n)
{
    pthread_mutex_lock(&s->lock);
    s->evictions += (unsigned long)n;
    pthread_mutex_unlock(&s->lock);
}

char *stats_report(stats_t *s, int queue_len, int queue_max)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f)
        return NULL;

    pthread_mutex_lock(&s->lock); /* one consistent snapshot of the counters */
    fprintf(f, "total_requests: %lu\n", s->total);
    for (int i = 0; i < s->nthreads; i++)
        fprintf(f, "thread %d: %lu\n", i, s->per_thread[i]);
    fprintf(f, "queue_length: %d\n", queue_len);
    fprintf(f, "queue_max_length: %d\n", queue_max);
    fprintf(f, "avg_queue_wait_ms: %.3f\n",
            s->total ? s->total_wait_ms / (double)s->total : 0.0);
    fprintf(f, "hit: %lu\nmiss: %lu\neviction: %lu\n", s->hits, s->misses, s->evictions);
    pthread_mutex_unlock(&s->lock);

    if (fclose(f) != 0) {
        free(buf);
        return NULL;
    }
    return buf;
}
