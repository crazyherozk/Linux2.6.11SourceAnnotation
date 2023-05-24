/* interrupt.h */
#ifndef _LINUX_INTERRUPT_H
#define _LINUX_INTERRUPT_H

#include <linux/config.h>
#include <linux/kernel.h>
#include <linux/linkage.h>
#include <linux/bitops.h>
#include <linux/preempt.h>
#include <linux/cpumask.h>
#include <linux/hardirq.h>
#include <asm/atomic.h>
#include <asm/ptrace.h>
#include <asm/system.h>

/*
 * For 2.4.x compatibility, 2.4.x can use
 *
 *	typedef void irqreturn_t;
 *	#define IRQ_NONE
 *	#define IRQ_HANDLED
 *	#define IRQ_RETVAL(x)
 *
 * To mix old-style and new-style irq handler returns.
 *
 * IRQ_NONE means we didn't handle it.
 * IRQ_HANDLED means that we did have a valid interrupt and handled it.
 * IRQ_RETVAL(x) selects on the two depending on x being non-zero (for handled)
 */
typedef int irqreturn_t;

#define IRQ_NONE	(0)//设备没有成功处理该IRQ
#define IRQ_HANDLED	(1)//设备成功处理IRQ
#define IRQ_RETVAL(x)	((x) != 0)

struct irqaction {
	irqreturn_t (*handler)(int irq, void *dev_id, struct pt_regs *regs);/**<中断服务例程*/
	unsigned long flags;/**<描述IRQ和I/O设备之间的关系
                         * 1. SA_INTERRUPT 处理程序必须以禁止中断执行
                         * 2. SA_SHIRQ 设备允许它的IRQ线与其他设备共享
                         * 3. SA_SAMPLE_RANDOM 设备用于随机发生源，用于产生随机数
                         */
	cpumask_t mask;/**<未使用*/
	const char *name;/**<I/O设备名称（/proc/interrupts可以看到）*/
	void *dev_id;/**<设备表示，设备的私有数据*/
	struct irqaction *next;/**<（此ISR）共享此IRQ的下一个中断例程描述*/
	int irq;/**<IRQ线号*/
	struct proc_dir_entry *dir;/**<指向与IRQn相关的/proc/irq/n目录描述符*/
};

extern irqreturn_t no_action(int cpl, void *dev_id, struct pt_regs *regs);
extern int request_irq(unsigned int,
		       irqreturn_t (*handler)(int, void *, struct pt_regs *),
		       unsigned long, const char *, void *);
extern void free_irq(unsigned int, void *);


#ifdef CONFIG_GENERIC_HARDIRQS
//禁用中断线，不等待中断例程结束
extern void disable_irq_nosync(unsigned int irq);
//禁用中断线，等待中断例程结束
extern void disable_irq(unsigned int irq);
//启用中断线
extern void enable_irq(unsigned int irq);
#endif

/*
 * Temporary defines for UP kernels, until all code gets fixed.
 */
#ifndef CONFIG_SMP
static inline void __deprecated cli(void)
{
	local_irq_disable();
}
static inline void __deprecated sti(void)
{
	local_irq_enable();
}
static inline void __deprecated save_flags(unsigned long *x)
{
	local_save_flags(*x);
}
#define save_flags(x) save_flags(&x);
static inline void __deprecated restore_flags(unsigned long x)
{
	local_irq_restore(x);
}

static inline void __deprecated save_and_cli(unsigned long *x)
{
	local_irq_save(*x);
}
#define save_and_cli(x)	save_and_cli(&x)
#endif /* CONFIG_SMP */

//软中断的禁用与开启（延迟函数）
/* SoftIRQ primitives.  */
#define local_bh_disable() \
		do { add_preempt_count(SOFTIRQ_OFFSET); barrier(); } while (0)
#define __local_bh_enable() \
		do { barrier(); sub_preempt_count(SOFTIRQ_OFFSET); } while (0)

extern void local_bh_enable(void);

/* PLEASE, avoid to allocate new softirqs, if you need not _really_ high
   frequency threaded job scheduling. For almost all the purposes
   tasklets are more than enough. F.e. all serial device BHs et
   al. should be converted to tasklets, not to softirqs.
 */

enum
{
	HI_SOFTIRQ=0,/**<最高优先级的tasklet*/
	TIMER_SOFTIRQ,/**<时钟中断相关的tasklet*/
	NET_TX_SOFTIRQ,/**<把数据发送到网卡 @see net_tx_action()*/
	NET_RX_SOFTIRQ,/**<从网卡接收数据 @see net_rx_action()*/
	SCSI_SOFTIRQ,/**<SCSI命令的后台中断处理*/
	TASKLET_SOFTIRQ,/**<处理常规的tasklet*/
    USABLE_SOFTIRQ,/**<可用的起始软中断号*/
};

/* softirq mask and active fields moved to irq_cpustat_t in
 * asm/hardirq.h to get better cache usage.  KAO
 */

struct softirq_action
{
	void	(*action)(struct softirq_action *);/**<回调*/
	void	*data;/**<数据*/
};
/*
 * 软中断的检查点不能太多：
 * 1. local_bh_enable()
 * 2. irq_exit()
 * 3. smp_apic_timer_interrupt() CPU 本地定时器中断
 * 4. smp_call_function_interrupt() 完成时
 * 5. ksoftirqd/n 线程被唤醒时
 */
asmlinkage void do_softirq(void);
extern void open_softirq(int nr, void (*action)(struct softirq_action*), void *data);
extern void softirq_init(void);
//将软终端号对应的位置为1
#define __raise_softirq_irqoff(nr) do { local_softirq_pending() |= 1UL << (nr); } while (0)
extern void FASTCALL(raise_softirq_irqoff(unsigned int nr));
extern void FASTCALL(raise_softirq(unsigned int nr));


/* Tasklets --- multithreaded analogue of BHs.

   Main feature differing them of generic softirqs: tasklet
   is running only on one CPU simultaneously.
   
   主要特性与一般软中断不同：同一类tasklet在同一时刻仅运行在同一个CPU
 
   Main feature differing them of BHs: different tasklets
   may be run simultaneously on different CPUs.

   主要要特性不同于下半部处理：不同的tasklets可以同一时刻在不同的CPU上运行
 
   Properties:
   * If tasklet_schedule() is called, then tasklet is guaranteed
     to be executed on some cpu at least once after this.
   * If the tasklet is already scheduled, but its excecution is still not
     started, it will be executed only once.
   * If this tasklet is already running on another CPU (or schedule is called
     from tasklet itself), it is rescheduled for later.
   * Tasklet is strictly serialized wrt itself, but not
     wrt another tasklets. If client needs some intertask synchronization,
     he makes it with spinlocks.
   
   特性：
   1. 如果tasklet_schedule() 被调用，那么tasklet保证至少在调用之后在某个CPU上运行一次。
   2. 如果tasklet已经被调度，但是还没有开始执行，那他将仅运行一次。
   3. 如果tasklet已经在另一个CPU上运行（或从tasklet本身调用tasklet_schedule()），他
      将被重新调度。
   4. tasklet是严格序列wrt自己的，但是不wrt其他的tasklet。如果用户需要一些进程间的同步，
      他可以用自旋锁做到这点。
 */

struct tasklet_struct
{
	struct tasklet_struct *next;/**<下一个注册的tasklet*/
	unsigned long state;/**<状态*/
	atomic_t count;/**< disable 递归计数器*/
	void (*func)(unsigned long);/**<回调动作*/
	unsigned long data;/**<回调数据*/
};

#define DECLARE_TASKLET(name, func, data) \
struct tasklet_struct name = { NULL, 0, ATOMIC_INIT(0), func, data }

#define DECLARE_TASKLET_DISABLED(name, func, data) \
struct tasklet_struct name = { NULL, 0, ATOMIC_INIT(1), func, data }


enum
{
	TASKLET_STATE_SCHED,	/**< 被挂起（曾经被调度执行），
                             * 也表示在task_(hi_)vec这样的某个CPU链表中，
                             * 运行后就会从链表中删除，并复位该标志 
                             * Tasklet is scheduled for execution 
                             */
	TASKLET_STATE_RUN	/**< 表示正在被执行 Tasklet is running (SMP only) */
};

#ifdef CONFIG_SMP
/**试图锁住tasklet，然后执行任务，返回true表示成功*/
static inline int tasklet_trylock(struct tasklet_struct *t)
{
	return !test_and_set_bit(TASKLET_STATE_RUN, &(t)->state);
}
/**运行完任务后，解锁*/
static inline void tasklet_unlock(struct tasklet_struct *t)
{
	smp_mb__before_clear_bit(); 
	clear_bit(TASKLET_STATE_RUN, &(t)->state);
}

/**等待完成*/
static inline void tasklet_unlock_wait(struct tasklet_struct *t)
{
	while (test_bit(TASKLET_STATE_RUN, &(t)->state)) { barrier(); }
}
#else
/*单处理器，一定可以串行调度 tasklet*/
#define tasklet_trylock(t) 1
#define tasklet_unlock_wait(t) do { } while (0)
#define tasklet_unlock(t) do { } while (0)
#endif

extern void FASTCALL(__tasklet_schedule(struct tasklet_struct *t));

/**调度一个tasklet*/
static inline void tasklet_schedule(struct tasklet_struct *t)
{
	if (!test_and_set_bit(TASKLET_STATE_SCHED, &t->state))
        //没有被调度，则调度（插入链表）
		__tasklet_schedule(t);
}

extern void FASTCALL(__tasklet_hi_schedule(struct tasklet_struct *t));

static inline void tasklet_hi_schedule(struct tasklet_struct *t)
{
	if (!test_and_set_bit(TASKLET_STATE_SCHED, &t->state))
		__tasklet_hi_schedule(t);
}

/**禁用此tasklet，但是不等待完成*/
static inline void tasklet_disable_nosync(struct tasklet_struct *t)
{
	atomic_inc(&t->count);
	smp_mb__after_atomic_inc();
}

/**禁用此tasklet，但是等待完成*/
static inline void tasklet_disable(struct tasklet_struct *t)
{
	tasklet_disable_nosync(t);
	tasklet_unlock_wait(t);
	smp_mb();
}

/**启用tasklet*/
static inline void tasklet_enable(struct tasklet_struct *t)
{
	smp_mb__before_atomic_dec();
	atomic_dec(&t->count);
}

static inline void tasklet_hi_enable(struct tasklet_struct *t)
{
	smp_mb__before_atomic_dec();
	atomic_dec(&t->count);
}

extern void tasklet_kill(struct tasklet_struct *t);
extern void tasklet_kill_immediate(struct tasklet_struct *t, unsigned int cpu);
/**<初始化 tasklet*/
extern void tasklet_init(struct tasklet_struct *t,
			 void (*func)(unsigned long), unsigned long data);

/*
 * Autoprobing for irqs:
 *
 * probe_irq_on() and probe_irq_off() provide robust primitives
 * for accurate IRQ probing during kernel initialization.  They are
 * reasonably simple to use, are not "fooled" by spurious interrupts,
 * and, unlike other attempts at IRQ probing, they do not get hung on
 * stuck interrupts (such as unused PS2 mouse interfaces on ASUS boards).
 *
 * For reasonably foolproof probing, use them as follows:
 *
 * 1. clear and/or mask the device's internal interrupt.
 * 2. sti();
 * 3. irqs = probe_irq_on();      // "take over" all unassigned idle IRQs
 * 4. enable the device and cause it to trigger an interrupt.
 * 5. wait for the device to interrupt, using non-intrusive polling or a delay.
 * 6. irq = probe_irq_off(irqs);  // get IRQ number, 0=none, negative=multiple
 * 7. service the device to clear its pending interrupt.
 * 8. loop again if paranoia is required.
 *
 * probe_irq_on() returns a mask of allocated irq's.
 *
 * probe_irq_off() takes the mask as a parameter,
 * and returns the irq number which occurred,
 * or zero if none occurred, or a negative irq number
 * if more than one irq occurred.
 */

#if defined(CONFIG_GENERIC_HARDIRQS) && !defined(CONFIG_GENERIC_IRQ_PROBE) 
static inline unsigned long probe_irq_on(void)
{
	return 0;
}
static inline int probe_irq_off(unsigned long val)
{
	return 0;
}
static inline unsigned int probe_irq_mask(unsigned long val)
{
	return 0;
}
#else
extern unsigned long probe_irq_on(void);	/* returns 0 on failure */
extern int probe_irq_off(unsigned long);	/* returns 0 or negative on failure */
extern unsigned int probe_irq_mask(unsigned long);	/* returns mask of ISA interrupts */
#endif

#endif
