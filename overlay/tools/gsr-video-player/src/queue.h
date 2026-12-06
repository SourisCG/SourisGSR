#ifndef GSR_QUEUE_H
#define GSR_QUEUE_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>

typedef void (*queue_free_item_fn)(void *item);
typedef void (*queue_visit_item_fn)(const void *item, void *userdata);
typedef bool (*queue_item_predicate_fn)(const void *item, void *userdata);
typedef struct queue_node queue_node;

typedef enum {
    QUEUE_PUSHED,
    QUEUE_PUSH_INTERRUPTED,
    QUEUE_PUSH_FINISHED,
} queue_push_result;

typedef struct {
    queue_node *head;
    queue_node *tail;
    int count;
    int max_count;
    bool finished;
    queue_free_item_fn free_item;
    pthread_mutex_t mutex;
    pthread_cond_t cond_not_empty;
    pthread_cond_t cond_not_full;
} queue;

void queue_init(queue *self, int max_count, queue_free_item_fn free_item);
void queue_deinit(queue *self);

bool queue_push(queue *self, void *item, unsigned int generation);
queue_push_result queue_push_interruptible(queue *self, void *item, unsigned int generation, const atomic_bool *interrupted);
void *queue_pop(queue *self, unsigned int *generation);
void *queue_try_pop(queue *self, unsigned int *generation);

void queue_for_each(queue *self, queue_visit_item_fn visit, void *userdata);
void queue_remove_if(queue *self, queue_item_predicate_fn predicate, void *userdata);
void queue_clear(queue *self);
void queue_wake(queue *self);
void queue_wait_until_interrupted(queue *self, const atomic_bool *interrupted);
void queue_finish(queue *self);

#endif
