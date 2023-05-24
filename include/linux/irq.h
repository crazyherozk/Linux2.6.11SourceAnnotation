#ifndef __irq_h
#define __irq_h

/*
 * Please do not include this file in generic code.  There is currently
 * no requirement for any architecture to implement anything held
 * within this file.
 *
 * Thanks. --rmk
 */

#include <linux/config.h>

#if !defined(CONFIG_ARCH_S390)

#include <linux/linkage.h>
#include <linux/cache.h>
#include <linux/spinlock.h>
#include <linux/cpumask.h>

#include <asm/irq.h>
#include <asm/ptrace.h>

/*
 * IRQ line status.
 * 1. enter __do_IRQ()
 *  ACK()
 * 2. set IRQ_PENDING
 * 3. check whether if IRQ on IRQ_DISABLE, if true then exit __do_IRQ()
 * 4. set IRQ_INPROGRESS and clear IRQ_PENDING
 * 5. invoke ISR action of this IRQ
 *  END()
 */
#define IRQ_INPROGRESS	1	/* 中断的一个例程正在执行 IRQ handler active - do not enter! */
#define IRQ_DISABLED	2	/* 由一个设备有意的禁用了该中断 IRQ disabled - do not enter! */
#define IRQ_PENDING		4	/* 有未决的中断（已应答PIC，但未调用例程处理） IRQ pending - replay on enable */
#define IRQ_REPLAY		8	/* IRQ被禁用，但前一个出现的IRQ还未应答PIC IRQ has been replayed but not acked yet */
#define IRQ_AUTODETECT	16	/* IRQ正在被用于设备探测 IRQ is being autodetected */
#define IRQ_WAITING		32	/* IRQ正在被用于设备探测，但相应的中断还没有产生 IRQ not yet seen - for autodetection */
// 80x86上没有使用以下的状态
#define IRQ_LEVEL		64	/* IRQ level triggered */
#define IRQ_MASKED		128	/* IRQ masked - shouldn't be seen again */
#define IRQ_PER_CPU		256	/* status如果大于此值，那么是CPU间的中断 IRQ is per CPU */

/*
 * Interrupt controller descriptor. This is all we need
 * to describe about the low-level hardware.
 * @see i8259A_irq_type()
 */
struct hw_interrupt_type {
	const char * typename;
	unsigned int (*startup)(unsigned int irq);/**<启动IRQ线*/
	void (*shutdown)(unsigned int irq);/**<关闭IRQ线*/
	void (*enable)(unsigned int irq);/**<启用IRQ*/
	void (*disable)(unsigned int irq);/**<禁用IRQ*/
	void (*ack)(unsigned int irq);/**<应答IRQ*/
	void (*end)(unsigned int irq);/**<完成IRQ*/
	void (*set_affinity)(unsigned int irq, cpumask_t dest);/**<设置CPU的IRQ亲和力，用特定的CPU处理特定的IRQ*/
};

typedef struct hw_interrupt_type  hw_irq_controller;

/*
 * This is the "IRQ descriptor", which contains various information
 * about the irq, including what kind of hardware handling it has,
 * whether it is disabled etc etc.
 *
 * Pad this out to 32 bytes for cache and indexing reasons.
 */
struct irqaction;
typedef struct irq_desc {
	hw_irq_controller *handler;/**< PIC 对象，服务于IRQ线 @see i8259A_irq_type*/
	void *handler_data;/**<PIC 对象使用的数据 */
	struct irqaction *action;	/**< （主ISR）中断服务例程链表，共享IRQ时链表里有多个元素  IRQ action list */
	unsigned int status;		/**< IRQ的一组状态: IRQ_XXX  IRQ status */
	unsigned int depth;		/**< IRQ被激活为0，被连续禁止不止一次为整数 nested irq disables */
	unsigned int irq_count;		/**< IRQ上发生中断的次数 For detecting broken interrupts */
	unsigned int irqs_unhandled;/**< IRQ上无法处理的中断次数（中断例程不存在，或相关的设备无法识别该中断是否是由自己发出）*/
	spinlock_t lock;
} ____cacheline_aligned irq_desc_t;

extern irq_desc_t irq_desc [NR_IRQS];

#include <asm/hw_irq.h> /* the arch dependent stuff */

/*对指定IRQ安装一个新的中断服务例程*/
extern int setup_irq(unsigned int irq, struct irqaction * new);

#ifdef CONFIG_GENERIC_HARDIRQS
extern cpumask_t irq_affinity[NR_IRQS];
extern int no_irq_affinity;
extern int noirqdebug_setup(char *str);

extern fastcall int handle_IRQ_event(unsigned int irq, struct pt_regs *regs,
				       struct irqaction *action);
extern fastcall unsigned int __do_IRQ(unsigned int irq, struct pt_regs *regs);
extern void note_interrupt(unsigned int irq, irq_desc_t *desc, int action_ret);
extern void report_bad_irq(unsigned int irq, irq_desc_t *desc, int action_ret);
extern int can_request_irq(unsigned int irq, unsigned long irqflags);

extern void init_irq_proc(void);
#endif

extern hw_irq_controller no_irq_type;  /* needed in every arch ? */

#endif

#endif /* __irq_h */
