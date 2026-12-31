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
    atomic_int refs;           
    struct entry *hnext;       
    struct entry *prev, *next;  
} entry_t;

typedef struct {
    size_t capacity, used;     
    entry_t *buckets[CACHE_BUCKETS];
    entry_t *head, *tail;
    pthread_rwlock_t rwlock;    
    pthread_mutex_t lru_lock;
} cache_t;

int cache_init(cache_t *c, size_t capacity);
entry_t *cache_get(cache_t *c, const char *key);
void cache_release(entry_t *e);
int cache_put(cache_t *c, const char *key, char *data, size_t size);

#endif
