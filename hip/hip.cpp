#include "config.h"
#include "shared.h"
#include "input_ring.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <sstream>
#include <string>

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

namespace cr_hip {

cr::GameState*        g_state = nullptr;
volatile sig_atomic_t g_quit  = 0;

InputRing g_input;
pthread_t g_reader_tid;
bool      g_reader_running = false;

void on_int(int) { g_quit = 1; }

// SIGUSR1 handler — Spec §5 stun mechanic. Runs in whichever HIP thread
// the kernel picks. If I am the stun target's owner thread, sleep 3 sec
// (nanosleep is async-signal-safe). Otherwise redirect via pthread_kill
// so the actual target thread receives the signal next.
void on_sigusr1(int) {
    cr::GameState* gs = g_state;
    if (!gs) return;
    int tid = gs->stun_target_id;
    if (tid < 0 || tid >= cr::config::kMaxPlayers) return;  // not a player target
    pthread_t owner = gs->players[tid].owner_thread;
    if (pthread_equal(pthread_self(), owner)) {
        struct timespec t = { cr::config::kStunDurationSec, 0 };
        nanosleep(&t, nullptr);
    } else {
        pthread_kill(owner, SIGUSR1);
    }
}

InputToken parse_line(const std::string& line) {
    InputToken t = {'k', -1, -1};
    std::istringstream iss(line);
    // Demo shortcut: a bare entity id like "5" or "  7  " means
    // "auto-attack target N" (cmd='a'). The player thread will pick the
    // best available action — locked artifact weapon if held, otherwise the
    // highest-damage non-artifact weapon in inventory, otherwise plain
    // Strike. Saves typing `u 0 5` during demos.
    {
        std::istringstream pre(line);
        int n = -1;
        pre >> n;
        char extra = 0;
        pre >> extra;
        if (pre && !extra && n >= 0) {
            t.cmd  = 'a';
            t.arg1 = n;
            return t;
        }
    }
    char cmd = 0;
    iss >> cmd;
    if (!iss) return t;
    t.cmd = static_cast<char>(std::tolower(static_cast<unsigned char>(cmd)));
    if (t.cmd == 's' || t.cmd == 'e' || t.cmd == 'w' || t.cmd == 'p'
        || t.cmd == 'l' || t.cmd == 'r' || t.cmd == 'a') {
        iss >> t.arg1;
    } else if (t.cmd == 'u') {
        iss >> t.arg1 >> t.arg2;
    }
    return t;
}

void* input_reader_thread(void*) {
    std::string line;
    while (!g_quit && std::getline(std::cin, line)) {
        InputToken t = parse_line(line);
        input_ring_push(&g_input, t);
    }
    return nullptr;
}

bool install_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_int;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, nullptr) != 0) return false;

    struct sigaction sa2;
    std::memset(&sa2, 0, sizeof(sa2));
    sa2.sa_handler = on_sigusr1;
    sigemptyset(&sa2.sa_mask);
    if (sigaction(SIGUSR1, &sa2, nullptr) != 0) return false;

    // Block SIGUSR1 in the main (and reader) thread; only player_threads
    // unblock at start. Stun target is always a player thread, never the
    // main loop or the stdin reader.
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
                     "hip: shm_open '%s': %s (is arbiter running?)\n",
                     cr::config::kShmName, std::strerror(errno));
        return nullptr;
    }
    void* p = mmap(nullptr, cr::config::kShmSize, PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { perror("hip: mmap"); return nullptr; }
    return static_cast<cr::GameState*>(p);
}

int prompt_party_size() {
    int n = 0;
    while (true) {
        std::printf("hip: party size (%d-%d)? ",
                    cr::config::kMinPlayers, cr::config::kMaxPlayers);
        std::fflush(stdout);
        if (!(std::cin >> n)) return -1;
        if (n >= cr::config::kMinPlayers && n <= cr::config::kMaxPlayers) return n;
        std::printf("hip: out of range, try again\n");
    }
}

bool wait_phase_running(cr::GameState* gs) {
    const timespec t = {0, 50000000L};
    while (!g_quit && !gs->shutdown_flag) {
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

void* player_thread(void* arg) {
    auto* a = static_cast<ThreadArg*>(arg);
    cr::GameState* gs = a->gs;
    cr::Entity* e = &gs->players[a->slot];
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

        std::printf("\n[ P%d turn — hp=%d/%d sta=%d  drops=%d ]\n"
                    "  shortcut: type just an enemy id (e.g. `5`) to auto-attack\n"
                    "  full: s N | h | k | e N | u W T | w I | p [N] | l A | r A   (auto-Skip 2s)\n> ",
                    e->id, e->hp, e->max_hp, e->stamina, gs->pending_drops_count);
        std::fflush(stdout);

        InputToken tok = {'k', -1, -1};
        input_ring_pop_timeout(&g_input, &tok, 2000);

        cr::Action act;
        std::memset(&act, 0, sizeof(act));
        act.actor_id    = e->id;
        act.target_id   = -1;
        act.weapon_slot = -1;
        act.swap_in_id  = -1;

        switch (tok.cmd) {
            case 's': act.type = cr::ActionType::Strike;
                      act.target_id   = tok.arg1; break;
            case 'h': act.type = cr::ActionType::Heal;       break;
            case 'e': act.type = cr::ActionType::Exhaust;
                      act.target_id   = tok.arg1; break;
            case 'u': act.type = cr::ActionType::UseWeapon;
                      act.weapon_slot = tok.arg1;
                      act.target_id   = tok.arg2; break;
            case 'w': act.type = cr::ActionType::SwapIn;
                      act.swap_in_id  = tok.arg1; break;
            case 'p': act.type = cr::ActionType::Pickup;
                      act.target_id   = tok.arg1; break;
            case 'l': act.type = cr::ActionType::LockArtifact;
                      act.target_id   = tok.arg1; break;
            case 'r': act.type = cr::ActionType::ReleaseArtifact;
                      act.target_id   = tok.arg1; break;
            case 'a': {
                // Auto-attack: pick best available action against tok.arg1.
                // Priority:
                //   1. Solar Core in inventory + we hold its artifact lock
                //   2. Lunar Blade in inventory + we hold its artifact lock
                //   3. Highest-damage non-artifact weapon in inventory
                //   4. Plain Strike
                int best_slot = -1;
                int best_dmg  = -1;
                pthread_mutex_lock(&gs->resources.mtx);
                int sc_holder = gs->resources.rows[cr::config::kArtSolarCore].held_by;
                int lb_holder = gs->resources.rows[cr::config::kArtLunarBlade].held_by;
                pthread_mutex_unlock(&gs->resources.mtx);

                pthread_mutex_lock(&gs->mtx);
                for (int si = 0; si < cr::config::kInventorySlots; ++si) {
                    int wid = e->inventory.slots[si];
                    if (wid < 0 || wid >= cr::config::kWeaponCount) continue;
                    const auto& wpn = cr::config::kWeapons[wid];
                    // Skip stale slots inside a multi-slot weapon (only the
                    // first slot of a contiguous run is the head).
                    if (si > 0 && e->inventory.slots[si - 1] == wid) continue;
                    // Artifact gating: only counted if we hold the lock.
                    if (wpn.is_artifact) {
                        if (wid == cr::config::kArtSolarCore  && sc_holder != e->id) continue;
                        if (wid == cr::config::kArtLunarBlade && lb_holder != e->id) continue;
                    }
                    if (wpn.damage > best_dmg) {
                        best_dmg  = wpn.damage;
                        best_slot = si;
                    }
                }
                pthread_mutex_unlock(&gs->mtx);

                if (best_slot >= 0) {
                    act.type        = cr::ActionType::UseWeapon;
                    act.weapon_slot = best_slot;
                    act.target_id   = tok.arg1;
                } else {
                    act.type      = cr::ActionType::Strike;
                    act.target_id = tok.arg1;
                }
                break;
            }
            case 'k':
            default:  act.type = cr::ActionType::Skip;       break;
        }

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

}  // namespace cr_hip

int main() {
    if (!cr_hip::install_signals()) {
        std::fprintf(stderr, "hip: sigaction failed\n");
        return 1;
    }
    cr::GameState* gs = cr_hip::attach_segment();
    if (!gs) return 1;
    cr_hip::g_state = gs;

    if (gs->magic != cr::config::kShmMagic ||
        gs->version != cr::config::kShmVersion) {
        std::fprintf(stderr, "hip: header mismatch\n");
        munmap(gs, cr::config::kShmSize);
        return 1;
    }

    pthread_mutex_lock(&gs->mtx);
    gs->hip_pid = getpid();
    pid_t arb = gs->arbiter_pid;
    pthread_mutex_unlock(&gs->mtx);

    std::printf("hip: attached, arbiter=%d hip=%d\n", (int)arb, (int)getpid());
    std::fflush(stdout);

    int n = cr_hip::prompt_party_size();
    if (n < 0) {
        std::printf("hip: input closed, exiting\n");
        munmap(gs, cr::config::kShmSize);
        return 0;
    }
    pthread_mutex_lock(&gs->mtx);
    gs->num_players = n;
    pthread_mutex_unlock(&gs->mtx);
    std::printf("hip: party size set to %d, waiting for arbiter to roll world\n", n);
    std::fflush(stdout);

    if (!cr_hip::wait_phase_running(gs)) goto exit_clean;

    if (!cr_hip::input_ring_init(&cr_hip::g_input)) {
        std::fprintf(stderr, "hip: input_ring_init failed\n");
        gs->shutdown_flag = 1;
        goto exit_clean;
    }
    if (pthread_create(&cr_hip::g_reader_tid, nullptr,
                       cr_hip::input_reader_thread, nullptr) != 0) {
        std::fprintf(stderr, "hip: input reader thread create failed\n");
        gs->shutdown_flag = 1;
        goto exit_clean;
    }
    pthread_detach(cr_hip::g_reader_tid);
    cr_hip::g_reader_running = true;

    {
        cr_hip::ThreadArg args[cr::config::kMaxPlayers];
        pthread_t tids[cr::config::kMaxPlayers];
        for (int i = 0; i < n; ++i) {
            args[i] = { gs, i };
            if (pthread_create(&tids[i], nullptr, cr_hip::player_thread, &args[i]) != 0) {
                std::fprintf(stderr, "hip: pthread_create P%d failed\n", i);
                gs->shutdown_flag = 1;
                goto exit_clean;
            }
        }
        std::printf("hip: %d player threads running (Ctrl-C to quit)\n", n);
        std::fflush(stdout);

        const timespec poll = {0, 100000000L};
        while (!cr_hip::g_quit && !gs->shutdown_flag) {
            nanosleep(&poll, nullptr);
        }

        if (cr_hip::g_quit && !gs->shutdown_flag && arb > 0) {
            std::printf("hip: SIGTERM → arbiter %d\n", (int)arb);
            std::fflush(stdout);
            kill(arb, SIGTERM);
        }

        const timespec wait_flag = {0, 50000000L};
        while (!gs->shutdown_flag) nanosleep(&wait_flag, nullptr);

        for (int i = 0; i < n; ++i) sem_post(&gs->players[i].turn_sem);
        for (int i = 0; i < n; ++i) pthread_join(tids[i], nullptr);
    }

exit_clean:
    munmap(gs, cr::config::kShmSize);
    std::printf("hip: exit ok\n");
    return 0;
}
