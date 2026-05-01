#include "render.h"
#include "config.h"

#include <SFML/Graphics.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace cr_arb {

namespace {

const char* kFontCandidates[] = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
    "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    nullptr,
};

bool load_font(sf::Font& font) {
    for (const char** p = kFontCandidates; *p; ++p) {
        if (font.loadFromFile(*p)) return true;
    }
    return false;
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
        case cr::ActionType::None:      return "None";
        case cr::ActionType::Strike:    return "Strike";
        case cr::ActionType::Exhaust:   return "Exhaust";
        case cr::ActionType::UseWeapon: return "UseWeapon";
        case cr::ActionType::SwapIn:    return "SwapIn";
        case cr::ActionType::Heal:      return "Heal";
        case cr::ActionType::Skip:      return "Skip";
        case cr::ActionType::Pickup:    return "Pickup";
    }
    return "?";
}

struct Snapshot {
    cr::Phase    phase;
    int          turn;
    int          num_players;
    int          num_enemies;
    int          alive_players;
    int          alive_enemies;
    int          enemies_killed_total;
    cr::Entity   players[cr::config::kMaxPlayers];
    cr::Entity   enemies[cr::config::kMaxEnemies];
    cr::LogEntry log[cr::config::kLogRingCap];
    int          log_head;
    int          log_tail;
};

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
    pthread_mutex_unlock(&gs->mtx);
}

void draw_text(sf::RenderTarget& w, sf::Font& f, const std::string& s,
               float x, float y, unsigned size = 14,
               sf::Color color = sf::Color::White) {
    sf::Text t;
    t.setFont(f);
    t.setCharacterSize(size);
    t.setFillColor(color);
    t.setString(s);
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

void draw_entity_box(sf::RenderTarget& w, sf::Font& f, bool has_font,
                     const cr::Entity& e, float x, float y, bool is_player) {
    sf::Color fill = e.state == cr::EntityState::Dead
        ? sf::Color(80, 80, 80)
        : (is_player ? sf::Color(60, 100, 220) : sf::Color(200, 60, 60));
    sf::Color outline = sf::Color::Black;
    float thick = 1.f;
    if (e.state == cr::EntityState::Stunned) {
        outline = sf::Color(180, 60, 220);
        thick = 3.f;
    }
    draw_rect(w, x, y, 60, 60, fill, outline, thick);

    if (has_font) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%s%d", is_player ? "P" : "E", e.id);
        draw_text(w, f, buf, x + 4, y + 4, 14);
    }

    draw_bar(w, x, y + 64, 60, 5, e.hp,      e.max_hp,      hp_color(e.hp, e.max_hp));
    draw_bar(w, x, y + 70, 60, 3, e.stamina, e.max_stamina, sf::Color(60, 200, 220));

    if (e.state == cr::EntityState::Dead) {
        sf::Vertex line1[] = {
            {{x, y}, sf::Color::Black},
            {{x + 60, y + 60}, sf::Color::Black}
        };
        sf::Vertex line2[] = {
            {{x + 60, y}, sf::Color::Black},
            {{x, y + 60}, sf::Color::Black}
        };
        w.draw(line1, 2, sf::Lines);
        w.draw(line2, 2, sf::Lines);
    }
}

void draw_header(sf::RenderTarget& w, sf::Font& f, const Snapshot& s) {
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
}

void draw_arena(sf::RenderTarget& w, sf::Font& f, bool has_font,
                const Snapshot& s) {
    draw_rect(w, 0, 56, 880, 360, sf::Color(15, 15, 22));
    if (has_font) draw_text(w, f, "ARENA", 8, 60, 14, sf::Color(140, 140, 180));

    for (int i = 0; i < s.num_players; ++i) {
        float x = 60 + i * 120;
        float y = 200;
        draw_entity_box(w, f, has_font, s.players[i], x, y, true);
    }
    for (int i = 0; i < s.num_enemies; ++i) {
        float x = 60 + i * 90;
        float y = 320;
        draw_entity_box(w, f, has_font, s.enemies[i], x, y, false);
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
        std::snprintf(buf, sizeof(buf), "%-13s : (not impl yet)", art_names[i]);
        draw_text(w, f, buf, 900, 268 + i * 22, 14, sf::Color(160, 160, 180));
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

}  // namespace

void* render_thread(void* arg) {
    auto* gs = static_cast<cr::GameState*>(arg);

    sf::RenderWindow window(sf::VideoMode(1280, 720), "Chrono Rift");
    window.setFramerateLimit(30);

    sf::Font font;
    bool has_font = load_font(font);
    if (!has_font) {
        std::fprintf(stderr, "render: warning — no system font found, text disabled\n");
    }

    Snapshot snap;
    std::memset(&snap, 0, sizeof(snap));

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
        window.clear(sf::Color(8, 8, 12));
        if (has_font) {
            draw_header(window, font, snap);
            draw_arena(window, font, has_font, snap);
            draw_side(window, font, snap);
            draw_status_and_log(window, font, snap);
        } else {
            draw_arena(window, font, has_font, snap);
        }
        window.display();
    }
    if (window.isOpen()) window.close();
    return nullptr;
}

}  // namespace cr_arb
