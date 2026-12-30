# ThreadSafeDeque Synchronization Protocol {#threadsafe_deque_design}

## Overview

`ThreadSafeDeque` implements a producer-consumer queue used by the CSV parser to communicate between the worker thread (producer) and the main thread (consumer). This document explains the synchronization protocol, critical invariants, and the exact sequence of operations required for correct concurrency.

## Signal Semantics (High-Level)

When a demand-driven queue runs dry, `CSVReader::request_rows()` checks
`queue.is_waitable()` directly. A synchronous `ReaderQueue` has no shared
deque and always returns false.

- **True** means a producer can still publish rows for this request.
  The scheduler starts the thread before marking the queue waitable.
  If launch fails, the consumer cannot get stuck waiting for that task.
- **False** is the initial state and the state after `kill_all()` on
  both success and failure. The worker may still be recording an
  exception or releasing task captures. The reader joins the task,
  checks for any last rows, then checks failures and source exhaustion
  before it can schedule another window.

## Architectural Note: Consumer-Driven Pacing

The producer is intentionally not always running.

- The coordinator sleeps between requests and publishes completion after each
  task. The consumer waits for completion before inspecting source state.
- Ordinary and bound reads request another input window when the consumer
  needs more rows. Detaching a batch leaves the source cursor alone.
- The reader holds at most one detached batch alongside the active window's
  output. Pending worker errors surface after earlier queued rows are consumed.

## Batch publication and consumption

`push_back` builds a one-element vector under the lock. `append_rows`
ignores empty vectors. Both paths insert the vector under the mutex,
add its row count to `size_`, clear the empty flag and check the
notification threshold. A failed insert leaves the count unchanged.

`drain_front` and the singleton path of `detach_front_batch` hold the
same mutex while moving contiguous ranges. Each range advances the front
cursor and reduces the unread count. Only an exhausted vector is removed.
The drain sets the empty flag when the last unread item leaves the queue.

For a chunk read, a front vector with multiple unread items transfers
intact with its cursor. The caller applies the limit in the local FIFO.
With just one unread item, the queue gathers at most the requested number
of leading singletons, stopping before the next multi-item vector.

## Non-Consuming Row Lookahead

`CSVReader::has_next_row()` and `try_has_next_row()` copy the front `CSVRow`
from the consumer's detached batch or use `ThreadSafeDeque::try_copy_front()`
to copy it under the queue mutex. A returnable row remains queued, so the next `read_row()`,
`read_chunk()`, or iterator operation still receives it. Records excluded by a
variable-column policy are popped while lookahead searches for the next logical
row.

The queue has one consumer: the parser worker only appends at the back. That
contract keeps the copied front stable until the consumer either leaves it
queued or discards an excluded record. Lookahead still reaches source exhaustion
through `CSVReader::check_for_rows()`, which joins the worker before inspecting
parser EOF; the queue peek does not require an atomic source-exhaustion flag.

## Two-Thread Model

| Step | Consumer (read_row) | Producer (read_csv worker) | Shared State / Note |
|------|----------------------|----------------------------|---------------------|
| 1 | `empty()` check | | Fast-path queue visibility via `_is_empty` |
| 2 | `is_waitable()` check | | If true, consumer may block; if false, consumer should not wait |
| 3 | `wait()` | | Blocks until `size_ >= _notify_size` or `!is_waitable()` |
| 4 | | `append_rows()` | Producer publishes a vector and sets `_is_empty = false` |
| 5 | | size-based `notify_all()` (when `size >= notify_size`) | Batch wake-up for throughput |
| 6 | | `kill_all()` at end of worker cycle | Sets `_is_waitable = false` and terminal-notifies waiters |
| 7 | `pop_front()` | | Consumer drains rows after wake-up |

## Synchronization Points

### 1. **Early Guard Check in `wait()`**

**Location:** [thread_safe_deque.hpp][thread_safe_deque.hpp]

```cpp
void wait() {
    if (!is_waitable()) {  // <-- ATOMIC READ, NO LOCK
        return;            // Fast path: producer already done
    }

    std::unique_lock<std::mutex> lock{ this->_lock };
    this->_cond.wait(lock, [this] {
        return this->size_ >= _notify_size || !this->is_waitable();
    });
    lock.unlock();
}
```

**Why atomic:** Cheap lockfree check to avoid lock contention when parser has already finished.

**Invariant** — After `kill_all()`, the producer cannot push again
until a new request marks the queue waitable.

---

### 2. **Notification Without Lock = DEADLOCK (The Bug)**

**BEFORE PR 298 (BUGGY):**

```cpp
// In kill_all() - NO LOCK
void kill_all() {
    this->_is_waitable.store(false, std::memory_order_release);  // T1: set flag
    this->_cond.notify_all();                                     // T2: signal
    // Race window here!
}
```

**Race Timeline (Small CSV, < 100 rows):**

| Time | Consumer Thread | Producer Thread |
|------|-----------------|-----------------|
| T0   | records->empty() == true | |
| T1   | records->is_waitable() == true (atomic read) | |
| T2   | | kill_all() executes: |
| T3   | | _is_waitable.store(false) |
| T4   | | _cond.notify_all() -- **SIGNAL SENT** |
| T5   | **ENTERS wait()** acquiring lock | |
| T6   | _cond.wait() blocks forever | |
| **DEADLOCK** | Waiting for notification that was already sent | Thread exits |

**Root Cause:** The notification in step T4 is sent *before* the consumer enters wait() in step T5. The condition variable predicate was already true (`!is_waitable()`), but the consumer missed the signal.

---

### 3. **Notification WITH Lock = CORRECT**

**AFTER PR 298 (FIXED):**

```cpp
// In kill_all() - ACQUIRES LOCK
void kill_all() {
    std::lock_guard<std::mutex> lock{ this->_lock };  // <-- LOCK HELD
    this->_is_waitable.store(false, std::memory_order_release);
    this->_cond.notify_all();
}  // <-- LOCK RELEASED
```

**Corrected Timeline:**

| Time | Consumer Thread | Producer Thread |
|------|-----------------|-----------------|
| T0   | records->empty() == true | |
| T1   | records->is_waitable() == true (atomic read) | |
| T2   | | kill_all() attempts to acquire _lock |
| T3   | | **_lock ACQUIRED** |
| T4   | | _is_waitable.store(false) |
| T5   | std::unique_lock<> lock{_lock} -- **BLOCKS** | |
| T6   | | _cond.notify_all() |
| T7   | | **_lock RELEASED** |
| T8   | **LOCK ACQUIRED** | |
| T9   | Predicate: is_waitable() == false → true! | |
| T10  | wake() returns immediately | |
| **CORRECT** | Consumer wakes and exits wait | |

**Key Insight:** The mutex serializes the state transition and notification with the consumer's lock acquisition. The consumer **cannot** enter wait() until the producer has either:
- Already released the lock (and notification was sent inside the critical section), or
- Never acquired it (fast path via atomic early check)

---

## Atomic vs. Mutex Layering

### Why Both Are Needed

**`_is_empty` (atomic):**
- `empty()` is called millions of times per parse
- Hot-path: no lock overhead
- Acquire-release semantics ensure visibility
- Safe because we only need a flag, not structured data

**`_is_waitable` (atomic):**
- Early guard in `wait()` avoids lock when producer is done
- Cheap check before expensive lock acquisition
- But transitions must be protected by mutex

**`_lock` + `_cond` (mutex + condition variable):**
- Protects the **critical** operation: waiting for data or EOF
- Ensures state change + notification are atomic from waiter's perspective
- Producer calls `notify_all()` while holding lock
- Consumer checks predicate while holding lock

### Why Atomic-Only Is Wrong

```cpp
// WRONG: Do not do this
void kill_all() {
    this->_is_waitable.store(false, std::memory_order_release);
    this->_cond.notify_all();  // <-- RACE!
}
```

The atomic store has memory ordering but does **not** prevent the lost-wakeup window. Atomics guarantee visibility, not synchronization with condition variables.

---

## Batching Predicate: The `notify_size` Parameter

**Location:** [thread_safe_deque.hpp][thread_safe_deque.hpp]

```cpp
ThreadSafeDeque(size_t notify_size = 100) : _notify_size(notify_size) {}

// In append_rows_locked():
if (this->size_ >= _notify_size) {
    this->_cond.notify_all();
}

// In wait():
this->_cond.wait(lock, [this] {
    return this->size_ >= _notify_size || !this->is_waitable();
});
```

**Why batching matters:**
- CSV parser produces rows in 10MB chunks (~thousands of rows)
- Without batching, every `push_back()` would wake the consumer
- Context switching overhead would dominate
- By default, each append with at least 100 unread items wakes waiters.

**Small file edge case:**
- CSV with 2 rows (< 100)
- push_back() never triggers the size threshold
- Parser completes and calls kill_all()
- **Only** the terminal `kill_all()` notification allows consumer to wake
- This is why the lock in kill_all() is critical

---

## Operation Timeline: Full Example

**CSV: 2 rows, stream source**

```
t=0:   Consumer: read_row() → records->empty() == true
       Consumer: is_waitable() == true → go to wait()

t=1:   Producer: scheduled read begins
       Producer: notify_all() → _is_waitable = true, signal

t=2:   Producer: parser->next() reads and parses 2 rows
       Producer: push_back(row1) → size_ = 1 (< 100, no signal)
       Producer: push_back(row2) → size_ = 2 (< 100, no signal)

t=3:   Producer: kill_all() -- ACQUIRES LOCK
       Producer: _is_waitable = false, notify_all()
       Producer: RELEASES LOCK

t=4:   Consumer: ACQUIRES LOCK (was blocked in wait())
       Consumer: Predicate: size >= 100? NO
                           !is_waitable()? YES! ← Wakes
       Consumer: RELEASES LOCK, returns from wait()

t=5:   Consumer: pop_front() → returns row1
```

---

## Critical Invariants

1. **No Lost Wakeups:** If producer publishes terminal state (`_is_waitable = false`), consumer **will** wake.
   - Requires: lock held during state change and notify

2. **Atomic Reads Are Safe:** Early check `if (!is_waitable())` is safe without lock.
   - Requires: acquire-release semantics on atomic store/load

3. **Empty Flag Accuracy:** `empty()` returns true iff deque is empty.
   - Requires: lock held during push/pop and flag update

4. **Readiness:** Waiters recheck the unread count and producer state
   under the mutex after every wakeup, including repeated notifications.

---

## Code Locations (CSV Parser Flow)

| Component | Where | What |
|-----------|-------|------|
| **Consumer** | [csv_reader.cpp][csv_reader.cpp] | `read_row()` flow on main thread |
| **Consumer** | [csv_reader.hpp][csv_reader.hpp] | Shared request_rows wait protocol |
| **Producer** | [csv_reader.hpp][csv_reader.hpp] | `publish_rows()` worker lifecycle |
| **Producer** | [csv_reader.hpp][csv_reader.hpp] | notify_all() at cycle start |
| **Producer** | [csv_reader.cpp][csv_reader.cpp] | parser->next() push cycle |
| **Producer** | [csv_reader.hpp][csv_reader.hpp] | kill_all() terminal signal |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | push_back() and append_rows() publication |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | drain_front() and detach_front_batch() consumption |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | pop_front() consumer path |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | try_copy_front() synchronized lookahead |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | wait() condition protocol |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | notify_all() wake-up state |
| **Queue** | [thread_safe_deque.hpp][thread_safe_deque.hpp] | kill_all() terminal publication |

---

## Testing Coverage

See [test_threadsafe_deque_race.cpp](https://github.com/vincentlaucsb/csv-parser/blob/master/tests/test_threadsafe_deque_race.cpp) for regression tests that specifically target:
- Small CSV files (< 100 rows) that hit the terminal notification case
- Repeated iterations to increase race window probability
- Timeouts to prevent CI hangs on deadlock regression

The test helper [timeout_helper.hpp](https://github.com/vincentlaucsb/csv-parser/blob/master/tests/shared/timeout_helper.hpp) wraps stress tests with explicit 10-second timeouts.

[thread_safe_deque.hpp]: https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/thread_safe_deque.hpp
[csv_reader.hpp]: https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/csv_reader.hpp
[csv_reader.cpp]: https://github.com/vincentlaucsb/csv-parser/blob/master/include/internal/csv_reader.cpp
