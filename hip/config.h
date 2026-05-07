#ifndef CR_COMMON_CONFIG_H
#define CR_COMMON_CONFIG_H

#include <cstddef>
#include <cstdint>

namespace cr {

struct Weapon {
    int  id;
    char name[24];
    int  slot_size;
    int  damage;
    bool stuns;
    bool is_artifact;
};

namespace config {

inline constexpr int          kRollNo     = 850;
inline constexpr const char*  kShmName    = "/chrono_rift_850";
inline constexpr std::uint32_t kShmMagic   = 0x43524654u;
inline constexpr std::uint32_t kShmVersion = 4u;
inline constexpr std::size_t   kShmSize    = 64u * 1024u;

inline constexpr int kMinPlayers  = 1;
inline constexpr int kMaxPlayers  = 4;
inline constexpr int kMinEnemies  = 2;
inline constexpr int kMaxEnemies  = 9;
inline constexpr int kMaxEntities = kMaxPlayers + kMaxEnemies;

inline constexpr int kInventorySlots = 20;
inline constexpr int kLongTermSlots  = 64;

inline constexpr int kKillsToWin = 10;

inline constexpr int kPlayerHpRollLo   = 100;
inline constexpr int kPlayerHpRollHi   = 1000;
inline constexpr int kEnemyHpRollLo    = 50;
inline constexpr int kEnemyHpRollHi    = 200;
inline constexpr int kPlayerDmgBase    = 10;
inline constexpr int kEnemyDmgBase     = 10;
inline constexpr int kPlayerSpeedNum   = 100;
inline constexpr int kEnemySpeedLo     = 10;
inline constexpr int kEnemySpeedHi     = 30;
inline constexpr int kPlayerMaxStamina = 100;
inline constexpr int kEnemyMaxStamina  = 150;
inline constexpr int kHealPctMax       = 10;
inline constexpr int kSkipStaminaPct   = 50;

inline constexpr long kStaminaTickNs      = 1000000000L;
inline constexpr long kRenderTickNs       =   33333333L;
inline constexpr int  kNpcTurnTimeoutSec  = 3;
inline constexpr int  kStunDurationSec    = 3;
inline constexpr int  kUltimateSuspendSec = 10;

inline constexpr int kEclipseSpawnTurnLo = 5;
inline constexpr int kEclipseSpawnTurnHi = 20;

inline constexpr int kWeaponDropPercent = 40;

inline constexpr int kActionBufferCap = 32;
inline constexpr int kLogRingCap      = 64;
inline constexpr int kMaxPendingDrops = 8;

enum WeaponId : int {
    kSolarCore = 0,
    kLunarBlade,
    kIronHalberd,
    kVenomDagger,
    kThunderstaff,
    kObsidianAxe,
    kFrostbow,
    kSplinterStick,
    kWeaponCount
};

inline constexpr Weapon kWeapons[kWeaponCount] = {
    { kSolarCore,     "Solar Core",     10, 95, true,  true  },
    { kLunarBlade,    "Lunar Blade",    10, 90, true,  true  },
    { kIronHalberd,   "Iron Halberd",    7, 55, true,  false },
    { kVenomDagger,   "Venom Dagger",    4, 30, false, false },
    { kThunderstaff,  "Thunderstaff",    6, 50, false, false },
    { kObsidianAxe,   "Obsidian Axe",    5, 45, false, false },
    { kFrostbow,      "Frostbow",        6, 48, false, false },
    { kSplinterStick, "Splinter Stick",  2, 12, false, false },
};

enum ArtifactId : int {
    kArtSolarCore    = 0,
    kArtLunarBlade   = 1,
    kArtEclipseRelic = 2,
    kArtifactCount
};

static_assert(kPlayerDmgBase + (kRollNo % 10) == 10);
static_assert(kEnemyDmgBase  + ((kRollNo / 10) % 10) == 15);
static_assert(kRollNo % 100 == 50);

}  // namespace config
}  // namespace cr

#endif
