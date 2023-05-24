/*
 * High memory handling common code and variables.
 *
 * (C) 1999 Andrea Arcangeli, SuSE GmbH, andrea@suse.de
 *          Gerhard Wichert, Siemens AG, Gerhard.Wichert@pdb.siemens.de
 *
 *
 * Redesigned the x86 32-bit VM architecture to deal with
 * 64-bit physical space. With current x86 CPUs this
 * means up to 64 Gigabytes physical RAM.
 *
 * Rewrote high memory support to move the page cache into
 * high memory. Implemented permanent (schedulable) kmaps
 * based on Linus' idea.
 *
 * Copyright (C) 1999 Ingo Molnar <mingo@redhat.com>
 */

#include <linux/mm.h>
#include <linux/module.h>
#include <linux/swap.h>
#include <linux/bio.h>
#include <linux/pagemap.h>
#include <linux/mempool.h>
#include <linux/blkdev.h>
#include <linux/init.h>
#include <linux/hash.h>
#include <linux/highmem.h>
#include <asm/tlbflush.h>

static mempool_t *page_pool, *isa_page_pool;

static void *page_pool_alloc(int gfp_mask, void *data)
{
	int gfp = gfp_mask | (int) (long) data;

	return alloc_page(gfp);
}

static void page_pool_free(void *page, void *data)
{
	__free_page(page);
}

/*
 * Virtual_count is not a pure "count".
 *  0 means that it is not mapped, and has not been mapped
 *    since a TLB flush - it is usable.
 *  1 means that there are no users, but it has been mapped
 *    since the last TLB flush - so we can't use it.
 *  n means that there are (n-1) current users of it.
 */
#ifdef CONFIG_HIGHMEM
/*
 * pkmap_count[x] =
 * 1. =0 没有映射，可以立即使用
 * 2. =1 已被映射，关联的TLB还未被刷新，所以不能立即使用
 * 1. >1 已被映射，且有一个或多个使用者
 * 该数组相当对应着映射的pte数组的起始
 *  引用数组 与 PTE 页表页中的 pte 项 形成一一映射，而PTE 页表对应一个 固定的地址，
 *  该地址就是永久映射的起始地址，32位为1024个。
 *                   pkmap_page_table
 *   pkmap_count[1024]  PTE[1024]     all of pages wasn't non-serial
 *        +------+       +-----+       +------+
 *        | refs |------>| pte |------>| page |
 *        +------+       +-----+       +------+
 *        | refs |------>| pte |------>| page |
 *        +------+       +-----+       +------+
 *        | refs |------>| pte |------>| page |
 *        +------+       +-----+       +------+
 *        | refs |------>| pte |------>| page |
 *        +------+       +-----+       +------+
 *        | refs |------>| pte |------>| page |
 *        +------+       +-----+       +------+
 *        | .... |------>| ... |------>| .... |
 *        +------+       +-----+       +------+
 */
static int pkmap_count[LAST_PKMAP];/**< 对LAST_PKMAP个永久映射页框的计数*/
static unsigned int last_pkmap_nr;/**< 上一次对pkmap_count[]搜索的下标*/
static  __cacheline_aligned_in_smp DEFINE_SPINLOCK(kmap_lock);

pte_t * pkmap_page_table; /**<高端永久映射所使用的页表项起始地址，
	一共LAST_PKMAP(1024)个，一个完整的PTE页表页所包含的pte项*/

static DECLARE_WAIT_QUEUE_HEAD(pkmap_map_wait);
/**
 * 对计数为1的页框进行tlb刷新，并将计数重置为0（可用）
 */
static void flush_all_zero_pkmaps(void)
{
	int i;

	flush_cache_kmaps();

	for (i = 0; i < LAST_PKMAP; i++) {
		struct page *page;

		/*
		 * zero means we don't have anything to do,
		 * >1 means that it is still in use. Only
		 * a count of 1 means that it is free but
		 * needs to be unmapped
		 */
		if (pkmap_count[i] != 1)
			continue;
		pkmap_count[i] = 0;

		/* sanity check */
		if (pte_none(pkmap_page_table[i]))
			BUG();

		/*
		 * Don't need an atomic fetch-and-clear op here;
		 * no-one has the page mapped, and cannot get at
		 * its virtual address (and hence PTE) without first
		 * getting the kmap_lock (which is held here).
		 * So no dangers, even with speculative execution.
		 */
        //解除映射
		page = pte_page(pkmap_page_table[i]);
		pte_clear(&pkmap_page_table[i]);
        //删除hash
		set_page_address(page, NULL);
	}
	flush_tlb_kernel_range(PKMAP_ADDR(0), PKMAP_ADDR(LAST_PKMAP));
}

/**
 * 为指定页分配一个新的高端虚地址
 */
static inline unsigned long map_new_virtual(struct page *page)
{
	unsigned long vaddr;
	int count;

start:
	count = LAST_PKMAP;
	/* Find an empty entry */
	for (;;) {
		last_pkmap_nr = (last_pkmap_nr + 1) & LAST_PKMAP_MASK;
		if (!last_pkmap_nr) {
			/*已循环遍历了pkmap_count[]一次*/
            //一次性刷新TLB，重用 所有 count = 1的等待刷新TLB的项
			flush_all_zero_pkmaps();
			count = LAST_PKMAP;
		}
		if (!pkmap_count[last_pkmap_nr])
			break;	/* 找到可用项 Found a usable entry */
		if (--count)
			continue;

		/*
		 * Sleep for somebody else to unmap their entries
		 * 遍历完所有的计数未找到可用永久映射的页，则等待其他进程释放一个永久映射的页
		 */
		{
			DECLARE_WAITQUEUE(wait, current);

            //不受信号影响，等待一次唤醒
			__set_current_state(TASK_UNINTERRUPTIBLE);
			add_wait_queue(&pkmap_map_wait, &wait);
			spin_unlock(&kmap_lock);
			schedule();
			/*必须在加锁之前移除，否则kunmap_high() 会有无效唤醒？*/
			remove_wait_queue(&pkmap_map_wait, &wait);
			spin_lock(&kmap_lock);

			/* 
			 * Somebody else might have mapped it while we slept
			 * 其他进程已经对该页框进行了映射，则返回其永久映射的虚拟地址
			 */
			if ((vaddr = (unsigned long)page_address(page)))
				return vaddr;

			/* Re-start */
			goto start;
		}
	}
    
    //将索引转换为虚拟地址，然后设置pte
	vaddr = PKMAP_ADDR(last_pkmap_nr);
	set_pte(&(pkmap_page_table[last_pkmap_nr]), mk_pte(page, kmap_prot));

	pkmap_count[last_pkmap_nr] = 1; /*该计数可以理解为页表的引用*/
    //将page => vaddr 形成的键值对 存放page_address_map中，再插入hash中
	set_page_address(page, (void *)vaddr);

	return vaddr;
}

void fastcall *kmap_high(struct page *page)
{
	unsigned long vaddr;

	/*
	 * For highmem pages, we can't trust "virtual" until
	 * after we have the lock.
	 *
	 * We cannot call this from interrupts, as it may block
	 * 1. 查看是否需要直接映射页，如果是则直接返回
	 * 2. 否则分配一个虚地址，然后递增虚地址对应的引用计数
	 */
	spin_lock(&kmap_lock);
	vaddr = (unsigned long)page_address(page);
	if (!vaddr)
		vaddr = map_new_virtual(page);
    //使用者递增
	pkmap_count[PKMAP_NR(vaddr)]++;
	/*不可能小于2，因为地址被分配时，对应的TLB所占用一个引用*/
	BUG_ON(pkmap_count[PKMAP_NR(vaddr)] < 2);
	spin_unlock(&kmap_lock);
	return (void*) vaddr;
}

EXPORT_SYMBOL(kmap_high);

void fastcall kunmap_high(struct page *page)
{
	unsigned long vaddr;
	int need_wakeup;
	
	/*该锁的存在使同一页不会同时被映射两次*/
	spin_lock(&kmap_lock);
	vaddr = (unsigned long)page_address(page);
	if (!vaddr)
		BUG();
	/*虚地址转换对应的引用计数数组下标*/

	/*
	 * A count must never go down to zero
	 * without a TLB flush!
	 */
	need_wakeup = 0;
	switch (--pkmap_count[PKMAP_NR(vaddr)]) {
	case 0:
			/*解除引用后不可能为0，因为解除映射路径不会刷新TLB，而TLB占用一个引用计数*/
		BUG();
	case 1:
            /*页的使用者为0，但是没有解除映射，TLB还有一个引用，等待刷新递减引用计数*/
		/*
		 * Avoid an unnecessary wake_up() function call.
		 * The common case is pkmap_count[] == 1, but
		 * no waiters.
		 * The tasks queued in the wait-queue are guarded
		 * by both the lock in the wait-queue-head and by
		 * the kmap_lock.  As the kmap_lock is held here,
		 * no need for the wait-queue-head's lock.  Simply
		 * test if the queue is empty.
		 * 该页没有任何其他进程映射，则可以归还计数器，那么就可以唤醒
		 * 一个可能等待映射的进程，当所有的槽位都被引用（包括TLB的引用）时会发生。
		 * 计数器变为1的映射暂时还不能立即被使用，必须调用flush_all_zero_pkmaps()
		 * 进行真正的虚拟地址与页框的映射解除，并刷新TLB
		 */
		need_wakeup = waitqueue_active(&pkmap_map_wait);
	}
	spin_unlock(&kmap_lock);

	/* do wake-up, if needed, race-free outside of the spin lock */
	if (need_wakeup)
        //唤醒等待映射的路径，让他解除映射，再次利用这个虚拟地址
		wake_up(&pkmap_map_wait);
}

EXPORT_SYMBOL(kunmap_high);

#define POOL_SIZE	64

static __init int init_emergency_pool(void)
{
	struct sysinfo i;
	si_meminfo(&i);
	si_swapinfo(&i);
        
	if (!i.totalhigh)
		return 0;

	page_pool = mempool_create(POOL_SIZE,
		page_pool_alloc, page_pool_free, NULL);
	if (!page_pool)
		BUG();
	printk("highmem bounce pool size: %d pages\n", POOL_SIZE);

	return 0;
}

__initcall(init_emergency_pool);

/*
 * highmem version, map in to vec
 */
static void bounce_copy_vec(struct bio_vec *to, unsigned char *vfrom)
{
	unsigned long flags;
	unsigned char *vto;

	local_irq_save(flags);
	vto = kmap_atomic(to->bv_page, KM_BOUNCE_READ);
	memcpy(vto + to->bv_offset, vfrom, to->bv_len);
	kunmap_atomic(vto, KM_BOUNCE_READ);
	local_irq_restore(flags);
}

#else /* CONFIG_HIGHMEM */

#define bounce_copy_vec(to, vfrom)	\
	memcpy(page_address((to)->bv_page) + (to)->bv_offset, vfrom, (to)->bv_len)

#endif

#define ISA_POOL_SIZE	16

/*
 * gets called "every" time someone init's a queue with BLK_BOUNCE_ISA
 * as the max address, so check if the pool has already been created.
 */
int init_emergency_isa_pool(void)
{
	if (isa_page_pool)
		return 0;

	isa_page_pool = mempool_create(ISA_POOL_SIZE, page_pool_alloc, page_pool_free, (void *) __GFP_DMA);
	if (!isa_page_pool)
		BUG();

	printk("isa bounce pool size: %d pages\n", ISA_POOL_SIZE);
	return 0;
}

/*
 * Simple bounce buffer support for highmem pages. Depending on the
 * queue gfp mask set, *to may or may not be a highmem page. kmap it
 * always, it will do the Right Thing
 */
static void copy_to_high_bio_irq(struct bio *to, struct bio *from)
{
	unsigned char *vfrom;
	struct bio_vec *tovec, *fromvec;
	int i;

	__bio_for_each_segment(tovec, to, i, 0) {
		fromvec = from->bi_io_vec + i;

		/*
		 * not bounced
		 */
		if (tovec->bv_page == fromvec->bv_page)
			continue;

		/*
		 * fromvec->bv_offset and fromvec->bv_len might have been
		 * modified by the block layer, so use the original copy,
		 * bounce_copy_vec already uses tovec->bv_len
		 */
		vfrom = page_address(fromvec->bv_page) + tovec->bv_offset;

		flush_dcache_page(tovec->bv_page);
		bounce_copy_vec(tovec, vfrom);
	}
}

static void bounce_end_io(struct bio *bio, mempool_t *pool, int err)
{
	struct bio *bio_orig = bio->bi_private;
	struct bio_vec *bvec, *org_vec;
	int i;

	if (test_bit(BIO_EOPNOTSUPP, &bio->bi_flags))
		set_bit(BIO_EOPNOTSUPP, &bio_orig->bi_flags);

	/*
	 * free up bounce indirect pages used
	 */
	__bio_for_each_segment(bvec, bio, i, 0) {
		org_vec = bio_orig->bi_io_vec + i;
		if (bvec->bv_page == org_vec->bv_page)
			continue;

		mempool_free(bvec->bv_page, pool);	
	}

	bio_endio(bio_orig, bio_orig->bi_size, err);
	bio_put(bio);
}

static int bounce_end_io_write(struct bio *bio, unsigned int bytes_done,int err)
{
	if (bio->bi_size)
		return 1;

	bounce_end_io(bio, page_pool, err);
	return 0;
}

static int bounce_end_io_write_isa(struct bio *bio, unsigned int bytes_done, int err)
{
	if (bio->bi_size)
		return 1;

	bounce_end_io(bio, isa_page_pool, err);
	return 0;
}

static void __bounce_end_io_read(struct bio *bio, mempool_t *pool, int err)
{
	struct bio *bio_orig = bio->bi_private;

	if (test_bit(BIO_UPTODATE, &bio->bi_flags))
		copy_to_high_bio_irq(bio_orig, bio);

	bounce_end_io(bio, pool, err);
}

static int bounce_end_io_read(struct bio *bio, unsigned int bytes_done, int err)
{
	if (bio->bi_size)
		return 1;

	__bounce_end_io_read(bio, page_pool, err);
	return 0;
}

static int bounce_end_io_read_isa(struct bio *bio, unsigned int bytes_done, int err)
{
	if (bio->bi_size)
		return 1;

	__bounce_end_io_read(bio, isa_page_pool, err);
	return 0;
}

static void __blk_queue_bounce(request_queue_t *q, struct bio **bio_orig,
			mempool_t *pool)
{
	struct page *page;
	struct bio *bio = NULL;
	int i, rw = bio_data_dir(*bio_orig);
	struct bio_vec *to, *from;

    /*遍历原bio，找到高端内存的段，然后分配一个低端页将原段的高端页复制，存入新的bio对应的段中*/
	bio_for_each_segment(from, *bio_orig, i) {
		page = from->bv_page;

		/*
		 * is destination page below bounce pfn?
         * 段中的页号小于回弹页号
		 */
		if (page_to_pfn(page) < q->bounce_pfn)
			continue;

		/*
		 * irk, bounce it
         * 段中的页号大于回弹页号
		 */
		if (!bio)
			bio = bio_alloc(GFP_NOIO, (*bio_orig)->bi_vcnt);

		to = bio->bi_io_vec + i;

		to->bv_page = mempool_alloc(pool, q->bounce_gfp);
		to->bv_len = from->bv_len;
		to->bv_offset = from->bv_offset;

		if (rw == WRITE) {
			char *vto, *vfrom;

			flush_dcache_page(from->bv_page);
			vto = page_address(to->bv_page) + to->bv_offset;
			vfrom = kmap(from->bv_page) + from->bv_offset;
			memcpy(vto, vfrom, to->bv_len);
			kunmap(from->bv_page);
		}
	}

	/*
	 * no pages bounced
	 */
	if (!bio)
		return;

	/*
	 * at least one page was bounced, fill in possible non-highmem
	 * pages
     * 将原bio中非高端页的段直接存入新的bio对应的段中
	 */
	__bio_for_each_segment(from, *bio_orig, i, 0) {
		to = bio_iovec_idx(bio, i);
		if (!to->bv_page) {
			to->bv_page = from->bv_page;
			to->bv_len = from->bv_len;
			to->bv_offset = from->bv_offset;
		}
	}

	bio->bi_bdev = (*bio_orig)->bi_bdev;
	bio->bi_flags |= (1 << BIO_BOUNCED);
	bio->bi_sector = (*bio_orig)->bi_sector;
	bio->bi_rw = (*bio_orig)->bi_rw;

	bio->bi_vcnt = (*bio_orig)->bi_vcnt;
	bio->bi_idx = (*bio_orig)->bi_idx;
	bio->bi_size = (*bio_orig)->bi_size;

	if (pool == page_pool) {
		bio->bi_end_io = bounce_end_io_write;
		if (rw == READ)
			bio->bi_end_io = bounce_end_io_read;
	} else {
		bio->bi_end_io = bounce_end_io_write_isa;
		if (rw == READ)
			bio->bi_end_io = bounce_end_io_read_isa;
	}

	bio->bi_private = *bio_orig;
	*bio_orig = bio;
}

/**
 * 创建一个回弹缓冲区
 */
void blk_queue_bounce(request_queue_t *q, struct bio **bio_orig)
{
	mempool_t *pool;

	/*
	 * for non-isa bounce case, just check if the bounce pfn is equal
	 * to or bigger than the highest pfn in the system -- in that case,
	 * don't waste time iterating over bio segments
	 */
	if (!(q->bounce_gfp & GFP_DMA)) {
		if (q->bounce_pfn >= blk_max_pfn)
			return;
		pool = page_pool;
	} else {
		BUG_ON(!isa_page_pool);
		pool = isa_page_pool;
	}

	/*
	 * slow path
	 */
	__blk_queue_bounce(q, bio_orig, pool);
}

EXPORT_SYMBOL(blk_queue_bounce);

#if defined(HASHED_PAGE_VIRTUAL)

#define PA_HASH_ORDER	7

/*
 * Describes one page->virtual association
 */
struct page_address_map {
	struct page *page;
	void *virtual;
	struct list_head list;
};

/*
 * page_address_map freelist, allocated from page_address_maps.
 * 资源数量一定，用链表进行管理
 */
static struct list_head page_address_pool;	/**< 永久映射所需数据的池 
                                             * 由page_address_map[].list节点构成
                                             * freelist pool for page_address_map */
static spinlock_t pool_lock;			/**< protects page_address_pool */

/*
 * Hash table bucket
 * 每一个桶可以承载8个页 (8 * 128 = 1024)
 * 主要用于 page_address() 获取 高端内存的地址
 * Key : address of page descriptor, Value : virtual address of mapped high page
 *  page_address_slot[]
 *  +-----------+      +------+---------+------+  +------+---------+------+  +-----+
 *  | lh | lock |      | page | virtual | list |  | page | virtual | list |  | ... |
 *  +-----------+      +------+---------+-^----+  +------+---------+-^----+  +-^---+
 *  | lh | lock |                         |  |                       |  |      |
 *  +-----------+                         |  |                       |  |      |
 *  | lh | lock |-------------------------+  v-----------------------+  +--...-+
 *  +-----------+
 *  |    ...    |
 *  +-----------+
 */
static struct page_address_slot {
	struct list_head lh;			/* List of page_address_maps */
	spinlock_t lock;			/* Protect this bucket's list */
} ____cacheline_aligned_in_smp page_address_htable[1<<PA_HASH_ORDER];

//使用高端内存的页描述符的虚拟地址作为hash
static __always_inline
struct page_address_slot *page_slot(struct page *page)
{
	return &page_address_htable[hash_ptr(page, PA_HASH_ORDER)];
}

/**得到页对应的虚拟地址，可以应对非直接映射的页*/
void *page_address(struct page *page)
{
	unsigned long flags;
	void *ret;
	struct page_address_slot *pas;
	struct page_address_map *pam;
	
	if (!PageHighMem(page))
        //低端页
		return lowmem_page_address(page);
	
	/*直接使用页描述符的虚地址计算hash*/
	pas = page_slot(page);
	ret = NULL;
	/*
	 * 该锁的存在可以保证高端内存地址的一致性，细粒度的锁加快的查找速度，
	 * 应用路径存储页的描述符，映射一次，使用多次，不存虚地址，因为没有
	 * 虚地址到页描述符的转换
	 */
	spin_lock_irqsave(&pas->lock, flags);
	//遍历bucket，查找相等的页描述符，KEY 为页描述符，VALUE就是虚地址
	list_for_each_entry(pam, &pas->lh, list) {
		if (pam->page == page) {
			ret = pam->virtual;
			break;
		}
	}
	spin_unlock_irqrestore(&pas->lock, flags);
	return ret;
}

EXPORT_SYMBOL(page_address);

void set_page_address(struct page *page, void *virtual)
{
	unsigned long flags;
	struct page_address_slot *pas;
	struct page_address_map *pam;

	BUG_ON(!PageHighMem(page));

	pas = page_slot(page);
	if (virtual) {		/* Add */
		BUG_ON(list_empty(&page_address_pool));

		spin_lock_irqsave(&pool_lock, flags);
        // 从池中取出
        pam = list_first_entry(page_address_pool,
                        struct page_address_map, list);
		list_del(&pam->list);
		spin_unlock_irqrestore(&pool_lock, flags);
		// pam = &page_address_maps[PKMAP_NR((unsigned long)virtual)];
        //设置字段
		pam->page = page;
		pam->virtual = virtual;

        //插入hash表对应bucket的尾部
		spin_lock_irqsave(&pas->lock, flags);
		list_add_tail(&pam->list, &pas->lh);
		spin_unlock_irqrestore(&pas->lock, flags);
	} else {		/* Remove */
		spin_lock_irqsave(&pas->lock, flags);
        //遍历bucket
		list_for_each_entry(pam, &pas->lh, list) {
			if (pam->page == page) {
                //找到节点
                //从hash中删除
				list_del(&pam->list);
				spin_unlock_irqrestore(&pas->lock, flags);

				spin_lock_irqsave(&pool_lock, flags);
                //还回池中
				list_add_tail(&pam->list, &page_address_pool);
				spin_unlock_irqrestore(&pool_lock, flags);


				goto done;
			}
		}
		spin_unlock_irqrestore(&pas->lock, flags);
	}
done:
	return;
}

static struct page_address_map page_address_maps[LAST_PKMAP] /**< LAST_PKMAP个节点
                * 初始化时将这些节点串联起来，放入page_address_pool中
                * 用于表达非连续映射(page == > virtual address)
                */;

/**初始化高端内存管理的数据结构*/
void __init page_address_init(void)
{
	int i;

	INIT_LIST_HEAD(&page_address_pool);
	for (i = 0; i < ARRAY_SIZE(page_address_maps); i++)
		list_add(&page_address_maps[i].list, &page_address_pool);
    //初始化hash表的bucket
	for (i = 0; i < ARRAY_SIZE(page_address_htable); i++) {
		INIT_LIST_HEAD(&page_address_htable[i].lh);
		spin_lock_init(&page_address_htable[i].lock);
	}
	spin_lock_init(&pool_lock);
}

#endif	/* defined(CONFIG_HIGHMEM) && !defined(WANT_PAGE_VIRTUAL) */
