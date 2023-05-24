/*
 * fs/sysfs/group.c - Operations for adding/removing multiple files at once.
 *
 * Copyright (c) 2003 Patrick Mochel
 * Copyright (c) 2003 Open Source Development Lab
 *
 * This file is released undert the GPL v2. 
 *
 */

#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/dcache.h>
#include <linux/err.h>
#include "sysfs.h"


static void remove_files(struct dentry * parent_dir,
			 const struct attribute_group * grp)
{
	struct attribute *const* attr;

	for (attr = grp->attrs; *attr; attr++)
		sysfs_hash_and_remove(parent_dir,(*attr)->name);
}

static int create_files(struct dentry * parent_dir,
			const struct attribute_group * grp)
{
	struct attribute *const* attr;
	int error = 0;

	for (attr = grp->attrs; *attr && !error; attr++) {
		error = sysfs_add_file(parent_dir, *attr, SYSFS_KOBJ_ATTR);
	}
	if (error)
		remove_files(parent_dir,grp);
	return error;
}

/**
 * 1. 使用 grp 的名字 在 kobj 对应的 sysfs 目录中 创建一个子目录
 * 并将 grp 中的 attribute 数组当做一堆文件，并在这个子目录中
 * 创建 sysfs 文件。
 * 2. 如果 grp 是匿名的则直接在 kobj 对应的目录中创建文件  */
int sysfs_create_group(struct kobject * kobj, 
		       const struct attribute_group * grp)
{
	struct dentry * dir;
	int error;

	BUG_ON(!kobj || !kobj->dentry);

	if (grp->name) {
		/*创建子目录*/
		error = sysfs_create_subdir(kobj,grp->name,&dir);
		if (error)
			return error;
	} else
		dir = kobj->dentry;
	dir = dget(dir);
	if ((error = create_files(dir,grp))) {
		if (grp->name)
			sysfs_remove_subdir(dir);
	}
	dput(dir);
	return error;
}

/**
 * 将 kobj 下的 所有对应 grp 中 attr 全部移除
 */
void sysfs_remove_group(struct kobject * kobj, 
			const struct attribute_group * grp)
{
	struct dentry * dir;

	if (grp->name)
		dir = sysfs_get_dentry(kobj->dentry,grp->name);
	else
		dir = dget(kobj->dentry);

	remove_files(dir,grp);
	if (grp->name)
		sysfs_remove_subdir(dir);
	/* release the ref. taken in this routine */
	dput(dir);
}


EXPORT_SYMBOL_GPL(sysfs_create_group);
EXPORT_SYMBOL_GPL(sysfs_remove_group);
