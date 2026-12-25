"""Faults that tests/platform_test.py plants in copies of the platform layer, each of which its test has to notice.

FAULTS[test] is a list of (system, what is broken, file, text to replace, replacement, part of the test that runs):
system is win, linux or both; the text occurs once in the file.
"""
FAULTS = {
    'sync': [
        ('linux', 'readers enter beside a writer', 'plat_sync_linux.c',
         'return lock_try(word(m), WRITER | WRITERS_WAIT, 1);', 'return lock_try(word(m), WRITERS_WAIT, 1);', 'rw'),
        ('linux', 'a writer enters beside readers', 'plat_sync_linux.c',
         'return lock_try(word(m), WRITER | READERS, WRITER);', 'return lock_try(word(m), WRITER, WRITER);', 'rw'),
        ('linux', 'a release does not wake a writer', 'plat_sync_linux.c',
         'if (had & WRITERS_WAIT) wake(word(m), 1, FOR_WRITERS);', '', 'rw'),
        ('linux', 'a release does not wake readers', 'plat_sync_linux.c',
         'if (had & READERS_WAIT) wake(word(m), INT32_MAX, FOR_READERS);', '', 'rw'),
        ('linux', 'only one reader is woken', 'plat_sync_linux.c',
         'wake(word(m), INT32_MAX, FOR_READERS)', 'wake(word(m), 1, FOR_READERS)', 'rw'),
        ('linux', 'the last reader does not wake a writer', 'plat_sync_linux.c',
         'if (!(left & READERS) && (left & WRITERS_WAIT)) wake(word(m), 1, FOR_WRITERS);', '(void)left;', 'rw'),
        ('linux', 'a woken writer forgets the writers behind it', 'plat_sync_linux.c',
         'slept = waiting & WRITERS_WAIT;', 'slept = 0;', 'rw'),
        ('linux', 'readers pass a waiting writer', 'plat_sync_linux.c',
         'return lock_try(word(m), WRITER | WRITERS_WAIT, 1);', 'return lock_try(word(m), WRITER, 1);', 'starve'),
        ('linux', 'the release writes to the lock a second time', 'plat_sync_linux.c',
         'uint32_t had = __atomic_exchange_n(word(m), 0, __ATOMIC_RELEASE);',
         'uint32_t had = __atomic_exchange_n(word(m), 0, __ATOMIC_RELEASE);\n'
         '    if (had & WRITERS_WAIT) { usleep(50); __atomic_fetch_and(word(m), ~WRITERS_WAIT, __ATOMIC_RELAXED); }', 'late_write'),
        ('linux', 'the signal count is read after the release', 'plat_sync_linux.c',
         '    uint32_t seen = __atomic_load_n(word(c), __ATOMIC_RELAXED);\n    plat_mutex_unlock(m);\n',
         '    plat_mutex_unlock(m);\n    uint32_t seen = __atomic_load_n(word(c), __ATOMIC_RELAXED);\n', 'pingpong'),
        ('linux', 'a signal is not counted', 'plat_sync_linux.c',
         '    __atomic_fetch_add(word(c), 1, __ATOMIC_RELEASE);\n', '', 'pingpong'),
        ('linux', 'a signal wakes nobody', 'plat_sync_linux.c',
         'void plat_cond_signal(PlatCond *c) { cond_wake(c, 1); }', 'void plat_cond_signal(PlatCond *c) { __atomic_fetch_add(word(c), 1, __ATOMIC_RELEASE); }', 'queue'),
        ('linux', 'a broadcast wakes one', 'plat_sync_linux.c', 'cond_wake(c, INT32_MAX)', 'cond_wake(c, 1)', 'barrier'),
        ('win', 'a broadcast wakes one', 'plat_sync_win.c', 'WakeAllConditionVariable(cv(c))', 'WakeConditionVariable(cv(c))', 'barrier'),
        ('win', 'an endless wait ends at once', 'plat_sync_win.c',
         'uint64_t ms = ns / 1000000u + (ns % 1000000u != 0);', 'uint64_t ms = (ns + 999999u) / 1000000u;', 'timed'),
        ('win', 'a timeout is reported as a wake-up', 'plat_sync_win.c',
         'return GetLastError() != ERROR_TIMEOUT;', 'return 1;', 'timed'),
        ('win', 'a signal is dropped', 'plat_sync_win.c', 'WakeConditionVariable(cv(c));', '(void)cv(c);', 'queue'),
        ('win', 'shared where exclusive is meant', 'plat_sync_win.c',
         'void plat_mutex_lock(PlatMutex *m) { AcquireSRWLockExclusive(srw(m)); }',
         'void plat_mutex_lock(PlatMutex *m) { AcquireSRWLockShared(srw(m)); }', 'rw'),
        ('both', 'a deadline wraps round', 'platform.h', 'return ns < UINT64_MAX - now ? now + ns : UINT64_MAX;',
         'return now + ns;', 'event_forever'),
        ('both', 'an auto-reset event stays set', 'plat_sync.c', 'if (!e->manual) e->set = 0;', '', 'event'),
        ('both', 'an event wakes nobody', 'plat_sync.c',
         '(e->manual ? plat_cond_broadcast : plat_cond_signal)(&e->c);', '', 'event'),
        ('both', 'the recursive lock is freed too early', 'plat_sync.c', 'if (--m->depth) return;', '--m->depth;', 'rmutex'),
        ('both', 'the recursive lock keeps its old owner', 'plat_sync.c',
         '__atomic_store_n(&m->owner, 0, __ATOMIC_RELAXED);', '', 'rmutex'),
        ('both', 'waiters go on while the initialiser runs', 'plat_sync.c', 'if (was == ONCE_DONE) break;', 'break;', 'once'),
        ('both', 'waiters for an initialiser are not woken', 'plat_sync.c', 'plat_cond_broadcast(&once_finished);', '', 'once'),
    ],
    'thread': [
        ('both', 'a record is freed while in use', 'plat_thread_%s.c', '.holders = 2', '.holders = 1', 'threads'),
        ('win', 'a detach keeps the handle', 'plat_thread_win.c', '    CloseHandle(t->handle);\n    let_go(t);', '    let_go(t);', 'threads'),
        ('win', 'an ended thread keeps its timer', 'plat_time_win.c', 'if (timer) CloseHandle(timer);', '', 'threads'),
        ('linux', 'an ended thread keeps its signal stack', 'plat_thread_linux.c', '    signal_stack_drop(signal_stack);\n', '(void)signal_stack_drop;', 'threads'),
        ('linux', 'a detached thread is not detached', 'plat_thread_linux.c', '    pthread_detach(t->thread);\n', '', 'threads'),
        ('linux', 'no room for thread-local variables', 'plat_thread_linux.c',
         ' + plat_linux_stack_extra());', ' - (14u << 20));', 'rules'),
        ('both', 'an endless join gives up', 'platform.h', 'return ns < UINT64_MAX - now ? now + ns : UINT64_MAX;', 'return now + ns;', 'clock'),
        ('win', 'an endless join gives up', 'plat_thread_win.c',
         'uint64_t ms = ns / 1000000u + (ns % 1000000u != 0);', 'uint64_t ms = (ns + 999999u) / 1000000u;', 'rules'),
        ('win', 'the lowest processor of a core is not the one named', 'plat_thread_win.c', '*first |= 1ull << cpu;', '*first |= 2ull << cpu;', 'rules'),
        ('linux', 'the lowest processor of a core is not the one named', 'plat_thread_linux.c', '*first |= 1ull << cpu;', '*first |= 2ull << cpu;', 'rules'),
        ('both', 'a stop does not wait for the thread', 'plat_thread_%s.c',
         ('    while (plat_add32(&t->state, 0) != STANDING) {', '    while (0) {'),
         ('    if (!GetThreadContext(t->thread, &t->at)) {', '    ResumeThread(t->thread);\n    if (!GetThreadContext(t->thread, &t->at)) {'), 'interrupt'),
        ('win', 'a redirection forgets a register', 'plat_thread_win.c', '        t->at.Rip = to;\n', '        t->at.Rip = to;\n        t->at.R14++;\n', 'interrupt'),
        ('linux', 'a redirection is dropped', 'plat_thread_linux.c', 'if (t->to) r[REG_RIP] = (greg_t)t->to;', '', 'interrupt'),
        ('linux', 'the handler leaves without saying so', 'plat_thread_linux.c',
         "if (t->to) r[REG_RIP] = (greg_t)t->to;\n    plat_xchg32(&t->state, FREE);", "if (t->to) r[REG_RIP] = (greg_t)t->to;", 'interrupt'),
        ('linux', 'a fiber loses rbx', 'plat_fiber_linux.c', '        "movq 8(%rsp), %rbx\\n"\n', '', 'fibers'),
        ('linux', 'a fiber loses the rounding mode', 'plat_fiber_linux.c', '"ldmxcsr (%rsp)\\n"', '""', 'fibers'),
        ('linux', "a fiber's stack is misaligned", 'plat_fiber_linux.c', '"callq *%r12\\n"', '"pushq $0\\ncallq *%r12\\n"', 'fibers'),
        ('linux', "a fiber's stack is not freed", 'plat_fiber_linux.c', 'if (f && f->stack) munmap(f->stack, f->size);', '', 'fibers'),
        ('win', 'a jump loses xmm9', 'plat_fiber_win.c', 'op(9, 48) ', '', 'jumps'),
        ('both', 'a jump loses r12', 'plat_fiber_%s.c', ('"movq 32(%rdi), %r12\\n"', '""'), ('op(r12, 192) ', ''), 'jumps'),
        ('both', 'a jump loses the control state', 'plat_fiber_%s.c', ('"ldmxcsr 64(%rdi)\\n"', '""'), ('"ldmxcsr 240(%rcx)\\n"', '""'), 'jumps'),
        ('both', 'a sleep is cut short', 'plat_time_%s.c', ('sleep_until(plat_deadline_ns(ns));', 'sleep_until(plat_deadline_ns(ns / 2));'),
         ('end = plat_deadline_ns(ns), now; (now', 'end = plat_deadline_ns(ns / 2), now; (now'), 'sleep'),
        ('both', 'the clock runs at a wrong rate', 'plat_time_%s.c', ('* 1000000000u + (uint64_t)t.tv_nsec', '* 990000000u + (uint64_t)t.tv_nsec'),
         ('plat_scale(1000000000u, hz)', 'plat_scale(990000000u, hz)'), 'clock'),
        ('both', 'the wall clock or its range is off', 'plat_time_%s.c', ('32535215999', '32535215998'), ('116444736000000000u', '116444736000000000u - plat_counter()'), 'clock'),
    ],
}


def spelled(faults, system):
    """The faults of one system as (what, file, old, new, part). A file name with %s stands for one file per system, and
    then the texts are pairs (old, new): the Linux one first, the Windows one second, unless both read the same."""
    for where, what, file, a, b, part in faults:
        if where not in ('both', system):
            continue
        if isinstance(a, tuple):
            a, b = a if system == 'linux' else b
        yield what, file.replace('%s', system), a, b, part
