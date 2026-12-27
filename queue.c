#include "queue.h"

#include <stdlib.h>
#include <string.h>

int queue_init(queue_t *q, int capacity, policy_t policy)
{
    q->items = calloc((size_t)capacity, sizeof *q->items);
    if (!q->items)
        return -1;
    q->capacity = capacity;
    q->count = q->max_count = 0;
    q->policy = policy;
    if (pthread_mutex_init(&q->lock, NULL) || pthread_cond_init(&q->not_empty, NULL) ||
        pthread_cond_init(&q->not_full, NULL))
        return -1;
    return 0;
}

void queue_push(queue_t *q, request_t *r)
{
    pthread_mutex_lock(&q->lock);
    while (q->count == q->capacity)
        pthread_cond_wait(&q->not_full, &q->lock);
    clock_gettime(CLOCK_MONOTONIC, &r->enqueued);
    q->items[q->count++] = r;
    if (q->count > q->max_count)
        q->max_count = q->count;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
}

request_t *queue_pop(queue_t *q)
{
    pthread_mutex_lock(&q->lock);
    while (q->count == 0)
        pthread_cond_wait(&q->not_empty, &q->lock);

    int best = 0;
    if (q->policy == POLICY_SFF)
        for (int i = 1; i < q->count; i++)
            if (q->items[i]->size < q->items[best]->size)
                best = i;

    request_t *r = q->items[best];
    memmove(&q->items[best], &q->items[best + 1],
            (size_t)(q->count - best - 1) * sizeof *q->items);
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return r;
}

void queue_lengths(queue_t *q, int *current, int *maximum)
{
    pthread_mutex_lock(&q->lock);
    *current = q->count;
    *maximum = q->max_count;
    pthread_mutex_unlock(&q->lock);
}
