#ifndef __NTY_COROUTINE_H__
#define __NTY_COROUTINE_H__

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <ucontext.h>
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

#define COROUTINE_DEAD        0
#define COROUTINE_READY       1
#define COROUTINE_RUNNING     2
#define COROUTINE_SUSPEND     3

#define COROUTINE_STACK_SIZE (10 * 1024*1024)

typedef void (*nty_coroutine_func)(void *);


struct nty_coroutine;

typedef struct nty_coroutine {
	ucontext_t ctx;
	int status;
	char *stack;
	nty_coroutine_func func;
	void *arg;

	uint64_t cid;
	struct nty_coroutine *next;
} nty_coroutine_t;

typedef struct {
	ucontext_t main;
	int quit;
	uint64_t coroutine_num;
	uint64_t max_cid;

	nty_coroutine_t *curr_thread;
	nty_coroutine_t *idle_thread;

	nty_coroutine_t *ready;

} nty_schedule_t;

nty_schedule_t *nty_schedule_create(void);
void nty_schedule_destroy(nty_schedule_t *schedule);

int nty_coroutine_create(nty_schedule_t *schedule, nty_coroutine_func func, void *arg);
void nty_coroutine_yield(nty_schedule_t *schedule);
void nty_coroutine_resume(nty_schedule_t *schedule, uint64_t cid);
void nty_schedule_run(nty_schedule_t *schedule);
void nty_schedule_stop(nty_schedule_t *schedule);

uint64_t nty_coroutine_self(nty_schedule_t *schedule);

#endif // __NTY_COROUTINE_H__