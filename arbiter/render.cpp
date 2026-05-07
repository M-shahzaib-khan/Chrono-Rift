#include "render.h"
#include "config.h"

#include <SFML/Graphics.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace cr_arb {

namespace {

const char* kAssetPrefixes[] = {
    "assets/",                       // CWD = project root (canonical)
    "../assets/",                    // CWD = arbiter/, hip/, or asp/
    "./assets/",
    "arbiter/assets/",               // CWD = parent of project root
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

struct Assets {
    sf::Texture bg;
    sf::Texture player[cr::config::kMaxPlayers];
    sf::Texture player_atk[cr::config::kMaxPlayers];
    bool        player_atk_ok[cr::config::kMaxPlayers] = {false, false, false, false};
    sf::Texture enemy[3];   // m1, m2, m3 cycled
    sf::Texture enemy_atk[3];
    bool        enemy_atk_ok[3] = {false, false, false};
    sf::Texture cursor;
    bool        bg_ok      = false;
    bool        player_ok  = false;  // all four loaded
    bool        enemy_ok   = false;  // all three loaded
    bool        cursor_ok  = false;
    const char* prefix     = nullptr;
};

// Probe candidate prefixes by trying to load the bg; whichever one wins
// is reused for every other asset. Lets the binary work regardless of
// whether the user runs from project root, from arbiter/, or anywhere
// else with a reasonable relationship to assets/.
const char* discover_asset_prefix() {
    for (const char** p = kAssetPrefixes; *p; ++p) {
        sf::Texture probe;
        if (probe.loadFromFile(std::string(*p) + "bg/arena.png")) return *p;
    }
    return nullptr;
}

bool load_assets(Assets& a) {
    a.prefix = discover_asset_prefix();
    if (!a.prefix) {
        std::fprintf(stderr,
            "render: no assets/ folder found in any candidate prefix; falling back to colored squares.\n"
            "        run the binary from the project root (e.g. ./arbiter/arbiter), or place assets/\n"
            "        under one of: %s, %s, %s\n",
            kAssetPrefixes[0], kAssetPrefixes[1], kAssetPrefixes[2]);
        return false;
    }
    std::fprintf(stderr, "render: assets prefix = '%s'\n", a.prefix);

    auto path = [&](const char* tail) {
        return std::string(a.prefix) + tail;
    };

    a.bg_ok     = a.bg.loadFromFile(path("bg/arena.png"));
    a.cursor_ok = a.cursor.loadFromFile(path("ui/cursor.png"));

    a.player_ok = true;
    a.player_ok &= a.player[0].loadFromFile(path("players/p0.png"));
    a.player_ok &= a.player[1].loadFromFile(path("players/p1.png"));
    a.player_ok &= a.player[2].loadFromFile(path("players/p2.png"));
    a.player_ok &= a.player[3].loadFromFile(path("players/p3.png"));

    // Optional attack-pose variants. Missing files are fine — we just
    // fall back to the idle frame during lunge.
    a.player_atk_ok[0] = a.player_atk[0].loadFromFile(path("players/p0_atk.png"));
    a.player_atk_ok[1] = a.player_atk[1].loadFromFile(path("players/p1_atk.png"));
    a.player_atk_ok[2] = a.player_atk[2].loadFromFile(path("players/p2_atk.png"));
    a.player_atk_ok[3] = a.player_atk[3].loadFromFile(path("players/p3_atk.png"));

    a.enemy_ok = true;
    a.enemy_ok &= a.enemy[0].loadFromFile(path("enemies/m1.png"));
    a.enemy_ok &= a.enemy[1].loadFromFile(path("enemies/m2.png"));
    a.enemy_ok &= a.enemy[2].loadFromFile(path("enemies/m3.png"));

    a.enemy_atk_ok[0] = a.enemy_atk[0].loadFromFile(path("enemies/m1_atk.png"));
    a.enemy_atk_ok[1] = a.enemy_atk[1].loadFromFile(path("enemies/m2_atk.png"));
    a.enemy_atk_ok[2] = a.enemy_atk[2].loadFromFile(path("enemies/m3_atk.png"));

    for (auto* t : {&a.bg, &a.cursor,
                    &a.player[0], &a.player[1], &a.player[2], &a.player[3],
                    &a.player_atk[0], &a.player_atk[1], &a.player_atk[2], &a.player_atk[3],
                    &a.enemy[0], &a.enemy[1], &a.enemy[2],
                    &a.enemy_atk[0], &a.enemy_atk[1], &a.enemy_atk[2]}) {
        t->setSmooth(false);
    }
    return a.bg_ok || a.player_ok || a.enemy_ok;
}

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

    // Slice 6/7 additions for UI:
    int           art_holder[cr::config::kArtifactCount];   // -1 = free / -2 = absent
    int           art_waiters[cr::config::kArtifactCount];  // queue length
    bool          ultimate_active;
    std::int64_t  ultimate_resume_ns;
    int           eclipse_spawn_turn;

    // Drops shelf:
    cr::PendingDrop pending_drops[cr::config::kMaxPendingDrops];
    int             pending_drops_count;
};

inline std::int64_t now_monotonic_ns_ui() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (std::int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// File-scope animation state. Only the render thread touches these,
// so no sync is needed. We seed them from log entries each frame.
struct EntityAnim {
    std::int64_t   act_started_ns = 0;
    std::int64_t   hit_started_ns = 0;
    cr::ActionType last_action    = cr::ActionType::None;
    int            target_id      = -1;
};

EntityAnim g_anim_p[cr::config::kMaxPlayers];
EntityAnim g_anim_e[cr::config::kMaxEnemies];
std::uint32_t g_last_seen_log_turn = 0;
std::int64_t  g_drop_anim_started_ns = 0;
int           g_last_drop_count = 0;

inline EntityAnim* anim_for(int entity_id) {
    if (entity_id < 0) return nullptr;
    if (entity_id < cr::config::kMaxPlayers) return &g_anim_p[entity_id];
    int ei = entity_id - cr::config::kMaxPlayers;
    if (ei < cr::config::kMaxEnemies) return &g_anim_e[ei];
    return nullptr;
}

void update_anim_from_snapshot(const Snapshot& s) {
    int total = (s.log_tail - s.log_head + cr::config::kLogRingCap)
                % cr::config::kLogRingCap;
    std::int64_t now = now_monotonic_ns_ui();
    std::uint32_t newest_turn_seen = g_last_seen_log_turn;
    for (int k = 0; k < total; ++k) {
        int idx = (s.log_head + k) % cr::config::kLogRingCap;
        const auto& le = s.log[idx];
        if (le.turn <= g_last_seen_log_turn) continue;
        if (le.turn > newest_turn_seen) newest_turn_seen = le.turn;

        if (auto* a = anim_for(le.actor_id)) {
            a->act_started_ns = now;
            a->last_action    = le.type;
            a->target_id      = le.target_id;
        }
        // Damage events also flash the target.
        if ((le.type == cr::ActionType::Strike
          || le.type == cr::ActionType::UseWeapon)
            && le.value > 0) {
            if (auto* t = anim_for(le.target_id)) {
                t->hit_started_ns = now;
            }
        }
    }
    g_last_seen_log_turn = newest_turn_seen;

    if (s.pending_drops_count > g_last_drop_count) {
        g_drop_anim_started_ns = now;
    }
    g_last_drop_count = s.pending_drops_count;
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

void draw_text(sf::RenderTarget& w, sf::Font& f, const std::string& s,
               float x, float y, unsigned size = 14,
               sf::Color color = sf::Color::White) {
    sf::Text t;
    t.setFont(f);
    t.setCharacterSize(size);
    t.setString(s);
    // 1-pixel drop shadow for readability over busy backgrounds.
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

// Screen-space center of an entity's sprite box, by entity id. Mirrors
// the draw_arena() layout. Used by the lunge code to aim at the actual
// target instead of "the opposite row, generically."
sf::Vector2f screen_center_for_id(int entity_id) {
    if (entity_id < 0) return { -1.f, -1.f };
    if (entity_id < cr::config::kMaxPlayers) {
        return { 60.f + entity_id * 120.f + 30.f, 200.f + 30.f };
    }
    int ei = entity_id - cr::config::kMaxPlayers;
    if (ei < cr::config::kMaxEnemies) {
        return { 60.f + ei * 90.f + 30.f, 320.f + 30.f };
    }
    return { -1.f, -1.f };
}

void draw_entity_box(sf::RenderTarget& w, sf::Font& f, bool has_font,
                     const Assets& assets,
                     const cr::Entity& e, float x, float y, bool is_player,
                     int idx_in_faction) {
    // ---- Animation offsets ----
    std::int64_t now = now_monotonic_ns_ui();
    EntityAnim* anim = is_player
        ? (idx_in_faction >= 0 && idx_in_faction < cr::config::kMaxPlayers
              ? &g_anim_p[idx_in_faction] : nullptr)
        : (idx_in_faction >= 0 && idx_in_faction < cr::config::kMaxEnemies
              ? &g_anim_e[idx_in_faction] : nullptr);

    float bob_y = 0.f, lunge_x = 0.f, lunge_y = 0.f;
    float hit_tint = 0.f;
    sf::Color tint = sf::Color::White;

    // Idle bob — gentle 1.5px sin sway, phase-offset by entity id for variety.
    if (e.state != cr::EntityState::Dead) {
        bob_y = std::sin((float)now * 1.0e-9f * 2.5f + (float)e.id * 0.7f) * 1.5f;
    }

    // Attack lunge — 600ms total, walks toward target then snaps back.
    // Real-target version: sprite moves a percentage of the way toward
    // the target's screen position, peaks at the apex of a half-sin
    // curve, then returns. Damage-dealing actions reach further than
    // utility actions.
    bool in_attack_window = false;
    float atk_phase = 0.f;  // 0..1 across the lunge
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
                    if (reach > 90.f) reach = 90.f;  // don't overshoot
                    lunge_x = curve * d.x * reach;
                    lunge_y = curve * d.y * reach;
                } else {
                    // No specific target — fall back to direction-based lunge.
                    float dir = is_player ? +1.f : -1.f;
                    lunge_y = curve * 22.f * dir;
                }
            }
        }
    }

    // Hit flash — red tint for 250ms after damage taken.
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

    // Pick the right texture: idle by default, swap to atk during the
    // middle 40% of the attack window (t = 0.3..0.7) so the slash hits
    // at the apex.
    auto is_swing_action = [](cr::ActionType t) {
        return t == cr::ActionType::Strike
            || t == cr::ActionType::UseWeapon
            || t == cr::ActionType::Exhaust;
    };
    bool use_atk_tex = false;
    if (in_attack_window && anim && is_swing_action(anim->last_action)
        && atk_phase >= 0.30f && atk_phase <= 0.70f) {
        use_atk_tex = true;
    }

    bool drew_sprite = false;
    if (is_player && assets.player_ok && idx_in_faction >= 0
        && idx_in_faction < cr::config::kMaxPlayers) {
        const sf::Texture& tex = (use_atk_tex && assets.player_atk_ok[idx_in_faction])
            ? assets.player_atk[idx_in_faction]
            : assets.player[idx_in_faction];
        sf::Sprite spr(tex);
        sf::FloatRect b = spr.getLocalBounds();
        if (b.width > 0 && b.height > 0) {
            spr.setScale(60.f / b.width, 60.f / b.height);
        }
        spr.setPosition(dx, dy);
        if (e.state == cr::EntityState::Dead) {
            spr.setColor(sf::Color(120, 120, 120));  // desaturate
        } else {
            spr.setColor(tint);
        }
        w.draw(spr);
        drew_sprite = true;
    } else if (!is_player && assets.enemy_ok && idx_in_faction >= 0) {
        int ei = idx_in_faction % 3;
        const sf::Texture& tex = (use_atk_tex && assets.enemy_atk_ok[ei])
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

    // For the rest of the box (border, name tag, bars), use the animated
    // position too so the border tracks the sprite.
    x = dx;
    y = dy;

    if (!drew_sprite) {
        sf::Color fill = e.state == cr::EntityState::Dead
            ? sf::Color(80, 80, 80)
            : (is_player ? sf::Color(60, 100, 220) : sf::Color(200, 60, 60));
        draw_rect(w, x, y, 60, 60, fill);
    }

    // Stunned: a soft purple aura ring under the sprite + countdown.
    // No more box outline around healthy entities — the sprite alone.
    if (e.state == cr::EntityState::Stunned) {
        sf::CircleShape ring(34.f);
        ring.setOrigin(34.f, 34.f);
        ring.setPosition(x + 30.f, y + 50.f);
        ring.setFillColor(sf::Color::Transparent);
        ring.setOutlineColor(sf::Color(180, 60, 220, 200));
        ring.setOutlineThickness(2.f);
        w.draw(ring);
        if (has_font) {
            std::int64_t now = now_monotonic_ns_ui();
            std::int64_t rem_ns = e.stun_unlock_ns - now;
            if (rem_ns < 0) rem_ns = 0;
            int rem_sec = (int)((rem_ns + 999999999LL) / 1000000000LL);
            char sbuf[16];
            std::snprintf(sbuf, sizeof(sbuf), "stun %ds", rem_sec);
            draw_text(w, f, sbuf, x + 4, y + 64, 12, sf::Color(220, 160, 240));
        }
    }

    // Faction-tinted name tag above the sprite head. No yellow-on-magenta
    // anymore — players blue, enemies red, deads gray.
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
        // Big red X over the dead sprite — clearer than an invisible 60x60 box.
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

void draw_header(sf::RenderTarget& w, sf::Font& f, const Snapshot& s,
                 float fps) {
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

// Per-weapon-id 1-letter abbreviation for the inventory grid.
const char* weapon_abbrev(int wid) {
    switch (wid) {
        case 0: return "S";  // Solar Core
        case 1: return "L";  // Lunar Blade
        case 2: return "I";  // Iron Halberd
        case 3: return "V";  // Venom Dagger
        case 4: return "T";  // Thunderstaff
        case 5: return "O";  // Obsidian Axe
        case 6: return "F";  // Frostbow
        case 7: return "p";  // Splinter Stick (small piece)
        default: return ".";
    }
}

sf::Color weapon_color(int wid) {
    switch (wid) {
        case 0: return sf::Color(255, 200,  60);  // Solar Core
        case 1: return sf::Color( 80, 120, 220);  // Lunar Blade
        case 2: return sf::Color(180, 180, 180);  // Iron Halberd
        case 3: return sf::Color( 60, 200,  80);  // Venom Dagger
        case 4: return sf::Color(220, 220,  60);  // Thunderstaff
        case 5: return sf::Color( 60,  60,  80);  // Obsidian Axe
        case 6: return sf::Color(120, 200, 240);  // Frostbow
        case 7: return sf::Color(180, 140,  80);  // Splinter Stick
        default: return sf::Color(40, 40, 50);
    }
}

void draw_inventory_strip(sf::RenderTarget& w, sf::Font& f, bool has_font,
                          const Snapshot& s) {
    const int x0 = 12, y0 = 384, sw = 18, sh = 22;
    if (has_font) draw_text(w, f, "P0 INV", x0, y0 - 16, 12,
                            sf::Color(180, 180, 200));
    if (s.num_players <= 0) return;
    const cr::Entity& p = s.players[0];
    for (int i = 0; i < cr::config::kInventorySlots; ++i) {
        int wid = p.inventory.slots[i];
        sf::Color fill = (wid >= 0) ? weapon_color(wid) : sf::Color(28, 28, 38);
        draw_rect(w, x0 + i * sw, y0, sw - 1, sh, fill,
                  sf::Color(80, 80, 100), 1.f);
        if (wid >= 0 && has_font) {
            draw_text(w, f, weapon_abbrev(wid),
                      x0 + i * sw + 5, y0 + 2, 12,
                      sf::Color(20, 20, 30));
        }
    }
}

void draw_pending_drops_shelf(sf::RenderTarget& w, sf::Font& f, bool has_font,
                              const Snapshot& s) {
    if (s.pending_drops_count <= 0) return;
    const int x0 = 12, y0 = 60, sw = 28, sh = 28;
    if (has_font) draw_text(w, f, "DROPS:", x0, y0 + 6, 13,
                            sf::Color(255, 230, 100));

    std::int64_t now = now_monotonic_ns_ui();
    float pop_t = -1.f;
    if (g_drop_anim_started_ns > 0) {
        float elapsed_ms = (float)(now - g_drop_anim_started_ns) / 1.0e6f;
        if (elapsed_ms < 600.f) pop_t = elapsed_ms / 600.f;
    }

    for (int i = 0; i < s.pending_drops_count
                  && i < cr::config::kMaxPendingDrops; ++i) {
        int wid = s.pending_drops[i].weapon_id;
        sf::Color fill = weapon_color(wid);
        // The newest drop is at index pending_drops_count-1; pop it.
        bool is_newest = (i == s.pending_drops_count - 1);
        float scale = 1.f;
        if (is_newest && pop_t >= 0.f) {
            scale = 1.f + 0.4f * std::sin(pop_t * 3.14159265f);
        }
        float w2 = (sw - 2) * scale;
        float h2 = sh * scale;
        float cx = x0 + 60 + i * sw + (sw - 2) * 0.5f;
        float cy = y0 + 4 + sh * 0.5f;
        draw_rect(w, cx - w2 * 0.5f, cy - h2 * 0.5f, w2, h2, fill,
                  sf::Color(255, 230, 100), 2.f);
        if (has_font) {
            draw_text(w, f, weapon_abbrev(wid),
                      cx - 4, cy - 8, 14,
                      sf::Color(20, 20, 30));
        }
    }
}

void draw_arena(sf::RenderTarget& w, sf::Font& f, bool has_font,
                const Assets& assets, const Snapshot& s) {
    // Background: stretched forest map fills the arena panel.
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

    for (int i = 0; i < s.num_players; ++i) {
        float x = 60 + i * 120;
        float y = 200;
        draw_entity_box(w, f, has_font, assets, s.players[i], x, y, true, i);
    }
    for (int i = 0; i < s.num_enemies; ++i) {
        float x = 60 + i * 90;
        float y = 320;
        draw_entity_box(w, f, has_font, assets, s.enemies[i], x, y, false, i);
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

    char relbuf[64];
    if (s.art_holder[cr::config::kArtEclipseRelic] == -2) {
        std::snprintf(relbuf, sizeof(relbuf),
                      "Eclipse Relic spawns @ turn %d", s.eclipse_spawn_turn);
        draw_text(w, f, relbuf, 900, 268 + 3 * 22, 13, sf::Color(180, 120, 200));
    }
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
        std::snprintf(sub, sizeof(sub), "Players defeated %d enemies. (Roll 23i-0850)",
                      s.enemies_killed_total);
    } else {
        std::snprintf(sub, sizeof(sub), "All players have fallen. Kills: %d / %d",
                      s.enemies_killed_total, cr::config::kKillsToWin);
    }
    draw_text(w, f, sub, 380, 400, 18, sf::Color(220, 220, 220));
    draw_text(w, f, "Close window to exit.", 510, 440, 14,
              sf::Color(180, 180, 180));
}

void draw_ultimate_banner(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
    if (!s.ultimate_active) return;
    std::int64_t now = now_monotonic_ns_ui();
    std::int64_t rem_ns = s.ultimate_resume_ns - now;
    if (rem_ns < 0) rem_ns = 0;
    int rem_sec = (int)((rem_ns + 999999999LL) / 1000000000LL);

    // Pulsing translucent overlay across header strip
    float pulse = 0.5f + 0.5f * std::sin((float)now * 1e-9f * 4.f);
    sf::Uint8 alpha = (sf::Uint8)(80 + 80 * pulse);
    draw_rect(w, 0, 56, 1280, 60, sf::Color(150, 60, 220, alpha));
    char buf[96];
    std::snprintf(buf, sizeof(buf), "ULTIMATE ABILITY ACTIVE  —  ASP suspended  —  resume in %d s",
                  rem_sec);
    draw_text(w, f, buf, 16, 70, 26, sf::Color(255, 240, 200));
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

}  // namespace

void* render_thread(void* arg) {
    auto* gs = static_cast<cr::GameState*>(arg);

    sf::ContextSettings ctx;
    ctx.antialiasingLevel = 0;  // pixel art — keep crisp
    sf::RenderWindow window(sf::VideoMode(1280, 720), "Chrono Rift",
                            sf::Style::Default, ctx);
    window.setVerticalSyncEnabled(true);
    window.setFramerateLimit(60);

    Assets assets;
    bool any_assets = load_assets(assets);
    std::fprintf(stderr,
                 "render: assets bg=%d players=%d enemies=%d cursor=%d\n",
                 assets.bg_ok, assets.player_ok, assets.enemy_ok, assets.cursor_ok);
    (void)any_assets;

    sf::Font font;
    bool has_font = load_font(font, assets.prefix);
    if (!has_font) {
        std::fprintf(stderr, "render: warning — no font found, text disabled\n");
    }

    Snapshot snap;
    std::memset(&snap, 0, sizeof(snap));

    // FPS smoothing — exponentially-weighted moving average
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
