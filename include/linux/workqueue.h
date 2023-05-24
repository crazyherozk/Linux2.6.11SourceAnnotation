/*
 * workqueue.h --- work queue handling for Linux.
 */

#ifndef _LINUX_WORKQUEUE_H
#define _LINUX_WORKQUEUE_H

#include <linux/timer.h>
#include <linux/linkage.h>
#include <linux/bitops.h>

struct workqueue_struct;

struct work_struct {
	unsigned long pending;/**< 0位为1表示已经排队*/
	struct list_head entry;/**< 通过此字段链接到队列中*/
	void (*func)(void *);
	void *data;
	void *wq_data;/**< 指向所属的 struct cpu_workqueue_struct 对象的指针*/
	struct timer_list timer;
};

#define __WORK_INITIALIZER(n, f, d) {				\
        .entry	= { &(n).entry, &(n).entry },			\
	.func = (f),						\
	.data = (d),						\
	.timer = TIMER_INITIALIZER(NULL, 0, 0),			\
	}

#define DECLARE_WORK(n, f, d)					\
	struct work_struct n = __WORK_INITIALIZER(n, f, d)

/*
 * initialize a work-struct's func and data pointers:
 */
#define PREPARE_WORK(_work, _func, _data)			\
	do {							\
		(_work)->func = _func;				\
		(_work)->data = _data;				\
	} while (0)

/*
 * initialize all of a work-struct:
 */
#define INIT_WORK(_work, _func, _data)				\
	do {							\
		INIT_LIST_HEAD(&(_work)->entry);		\
		(_work)->pending = 0;				\
		PREPARE_WORK((_work), (_func), (_data));	\
		init_timer(&(_work)->timer);			\
	} while (0)
/**
 * 创建工作队列
 * @param name 名字
 * @param singlethread boolean变量，表示是否只创建一个工作线程
 * @return 返回工作队列的描述符
 */
extern struct workqueue_struct *__create_workqueue(const char *name,
						    int singlethread);
#define create_workqueue(name) __create_workqueue((name), 0)
#define create_singlethread_workqueue(name) __create_workqueue((name), 1)

/**
 * 销毁指定的工作队列
 */
extern void destroy_workqueue(struct workqueue_struct *wq);

/**插入工作队列，有机会立马运行*/
extern int FASTCALL(queue_work(struct workqueue_struct *wq, struct work_struct *work));
/**插入工作队列，至少延迟一段时间才会运行*/
extern int FASTCALL(queue_delayed_work(struct workqueue_struct *wq, struct work_struct *work, unsigned long delay));

/**等待（或执行）所有已排队的任务完成*/
extern void FASTCALL(flush_workqueue(struct workqueue_struct *wq));

//以下是预定义的工作队列，不应该排队一个长时间阻塞的任务
extern int FASTCALL(schedule_work(struct work_struct *work));
extern int FASTCALL(schedule_delayed_work(struct work_struct *work, unsigned long delay));
/**在指定CPU上延迟调度一个任务*/
extern int schedule_delayed_work_on(int cpu, struct work_struct *work, unsigned long delay);
extern void flush_scheduled_work(void);
extern int current_is_keventd(void);
extern int keventd_up(void);

extern void init_workqueues(void);

/**
 * 取消一个未决的 schedule_delayed_work()
 * 注意当从此函数返回时，工作队列的函数可能任然在运行。
 * 可以运行flush_scheduled_work()去等待结束。
 *
 * Kill off a pending schedule_delayed_work().  Note that the work callback
 * function may still be running on return from cancel_delayed_work().  Run
 * flush_scheduled_work() to wait on it.
 */
static inline int cancel_delayed_work(struct work_struct *work)
{
	int ret;

	ret = del_timer_sync(&work->timer);
	if (ret)
		clear_bit(0, &work->pending);
	return ret;
}

#endif
