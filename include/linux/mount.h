/*
 *
 * Definitions for mount interface. This describes the in the kernel build 
 * linkedlist with mounted filesystems.
 *
 * Author:  Marco van Wieringen <mvw@planets.elm.net>
 *
 * Version: $Id: mount.h,v 2.0 1996/11/17 16:48:14 mvw Exp mvw $
 *
 */
#ifndef _LINUX_MOUNT_H
#define _LINUX_MOUNT_H
#ifdef __KERNEL__

#include <linux/list.h>
#include <linux/spinlock.h>
#include <asm/atomic.h>

#define MNT_NOSUID	1/*禁止setuid、setgid 粘住位（进程结束后将正文段连续存放在交换分区中，下一次再次运行加入启动）*/
#define MNT_NODEV	2/*文件系统中的程序不能访问设备*/
#define MNT_NOEXEC	4/*文件系统中的程序不允许运行*/

/* 已安装文件系统描述符
 * 简称安装描述符
 * 用此来组织和管理已安装的文件系统
 */
struct vfsmount
{
	struct list_head mnt_hash; /**< 将此描述符与mnt_mountpoint字段作为键，链接到mount_hashtable中*/
	struct vfsmount *mnt_parent;	/**< 父文件系统，该文件系统安装在它之上，初始化为自身 fs we are mounted on */
	struct dentry *mnt_mountpoint;	/**< 文件系统的挂载点目录项（在父文件系统中），初始化为自身根目录 dentry of mountpoint */
	struct dentry *mnt_root;	/**<  文件系统的根目录，超级块中的根目录，
								 * 是基于叠层文件系统目录的粘合点
								 * 额外的持有引用计数
								 * root of the mounted tree
								 */
	struct super_block *mnt_sb;	/**< pointer to superblock */
	struct list_head mnt_mounts;	/**< 已安装子文件系统的链表头 list of children, anchored here */
	struct list_head mnt_child;	/**< 该文件系统所属父文件系统的链表中的节点 链接到父节点的 mnt_mounts 中
                                 * and going through their mnt_child */
	atomic_t mnt_count; /**< 引用计数，对于可挂载的文件系统，父文件系统被子文件系统引用，且每个文件系统都被命名空间引用*/
	int mnt_flags;/* MNT_XXX @see above*/
	int mnt_expiry_mark;		/**< true if marked for expiry */
	char *mnt_devname;		/**< Name of device e.g. /dev/dsk/hda1 */
	struct list_head mnt_list; /**< 链接到命名空间中已安装文件系统链表的节点*/
	struct list_head mnt_fslink;	/**< link in fs-specific expiry list */
	struct namespace *mnt_namespace; /**< 所属的命名空间 ，初始化为当前进程的命名空间 containing namespace */
};

static inline struct vfsmount *mntget(struct vfsmount *mnt)
{
	if (mnt)
		atomic_inc(&mnt->mnt_count);
	return mnt;
}

extern void __mntput(struct vfsmount *mnt);

static inline void _mntput(struct vfsmount *mnt)
{
	if (mnt) {
		if (atomic_dec_and_test(&mnt->mnt_count))
			__mntput(mnt);
	}
}

static inline void mntput(struct vfsmount *mnt)
{
	if (mnt) {
		mnt->mnt_expiry_mark = 0;
		_mntput(mnt);
	}
}

extern void free_vfsmnt(struct vfsmount *mnt);
extern struct vfsmount *alloc_vfsmnt(const char *name);
/*初始化已安装文件系统描述符，初始化其中的字段，超级块可能同类文件系统类型使用同一个（设备）的超级块*/
extern struct vfsmount *do_kern_mount(const char *fstype, int flags,
				      const char *name, void *data);

struct nameidata;

extern int do_add_mount(struct vfsmount *newmnt, struct nameidata *nd,
			int mnt_flags, struct list_head *fslist);

extern void mark_mounts_for_expiry(struct list_head *mounts);

extern spinlock_t vfsmount_lock;

#endif
#endif /* _LINUX_MOUNT_H */
