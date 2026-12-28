#ifndef CACHE_H
#define CACHE_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>

#define CACHE_BUCKETS 1024

typedef struct entry {
    char *key;
    char *data;
    size_t size;
    atomic_int refs;            /* 1 for the cache itself + 1 per active reader */
    struct entry *hnext;        /* hash chain */
    struct entry *prev, *next;  /* LRU list: head = most recently used */
} entry_t;

typedef struct {
    size_t capacity, used;      /* bytes */
    entry_t *buckets[CACHE_BUCKETS];
    entry_t *head, *tail;
    pthread_rwlock_t rwlock;    /* protects table, used, and list membership */
    pthread_mutex_t lru_lock;   /* serializes reordering done by readers */
} cache_t;

int cache_init(cache_t *c, size_t capacity);
/* Returns a referenced entry or NULL. Release it with cache_release(). */
entry_t *cache_get(cache_t *c, const char *key);
void cache_release(entry_t *e);
/* Takes ownership of data (malloc'd). Returns the number of evicted entries. */
int cache_put(cache_t *c, const char *key, char *data, size_t size);

#endif
