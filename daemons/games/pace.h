/* The frame limiter the OpenGL shim and the Vulkan layer share (each is a library of its own: a copy in each). */
#ifndef DESKPAD_GAMES_PACE_H
#define DESKPAD_GAMES_PACE_H

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

/* Each window (drawable, surface, swapchain) is paced on its own: a second one
 * presenting too (a launcher, a tool window) doesn't halve the game's rate. */
#define FPS_SLOTS 8
static pthread_mutex_t fps_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t key; int64_t next; } fps_slot[FPS_SLOTS];

static int64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void fps_wait(uint64_t key, int fps)
{
    int64_t interval = 1000000000LL / fps, now, target;
    int k, old = 0;
    pthread_mutex_lock(&fps_lock);
    now = mono_ns();
    for (k = 0; k < FPS_SLOTS && fps_slot[k].key != key; k++)
        if (fps_slot[k].next < fps_slot[old].next)
            old = k;
    if (k == FPS_SLOTS) { /* a new one: in place of the one that presented longest ago */
        k = old;
        fps_slot[k].key = key;
        fps_slot[k].next = 0;
    }
    int64_t *fps_next = &fps_slot[k].next;
    if (*fps_next == 0 || now - *fps_next > interval)
        *fps_next = now; /* first frame, or we fell behind: resync */
    target = *fps_next;
    *fps_next += interval;
    pthread_mutex_unlock(&fps_lock);
    if (target > now) {
        struct timespec ts = { target / 1000000000LL, target % 1000000000LL };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
            ;
    }
}

#endif
