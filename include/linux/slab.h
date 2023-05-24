/*
 * linux/mm/slab.h
 * Written by Mark Hemment, 1996.
 * (markhe@nextd.demon.co.uk)
 */

#ifndef _LINUX_SLAB_H
#define	_LINUX_SLAB_H

#if	defined(__KERNEL__)


typedef struct kmem_cache_s kmem_cache_t;

#include	<linux/gfp.h>
#include	<linux/init.h>
#include	<linux/types.h>
#include	<linux/kobject.h>
#include	<asm/page.h>		/* kmalloc_sizes.h needs PAGE_SIZE */
#include	<asm/cache.h>		/* kmalloc_sizes.h needs L1_CACHE_BYTES */

/* flags for kmem_cache_alloc() */
#define	SLAB_NOFS		GFP_NOFS
#define	SLAB_NOIO		GFP_NOIO
#define	SLAB_ATOMIC		GFP_ATOMIC
#define	SLAB_USER		GFP_USER
#define	SLAB_KERNEL		GFP_KERNEL
#define	SLAB_DMA		GFP_DMA

#define SLAB_LEVEL_MASK		GFP_LEVEL_MASK

#define	SLAB_NO_GROW		__GFP_NO_GROW	/* don't grow a cache */

/* flags to pass to kmem_cache_create().
 * The first 3 are only valid when the allocator as been build
 * SLAB_DEBUG_SUPPORT.
 */
#define	SLAB_DEBUG_FREE		0x00000100UL	/* Peform (expensive) checks on free */
#define	SLAB_DEBUG_INITIAL	0x00000200UL	/* Call constructor (as verifier) */
#define	SLAB_RED_ZONE		0x00000400UL	/* Red zone objs in a cache */
#define	SLAB_POISON         0x00000800UL	/* Poison objects */
#define	SLAB_NO_REAP		0x00001000UL	/* 重来不回收空闲对象链表 never reap from the cache */
#define	SLAB_HWCACHE_ALIGN	0x00002000UL	/* align objs on a h/w cache lines */
#define SLAB_CACHE_DMA		0x00004000UL	/* use GFP_DMA memory */
#define SLAB_MUST_HWCACHE_ALIGN	0x00008000UL	/* force alignment */
#define SLAB_STORE_USER		0x00010000UL	/* store the last owner for bug hunting */
#define SLAB_RECLAIM_ACCOUNT	0x00020000UL	/* track pages allocated to indicate
						   what is reclaimable later*/
#define SLAB_PANIC		0x00040000UL	/* panic if kmem_cache_create() fails */
#define SLAB_DESTROY_BY_RCU	0x00080000UL	/* 包含的对象 需要 RCU 释放，则可以设置该标志 以逸待劳？ defer freeing pages to RCU */

/* flags passed to a constructor func */
#define	SLAB_CTOR_CONSTRUCTOR	0x001UL		/* if not set, then deconstructor */
#define SLAB_CTOR_ATOMIC	0x002UL		/* tell constructor it can't sleep */
#define	SLAB_CTOR_VERIFY	0x004UL		/* tell constructor it's a verify call */

#if defined(CONFIG_SLAB)

/* prototypes */
extern void __init kmem_cache_init(void);

extern kmem_cache_t *kmem_cache_create(const char *, size_t, size_t, unsigned long,
	void (*)(void *, kmem_cache_t *, unsigned long),
	void (*)(void *, kmem_cache_t *, unsigned long));
extern int kmem_cache_destroy(kmem_cache_t *);
extern int kmem_cache_shrink(kmem_cache_t *);
extern void *kmem_cache_alloc(kmem_cache_t *, int);
#ifdef CONFIG_NUMA
extern void *kmem_cache_alloc_node(kmem_cache_t *, int);
#else
static inline void *kmem_cache_alloc_node(kmem_cache_t *cachep, int node)
{
	return kmem_cache_alloc(cachep, GFP_KERNEL);
}
#endif
extern void kmem_cache_free(kmem_cache_t *, void *);
extern unsigned int kmem_cache_size(kmem_cache_t *);

/* 
 * Size description struct for general caches. 
 * 通用缓存大小描述符结构体
 * 在kmem_cache_init()中被初始化
 */
struct cache_sizes {
	size_t		 cs_size;
	kmem_cache_t	*cs_cachep; /*非dma内存区域的高速缓存*/
	kmem_cache_t	*cs_dmacachep;/*dma内存区域的高速缓存*/
};
extern struct cache_sizes malloc_sizes[];
extern void *__kmalloc(size_t, int);

static inline void *kmalloc(size_t size, int flags)
{
	if (__builtin_constant_p(size)) {
        //形成硬编码，快速定位到满足需求的通用高速缓存描述符指针
		int i = 0;
        //找到第一个大于或等于size的描述符
#define CACHE(x) \
		if (size <= x) \
			goto found; \
		else \
			i++;
#include "kmalloc_sizes.h"
#undef CACHE
		{
			extern void __you_cannot_kmalloc_that_much(void);
			__you_cannot_kmalloc_that_much();
		}
found:
		return kmem_cache_alloc((flags & GFP_DMA) ?
			malloc_sizes[i].cs_dmacachep :
			malloc_sizes[i].cs_cachep, flags);
	}
	return __kmalloc(size, flags);
}

extern void *kcalloc(size_t, size_t, int);
extern void kfree(const void *);
extern unsigned int ksize(const void *);

extern int FASTCALL(kmem_cache_reap(int));
extern int FASTCALL(kmem_ptr_validate(kmem_cache_t *cachep, void *ptr));

#elif defined(CONFIG_SLUB)

/*
 * SLUB : A Slab allocator without object queues.
 *
 * (C) 2007 SGI, Christoph Lameter <clameter@sgi.com>
 */

void __init kmem_cache_init(void);
int slab_is_available(void);

extern kmem_cache_t *kmem_cache_create(const char *, size_t, size_t, unsigned long,
	void (*)(void *, kmem_cache_t *, unsigned long),
	void (*)(void *, kmem_cache_t *, unsigned long));
extern void kmem_cache_destroy(kmem_cache_t *);
extern int kmem_cache_shrink(kmem_cache_t *);
extern void *kmem_cache_alloc(kmem_cache_t *, int);
extern void *kmem_cache_zalloc(kmem_cache_t *, int);
extern void kmem_cache_free(kmem_cache_t *, void *);
extern unsigned int kmem_cache_size(kmem_cache_t *);
extern const char *kmem_cache_name(kmem_cache_t *);
#define kmem_cache_reap(a)
int kmem_ptr_validate(kmem_cache_t *cachep, const void *ptr);
#ifdef CONFIG_NUMA
extern void *kmem_cache_alloc_node(kmem_cache_t *, int, int);
#else
static inline void *kmem_cache_alloc_node(kmem_cache_t *cachep,
	int flags, int node)
{
	return kmem_cache_alloc(cachep, flags);
}
#endif
/*
 * The largest kmalloc size supported by the slab allocators is
 * 32 megabyte (2^25) or the maximum allocatable page order if that is
 * less than 32 MB.
 *
 * WARNING: Its not easy to increase this value since the allocators have
 * to do various tricks to work around compiler limitations in order to
 * ensure proper constant folding.
 * 最大为buddy系统分配的连续内存空间大小
 */
#define KMALLOC_SHIFT_HIGH	((MAX_ORDER + PAGE_SHIFT - 1) <= 25 ? \
							(MAX_ORDER + PAGE_SHIFT - 1) : 25) /*22 ==> 4MB*/

#define KMALLOC_MAX_SIZE	(1UL << KMALLOC_SHIFT_HIGH) /*4MB*/
#define KMALLOC_MAX_ORDER	(KMALLOC_SHIFT_HIGH - PAGE_SHIFT) /*10 order*/

/*
 * Common kmalloc functions provided by all allocators
 */
void *__kmalloc(size_t, int);
void *__kzalloc(size_t, int);
void * __must_check krealloc(const void *, size_t, int);
void kfree(const void *);
size_t ksize(const void *);

/**
 * kcalloc - allocate memory for an array. The memory is set to zero.
 * @n: number of elements.
 * @size: element size.
 * @flags: the type of memory to allocate.
 */
static inline void *kcalloc(size_t n, size_t size, int flags)
{
	if (n != 0 && size > ULONG_MAX / n)
		return NULL;
	return __kzalloc(n * size, flags);
}

/*
 * Kmalloc subsystem.
 */
#if defined(ARCH_KMALLOC_MINALIGN) && ARCH_KMALLOC_MINALIGN > 8
#define KMALLOC_MIN_SIZE ARCH_KMALLOC_MINALIGN
#else
#define KMALLOC_MIN_SIZE 8
#endif

#define KMALLOC_SHIFT_LOW ilog2(KMALLOC_MIN_SIZE)

struct kmem_cache_node {
	spinlock_t list_lock;	/* Protect partial list and nr_partial */
	atomic_t nr_slabs; /**< 包含的 slab 对象的个数*/
	unsigned long nr_partial; /**< 部分使用的 slab 对象的个数*/
	struct list_head partial; /**< 部分使用的 slab 对象的链表，连接 page->lru 节点 */
	struct list_head full;
};

/*
 * Slab cache management.
 * 1. 有构造回调或 管理的对象需要使用RCU释放，对象实际空间至少为2个机器字节
 * align >= 0 && offset >= objsize
 * [ objsize ][align][ meta(ptr) ]
 * |<----offset---->|<---next--->|
 * |<------------size----------->|
 * 2. 否则，元数据与真实数据重叠
 * align >= 0 && offset == 0
 * [ objsize/meta ][align]
 * |<--------next------->|
 * |<-------size-------->|
 */
struct kmem_cache_s {
	/* Used for retriving partial slabs etc */
	unsigned long flags;
	int size;		/**< 每个对象实际占用的空间大小 The size of an object including meta data */
	int objsize;	/**< 用户请求的分配的对象大小 The size of an object without meta data */
	int offset;		/**< 单个对象空间中，对齐后的空闲长度，后接 meta 数据 Free pointer offset. */
	int order; /**< 扩展时每次分配的页数*/
	
	/*
	 * Avoid an extra cache line for UP, SMP and for the node local to
	 * struct kmem_cache.
	 * 初始化时使用的本地节点
	 */
	struct kmem_cache_node local_node;
	
	/* Allocation and freeing of slabs */
	int objects;		/**< Number of objects in slab */
	int refcount;		/**< Refcount for slab cache destroy */
	void (*ctor)(void *, kmem_cache_t *, unsigned long);
	int inuse;		/**< 可使用的对象长度，也是到元数据的偏移 Offset to metadata */
	int align;		/* Alignment */
	const char *name;	/* Name (only for display!) */
	struct list_head list;	/* List of slab caches */
	struct kobject kobj;	/* For sysfs */
	
#ifdef CONFIG_NUMA
	int defrag_ratio;
	/**
	 * 和slab最大的不同，可以很好的支持 NUMA 内存分配
	 * 1. 除0号 kmem_cache，其他 kmem_cache 的 cache_node 用其他 kmem_cache 分配
	 * 2. 0号 kmem_cache 的 cache_node 来自对应节点上第一个 slab 的中的第一个对象
	 * @see early_kmem_cache_node_alloc()
	 */
	struct kmem_cache_node *node[MAX_NUMNODES];
#endif
	struct page *cpu_slab[NR_CPUS];
};
/*
 * We keep the general caches in an array of slab caches that are used for
 * 2^x bytes of allocations.
 */
extern struct kmem_cache_s kmalloc_caches[KMALLOC_SHIFT_HIGH + 1];
/*
 * Find the slab cache for a given combination of allocation flags and size.
 *
 * This ought to end up with a global pointer to the right cache
 * in kmalloc_caches.
 */
static inline struct kmem_cache_s *kmalloc_slab(size_t size)
{
	//形成硬编码，快速定位到满足需求的通用高速缓存描述符指针
	int index = 0;
	//找到第一个大于或等于size的描述符
#define CACHE(x) \
	if (size <= x) \
		goto found; \
	else \
		index++;
	#include "kmalloc_sizes.h"
#undef CACHE
	{
		extern void __you_cannot_kmalloc_that_much(void);
		__you_cannot_kmalloc_that_much();
	}
found:
	return &kmalloc_caches[index];
}

#ifdef CONFIG_ZONE_DMA
#define SLUB_DMA __GFP_DMA
#else
/* Disable DMA functionality */
#define SLUB_DMA 0
#endif

/*
 * ZERO_SIZE_PTR will be returned for zero sized kmalloc requests.
 *
 * Dereferencing ZERO_SIZE_PTR will lead to a distinct access fault.
 *
 * ZERO_SIZE_PTR can be passed to kfree though in the same way that NULL can.
 * Both make kfree a no-op.
 */
#define ZERO_SIZE_PTR ((void *)16)

static inline void *kmalloc(size_t size, int flags)
{
	if (__builtin_constant_p(size) && !(flags & SLUB_DMA)) {
		struct kmem_cache *s = kmalloc_slab(size);
		
		if (!s)
			return ZERO_SIZE_PTR;
		
		return kmem_cache_alloc(s, flags);
	}
	return __kmalloc(size, flags);
}

static inline void *kzalloc(size_t size, int flags)
{
	if (__builtin_constant_p(size) && !(flags & SLUB_DMA)) {
		struct kmem_cache *s = kmalloc_slab(size);
		
		if (!s)
			return ZERO_SIZE_PTR;
		
		return kmem_cache_zalloc(s, flags);
	}
	return __kzalloc(size, flags);
}
/*
 * Allocator specific definitions. These are mainly used to establish optimized
 * ways to convert kmalloc() calls to kmem_cache_alloc() invocations by selecting
 * the appropriate general cache at compile time.
 */
#ifndef CONFIG_NUMA
static inline void *kmalloc_node(size_t size, int flags, int node)
{
	return kmalloc(size, flags);
}

static inline void *__kmalloc_node(size_t size, int flags, int node)
{
	return __kmalloc(size, flags);
}
#else
extern void *__kmalloc_node(size_t size, int flags, int node);

static inline void *kmalloc_node(size_t size, int flags, int node)
{
	if (__builtin_constant_p(size) && !(flags & SLUB_DMA)) {
		struct kmem_cache *s = kmalloc_slab(size);
		
		if (!s)
			return ZERO_SIZE_PTR;
		
		return kmem_cache_alloc_node(s, flags, node);
	} else
		return __kmalloc_node(size, flags, node);
}
#endif /* !CONFIG_NUMA */

#else
/* SLOB allocator routines */

void kmem_cache_init(void);
extern kmem_cache_t *kmem_find_general_cachep(size_t, gfp_t gfpflags);
extern kmem_cache_t *kmem_cache_create(const char *c, size_t, size_t, unsigned long,
	void (*)(void *, kmem_cache_t *, unsigned long),
	void (*)(void *, kmem_cache_t *, unsigned long));
extern int kmem_cache_destroy(kmem_cache_t *c);
extern void *kmem_cache_alloc(kmem_cache_t *c, int flags);
extern void kmem_cache_free(kmem_cache_t *c, void *b);
extern const char *kmem_cache_name(kmem_cache_t *);
extern void *kmalloc(size_t size, int flags);
extern void *kzalloc(size_t size, int flags);
extern void kfree(const void *m);
extern unsigned int ksize(const void *m);
extern unsigned int kmem_cache_size(kmem_cache_t *c);

static inline void *kcalloc(size_t n, size_t size, int flags)
{
	return kzalloc(n * size, flags);
}

#define kmem_cache_shrink(d) (0)
#define kmem_cache_reap(a)
#define kmem_ptr_validate(a, b) (0)
#define kmem_cache_alloc_node(c, f, n) kmem_cache_alloc(c, f)
#define kmalloc_node(s, f, n) kmalloc(s, f)
#endif
/* System wide caches */
extern kmem_cache_t	*vm_area_cachep;
extern kmem_cache_t	*mm_cachep;
extern kmem_cache_t	*names_cachep;
extern kmem_cache_t	*files_cachep;
extern kmem_cache_t	*filp_cachep;
extern kmem_cache_t	*fs_cachep;
extern kmem_cache_t	*signal_cachep;
extern kmem_cache_t	*sighand_cachep;
extern kmem_cache_t	*bio_cachep;

extern atomic_t slab_reclaim_pages;

#endif	/* __KERNEL__ */

#endif	/* _LINUX_SLAB_H */
