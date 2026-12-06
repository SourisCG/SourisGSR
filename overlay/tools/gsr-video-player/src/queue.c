#include "queue.h"

#include <stdlib.h>

struct queue_node {
    void *item;
    unsigned int generation;
    queue_node *next;
};

void queue_init(queue *self, int max_count, queue_free_item_fn free_item) {
    self->head = NULL;
    self->tail = NULL;
    self->count = 0;
    self->max_count = max_count;
    self->finished = false;
    self->free_item = free_item;
    pthread_mutex_init(&self->mutex, NULL);
    pthread_cond_init(&self->cond_not_empty, NULL);
    pthread_cond_init(&self->cond_not_full, NULL);
}

static void free_nodes(queue *self) {
    queue_node *node = self->head;
    while (node) {
        queue_node *next = node->next;
        self->free_item(node->item);
        free(node);
        node = next;
    }
    self->head = NULL;
    self->tail = NULL;
    self->count = 0;
}

void queue_deinit(queue *self) {
    free_nodes(self);
    pthread_mutex_destroy(&self->mutex);
    pthread_cond_destroy(&self->cond_not_empty);
    pthread_cond_destroy(&self->cond_not_full);
}

static bool is_interrupted(const atomic_bool *interrupted) {
    return interrupted && atomic_load(interrupted);
}

queue_push_result queue_push_interruptible(queue *self, void *item, unsigned int generation, const atomic_bool *interrupted) {
    pthread_mutex_lock(&self->mutex);
    while (self->count >= self->max_count && !self->finished && !is_interrupted(interrupted))
        pthread_cond_wait(&self->cond_not_full, &self->mutex);

    if (!self->finished && self->count >= self->max_count) {
        pthread_mutex_unlock(&self->mutex);
        return QUEUE_PUSH_INTERRUPTED;
    }

    queue_node *node = self->finished ? NULL : malloc(sizeof(*node));
    if (!node) {
        pthread_mutex_unlock(&self->mutex);
        self->free_item(item);
        return QUEUE_PUSH_FINISHED;
    }

    node->item = item;
    node->generation = generation;
    node->next = NULL;
    if (self->tail)
        self->tail->next = node;
    else
        self->head = node;
    self->tail = node;
    self->count++;

    pthread_cond_signal(&self->cond_not_empty);
    pthread_mutex_unlock(&self->mutex);
    return QUEUE_PUSHED;
}

bool queue_push(queue *self, void *item, unsigned int generation) {
    return queue_push_interruptible(self, item, generation, NULL) == QUEUE_PUSHED;
}

static void *pop_front_locked(queue *self, unsigned int *generation) {
    if (self->count == 0)
        return NULL;

    queue_node *node = self->head;
    void *item = node->item;
    *generation = node->generation;
    self->head = node->next;
    if (!self->head)
        self->tail = NULL;
    self->count--;
    free(node);

    pthread_cond_signal(&self->cond_not_full);
    return item;
}

void *queue_pop(queue *self, unsigned int *generation) {
    pthread_mutex_lock(&self->mutex);
    while (self->count == 0 && !self->finished)
        pthread_cond_wait(&self->cond_not_empty, &self->mutex);
    void *item = pop_front_locked(self, generation);
    pthread_mutex_unlock(&self->mutex);
    return item;
}

void *queue_try_pop(queue *self, unsigned int *generation) {
    pthread_mutex_lock(&self->mutex);
    void *item = pop_front_locked(self, generation);
    pthread_mutex_unlock(&self->mutex);
    return item;
}

void queue_for_each(queue *self, queue_visit_item_fn visit, void *userdata) {
    pthread_mutex_lock(&self->mutex);
    for (const queue_node *node = self->head; node; node = node->next) {
        visit(node->item, userdata);
    }
    pthread_mutex_unlock(&self->mutex);
}

void queue_remove_if(queue *self, queue_item_predicate_fn predicate, void *userdata) {
    pthread_mutex_lock(&self->mutex);
    queue_node *previous = NULL;
    queue_node *node = self->head;
    while (node) {
        queue_node *next = node->next;
        if (predicate(node->item, userdata)) {
            if (previous)
                previous->next = next;
            else
                self->head = next;
            if (self->tail == node)
                self->tail = previous;

            self->free_item(node->item);
            free(node);
            self->count--;
        } else {
            previous = node;
        }
        node = next;
    }
    pthread_cond_broadcast(&self->cond_not_full);
    pthread_mutex_unlock(&self->mutex);
}

void queue_clear(queue *self) {
    pthread_mutex_lock(&self->mutex);
    free_nodes(self);
    pthread_cond_broadcast(&self->cond_not_full);
    pthread_mutex_unlock(&self->mutex);
}

void queue_wake(queue *self) {
    pthread_mutex_lock(&self->mutex);
    pthread_cond_broadcast(&self->cond_not_full);
    pthread_mutex_unlock(&self->mutex);
}

void queue_wait_until_interrupted(queue *self, const atomic_bool *interrupted) {
    pthread_mutex_lock(&self->mutex);
    while (!self->finished && !is_interrupted(interrupted))
        pthread_cond_wait(&self->cond_not_full, &self->mutex);
    pthread_mutex_unlock(&self->mutex);
}

void queue_finish(queue *self) {
    pthread_mutex_lock(&self->mutex);
    self->finished = true;
    pthread_cond_broadcast(&self->cond_not_empty);
    pthread_cond_broadcast(&self->cond_not_full);
    pthread_mutex_unlock(&self->mutex);
}
