#include "nty_coroutine.h"

uint64_t fiber_num = 1;


static nty_coroutine_t *__nty_coroutine_alloc(nty_schedule_t *schedule) {

	nty_coroutine_t *co = (nty_coroutine_t*)malloc(sizeof(nty_coroutine_t));
	if (co == NULL) return NULL;

	co->cid = ++schedule->max_cid;
	co->status = COROUTINE_READY;
	co->stack = (char*)malloc(COROUTINE_STACK_SIZE);
	if (co->stack == NULL) {
		free(co);
		return NULL;
	}

	getcontext(&co->ctx);
	co->ctx.uc_stack.ss_sp = co->stack;
	co->ctx.uc_stack.ss_size = COROUTINE_STACK_SIZE;
	co->ctx.uc_link = &schedule->main;

	schedule->coroutine_num ++;

	return co;
}

static void __nty_coroutine_free(nty_coroutine_t *co) {
	free(co->stack);
	free(co);
}

static void __nty_coroutine_wrapper(nty_schedule_t *schedule) {

	nty_coroutine_t *curr = schedule->curr_thread;
	if (curr == NULL) return;

	(curr->func)(curr->arg);

	curr->status = COROUTINE_DEAD;
	schedule->coroutine_num --;

	nty_coroutine_t *co = schedule->ready;
	nty_coroutine_t *prev = NULL;
	while (co) {
		if (co->cid == curr->cid) {
			if (prev) {
				prev->next = co->next;
			} else {
				schedule->ready = co->next;
			}
			break;
		}
		prev = co;
		co = co->next;
	}

	nty_coroutine_yield(schedule);
}

nty_schedule_t *nty_schedule_create(void) {

	nty_schedule_t *schedule = (nty_schedule_t*)malloc(sizeof(nty_schedule_t));
	if (schedule == NULL) return NULL;

	memset(schedule, 0, sizeof(nty_schedule_t));

	fiber_num = 1;

	schedule->quit = 0;
	schedule->coroutine_num = 0;
	schedule->max_cid = 0;
	schedule->curr_thread = NULL;
	schedule->ready = NULL;

	return schedule;
}

void nty_schedule_destroy(nty_schedule_t *schedule) {

	nty_coroutine_t *co = schedule->ready;
	while (co) {
		nty_coroutine_t *tmp = co->next;
		__nty_coroutine_free(co);
		co = tmp;
	}
	free(schedule);
}

int nty_coroutine_create(nty_schedule_t *schedule, nty_coroutine_func func, void *arg) {

	nty_coroutine_t *co = __nty_coroutine_alloc(schedule);
	if (co == NULL) return -1;

	co->func = func;
	co->arg = arg;
	co->cid = fiber_num++;
	// printf("创建协程，协程号为 %ld\n", co->cid);
	schedule->coroutine_num++;
	schedule->max_cid = co->cid;

	makecontext(&co->ctx, (void (*)(void))__nty_coroutine_wrapper, 1, schedule);

	co->next = schedule->ready;
	schedule->ready = co;

	return co->cid;
}

void nty_coroutine_yield(nty_schedule_t *schedule) {

	nty_coroutine_t *curr = schedule->curr_thread;
	if (curr == NULL) return;

	curr->status = COROUTINE_SUSPEND;

	swapcontext(&curr->ctx, &schedule->main);
}

void nty_coroutine_resume(nty_schedule_t *schedule, uint64_t cid) {

	nty_coroutine_t *curr = schedule->ready;	

	while (curr) {
		if (curr->cid == cid) {
			break;
		}
		curr = curr->next;
	}

	if (curr == NULL) return;

	if (curr->status == COROUTINE_READY || curr->status == COROUTINE_SUSPEND) {
		
		schedule->curr_thread = curr;
		curr->status = COROUTINE_RUNNING;

		swapcontext(&schedule->main, &curr->ctx);
	}

}

void nty_schedule_run(nty_schedule_t *schedule) {

	schedule->quit = 0;

	while (!schedule->quit) {

		nty_coroutine_t *co = schedule->ready;
		if (co) {

			schedule->curr_thread = co;
			co->status = COROUTINE_RUNNING;

			swapcontext(&schedule->main, &co->ctx);

		} else {
			break;
		}
	}

}

void nty_schedule_stop(nty_schedule_t *schedule) {
	schedule->quit = 1;
}

uint64_t nty_coroutine_self(nty_schedule_t *schedule) {
	if (schedule->curr_thread) {
		return schedule->curr_thread->cid;
	}
	return 0;
}