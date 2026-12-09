## Locking

Locks in the product code are taken through scoped guards. A guard takes its lock in the constructor and
releases it in the destructor, so an early return or an exception inside the locked region cannot leave the
lock held. A lock left held after an exception does not crash anything; the next thread that wants the lock
waits forever, and qmaster stops answering.

### Which guard for which lock

| Lock | Guard | Header |
|---|---|---|
| qmaster read/write locks (`LOCK_GLOBAL`, `LOCK_MASTER_CONF`, ...) | `ocs::uti::ScopedLock` | `uti/ocs_ScopedLock.h` |
| a callee giving up the caller's qmaster lock for a while | `ocs::uti::ScopedUnlock` | `uti/ocs_ScopedLock.h` |
| pthread mutexes, also those used with `sge_mutex_lock()` | `ocs::uti::ScopedMutex` | `uti/ocs_ScopedLock.h` |
| condition wait | `ocs::uti::cond_wait()`, `ocs::uti::cond_timedwait()` with a `ScopedMutex` | `uti/ocs_ScopedLock.h` |

```cpp
{
   ocs::uti::ScopedLock global(LOCK_GLOBAL, LOCK_WRITE, monitor);   // waiting time booked in the monitor
   ...
}                                                                   // released here, also on an exception

{
   ocs::uti::ScopedMutex guard("event_control_mutex", &control.mutex);
   while (!control.triggered) {
      ocs::uti::cond_wait(&control.cond, guard);
   }
}
```

`ScopedLock` and `ScopedMutex` also have a conditional constructor (`do_lock`), `unlock()` and `lock()` in
the middle of a region, `owns_lock()`, `release()` and move. `ScopedLock` has a try constructor
(`ocs::uti::try_to_lock`). The commlib lists are classes in `ocs::comm` that lock a `std::mutex` of their own.
Those locked across several calls hand out a `Lock` token (for example `ocs::comm::ConnectionList::lock()`);
their locking cannot fail. The order of the commlib locks is the Doxygen page `commlib_lock_order` in
`comm/cl_commlib.h`.

### Rules

- **The hold span must not grow.** When a manual lock/unlock pair becomes a guard, every old release becomes an
  `unlock()` at the same place or the end of a scope there.
- **Destruction order counts.** Locals declared after the guard are destroyed while the lock is still held. They
  used to be freed after the manual unlock at the end of the function. Where a region frees large lists, put the
  guard into its own block that ends where the old unlock was.
- **Never declare a guard inside a macro argument.** `MONITOR_WAIT_TIME(ocs::uti::ScopedLock g(...), monitor)`
  compiles, but the macro runs its argument inside an `if`/`else` block: the guard is destroyed at once and the
  region runs unlocked. Pass the monitor to the guard instead.
- **A read lock offered for early release** (`ocs_lock_offer_early_release()`) is not held by a plain
  `ScopedLock`: code further down may release it with `ocs_lock_release_early()`, and the guard would release it
  a second time.
- **No `fork()` inside a guarded region** unless the child only calls async-signal-safe functions and leaves with
  `exec` or `_exit()`. The child has a copy of every lock the parent's threads held, and nothing ever releases it.
- **No `catch (...)` around a cancellation point without rethrowing.** On glibc a cancelled thread unwinds like an
  exception; swallowing it aborts the process.

### The build check

The code check `check_raw_locks` (`test/code_checks/check_raw_locks.awk`) counts the places that take a lock by
hand: `sge_mutex_lock()`, `pthread_mutex_lock()`, `SGE_LOCK()`, `sge_sl_lock()` and the like. It also
fails on a guard declared inside a `MONITOR_WAIT_TIME()` argument. The lock primitives the guards are built on
are listed in `test/code_checks/raw_lock_allowlist.txt`, each with its reason. A single site that has to stay
manual, for example a lock handed over to the caller, carries the marker `OCS_RAW_LOCK: <reason>` on its line.
Use the marker only when no guard fits, and say why.

The check has run in enforce mode since the conversion was completed (CS-3261): every manual lock outside the
allowlist and without a marker fails it, and so does an allowlist entry whose file no longer takes a lock by hand.
It runs in every build unless the build is configured with `-DWITH_CODE_CHECKS=OFF`, and as the ctest
`check_raw_locks`; CI runs it with the other code checks after the build. See *Code Checks* in the chapter on the
build configuration for running it by hand. Without `--enforce` the script prints the count per directory instead
of failing on it.

### Debug builds

With `ENABLE_DEBUG_CHECKS` (every Debug build), each thread books the qmaster locks and the mutexes it holds:
`ocs_lock_is_held()`, `ocs_lock_is_held_for_write()` and `ocs::uti::mutexes_held()`. `sge_mutex_unlock()`
reports an unlock of a mutex the calling thread did not lock through `sge_mutex_lock()` as CRITICAL. Unlocking a
default pthread mutex from a thread that does not own it is undefined behaviour.
