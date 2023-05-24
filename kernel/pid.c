/*
 * Generic pidhash and scalable, time-bounded PID allocator
 *
 * (C) 2002-2003 William Irwin, IBM
 * (C) 2004 William Irwin, Oracle
 * (C) 2002-2004 Ingo Molnar, Red Hat
 *
 * pid-structures are backing objects for tasks sharing a given ID to chain
 * against. There is very little to them aside from hashing them and
 * parking tasks using given ID's on a list.
 *
 * The hash is always changed with the tasklist_lock write-acquired,
 * and the hash is only accessed with the tasklist_lock at least
 * read-acquired, so there's no additional SMP locking needed here.
 *
 * We have a list of bitmap pages, which bitmaps represent the PID space.
 * Allocating and freeing PIDs is completely lockless. The worst-case
 * allocation scenario when all but one out of 1 million PIDs possible are
 * allocated already: the scanning of 32 list entries and at most PAGE_SIZE
 * bytes. The typical fastpath is a single successful setbit. Freeing is O(1).
 */

#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/init.h>
#include <linux/bootmem.h>
#include <linux/hash.h>

#define pid_hashfn(nr) hash_long((unsigned long)nr, pidhash_shift)
static struct hlist_head *pid_hash[PIDTYPE_MAX];/**< 4种不同的进程组的hash表*/
static int pidhash_shift; /*pid_hash 的大小的 2 ^ shift*/

int pid_max = PID_MAX_DEFAULT;// 8 * 4096
int last_pid;

#define RESERVED_PIDS		300

int pid_max_min = RESERVED_PIDS + 1;
int pid_max_max = PID_MAX_LIMIT;

#define BITS_PER_PAGE		(PAGE_SIZE*8)
// 按照每页能表达的pid个数对齐，计算需要多少个pidmap_t
#define PIDMAP_ENTRIES		((PID_MAX_LIMIT + BITS_PER_PAGE - 1)/BITS_PER_PAGE) 
#define BITS_PER_PAGE_MASK	(BITS_PER_PAGE-1)
//使用pidmap_t描述符加偏移计算pid的值
#define mk_pid(map, off)	(((map) - pidmap_array)*BITS_PER_PAGE + (off))
//查找下一个可以使用的pid值
#define find_next_offset(map, off)					\
		find_next_zero_bit((map)->page, BITS_PER_PAGE, off)

/*
 * PID-map pages start out as NULL, they get allocated upon
 * first use and are never deallocated. This way a low pid_max
 * value does not cause lots of bitmaps to be allocated, but
 * the scheme scales to up to 4 million PIDs, runtime.
 */
typedef struct pidmap {
	atomic_t nr_free;
	void *page;// 4K => 可以表示4K * 8 个pid
} pidmap_t;

/*
 * +----------+----------+--------+
 * | 4096 * 8 | pidmap_t |   ...  |
 * +----------+----------+--------+
 * |<-offset->|
 * array_idx = pid / (4096 * 8)
 */
static pidmap_t pidmap_array[PIDMAP_ENTRIES] =
	 { [ 0 ... PIDMAP_ENTRIES-1 ] = { ATOMIC_INIT(BITS_PER_PAGE), NULL } };

static  __cacheline_aligned_in_smp DEFINE_SPINLOCK(pidmap_lock);

/**释放一个PID值*/
fastcall void free_pidmap(int pid)
{
	pidmap_t *map = pidmap_array + pid / BITS_PER_PAGE;
	int offset = pid & BITS_PER_PAGE_MASK;

	clear_bit(offset, map->page);
	atomic_inc(&map->nr_free);
}

/**分配一个PID值*/
int alloc_pidmap(void)
{
	int i, offset, max_scan, pid, last = last_pid;
	pidmap_t *map;

	pid = last + 1;
	/*循环了一圈了，RESERVED_PIDS 以下的值被保留*/
	if (pid >= pid_max)
		pid = RESERVED_PIDS;
	// 在bitmap_t中单个集合中的偏移
	offset = pid & BITS_PER_PAGE_MASK;
	map = &pidmap_array[pid/BITS_PER_PAGE];
    // 如果偏移不为0，则在回绕时需要多扫描一次起始的bitmap_t描述符
	max_scan = (pid_max + BITS_PER_PAGE - 1)/BITS_PER_PAGE - !offset;
	for (i = 0; i <= max_scan; ++i) {
		if (unlikely(!map->page)) {
            //分配新页
			unsigned long page = get_zeroed_page(GFP_KERNEL);
			/*
			 * Free the page if someone raced with us
			 * installing it:
			 */
			spin_lock(&pidmap_lock);
			if (map->page)
                // 加锁释放页是不太正确的做法 ？
				free_page(page);
			else
				map->page = (void *)page;
			spin_unlock(&pidmap_lock);
			if (unlikely(!map->page))
				break;
		}
		if (likely(atomic_read(&map->nr_free))) {
            // 页位中图中有未使用的位
             for (;;) {
                 // 在页中位图中抢占一位没有使用的位
                 if (!test_and_set_bit(offset, map->page)) {
                     //成功使用一位
                     atomic_dec(&map->nr_free);
			         last_pid = pid;
                     return pid;
                 }
                 // 从当前位位置开始查找下一个可能没有使用的位
                 offset = find_next_offset(map, offset);
                 if (offset >= BITS_PER_PAGE)
                     break;// 该页中位图已经用完
                 pid = mk_pid(map, offset);
                 if (pid >= pid_max)
                     break;// 需要循环从头开始扫描
             }
		}
    
		if (map < &pidmap_array[(pid_max-1)/BITS_PER_PAGE]) {
            // 继续后面页的位图扫描
			++map;
			offset = 0;
		} else {
            // 回绕到第一页进行位图扫描
			map = &pidmap_array[0];
            // 保留的位不使用
			offset = RESERVED_PIDS;
			if (unlikely(last == offset))
				break;
		}
		pid = mk_pid(map, offset);
	}
	return -1;
}

/**
 * 在type进程hash表中查找nr的pid
 * 找到的都是首进程
 */
struct pid * fastcall find_pid(enum pid_type type, int nr)
{
	struct hlist_node *elem;
	struct pid *pid;

	hlist_for_each_entry(pid, elem,
			&pid_hash[type][pid_hashfn(nr)], pid_chain) {
		if (pid->nr == nr)
			return pid;
	}
	return NULL;
}

/**
 * 将task的pid插入type的进程hash表中，
 * 如果表中存在nr的pid，则将该task插入pid的链表中。
 */
int fastcall attach_pid(task_t *task, enum pid_type type, int nr)
{
	struct pid *pid, *task_pid;

	task_pid = &task->pids[type];
	pid = find_pid(type, nr);
	if (pid == NULL) {
		hlist_add_head(&task_pid->pid_chain,
				&pid_hash[type][pid_hashfn(nr)]);
        // 新插入，初始化链表
		INIT_LIST_HEAD(&task_pid->pid_list);
	} else {
        // 附加到链表中，初始化Hash节点，表面这时一个成员
		INIT_HLIST_NODE(&task_pid->pid_chain);
		list_add_tail(&task_pid->pid_list, &pid->pid_list);
	}
	task_pid->nr = nr;

	return 0;
}

/**
 * 将task中type类型的pid从进程hash表中剥离
 * @return 0 组中还有其他成员，!=0 指示删除了组中最后一个成员
 */
static fastcall int __detach_pid(task_t *task, enum pid_type type)
{
	struct pid *pid, *pid_next;
	int nr = 0;

	pid = &task->pids[type];
	if (!hlist_unhashed(&pid->pid_chain)) {
        // 如果是作为hash节点链入
		hlist_del(&pid->pid_chain);

		if (list_empty(&pid->pid_list)) {
			//pid中的链表为空，该组没有其他成员了
			nr = pid->nr;
		} else {
            // 将链表头后续的一个节点变更为hash中的节点
			pid_next = list_entry(pid->pid_list.next,
						struct pid, pid_list);
			/* insert next pid from pid_list to hash */
			hlist_add_head(&pid_next->pid_chain,
				&pid_hash[type][pid_hashfn(pid_next->nr)]);
		}
	}

	list_del(&pid->pid_list);// 从pid中的链表删除
	pid->nr = 0;

	return nr;
}

/**
 * 从type进程hash表中删除task指向的描述符
 */
void fastcall detach_pid(task_t *task, enum pid_type type)
{
	int tmp, nr;

	nr = __detach_pid(task, type);
	if (!nr)
		return;

	for (tmp = PIDTYPE_MAX; --tmp >= 0; )
        //查看PID是否还有其他组使用
		if (tmp != type && find_pid(tmp, nr))
			return;

    // 可以释放重用这个PID
	free_pidmap(nr);
}

/**
 * 按进程组type查找PID为nr的进程组领头进程的进程描述符
 */
task_t *find_task_by_pid_type(int type, int nr)
{
	struct pid *pid;

	pid = find_pid(type, nr);
	if (!pid)
		return NULL;

	return pid_task(&pid->pid_list, type);
}

EXPORT_SYMBOL(find_task_by_pid_type);

/*
 * This function switches the PIDs if a non-leader thread calls
 * sys_execve() - this must be done without releasing the PID.
 * (which a detach_pid() would eventually do.)
 */
void switch_exec_pids(task_t *leader, task_t *thread)
{
	__detach_pid(leader, PIDTYPE_PID);
	__detach_pid(leader, PIDTYPE_TGID);
	__detach_pid(leader, PIDTYPE_PGID);
	__detach_pid(leader, PIDTYPE_SID);

	__detach_pid(thread, PIDTYPE_PID);
	__detach_pid(thread, PIDTYPE_TGID);

	leader->pid = leader->tgid = thread->pid;
	thread->pid = thread->tgid;

	attach_pid(thread, PIDTYPE_PID, thread->pid);
	attach_pid(thread, PIDTYPE_TGID, thread->tgid);
	attach_pid(thread, PIDTYPE_PGID, thread->signal->pgrp);
	attach_pid(thread, PIDTYPE_SID, thread->signal->session);
	list_add_tail(&thread->tasks, &init_task.tasks);

	attach_pid(leader, PIDTYPE_PID, leader->pid);
	attach_pid(leader, PIDTYPE_TGID, leader->tgid);
	attach_pid(leader, PIDTYPE_PGID, leader->signal->pgrp);
	attach_pid(leader, PIDTYPE_SID, leader->signal->session);
}

/*
 * The pid hash table is scaled according to the amount of memory in the
 * machine.  From a minimum of 16 slots up to 4096 slots at one gigabyte or
 * more.
 */
void __init pidhash_init(void)
{
	int i, j, pidhash_size;
	unsigned long megabytes = nr_kernel_pages >> (20 - PAGE_SHIFT);

	pidhash_shift = max(4, fls(megabytes * 4));
	pidhash_shift = min(12, pidhash_shift);
	pidhash_size = 1 << pidhash_shift;

	printk("PID hash table entries: %d (order: %d, %Zd bytes)\n",
		pidhash_size, pidhash_shift,
		PIDTYPE_MAX * pidhash_size * sizeof(struct hlist_head));

	for (i = 0; i < PIDTYPE_MAX; i++) {
		pid_hash[i] = alloc_bootmem(pidhash_size *
					sizeof(*(pid_hash[i])));
		if (!pid_hash[i])
			panic("Could not alloc pidhash!\n");
		for (j = 0; j < pidhash_size; j++)
			INIT_HLIST_HEAD(&pid_hash[i][j]);
	}
}

void __init pidmap_init(void)
{
	int i;
	
	/*为初始化idle进程在pid分配一页作为pidmap*/
	pidmap_array->page = (void *)get_zeroed_page(GFP_KERNEL);
    // 0位被CPU原始进程占用
	set_bit(0, pidmap_array->page);
	atomic_dec(&pidmap_array->nr_free);

	/*
	 * Allocate PID 0, and hash it via all PID types:
	 * 多个idle进程将与线程组的样式组织在pid_hash[]的某个节点中？
	 */
	for (i = 0; i < PIDTYPE_MAX; i++)
		attach_pid(current, i, 0);
}
