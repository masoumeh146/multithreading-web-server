#ifndef QUEUE_H
#define QUEUE_H

#include <pthread.h>
#include <sys/types.h>
#include <time.h>

typedef enum
{
    POLICY_FIFO,
    POLICY_SFF
} policy_t;

typedef enum
{
    REQ_FILE,
    REQ_STATS,
    REQ_SPIN,
    REQ_ERROR
} req_type_t;

#define MAX_URI 4096

typedef struct
{
    int fd;
    req_type_t type;
    int status;
    long spin_ms;
    off_t size;
    struct timespec enqueued;
    char path[MAX_URI];
} request_t;

typedef struct
{
    request_t **items;
    int capacity, count, max_count;
    policy_t policy;
    pthread_mutex_t lock;
    pthread_cond_t not_empty, not_full;
} queue_t;

int queue_init(queue_t *q, int capacity, policy_t policy);
void queue_push(queue_t *q, request_t *r);
request_t *queue_pop(queue_t *q);
void queue_lengths(queue_t *q, int *current, int *maximum);

#endif
