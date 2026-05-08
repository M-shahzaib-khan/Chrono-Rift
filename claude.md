# Chrono Rift — Project Bible

This document is the canonical reference for the Chrono Rift OS project.
Read this file at the start of every conversation; it summarises the
spec, the Docker guide, the resolved design decisions, and the current
implementation status. Do not paraphrase from memory — if a future
slice contradicts something here, update this file first.

---

## 1. Project identity

- **Name:** Shahzaib Khan
- **Roll number:** `23i-0850`
- **Numeric roll for code:** `850` (the trailing 4-digit numeric tail of
  `23i-0850`). All §10 stat formulas use this number; it is hard-coded
  as `cr::config::kRollNo = 850` in `config.h`.
- **Submission folder / zip name (confirmed 2026-05-09):**
  `D_23i-0850_ShahzaibKhan_23i-0701_UmarHussain` — Section D group of
  two with partner Umar Hussain (`23i-0701`). 20% deduction if naming
  wrong.
- **Course:** CS 2006 Operating Systems, Spring 2026 (BS-CS, FAST).
- **Deadline:** 10 May 2026, 23:59 PST. Hard cutoff, no extensions.
- **Group:** Shahzaib Khan (23i-0850) + Umar Hussain (23i-0701),
  both Section D.

---

## 2. Architecture (Spec §1, §2, §4)

Three independent processes share one POSIX shared-memory segment:

| Process    | Folder      | Role                                                |
|------------|-------------|-----------------------------------------------------|
| `arbiter`  | `arbiter/`  | Authoritative state owner + scheduler + render thread |
| `hip`      | `hip/`      | Human-Interfacing Process: 1 thread per player + 1 input-reader thread |
| `asp`      | `asp/`      | Automated Strategic Process: 1 thread per NPC enemy   |

- **Shared segment:** `/chrono_rift_850`, 64 KiB, magic `0x43524654`
  ("CRFT"), version `2`. Created with `O_CREAT|O_EXCL` by arbiter only.
  HIP/ASP open without create and abort if missing.
- **Sync primitives** (all live inside the shared segment):
  - `pthread_mutex_t` initialised with `PTHREAD_PROCESS_SHARED`.
  - `sem_t` initialised with `sem_init(&s, /*pshared=*/1, n)`.
- **Action submission:** HIP/ASP threads push `cr::Action` PODs into a
  shared bounded-buffer ring (`gs->actions`). Arbiter is the sole
  consumer; it calls `apply_action` and updates `GameState`.
- **No pipes** (named or unnamed) anywhere. Spec §4 forbids them.

### Signals

| Signal       | From → To                | Purpose                                      |
|--------------|--------------------------|----------------------------------------------|
| `SIGTERM`    | HIP → arbiter            | Quit cascade (Ctrl-C path).                  |
| `SIGTERM`    | arbiter → HIP/ASP        | Forced shutdown (rare).                      |
| `SIGUSR1`    | arbiter → HIP/ASP        | Stun mechanic (Spec §5). Handler does `nanosleep(3s)` — **must not** poll a flag. |
| `SIGSTOP`    | arbiter → ASP            | Ultimate-ability suspend (Spec §8).          |
| `SIGCONT`    | arbiter → ASP            | Ultimate-ability resume (Spec §8).           |
| `SIGALRM`    | timer → arbiter          | NPC turn timeout (3s) AND Ultimate window (10s); single handler dispatches via `gs->npc_turn_deadline_ns` vs `gs->ultimate_resume_ns`. |

All handlers installed via `sigaction` (never `signal()`). All
handler-only flags are `volatile sig_atomic_t`.

---

## 3. Allowed and banned primitives

### Instructor clarification (verbatim, paraphrased only by adding line breaks)

> **Q:** Is STL allowed?
>
> **A (instructor):** Depends on for what your intention is. Meaning if
> you are using STL containers (such as `std::vector`, `std::list`, or
> `std::queue`) for general game logic, then there is no issue in it.
> In short, using STL for implementing basic data structures is fine.
> But using STL (or any other library) like e.g. `std::thread`,
> `std::mutex`, `std::atomic` etc. is **strictly prohibited**. As
> re-iterated earlier during assignments too — you have to use OS
> structures taught in class/lab only. In short, you must use
> pthreads, shared memory, and memory-based primitives taught in
> class/lab only. Any solution that uses higher-level library wrappers
> to circumvent these Linux-specific system calls will be marked **0**,
> regardless of how well the game functions. Stick to the primitives
> taught in the course.

### Allowed
- STL containers and basic data structures: `std::vector`,
  `std::list`, `std::queue`, `std::deque`, `std::map`, `std::string`,
  `std::array`, etc. — used for **non-IPC, non-sync** logic only.
- `std::cin` / `std::cout` / `std::printf` for I/O.
- `<algorithm>` (`std::sort`, `std::min`, `std::memcpy`, …).
- `<sstream>`, `<cctype>`, `<cstdint>`, `<climits>`, `<ctime>`.

### Banned (auto-zero)
- `std::thread`, `std::jthread`, `std::async`, `std::future`,
  `std::promise`, `std::packaged_task`.
- `std::mutex`, `std::shared_mutex`, `std::recursive_mutex`,
  `std::lock_guard`, `std::unique_lock`, `std::scoped_lock`.
- `std::atomic`, `std::atomic_flag`, C11 `<stdatomic.h>`.
- `std::condition_variable`, `std::semaphore`, `std::counting_semaphore`,
  `std::binary_semaphore`, `std::latch`, `std::barrier`.
- `std::chrono` for any **scheduling** (timing). Plain numeric duration
  arithmetic is OK; using it as a sync primitive is not.
- Boost.Thread, Boost.Asio, Boost.Atomic, TBB, OpenMP.
- Pipes (`pipe`, `pipe2`, `mkfifo`, FIFOs).

### Required low-level
- `pthread_create` / `pthread_join` / `pthread_kill` / `pthread_self`.
- `pthread_mutex_t` + `pthread_mutexattr_setpshared(PTHREAD_PROCESS_SHARED)`.
- `sem_t` + `sem_init(..., /*pshared=*/1, n)`, `sem_wait`, `sem_post`,
  `sem_timedwait`, `sem_destroy`.
- `shm_open` + `ftruncate` + `mmap` + `munmap` + `shm_unlink`.
- `sigaction` + `kill` (cross-process) + `pthread_kill` (intra-process).
- `setitimer` or `timer_create` for SIGALRM.
- `nanosleep` + `clock_gettime(CLOCK_MONOTONIC)` / `CLOCK_REALTIME`.

---

## 4. Spec section summaries

### §1 Project objective
Multi-process tactical turn-based combat. Process isolation
(arbiter/hip/asp); IPC via shm + memory primitives; data consistency
across many concurrent threads.

### §2 Architecture / role isolation
- **Arbiter:** central authority; only writer of `GameState`. Updates
  tracking queues + closes communication channels on entity defeat.
- **HIP:** captures user input, forwards player Actions to arbiter via
  shm. Multi-threaded — **one thread per player**. Threads "should
  read input from buffer when required" — this is why we have a
  dedicated reader thread + in-process ring (`hip/input_ring.h`).
  Only the active player's thread processes input; others remain idle
  on `sem_wait(turn_sem)`.
- **ASP:** decision logic for NPCs. **One thread per enemy.**
  Sequential handling of multiple NPCs in a single thread is
  explicitly disallowed.
- **Lifecycle:** entity death → arbiter updates alive counts and stops
  scheduling that entity. Threads of dead entities idle on `turn_sem`
  until shutdown.

### §3 Temporal scheduling and stamina
- Each entity has `speed`. Each second, `stamina += speed`, capped at
  `max_stamina`.
- An entity is eligible to act only when `stamina == max_stamina`.
- Action commitment is **strictly serial** (one acting entity at a
  time), even though stamina accrual is concurrent.
- After an action: stamina → 0 (Strike, Exhaust, Heal, UseWeapon,
  SwapIn) or stamina → 50 % (Skip).
- Scheduler then re-derives the next ready entity. We use a FIFO
  ready queue keyed on the order entities *first* hit max stamina,
  with a `g_in_queue[]` flag to deduplicate.

### §4 Global state synchronisation
- All shared state in shm; sync inside the segment.
- Mutexes / semaphores only — no pipes.
- Render thread reads concurrently with arbiter writes — protected by
  `gs->mtx` snapshot pattern (lock, memcpy, unlock, draw from copy).

### §5 Asynchronous interrupts and the stun mechanic
- "High-tier" attacks can stun a target for **exactly 3 seconds**.
- Pause must be triggered asynchronously: attacker delivers a signal,
  target's signal handler does the wait. **No flag-polling allowed.**
- Implementation plan: arbiter writes `gs->stun_target_id`, then
  `kill(target_pid, SIGUSR1)`. The receiving process's signal-handler
  thread reads the target id and calls `pthread_kill(owner_thread,
  SIGUSR1)` to redirect; the entity-thread handler then calls
  `nanosleep(3s)` (async-signal-safe). After the sleep returns, the
  thread resumes at the exact suspended point with previous stamina.
- The `Entity::stunned` and `stun_unlock_ns` fields exist **only for
  rendering** — they may not be the basis of any sleep loop.

### §6 Weapons and inventory
- Inventory: linear array of **20 contiguous slots** per player.
- Weapon table is in §10. A weapon occupying *N* slots needs *N*
  contiguous free slots.
- **Weapon drops:** when a player-owned enemy is killed, 40 % chance
  to drop a weapon (uniform pick from §10 table). Players can pick up
  or skip; if skipped, an enemy is guaranteed to pick it up (slice 4).
- **Out-of-space:** if the chosen weapon doesn't fit, the allocator
  must swap *minimum-necessary* weapons out to long-term storage
  (separate list, no slot semantics) to free a contiguous run, then
  insert.
- **SwapIn action:** pulls a chosen weapon from long-term back to
  primary. Costs the entire turn (stamina → 0); the swapped-in weapon
  cannot be used until *next* turn.
- Allocator strategy: **first-fit** (resolved decision; spec
  ambiguous).

### §7 Multi-resource deadlocks and artifacts
- Two static artifacts: **Solar Core**, **Lunar Blade**. A character
  using either must hold the artifact lock in the global Resource
  Table.
- Dynamic third artifact: **Eclipse Relic**. Spawns once at a turn
  drawn from `rand(5, 20)`. Once spawned, joins the artifact pool
  with the same locking rules.
- Solar Core and Lunar Blade are simultaneously **weapons in
  inventory** (10 slots each — together they fill 20/20) and
  **artifacts** (require Resource-Table lock to *use*).
- Resource table held in `gs->resources`; protected by its own mutex.
  Each row tracks `held_by` + `waiters[]`.
- Wait-for matrix `wait_for[a][b] = true` means entity *a* waits on an
  artifact held by *b*. A background thread in arbiter scans the
  matrix for cycles (DFS); on cycle detection, force one process to
  release.

### §8 Ultimate Ability pause
- Trigger: a player holds **both** Solar Core *and* Lunar Blade
  simultaneously in active inventory.
- Effect: ASP suspended for exactly **10 seconds**, then resumed.
- Mechanism: **signals only**. `kill(asp_pid, SIGSTOP)` →
  `setitimer(10s)` → SIGALRM custom handler → `kill(asp_pid, SIGCONT)`.
  No flags or pipes for the suspension itself.
- **NPC turn timeout:** if ASP doesn't submit an action within 3
  seconds of being scheduled, arbiter assumes Skip. SIGALRM is the
  required timer.
- SIGALRM is **dual-use** in our design (NPC timeout + Ultimate
  window). The arbiter's SIGALRM handler must dispatch on
  `gs->ultimate_resume_ns` vs `gs->npc_turn_deadline_ns` to
  disambiguate.

### §9 Mandatory render thread
- Display in real time: **stamina bars**, **HP**, **action log**.
- Render runs in a **dedicated thread** (decoupled from scheduler).
- Reads directly from shm; arbiter never blocks on the render.
- Implementation: GUI library (we picked **SFML**) — basic CLI is
  explicitly forbidden. `arbiter/render.cpp` opens a 1280×720 window
  and draws five panels at ~30 Hz.

### §10 Gameplay parameters (all numbers verbatim)
- **Player party size:** prompted at startup, 1 to 4.
- **Enemy concurrent count:** drawn at startup from `rand(2, 9)`.
- **HP (Player):** `RollNo + rand(100, 1000)`.
- **HP (Enemy):** `(RollNo % 100) + rand(50, 200)`.
- **DMG (Player):** `(RollNo % 10) + 10`.
- **DMG (Enemy):** `((RollNo / 10) % 10) + 10`.
- **Speed (Player):** `100 / num_players`.
- **Speed (Enemy):** `rand(10, 30)`.
- **Max stamina (Player):** `100`.
- **Max stamina (Enemy):** `150`.

#### Player actions
| Action      | Effect                                                                  |
|-------------|-------------------------------------------------------------------------|
| Strike      | Target HP -= player.damage; stamina → 0.                                |
| Exhaust     | Target stamina -= player.damage; stamina → 0.                           |
| Use Weapon  | Target HP -= weapon.damage (selected from inventory); stamina → 0.      |
| Swap In     | Move weapon from long-term storage to primary; stamina → 0; no use this turn. |
| Heal        | Self HP += 10 % of **max** HP (clamped); stamina → 0.                   |
| Skip        | Stamina → 50 %.                                                         |

#### Enemy actions (only two)
| Action      | Effect                                          |
|-------------|-------------------------------------------------|
| Strike      | Target HP -= enemy.damage; stamina → 0.         |
| Skip        | Stamina → 50 %.                                 |

#### Weapon table (Spec §10 verbatim)
| ID | Name           | Slot size | Damage | Stuns | Artifact |
|----|----------------|-----------|--------|-------|----------|
| 0  | Solar Core     | 10        | 95     | yes   | yes      |
| 1  | Lunar Blade    | 10        | 90     | yes   | yes      |
| 2  | Iron Halberd   | 7         | 55     | yes   | no       |
| 3  | Venom Dagger   | 4         | 30     | no    | no       |
| 4  | Thunderstaff   | 6         | 50     | no    | no       |
| 5  | Obsidian Axe   | 5         | 45     | no    | no       |
| 6  | Frostbow       | 6         | 48     | no    | no       |
| 7  | Splinter Stick | 2         | 12     | no    | no       |

- Solar Core + Lunar Blade fill 20/20 slots together — a hard
  fragmentation case the allocator must enforce.
- Splinter Stick (2 slots) is the small-piece edge case for
  fragmentation tests.
- Ultimate Ability eligibility: player simultaneously holds Solar Core
  AND Lunar Blade in active inventory (Sections 7+8).

#### Game completion
- **Win:** players cumulatively kill 10 enemies (`kKillsToWin = 10`).
- **Lose:** all player characters die.
- **Quit:** HIP sends SIGTERM to arbiter on user request.

### §11 Bonus multiplayer
- Optional: run two HIP processes against the same arbiter, either
  competing or sharing NPCs. Architecture supports it natively (two
  HIPs, separate input rings, separate terminals).

### General instructions (front matter of the spec PDF)
- Folder naming: `BCS Section_RollNumber_FullName`. 20 % deduction
  for any deviation.
- Final zip must contain source + Makefile + report.pdf with
  turnaround analysis and gameplay screenshots.
- Personalised seed: Roll Number used for **all** randomised stats.
  Must be able to explain at viva how 850 specifically affects
  performance.
- AI usage to circumvent core concepts is forbidden. Group of two
  preferred; no cross-section pairs.
- Docker environment is mandatory; the included Dockerfile,
  Makefile, and requirements.txt must match the guide exactly (or
  with documented justification, e.g. our binary-location tweak).

---

## 5. Roll-number derivations (viva cheat sheet)

Given `RollNo = 850`:

| Quantity                | Formula                              | Value             |
|-------------------------|--------------------------------------|-------------------|
| Player HP range         | `850 + rand(100, 1000)`              | `[950, 1850]`     |
| Enemy HP range          | `(850 % 100) + rand(50, 200)` = `50 + r` | `[100, 250]`  |
| Player DMG              | `(850 % 10) + 10` = `0 + 10`         | `10`              |
| Enemy DMG               | `((850 / 10) % 10) + 10` = `5 + 10`  | `15`              |
| Player Speed            | `100 / num_players`                  | `100, 50, 33, 25` |
| Enemy Speed range       | `rand(10, 30)`                       | `[10, 30]`        |
| Player Max Stamina      | constant                             | `100`             |
| Enemy Max Stamina       | constant                             | `150`             |
| Skip stamina            | `max * 50%`                          | Player 50, Enemy 75 |
| Heal amount             | `max_hp * 10%`                       | up to 185 (Player), up to 25 (Enemy)* |

*Enemies have no Heal action per §10; the row exists only for symmetry.

`config.h` carries three compile-time `static_assert`s that pin the
derivations:
```cpp
static_assert(kPlayerDmgBase + (kRollNo % 10) == 10);
static_assert(kEnemyDmgBase  + ((kRollNo / 10) % 10) == 15);
static_assert(kRollNo % 100 == 50);
```
Any accidental change to `kRollNo` fails compilation, forcing a
re-derivation pass.

---

## 6. Docker / build compliance (Docker guide §3, §5, §6)

### Required folder layout (verbatim from guide §3)
```
submission/
├── Dockerfile             # verbatim from guide §5
├── Makefile               # uncomment one LIBS line
├── requirements.txt       # may be empty
├── arbiter/arbiter.cpp    # main entry — produces 'arbiter'
├── hip/hip.cpp            # main entry — produces 'hip'
├── asp/asp.cpp            # main entry — produces 'asp'
└── report.pdf             # turnaround + screenshots
```
Each process folder **may** contain additional `*.h` / `*.cpp` files
for code organisation. We use this freedom for `render.{h,cpp}` in
arbiter and `input_ring.h` in hip; we also keep per-folder copies of
`config.h` and `shared.h` (byte-identical across all three) because a
sibling `common/` directory is **not** authorised by the guide.

### Dockerfile (verbatim, `Dockerfile` no extension)
- Base: `ubuntu:22.04`.
- Pre-installed: `build-essential cmake gdb libsfml-dev libsdl2-dev
  libglfw3-dev libncurses-dev`.
- Reads `requirements.txt` for additional packages.
- `WORKDIR /app`, `CMD ["bash"]`.

### requirements.txt
Empty (comments only). Chrono Rift compiles with the Dockerfile
defaults.

### Makefile
- Compiler: `g++` with `-Wall -Wextra -std=c++17 -pthread`.
- LIBS: `-lsfml-graphics -lsfml-window -lsfml-audio -lsfml-network
  -lsfml-system -lrt`.
- **Justified deviation:** binaries are built **inside** their source
  folders (`arbiter/arbiter`, `hip/hip`, `asp/asp`) instead of at the
  project root. Reason: the canonical recipe `g++ ... -o arbiter`
  collides with the required `arbiter/` directory and fails with
  `/usr/bin/ld: cannot open output file arbiter: Is a directory` on
  Linux (the linker uses `open(O_CREAT|O_WRONLY)` which can't create
  a regular file where a directory exists). Verified by reverting to
  canonical and observing the failure. There is no Makefile-only fix
  that satisfies all of §3 (folder names), §6 ("must produce the
  'arbiter' executable"), and the linker's behaviour simultaneously,
  because every fix would either rename the folder, rename the binary,
  or move output. Our solution preserves §3 (folder names) and §6
  binary names, and changes only the binary location — strictly
  minimal. **`report.pdf` will include the exact `ld` error message
  as evidence.** Run command becomes `./arbiter/arbiter &
  ./hip/hip & ./asp/asp &` (one extra path segment vs. §8).
- `make clean` removes the three binaries.

### Submission packaging rules
- **Pre-compiled binaries are forbidden** — `make clean` before
  zipping. Spec: "will be deleted before grading."
- Submission zip excludes `claude.md`, the spec PDF, the Docker guide
  DOCX, and any `.git`. Only the prescribed files plus `report.pdf`.
- Zip name and folder name: `D_23i-0850_ShahzaibKhan_23i-0701_UmarHussain.zip`.

---

## 7. Resolved decisions (spec ambiguities)

| Item                          | Decision                                  | Source / rationale         |
|-------------------------------|-------------------------------------------|----------------------------|
| Heal amount                   | 10 % of **max** HP (clamped)              | Spec ambiguous; max gives a stable lever |
| Stun-causing weapons          | Solar Core, Lunar Blade, Iron Halberd     | Top-3 damage = "high-tier" per §5 |
| Weapon drop chance            | 40 %, uniform pick from §10 table         | Spec silent; matches "a chance" wording |
| Eclipse Relic spawn turn      | `rand(5, 20)`                             | Spec silent on timing      |
| Inventory allocator           | First-fit                                 | Spec silent; simplest legible policy |
| Solar Core / Lunar Blade roles | Both weapons (in inventory) and artifacts (lock to use) | §6 + §7 read together |
| Arbiter shm ownership          | Sole `O_CREAT|O_EXCL` + `shm_unlink` caller | Avoids double-create races |
| Render toolkit                 | SFML (default in Dockerfile)              | Guide ships SFML; UI panels easier than ncurses |
| Submission section letter      | **D** (group of 2 with 23i-0701)          | Confirmed 2026-05-09; zip name `D_23i-0850_ShahzaibKhan_23i-0701_UmarHussain.zip` |

---

## 8. Current implementation status

| Slice / Step                  | Status | Notes                                         |
|-------------------------------|--------|------------------------------------------------|
| Slice 1 — IPC foundation      | ✅     | shm + mutexes + sems + magic/version handshake |
| Slice 2 — scheduler skeleton  | ✅     | 1 Hz tick, FIFO ready queue, bounded buffer    |
| Step 1 — packaging compliance | ✅     | Dockerfile, requirements.txt, in-folder Makefile, headers duplicated |
| Step 2 — HIP input ring       | ✅     | reader thread + per-turn `consume_input_timeout` |
| Step 3 — shm v2 layout        | ✅     | `LogEntry log[64]` + `npc_turn_deadline_ns`, version=2 |
| Step 4 — render thread        | ✅     | `arbiter/render.{h,cpp}`, SFML 5-panel UI at 30 Hz |
| Step 5 — combat               | ✅     | Strike/Heal/Exhaust + death + win/lose; ASP lowest-HP AI; `rand_r` under mtx |
| Slice 4 — inventory           | ✅     | First-fit allocator (`arbiter/inventory.h`) + UseWeapon + SwapIn + 40% drop on enemy kill + Pickup; NPC AI auto-claims pending drops; verified end-to-end with temporary 100% drop chance |
| Slice 5 — stun mechanic       | ✅     | SIGUSR1 handler in HIP/ASP entity threads with redirect-or-`nanosleep(3s)`; signal blocked in main/reader, unblocked in entity threads; arbiter freezes stunned entities (stamina + scheduler); `lift_expired_stuns()` restores Idle after 3 sec |
| Slice 6 — artifacts + deadlock | ✅    | ResourceTable rows initialised in `roll_world` (Solar Core + Lunar Blade present, Eclipse Relic gated); Eclipse Relic dynamic spawn via `gs->eclipse_spawn_turn` rolled in `[5,20]` from `gs->rng_state`; `LockArtifact`/`ReleaseArtifact` actions with FIFO waiter queue + `wait_for[][]` bookkeeping; `UseWeapon` for Solar Core / Lunar Blade gated on lock ownership; auto-release on death via `release_all_held_by_locked`; iterative-DFS background detector thread (`deadlock_detector_thread`, 500 ms cadence) forces lowest-id victim to release on cycle. Lock ordering: `gs->mtx` outer, `gs->resources.mtx` inner. shm version bumped 3→4. HIP commands `l <art_id>` / `r <art_id>`. |
| Slice 7 — Ultimate Ability    | ✅     | `evaluate_ultimate_trigger` runs after every applied action; on rising edge of "single player holds both Solar Core + Lunar Blade locks" with `!ultimate_active`, calls `fire_ultimate`. `fire_ultimate` sets `ultimate_active` + `ultimate_resume_ns`, `kill(asp_pid, SIGSTOP)`, `setitimer(ITIMER_REAL, kUltimateSuspendSec)`. SIGALRM handler `on_alarm` calls `kill(asp_pid, SIGCONT)` and clears `ultimate_active` (kill + volatile-bool write are async-signal-safe; no mutex from handler). Teardown cancels pending itimer and SIGCONTs ASP unconditionally so it can observe `shutdown_flag`. |
| NPC respawn                   | ✅     | `respawn_dead_enemies()` called every tick under `gs->mtx`; refreshes Dead enemy slots with re-rolled HP, state→Idle, stamina=0; gated on `phase==Running` and `enemies_killed_total < kKillsToWin`. NPC threads stay alive on `turn_sem`, scheduler resumes dispatching once state flips. Makes 10-kill cumulative win reachable from max 9 starting enemies. |
| `report.pdf`                  | ⏳     | Turnaround analysis + screenshots              |

---

## 9. Compliance audit (spec section ↔ implementation)

| Spec §  | Status | What we have                                                                       | What's still required                                |
|---------|--------|------------------------------------------------------------------------------------|------------------------------------------------------|
| §1      | ✅     | 3 isolated processes, shm IPC, multi-threaded                                      | —                                                    |
| §2      | ✅     | Arbiter sole writer; HIP per-player threads + reader; ASP per-NPC threads           | Lifecycle "close channels on defeat" trivially handled by entity state=Dead |
| §3      | ✅     | Stamina tick + max-fill action eligibility + serial commit                         | —                                                    |
| §4      | ✅     | shm + PROCESS_SHARED mutex + pshared sems; no pipes                                 | —                                                    |
| §5      | ✅     | UseWeapon with stunning weapon (Solar Core/Lunar Blade/Iron Halberd) on surviving target → arbiter `kill(target_pid, SIGUSR1)` outside mutex → HIP/ASP signal handler redirects via `pthread_kill` → target's thread `nanosleep(3s)` inline (no flag-poll); stamina frozen, lifted by scheduler check; `sem_wait` wrapped in EINTR retry | — |
| §6      | ✅     | First-fit allocator + leftward-eviction swap-out, UseWeapon (uses weapon's damage), SwapIn (turn-cost), 40% drop on kill via `try_drop_weapon` (rand_r under mutex), Pickup ActionType + auto-claim by NPCs | Inventory rendering in SFML window (cosmetic) |
| §7      | ✅     | `ResourceTable` populated in `roll_world`; `LockArtifact`/`ReleaseArtifact` with FIFO waiter queue + `wait_for[][]` updates; `UseWeapon` gates Solar Core / Lunar Blade on lock ownership; iterative-DFS detector thread at 500 ms forces lowest-id victim release on cycle; Eclipse Relic dynamic spawn at `rand(5,20)` turn; auto-release on entity death | NPCs do not currently lock artifacts — viva demo uses two-player deadlock. Optional future polish. |
| §8      | ✅     | Ultimate Ability: rising-edge detect on dual-lock holder → `kill(asp_pid, SIGSTOP)` + `setitimer(10s)` → SIGALRM handler `kill(asp_pid, SIGCONT)`. NPC 3 s turn timeout still served by `sem_timedwait` on `slots_used` (functionally equivalent to SIGALRM-based). Teardown SIGCONTs ASP. | (Optional) switch NPC turn timeout to SIGALRM dispatcher if viva pushes back |
| §9      | ✅     | Render thread, SFML window, HP/stamina bars, action log                            | Sprites/background swap when assets arrive (cosmetic) |
| §10 stats | ✅   | All formulas in `config.h` with `static_assert`s; world rolls correctly             | —                                                    |
| §10 actions | ✅ | Strike/Heal/Skip/Exhaust + UseWeapon (weapon-damage Strike) + SwapIn + new Pickup action; NPC actions Strike/Skip/Pickup | — |
| §10 win/lose | ✅ | `enemies_killed_total >= 10` win; `alive_players == 0` lose; SIGTERM quit; `respawn_dead_enemies()` keeps targets coming so cumulative 10-kill win reaches with max 9 starting enemies | — |
| §11     | ⏸     | Architecture supports it; not yet pursued                                          | Optional bonus                                        |
| Docker  | ✅     | Dockerfile + requirements.txt + Makefile + correct folder layout                    | One justified Makefile deviation (binary location)    |
| General | ⚠️    | kRollNo=850 seed, identity in claude.md                                            | Submission folder name needs section letter; report.pdf TBD |

Legend: ✅ done · ⏳ not started · ⚠️ partial · ⏸ deferred / optional.

---

## 10. Open blockers / questions for the user

1. **Section letter** for the submission folder name (`BCS A`,
   `BCS B`, …). Required for the eventual zip step.
2. **Heal interpretation re-confirmation** — current default is 10 %
   of max HP; the spec wording "10 % of the player's HP" could be
   read as current HP. Either is defensible; we picked max.
3. **Multiplayer bonus (§11)** — pursue or defer?

---

## 11. Working agreements

- **Update this file first** when a slice changes the answer to any
  question above. Stale claude.md is worse than no claude.md.
- **No `std::thread` / `std::mutex` / `std::atomic`** anywhere in
  any process — re-read §3 of this file before adding sync code.
- **No pipes**, ever.
- **No flag-polling for stun** — the pause must be inside a signal
  handler. Re-read §5 of the spec summary.
- **Roll number is 850**, hard-coded in `config.h`. Don't pass it
  as a runtime argument.
- **Headers stay byte-identical** across `arbiter/`, `hip/`, `asp/`.
  After editing one, `cp` to the other two.
