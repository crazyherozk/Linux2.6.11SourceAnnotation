#ifndef _LINUX_NAMEI_H
#define _LINUX_NAMEI_H

#include <linux/linkage.h>

struct vfsmount;

struct open_intent {
	int	flags;
	int	create_mode;
};

enum { MAX_NESTED_LINKS = 5 };

struct nameidata {
	struct dentry	*dentry;/**< 目录项对象 ，解析到（感兴趣的）最后一个分量对应的*/
	struct vfsmount *mnt;/**< 已安装文件系统对象，解析到（感兴趣的）最后一个分量对应的*/
	struct qstr	last;/**< 路径名的最后一个分量， LOOKUP_PARENT 时有效，并且 dentry/mnt 是父目录的信息*/
	unsigned int	flags;/**< 查找标志*/
	int		last_type;/**< 最后一个分量的类型*/
	unsigned	depth;/**< 符号链接的嵌套级别*/
	char *saved_names[MAX_NESTED_LINKS + 1];/**< 与嵌套符号链接关联的路径名数据组*/

	/* Intent data */
	union {
		struct open_intent open;/**< 如何访问文件*/
	} intent;
};

/*
 * Type of the last component on LOOKUP_PARENT
 */
enum {
    LAST_NORM,/**< 普通文件/目录*/
    LAST_ROOT,/**< 整个路径名是"/"*/
    LAST_DOT,/**< 是"."*/
    LAST_DOTDOT,/**< 是".."*/
    LAST_BIND/**< 是链接到特殊文件系统的符号链接*/
};

/*
 * The bitmask for a lookup event:
 *  - follow links at the end
 *  - require a directory
 *  - ending slashes ok even for nonexistent files
 *  - internal "there are more path compnents" flag
 *  - locked when lookup done with dcache_lock held
 */
#define LOOKUP_FOLLOW		 1/*如果最后一个分量是符号链接，则解释这个符号链接*/
#define LOOKUP_DIRECTORY	 2/*最后一个分量必须是目录*/
#define LOOKUP_CONTINUE		 4/*本路径中还有文件名要检查*/
#define LOOKUP_PARENT		16/*查找最后一个分量所在的目录*/
#define LOOKUP_NOALT		32/*不考虑模拟目录（x86没有使用）*/
/*
 * Intent data
 */
#define LOOKUP_OPEN		(0x0100)/*试图打开一个文件*/
#define LOOKUP_CREATE		(0x0200)/*试图创建一个文件（如果不存在）*/
#define LOOKUP_ACCESS		(0x0400)/*试图检查文件权限*/

extern int FASTCALL(__user_walk(const char __user *, unsigned, struct nameidata *));
#define user_path_walk(name,nd) \
	__user_walk(name, LOOKUP_FOLLOW, nd)
#define user_path_walk_link(name,nd) \
	__user_walk(name, 0, nd)
extern int FASTCALL(path_lookup(const char *, unsigned, struct nameidata *));
extern int FASTCALL(path_walk(const char *, struct nameidata *));
extern int FASTCALL(link_path_walk(const char *, struct nameidata *));
extern void path_release(struct nameidata *);
extern void path_release_on_umount(struct nameidata *);

extern struct dentry * lookup_one_len(const char *, struct dentry *, int);
extern struct dentry * lookup_hash(struct qstr *, struct dentry *);

extern int follow_down(struct vfsmount **, struct dentry **);
extern int follow_up(struct vfsmount **, struct dentry **);

extern struct dentry *lock_rename(struct dentry *, struct dentry *);
extern void unlock_rename(struct dentry *, struct dentry *);

static inline void nd_set_link(struct nameidata *nd, char *path)
{
	nd->saved_names[nd->depth] = path;
}

static inline char *nd_get_link(struct nameidata *nd)
{
	return nd->saved_names[nd->depth];
}

#endif /* _LINUX_NAMEI_H */
