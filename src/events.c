#include "events.h"

#include "pico/time.h"

/* Power of two so the index wrap is a mask. */
#define EVENT_RING_SIZE 64u
#define EVENT_RING_MASK (EVENT_RING_SIZE - 1u)

static event_t ring[EVENT_RING_SIZE];
static uint32_t head; /* next write */
static uint32_t tail; /* next read */
static uint32_t dropped;

void events_push(event_type_t type, uint8_t id, int32_t value) {
    if ((uint32_t)(head - tail) >= EVENT_RING_SIZE) {
        /* Full: drop the oldest so the console always shows the most recent
         * activity rather than a stale prefix. */
        tail++;
        dropped++;
    }

    event_t *e = &ring[head & EVENT_RING_MASK];
    e->type = (uint8_t)type;
    e->id = id;
    e->value = value;
    e->timestamp_ms = to_ms_since_boot(get_absolute_time());
    head++;
}

bool events_pop(event_t *out) {
    if (head == tail) {
        return false;
    }
    *out = ring[tail & EVENT_RING_MASK];
    tail++;
    return true;
}

uint32_t events_dropped(void) {
    return dropped;
}
