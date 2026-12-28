#include "cache.h"

#include <stdlib.h>
#include <string.h>

static unsigned hash(const char *s)
{
    unsigned h = 2166136261u; /* FNV-1a */
    while (*s)
        h = (h ^ (unsigned char)*s++) * 16777619u;
    return h % CACHE_BUCKETS;
}

static entry_t *find(cache_t *c, const char *key)
{
    for (entry_t *e = c->buckets[hash(key)]; e; e = e->hnext)
        if (strcmp(e->key, key) == 0)
            return e;
    return NULL;
}

static void list_unlink(cache_t *c, entry_t *e)
{
    if (e->prev) e->prev->next = e->next; else c->head = e->next;
    if (e->next) e->next->prev = e->prev; else c->tail = e->prev;
}

static void list_push_front(cache_t *c, entry_t *e)
{
    e->prev = NULL;
    e->next = c->head;
    if (c->head) c->head->prev = e; else c->tail = e;
    c->head = e;
}

int cache_init(cache_t *c, size_t capacity)
{
    memset(c, 0, sizeof *c);
    c->capacity = capacity;
    if (pthread_rwlock_init(&c->rwlock, NULL) || pthread_mutex_init(&c->lru_lock, NULL))
        return -1;
    return 0;
}

entry_t *cache_get(cache_t *c, const char *key)
{
    pthread_rwlock_rdlock(&c->rwlock);
    entry_t *e = find(c, key);
    if (e) {
        atomic_fetch_add(&e->refs, 1);
        /* Other readers may be here too, so the reorder needs its own lock. */
        pthread_mutex_lock(&c->lru_lock);
        if (c->head != e) {
            list_unlink(c, e);
            list_push_front(c, e);
        }
        pthread_mutex_unlock(&c->lru_lock);
    }
    pthread_rwlock_unlock(&c->rwlock);
    return e;
}

void cache_release(entry_t *e)
{
    if (atomic_fetch_sub(&e->refs, 1) == 1) { /* that was the last reference */
        free(e->key);
        free(e->data);
        free(e);
    }
}

static void evict_lru(cache_t *c)
{
    entry_t *victim = c->tail;
    entry_t **pp = &c->buckets[hash(victim->key)];
    while (*pp != victim)
        pp = &(*pp)->hnext;
    *pp = victim->hnext;
    list_unlink(c, victim);
    c->used -= victim->size;
    cache_release(victim); /* freed now, or when its last reader finishes */
}

int cache_put(cache_t *c, const char *key, char *data, size_t size)
{
    entry_t *e = NULL;
    if (size <= c->capacity && (e = calloc(1, sizeof *e)) != NULL) {
        e->key = strdup(key);
        if (!e->key) {
            free(e);
            e = NULL;
        }
    }
    if (!e) {
        free(data);
        return 0;
    }
    e->data = data;
    e->size = size;
    atomic_init(&e->refs, 1);

    int evicted = 0;
    pthread_rwlock_wrlock(&c->rwlock);
    if (find(c, key)) { /* another worker inserted it meanwhile */
        pthread_rwlock_unlock(&c->rwlock);
        cache_release(e);
        return 0;
    }
    while (c->used + size > c->capacity) {
        evict_lru(c);
        evicted++;
    }
    unsigned h = hash(key);
    e->hnext = c->buckets[h];
    c->buckets[h] = e;
    list_push_front(c, e);
    c->used += size;
    pthread_rwlock_unlock(&c->rwlock);
    return evicted;
}
