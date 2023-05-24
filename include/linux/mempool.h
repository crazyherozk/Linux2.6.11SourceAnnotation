/*
 * memory buffer pool support
 */
#ifndef _LINUX_MEMPOOL_H
#define _LINUX_MEMPOOL_H

#include <linux/wait.h>
/*
 * 1. 内存池提供一种分配和存储框架
 * 2. 使用自己设定的回调来释放和分配内存
 * 3. 池中预先存储固定数目的对象，除非主动扩展
 * 4. 优先分配使用外部内存
 * 5. 如果没有可用对象，阻塞等待
 */
typedef void * (mempool_alloc_t)(int gfp_mask, void *pool_data);
typedef void (mempool_free_t)(void *element, void *pool_data);

typedef struct mempool_s {
	spinlock_t lock;
	int min_nr;		/**< 内存池中至少有多少个元素 nr of elements at *elements */
	int curr_nr;		/**< 当前拥有的元素个数，小于min_nr Current nr of elements at *elements */
	void **elements; /**< 内存池中保留元素的指针数组，以栈的方式操作里面的元素*/

	void *pool_data; /**< 操作内存池的私有数据*/
	mempool_alloc_t *alloc; /**< 分配一个元素的方法*/
	mempool_free_t *free;/**< 释放一个元素的方法*/
	wait_queue_head_t wait;/**< 内存池为空时的等待队列*/
} mempool_t;
extern mempool_t * mempool_create(int min_nr, mempool_alloc_t *alloc_fn,
				 mempool_free_t *free_fn, void *pool_data);
extern int mempool_resize(mempool_t *pool, int new_min_nr, int gfp_mask);
extern void mempool_destroy(mempool_t *pool);
extern void * mempool_alloc(mempool_t *pool, int gfp_mask);
extern void mempool_free(void *element, mempool_t *pool);

/*
 * A mempool_alloc_t and mempool_free_t that get the memory from
 * a slab that is passed in through pool_data.
 * 将SLAB作为底层内存源，分配和释放的默认方法
 */
void *mempool_alloc_slab(int gfp_mask, void *pool_data);
void mempool_free_slab(void *element, void *pool_data);

#endif /* _LINUX_MEMPOOL_H */
