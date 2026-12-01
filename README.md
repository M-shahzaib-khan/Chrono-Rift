# ⚔️ Chrono-Rift

A real-time, turn-based arena battler built in **C++17** as an **Operating Systems** semester project (CS2006, BSCS). The game is split into three cooperating processes that talk through **POSIX shared memory**, with **mutexes, semaphores and signals** handling synchronization and game events.

![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![SFML](https://img.shields.io/badge/GUI-SFML-8CC445)
![Docker](https://img.shields.io/badge/Docker-ready-2496ED?logo=docker&logoColor=white)
![Platform](https://img.shields.io/badge/platform-Linux-FCC624?logo=linux&logoColor=black)

## 🧠 Architecture

| Process | Folder | Role |
|---|---|---|
| **Arbiter** | `arbiter/` | Owns the game state, resolves actions, renders the arena (SFML) and manages the inventory |
| **HIP** | `hip/` | Player process: an input-reader thread feeds a ring buffer, with one thread per player submitting actions to the arbiter |
| **ASP** | `asp/` | Enemy process: drives the enemy side of the battle (frozen with `SIGSTOP` while an Ultimate Ability is active) |

All three share one game-state block (`/dev/shm`) guarded by `pthread` mutexes and POSIX semaphores.

### OS concepts used
- POSIX shared memory (`shm_open`, `mmap`)
- Process synchronization with `pthread_mutex_t` and semaphores
- Signal handling: `SIGUSR1` delivers the stun mechanic to a target thread, `SIGALRM` ends an Ultimate Ability and resumes the enemy process with `SIGCONT`
- Interval timers (`setitimer`) and async-signal-safe handlers
- Producer/consumer input ring buffer

## 🎮 Gameplay
- 1–4 players against 2–9 enemies
- Actions: **Strike, Exhaust, Use Weapon, Swap In, Heal, Skip, Pick up / Lock / Release Artifact**
- Stamina, speed and HP-based combat, a weapon inventory with slot sizes, and stun mechanics
- Win by reaching the kill target

## 🛠️ Build & Run

**Dependencies:** `g++` (C++17), `make`, SFML (`libsfml-dev`), Linux (uses POSIX APIs)

```bash
make            # builds arbiter, hip and asp
```

Then start the three processes (arbiter first) from the project root.

### With Docker
A ready-to-use development image is provided:

```bash
docker build -t chrono-rift .
docker run -it -v "$PWD":/app chrono-rift
# inside the container
make
```

See `Chrono_Rift_Docker_Guide.docx` for the full walkthrough.

## 📁 Project layout
```
arbiter/   game state, rendering, inventory
hip/       player process + input ring buffer
asp/       enemy process
assets/    sprites, backgrounds, UI and font
Makefile   Dockerfile   requirements.txt
```

## 📄 Docs
The assignment spec and final report are included in this repo (`report_updated.pdf`).

## 👤 Author
**Shahzaib Khan** — Computer Science student · [GitHub](https://github.com/M-shahzaib-khan)
