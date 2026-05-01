#include "config.h"
#include "shared.h"

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

namespace cr_asp {

cr::GameState* g_state = nullptr;
volatile sig_atomic_t g_term = 0;

void on_term(int) { g_term = 1; }

// SIGUSR1 handler — Spec §5 stun mechanic, mirror of HIP's. Target id
// for ASP is always an enemy (>= kMaxPlayers).
void on_sigusr1(int) {
    cr::GameState* gs = g_state;
    if (!gs) return;
    int tid = gs->stun_target_id;
    if (tid < cr::config::kMaxPlayers) return;  // not an enemy target
    int idx = tid - cr::config::kMaxPlayers;
    if (idx < 0 || idx >= cr::config::kMaxEnemies) return;
    pthread_t owner = gs->enemies[idx].owner_thread;
    if (pthread_equal(pthread_self(), owner)) {
        struct timespec t = { cr::config::kStunDurationSec, 0 };
        nanosleep(&t, nullptr);
    } else {
        pthread_kill(owner, SIGUSR1);
    }
}

bool install_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, nullptr) != 0) return false;
    if (sigaction(SIGINT,  &sa, nullptr) != 0) return false;

    struct sigaction sa2;
    std::memset(&sa2, 0, sizeof(sa2));
    sa2.sa_handler = on_sigusr1;
    sigemptyset(&sa2.sa_mask);
    if (sigaction(SIGUSR1, &sa2, nullptr) != 0) return false;

    // Block SIGUSR1 in the main thread; only npc_threads unblock.
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &mask, nullptr);
    return true;
}

cr::GameState* attach_segment() {
    int fd = shm_open(cr::config::kShmName, O_RDWR, 0600);
    if (fd < 0) {
        std::fprintf(stderr,
                     "asp: shm_open '%s': %s (is arbiter running?)\n",
                     cr::config::kShmName, std::strerror(errno));
        return nullptr;
    }
    void* p = mmap(nullptr, cr::config::kShmSize, PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { perror("asp: mmap"); return nullptr; }
    return static_cast<cr::GameState*>(p);
}

bool wait_phase_running(cr::GameState* gs) {
    const timespec t = {0, 50000000L};
    while (!g_term && !gs->shutdown_flag) {
        pthread_mutex_lock(&gs->mtx);
        cr::Phase ph = gs->phase;
        pthread_mutex_unlock(&gs->mtx);
        if (ph == cr::Phase::Running) return true;
        nanosleep(&t, nullptr);
    }
    return false;
}

struct ThreadArg {
    cr::GameState* gs;
    int            slot;
};

void* npc_thread(void* arg) {
    auto* a = static_cast<ThreadArg*>(arg);
    cr::GameState* gs = a->gs;
    cr::Entity* e = &gs->enemies[a->slot];
    e->owner_thread = pthread_self();
    e->owner_pid    = getpid();

    // Unblock SIGUSR1 in this thread so stun signals can be delivered.
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    pthread_sigmask(SIG_UNBLOCK, &mask, nullptr);

    while (true) {
        while (sem_wait(&e->turn_sem) != 0 && errno == EINTR) {}
        if (gs->shutdown_flag) break;

        cr::Action act;
        std::memset(&act, 0, sizeof(act));
        act.actor_id    = e->id;
        act.target_id   = -1;
        act.weapon_slot = -1;
        act.swap_in_id  = -1;

        pthread_mutex_lock(&gs->mtx);
        if (gs->pending_drops_count > 0) {
            act.type      = cr::ActionType::Pickup;
            act.target_id = 0;
        } else {
            int rng_pick = static_cast<int>(rand_r(&gs->rng_state) % 100u);
            if (rng_pick < 10) {
                act.type = cr::ActionType::Skip;
            } else {
                int best_id = -1;
                int best_hp = INT_MAX;
                for (int i = 0; i < gs->num_players; ++i) {
                    const cr::Entity& p = gs->players[i];
                    if (p.state == cr::EntityState::Dead) continue;
                    if (p.hp < best_hp) {
                        best_hp = p.hp;
                        best_id = p.id;
                    }
                }
                if (best_id >= 0) {
                    act.type      = cr::ActionType::Strike;
                    act.target_id = best_id;
                } else {
                    act.type = cr::ActionType::Skip;
                }
            }
        }
        pthread_mutex_unlock(&gs->mtx);

        while (sem_wait(&gs->actions.slots_free) != 0 && errno == EINTR) {}
        pthread_mutex_lock(&gs->actions.mtx);
        gs->actions.ring[gs->actions.tail] = act;
        gs->actions.tail = (gs->actions.tail + 1) % cr::config::kActionBufferCap;
        pthread_mutex_unlock(&gs->actions.mtx);
        sem_post(&gs->actions.slots_used);

        sem_post(&e->done_sem);
    }
    return nullptr;
}

}  // namespace cr_asp

int main() {
    if (!cr_asp::install_signals()) {
        std::fprintf(stderr, "asp: sigaction failed\n");
        return 1;
    }
    cr::GameState* gs = cr_asp::attach_segment();
    if (!gs) return 1;
    cr_asp::g_state = gs;

    if (gs->magic != cr::config::kShmMagic ||
        gs->version != cr::config::kShmVersion) {
        std::fprintf(stderr, "asp: header mismatch\n");
        munmap(gs, cr::config::kShmSize);
        return 1;
    }

    pthread_mutex_lock(&gs->mtx);
    gs->asp_pid = getpid();
    pid_t arb = gs->arbiter_pid;
    pthread_mutex_unlock(&gs->mtx);

    std::printf("asp: attached, arbiter=%d asp=%d\n", (int)arb, (int)getpid());
    std::fflush(stdout);

    if (!cr_asp::wait_phase_running(gs)) goto exit_clean;

    {
        int m = gs->num_enemies;
        cr_asp::ThreadArg args[cr::config::kMaxEnemies];
        pthread_t tids[cr::config::kMaxEnemies];
        for (int i = 0; i < m; ++i) {
            args[i] = { gs, i };
            if (pthread_create(&tids[i], nullptr, cr_asp::npc_thread, &args[i]) != 0) {
                std::fprintf(stderr, "asp: pthread_create E%d failed\n", i);
                gs->shutdown_flag = 1;
                goto exit_clean;
            }
        }
        std::printf("asp: %d npc threads running\n", m);
        std::fflush(stdout);

        const timespec poll = {0, 100000000L};
        while (!cr_asp::g_term && !gs->shutdown_flag) {
            nanosleep(&poll, nullptr);
        }

        for (int i = 0; i < m; ++i) sem_post(&gs->enemies[i].turn_sem);
        for (int i = 0; i < m; ++i) pthread_join(tids[i], nullptr);
    }

exit_clean:
    munmap(gs, cr::config::kShmSize);
    std::printf("asp: exit ok\n");
    return 0;
}
