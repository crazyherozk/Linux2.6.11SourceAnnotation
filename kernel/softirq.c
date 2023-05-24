/*
 *	linux/kernel/softirq.c
 *
 *	Copyright (C) 1992 Linus Torvalds
 *
 * Rewritten. Old one was good in 2.2, but in 2.3 it was immoral. --ANK (990903)
 */

#include <linux/module.h>
#include <linux/kernel_stat.h>
#include <linux/interrupt.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/notifier.h>
#include <linux/percpu.h>
#include <linux/cpu.h>
#include <linux/kthread.h>
#include <linux/rcupdate.h>

#include <asm/irq.h>
/*
   - No shared variables, all the data are CPU local.
   - If a softirq needs serialization, let it serialize itself
     by its own spinlocks.
   - Even if softirq is serialized, only local cpu is marked for
     execution. Hence, we get something sort of weak cpu binding.
     Though it is still not clear, will it result in better locality
     or will not.

   Examples:
   - NET RX softirq. It is multithreaded and does not require
     any global serialization.
   - NET TX softirq. It kicks software netdevice queues, hence
     it is logically serialized per device, but this serialization
     is invisible to common code.
   - Tasklets: serialized wrt itself.
 */

#ifndef __ARCH_IRQ_STAT
irq_cpustat_t irq_stat[NR_CPUS] ____cacheline_aligned;
EXPORT_SYMBOL(irq_stat);
#endif

/**软中断描述数组*/
static struct softirq_action softirq_vec[32] __cacheline_aligned_in_smp;

/*每个CPU有一个内核线程处理软中断*/
static DEFINE_PER_CPU(struct task_struct *, ksoftirqd);

/*
 * we cannot loop indefinitely here to avoid userspace starvation,
 * but we also don't want to introduce a worst case 1/HZ latency
 * to the pending events, so lets the scheduler to balance
 * the softirq load for us.
 * 为了避免用户进程的饥饿，我们不能无限的在此循环。
 * 但是我们也不想进入一个对于未决事件有1/HZ延迟这样的坏情况，
 * 所以让调度器去为我们平衡softirq负荷
 */
static inline void wakeup_softirqd(void)
{
	/* Interrupts are disabled: no need to stop preemption */
	struct task_struct *tsk = __get_cpu_var(ksoftirqd);

	if (tsk && tsk->state != TASK_RUNNING)
		wake_up_process(tsk);
}

/*
 * We restart softirq processing MAX_SOFTIRQ_RESTART times,
 * and we fall back to softirqd after that.
 *
 * This number has been established via experimentation.
 * The two things to balance is latency against fairness -
 * we want to handle softirqs as soon as possible, but they
 * should not be able to lock up the box.
 */
#define MAX_SOFTIRQ_RESTART 10

asmlinkage void __do_softirq(void)
{
	int cpu;
	__u32 pending;
    /* 连续处理多少次软中断，之后如果还有未决的软中断，则唤醒softirqd守护进程
     * 让守护进程继续处理软中断
     */
	int max_restart = MAX_SOFTIRQ_RESTART;
	struct softirq_action *h;

    /*
     * 禁用可延迟函数，以保证串行化运行所有的可延迟函数，
     * 如果延迟函数处理期间 触发了 raise_softirq()、local_bh_enable()、irq_exit()
	 * 这些检查点也就不会触发软中断处理，导致嵌套调用延迟函数，从而可能破坏串行化
	 * 规则，甚至导致死锁等。
	 *
     */
	local_bh_disable();
	cpu = smp_processor_id();
	pending = local_softirq_pending();
restart:
	/* Reset the pending bitmask before enabling irqs */
	local_softirq_pending() = 0;

    // 开中断运行延迟函数
	local_irq_enable();

	/*
	 * pending 中的位 与 softirq_vec[] 一一对应
	 *  +---+---+---+---+
	 *  | p | p | p | p |
	 *  +---+---+---+---+
	 *  | h | h | h | h |
	 *  +---+---+---+---+
	 */
	h = softirq_vec;
    // 右移以检查各个软中断号上对应的位是否标志该软中断处于未决状态，然后处理
	do {
		if (pending & 1) {
			h->action(h);
			rcu_bh_qsctr_inc(cpu);
		}
		h++;
		pending >>= 1;
	} while (pending);

	local_irq_disable();

	pending = local_softirq_pending();
	if (pending && --max_restart)
		goto restart;

    //如果还有更多的（超过10个）延迟函数需要处理，则唤醒本地softirqd守护线程处理
	if (pending)
		wakeup_softirqd();
	
	/*开软中断，但不形成检查点*/
	__local_bh_enable();
}

#ifndef __ARCH_HAS_DO_SOFTIRQ

asmlinkage void do_softirq(void)
{
	__u32 pending;
	unsigned long flags;

	if (in_interrupt())
        /*
		 * 软中断不会被交错运行（递归嵌套）
         * 当中断处理未结束，中断计数器未变为0。如果这个时候再次发生中断，
         * 在嵌套层中断完成irq_exit()被调用时会遇上软中断检查点，但这时这个
         * 环境还在中断环境中，为了尽快回到被中断的环境中，不应该发生深度
         * 嵌套的软中断处理
		 *
		 * 检查点总结：
		 * 1. 中断完成
		 * 2. CPU间中断完成
		 * 3. 使能下半部（延迟函数）
         */
		return;

	local_irq_save(flags);

	pending = local_softirq_pending();

	if (pending)
		__do_softirq();

	local_irq_restore(flags);
}

EXPORT_SYMBOL(do_softirq);

#endif

/**激活软中断（外部使用）*/
void local_bh_enable(void)
{
	WARN_ON(irqs_disabled());
	/*
	 * Keep preemption disabled until we are done with
	 * softirq processing:
     * (少减1)保持禁用抢占
     *（仅减去PREEMPT_MASK上的所有值，in_interrupt() 有机会为 false）
     * 直到软中断处理完成
 	 */
 	sub_preempt_count(SOFTIRQ_OFFSET - 1);

	if (unlikely(!in_interrupt() && local_softirq_pending()))
		do_softirq();

	dec_preempt_count();
    //检查是否需要调度
	preempt_check_resched();
}
EXPORT_SYMBOL(local_bh_enable);

#ifdef __ARCH_IRQ_EXIT_IRQS_DISABLED
# define invoke_softirq()	__do_softirq()
#else
# define invoke_softirq()	do_softirq()
#endif

/*
 * Exit an interrupt context. Process softirqs if needed and possible:
 * 中断处理程序嵌套数量的计数器递减，检查是否有延迟函数需要执行（软中断以及tasklet）
 */
void irq_exit(void)
{
	account_system_vtime(current);// null
    /*
     *少减 1 ，保证任何情况下 整个preempt_count还是大于1，这样才能在禁止抢占下处理软中断
     */
	sub_preempt_count(IRQ_EXIT_OFFSET);
	if (!in_interrupt() && local_softirq_pending())
		/* 软中断不会被交错运行（递归嵌套）
         * 如果不在中断嵌套中，且有软中断需要处理，则处理软中断
		 */
		invoke_softirq();
	/*再减少 1， 恢复整个 preempt_count 在 HARDIRQ_OFFSET 上的累加的计数*/
	preempt_enable_no_resched();
}

/**
 * 抛出一个软中断（将软终端号对应的位置为1）
 * This function must run with irqs disabled!
 * 必须禁用中断调用。
 */
fastcall void raise_softirq_irqoff(unsigned int nr)
{
	__raise_softirq_irqoff(nr);

	/*
	 * If we're in an interrupt or softirq, we're done
	 * (this also catches softirq-disabled code). We will
	 * actually run the softirq once we return from
	 * the irq or softirq.
	 *
	 * Otherwise we wake up ksoftirqd to make sure we
	 * schedule the softirq soon.
     * 如果我们再一个中断或软中断中，我们什么也不做。
     * 一旦我么从中断或软中断返回，我们将实际运行软中断
     * 
     * 否则唤醒软中断守护进程，可以保证软中断尽快的
     * 被处理
	 * 不在中断环境中，那么将不会有一个预期执行软中断的检查点，所以唤醒软中断
	 * 处理线程来尽快为软中断服务
	 */
	if (!in_interrupt())
		wakeup_softirqd();
}

EXPORT_SYMBOL(raise_softirq_irqoff);

void fastcall raise_softirq(unsigned int nr)
{
	unsigned long flags;

    //禁用中断，防止干扰local_softirq_pending()的操作
	local_irq_save(flags);
	raise_softirq_irqoff(nr);
	local_irq_restore(flags);
}

/**直接设置回调与数据（不加锁？）*/
void open_softirq(int nr, void (*action)(struct softirq_action*), void *data)
{
	softirq_vec[nr].data = data;
	softirq_vec[nr].action = action;
}

EXPORT_SYMBOL(open_softirq);

/* Tasklets */
struct tasklet_head
{
	struct tasklet_struct *list;
};

/* Some compilers disobey section attribute on statics when not
   initialized -- RR */
//第二优先级
static DEFINE_PER_CPU(struct tasklet_head, tasklet_vec) = { NULL };
//第一优先级
static DEFINE_PER_CPU(struct tasklet_head, tasklet_hi_vec) = { NULL };

/**调度tasklet*/
void fastcall __tasklet_schedule(struct tasklet_struct *t)
{
	unsigned long flags;

	local_irq_save(flags);
    //插入到本地CPU对应的tasklet_vec链表头位置
	t->next = __get_cpu_var(tasklet_vec).list;
	__get_cpu_var(tasklet_vec).list = t;
    //抛出对应的软中断
	raise_softirq_irqoff(TASKLET_SOFTIRQ);
	local_irq_restore(flags);
}

EXPORT_SYMBOL(__tasklet_schedule);

void fastcall __tasklet_hi_schedule(struct tasklet_struct *t)
{
	unsigned long flags;

	local_irq_save(flags);
	t->next = __get_cpu_var(tasklet_hi_vec).list;
	__get_cpu_var(tasklet_hi_vec).list = t;
	raise_softirq_irqoff(HI_SOFTIRQ);
	local_irq_restore(flags);
}

EXPORT_SYMBOL(__tasklet_hi_schedule);

/**
 * tasklet入口函数，开中断下运行
 */
static void tasklet_action(struct softirq_action *a)
{
	struct tasklet_struct *list;

    /*
	 * 禁用本地中断，防止与中断中调用的
	 * tasklet_schedule()/tasklet_hi_schedule() 产生竞争
	 * 请用将链表保存在局部，然后清空原来的链表。
	 */
	local_irq_disable();
	list = __get_cpu_var(tasklet_vec).list;
	__get_cpu_var(tasklet_vec).list = NULL;
	local_irq_enable();

	while (list) {
		struct tasklet_struct *t = list;

		list = list->next;

        /* 加锁后回调函数，保证 不会在不同的CPU上同时被运行 */
		if (tasklet_trylock(t)) {
            // 成功置位TASKLET_STATE_RUN
			if (!atomic_read(&t->count)) {
                // 没有被禁用
				if (!test_and_clear_bit(TASKLET_STATE_SCHED, &t->state))
					BUG();
                /* 清除TASKLET_STATE_SCHED，用户可能立马在其他CPU上调度并运行。
				 * 然后运行，回调函数中，该tasklet仍然可以被 tasklet_schedule()
				 * 并在同一个CPU上运行
				 */
				t->func(t->data);
				tasklet_unlock(t);
				continue;
			}
			tasklet_unlock(t);
		}

        // 不能锁定，则再次插入到以前的本地CPU链表头部，并激活此软中断
		local_irq_disable();
		t->next = __get_cpu_var(tasklet_vec).list;
		__get_cpu_var(tasklet_vec).list = t;
		__raise_softirq_irqoff(TASKLET_SOFTIRQ);
		local_irq_enable();
	}
}

/**tasklet_hi入口函数*/
static void tasklet_hi_action(struct softirq_action *a)
{
	struct tasklet_struct *list;

	local_irq_disable();
	list = __get_cpu_var(tasklet_hi_vec).list;
	__get_cpu_var(tasklet_hi_vec).list = NULL;
	local_irq_enable();

	while (list) {
		struct tasklet_struct *t = list;

		list = list->next;

		if (tasklet_trylock(t)) {
			if (!atomic_read(&t->count)) {
				if (!test_and_clear_bit(TASKLET_STATE_SCHED, &t->state))
					BUG();
				t->func(t->data);
				tasklet_unlock(t);
				continue;
			}
			tasklet_unlock(t);
		}

		local_irq_disable();
		t->next = __get_cpu_var(tasklet_hi_vec).list;
		__get_cpu_var(tasklet_hi_vec).list = t;
		__raise_softirq_irqoff(HI_SOFTIRQ);
		local_irq_enable();
	}
}


void tasklet_init(struct tasklet_struct *t,
		  void (*func)(unsigned long), unsigned long data)
{
	t->next = NULL;
	t->state = 0;
	t->func = func;
	t->data = data;
	atomic_set(&t->count, 0);
}

EXPORT_SYMBOL(tasklet_init);

void tasklet_kill(struct tasklet_struct *t)
{
	if (in_interrupt())
		printk("Attempt to kill tasklet from interrupt\n");

	while (test_and_set_bit(TASKLET_STATE_SCHED, &t->state)) {
		do
			yield();
		while (test_bit(TASKLET_STATE_SCHED, &t->state));
	}
	tasklet_unlock_wait(t);
	clear_bit(TASKLET_STATE_SCHED, &t->state);
}

EXPORT_SYMBOL(tasklet_kill);

void __init softirq_init(void)
{
	open_softirq(TASKLET_SOFTIRQ, tasklet_action, NULL);
	open_softirq(HI_SOFTIRQ, tasklet_hi_action, NULL);
}

/**在各自的CPU上运行*/
static int __ksoftirqd(void * cpuid)
{
	/*最低优先级运行*/
	set_user_nice(current, 19);
	current->flags |= PF_NOFREEZE;

	set_current_state(TASK_INTERRUPTIBLE);

	while (!kthread_should_stop()) {
		if (!local_softirq_pending())
			schedule();

		__set_current_state(TASK_RUNNING);

		while (local_softirq_pending()) {
			/* Preempt disable stops cpu going offline.
			 * If already offline, we'll be on wrong CPU:
			 * don't process
             * 抢占禁用停止CPU离线。（离线前的线程全部转移到可用CPU？）
             * 如果已经离线，我们将在一个错误的CPU上，不处理软中断，退出循环*/
			preempt_disable();
			if (cpu_is_offline((long)cpuid))
				goto wait_to_die;
            //可能运行在一个特殊的上下文中（有自己独有的栈）
			do_softirq();
			preempt_enable();
			cond_resched();
		}

		set_current_state(TASK_INTERRUPTIBLE);
	}
	__set_current_state(TASK_RUNNING);
	return 0;

wait_to_die:
	preempt_enable();
	/* Wait for kthread_stop */
	set_current_state(TASK_INTERRUPTIBLE);
	while (!kthread_should_stop()) {
		schedule();
		set_current_state(TASK_INTERRUPTIBLE);
	}
	__set_current_state(TASK_RUNNING);
	return 0;
}

#ifdef CONFIG_HOTPLUG_CPU
/*
 * tasklet_kill_immediate is called to remove a tasklet which can already be
 * scheduled for execution on @cpu.
 *
 * Unlike tasklet_kill, this function removes the tasklet
 * _immediately_, even if the tasklet is in TASKLET_STATE_SCHED state.
 *
 * When this function is called, @cpu must be in the CPU_DEAD state.
 */
void tasklet_kill_immediate(struct tasklet_struct *t, unsigned int cpu)
{
	struct tasklet_struct **i;

	BUG_ON(cpu_online(cpu));
	BUG_ON(test_bit(TASKLET_STATE_RUN, &t->state));

	if (!test_bit(TASKLET_STATE_SCHED, &t->state))
		return;

	/* CPU is dead, so no lock needed. */
	for (i = &per_cpu(tasklet_vec, cpu).list; *i; i = &(*i)->next) {
		if (*i == t) {
			*i = t->next;
			return;
		}
	}
	BUG();
}

static void takeover_tasklets(unsigned int cpu)
{
	struct tasklet_struct **i;

	/* CPU is dead, so no lock needed. */
	local_irq_disable();

	/* Find end, append list for that CPU. */
	for (i = &__get_cpu_var(tasklet_vec).list; *i; i = &(*i)->next);
	*i = per_cpu(tasklet_vec, cpu).list;
	per_cpu(tasklet_vec, cpu).list = NULL;
	raise_softirq_irqoff(TASKLET_SOFTIRQ);

	for (i = &__get_cpu_var(tasklet_hi_vec).list; *i; i = &(*i)->next);
	*i = per_cpu(tasklet_hi_vec, cpu).list;
	per_cpu(tasklet_hi_vec, cpu).list = NULL;
	raise_softirq_irqoff(HI_SOFTIRQ);

	local_irq_enable();
}
#endif /* CONFIG_HOTPLUG_CPU */

static int __devinit softirq_cpu_callback(struct notifier_block *nfb,
				  unsigned long action,
				  void *hcpu)
{
	int hotcpu = (unsigned long)hcpu;
	struct task_struct *p;

	switch (action) {
	case CPU_UP_PREPARE:
		BUG_ON(per_cpu(tasklet_vec, hotcpu).list);
		BUG_ON(per_cpu(tasklet_hi_vec, hotcpu).list);
		p = kthread_create(__ksoftirqd, hcpu, "ksoftirqd/%d", hotcpu);
		if (IS_ERR(p)) {
			printk("ksoftirqd for %i failed\n", hotcpu);
			return NOTIFY_BAD;
		}
		kthread_bind(p, hotcpu);
  		per_cpu(ksoftirqd, hotcpu) = p;
 		break;
	case CPU_ONLINE:
		wake_up_process(per_cpu(ksoftirqd, hotcpu));
		break;
#ifdef CONFIG_HOTPLUG_CPU
	case CPU_UP_CANCELED:
		/* Unbind so it can run.  Fall thru. */
		kthread_bind(per_cpu(ksoftirqd, hotcpu), smp_processor_id());
	case CPU_DEAD:
		p = per_cpu(ksoftirqd, hotcpu);
		per_cpu(ksoftirqd, hotcpu) = NULL;
		kthread_stop(p);
		takeover_tasklets(hotcpu);
		break;
#endif /* CONFIG_HOTPLUG_CPU */
 	}
	return NOTIFY_OK;
}

static struct notifier_block __devinitdata cpu_nfb = {
	.notifier_call = softirq_cpu_callback
};

__init int spawn_ksoftirqd(void)
{
	void *cpu = (void *)(long)smp_processor_id();
	cpu_callback(&cpu_nfb, CPU_UP_PREPARE, cpu);
	cpu_callback(&cpu_nfb, CPU_ONLINE, cpu);
	register_cpu_notifier(&cpu_nfb);
	return 0;
}
