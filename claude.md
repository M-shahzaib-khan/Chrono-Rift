# Chrono Rift — CS 2006 Operating Systems, Spring 2026

## Project at a glance
Multi-process turn-based tactical game on Linux. Three executables share a
POSIX shared memory segment, coordinate through pthreads + signals, and
render a real-time SFML window. Deadline: 10 May 2026.

## Hard rules — violations are auto-zero
The grader will inspect for these. Do not bypass them under any circumstance.

### Banned C++ constructs
- `std::thread`, `std::jthread`
- `std::mutex`, `std::shared_mutex`, `std::recursive_mutex`, `std::timed_mutex`
- `std::lock_guard`, `std::unique_lock`, `std::scoped_lock`, `std::shared_lock`
- `std::atomic`, `std::atomic_flag`
- `std::condition_variable`, `std::condition_variable_any`
- `std::future`, `std::promise`, `std::async`, `std::packaged_task`
- `std::chrono` for scheduler timing (OK for log timestamps only)
- `std::semaphore` (C++20)
- Pipes — both unnamed (`pipe()`) and named (`mkfifo`). Forbidden by spec.

### Required POSIX primitives
- Threads: `pthread_create`, `pthread_join`, `pthread_kill`, `pthread_self`,
  `pthread_sigmask`
- Mutexes: `pthread_mutex_t` with `PTHREAD_PROCESS_SHARED` attribute,
  `pthread_mutex_lock` / `pthread_mutex_unlock`
- Semaphores: `sem_t` with `sem_init(..., pshared=1, ...)`,
  `sem_wait`, `sem_post`, `sem_destroy`
- Condition variables (if needed): `pthread_cond_t` with
  `PTHREAD_PROCESS_SHARED`
- Shared memory: `shm_open`, `ftruncate`, `mmap`, `munmap`, `shm_unlink`
- Processes: `fork` (only if needed for testing — production launches
  arbiter/hip/asp manually), `kill`, `waitpid`
- Signals: `sigaction` (never `signal()`), `sigemptyset`, `sigaddset`, `alarm`
- Timing: `clock_gettime(CLOCK_MONOTONIC, ...)`, `nanosleep`
- Signal-handler flags: `volatile sig_atomic_t` only

### What STL IS allowed for
In-process game logic only. STL containers can NEVER live inside the shared
memory segment — they hold heap pointers that are meaningless across process
boundaries.

Allowed in process-private memory:
- `std::vector`, `std::list`, `std::queue`, `std::deque`, `std::map`,
  `std::unordered_map`, `std::set`, `std::array`
- `std::string`, `std::stringstream`
- `std::sort`, `std::find`, range-for, lambdas
- Custom RAII helpers we write ourselves (e.g., `MutexGuard` wrapping
  `pthread_mutex_t*`) — these are our code on top of POSIX, not library
  replacements for it.

## Roll number — the personalized seed
RollNo = <0850>

Use it as a single `int` constant `kRollNo` defined in `common/config.h`.
Seed exactly once at arbiter startup: `srand(kRollNo);`.
HIP and ASP must NOT call `srand` independently — they get derived randomness
from the arbiter via shared memory, or use `rand_r` with seeds derived from
`kRollNo`.

### Stat formulas (lifted directly from Section 10 of the spec)
- Player HP     = kRollNo + rand_in(100, 1000)
- Enemy HP      = (kRollNo % 100) + rand_in(50, 200)
- Player DMG    = (kRollNo % 10) + 10
- Enemy DMG     = ((kRollNo / 10) % 10) + 10
- Player Speed  = 100 / numPlayers
- Enemy Speed   = rand_in(10, 30)
- Player MaxStamina = 100  (fixed)
- Enemy MaxStamina  = 150  (fixed)

These formulas appear verbatim in the spec; do not "improve" them.

## Architecture — three executables, one shared memory segment
