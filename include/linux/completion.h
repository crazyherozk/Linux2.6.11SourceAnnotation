#ifndef __LINUX_COMPLETION_H
#define __LINUX_COMPLETION_H

/*
 * (C) Copyright 2001 Linus Torvalds
 *
 * Atomic wait-for-completion handler data structures.
 * See kernel/sched.c for details.
 */

#include <linux/wait.h>

struct completion {
	unsigned int done;/**< 类比资源数，0为没有资源，必须挂起等待*/
	wait_queue_head_t wait;/**< 等待队列头，当发起wait_for_completion()时，
                            * 将向其中添加一个栈中的等待队列实体，然后挂起进程
                            */
};

#define COMPLETION_INITIALIZER(work) \
	{ 0, __WAIT_QUEUE_HEAD_INITIALIZER((work).wait) }

#define DECLARE_COMPLETION(work) \
	struct completion work = COMPLETION_INITIALIZER(work)

static inline void init_completion(struct completion *x)
{
	x->done = 0;
	init_waitqueue_head(&x->wait);
}

extern void FASTCALL(wait_for_completion(struct completion *));
/**
 * @return 0 有可获取的资源
 */
extern int FASTCALL(wait_for_completion_interruptible(struct completion *x));

/**
 * @param timeout 0 仅调度出去
 * @return 0 资源可用，>0 被信号唤醒，剩余时间节拍数
 */
extern unsigned long FASTCALL(wait_for_completion_timeout(struct completion *x,
						   unsigned long timeout));
extern unsigned long FASTCALL(wait_for_completion_interruptible_timeout(
			struct completion *x, unsigned long timeout));

extern void FASTCALL(complete(struct completion *));
extern void FASTCALL(complete_all(struct completion *));

#define INIT_COMPLETION(x)	((x).done = 0)

#endif
