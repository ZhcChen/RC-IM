/* 线程、互斥量、条件变量与单调时钟：POSIX 与 Win32 的最小封装（核心内部使用，不对界面公开）。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
typedef struct { HANDLE h; void (*fn)(void *); void *arg; } cc_thread;
typedef SRWLOCK cc_mutex;
typedef CONDITION_VARIABLE cc_cond;
#else
#include <pthread.h>
typedef struct { pthread_t t; void (*fn)(void *); void *arg; } cc_thread;
typedef pthread_mutex_t cc_mutex;
typedef pthread_cond_t cc_cond;
#endif

/* 启动线程；t 在线程结束前必须保持有效。成功返回 0。 */
int cc_thread_start(cc_thread *t, void (*fn)(void *), void *arg);
void cc_thread_join(cc_thread *t);

void cc_mutex_init(cc_mutex *m);
void cc_mutex_destroy(cc_mutex *m);
void cc_mutex_lock(cc_mutex *m);
void cc_mutex_unlock(cc_mutex *m);

void cc_cond_init(cc_cond *c);
void cc_cond_destroy(cc_cond *c);
void cc_cond_wait(cc_cond *c, cc_mutex *m);
/* 最多等待 ms 毫秒；被唤醒返回 true，超时返回 false（调用方仍须重新检查条件）。 */
bool cc_cond_timedwait(cc_cond *c, cc_mutex *m, uint32_t ms);
void cc_cond_signal(cc_cond *c);
void cc_cond_broadcast(cc_cond *c);

/* 单调时钟（毫秒），只用于计算时长。 */
uint64_t cc_now_ms(void);
void cc_sleep_ms(uint32_t ms);

/* 线程身份（T076 复核：判断回调是否在核心后台线程上）。 */
#ifdef _WIN32
typedef DWORD cc_thread_id;
#else
typedef pthread_t cc_thread_id;
#endif
cc_thread_id cc_thread_self(void);
/* 当前线程是否就是 id */
bool cc_thread_is_self(cc_thread_id id);
