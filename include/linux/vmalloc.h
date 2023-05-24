#ifndef _LINUX_VMALLOC_H
#define _LINUX_VMALLOC_H

#include <linux/spinlock.h>
#include <asm/page.h>		/* pgprot_t */

/* bits in vm_struct->flags */
#define VM_IOREMAP	0x00000001	/* ioremap() and friends */
#define VM_ALLOC	0x00000002	/* vmalloc() */
#define VM_MAP		0x00000004	/* vmap()ed pages */
/* bits [20..32] reserved for arch specific ioremap internals */
struct page;
/*
 * |----+----|----+----|...
 * addr   4kb
 *          addr`   4kb
 */
struct vm_struct {
	void			*addr; /**<非连续内存区的第一个内存单元的线性地址*/
	unsigned long		size;/**<内存区的大小（包括4kb的安全区间）*/
	unsigned long		flags;/**<映射的内存区类型*/
	struct page		**pages;/**<组成该内存区的物理页的指针数组*/
	unsigned int		nr_pages;/**<组成该内存区物理页的个数*/
	unsigned long		phys_addr;/**<通常为0，除非映射为一个硬件设备等i/o共享内存*/
	struct vm_struct	*next;/**<下个一个内存区*/
};

/*
 *	Highlevel APIs for driver use
 */
extern void *vmalloc(unsigned long size);
extern void *vmalloc_exec(unsigned long size);
extern void *vmalloc_32(unsigned long size);
extern void *__vmalloc(unsigned long size, int gfp_mask, pgprot_t prot);
extern void vfree(void *addr);

extern void *vmap(struct page **pages, unsigned int count,
			unsigned long flags, pgprot_t prot);
extern void vunmap(void *addr);
 
/*
 *	Lowlevel-APIs (not for driver use!)
 */
//在VMALLOC_START和VMALLOC_END之间查找一个可用的空间段
extern struct vm_struct *get_vm_area(unsigned long size, unsigned long flags);
//在指定区间内查找一个可用空间段
extern struct vm_struct *__get_vm_area(unsigned long size, unsigned long flags,
					unsigned long start, unsigned long end);
extern struct vm_struct *remove_vm_area(void *addr);
extern int map_vm_area(struct vm_struct *area, pgprot_t prot,
			struct page ***pages);
extern void unmap_vm_area(struct vm_struct *area);

/*
 *	Internals.  Dont't use..
 */
extern rwlock_t vmlist_lock;
extern struct vm_struct *vmlist;

#endif /* _LINUX_VMALLOC_H */
