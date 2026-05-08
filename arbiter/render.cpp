#include "render.h"
#include "config.h"

#include <SFML/Graphics.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>

namespace cr_arb {

namespace {

// ---------- Asset loading ----------

const char* kAssetPrefixes[] = {
    "assets/",
    "../assets/",
    "./assets/",
    "arbiter/assets/",
    nullptr,
};

const char* kFontCandidates[] = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
    "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    nullptr,
};

bool load_font(sf::Font& font, const char* asset_prefix) {
    if (asset_prefix) {
        std::string p = std::string(asset_prefix) + "ui/font.ttf";
        if (font.loadFromFile(p)) return true;
    }
    for (const char** p = kFontCandidates; *p; ++p) {
        if (font.loadFromFile(*p)) return true;
    }
    return false;
}

// 9 distinct enemy slot files. Each slot in the arena (idx 0..8) maps
// to a unique sprite, no repeats even at full party.
const char* kEnemyFiles[cr::config::kMaxEnemies] = {
    "enemies/m1.png",              // Gato
    "enemies/m2.png",              // Guardian
    "enemies/m3.png",              // Giga Gaia
    "enemies/m4_avianrex.png",
    "enemies/m5_lizardactyl.png",
    "enemies/m6_mammon.png",
    "enemies/m7_yellowbeast.png",
    "enemies/m8_bluebeast.png",
    "enemies/m9_redbeast.png",
};

const char* kEnemyAtkFiles[cr::config::kMaxEnemies] = {
    "enemies/m1_atk.png",
    "enemies/m2_atk.png",
    "enemies/m3_atk.png",
    "enemies/m4_atk.png",
    "enemies/m5_atk.png",
    "enemies/m6_atk.png",
    "enemies/m7_atk.png",
    "enemies/m8_atk.png",
    "enemies/m9_atk.png",
};

struct Assets {
    sf::Texture bg;
    sf::Texture player[cr::config::kMaxPlayers];
    sf::Texture player_atk[cr::config::kMaxPlayers];
    bool        player_atk_ok[cr::config::kMaxPlayers] = {false, false, false, false};
    sf::Texture enemy[cr::config::kMaxEnemies];
    sf::Texture enemy_atk[cr::config::kMaxEnemies];
    bool        enemy_atk_ok[cr::config::kMaxEnemies] = {false};
    sf::Texture cursor;
    bool        bg_ok      = false;
    bool        player_ok  = false;
    bool        enemy_ok   = false;
    bool        cursor_ok  = false;
    const char* prefix     = nullptr;
};

const char* discover_asset_prefix() {
    for (const char** p = kAssetPrefixes; *p; ++p) {
        sf::Texture probe;
        if (probe.loadFromFile(std::string(*p) + "bg/arena.png")) return *p;
    }
    return nullptr;
}

// Test before loading so SFML doesn't shout into stderr about missing
// optional files (every _atk variant is optional).
bool file_exists(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return f.good();
}

bool try_load(sf::Texture& tex, const std::string& p) {
    if (!file_exists(p)) return false;
    return tex.loadFromFile(p);
}

bool load_assets(Assets& a) {
    a.prefix = discover_asset_prefix();
    if (!a.prefix) {
        std::fprintf(stderr,
            "render: no assets/ folder found; run from project root.\n");
        return false;
    }
    std::fprintf(stderr, "render: assets prefix = '%s'\n", a.prefix);
    auto path = [&](const char* tail) {
        return std::string(a.prefix) + tail;
    };

    a.bg_ok     = try_load(a.bg,     path("bg/arena.png"));
    a.cursor_ok = try_load(a.cursor, path("ui/cursor.png"));

    a.player_ok = true;
    a.player_ok &= try_load(a.player[0], path("players/p0.png"));
    a.player_ok &= try_load(a.player[1], path("players/p1.png"));
    a.player_ok &= try_load(a.player[2], path("players/p2.png"));
    a.player_ok &= try_load(a.player[3], path("players/p3.png"));
    a.player_atk_ok[0] = try_load(a.player_atk[0], path("players/p0_atk.png"));
    a.player_atk_ok[1] = try_load(a.player_atk[1], path("players/p1_atk.png"));
    a.player_atk_ok[2] = try_load(a.player_atk[2], path("players/p2_atk.png"));
    a.player_atk_ok[3] = try_load(a.player_atk[3], path("players/p3_atk.png"));

    a.enemy_ok = true;
    for (int i = 0; i < cr::config::kMaxEnemies; ++i) {
        a.enemy_ok &= try_load(a.enemy[i],     path(kEnemyFiles[i]));
        a.enemy_atk_ok[i] = try_load(a.enemy_atk[i], path(kEnemyAtkFiles[i]));
    }

    for (int i = 0; i < cr::config::kMaxPlayers; ++i) {
        a.player[i].setSmooth(false);
        a.player_atk[i].setSmooth(false);
    }
    for (int i = 0; i < cr::config::kMaxEnemies; ++i) {
        a.enemy[i].setSmooth(false);
        a.enemy_atk[i].setSmooth(false);
    }
    a.bg.setSmooth(false);
    a.cursor.setSmooth(false);
    return true;
}

// ---------- Enum -> string helpers ----------

const char* phase_str(cr::Phase p) {
    switch (p) {
        case cr::Phase::Setup:    return "Setup";
        case cr::Phase::Running:  return "Running";
        case cr::Phase::Paused:   return "Paused";
        case cr::Phase::GameOver: return "Game Over";
    }
    return "?";
}

const char* state_str(cr::EntityState s) {
    switch (s) {
        case cr::EntityState::Idle:    return "IDLE";
        case cr::EntityState::Acting:  return "ACTING";
        case cr::EntityState::Stunned: return "STUNNED";
        case cr::EntityState::Dead:    return "DEAD";
    }
    return "?";
}

const char* action_str(cr::ActionType t) {
    switch (t) {
        case cr::ActionType::None:            return "None";
        case cr::ActionType::Strike:          return "Strike";
        case cr::ActionType::Exhaust:         return "Exhaust";
        case cr::ActionType::UseWeapon:       return "UseWeapon";
        case cr::ActionType::SwapIn:          return "SwapIn";
        case cr::ActionType::Heal:            return "Heal";
        case cr::ActionType::Skip:            return "Skip";
        case cr::ActionType::Pickup:          return "Pickup";
        case cr::ActionType::LockArtifact:    return "Lock";
        case cr::ActionType::ReleaseArtifact: return "Release";
    }
    return "?";
}

// ---------- Snapshot ----------

struct Snapshot {
    cr::Phase     phase;
    int           turn;
    int           num_players;
    int           num_enemies;
    int           alive_players;
    int           alive_enemies;
    int           enemies_killed_total;
    cr::Entity    players[cr::config::kMaxPlayers];
    cr::Entity    enemies[cr::config::kMaxEnemies];
    cr::LogEntry  log[cr::config::kLogRingCap];
    int           log_head;
    int           log_tail;

    int           art_holder[cr::config::kArtifactCount];
    int           art_waiters[cr::config::kArtifactCount];
    bool          ultimate_active;
    std::int64_t  ultimate_resume_ns;
    int           eclipse_spawn_turn;

    cr::PendingDrop pending_drops[cr::config::kMaxPendingDrops];
    int             pending_drops_count;
};

inline std::int64_t now_monotonic_ns_ui() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (std::int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void take_snapshot(cr::GameState* gs, Snapshot* s) {
    pthread_mutex_lock(&gs->mtx);
    s->phase                = gs->phase;
    s->turn                 = gs->turn;
    s->num_players          = gs->num_players;
    s->num_enemies          = gs->num_enemies;
    s->alive_players        = gs->alive_players;
    s->alive_enemies        = gs->alive_enemies;
    s->enemies_killed_total = gs->enemies_killed_total;
    std::memcpy(s->players, gs->players, sizeof(s->players));
    std::memcpy(s->enemies, gs->enemies, sizeof(s->enemies));
    std::memcpy(s->log,     gs->log,     sizeof(s->log));
    s->log_head             = gs->log_head;
    s->log_tail             = gs->log_tail;
    s->ultimate_active      = gs->ultimate_active;
    s->ultimate_resume_ns   = gs->ultimate_resume_ns;
    s->eclipse_spawn_turn   = gs->eclipse_spawn_turn;
    std::memcpy(s->pending_drops, gs->pending_drops, sizeof(s->pending_drops));
    s->pending_drops_count  = gs->pending_drops_count;
    pthread_mutex_unlock(&gs->mtx);

    pthread_mutex_lock(&gs->resources.mtx);
    for (int i = 0; i < cr::config::kArtifactCount; ++i) {
        const auto& row = gs->resources.rows[i];
        if (!row.present) {
            s->art_holder[i]  = -2;
            s->art_waiters[i] = 0;
        } else {
            s->art_holder[i]  = row.held_by;
            s->art_waiters[i] = row.wait_count;
        }
    }
    pthread_mutex_unlock(&gs->resources.mtx);
}

// ---------- Animation state (render thread only) ----------

struct EntityAnim {
    std::int64_t   act_started_ns = 0;
    std::int64_t   hit_started_ns = 0;
    cr::ActionType last_action    = cr::ActionType::None;
    int            target_id      = -1;
};

EntityAnim   g_anim_p[cr::config::kMaxPlayers];
EntityAnim   g_anim_e[cr::config::kMaxEnemies];
std::uint32_t g_last_seen_log_turn = 0;

// One in-flight arc per pending drop. Slots are reused; we match by
// (turn_dropped, killed_id) which is unique enough.
struct DropAnim {
    std::int64_t start_ns      = 0;
    int          turn_dropped  = -1;
    int          killed_id     = -1;
    float        from_x        = 0.f;
    float        from_y        = 0.f;
    bool         active        = false;
};
DropAnim g_drop_anims[cr::config::kMaxPendingDrops];

// Death particles — when an entity dies we burst ~10 scattering dots.
// Each entity gets one slot; particles are evaluated lazily on draw.
struct DeathBurst {
    std::int64_t start_ns = 0;
    float        cx       = 0.f;
    float        cy       = 0.f;
    sf::Color    base     = sf::Color::White;
    bool         active   = false;
};
DeathBurst        g_death_p[cr::config::kMaxPlayers];
DeathBurst        g_death_e[cr::config::kMaxEnemies];
cr::EntityState   g_prev_state_p[cr::config::kMaxPlayers] = {cr::EntityState::Idle};
cr::EntityState   g_prev_state_e[cr::config::kMaxEnemies] = {cr::EntityState::Idle};

inline EntityAnim* anim_for(int entity_id) {
    if (entity_id < 0) return nullptr;
    if (entity_id < cr::config::kMaxPlayers) return &g_anim_p[entity_id];
    int ei = entity_id - cr::config::kMaxPlayers;
    if (ei < cr::config::kMaxEnemies) return &g_anim_e[ei];
    return nullptr;
}

sf::Vector2f screen_center_for_id(int entity_id);  // forward decl

void update_anim_from_snapshot(const Snapshot& s) {
    int total = (s.log_tail - s.log_head + cr::config::kLogRingCap)
                % cr::config::kLogRingCap;
    std::int64_t now = now_monotonic_ns_ui();
    std::uint32_t newest = g_last_seen_log_turn;
    for (int k = 0; k < total; ++k) {
        int idx = (s.log_head + k) % cr::config::kLogRingCap;
        const auto& le = s.log[idx];
        if (le.turn <= g_last_seen_log_turn) continue;
        if (le.turn > newest) newest = le.turn;
        if (auto* a = anim_for(le.actor_id)) {
            a->act_started_ns = now;
            a->last_action    = le.type;
            a->target_id      = le.target_id;
        }
        if ((le.type == cr::ActionType::Strike
          || le.type == cr::ActionType::UseWeapon)
            && le.value > 0) {
            if (auto* t = anim_for(le.target_id)) {
                t->hit_started_ns = now;
            }
        }
    }
    g_last_seen_log_turn = newest;

    // ---------- Per-drop arc tracking ----------
    bool seen[cr::config::kMaxPendingDrops] = {false};
    for (int i = 0; i < s.pending_drops_count
                  && i < cr::config::kMaxPendingDrops; ++i) {
        const auto& pd = s.pending_drops[i];
        bool matched = false;
        for (int k = 0; k < cr::config::kMaxPendingDrops; ++k) {
            if (g_drop_anims[k].active
                && g_drop_anims[k].turn_dropped == pd.turn_dropped
                && g_drop_anims[k].killed_id    == pd.killed_id) {
                seen[k] = true;
                matched = true;
                break;
            }
        }
        if (!matched) {
            for (int k = 0; k < cr::config::kMaxPendingDrops; ++k) {
                if (!g_drop_anims[k].active) {
                    sf::Vector2f src = screen_center_for_id(pd.killed_id);
                    g_drop_anims[k].start_ns     = now;
                    g_drop_anims[k].turn_dropped = pd.turn_dropped;
                    g_drop_anims[k].killed_id    = pd.killed_id;
                    g_drop_anims[k].from_x       = src.x > 0.f ? src.x : 60.f;
                    g_drop_anims[k].from_y       = src.y > 0.f ? src.y : 360.f;
                    g_drop_anims[k].active       = true;
                    seen[k] = true;
                    break;
                }
            }
        }
    }
    for (int k = 0; k < cr::config::kMaxPendingDrops; ++k) {
        if (g_drop_anims[k].active && !seen[k]) {
            g_drop_anims[k].active = false;
        }
    }

    // ---------- Death-burst detection (state Idle/Stunned -> Dead) ----------
    for (int i = 0; i < s.num_players && i < cr::config::kMaxPlayers; ++i) {
        cr::EntityState prev = g_prev_state_p[i];
        cr::EntityState cur  = s.players[i].state;
        if (cur == cr::EntityState::Dead && prev != cr::EntityState::Dead) {
            sf::Vector2f c = screen_center_for_id(s.players[i].id);
            g_death_p[i].start_ns = now;
            g_death_p[i].cx       = c.x;
            g_death_p[i].cy       = c.y;
            g_death_p[i].base     = sf::Color(140, 200, 255);
            g_death_p[i].active   = true;
        }
        g_prev_state_p[i] = cur;
    }
    for (int i = 0; i < s.num_enemies && i < cr::config::kMaxEnemies; ++i) {
        cr::EntityState prev = g_prev_state_e[i];
        cr::EntityState cur  = s.enemies[i].state;
        if (cur == cr::EntityState::Dead && prev != cr::EntityState::Dead) {
            sf::Vector2f c = screen_center_for_id(s.enemies[i].id);
            g_death_e[i].start_ns = now;
            g_death_e[i].cx       = c.x;
            g_death_e[i].cy       = c.y;
            g_death_e[i].base     = sf::Color(255, 160, 140);
            g_death_e[i].active   = true;
        }
        g_prev_state_e[i] = cur;
    }
}

// ---------- Drawing primitives ----------

void draw_text(sf::RenderTarget& w, sf::Font& f, const std::string& s,
               float x, float y, unsigned size = 14,
               sf::Color color = sf::Color::White) {
    sf::Text t;
    t.setFont(f);
    t.setCharacterSize(size);
    t.setString(s);
    t.setFillColor(sf::Color(0, 0, 0, 180));
    t.setPosition(x + 1.f, y + 1.f);
    w.draw(t);
    t.setFillColor(color);
    t.setPosition(x, y);
    w.draw(t);
}

void draw_rect(sf::RenderTarget& w, float x, float y, float ww, float h,
               sf::Color fill, sf::Color outline = sf::Color::Transparent,
               float thick = 0.f) {
    sf::RectangleShape r({ww, h});
    r.setPosition(x, y);
    r.setFillColor(fill);
    r.setOutlineColor(outline);
    r.setOutlineThickness(thick);
    w.draw(r);
}

void draw_bar(sf::RenderTarget& w, float x, float y, float ww, float h,
              int val, int maxv, sf::Color fill) {
    draw_rect(w, x, y, ww, h, sf::Color(40, 40, 40));
    if (maxv <= 0) return;
    float frac = (float)val / (float)maxv;
    if (frac < 0.f) frac = 0.f;
    if (frac > 1.f) frac = 1.f;
    draw_rect(w, x, y, ww * frac, h, fill);
}


sf::Color hp_color(int hp, int max) {
    if (max <= 0) return sf::Color(80, 80, 80);
    float frac = (float)hp / (float)max;
    if (frac > 0.6f) return sf::Color(60, 200, 60);
    if (frac > 0.3f) return sf::Color(220, 200, 60);
    return sf::Color(220, 60, 60);
}

// Centered layout: 4 players at top of the 880-wide arena, 9 enemies just
// below them. Both rows are horizontally centered so the screen feels
// balanced no matter the party size.
sf::Vector2f screen_center_for_id(int entity_id) {
    if (entity_id < 0) return { -1.f, -1.f };
    if (entity_id < cr::config::kMaxPlayers) {
        // Players: 4 slots, 120 px spacing = 480 px wide. Center in 880-wide arena.
        const float x0 = 220.f;
        return { x0 + entity_id * 120.f + 30.f, 180.f + 30.f };
    }
    int ei = entity_id - cr::config::kMaxPlayers;
    if (ei < cr::config::kMaxEnemies) {
        // Enemies: 9 slots, 88 px spacing = 792 px wide. Center too.
        const float x0 = 48.f;
        return { x0 + ei * 88.f + 30.f, 330.f + 30.f };
    }
    return { -1.f, -1.f };
}

const char* weapon_abbrev(int wid) {
    switch (wid) {
        case 0: return "S"; case 1: return "L"; case 2: return "I";
        case 3: return "V"; case 4: return "T"; case 5: return "O";
        case 6: return "F"; case 7: return "p";
        default: return ".";
    }
}

sf::Color weapon_color(int wid) {
    switch (wid) {
        case 0: return sf::Color(255, 200,  60);
        case 1: return sf::Color( 80, 120, 220);
        case 2: return sf::Color(180, 180, 180);
        case 3: return sf::Color( 60, 200,  80);
        case 4: return sf::Color(220, 220,  60);
        case 5: return sf::Color( 60,  60,  80);
        case 6: return sf::Color(120, 200, 240);
        case 7: return sf::Color(180, 140,  80);
        default: return sf::Color(40, 40, 50);
    }
}

// ---------- Entity ----------

void draw_entity_box(sf::RenderTarget& w, sf::Font& f, bool has_font,
                     const Assets& assets,
                     const cr::Entity& e, float x, float y, bool is_player,
                     int idx_in_faction) {
    std::int64_t now = now_monotonic_ns_ui();
    EntityAnim* anim = is_player
        ? (idx_in_faction >= 0 && idx_in_faction < cr::config::kMaxPlayers
              ? &g_anim_p[idx_in_faction] : nullptr)
        : (idx_in_faction >= 0 && idx_in_faction < cr::config::kMaxEnemies
              ? &g_anim_e[idx_in_faction] : nullptr);

    float bob_y = 0.f, lunge_x = 0.f, lunge_y = 0.f;
    float hit_tint = 0.f;
    sf::Color tint = sf::Color::White;

    if (e.state != cr::EntityState::Dead) {
        bob_y = std::sin((float)now * 1.0e-9f * 2.5f + (float)e.id * 0.7f) * 1.5f;
    }

    bool in_attack_window = false;
    float atk_phase = 0.f;
    if (anim && anim->act_started_ns > 0) {
        const float total_ms = 600.f;
        float elapsed_ms = (float)(now - anim->act_started_ns) / 1.0e6f;
        if (elapsed_ms < total_ms) {
            in_attack_window = true;
            atk_phase = elapsed_ms / total_ms;
            float curve = std::sin(atk_phase * 3.14159265f);

            float reach_pct = 0.f;
            switch (anim->last_action) {
                case cr::ActionType::Strike:
                case cr::ActionType::UseWeapon:
                case cr::ActionType::Exhaust:
                    reach_pct = 0.55f; break;
                case cr::ActionType::Heal:
                    lunge_y = -curve * 14.f;
                    tint    = sf::Color(180, 255, 180);
                    break;
                case cr::ActionType::Pickup:
                case cr::ActionType::SwapIn:
                    lunge_y = -curve * 8.f; break;
                case cr::ActionType::LockArtifact:
                case cr::ActionType::ReleaseArtifact:
                    lunge_y = -curve * 6.f;
                    tint    = sf::Color(255, 220, 120);
                    break;
                default: break;
            }

            if (reach_pct > 0.f) {
                sf::Vector2f my_center(x + 30.f, y + 30.f);
                sf::Vector2f tgt = screen_center_for_id(anim->target_id);
                if (tgt.x > 0.f) {
                    sf::Vector2f d(tgt.x - my_center.x, tgt.y - my_center.y);
                    float len = std::sqrt(d.x * d.x + d.y * d.y);
                    if (len > 1.f) { d.x /= len; d.y /= len; }
                    float reach = len * reach_pct;
                    if (reach > 90.f) reach = 90.f;
                    lunge_x = curve * d.x * reach;
                    lunge_y = curve * d.y * reach;
                } else {
                    float dir = is_player ? +1.f : -1.f;
                    lunge_y = curve * 22.f * dir;
                }
            }
        }
    }

    if (anim && anim->hit_started_ns > 0) {
        float elapsed_ms = (float)(now - anim->hit_started_ns) / 1.0e6f;
        if (elapsed_ms < 250.f) {
            hit_tint = 1.f - elapsed_ms / 250.f;
        }
    }
    if (hit_tint > 0.f) {
        sf::Uint8 mix = (sf::Uint8)(hit_tint * 200.f);
        tint = sf::Color(255, (sf::Uint8)(255 - mix), (sf::Uint8)(255 - mix));
    }

    float dx = x + lunge_x;
    float dy = y + bob_y + lunge_y;

    auto is_swing_action = [](cr::ActionType t) {
        return t == cr::ActionType::Strike
            || t == cr::ActionType::UseWeapon
            || t == cr::ActionType::Exhaust;
    };
    bool use_atk = in_attack_window && anim && is_swing_action(anim->last_action)
                && atk_phase >= 0.30f && atk_phase <= 0.70f;

    bool drew_sprite = false;
    if (is_player && assets.player_ok && idx_in_faction >= 0
        && idx_in_faction < cr::config::kMaxPlayers) {
        const sf::Texture& tex = (use_atk && assets.player_atk_ok[idx_in_faction])
            ? assets.player_atk[idx_in_faction]
            : assets.player[idx_in_faction];
        sf::Sprite spr(tex);
        sf::FloatRect b = spr.getLocalBounds();
        if (b.width > 0 && b.height > 0) {
            spr.setScale(60.f / b.width, 60.f / b.height);
        }
        spr.setPosition(dx, dy);
        if (e.state == cr::EntityState::Dead) {
            spr.setColor(sf::Color(120, 120, 120));
        } else {
            spr.setColor(tint);
        }
        w.draw(spr);
        drew_sprite = true;
    } else if (!is_player && assets.enemy_ok && idx_in_faction >= 0
               && idx_in_faction < cr::config::kMaxEnemies) {
        int ei = idx_in_faction;
        const sf::Texture& tex = (use_atk && assets.enemy_atk_ok[ei])
            ? assets.enemy_atk[ei]
            : assets.enemy[ei];
        sf::Sprite spr(tex);
        sf::FloatRect b = spr.getLocalBounds();
        if (b.width > 0 && b.height > 0) {
            spr.setScale(60.f / b.width, 60.f / b.height);
        }
        spr.setPosition(dx, dy);
        if (e.state == cr::EntityState::Dead) {
            spr.setColor(sf::Color(120, 120, 120));
        } else {
            spr.setColor(tint);
        }
        w.draw(spr);
        drew_sprite = true;
    }

    x = dx;
    y = dy;

    if (!drew_sprite) {
        sf::Color fill = e.state == cr::EntityState::Dead
            ? sf::Color(80, 80, 80)
            : (is_player ? sf::Color(60, 100, 220) : sf::Color(200, 60, 60));
        draw_rect(w, x, y, 60, 60, fill);
    }

    if (e.state == cr::EntityState::Stunned) {
        sf::CircleShape ring(34.f);
        ring.setOrigin(34.f, 34.f);
        ring.setPosition(x + 30.f, y + 50.f);
        ring.setFillColor(sf::Color::Transparent);
        ring.setOutlineColor(sf::Color(180, 60, 220, 200));
        ring.setOutlineThickness(2.f);
        w.draw(ring);
        if (has_font) {
            std::int64_t nn = now_monotonic_ns_ui();
            std::int64_t rem_ns = e.stun_unlock_ns - nn;
            if (rem_ns < 0) rem_ns = 0;
            int rem_sec = (int)((rem_ns + 999999999LL) / 1000000000LL);
            char sbuf[16];
            std::snprintf(sbuf, sizeof(sbuf), "stun %ds", rem_sec);
            draw_text(w, f, sbuf, x + 4, y + 64, 12, sf::Color(220, 160, 240));
        }
    }

    if (has_font) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%s%d", is_player ? "P" : "E", e.id);
        sf::Color tag = e.state == cr::EntityState::Dead
            ? sf::Color(140, 140, 140)
            : (is_player ? sf::Color(140, 200, 255) : sf::Color(255, 160, 140));
        draw_text(w, f, buf, x + 22, y - 14, 12, tag);
    }

    draw_bar(w, x, y + 62, 60, 4, e.hp,      e.max_hp,      hp_color(e.hp, e.max_hp));
    draw_bar(w, x, y + 67, 60, 3, e.stamina, e.max_stamina, sf::Color(60, 200, 220));

    if (e.state == cr::EntityState::Dead) {
        sf::Vertex line1[] = {
            {{x, y}, sf::Color(220, 60, 60, 220)},
            {{x + 60, y + 60}, sf::Color(220, 60, 60, 220)}
        };
        sf::Vertex line2[] = {
            {{x + 60, y}, sf::Color(220, 60, 60, 220)},
            {{x, y + 60}, sf::Color(220, 60, 60, 220)}
        };
        w.draw(line1, 2, sf::Lines);
        w.draw(line2, 2, sf::Lines);
    }
}

// ---------- Panels ----------

void draw_header(sf::RenderTarget& w, sf::Font& f, const Snapshot& s, float fps) {
    draw_rect(w, 0, 0, 1280, 56, sf::Color(20, 20, 30));
    char buf[160];
    std::snprintf(buf, sizeof(buf), "CHRONO RIFT   Turn %d   Phase: %s",
                  s.turn, phase_str(s.phase));
    draw_text(w, f, buf, 12, 8, 22, sf::Color::White);
    std::snprintf(buf, sizeof(buf),
                  "Players: %d/%d alive   Enemies killed: %d / %d",
                  s.alive_players, s.num_players,
                  s.enemies_killed_total, cr::config::kKillsToWin);
    draw_text(w, f, buf, 12, 34, 14, sf::Color(180, 180, 200));

    char fpsbuf[32];
    std::snprintf(fpsbuf, sizeof(fpsbuf), "%5.1f fps", fps);
    draw_text(w, f, fpsbuf, 1180, 12, 14, sf::Color(120, 220, 120));
}

void draw_pending_drops_shelf(sf::RenderTarget& w, sf::Font& f, bool has_font,
                              const Snapshot& s) {
    // Always-visible band so the player knows where dropped weapons land,
    // even before any enemy has dropped one. Sits above the player row.
    const int sw = 36, sh = 36;
    const int panel_x = 280, panel_y = 60, panel_w = 580, panel_h = 60;
    draw_rect(w, panel_x, panel_y, panel_w, panel_h,
              sf::Color(28, 22, 12), sf::Color(180, 140, 70), 2.f);
    if (has_font) {
        draw_text(w, f, "ENEMY DROPS",
                  panel_x + 8, panel_y + 4, 13, sf::Color(255, 220, 120));
        draw_text(w, f, "press  p <i>  on your turn",
                  panel_x + 8, panel_y + 22, 11, sf::Color(180, 180, 200));
    }
    if (s.pending_drops_count <= 0) {
        if (has_font) {
            draw_text(w, f, "(none yet)",
                      panel_x + 200, panel_y + 22, 13, sf::Color(120, 120, 140));
        }
        return;
    }
    const int x0 = panel_x + 200, y0 = panel_y + 12;

    std::int64_t now = now_monotonic_ns_ui();
    const float arc_ms = 700.f;

    for (int i = 0; i < s.pending_drops_count
                  && i < cr::config::kMaxPendingDrops; ++i) {
        int wid = s.pending_drops[i].weapon_id;
        sf::Color fill = weapon_color(wid);

        // Resting position in the shelf for this slot. Wider spacing so the
        // index hint underneath each chip doesn't overlap its neighbour.
        float target_x = x0 + i * (sw + 14) + sw * 0.5f;
        float target_y = y0 + sh * 0.5f;
        float draw_cx = target_x;
        float draw_cy = target_y;
        float scale   = 1.f;

        // Find the arc anim for this drop (matched by turn_dropped + killed_id).
        const DropAnim* anim = nullptr;
        for (int k = 0; k < cr::config::kMaxPendingDrops; ++k) {
            if (g_drop_anims[k].active
                && g_drop_anims[k].turn_dropped == s.pending_drops[i].turn_dropped
                && g_drop_anims[k].killed_id    == s.pending_drops[i].killed_id) {
                anim = &g_drop_anims[k];
                break;
            }
        }

        if (anim) {
            float elapsed_ms = (float)(now - anim->start_ns) / 1.0e6f;
            if (elapsed_ms < arc_ms) {
                // In flight: parabolic arc from (from_x, from_y) -> target.
                float t      = elapsed_ms / arc_ms;
                float eased  = 1.f - (1.f - t) * (1.f - t);  // ease-out quadratic
                float lin_x  = anim->from_x * (1.f - eased) + target_x * eased;
                float lin_y  = anim->from_y * (1.f - eased) + target_y * eased;
                float arc_h  = 90.f;  // peak above the lerp midpoint
                float bump   = -std::sin(t * 3.14159265f) * arc_h;
                draw_cx = lin_x;
                draw_cy = lin_y + bump;
                // Spin the chip while it falls — multiplicative wobble looks
                // more like physical motion than rigid translation.
                scale = 0.7f + 0.3f * std::abs(std::sin(t * 6.28318f));
            } else {
                // Just landed — small settle-pop within the next 200 ms.
                float over_ms = elapsed_ms - arc_ms;
                if (over_ms < 200.f) {
                    float p = over_ms / 200.f;
                    scale = 1.f + 0.3f * std::sin(p * 3.14159265f);
                }
            }
        }

        float w2 = (sw - 2) * scale;
        float h2 = sh * scale;
        draw_rect(w, draw_cx - w2 * 0.5f, draw_cy - h2 * 0.5f, w2, h2,
                  fill, sf::Color(255, 230, 100), 2.f);
        if (has_font) {
            draw_text(w, f, weapon_abbrev(wid),
                      draw_cx - 5, draw_cy - 10, 18, sf::Color(20, 20, 30));
            // Index hint so the player can read off `p 0` / `p 1` directly.
            char ix[8];
            std::snprintf(ix, sizeof(ix), "p %d", i);
            draw_text(w, f, ix, target_x - 8, target_y + sh * 0.5f + 2,
                      11, sf::Color(255, 220, 140));
        }
    }
}

void draw_inventory_strip(sf::RenderTarget& w, sf::Font& f, bool has_font,
                          const Snapshot& s) {
    // Dedicated panel on the right side, between the ARTIFACTS box (ends y=370)
    // and the ACTION LOG (starts y=416). Always visible, never overlapped by
    // status text rows that depend on party size.
    const int panel_x = 880, panel_y = 376, panel_w = 400, panel_h = 38;
    draw_rect(w, panel_x, panel_y, panel_w, panel_h,
              sf::Color(20, 18, 32), sf::Color(120, 120, 180), 1.5f);
    if (!has_font || s.num_players <= 0) return;

    const cr::Entity& p = s.players[0];
    int used = 0;
    for (int i = 0; i < cr::config::kInventorySlots; ++i) {
        if (p.inventory.slots[i] >= 0) used++;
    }
    char label[64];
    std::snprintf(label, sizeof(label), "P0 INVENTORY  (%d / %d)",
                  used, cr::config::kInventorySlots);
    draw_text(w, f, label, panel_x + 8, panel_y + 4, 12,
              sf::Color(255, 220, 120));

    if (used == 0) {
        draw_text(w, f, "no weapons yet  -  pick from DROPS",
                  panel_x + 8, panel_y + 20, 11, sf::Color(160, 160, 180));
        return;
    }

    // Chips (one per contiguous weapon run, with xN span hint).
    const int sw = 22, sh = 16;
    int draw_idx = 0;
    int last_wid = -2;
    for (int i = 0; i < cr::config::kInventorySlots; ++i) {
        int wid = p.inventory.slots[i];
        if (wid < 0) continue;
        if (wid == last_wid) continue;
        last_wid = wid;
        int span = 1;
        for (int j = i + 1; j < cr::config::kInventorySlots
                          && p.inventory.slots[j] == wid; ++j) span++;

        float cx = panel_x + 160 + draw_idx * (sw + 14);
        sf::Color fill = weapon_color(wid);
        draw_rect(w, cx, panel_y + 18, sw, sh, fill,
                  sf::Color(255, 230, 100), 1.f);
        draw_text(w, f, weapon_abbrev(wid), cx + 6, panel_y + 18,
                  13, sf::Color(20, 20, 30));
        char span_lbl[8];
        std::snprintf(span_lbl, sizeof(span_lbl), "x%d", span);
        draw_text(w, f, span_lbl, cx + sw + 1, panel_y + 19,
                  11, sf::Color(180, 200, 220));
        draw_idx++;
    }
}

// Burst pseudo-randomness — derive 10 particle vectors from a seed so
// each death burst has a consistent but distinct scatter pattern.
void draw_death_burst(sf::RenderTarget& w, const DeathBurst& db, int seed) {
    if (!db.active) return;
    std::int64_t now = now_monotonic_ns_ui();
    float elapsed_ms = (float)(now - db.start_ns) / 1.0e6f;
    const float total_ms = 700.f;
    if (elapsed_ms >= total_ms) return;

    float t     = elapsed_ms / total_ms;        // 0..1
    float fade  = 1.f - t;                       // alpha multiplier
    sf::Uint8 a = (sf::Uint8)(255.f * fade);

    const int N = 12;
    for (int i = 0; i < N; ++i) {
        // Cheap deterministic hash for angle + speed per particle.
        unsigned h = (unsigned)(seed * 73856093u) ^ (unsigned)(i * 19349663u);
        float ang  = (float)(h % 360u) * (3.14159265f / 180.f);
        float spd  = 60.f + (float)((h >> 8) % 60u);   // 60..120 px/s
        float dx   = std::cos(ang) * spd * t;
        float dy   = std::sin(ang) * spd * t;
        // Gravity drag — pull particles down over time.
        dy += 0.5f * 220.f * t * t;

        sf::CircleShape p(2.5f);
        p.setOrigin(2.5f, 2.5f);
        p.setPosition(db.cx + dx, db.cy + dy);
        sf::Color c = db.base;
        c.a = a;
        p.setFillColor(c);
        w.draw(p);
    }
}

void draw_arena(sf::RenderTarget& w, sf::Font& f, bool has_font,
                const Assets& assets, const Snapshot& s) {
    if (assets.bg_ok) {
        sf::Sprite bg(assets.bg);
        sf::FloatRect b = bg.getLocalBounds();
        if (b.width > 0 && b.height > 0) {
            bg.setScale(880.f / b.width, 360.f / b.height);
        }
        bg.setPosition(0, 56);
        w.draw(bg);
    } else {
        draw_rect(w, 0, 56, 880, 360, sf::Color(15, 15, 22));
    }
    if (has_font) draw_text(w, f, "ARENA", 8, 60, 14, sf::Color(255, 255, 180));

    // Players: row centered horizontally above the enemy row.
    for (int i = 0; i < s.num_players; ++i) {
        float x = 220 + i * 120;
        float y = 180;
        draw_entity_box(w, f, has_font, assets, s.players[i], x, y, true, i);
    }
    // Enemies: row centered horizontally just below the players.
    for (int i = 0; i < s.num_enemies; ++i) {
        float x = 48 + i * 88;
        float y = 330;
        draw_entity_box(w, f, has_font, assets, s.enemies[i], x, y, false, i);
    }
    // Death bursts on top of everyone.
    for (int i = 0; i < cr::config::kMaxPlayers; ++i) {
        draw_death_burst(w, g_death_p[i], 100 + i);
    }
    for (int i = 0; i < cr::config::kMaxEnemies; ++i) {
        draw_death_burst(w, g_death_e[i], 200 + i);
    }
}

void draw_side(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
    draw_rect(w, 880, 56, 400, 180, sf::Color(20, 20, 30));
    draw_text(w, f, "TURN ORDER (top 5 by stamina%)", 892, 62, 14,
              sf::Color(180, 180, 200));

    struct Item { int id; float frac; bool is_player; };
    Item items[cr::config::kMaxEntities];
    int n = 0;
    for (int i = 0; i < s.num_players; ++i) {
        const auto& e = s.players[i];
        if (e.state == cr::EntityState::Dead || e.max_stamina <= 0) continue;
        items[n++] = { e.id, (float)e.stamina / e.max_stamina, true };
    }
    for (int i = 0; i < s.num_enemies; ++i) {
        const auto& e = s.enemies[i];
        if (e.state == cr::EntityState::Dead || e.max_stamina <= 0) continue;
        items[n++] = { e.id, (float)e.stamina / e.max_stamina, false };
    }
    std::sort(items, items + n, [](const Item& a, const Item& b) {
        return a.frac > b.frac;
    });
    int show = n < 5 ? n : 5;
    for (int i = 0; i < show; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%s%d   %3.0f%%",
                      items[i].is_player ? "P" : "E",
                      items[i].id, items[i].frac * 100.f);
        draw_text(w, f, buf, 900, 84 + i * 22, 14, sf::Color::White);
    }

    draw_rect(w, 880, 240, 400, 176, sf::Color(15, 15, 22));
    draw_text(w, f, "ARTIFACTS", 892, 246, 14, sf::Color(180, 180, 200));
    static const char* art_names[] = { "Solar Core", "Lunar Blade", "Eclipse Relic" };
    for (int i = 0; i < 3; ++i) {
        char buf[64];
        sf::Color col = sf::Color(160, 160, 180);
        if (s.art_holder[i] == -2) {
            std::snprintf(buf, sizeof(buf), "%-13s : -- absent --", art_names[i]);
            col = sf::Color(120, 120, 140);
        } else if (s.art_holder[i] == -1) {
            std::snprintf(buf, sizeof(buf), "%-13s : free", art_names[i]);
            col = sf::Color(120, 200, 120);
        } else {
            const char* fac = (s.art_holder[i] < cr::config::kMaxPlayers) ? "P" : "E";
            std::snprintf(buf, sizeof(buf), "%-13s : %s%d  (q=%d)",
                          art_names[i], fac, s.art_holder[i], s.art_waiters[i]);
            col = sf::Color(255, 220, 100);
        }
        draw_text(w, f, buf, 900, 268 + i * 22, 14, col);
    }
    if (s.art_holder[cr::config::kArtEclipseRelic] == -2) {
        char rel[64];
        std::snprintf(rel, sizeof(rel),
                      "Eclipse Relic spawns @ turn %d", s.eclipse_spawn_turn);
        draw_text(w, f, rel, 900, 268 + 3 * 22, 13, sf::Color(180, 120, 200));
    }
}

void draw_status_and_log(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
    draw_rect(w, 0, 416, 640, 304, sf::Color(20, 20, 30));
    draw_text(w, f, "STATUS", 12, 422, 14, sf::Color(180, 180, 200));

    int row = 0;
    for (int i = 0; i < s.num_players; ++i) {
        const auto& e = s.players[i];
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "P%d  hp=%d/%d  sta=%d/%d  %s",
                      e.id, e.hp, e.max_hp, e.stamina, e.max_stamina,
                      state_str(e.state));
        draw_text(w, f, buf, 12, 444 + row * 18, 13, sf::Color::White);
        row++;
    }
    for (int i = 0; i < s.num_enemies; ++i) {
        const auto& e = s.enemies[i];
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "E%d  hp=%d/%d  sta=%d/%d  %s",
                      e.id, e.hp, e.max_hp, e.stamina, e.max_stamina,
                      state_str(e.state));
        draw_text(w, f, buf, 12, 444 + row * 18, 13, sf::Color::White);
        row++;
    }

    draw_rect(w, 640, 416, 640, 304, sf::Color(15, 15, 22));
    draw_text(w, f, "ACTION LOG (latest)", 652, 422, 14, sf::Color(180, 180, 200));

    int total = (s.log_tail - s.log_head + cr::config::kLogRingCap)
                % cr::config::kLogRingCap;
    int show = total < 14 ? total : 14;
    for (int k = 0; k < show; ++k) {
        int idx = (s.log_tail - 1 - k + cr::config::kLogRingCap)
                  % cr::config::kLogRingCap;
        const auto& le = s.log[idx];
        char buf[200];
        if (le.target_id >= 0) {
            std::snprintf(buf, sizeof(buf),
                          "T%-3u  id=%d %s -> id=%d (%d)",
                          le.turn, le.actor_id, action_str(le.type),
                          le.target_id, le.value);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "T%-3u  id=%d %s (%d)",
                          le.turn, le.actor_id,
                          action_str(le.type), le.value);
        }
        draw_text(w, f, buf, 652, 444 + k * 18, 13, sf::Color::White);
    }
}

void draw_ultimate_banner(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
    if (!s.ultimate_active) return;
    std::int64_t now = now_monotonic_ns_ui();
    std::int64_t rem_ns = s.ultimate_resume_ns - now;
    if (rem_ns < 0) rem_ns = 0;
    int rem_sec = (int)((rem_ns + 999999999LL) / 1000000000LL);

    float pulse = 0.5f + 0.5f * std::sin((float)now * 1e-9f * 4.f);
    sf::Uint8 alpha = (sf::Uint8)(80 + 80 * pulse);
    draw_rect(w, 0, 56, 1280, 60, sf::Color(150, 60, 220, alpha));
    char buf[96];
    std::snprintf(buf, sizeof(buf),
                  "ULTIMATE ABILITY ACTIVE  -  ASP suspended  -  resume in %d s",
                  rem_sec);
    draw_text(w, f, buf, 16, 70, 26, sf::Color(255, 240, 200));
}

void draw_endgame_overlay(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
    if (s.phase != cr::Phase::GameOver) return;
    bool win = s.enemies_killed_total >= cr::config::kKillsToWin;
    draw_rect(w, 0, 0, 1280, 720, sf::Color(0, 0, 0, 200));
    const char* big = win ? "VICTORY" : "DEFEAT";
    sf::Color col   = win ? sf::Color(120, 240, 140) : sf::Color(240, 100, 100);
    draw_text(w, f, big, 470, 280, 90, col);
    char sub[160];
    if (win) {
        std::snprintf(sub, sizeof(sub),
                      "Players defeated %d enemies. (Roll 23i-0850)",
                      s.enemies_killed_total);
    } else {
        std::snprintf(sub, sizeof(sub),
                      "All players have fallen. Kills: %d / %d",
                      s.enemies_killed_total, cr::config::kKillsToWin);
    }
    draw_text(w, f, sub, 380, 400, 18, sf::Color(220, 220, 220));
    draw_text(w, f, "Close window to exit.", 510, 440, 14,
              sf::Color(180, 180, 180));
}

}  // namespace

void* render_thread(void* arg) {
    auto* gs = static_cast<cr::GameState*>(arg);

    sf::ContextSettings ctx;
    ctx.antialiasingLevel = 0;
    sf::RenderWindow window(sf::VideoMode(1280, 720), "Chrono Rift",
                            sf::Style::Default, ctx);
    window.setVerticalSyncEnabled(true);
    window.setFramerateLimit(60);

    Assets assets;
    bool any = load_assets(assets);
    std::fprintf(stderr,
                 "render: assets bg=%d players=%d enemies=%d cursor=%d\n",
                 assets.bg_ok, assets.player_ok, assets.enemy_ok, assets.cursor_ok);
    (void)any;

    sf::Font font;
    bool has_font = load_font(font, assets.prefix);
    if (!has_font) {
        std::fprintf(stderr, "render: warning - no font found, text disabled\n");
    }

    Snapshot snap;
    std::memset(&snap, 0, sizeof(snap));

    std::int64_t last_frame_ns = now_monotonic_ns_ui();
    float fps_smooth = 60.f;

    while (window.isOpen() && !gs->shutdown_flag) {
        sf::Event ev;
        while (window.pollEvent(ev)) {
            if (ev.type == sf::Event::Closed) {
                gs->shutdown_flag = 1;
                window.close();
            }
        }
        if (!window.isOpen()) break;

        take_snapshot(gs, &snap);
        update_anim_from_snapshot(snap);
        window.clear(sf::Color(8, 8, 12));
        if (has_font) {
            draw_header(window, font, snap, fps_smooth);
            draw_pending_drops_shelf(window, font, has_font, snap);
            draw_arena(window, font, has_font, assets, snap);
            draw_inventory_strip(window, font, has_font, snap);
            draw_side(window, font, snap);
            draw_status_and_log(window, font, snap);
            draw_ultimate_banner(window, font, snap);
            draw_endgame_overlay(window, font, snap);
        } else {
            draw_arena(window, font, has_font, assets, snap);
        }
        window.display();

        std::int64_t now = now_monotonic_ns_ui();
        std::int64_t dt_ns = now - last_frame_ns;
        last_frame_ns = now;
        if (dt_ns > 0) {
            float inst = 1.0e9f / (float)dt_ns;
            fps_smooth = 0.9f * fps_smooth + 0.1f * inst;
        }
    }
    if (window.isOpen()) window.close();
    return nullptr;
}

}  // namespace cr_arb
