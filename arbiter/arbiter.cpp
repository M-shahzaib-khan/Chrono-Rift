#include "config.h"
#include "shared.h"
#include "render.h"
#include "inventory.h"

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <deque>

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cr_arb {

cr::GameState* g_state = nullptr;
volatile sig_atomic_t g_shutdown = 0;

void on_term(int) {
    g_shutdown = 1;
    if (g_state) g_state->shutdown_flag = 1;
}

bool install_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGTERM, &sa, nullptr) != 0) return false;
    if (sigaction(SIGINT,  &sa, nullptr) != 0) return false;
    return true;
}

bool init_shared_mutex(pthread_mutex_t* m) {
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0) return false;
    bool ok = pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED) == 0
              && pthread_mutex_init(m, &attr) == 0;
    pthread_mutexattr_destroy(&attr);
    return ok;
}

cr::GameState* create_segment() {
    shm_unlink(cr::config::kShmName);
    int fd = shm_open(cr::config::kShmName, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) {
        std::fprintf(stderr, "arbiter: shm_open: %s\n", std::strerror(errno));
        return nullptr;
    }
    if (ftruncate(fd, cr::config::kShmSize) != 0) {
        std::fprintf(stderr, "arbiter: ftruncate: %s\n", std::strerror(errno));
        close(fd); shm_unlink(cr::config::kShmName); return nullptr;
    }
    void* p = mmap(nullptr, cr::config::kShmSize, PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        std::fprintf(stderr, "arbiter: mmap: %s\n", std::strerror(errno));
        shm_unlink(cr::config::kShmName); return nullptr;
    }
    std::memset(p, 0, cr::config::kShmSize);
    return static_cast<cr::GameState*>(p);
}

bool init_state(cr::GameState* gs) {
    if (!init_shared_mutex(&gs->mtx))           return false;
    if (!init_shared_mutex(&gs->actions.mtx))   return false;
    if (!init_shared_mutex(&gs->resources.mtx)) return false;
    if (sem_init(&gs->actions.slots_free, 1, cr::config::kActionBufferCap) != 0) return false;
    if (sem_init(&gs->actions.slots_used, 1, 0) != 0) return false;
    if (sem_init(&gs->render_ready,       1, 0) != 0) return false;

    gs->magic            = cr::config::kShmMagic;
    gs->version          = cr::config::kShmVersion;
    gs->phase            = cr::Phase::Setup;
    gs->arbiter_pid      = getpid();
    gs->stun_target_id   = -1;
    gs->stun_attacker_id = -1;
    gs->shutdown_flag    = 0;
    return true;
}

cr::Entity* entity_by_id(cr::GameState* gs, int id) {
    if (id < 0) return nullptr;
    if (id < cr::config::kMaxPlayers) {
        if (id < gs->num_players) return &gs->players[id];
        return nullptr;
    }
    int idx = id - cr::config::kMaxPlayers;
    if (idx >= 0 && idx < gs->num_enemies) return &gs->enemies[idx];
    return nullptr;
}

const char* faction_str(cr::Faction f) {
    return f == cr::Faction::Player ? "P" : "E";
}

const char* action_name(cr::ActionType t) {
    switch (t) {
        case cr::ActionType::Strike:    return "Strike";
        case cr::ActionType::Exhaust:   return "Exhaust";
        case cr::ActionType::UseWeapon: return "UseWeapon";
        case cr::ActionType::SwapIn:    return "SwapIn";
        case cr::ActionType::Heal:      return "Heal";
        case cr::ActionType::Skip:      return "Skip";
        case cr::ActionType::Pickup:    return "Pickup";
        default:                        return "?";
    }
}

// Try to enqueue a weapon drop. Caller holds gs->mtx.
bool try_drop_weapon(cr::GameState* gs, int killed_entity_id) {
    int roll = static_cast<int>(rand_r(&gs->rng_state) % 100u);
    if (roll >= cr::config::kWeaponDropPercent) return false;

    if (gs->pending_drops_count >= cr::config::kMaxPendingDrops) return false;

    int wid = static_cast<int>(rand_r(&gs->rng_state) % cr::config::kWeaponCount);
    cr::PendingDrop& d = gs->pending_drops[gs->pending_drops_count++];
    d.weapon_id    = wid;
    d.turn_dropped = gs->turn;
    d.killed_id    = killed_entity_id;
    std::fprintf(stderr, "    >>> drop! id=%d -> '%s' (%d slots, %d dmg) -- pending=%d\n",
                 killed_entity_id, cr::config::kWeapons[wid].name,
                 cr::config::kWeapons[wid].slot_size,
                 cr::config::kWeapons[wid].damage,
                 gs->pending_drops_count);
    std::fflush(stderr);
    return true;
}

// Remove pending_drops[idx], shifting remaining entries down. Caller holds mtx.
void remove_pending_drop(cr::GameState* gs, int idx) {
    if (idx < 0 || idx >= gs->pending_drops_count) return;
    for (int i = idx; i < gs->pending_drops_count - 1; ++i) {
        gs->pending_drops[i] = gs->pending_drops[i + 1];
    }
    gs->pending_drops_count--;
}

bool wait_for(cr::GameState* gs, bool (*cond)(cr::GameState*)) {
    const timespec t = {0, 50000000L};
    while (!g_shutdown && !gs->shutdown_flag) {
        if (cond(gs)) return true;
        nanosleep(&t, nullptr);
    }
    return false;
}

bool both_attached(cr::GameState* gs) {
    pthread_mutex_lock(&gs->mtx);
    bool ok = gs->hip_pid > 0 && gs->asp_pid > 0;
    pthread_mutex_unlock(&gs->mtx);
    return ok;
}

bool players_chosen(cr::GameState* gs) {
    pthread_mutex_lock(&gs->mtx);
    int n = gs->num_players;
    pthread_mutex_unlock(&gs->mtx);
    return n >= cr::config::kMinPlayers && n <= cr::config::kMaxPlayers;
}

void roll_world(cr::GameState* gs) {
    std::srand(static_cast<unsigned>(cr::config::kRollNo));

    int ne = cr::config::kMinEnemies
           + std::rand() % (cr::config::kMaxEnemies - cr::config::kMinEnemies + 1);

    pthread_mutex_lock(&gs->mtx);
    gs->num_enemies = ne;
    gs->rng_state   = static_cast<std::uint32_t>(cr::config::kRollNo);

    for (int i = 0; i < gs->num_players; ++i) {
        cr::Entity& e = gs->players[i];
        std::memset(&e, 0, sizeof(e));
        e.id          = i;
        e.faction     = cr::Faction::Player;
        e.state       = cr::EntityState::Idle;
        e.max_hp      = cr::config::kRollNo
                      + cr::config::kPlayerHpRollLo
                      + std::rand() % (cr::config::kPlayerHpRollHi - cr::config::kPlayerHpRollLo + 1);
        e.hp          = e.max_hp;
        e.damage      = cr::config::kPlayerDmgBase + (cr::config::kRollNo % 10);
        e.speed       = cr::config::kPlayerSpeedNum / gs->num_players;
        e.max_stamina = cr::config::kPlayerMaxStamina;
        e.stamina     = 0;
        inventory_init(&e.inventory);
        pthread_mutex_init(&e.inventory.mtx, nullptr);
        sem_init(&e.turn_sem, 1, 0);
        sem_init(&e.done_sem, 1, 0);
    }

    for (int i = 0; i < gs->num_enemies; ++i) {
        cr::Entity& e = gs->enemies[i];
        std::memset(&e, 0, sizeof(e));
        e.id          = cr::config::kMaxPlayers + i;
        e.faction     = cr::Faction::Enemy;
        e.state       = cr::EntityState::Idle;
        e.max_hp      = (cr::config::kRollNo % 100)
                      + cr::config::kEnemyHpRollLo
                      + std::rand() % (cr::config::kEnemyHpRollHi - cr::config::kEnemyHpRollLo + 1);
        e.hp          = e.max_hp;
        e.damage      = cr::config::kEnemyDmgBase + ((cr::config::kRollNo / 10) % 10);
        e.speed       = cr::config::kEnemySpeedLo
                      + std::rand() % (cr::config::kEnemySpeedHi - cr::config::kEnemySpeedLo + 1);
        e.max_stamina = cr::config::kEnemyMaxStamina;
        e.stamina     = 0;
        inventory_init(&e.inventory);
        pthread_mutex_init(&e.inventory.mtx, nullptr);
        sem_init(&e.turn_sem, 1, 0);
        sem_init(&e.done_sem, 1, 0);
    }

    gs->pending_drops_count = 0;

    gs->alive_players = gs->num_players;
    gs->alive_enemies = gs->num_enemies;
    gs->turn          = 0;
    gs->phase         = cr::Phase::Running;
    pthread_mutex_unlock(&gs->mtx);

    std::printf("arbiter: rolled world — players=%d enemies=%d\n",
                gs->num_players, ne);
    for (int i = 0; i < gs->num_players; ++i) {
        const cr::Entity& e = gs->players[i];
        std::printf("  P%d hp=%d dmg=%d speed=%d maxStam=%d\n",
                    e.id, e.max_hp, e.damage, e.speed, e.max_stamina);
    }
    for (int i = 0; i < gs->num_enemies; ++i) {
        const cr::Entity& e = gs->enemies[i];
        std::printf("  E%d (id=%d) hp=%d dmg=%d speed=%d maxStam=%d\n",
                    i, e.id, e.max_hp, e.damage, e.speed, e.max_stamina);
    }
    std::fflush(stdout);
}

std::deque<int> g_ready_queue;
bool g_in_queue[cr::config::kMaxEntities] = {false};

void enqueue_if_full(cr::GameState* gs, cr::Entity& e) {
    if (e.state == cr::EntityState::Dead) return;
    if (e.state == cr::EntityState::Stunned) return;  // stunned entities cannot act
    if (e.stamina < e.max_stamina) return;
    if (g_in_queue[e.id]) return;
    g_ready_queue.push_back(e.id);
    g_in_queue[e.id] = true;
}

inline std::int64_t now_monotonic_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (std::int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// Lift any stuns whose 3-sec window has expired. Caller holds gs->mtx.
void lift_expired_stuns(cr::GameState* gs) {
    std::int64_t now = now_monotonic_ns();
    for (int i = 0; i < gs->num_players; ++i) {
        cr::Entity& e = gs->players[i];
        if (e.state == cr::EntityState::Stunned && now >= e.stun_unlock_ns) {
            e.state   = cr::EntityState::Idle;
            e.stunned = false;
        }
    }
    for (int i = 0; i < gs->num_enemies; ++i) {
        cr::Entity& e = gs->enemies[i];
        if (e.state == cr::EntityState::Stunned && now >= e.stun_unlock_ns) {
            e.state   = cr::EntityState::Idle;
            e.stunned = false;
        }
    }
}

int tick_and_pick(cr::GameState* gs) {
    pthread_mutex_lock(&gs->mtx);
    lift_expired_stuns(gs);
    for (int i = 0; i < gs->num_players; ++i) {
        cr::Entity& e = gs->players[i];
        if (e.state == cr::EntityState::Dead) continue;
        if (e.state == cr::EntityState::Stunned) continue;  // stamina frozen during stun
        e.stamina += e.speed;
        if (e.stamina > e.max_stamina) e.stamina = e.max_stamina;
    }
    for (int i = 0; i < gs->num_enemies; ++i) {
        cr::Entity& e = gs->enemies[i];
        if (e.state == cr::EntityState::Dead) continue;
        if (e.state == cr::EntityState::Stunned) continue;
        e.stamina += e.speed;
        if (e.stamina > e.max_stamina) e.stamina = e.max_stamina;
    }
    for (int i = 0; i < gs->num_players; ++i) enqueue_if_full(gs, gs->players[i]);
    for (int i = 0; i < gs->num_enemies; ++i) enqueue_if_full(gs, gs->enemies[i]);

    int id = -1;
    while (!g_ready_queue.empty()) {
        int candidate = g_ready_queue.front();
        g_ready_queue.pop_front();
        g_in_queue[candidate] = false;
        cr::Entity* ent = entity_by_id(gs, candidate);
        if (ent && ent->state != cr::EntityState::Dead) {
            id = candidate;
            break;
        }
    }
    pthread_mutex_unlock(&gs->mtx);
    return id;
}

bool consume_action(cr::GameState* gs, cr::Action& out, long timeout_ms) {
    timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec  += timeout_ms / 1000;
    deadline.tv_nsec += (timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000L; }

    while (sem_timedwait(&gs->actions.slots_used, &deadline) != 0) {
        if (errno == EINTR) continue;
        return false;
    }
    pthread_mutex_lock(&gs->actions.mtx);
    out = gs->actions.ring[gs->actions.head];
    gs->actions.head = (gs->actions.head + 1) % cr::config::kActionBufferCap;
    pthread_mutex_unlock(&gs->actions.mtx);
    sem_post(&gs->actions.slots_free);
    return true;
}

void apply_action(cr::GameState* gs, cr::Entity* e, const cr::Action& a) {
    pthread_mutex_lock(&gs->mtx);

    cr::Entity* target = (a.target_id >= 0) ? entity_by_id(gs, a.target_id) : nullptr;
    int dealt = 0;
    int target_hp_after = -1;
    pid_t stun_target_pid = 0;  // 0 = no stun fired this turn

    switch (a.type) {
        case cr::ActionType::Strike: {
            if (target && target->state != cr::EntityState::Dead) {
                int dmg = e->damage;
                target->hp -= dmg;
                if (target->hp < 0) target->hp = 0;
                dealt = dmg;
                target_hp_after = target->hp;
                if (target->hp == 0) {
                    target->state = cr::EntityState::Dead;
                    if (target->faction == cr::Faction::Enemy) {
                        gs->alive_enemies--;
                        gs->enemies_killed_total++;
                        try_drop_weapon(gs, target->id);
                    } else {
                        gs->alive_players--;
                    }
                }
            }
            e->stamina = 0;
            break;
        }
        case cr::ActionType::Exhaust: {
            if (target && target->state != cr::EntityState::Dead) {
                int dmg = e->damage;
                target->stamina -= dmg;
                if (target->stamina < 0) target->stamina = 0;
                dealt = dmg;
            }
            e->stamina = 0;
            break;
        }
        case cr::ActionType::Heal: {
            int heal = e->max_hp * cr::config::kHealPctMax / 100;
            e->hp += heal;
            if (e->hp > e->max_hp) e->hp = e->max_hp;
            dealt = heal;
            e->stamina = 0;
            break;
        }
        case cr::ActionType::Skip:
            e->stamina = e->max_stamina * cr::config::kSkipStaminaPct / 100;
            break;
        case cr::ActionType::UseWeapon: {
            int slot = a.weapon_slot;
            int wid  = (slot >= 0 && slot < cr::config::kInventorySlots)
                       ? e->inventory.slots[slot] : -1;
            if (wid >= 0 && target && target->state != cr::EntityState::Dead) {
                int dmg = cr::config::kWeapons[wid].damage;
                target->hp -= dmg;
                if (target->hp < 0) target->hp = 0;
                dealt = dmg;
                target_hp_after = target->hp;
                if (target->hp == 0) {
                    target->state = cr::EntityState::Dead;
                    if (target->faction == cr::Faction::Enemy) {
                        gs->alive_enemies--;
                        gs->enemies_killed_total++;
                        try_drop_weapon(gs, target->id);
                    } else {
                        gs->alive_players--;
                    }
                } else if (cr::config::kWeapons[wid].stuns) {
                    // Spec §5: stun for exactly 3 sec; signal-only delivery.
                    target->state          = cr::EntityState::Stunned;
                    target->stunned        = true;
                    target->stun_unlock_ns = now_monotonic_ns()
                        + (std::int64_t)cr::config::kStunDurationSec * 1000000000LL;
                    gs->stun_target_id     = target->id;
                    gs->stun_attacker_id   = e->id;
                    stun_target_pid = (target->faction == cr::Faction::Player)
                                      ? gs->hip_pid : gs->asp_pid;
                }
            }
            e->stamina = 0;
            break;
        }
        case cr::ActionType::SwapIn: {
            int new_slot = swap_in_from_long_term(&e->inventory, a.swap_in_id);
            dealt = (new_slot >= 0) ? new_slot : -1;
            e->stamina = 0;
            break;
        }
        case cr::ActionType::Pickup: {
            int idx = a.target_id;
            if (idx == -1 && gs->pending_drops_count > 0) idx = 0;  // first available
            if (idx >= 0 && idx < gs->pending_drops_count) {
                int wid  = gs->pending_drops[idx].weapon_id;
                int slot = allocate_or_swap(&e->inventory, wid);
                if (slot >= 0) {
                    dealt = wid;
                    remove_pending_drop(gs, idx);
                }
            }
            e->stamina = 0;
            break;
        }
        default:
            e->stamina = 0;
            break;
    }

    gs->turn++;
    int t = gs->turn;
    int s = e->stamina;

    cr::LogEntry& le = gs->log[gs->log_tail];
    le.turn      = static_cast<std::uint32_t>(t);
    le.actor_id  = e->id;
    le.target_id = a.target_id;
    le.type      = a.type;
    le.value     = dealt;
    gs->log_tail = (gs->log_tail + 1) % cr::config::kLogRingCap;
    if (gs->log_tail == gs->log_head) {
        gs->log_head = (gs->log_head + 1) % cr::config::kLogRingCap;
    }

    bool win  = gs->enemies_killed_total >= cr::config::kKillsToWin;
    bool lose = gs->alive_players <= 0;
    if (win || lose) {
        gs->phase = cr::Phase::GameOver;
        gs->shutdown_flag = 1;
    }

    pthread_mutex_unlock(&gs->mtx);

    if (target_hp_after >= 0) {
        std::printf("turn %d: %s%d %s -> id=%d (-%d) target_hp=%d  actor_sta=%d%s\n",
                    t, faction_str(e->faction), e->id, action_name(a.type),
                    a.target_id, dealt, target_hp_after, s,
                    stun_target_pid ? "  [STUN delivered]" : "");
    } else if (a.type == cr::ActionType::Heal) {
        std::printf("turn %d: %s%d Heal (+%d) hp=%d/%d  actor_sta=%d\n",
                    t, faction_str(e->faction), e->id, dealt, e->hp, e->max_hp, s);
    } else {
        std::printf("turn %d: %s%d %s  actor_sta=%d\n",
                    t, faction_str(e->faction), e->id, action_name(a.type), s);
    }
    if (win)  std::printf("arbiter: *** GAME OVER — players WIN (%d kills) ***\n",
                          gs->enemies_killed_total);
    if (lose) std::printf("arbiter: *** GAME OVER — all players dead ***\n");
    std::fflush(stdout);

    // Deliver stun signal OUTSIDE the mutex to avoid handler-vs-lock interactions.
    if (stun_target_pid > 0) {
        kill(stun_target_pid, SIGUSR1);
    }
}

void wake_all_for_shutdown(cr::GameState* gs) {
    for (int i = 0; i < gs->num_players; ++i) sem_post(&gs->players[i].turn_sem);
    for (int i = 0; i < gs->num_enemies; ++i) sem_post(&gs->enemies[i].turn_sem);
}

void destroy_state(cr::GameState* gs) {
    for (int i = 0; i < gs->num_players; ++i) {
        sem_destroy(&gs->players[i].turn_sem);
        sem_destroy(&gs->players[i].done_sem);
    }
    for (int i = 0; i < gs->num_enemies; ++i) {
        sem_destroy(&gs->enemies[i].turn_sem);
        sem_destroy(&gs->enemies[i].done_sem);
    }
    sem_destroy(&gs->render_ready);
    sem_destroy(&gs->actions.slots_used);
    sem_destroy(&gs->actions.slots_free);
    pthread_mutex_destroy(&gs->resources.mtx);
    pthread_mutex_destroy(&gs->actions.mtx);
    pthread_mutex_destroy(&gs->mtx);
}

}  // namespace cr_arb

int main() {
    if (!cr_arb::install_signals()) {
        std::fprintf(stderr, "arbiter: sigaction failed\n");
        return 1;
    }
    cr::GameState* gs = cr_arb::create_segment();
    if (!gs) return 1;
    cr_arb::g_state = gs;
    if (!cr_arb::init_state(gs)) {
        munmap(gs, cr::config::kShmSize); shm_unlink(cr::config::kShmName);
        return 1;
    }

    std::printf("arbiter: shm '%s' magic=0x%x version=%u pid=%d\n",
                cr::config::kShmName, gs->magic, gs->version, (int)getpid());
    std::fflush(stdout);

    pthread_t render_tid;
    bool render_started = false;
    if (pthread_create(&render_tid, nullptr, cr_arb::render_thread, gs) == 0) {
        render_started = true;
        std::printf("arbiter: render thread started\n");
        std::fflush(stdout);
    } else {
        std::fprintf(stderr, "arbiter: render thread failed to start (continuing headless)\n");
    }

    if (!cr_arb::wait_for(gs, cr_arb::both_attached)) goto teardown;
    std::printf("arbiter: hip=%d asp=%d attached\n",
                (int)gs->hip_pid, (int)gs->asp_pid);
    std::fflush(stdout);

    if (!cr_arb::wait_for(gs, cr_arb::players_chosen)) goto teardown;
    cr_arb::roll_world(gs);

    while (!cr_arb::g_shutdown && !gs->shutdown_flag) {
        timespec one_sec = {1, 0};
        nanosleep(&one_sec, nullptr);
        if (cr_arb::g_shutdown || gs->shutdown_flag) break;

        int id = cr_arb::tick_and_pick(gs);
        if (id < 0) continue;

        cr::Entity* e = cr_arb::entity_by_id(gs, id);
        if (!e) continue;

        sem_post(&e->turn_sem);

        cr::Action a;
        if (!cr_arb::consume_action(gs, a, cr::config::kNpcTurnTimeoutSec * 1000)) {
            if (cr_arb::g_shutdown || gs->shutdown_flag) break;
            std::printf("arbiter: timeout waiting for action from id=%d\n", id);
            std::fflush(stdout);
            continue;
        }

        timespec done_deadline;
        clock_gettime(CLOCK_REALTIME, &done_deadline);
        done_deadline.tv_sec += 1;
        sem_timedwait(&e->done_sem, &done_deadline);

        cr_arb::apply_action(gs, e, a);
    }

teardown:
    std::printf("arbiter: shutting down\n"); std::fflush(stdout);
    gs->shutdown_flag = 1;
    cr_arb::wake_all_for_shutdown(gs);

    timespec drain = {0, 300000000L};
    nanosleep(&drain, nullptr);

    if (render_started) pthread_join(render_tid, nullptr);

    cr_arb::destroy_state(gs);
    munmap(gs, cr::config::kShmSize);
    shm_unlink(cr::config::kShmName);
    std::printf("arbiter: shutdown ok\n");
    return 0;
}
