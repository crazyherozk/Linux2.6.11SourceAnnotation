/*
 *  linux/mm/swapfile.c
 *
 *  Copyright (C) 1991, 1992, 1993, 1994  Linus Torvalds
 *  Swap reorganised 29.12.95, Stephen Tweedie
 */

#include <linux/config.h>
#include <linux/mm.h>
#include <linux/hugetlb.h>
#include <linux/mman.h>
#include <linux/slab.h>
#include <linux/kernel_stat.h>
#include <linux/swap.h>
#include <linux/vmalloc.h>
#include <linux/pagemap.h>
#include <linux/namei.h>
#include <linux/shm.h>
#include <linux/blkdev.h>
#include <linux/writeback.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/rmap.h>
#include <linux/security.h>
#include <linux/acct.h>
#include <linux/backing-dev.h>
#include <linux/syscalls.h>

#include <asm/pgtable.h>
#include <asm/tlbflush.h>
#include <linux/swapops.h>

DEFINE_SPINLOCK(swaplock);
unsigned int nr_swapfiles; /**<指示swap_info[]中包含或已包含所使用交换描述符的最后一个元素的索引*/
long total_swap_pages;
static int swap_overflow;

EXPORT_SYMBOL(total_swap_pages);

static const char Bad_file[] = "Bad swap file entry ";
static const char Unused_file[] = "Unused swap file entry ";
static const char Bad_offset[] = "Bad swap offset entry ";
static const char Unused_offset[] = "Unused swap offset entry ";

struct swap_list_t swap_list = {-1, -1}; /**<交换描述符优先级排序链表*/

struct swap_info_struct swap_info[MAX_SWAPFILES];/**<设置了SWP_USED标志的交换区才可用*/

static DECLARE_MUTEX(swapon_sem);

/*
 * We need this because the bdev->unplug_fn can sleep and we cannot
 * hold swap_list_lock while calling the unplug_fn. And swap_list_lock
 * cannot be turned into a semaphore.
 */
static DECLARE_RWSEM(swap_unplug_sem);

#define SWAPFILE_CLUSTER 256

void swap_unplug_io_fn(struct backing_dev_info *unused_bdi, struct page *page)
{
	swp_entry_t entry;

	down_read(&swap_unplug_sem);
	entry.val = page->private;
	if (PageSwapCache(page)) {
		struct block_device *bdev = swap_info[swp_type(entry)].bdev;
		struct backing_dev_info *bdi;

		/*
		 * If the page is removed from swapcache from under us (with a
		 * racy try_to_unuse/swapoff) we need an additional reference
		 * count to avoid reading garbage from page->private above. If
		 * the WARN_ON triggers during a swapoff it maybe the race
		 * condition and it's harmless. However if it triggers without
		 * swapoff it signals a problem.
		 */
		WARN_ON(page_count(page) <= 1);

		bdi = bdev->bd_inode->i_mapping->backing_dev_info;
		bdi->unplug_io_fn(bdi, page);
	}
	up_read(&swap_unplug_sem);
}

/*找到一个可用的页槽时，更新交换标识符，然后返回*/
static int swap_got_page(struct swap_info_struct *si, unsigned long offset)
{
    /*找到页，更新可用区间*/
    if (offset == si->lowest_bit)
        si->lowest_bit++;
    if (offset == si->highest_bit)
        si->highest_bit--;
    /*区间用完了，复位*/
    if (si->lowest_bit > si->highest_bit) {
        si->lowest_bit = si->max;
        si->highest_bit = 0;
    }
    si->swap_map[offset] = 1;
    si->inuse_pages++;
    nr_swap_pages--;
    si->cluster_next = offset+1;
    return offset;
}

/**查找一个空闲的槽位*/
static inline int scan_swap_map(struct swap_info_struct *si)
{
	unsigned long offset;
	/* 
	 * We try to cluster swap pages by allocating them
	 * sequentially in swap.  Once we've allocated
	 * SWAPFILE_CLUSTER pages this way, however, we resort to
	 * first-free allocation, starting a new cluster.  This
	 * prevents us from scattering swap pages all over the entire
	 * swap partition, so that we reduce overall disk seek times
	 * between swap pages.  -- sct 
	 *
	 * 我们试图聚集交换页，通过在交换区中顺序的分配他们。一旦我们这样分配了256个页，
	 * 我们恢复到第一个空闲的位置，开始新一轮的聚集分配。这防止在整个交换区散乱的交换页，
	 * 这样在交换页期间可以减少整体的磁盘寻道时间。
	 */
    /*
     * ---------|*****-----**-----*|----------
     *    lowest_bit      ^      highest_bit
     *                    |
     *               cluster_next
     */
	if (si->cluster_nr) {
		while (si->cluster_next <= si->highest_bit) {
			offset = si->cluster_next++;
			if (si->swap_map[offset])
				continue;
			si->cluster_nr--;
            return swap_got_page(si, offset);
		}
	}
	si->cluster_nr = SWAPFILE_CLUSTER;

	/* try to find an empty (even not aligned) cluster. */
	offset = si->lowest_bit;
 check_next_cluster:
	if (offset+SWAPFILE_CLUSTER-1 <= si->highest_bit) {
		/*在 lowest_bit ～ highest_next 的范围内查找一个连续的未使用槽位*/
		unsigned long nr;
		for (nr = offset; nr < offset+SWAPFILE_CLUSTER; nr++)
			if (si->swap_map[nr]) {
				offset = nr+1;
				goto check_next_cluster;
			}
		/* We found a completly empty cluster, so start
		 * using it.
		 * 找到一个完整的未用的簇，然后从第一个位置开始使用它。
		 */
        return swap_got_page(si, offset);
	}
	/*如果没有找到连续256个可用的区间，就从可用返回开始查找*/
	/* No luck, so now go finegrined as usual. -Andrea */
	for (offset = si->lowest_bit; offset <= si->highest_bit ; offset++) {
		if (si->swap_map[offset])
			continue;
		/*收缩区间*/
		si->lowest_bit = offset+1;
        return swap_got_page(si, offset);
	}
	/*遍历完记录的可用区间后，任然未找到，复位区间到最大可用*/
	si->lowest_bit = si->max;
	si->highest_bit = 0;
	return 0;
}

/**搜索所有交换区，获取一个槽位，返回这个槽位的标识符（分区索引+分区中槽位索引）*/
swp_entry_t get_swap_page(void)
{
	struct swap_info_struct * p;
	unsigned long offset;
	swp_entry_t entry;
	int type, wrapped = 0;

	entry.val = 0;	/* Out of memory */
	swap_list_lock();
    // 从优先级最大的交换分区开始遍历
	type = swap_list.next;
	if (type < 0)
		goto out;
	if (nr_swap_pages <= 0)
		goto out;

	while (1) {
		p = &swap_info[type];
		if ((p->flags & SWP_ACTIVE) == SWP_ACTIVE) {
			/*锁定活动分区*/
			swap_device_lock(p);
			/*查找可用槽位下标*/
			offset = scan_swap_map(p);
			/*解锁活动分区*/
			swap_device_unlock(p);
			if (likely(offset)) {
				/*找到可用槽位，合成交换项标识符*/
				entry = swp_entry(type,offset);
				
				/*每次都是使用不同的交换分区？更新下一次扫描的索引*/
				type = swap_info[type].next;
				if (type < 0 ||
					p->prio != swap_info[type].prio) {
					/*回绕，或优先级不等*/
						swap_list.next = swap_list.head;
				} else {
					swap_list.next = type;
				}
				goto out;
			}
		}
		type = p->next;
		if (!wrapped) {
			/*第一次循环*/
			if (type < 0 || p->prio != swap_info[type].prio) {
				/*未发现可用槽位，如果发生回绕或优先级不等，则使用第一个最大优先级*/
				type = swap_list.head;
				/*标记非第一次循环*/
				wrapped = 1;
			}
        } else {
			if (type < 0)
				goto out;	/* out of swap space */
			else {
				/*第一次循环，是扫描同等优先级；
                 *第二次循环扫描次优先级，直到链表到达末端*/
			}
        }
	}
out:
	swap_list_unlock();
	return entry;
}

/**将交换项描述符转换成交换分区描述符
 * 加锁
 */
static struct swap_info_struct * swap_info_get(swp_entry_t entry)
{
	struct swap_info_struct * p;
	unsigned long offset, type;

	if (!entry.val)
		goto out;
	type = swp_type(entry);
	if (type >= nr_swapfiles)
		goto bad_nofile;
	p = & swap_info[type];
	if (!(p->flags & SWP_USED))
		goto bad_device;
	offset = swp_offset(entry);
	if (offset >= p->max)
		goto bad_offset;
	if (!p->swap_map[offset])
		goto bad_free;
	
	/*这些锁跨函数成对的出现*/
	swap_list_lock();
	/*调整优先级*/
	if (p->prio > swap_info[swap_list.next].prio)
		swap_list.next = type;
	swap_device_lock(p);
	return p;

bad_free:
	printk(KERN_ERR "swap_free: %s%08lx\n", Unused_offset, entry.val);
	goto out;
bad_offset:
	printk(KERN_ERR "swap_free: %s%08lx\n", Bad_offset, entry.val);
	goto out;
bad_device:
	printk(KERN_ERR "swap_free: %s%08lx\n", Unused_file, entry.val);
	goto out;
bad_nofile:
	printk(KERN_ERR "swap_free: %s%08lx\n", Bad_file, entry.val);
out:
	return NULL;
}	

/**解锁*/
static void swap_info_put(struct swap_info_struct * p)
{
	swap_device_unlock(p);
	swap_list_unlock();
}

/**
 * 释放页槽，即递减引用计数
 */
static int swap_entry_free(struct swap_info_struct *p, unsigned long offset)
{
	int count = p->swap_map[offset];

	if (count < SWAP_MAP_MAX) {
		count--;
		p->swap_map[offset] = count;
		if (!count) {
			/*调整族的可用区间*/
			if (offset < p->lowest_bit)
				p->lowest_bit = offset;
			if (offset > p->highest_bit)
				p->highest_bit = offset;
			nr_swap_pages++;
			p->inuse_pages--;
		}
	}
	return count;
}

/**
 * 释放一个槽位
 * Caller has made sure that the swapdevice corresponding to entry
 * is still around or has not been recycled.
 * 调用方已确保与交换项描述符的一致的交换设备是仍然存在或未被回收。
 */
void swap_free(swp_entry_t entry)
{
	struct swap_info_struct * p;

	p = swap_info_get(entry);
	if (p) {
		swap_entry_free(p, swp_offset(entry));
		swap_info_put(p);
	}
}

/**
 * 检查我们是否是交换页仅有的使用者
 * Check if we're the only user of a swap page,
 * when the page is locked.
 */
static int exclusive_swap_page(struct page *page)
{
	int retval = 0;
	struct swap_info_struct * p;
	swp_entry_t entry;

	entry.val = page->private;
	p = swap_info_get(entry);
	if (p) {
		/* Is the only swap cache user the cache itself? */
		if (p->swap_map[swp_offset(entry)] == 1) {
			/* Recheck the page count with the swapcache lock held.. */
			spin_lock_irq(&swapper_space.tree_lock);
			//仅有交换缓存和调用者引用
			if (page_count(page) == 2)
				retval = 1;
			spin_unlock_irq(&swapper_space.tree_lock);
		}
		swap_info_put(p);
	}
	return retval;
}

/**
 *
 * We can use this swap cache entry directly
 * if there are no other references to it.
 *
 * 如果没有其他对这个页的引用，我们可以直接使用这个页
 *
 * Here "exclusive_swap_page()" does the real
 * work, but we opportunistically check whether
 * we need to get all the locks first..
 */
int can_share_swap_page(struct page *page)
{
	int retval = 0;

	if (!PageLocked(page))
		BUG();
	switch (page_count(page)) {
	case 3:
        /*可能是buffer_head的引用、swap_cache 的引用、自身的引用*/

		/*如果引用为 3，但却不处于磁盘传输，则有其他进程或内核路径使用此页*/
		if (!PagePrivate(page))
			break;
		/* Fallthrough */
	case 2:
        /*如果大于等于 2，但却不处于交换分区中，则有其他进程或内核路劲使用此页*/
		if (!PageSwapCache(page))
			break;

		/*没有其他进程引用交换分区中的页*/
		retval = exclusive_swap_page(page);
		break;
	case 1:
		if (PageReserved(page))
			break;
		retval = 1;
	}
	return retval;
}

/** 
 * 解决如果有其他进程共享这个交换缓存页这种情况。
 * 如果可以释放，则释放，然后返回true。
 * Work out if there are any other processes sharing this
 * swap cache page. Free it if you can. Return success.
 */
int remove_exclusive_swap_page(struct page *page)
{
	int retval;
	struct swap_info_struct * p;
	swp_entry_t entry;

	BUG_ON(PagePrivate(page));
	BUG_ON(!PageLocked(page));

	if (!PageSwapCache(page))
		return 0;//不在交换分区中
	if (PageWriteback(page))
        return 0;//正在被回写
	if (page_count(page) != 2) /* 2: us + cache */
		return 0;//除当前进程和交换缓存，还有其他人引用这个页

	entry.val = page->private;
	p = swap_info_get(entry);
	if (!p)
		return 0;

	/* Is the only swap cache user the cache itself?
	 * 如果仅交换 cache 引用此槽位（除此之外，如果其他进程将数据交换
	 * 在此槽位对应的页、文件或设备之上，引用计数增加1 */
	retval = 0;
	if (p->swap_map[swp_offset(entry)] == 1) {
		/* Recheck the page count with the swapcache lock held.. */
		spin_lock_irq(&swapper_space.tree_lock);
		if ((page_count(page) == 2) && !PageWriteback(page)) {
			__delete_from_swap_cache(page);
			SetPageDirty(page);
			retval = 1;
		}
		spin_unlock_irq(&swapper_space.tree_lock);
	}
	swap_info_put(p);

	if (retval) {
		swap_free(entry);
		page_cache_release(page);// 为高速缓存的引用减少计数
	}

	return retval;
}

/**
 * 像上面一样，释放交换项，但是如果当前进程是交换缓存中的页是最后
 * 一个引用，则页试图释放交换缓存。
 * Free the swap entry like above, but also try to
 * free the page cache entry if it is the last user.
 */
void free_swap_and_cache(swp_entry_t entry)
{
	struct swap_info_struct * p;
	struct page *page = NULL;

	p = swap_info_get(entry);
	if (p) {
		if (swap_entry_free(p, swp_offset(entry)) == 1) {
			spin_lock_irq(&swapper_space.tree_lock);
			page = radix_tree_lookup(&swapper_space.page_tree, entry.val);
			if (page) {
				page_cache_get(page);
				if (TestSetPageLocked(page)) {
					page_cache_release(page);
					// 不能锁住页，正在读出、写入页？
					page = NULL;
				}
			}
			spin_unlock_irq(&swapper_space.tree_lock);
		}
		swap_info_put(p);
	}
	if (page) {
		/*刚开始换入、换出了页*/
		int one_user;

		BUG_ON(PagePrivate(page));
		one_user = (page_count(page) == 2);
		/* Only cache user (+us), or swap space full? Free it!
		 * 仅cache 和当前路径引用此页或 cache 已满，则释放它*/
		if (!PageWriteback(page) && (one_user || vm_swap_full())) {
            // 没有回写，且只有一个引用或交换区的交换项太多了
			delete_from_swap_cache(page);
			SetPageDirty(page);
		}
		unlock_page(page);
        // 释放页到buddy系统中
		page_cache_release(page);
	}
}

/*
 * The swap entry has been read in advance, and we return 1 to indicate
 * that the page has been used or is no longer needed.
 *
 * Always set the resulting pte to be nowrite (the same as COW pages
 * after one process has exited).  We don't know just how many PTEs will
 * share this swap entry, so be cautious and let do_wp_page work out
 * what to do if a write is requested later.
 */
/* vma->vm_mm->page_table_lock is held */
static void
unuse_pte(struct vm_area_struct *vma, unsigned long address, pte_t *dir,
	swp_entry_t entry, struct page *page)
{
	vma->vm_mm->rss++;
	get_page(page);
	set_pte(dir, pte_mkold(mk_pte(page, vma->vm_page_prot)));
	page_add_anon_rmap(page, vma, address);
	swap_free(entry);
	acct_update_integrals();
	update_mem_hiwater();
}

/* vma->vm_mm->page_table_lock is held */
static unsigned long unuse_pmd(struct vm_area_struct *vma, pmd_t *dir,
	unsigned long address, unsigned long end,
	swp_entry_t entry, struct page *page)
{
	pte_t *pte;
	pte_t swp_pte = swp_entry_to_pte(entry);

	if (pmd_none(*dir))
		return 0;
	if (pmd_bad(*dir)) {
		pmd_ERROR(*dir);
		pmd_clear(dir);
		return 0;
	}
	pte = pte_offset_map(dir, address);
	do {
		/*
		 * swapoff spends a _lot_ of time in this loop!
		 * Test inline before going to call unuse_pte.
		 */
		if (unlikely(pte_same(*pte, swp_pte))) {
			unuse_pte(vma, address, pte, entry, page);
			pte_unmap(pte);

			/*
			 * Move the page to the active list so it is not
			 * immediately swapped out again after swapon.
			 */
			activate_page(page);

			/* add 1 since address may be 0 */
			return 1 + address;
		}
		address += PAGE_SIZE;
		pte++;
	} while (address < end);
	pte_unmap(pte - 1);
	return 0;
}

/* vma->vm_mm->page_table_lock is held */
static unsigned long unuse_pud(struct vm_area_struct *vma, pud_t *pud,
        unsigned long address, unsigned long end,
	swp_entry_t entry, struct page *page)
{
	pmd_t *pmd;
	unsigned long next;
	unsigned long foundaddr;

	if (pud_none(*pud))
		return 0;
	if (pud_bad(*pud)) {
		pud_ERROR(*pud);
		pud_clear(pud);
		return 0;
	}
	pmd = pmd_offset(pud, address);
	do {
		next = (address + PMD_SIZE) & PMD_MASK;
		if (next > end || !next)
			next = end;
		foundaddr = unuse_pmd(vma, pmd, address, next, entry, page);
		if (foundaddr)
			return foundaddr;
		address = next;
		pmd++;
	} while (address < end);
	return 0;
}

/* vma->vm_mm->page_table_lock is held */
static unsigned long unuse_pgd(struct vm_area_struct *vma, pgd_t *pgd,
	unsigned long address, unsigned long end,
	swp_entry_t entry, struct page *page)
{
	pud_t *pud;
	unsigned long next;
	unsigned long foundaddr;

	if (pgd_none(*pgd))
		return 0;
	if (pgd_bad(*pgd)) {
		pgd_ERROR(*pgd);
		pgd_clear(pgd);
		return 0;
	}
	pud = pud_offset(pgd, address);
	do {
		next = (address + PUD_SIZE) & PUD_MASK;
		if (next > end || !next)
			next = end;
		foundaddr = unuse_pud(vma, pud, address, next, entry, page);
		if (foundaddr)
			return foundaddr;
		address = next;
		pud++;
	} while (address < end);
	return 0;
}

/* vma->vm_mm->page_table_lock is held */
static unsigned long unuse_vma(struct vm_area_struct *vma,
	swp_entry_t entry, struct page *page)
{
	pgd_t *pgd;
	unsigned long address, next, end;
	unsigned long foundaddr;

	if (page->mapping) {
		address = page_address_in_vma(page, vma);
		if (address == -EFAULT)
			return 0;
		else
			end = address + PAGE_SIZE;
	} else {
		address = vma->vm_start;
		end = vma->vm_end;
	}
	pgd = pgd_offset(vma->vm_mm, address);
	do {
		next = (address + PGDIR_SIZE) & PGDIR_MASK;
		if (next > end || !next)
			next = end;
		foundaddr = unuse_pgd(vma, pgd, address, next, entry, page);
		if (foundaddr)
			return foundaddr;
		address = next;
		pgd++;
	} while (address < end);
	return 0;
}

static int unuse_process(struct mm_struct * mm,
			swp_entry_t entry, struct page* page)
{
	struct vm_area_struct* vma;
	unsigned long foundaddr = 0;

	/*
	 * Go through process' page directory.
	 */
	if (!down_read_trylock(&mm->mmap_sem)) {
		/*
		 * Our reference to the page stops try_to_unmap_one from
		 * unmapping its ptes, so swapoff can make progress.
		 */
		unlock_page(page);
		down_read(&mm->mmap_sem);
		lock_page(page);
	}
	spin_lock(&mm->page_table_lock);
	for (vma = mm->mmap; vma; vma = vma->vm_next) {
		if (vma->anon_vma) {
			foundaddr = unuse_vma(vma, entry, page);
			if (foundaddr)
				break;
		}
	}
	spin_unlock(&mm->page_table_lock);
	up_read(&mm->mmap_sem);
	/*
	 * Currently unuse_process cannot fail, but leave error handling
	 * at call sites for now, since we change it from time to time.
	 */
	return 0;
}

/**
 * 从当前位置扫描swap_map，直到找到下一个仍在用的项的位置。
 * 循环扫描直到到达开始扫描的位置停止，如果没有找到，则返回0.
 * Scan swap_map from current position to next entry still in use.
 * Recycle to start on reaching the end, returning 0 when empty.
 */
static int find_next_to_unuse(struct swap_info_struct *si, int prev)
{
	int max = si->max;
	int i = prev;
	int count;

	/*
	 * No need for swap_device_lock(si) here: we're just looking
	 * for whether an entry is in use, not modifying it; false
	 * hits are okay, and sys_swapoff() has already prevented new
	 * allocations from this area (while holding swap_list_lock()).
	 */
	for (;;) {
		if (++i >= max) {
			/*第一次停止的条件是 `++i >= si->max`*/
			if (!prev) {
				/*已经第二次达到 `++i >= si->max`*/
				i = 0;
				break;
			}
			/*
			 * No entries in use at top of swap_map,
			 * loop back to start and recheck there.
			 */
			/*
			 * 设置第二次停止的最大位置 `prev + 1` 
			 * (为何不是`prev - 1`，是防止`prev - 1`的值是负数）
			 */
			max = prev + 1;
			prev = 0;
			i = 1;
		}
		count = si->swap_map[i];
		if (count && count != SWAP_MAP_BAD)
			break;
	}
	return i;
}

/**
 * @param type 交换区swap_info[]中的索引
 *
 * We completely avoid races by reading each swap page in advance,
 * and then search for the process using it.  All the necessary
 * page table adjustments can then be made atomically.
 * 我们完全避免竞争，通过优先读每个交换页，然后使用它去搜索进程。所有必要的页表
 * 会被原子的调整。
 */
static int try_to_unuse(unsigned int type)
{
	struct swap_info_struct * si = &swap_info[type];
	struct mm_struct *start_mm;
	unsigned short *swap_map;
	unsigned short swcount;
	struct page *page;
	swp_entry_t entry;
	int i = 0;
	int retval = 0;
	int reset_overflow = 0;
	int shmem;

	/*
	 * When searching mms for an entry, a good strategy is to
	 * start at the first mm we freed the previous entry from
	 * (though actually we don't notice whether we or coincidence
	 * freed the entry).  Initialize this start_mm with a hold.
	 *
	 * A simpler strategy would be to start at the last mm we
	 * freed the previous entry from; but that would take less
	 * advantage of mmlist ordering, which clusters forked mms
	 * together, child after parent.  If we race with dup_mmap(), we
	 * prefer to resolve parent before child, lest we miss entries
	 * duplicated after we scanned child: using last mm would invert
	 * that.  Though it's only a serious concern when an overflowed
	 * swap count is reset from SWAP_MAP_MAX, preventing a rescan.
	 *
	 * 当为一个项搜索所有的mm_struct时，一个好的策略是从第一个我们上次释放项的
	 * mm_struct开始（虽然实际我们没有注意到偶然释放的项），持有初始化的start_mm
	 *
	 * 一个简单点的策略是从最后一个我们上次释放的项的mm_struct开始；但是这可能获得
	 * 少的mmlist排序的收益，这些排序是分叉的mm_struct在一起，子进程在父进程后面。
	 * 如果我们和dup_mmap()产生竞争，我们更喜欢在处理子进程前面处理父进程，以免在
	 * 我们扫描子进程后错过项的复制：使用最后一个mm_struct可以反转这个问题。为了防
	 * 止重新扫描，虽然当一个溢出的交换计数从SWAP_MAP_MAX复位时是一个严肃的问题。
	 */
	start_mm = &init_mm;
	atomic_inc(&init_mm.mm_users);

	/*
	 * Keep on scanning until all entries have gone.  Usually,
	 * one pass through swap_map is enough, but not necessarily:
	 * there are races when an instance of an entry might be missed.
	 * 扫描直到所有的项都消失。通常只需要遍历一次swap_map就够了，但是不是必然的：
	 * 当一个项的实例可能消失时，会产生竞争。
	 */
	while ((i = find_next_to_unuse(si, i)) != 0) {
		if (signal_pending(current)) {
			retval = -EINTR;
			break;
		}

		/* 
		 * Get a page for the entry, using the existing swap
		 * cache page if there is one.  Otherwise, get a clean
		 * page and read the swap into it. 
		 * 换入一页，使用存在的交换缓存，如果有的话。否则，获取一张干净的页，
		 * 然后读入交换数据。
		 */
		swap_map = &si->swap_map[i];
		entry = swp_entry(type, i);
		page = read_swap_cache_async(entry, NULL, 0);
		if (!page) {
			/*
			 * Either swap_duplicate() failed because entry
			 * has been freed independently, and will not be
			 * reused since sys_swapoff() already disabled
			 * allocation from here, or alloc_page() failed.
			 *
			 * （无法获取页）无论是因为项已经独自被释放，和自当交换区换出关闭从这里开始分配
			 * 失败导致项无法被重用，而导致swap_duplicate()失败，或者是
			 * alloc_page()失败。
			 */
			if (!*swap_map)
				continue;
			retval = -ENOMEM;
			break;
		}

		/*
		 * Don't hold on to start_mm if it looks like exiting.
		 * 不再持有start_mm，如果看上去它正在退出
		 */
		if (atomic_read(&start_mm->mm_users) == 1) {
			mmput(start_mm);
			start_mm = &init_mm;
			atomic_inc(&init_mm.mm_users);
		}

		/*
		 * Wait for and lock page.  When do_swap_page races with
		 * try_to_unuse, do_swap_page can handle the fault much
		 * faster than try_to_unuse can locate the entry.  This
		 * apparently redundant "wait_on_page_locked" lets try_to_unuse
		 * defer to do_swap_page in such a case - in some tests,
		 * do_swap_page and try_to_unuse repeatedly compete.
		 * 等待，然后锁定页。当do_swap_page()和try_to_unuse()产生竞争时，
		 * 比起try_to_unuse()定位这个项，do_swap_page()能够更快处理缺页异常。
		 * `wait_on_page_locked`明显是多余的，
		 * 在这样的情况和一些测试下，让try_to_unuse()延迟去做do_swap_page()。
		 * do_swap_page 和 try_to_unuse会重复的产生竞争。
		 */
		wait_on_page_locked(page);
		wait_on_page_writeback(page);
		lock_page(page);
		wait_on_page_writeback(page);

		/*
		 * Remove all references to entry.
		 * Whenever we reach init_mm, there's no address space
		 * to search, but use it as a reminder to search shmem.
		 * 移除所有对项的引用
		 * 无论何时我们到达 init_mm，都没有地址空间可以搜索，但是
		 * 为了搜索shmem，可以使用它作为一个提示
		 *
		 */
		shmem = 0;
		swcount = *swap_map;
		if (swcount > 1) {
			if (start_mm == &init_mm)
				/*是否是用于IPC*/
				shmem = shmem_unuse(entry, page);
			else
				/*
				 * 扫描start_mm的所有页表项，替换与这个交换项相等的每个页表项，
				 * 然后设置换入的页
				 */
				retval = unuse_process(start_mm, entry, page);
		}
		/*遍历mm_list，换入其中关联的页项的页*/
		if (*swap_map > 1) {
			/*其他进程可能换入页导致引用减少？*/
			int set_start_mm = (*swap_map >= swcount);
			struct list_head *p = &start_mm->mmlist;
			struct mm_struct *new_start_mm = start_mm;
			struct mm_struct *prev_mm = start_mm;
			struct mm_struct *mm;

			atomic_inc(&start_mm->mm_users);
			atomic_inc(&prev_mm->mm_users);
			spin_lock(&mmlist_lock);
			while (*swap_map > 1 && !retval &&
					(p = p->next) != &start_mm->mmlist) {
				mm = list_entry(p, struct mm_struct, mmlist);
				if (atomic_inc_return(&mm->mm_users) == 1) {
					atomic_dec(&mm->mm_users);
					continue;
				}
				spin_unlock(&mmlist_lock);
				mmput(prev_mm);
				prev_mm = mm;

				cond_resched();

				swcount = *swap_map;
				if (swcount <= 1)
					;
				else if (mm == &init_mm) {
					set_start_mm = 1;
					shmem = shmem_unuse(entry, page);
				} else
					retval = unuse_process(mm, entry, page);
				if (set_start_mm && *swap_map < swcount) {
					mmput(new_start_mm);
					atomic_inc(&mm->mm_users);
					new_start_mm = mm;
					set_start_mm = 0;
				}
				spin_lock(&mmlist_lock);
			}
			spin_unlock(&mmlist_lock);
			mmput(prev_mm);
			mmput(start_mm);
			start_mm = new_start_mm;
		}
		if (retval) {
			unlock_page(page);
			page_cache_release(page);
			break;
		}

		/*
		 * How could swap count reach 0x7fff when the maximum
		 * pid is 0x7fff, and there's no way to repeat a swap
		 * page within an mm (except in shmem, where it's the
		 * shared object which takes the reference count)?
		 * We believe SWAP_MAP_MAX cannot occur in Linux 2.4.
		 *
		 * If that's wrong, then we should worry more about
		 * exit_mmap() and do_munmap() cases described above:
		 * we might be resetting SWAP_MAP_MAX too early here.
		 * We know "Undead"s can happen, they're okay, so don't
		 * report them; but do report if we reset SWAP_MAP_MAX.
		 */
		if (*swap_map == SWAP_MAP_MAX) {
			swap_device_lock(si);
			*swap_map = 1;
			swap_device_unlock(si);
			reset_overflow = 1;
		}

		/*
		 * If a reference remains (rare), we would like to leave
		 * the page in the swap cache; but try_to_unmap could
		 * then re-duplicate the entry once we drop page lock,
		 * so we might loop indefinitely; also, that page could
		 * not be swapped out to other storage meanwhile.  So:
		 * delete from cache even if there's another reference,
		 * after ensuring that the data has been saved to disk -
		 * since if the reference remains (rarer), it will be
		 * read from disk into another page.  Splitting into two
		 * pages would be incorrect if swap supported "shared
		 * private" pages, but they are handled by tmpfs files.
		 *
		 * Note shmem_unuse already deleted a swappage from
		 * the swap cache, unless the move to filepage failed:
		 * in which case it left swappage in cache, lowered its
		 * swap count to pass quickly through the loops above,
		 * and now we must reincrement count to try again later.
		 */
		if ((*swap_map > 1) && PageDirty(page) && PageSwapCache(page)) {
			struct writeback_control wbc = {
				.sync_mode = WB_SYNC_NONE,
			};

			swap_writepage(page, &wbc);
			lock_page(page);
			wait_on_page_writeback(page);
		}
		if (PageSwapCache(page)) {
			if (shmem)
				swap_duplicate(entry);
			else
				delete_from_swap_cache(page);
		}

		/*
		 * So we could skip searching mms once swap count went
		 * to 1, we did not mark any present ptes as dirty: must
		 * mark page dirty so shrink_list will preserve it.
		 */
		SetPageDirty(page);
		unlock_page(page);
		page_cache_release(page);

		/*
		 * Make sure that we aren't completely killing
		 * interactive performance.
		 */
		cond_resched();
	}

	mmput(start_mm);
	if (reset_overflow) {
		printk(KERN_WARNING "swapoff: cleared swap entry overflow\n");
		swap_overflow = 0;
	}
	return retval;
}

/**
 * After a successful try_to_unuse, if no swap is now in use, we know we
 * can empty the mmlist.  swap_list_lock must be held on entry and exit.
 * Note that mmlist_lock nests inside swap_list_lock, and an mm must be
 * added to the mmlist just after page_duplicate - before would be racy.
 */
static void drain_mmlist(void)
{
	struct list_head *p, *next;
	unsigned int i;

	for (i = 0; i < nr_swapfiles; i++)
		if (swap_info[i].inuse_pages)
			return;
	spin_lock(&mmlist_lock);
	list_for_each_safe(p, next, &init_mm.mmlist)
		list_del_init(p);
	spin_unlock(&mmlist_lock);
}

/*
 * Use this swapdev's extent info to locate the (PAGE_SIZE) block which
 * corresponds to page offset `offset'.
 */
sector_t map_swap_page(struct swap_info_struct *sis, pgoff_t offset)
{
	struct swap_extent *se = sis->curr_swap_extent;
	struct swap_extent *start_se = se;

	for ( ; ; ) {
		struct list_head *lh;

		if (se->start_page <= offset &&
				offset < (se->start_page + se->nr_pages)) {
            /* 页坐落在当前区域
             * +---+---+---+---+---+---+---+---+
             * | | | | | | | | | | | | | | | | | sector
             * +---+---+---+---+---+---+---+---+
             * |               |               | page
             * +---+---+---+---+---+---+---+---+
             * |<--- block --->|<--- block --->|
             */
    
			return se->start_block + (offset - se->start_page);
		}
        // 查找下一个
		lh = se->list.prev;
		if (lh == &sis->extent_list)
            // 第一个是哑元，再偏移一个
			lh = lh->prev;
		se = list_entry(lh, struct swap_extent, list);
		sis->curr_swap_extent = se;
        // 找了一圈都没有找到页对应的扇区，视为bug
		BUG_ON(se == start_se);		/* It *must* be present */
	}
}

/**
 * Free all of a swapdev's extent information
 */
static void destroy_swap_extents(struct swap_info_struct *sis)
{
	while (!list_empty(&sis->extent_list)) {
		struct swap_extent *se;

		se = list_entry(sis->extent_list.next,
				struct swap_extent, list);
		list_del(&se->list);
		kfree(se);
	}
	sis->nr_extents = 0;
}

/*
 * Add a block range (and the corresponding page range) into this swapdev's
 * extent list.  The extent list is kept sorted in block order.
 *
 * This function rather assumes that it is called in ascending sector_t order.
 * It doesn't look for extent coalescing opportunities.
 */
static int
add_swap_extent(struct swap_info_struct *sis, unsigned long start_page,
		unsigned long nr_pages, sector_t start_block)
{
	struct swap_extent *se;
	struct swap_extent *new_se;
	struct list_head *lh;

	lh = sis->extent_list.next;	/* The highest-addressed block */
	while (lh != &sis->extent_list) {
		se = list_entry(lh, struct swap_extent, list);
		if (se->start_block + se->nr_pages == start_block &&
		    se->start_page  + se->nr_pages == start_page) {
			/* Merge it */
			se->nr_pages += nr_pages;
			return 0;
		}
		lh = lh->next;
	}

	/*
	 * No merge.  Insert a new extent, preserving ordering.
	 */
	new_se = kmalloc(sizeof(*se), GFP_KERNEL);
	if (new_se == NULL)
		return -ENOMEM;
	new_se->start_page = start_page;
	new_se->nr_pages = nr_pages;
	new_se->start_block = start_block;

	lh = sis->extent_list.prev;	/* The lowest block */
	while (lh != &sis->extent_list) {
		se = list_entry(lh, struct swap_extent, list);
		if (se->start_block > start_block)
			break;
		lh = lh->prev;
	}
	list_add_tail(&new_se->list, lh);
	sis->nr_extents++;
	return 0;
}

/**
 * A `swap extent' is a simple thing which maps a contiguous range of pages
 * onto a contiguous range of disk blocks.  An ordered list of swap extents
 * is built at swapon time and is then used at swap_writepage/swap_readpage
 * time for locating where on disk a page belongs.
 *
 * 交换子区是简单的东西，它映射连续范围的页到连续范围的磁盘块上。交换子区的有序链表在 swapon时
 * 建立，它随后被用在swap_writepage/swap_readpage的时候，为了定位一个磁盘上的页的位置。
 *
 * If the swapfile is an S_ISBLK block device, a single extent is installed.
 * This is done so that the main operating code can treat S_ISBLK and S_ISREG
 * swap files identically.
 *
 * 如果交换文件是一个块设备，则单个子区被安装。这样做是为主操作代码可以以同样的方式对待块设备和
 * 普通文件。
 *
 * Whether the swapdev is an S_ISREG file or an S_ISBLK blockdev, the swap
 * extent list operates in PAGE_SIZE disk blocks.  Both S_ISREG and S_ISBLK
 * swapfiles are handled *identically* after swapon time.
 *
 * 无论是块设备，还是普通文件，交换子区链表都以4K磁盘块操作。
 *
 * For S_ISREG swapfiles, setup_swap_extents() will walk all the file's blocks
 * and will parse them into an ordered extent list, in PAGE_SIZE chunks.  If
 * some stray blocks are found which do not fall within the PAGE_SIZE alignment
 * requirements, they are simply tossed out - we will never use those blocks
 * for swapping.
 *
 * 对于普通交换文件，setup_swap_extents()将遍历文件所有的块，
 * 然后以4K的块解析放入有序的扩展链表中。如果一些不能按4K对齐的
 * 走失的块被发现，它们被简单的扔弃 ———— 我们将从来不使用这些块
 * 用于交换。
 *
 *
 * For S_ISREG swapfiles we hold i_sem across the life of the swapon.  This
 * prevents root from shooting her foot off by ftruncating an in-use swapfile,
 * which will scribble on the fs.
 *
 * 对应普通文件，我们将在整个交换开启周期里持有i_sem信号量。这可以阻止root用户“切断他的脚”，
 * 通过截断使用中的交换文件，这样在文件系统中这个文件会被写混乱
 *
 * The amount of disk space which a single swap extent represents varies.
 * Typically it is in the 1-4 megabyte range.  So we can have hundreds of
 * extents in the list.  To avoid much list walking, we cache the previous
 * search location in `curr_swap_extent', and start new searches from there.
 * This is extremely effective.  The average number of iterations in
 * map_swap_page() has been measured at about 0.3 per page.  - akpm.
 * 单个交换范围表示不同的磁盘空间量。
 * 典型的是1-4MB的范围。所以在链表中可以有上百个子区。为了避免遍历链表太多，我们可以在
 * `curr_swap_extent`缓存最近搜索的位置，然后从这里开始一个新的搜索。这是非常有效的。
 * 在map_swap_page()中的遍历次数已经被测量在大约0.3每页。
 */
static int setup_swap_extents(struct swap_info_struct *sis)
{
	struct inode *inode;
	unsigned blocks_per_page;
	unsigned long page_no;
	unsigned blkbits;
	sector_t probe_block;
	sector_t last_block;
	int ret;

	inode = sis->swap_file->f_mapping->host;
	if (S_ISBLK(inode->i_mode)) {
		/*块设备*/
		ret = add_swap_extent(sis, 0, sis->max, 0);
		goto done;
	}

	/*普通文件*/
	blkbits = inode->i_blkbits;
	blocks_per_page = PAGE_SIZE >> blkbits;

	/*
	 * Map all the blocks into the extent list.  This code doesn't try
	 * to be very smart.
	 */
	probe_block = 0;
	page_no = 0;
	last_block = i_size_read(inode) >> blkbits;
	while ((probe_block + blocks_per_page) <= last_block &&
			page_no < sis->max) {
		unsigned block_in_page;
		sector_t first_block;

		first_block = bmap(inode, probe_block);
		if (first_block == 0)
			goto bad_bmap;

		/*
		 * It must be PAGE_SIZE aligned on-disk
		 */
		if (first_block & (blocks_per_page - 1)) {
			probe_block++;
			goto reprobe;
		}

		for (block_in_page = 1; block_in_page < blocks_per_page;
					block_in_page++) {
			sector_t block;

			block = bmap(inode, probe_block + block_in_page);
			if (block == 0)
				goto bad_bmap;
			if (block != first_block + block_in_page) {
				/* Discontiguity */
				probe_block++;
				goto reprobe;
			}
		}

		/*
		 * We found a PAGE_SIZE-length, PAGE_SIZE-aligned run of blocks
		 */
		ret = add_swap_extent(sis, page_no, 1,
				first_block >> (PAGE_SHIFT - blkbits));
		if (ret)
			goto out;
		page_no++;
		probe_block += blocks_per_page;
reprobe:
		continue;
	}
	ret = 0;
	if (page_no == 0)
		ret = -EINVAL;
	sis->max = page_no;
	sis->highest_bit = page_no - 1;
done:
	sis->curr_swap_extent = list_entry(sis->extent_list.prev,
					struct swap_extent, list);
	goto out;
bad_bmap:
	printk(KERN_ERR "swapon: swapfile has holes\n");
	ret = -EINVAL;
out:
	return ret;
}

#if 0	/* We don't need this yet */
#include <linux/backing-dev.h>
int page_queue_congested(struct page *page)
{
	struct backing_dev_info *bdi;

	BUG_ON(!PageLocked(page));	/* It pins the swap_info_struct */

	if (PageSwapCache(page)) {
		swp_entry_t entry = { .val = page->private };
		struct swap_info_struct *sis;

		sis = get_swap_info_struct(swp_type(entry));
		bdi = sis->bdev->bd_inode->i_mapping->backing_dev_info;
	} else
		bdi = page->mapping->backing_dev_info;
	return bdi_write_congested(bdi);
}
#endif

asmlinkage long sys_swapoff(const char __user * specialfile)
{
	struct swap_info_struct * p = NULL;
	unsigned short *swap_map;
	struct file *swap_file, *victim;
	struct address_space *mapping;
	struct inode *inode;
	char * pathname;
	int i, type, prev;
	int err;
	
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	
    /*打开文件或设备，获取文件描述符等*/
	pathname = getname(specialfile);
	err = PTR_ERR(pathname);
	if (IS_ERR(pathname))
		goto out;

	victim = filp_open(pathname, O_RDWR|O_LARGEFILE, 0);
	putname(pathname);
	err = PTR_ERR(victim);
	if (IS_ERR(victim))
		goto out;

	mapping = victim->f_mapping;
	prev = -1;
	/*遍历链表，查找文件或设备是否已在使用的swap_info链表中*/
	swap_list_lock();
	for (type = swap_list.head; type >= 0; type = swap_info[type].next) {
		p = swap_info + type;
		if ((p->flags & SWP_ACTIVE) == SWP_ACTIVE) {
			/*判定条件*/
			if (p->swap_file->f_mapping == mapping)
				break;
		}
		prev = type;
	}
	if (type < 0) {
		/*没有找到，报错退出*/
		err = -EINVAL;
		swap_list_unlock();
		goto out_dput;
	}
	/*判断当前用户是否有足够内存限额可以将交换区的页全部换入*/
	if (!security_vm_enough_memory(p->pages))
		vm_unacct_memory(p->pages);
	else {
		err = -ENOMEM;
		swap_list_unlock();
		goto out_dput;
	}
	/*从链表中移除*/
	if (prev < 0) {
		swap_list.head = p->next;
	} else {
		swap_info[prev].next = p->next;
	}
	if (type == swap_list.next) {
		/* just pick something that's safe... */
		swap_list.next = swap_list.head;
	}
	nr_swap_pages -= p->pages;
	total_swap_pages -= p->pages;
	/*置为不可写，防止写入更多的页*/
	p->flags &= ~SWP_WRITEOK;
	swap_list_unlock();
	/*
	 * 置位当前进程不可交换，这样在遭遇页框不足时`select_bad_process()`就会选择
	 * 本进程，并删除该进程。
	 */
	current->flags |= PF_SWAPOFF;
	/*将所有交换区中的页刷入*/
	err = try_to_unuse(type);
	current->flags &= ~PF_SWAPOFF;

	/* wait for any unplug function to finish */
	/*等待所有正在被卸载掉块驱动设备*/
	down_write(&swap_unplug_sem);
	up_write(&swap_unplug_sem);

	if (err) {
		/* re-insert swap space back into swap_list
		 * 不能移除交换区，重新插入交换区链表
		 */
		swap_list_lock();
		for (prev = -1, i = swap_list.head; i >= 0; prev = i, i = swap_info[i].next)
			if (p->prio >= swap_info[i].prio)
				break;
		p->next = i;
		if (prev < 0)
			swap_list.head = swap_list.next = p - swap_info;
		else
			swap_info[prev].next = p - swap_info;
		nr_swap_pages += p->pages;
		total_swap_pages += p->pages;
		p->flags |= SWP_WRITEOK;
		swap_list_unlock();
		goto out_dput;
	}
	
	
	down(&swapon_sem);
	swap_list_lock();
	/*释放没有使用的交换区描述符中的动态分配的内存*/
	drain_mmlist();
	swap_device_lock(p);
	swap_file = p->swap_file;
	p->swap_file = NULL;
	p->max = 0;
	swap_map = p->swap_map;
	p->swap_map = NULL;
	p->flags = 0;
	destroy_swap_extents(p);
	swap_device_unlock(p);
	swap_list_unlock();
	up(&swapon_sem);
	vfree(swap_map);
	/*还原一些标志，关闭打开的描述符等*/
	inode = mapping->host;
	if (S_ISBLK(inode->i_mode)) {
		struct block_device *bdev = I_BDEV(inode);
		set_blocksize(bdev, p->old_block_size);
		bd_release(bdev);
	} else {
		down(&inode->i_sem);
		inode->i_flags &= ~S_SWAPFILE;
		up(&inode->i_sem);
	}
	filp_close(swap_file, NULL);
	err = 0;

out_dput:
	filp_close(victim, NULL);
out:
	return err;
}

#ifdef CONFIG_PROC_FS
/* iterator */
static void *swap_start(struct seq_file *swap, loff_t *pos)
{
	struct swap_info_struct *ptr = swap_info;
	int i;
	loff_t l = *pos;

	down(&swapon_sem);

	for (i = 0; i < nr_swapfiles; i++, ptr++) {
		if (!(ptr->flags & SWP_USED) || !ptr->swap_map)
			continue;
		if (!l--)
			return ptr;
	}

	return NULL;
}

static void *swap_next(struct seq_file *swap, void *v, loff_t *pos)
{
	struct swap_info_struct *ptr = v;
	struct swap_info_struct *endptr = swap_info + nr_swapfiles;

	for (++ptr; ptr < endptr; ptr++) {
		if (!(ptr->flags & SWP_USED) || !ptr->swap_map)
			continue;
		++*pos;
		return ptr;
	}

	return NULL;
}

static void swap_stop(struct seq_file *swap, void *v)
{
	up(&swapon_sem);
}

static int swap_show(struct seq_file *swap, void *v)
{
	struct swap_info_struct *ptr = v;
	struct file *file;
	int len;

	if (v == swap_info)
		seq_puts(swap, "Filename\t\t\t\tType\t\tSize\tUsed\tPriority\n");

	file = ptr->swap_file;
	len = seq_path(swap, file->f_vfsmnt, file->f_dentry, " \t\n\\");
	seq_printf(swap, "%*s%s\t%d\t%ld\t%d\n",
		       len < 40 ? 40 - len : 1, " ",
		       S_ISBLK(file->f_dentry->d_inode->i_mode) ?
				"partition" : "file\t",
		       ptr->pages << (PAGE_SHIFT - 10),
		       ptr->inuse_pages << (PAGE_SHIFT - 10),
		       ptr->prio);
	return 0;
}

static struct seq_operations swaps_op = {
	.start =	swap_start,
	.next =		swap_next,
	.stop =		swap_stop,
	.show =		swap_show
};

static int swaps_open(struct inode *inode, struct file *file)
{
	return seq_open(file, &swaps_op);
}

static struct file_operations proc_swaps_operations = {
	.open		= swaps_open,
	.read		= seq_read,
	.llseek		= seq_lseek,
	.release	= seq_release,
};

static int __init procswaps_init(void)
{
	struct proc_dir_entry *entry;

	entry = create_proc_entry("swaps", 0, NULL);
	if (entry)
		entry->proc_fops = &proc_swaps_operations;
	return 0;
}
__initcall(procswaps_init);
#endif /* CONFIG_PROC_FS */

static int swap_least_priority;
static struct swap_info_struct * find_unused_sis(int swap_flags, int *type)
{
    struct swap_info_struct *p = NULL;
    int i = 0;
    
    swap_list_lock();
    /*找到一个可用的下标*/
    p = swap_info;
    for (i = 0 ; i < nr_swapfiles ; i++, p++)
        if (!(p->flags & SWP_USED))
            break;
    /*
     * Test if adding another swap device is possible. There are
     * two limiting factors: 1) the number of bits for the swap
     * type swp_entry_t definition and 2) the number of bits for
     * the swap type in the swap ptes as defined by the different
     * architectures. To honor both limitations a swap entry
     * with swap offset 0 and swap type ~0UL is created, encoded
     * to a swap pte, decoded to a swp_entry_t again and finally
     * the swap type part is extracted. This will mask all bits
     * from the initial ~0UL that can't be encoded in either the
     * swp_entry_t or the architecture definition of a swap pte.
     */
    /*检查type的大小是否能被编码到swap_entry_t中*/
    if (i > swp_type_max()) {
        swap_list_unlock();
        return ERR_PTR(-EPERM);
    }
    *type = i;
    /*更新当前的最大可用下标*/
    if (i >= nr_swapfiles)
        nr_swapfiles = i + 1;
    /*初始化交换区描述符*/
    p->flags = SWP_USED;/*标记swap_info[]对应的下标已被使用*/
    p->swap_file = NULL;
    p->swap_map = NULL;
    p->bdev = NULL;
    p->nr_extents = 0;
    p->lowest_bit = 0;
    p->highest_bit = 0;
    p->cluster_nr = 0;
    p->inuse_pages = 0;
    p->next = -1;
    p->old_block_size = 0;
    INIT_LIST_HEAD(&p->extent_list);
    spin_lock_init(&p->sdev_lock);
    
    if (swap_flags & SWAP_FLAG_PREFER) {
        /*标志参数中有优先级*/
        p->prio =
        (swap_flags & SWAP_FLAG_PRIO_MASK)>>SWAP_FLAG_PRIO_SHIFT;
    } else {
        // 使用最低优先级
        p->prio = --swap_least_priority;
    }
    swap_list_unlock();
    
    return p;
}

/**认领交换文件，将交换文件（或设备）的信息存储在交换分区描述符中*/
static int claim_swapfile(struct swap_info_struct *p, struct inode *inode, int *did_down)
{
	struct block_device *bdev = NULL;
    int error = -EINVAL;
    
    p->bdev = NULL;
    if (S_ISBLK(inode->i_mode)) {
        *did_down = 0;
        /*设备文件*/
        bdev = I_BDEV(inode);
        /*将交换子系统设置为块设备的占有者*/
        error = bd_claim(bdev, sys_swapon);
        if (error < 0) {
            bdev = NULL;
            return error;
        }
        /*将块大小设置为新的（页大小），保存旧的*/
        p->old_block_size = block_size(bdev);
        error = set_blocksize(bdev, PAGE_SIZE);
        if (error < 0) {
            return error;
        }
        p->bdev = bdev;
    } else if (S_ISREG(inode->i_mode)) {
        /*普通文件*/
        p->bdev = inode->i_sb->s_bdev;
        down(&inode->i_sem);
        *did_down = 1;
        /*已经被用作交换区*/
        if (IS_SWAPFILE(inode)) {
            error = -EBUSY;
        }
    }
    
    return error;
}

/**
 * Written 01/25/92 by Simmule Turner, heavily changed by Linus.
 *
 * The swapon system call
 * 主要在于初始化swap_info[]->swap_map[]中的可用的槽位
 */
asmlinkage long sys_swapon(const char __user * specialfile, int swap_flags)
{
	struct swap_info_struct * p;
	char *name = NULL;
	struct file *swap_file = NULL;
	struct address_space *mapping;
	unsigned int type;
	int i, prev;
	int error;
	union swap_header *swap_header = NULL;
	int swap_header_version;
	int nr_good_pages = 0;
	unsigned long maxpages = 1;
	int swapfilesize;
	unsigned short *swap_map;
	struct page *page = NULL;
	struct inode *inode = NULL;
	int did_down = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

    // 找到未用的描述符，初始化后返回
    p = find_unused_sis(swap_flags, &type);
    if (IS_ERR(p))
        return PTR_ERR(p);
        
	/*打开文件*/
	name = getname(specialfile);
	error = PTR_ERR(name);
	if (IS_ERR(name)) {
		name = NULL;
		goto bad_swap;
	}
    // 设备也是文件
	swap_file = filp_open(name, O_RDWR|O_LARGEFILE, 0);
	error = PTR_ERR(swap_file);
	if (IS_ERR(swap_file)) {
		swap_file = NULL;
		goto bad_swap;
	}

	p->swap_file = swap_file;
	mapping = swap_file->f_mapping;
	inode = mapping->host;

	error = -EBUSY;
	/*如果该文件已被使用作为交换区，则报错*/
	for (i = 0; i < nr_swapfiles; i++) {
		struct swap_info_struct *q = &swap_info[i];

		if (i == type || !q->swap_file)
			continue;
		if (mapping == q->swap_file->f_mapping)
			goto bad_swap;
	}

    /*认领交换文件，将交换文件（或设备）的信息存储在交换分区描述符中*/
    error = claim_swapfile(p, inode, &did_down);
	if (error) {
		goto bad_swap;
	}
    
	/*交换区文件大小*/
	swapfilesize = i_size_read(inode) >> PAGE_SHIFT;

	/* 没有可用的从磁盘读页的方法
     * Read the swap header. */
	if (!mapping->a_ops->readpage) {
		error = -EINVAL;
		goto bad_swap;
	}
	/*读取0槽中的页（swap_header)
     * 这个头信息由 mkswap 系统调用构建在设备或文件的第一个4K页槽中
     */
	page = read_cache_page(mapping, 0,
			(filler_t *)mapping->a_ops->readpage, swap_file);
	if (IS_ERR(page)) {
		error = PTR_ERR(page);
		goto bad_swap;
	}
    //等待读完成，并更新了页的内容
	wait_on_page_locked(page);
	if (!PageUptodate(page))
		goto bad_swap;
    
	/*有可能分配的是高端非之间映射的页*/
	kmap(page);
	swap_header = page_address(page);

	/*依据魔数确定版本*/
	if (!memcmp("SWAP-SPACE",swap_header->magic.magic,10))
		swap_header_version = 1;
	else if (!memcmp("SWAPSPACE2",swap_header->magic.magic,10))
		swap_header_version = 2;
	else {
		printk("Unable to find swap-space signature\n");
		error = -EINVAL;
		goto bad_swap;
	}
	
    /*
     * 根据头数据计算总的槽位，可用槽位，坏的槽位等是否符合逻辑
     */
	switch (swap_header_version) {
	case 1:
		printk(KERN_ERR "version 0 swap is no longer supported. "
			"Use mkswap -v1 %s\n", name);
		error = -EINVAL;
		goto bad_swap;
	case 2:
		/* Check the swap header's sub-version and the size of
                   the swap file and bad block lists */
		if (swap_header->info.version != 1) {
			printk(KERN_WARNING
			       "Unable to handle swap header version %d\n",
			       swap_header->info.version);
			error = -EINVAL;
			goto bad_swap;
		}

		p->lowest_bit  = 1;
		/*
		 * Find out how many pages are allowed for a single swap
		 * device. There are two limiting factors: 1) the number of
		 * bits for the swap offset in the swp_entry_t type and
		 * 2) the number of bits in the a swap pte as defined by
		 * the different architectures. In order to find the
		 * largest possible bit mask a swap entry with swap type 0
		 * and swap offset ~0UL is created, encoded to a swap pte,
		 * decoded to a swp_entry_t again and finally the swap
		 * offset is extracted. This will mask all the bits from
		 * the initial ~0UL mask that can't be encoded in either
		 * the swp_entry_t or the architecture definition of a
		 * swap pte.
		 */
		/*确定每个交换区的最大槽位，最低位用于pte_presetn()，所以减1*/
		maxpages = swp_offset_max() - 1;
		if (maxpages > swap_header->info.last_page)
			maxpages = swap_header->info.last_page;
		p->highest_bit = maxpages - 1;/*减1转换为下标*/

		error = -EINVAL;
		/*缺陷槽位过多*/
		if (swap_header->info.nr_badpages > MAX_SWAP_BADPAGES)
			goto bad_swap;
		
        /*swap_header可能损坏*/
	    if (swapfilesize && maxpages > swapfilesize) {
	    	printk(KERN_WARNING
	    	       "Swap area shorter than signature indicates\n");
	    	error = -EINVAL;
	    	goto bad_swap;
	    }
		/* OK, set up the swap map and apply the bad block list 
		 * 分配槽位位图的空间
		 */
		if (!(p->swap_map = vmalloc(maxpages * sizeof(short)))) {
			error = -ENOMEM;
			goto bad_swap;
		}
		
		/*
		 * 初始化分配槽位位图为0
		 * 并根据swap_head->info.badpages[]标记坏块的位图值为不可用。
		 */
		error = 0;
		memset(p->swap_map, 0, maxpages * sizeof(short));
		for (i=0; i<swap_header->info.nr_badpages; i++) {
			int page = swap_header->info.badpages[i];
			if (page <= 0 || page >= swap_header->info.last_page)
				error = -EINVAL;
			else
				p->swap_map[page] = SWAP_MAP_BAD;
		}
		/*计算可以使用的槽位数*/
		nr_good_pages = swap_header->info.last_page -
				swap_header->info.nr_badpages -
				1 /* header page */;
		if (error) 
			goto bad_swap;
 	    if (!nr_good_pages) {
	    	printk(KERN_WARNING "Empty swap-file\n");
	    	error = -EINVAL;
	    	goto bad_swap;
	    }
	}
	
	/*0槽位始终不可用于交换*/
	p->swap_map[0] = SWAP_MAP_BAD;
	p->max = maxpages;
	p->pages = nr_good_pages;

	/*建立子区链表，设备只有一个子区，文件可以有多个子区*/
	error = setup_swap_extents(p);
	if (error)
		goto bad_swap;

	down(&swapon_sem);
	swap_list_lock();
	swap_device_lock(p);
	p->flags = SWP_ACTIVE;
	nr_swap_pages += nr_good_pages;
	total_swap_pages += nr_good_pages;
	printk(KERN_INFO "Adding %dk swap on %s.  Priority:%d extents:%d\n",
		nr_good_pages<<(PAGE_SHIFT-10), name,
		p->prio, p->nr_extents);

	/*按优先级值越大越往后，插入以整数下标作为指示的链表中*/
	/* insert swap space into swap_list: */
	prev = -1;
	for (i = swap_list.head; i >= 0; i = swap_info[i].next) {
		if (p->prio >= swap_info[i].prio) {
			break;
		}
		prev = i;
	}
	p->next = i;
	/*
	 * 注意修正和计算下标的方式
	 */
	if (prev < 0) {
		/*第一个插入*/
		swap_list.head = swap_list.next = p - swap_info;
	} else {
		swap_info[prev].next = p - swap_info;
	}
	swap_device_unlock(p);
	swap_list_unlock();
	up(&swapon_sem);
	error = 0;
    
	goto out;
    
bad_swap:
	if (inode && S_ISBLK(inode->i_mode) && p->bdev) {
		set_blocksize(p->bdev, p->old_block_size);
		bd_release(p->bdev);
	}
    
    
	swap_list_lock();
	swap_map = p->swap_map;
	p->swap_file = NULL;
	p->swap_map = NULL;
	p->flags = 0;
	if (!(swap_flags & SWAP_FLAG_PREFER))
		++swap_least_priority;
	swap_list_unlock();
    
    
	destroy_swap_extents(p);
	vfree(swap_map);
	if (swap_file)
		filp_close(swap_file, NULL);
out:
	if (page && !IS_ERR(page)) {
		kunmap(page);
		page_cache_release(page);
	}
	if (name)
		putname(name);
	if (did_down) {
		if (!error)
			inode->i_flags |= S_SWAPFILE;
		up(&inode->i_sem);
	}
	return error;
}

void si_swapinfo(struct sysinfo *val)
{
	unsigned int i;
	unsigned long nr_to_be_unused = 0;

	swap_list_lock();
	for (i = 0; i < nr_swapfiles; i++) {
		if (!(swap_info[i].flags & SWP_USED) ||
		     (swap_info[i].flags & SWP_WRITEOK))
			continue;
		nr_to_be_unused += swap_info[i].inuse_pages;
	}
	val->freeswap = nr_swap_pages + nr_to_be_unused;
	val->totalswap = total_swap_pages + nr_to_be_unused;
	swap_list_unlock();
}

/**
 * 验证交换项(swp_entry_t)是有效的，并增加他的交换映射数（swap_map[x]++)
 * Verify that a swap entry is valid and increment its swap map count.
 *
 * Note: if swap_map[] reaches SWAP_MAP_MAX the entries are treated as
 * "permanent", but will be reclaimed by the next swapoff.
 * 注意：如果swap_map[]达到SWAP_MAP_MAX，交换项将会被作为永久驻留对待，但将被回收
 * 通过下次交换
 *
 * @return 失败时返回假，成功时返回真
 */
int swap_duplicate(swp_entry_t entry)
{
	struct swap_info_struct * p;
	unsigned long offset, type;
	int result = 0;

	/*获取分区描述符指针*/
	type = swp_type(entry);
	/*越界，不是有效的描述符*/
	if (type >= nr_swapfiles)
		goto bad_file;
	p = type + swap_info;
	/*提取偏移*/
	offset = swp_offset(entry);

    /*增加引用计数*/
	swap_device_lock(p);
	if (offset < p->max && p->swap_map[offset]) {
        // 在交换区中的偏移，有效且已被分配过
		if (p->swap_map[offset] < SWAP_MAP_MAX - 1) {
			p->swap_map[offset]++;
			result = 1;
		} else if (p->swap_map[offset] <= SWAP_MAP_MAX) {
			if (swap_overflow++ < 5)
				printk(KERN_WARNING "swap_dup: swap entry overflow\n");
			p->swap_map[offset] = SWAP_MAP_MAX;
			result = 1;
        } else {
            // use a bad swap entry
        }
	}
	swap_device_unlock(p);
out:
	return result;

bad_file:
	printk(KERN_ERR "swap_dup: %s%08lx\n", Bad_file, entry.val);
	goto out;
}

struct swap_info_struct *
get_swap_info_struct(unsigned type)
{
	return &swap_info[type];
}

/**
 * swap_device_lock prevents swap_map being freed. Don't grab an extra
 * reference on the swaphandle, it doesn't matter if it becomes unused.
 * @param offset 读起始偏移量
 * @return 可读数量
 */
int valid_swaphandles(swp_entry_t entry, unsigned long *offset)
{
	int ret = 0, i = 1 << page_cluster;
	unsigned long toff;
	struct swap_info_struct *swapdev = swp_type(entry) + swap_info;

	if (!page_cluster)	/* no readahead */
		return 0;
    // maybe offset less than (1 << page_cluster)
	toff = (swp_offset(entry) >> page_cluster) << page_cluster;
	if (!toff)		/* first page is swap header */
		toff++, i--;
	*offset = toff;

    /*
     *  `*` 已使用
     *  `-` 未使用或不可用
     *        |<-------- i ---------->|
     * -------|************------*****|-------
     *         ^           ^
     *         |<-- ret -->|
     *        offset      toff
     */
	swap_device_lock(swapdev);
	do {
		/* Don't read-ahead past the end of the swap area */
		if (toff >= swapdev->max)
			break;
		/* Don't read in free or bad pages */
		if (!swapdev->swap_map[toff])
			break;
		if (swapdev->swap_map[toff] == SWAP_MAP_BAD)
			break;
		toff++;
		ret++;
	} while (--i);
	swap_device_unlock(swapdev);
	return ret;
}
