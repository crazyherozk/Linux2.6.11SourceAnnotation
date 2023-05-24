/*
 * inode.c - basic inode and dentry operations.
 *
 * sysfs is Copyright (c) 2001-3 Patrick Mochel
 *
 * Please see Documentation/filesystems/sysfs.txt for more information.
 */

#undef DEBUG 

#include <linux/pagemap.h>
#include <linux/namei.h>
#include <linux/backing-dev.h>
#include "sysfs.h"

extern struct super_block * sysfs_sb;

static struct address_space_operations sysfs_aops = {
	.readpage	= simple_readpage,
	.prepare_write	= simple_prepare_write,
	.commit_write	= simple_commit_write
};

static struct backing_dev_info sysfs_backing_dev_info = {
	.ra_pages	= 0,	/* No readahead */
	.memory_backed	= 1,	/* Does not contribute to dirty memory */
};

struct inode * sysfs_new_inode(mode_t mode)
{
	struct inode * inode = new_inode(sysfs_sb);
	if (inode) {
		inode->i_mode = mode;
		inode->i_uid = 0;
		inode->i_gid = 0;
		inode->i_blksize = PAGE_CACHE_SIZE;
		inode->i_blocks = 0;
		inode->i_atime = inode->i_mtime = inode->i_ctime = CURRENT_TIME;
		/*后备设备的映射到页的方法，sysfs 的后备就是内存*/
		inode->i_mapping->a_ops = &sysfs_aops;
		inode->i_mapping->backing_dev_info = &sysfs_backing_dev_info;
	}
	return inode;
}

/**
 * 为 dentry 创建 inode ，并使用 init 回调进行初始化
 * 然后将 dentry 实例化 ， 同时更新 dentry 父节点的 inode 的时间属性
 */
int sysfs_create(struct dentry * dentry, int mode, int (*init_inode_cb)(struct inode *))
{
	int error = 0;
	struct inode * inode = NULL;

	if (!dentry)
		return -ENOENT;
	if (dentry->d_inode)
		return -EEXIST;
	if (!(inode = sysfs_new_inode(mode)))
		return -ENOMEM;

	/*更新父节点*/
	if (dentry->d_parent && dentry->d_parent->d_inode) {
		struct inode *p_inode = dentry->d_parent->d_inode;
		p_inode->i_mtime = p_inode->i_ctime = CURRENT_TIME;
	}

	/*初始化 inode 的文件操作回调函数*/
	if (init_inode_cb)
		error = init_inode_cb(inode);
	if (!error) {
		/*将目录项与节点关联*/
		d_instantiate(dentry, inode);
		/*目录的目录项是非延迟的，他的路径需要释放引用*/
		if (S_ISDIR(mode))
			dget(dentry);  /* pin only directory dentry in core */
	} else
		iput(inode);
	return error;
}
/**
 * 实质在 VFS 目录项树中查找
 */
struct dentry * sysfs_get_dentry(struct dentry * parent, const char * name)
{
	struct qstr qstr;

	qstr.name = name;
	qstr.len = strlen(name);
	qstr.hash = full_name_hash(name,qstr.len);
	return lookup_hash(&qstr,parent);
}

/**
 * Get the name for corresponding element represented by the given sysfs_dirent
 */
const unsigned char * sysfs_get_name(struct sysfs_dirent *sd)
{
	struct attribute * attr;
	struct bin_attribute * bin_attr;
	struct sysfs_symlink  * sl;

	if (!sd || !sd->s_element)
		BUG();

	switch (sd->s_type) {
		case SYSFS_DIR:
			/* Always have a dentry so use that */
			return sd->s_dentry->d_name.name;

		case SYSFS_KOBJ_ATTR:
			attr = sd->s_element;
			return attr->name;

		case SYSFS_KOBJ_BIN_ATTR:
			bin_attr = sd->s_element;
			return bin_attr->attr.name;

		case SYSFS_KOBJ_LINK:
			sl = sd->s_element;
			return sl->link_name;
	}
	return NULL;
}


/**
 * 仅仅丢弃 未在 dcache 和 没有关联 的目录项
 * 并更新父目录的时间戳同时释放对 父inode 的链接数
 * Unhashes the dentry corresponding to given sysfs_dirent
 * Called with parent inode's i_sem held.
 */
void sysfs_drop_dentry(struct sysfs_dirent * sd, struct dentry * parent)
{
	struct dentry * dentry = sd->s_dentry;

	if (dentry) {
		spin_lock(&dcache_lock);
		if (!d_unhashed(dentry) || !dentry->d_inode)) {
			/* 由于 sd->s_dentry 没有持有引用计数，所有在 simple_unlink() 之前需要
			 * 获取一次引用计数 */
			dget_locked(dentry);
			/*从 dcache 中移除*/
			__d_drop(dentry);
			spin_unlock(&dcache_lock);
			simple_unlink(parent->d_inode, dentry);
		} else
			spin_unlock(&dcache_lock);
	}
}

/**
 * 移除目录中的一个项目
 * @param parent_dir 父目录项
 * @param name 被移除项目的名字
 */
void sysfs_hash_and_remove(struct dentry * parent_dir, const char * name)
{
	struct sysfs_dirent * sd;
	struct sysfs_dirent * parent_sd = parent_dir->d_fsdata;

	down(&parent_dir->d_inode->i_sem);
	list_for_each_entry(sd, &parent_sd->s_children, s_sibling) {
		if (!sd->s_element/*哑元，可能是文件 filep 中的光标*/)
			continue;
		if (!strcmp(sysfs_get_name(sd), name)) {
			list_del_init(&sd->s_sibling);
			sysfs_drop_dentry(sd, parent_dir);
			sysfs_put(sd);
			break;
		}
	}
	up(&parent_dir->d_inode->i_sem);
}


