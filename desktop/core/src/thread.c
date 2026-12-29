#include "thread.h"

#ifdef _WIN32

static DWORD WINAPI thread_entry(LPVOID p) {
    cc_thread *t = (cc_thread *)p;
    t->fn(t->arg);
    return 0;
}

int cc_thread_start(cc_thread *t, void (*fn)(void *), void *arg) {
    t->fn = fn;
    t->arg = arg;
    t->h = CreateThread(NULL, 0, thread_entry, t, 0, NULL);
    return t->h ? 0 : -1;
}

void cc_thread_join(cc_thread *t) {
    if (!t->h) return;
    WaitForSingleObject(t->h, INFINITE);
    CloseHandle(t->h);
    t->h = NULL;
}

void cc_mutex_init(cc_mutex *m) { InitializeSRWLock(m); }
void cc_mutex_destroy(cc_mutex *m) { (void)m; }
void cc_mutex_lock(cc_mutex *m) { AcquireSRWLockExclusive(m); }
void cc_mutex_unlock(cc_mutex *m) { ReleaseSRWLockExclusive(m); }

void cc_cond_init(cc_cond *c) { InitializeConditionVariable(c); }
void cc_cond_destroy(cc_cond *c) { (void)c; }
void cc_cond_wait(cc_cond *c, cc_mutex *m) { SleepConditionVariableSRW(c, m, INFINITE, 0); }
bool cc_cond_timedwait(cc_cond *c, cc_mutex *m, uint32_t ms) { return SleepConditionVariableSRW(c, m, ms, 0) != 0; }
void cc_cond_signal(cc_cond *c) { WakeConditionVariable(c); }
void cc_cond_broadcast(cc_cond *c) { WakeAllConditionVariable(c); }

uint64_t cc_now_ms(void) { return (uint64_t)GetTickCount64(); }
void cc_sleep_ms(uint32_t ms) { Sleep(ms); }

#else

#include <errno.h>
#include <time.h>

static void *thread_entry(void *p) {
    cc_thread *t = (cc_thread *)p;
    t->fn(t->arg);
    return NULL;
}

int cc_thread_start(cc_thread *t, void (*fn)(void *), void *arg) {
    t->fn = fn;
    t->arg = arg;
    return pthread_create(&t->t, NULL, thread_entry, t) == 0 ? 0 : -1;
}

void cc_thread_join(cc_thread *t) { pthread_join(t->t, NULL); }

void cc_mutex_init(cc_mutex *m) { pthread_mutex_init(m, NULL); }
void cc_mutex_destroy(cc_mutex *m) { pthread_mutex_destroy(m); }
void cc_mutex_lock(cc_mutex *m) { pthread_mutex_lock(m); }
void cc_mutex_unlock(cc_mutex *m) { pthread_mutex_unlock(m); }

void cc_cond_init(cc_cond *c) { pthread_cond_init(c, NULL); }
void cc_cond_destroy(cc_cond *c) { pthread_cond_destroy(c); }
void cc_cond_wait(cc_cond *c, cc_mutex *m) { pthread_cond_wait(c, m); }

bool cc_cond_timedwait(cc_cond *c, cc_mutex *m, uint32_t ms) {
    /* pthread_cond_timedwait 用实时钟的绝对时间；只用于“最多等多久”，时钟跳变最多造成一次提前或延后醒来。 */
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(c, m, &ts) != ETIMEDOUT;
}

void cc_cond_signal(cc_cond *c) { pthread_cond_signal(c); }
void cc_cond_broadcast(cc_cond *c) { pthread_cond_broadcast(c); }

uint64_t cc_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void cc_sleep_ms(uint32_t ms) {
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

#endif

#ifdef _WIN32
cc_thread_id cc_thread_self(void) { return GetCurrentThreadId(); }
bool cc_thread_is_self(cc_thread_id id) { return GetCurrentThreadId() == id; }
#else
cc_thread_id cc_thread_self(void) { return pthread_self(); }
bool cc_thread_is_self(cc_thread_id id) { return pthread_equal(pthread_self(), id) != 0; }
#endif
