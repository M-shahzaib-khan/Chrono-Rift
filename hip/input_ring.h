#ifndef CR_HIP_INPUT_RING_H
#define CR_HIP_INPUT_RING_H

#include <cerrno>
#include <cstring>
#include <ctime>

#include <pthread.h>
#include <semaphore.h>

namespace cr_hip {

inline constexpr int kInputRingCap = 16;

struct InputToken {
    char cmd;
    int  arg1;
    int  arg2;
};

struct InputRing {
    pthread_mutex_t mtx;
    sem_t           slots_free;
    sem_t           slots_used;
    int             head;
    int             tail;
    InputToken      ring[kInputRingCap];
};

inline bool input_ring_init(InputRing* r) {
    if (pthread_mutex_init(&r->mtx, nullptr) != 0) return false;
    if (sem_init(&r->slots_free, 0, kInputRingCap) != 0) return false;
    if (sem_init(&r->slots_used, 0, 0) != 0) return false;
    r->head = 0;
    r->tail = 0;
    std::memset(r->ring, 0, sizeof(r->ring));
    return true;
}

inline void input_ring_destroy(InputRing* r) {
    sem_destroy(&r->slots_used);
    sem_destroy(&r->slots_free);
    pthread_mutex_destroy(&r->mtx);
}

inline void input_ring_push(InputRing* r, const InputToken& t) {
    sem_wait(&r->slots_free);
    pthread_mutex_lock(&r->mtx);
    r->ring[r->tail] = t;
    r->tail = (r->tail + 1) % kInputRingCap;
    pthread_mutex_unlock(&r->mtx);
    sem_post(&r->slots_used);
}

inline bool input_ring_pop_timeout(InputRing* r, InputToken* out, long timeout_ms) {
    timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec  += timeout_ms / 1000;
    deadline.tv_nsec += (timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    while (sem_timedwait(&r->slots_used, &deadline) != 0) {
        if (errno == EINTR) continue;
        return false;
    }
    pthread_mutex_lock(&r->mtx);
    *out = r->ring[r->head];
    r->head = (r->head + 1) % kInputRingCap;
    pthread_mutex_unlock(&r->mtx);
    sem_post(&r->slots_free);
    return true;
}

}  // namespace cr_hip

#endif
