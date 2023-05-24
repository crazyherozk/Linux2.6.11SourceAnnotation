#ifndef _LINUX_FS_STRUCT_H
#define _LINUX_FS_STRUCT_H

struct dentry;
struct vfsmount;

/**
 * 描述进程的工作目录和根目录
 */
struct fs_struct {
	atomic_t count;/**< 共享这个表的进程个数*/
	rwlock_t lock;/**< 读写这个表的锁*/
	int umask;/**<打开文件设置文件权限时所用的位掩码*/
	struct dentry * root,/**<根目录的目录项*/
                  * pwd,/**<当前工作目录的目录项*/
                  * altroot;/**<模拟根目录的目录项（x86为NULL）*/
	struct vfsmount * rootmnt,/**<根目录的安装文件系统对象*/
                    * pwdmnt,/**<当前工作目录的安装文件系统对象*/
                    * altrootmnt;/**<模拟根目录的安装文件系统对象（x86为NULL）*/
};

#define INIT_FS {				\
	.count		= ATOMIC_INIT(1),	\
	.lock		= RW_LOCK_UNLOCKED,	\
	.umask		= 0022, \
}

extern void exit_fs(struct task_struct *);
extern void set_fs_altroot(void);
extern void set_fs_root(struct fs_struct *, struct vfsmount *, struct dentry *);
extern void set_fs_pwd(struct fs_struct *, struct vfsmount *, struct dentry *);
extern struct fs_struct *copy_fs_struct(struct fs_struct *);
extern void put_fs_struct(struct fs_struct *);

#endif /* _LINUX_FS_STRUCT_H */
