#ifndef CR_COMMON_SHARED_H
#define CR_COMMON_SHARED_H

#include <cstdint>
#include <type_traits>

#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/types.h>

#include "config.h"

namespace cr {

struct Pos {
    int x;
    int y;
};

enum class Faction     : std::uint8_t { Player = 0, Enemy = 1 };
enum class EntityState : std::uint8_t { Idle = 0, Acting = 1, Stunned = 2, Dead = 3 };
enum class Phase       : std::uint8_t { Setup = 0, Running = 1, Paused = 2, GameOver = 3 };

enum class ActionType : std::uint8_t {
    None = 0,
    Strike,
    Exhaust,
    UseWeapon,
    SwapIn,
    Heal,
    Skip,
    Pickup,
    LockArtifact,
    ReleaseArtifact
};

struct Action {
    std::uint64_t seq;
    int           actor_id;
    ActionType    type;
    int           target_id;
    int           weapon_slot;
    int           swap_in_id;
};

struct Inventory {
    pthread_mutex_t mtx;
    int slots[cr::config::kInventorySlots];
    int long_term[cr::config::kLongTermSlots];
    int long_term_count;
};

struct Entity {
    int         id;
    Faction     faction;
    EntityState state;
    Pos         pos;

    int hp;
    int max_hp;
    int damage;
    int speed;
    int stamina;
    int max_stamina;

    Inventory inventory;

    sem_t turn_sem;
    sem_t done_sem;

    bool         stunned;
    std::int64_t stun_unlock_ns;

    pthread_t owner_thread;
    pid_t     owner_pid;
};

struct ActionBuffer {
    pthread_mutex_t mtx;
    sem_t           slots_free;
    sem_t           slots_used;
    int             head;
    int             tail;
    Action          ring[cr::config::kActionBufferCap];
};

struct ArtifactRow {
    int  artifact_id;
    int  weapon_id;
    bool present;
    int  held_by;
    int  wait_count;
    int  waiters[cr::config::kMaxEntities];
};

struct ResourceTable {
    pthread_mutex_t mtx;
    ArtifactRow     rows[cr::config::kArtifactCount];
    bool            wait_for[cr::config::kMaxEntities][cr::config::kMaxEntities];
};

struct LogEntry {
    std::uint32_t turn;
    int           actor_id;
    int           target_id;
    ActionType    type;
    int           value;
};

struct PendingDrop {
    int weapon_id;    // index into cr::config::kWeapons; -1 = slot empty
    int turn_dropped;
    int killed_id;    // entity id of the enemy that died (logging only)
};

struct GameState {
    std::uint32_t magic;
    std::uint32_t version;

    pthread_mutex_t mtx;

    Phase         phase;
    int           turn;
    int           num_players;
    int           num_enemies;
    int           alive_players;
    int           alive_enemies;
    int           enemies_killed_total;
    std::uint32_t rng_state;

    int          stun_target_id;
    int          stun_attacker_id;
    bool         ultimate_active;
    std::int64_t ultimate_resume_ns;

    pid_t arbiter_pid;
    pid_t hip_pid;
    pid_t asp_pid;

    Entity players[cr::config::kMaxPlayers];
    Entity enemies[cr::config::kMaxEnemies];

    ActionBuffer  actions;
    ResourceTable resources;

    LogEntry     log[cr::config::kLogRingCap];
    int          log_head;
    int          log_tail;

    PendingDrop  pending_drops[cr::config::kMaxPendingDrops];
    int          pending_drops_count;

    std::int64_t npc_turn_deadline_ns;

    int eclipse_spawn_turn;

    sem_t                 render_ready;
    volatile sig_atomic_t shutdown_flag;
};

static_assert(std::is_standard_layout_v<Pos>);
static_assert(std::is_standard_layout_v<Weapon>);
static_assert(std::is_standard_layout_v<Action>);
static_assert(std::is_standard_layout_v<Inventory>);
static_assert(std::is_standard_layout_v<Entity>);
static_assert(std::is_standard_layout_v<ActionBuffer>);
static_assert(std::is_standard_layout_v<ArtifactRow>);
static_assert(std::is_standard_layout_v<ResourceTable>);
static_assert(std::is_standard_layout_v<LogEntry>);
static_assert(std::is_standard_layout_v<PendingDrop>);
static_assert(std::is_standard_layout_v<GameState>);

static_assert(sizeof(GameState) <= cr::config::kShmSize);

}  // namespace cr

#endif
