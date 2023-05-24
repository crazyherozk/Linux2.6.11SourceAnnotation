/*
 * dir.c - Operations for sysfs directories.
 */

#undef DEBUG

#include <linux/fs.h>
#include <linux/mount.h>
#include <linux/module.h>
#include <linux/kobject.h>
#include "sysfs.h"

DECLARE_RWSEM(sysfs_rename_sem);

/**
 * 由于 VFS 目录项持有 sysfs 的目录项的指针，所有需要一个回调来处理
 */
static void sysfs_d_iput(struct dentry * dentry, struct inode * inode)
{
	struct sysfs_dirent * sd = dentry->d_fsdata;

	if (sd) {
		BUG_ON(sd->s_dentry != dentry);
		sd->s_dentry = NULL;
		sysfs_put(sd);
	}
	iput(inode);
}

static struct dentry_operations sysfs_dentry_ops = {
	.d_iput		= sysfs_d_iput,
};

/**
 * Allocates a new sysfs_dirent and links it to the parent sysfs_dirent
 * 创建一个 sysfs 的目录项，并将其插入到 目录树中
 */
static struct sysfs_dirent * sysfs_new_dirent(struct sysfs_dirent * parent_sd,
						void * element)
{
	struct sysfs_dirent * sd;

	sd = kmem_cache_alloc(sysfs_dir_cachep, GFP_KERNEL);
	if (!sd)
		return NULL;

	memset(sd, 0, sizeof(*sd));
	atomic_set(&sd->s_count, 1);
	INIT_LIST_HEAD(&sd->s_children);
	list_add(&sd->s_sibling, &parent_sd->s_children);
	sd->s_element = element;

	return sd;
}

/**创建 sysfs 文件系统的目录项，注意与 VFS 目录项区别开来*/
int sysfs_make_dirent(struct sysfs_dirent * parent_sd, struct dentry * dentry,
			void * element, umode_t mode, int type)
{
	struct sysfs_dirent * sd;

	/*分配 sysfs_dirent 并嫁接到 文件系统 树中*/
	sd = sysfs_new_dirent(parent_sd, element);
	if (!sd)
		return -ENOMEM;

	sd->s_mode = mode;
	sd->s_type = type;
	sd->s_dentry = dentry;
	if (dentry) {
		dentry->d_fsdata = sysfs_get(sd);
		dentry->d_op = &sysfs_dentry_ops;
	}

	return 0;
}

static int init_dir_inode(struct inode * inode)
{
	inode->i_op = &sysfs_dir_inode_operations;
	inode->i_fop = &sysfs_dir_operations;

	/* directory inodes start off with i_nlink == 2 (for "." entry) */
	inode->i_nlink++;
	return 0;
}

static int init_file_inode(struct inode * inode)
{
	inode->i_size = PAGE_SIZE;
	inode->i_fop = &sysfs_file_operations;
	return 0;
}

static int init_binfile_inode(struct inode * inode)
{
	//inode->i_size = bin_attr->size;
	inode->i_fop = &bin_fops;
	return 0;
}

static int init_symlink_inode(struct inode * inode)
{
	inode->i_op = &sysfs_symlink_inode_operations;
	return 0;
}

/**
 * 在 parent 目录项中创建 VFS 目录项，并创建 sysfs 目录
 * 目录元素为 kobject
 */
static int create_dir(struct kobject * kobj, struct dentry * parent,
		      const char * n, struct dentry ** subdir)
{
	int error;
	umode_t mode = S_IFDIR| S_IRWXU | S_IRUGO | S_IXUGO;

	down(&parent->d_inode->i_sem);
	/*创建/查找目录项，并关联到父目录项中，再插入到 dcache 哈希表中*/
	*subdir = sysfs_get_dentry(parent,n);
	if (!IS_ERR(*subdir)) {
		/* 创建一个关联的 inode 对象，使用 sysfs_sb 来初始化
		 * 目录是否新建根据 dentry->d_inode 来判断
		 */
		error = sysfs_create(*subdir, mode, init_dir_inode);
		if (!error) {
			/*创建 sysfs 文件系统的目录，注意与 VFS 目录项区别开来 */
			error = sysfs_make_dirent(parent->d_fsdata, *subdir, kobj, mode, SYSFS_DIR);
			if (!error) {
				parent->d_inode->i_nlink++;
				(*subdir)->d_op = &sysfs_dentry_ops;
				d_rehash(*subdir);
			}
		}
		if (error && (error != -EEXIST)) {
			/*发生了错误，但是是新创建的，需要从 dcache 中删除*/
			d_drop(*subdir);
		}
		/*如果成功 sysfs_create() 额外的增加了引用计数，不会被释放*/
		dput(*subdir);
	} else
		error = PTR_ERR(*subdir);
	up(&parent->d_inode->i_sem);
	return error;
}


/** 将 kobject 作为目录类型，并在其中创建一个子目录项 */
int sysfs_create_subdir(struct kobject * k, const char * n, struct dentry ** d)
{
	return create_dir(k,k->dentry,n,d);
}

/**
 *	sysfs_create_dir - create a directory for an object.
 *	@parent:	parent parent object.
 *	@kobj:		object we're creating directory for.
 * 为 kobject 在 VFS 中创建目录项，并在 sysfs 文件系统中 创建目录 sysfs_dirent
 * kobject 的指针存储在 sysfs_dirent 目录对象中
 */
int sysfs_create_dir(struct kobject * kobj)
{
	struct dentry * dentry = NULL;
	struct dentry * parent;
	int error = 0;

	BUG_ON(!kobj);

	if (kobj->parent)
		parent = kobj->parent->dentry;
	else if (sysfs_mount && sysfs_mount->mnt_sb)
		/*顶级 subsystem 目录*/
		parent = sysfs_mount->mnt_sb->s_root;
	else
		return -EFAULT;

	error = create_dir(kobj,parent,kobject_name(kobj),&dentry);
	if (!error)
		kobj->dentry = dentry;
	return error;
}

/* attaches attribute's sysfs_dirent to the dentry corresponding to the
 * attribute file
 */
static int sysfs_attach_attr(struct sysfs_dirent * sd, struct dentry * dentry)
{
	int error;
	struct attribute * attr = sd->s_element;
	int (* init_inode_cb) (struct inode *) = init_file_inode;

	if (sd->s_type & SYSFS_KOBJ_BIN_ATTR) {
		//attr = &((struct bin_attribute*)attr)->attr;
		init_inode_cb = init_binfile_inode;
	}

	error = sysfs_create(dentry, (attr->mode & S_IALLUGO) | S_IFREG, init_inode_cb);
	if (error)
		return error;

	if (sd->s_type & SYSFS_KOBJ_BIN_ATTR)
		dentry->d_inode->i_size = container_of(
			attr, struct bin_attribute, attr)->size;

	dentry->d_op = &sysfs_dentry_ops;
	dentry->d_fsdata = sysfs_get(sd);
	sd->s_dentry = dentry;
	/*插入到 dcache 中*/
	d_rehash(dentry);

	return 0;
}

static int sysfs_attach_link(struct sysfs_dirent * sd, struct dentry * dentry)
{
	int err = sysfs_create(dentry, S_IFLNK|S_IRWXUGO, init_symlink_inode);
	if (err)
		return err;

	dentry->d_op = &sysfs_dentry_ops;
	dentry->d_fsdata = sysfs_get(sd);
	sd->s_dentry = dentry;
	d_rehash(dentry);

	return 0;
}

/**
 * sysfs 文件系统的 目录的 inode 文件查找函数
 * 因为 sysfs 中的文件在被创建时，没有关联 VFS 的目录项
 * 所以不会在 VFS 目录树中出现，也不会在 dcache 中出现
 * 当使用 path_lookup() 解析到一个属于 sysfs 目录项分量时，
 * 在 dcache 中查找失败，就会调用 inode->i_op.lookup()
 * 进行 sysfs 文件的目录项状态，并关联 sysfs_direct 中的
 * attr 或 link
 * 对于 sys_open()（非创建）由于 sysfs 的目录的目录项一定在 dcache 中，所以不会走此路线
 * 而 sysfs 的 create_dir() （创建）什么也不做，仅仅返回NULL
 */
static struct dentry * sysfs_lookup(struct inode *dir, struct dentry *dentry,
				struct nameidata *nd)
{
	struct sysfs_dirent * parent_sd = dentry->d_parent->d_fsdata;
	struct sysfs_dirent * sd;
	int err = 0;

	list_for_each_entry(sd, &parent_sd->s_children, s_sibling) {
		if (sd->s_type & SYSFS_NOT_PINNED) {
			const unsigned char * name = sysfs_get_name(sd);

			if (strcmp(name, dentry->d_name.name))
				continue;

			/*延迟加载，将新建的 dentry 装载上 sysfs 的目录项数据*/
			if (sd->s_type & SYSFS_KOBJ_LINK)
				err = sysfs_attach_link(sd, dentry);
			else
				err = sysfs_attach_attr(sd, dentry);
			break;
		}
	}

	return ERR_PTR(err);
}

struct inode_operations sysfs_dir_inode_operations = {
	.lookup		= sysfs_lookup,
};

/**
 * 递减目录项和父目录项的引用计数以及他们关联 inode 的硬链接数和引用计数
 * 并保证如果是最后引用目录项，则会从 dcache 中删除
 */
static void remove_dir(struct dentry * d)
{
	struct dentry * parent = dget(d->d_parent);
	struct sysfs_dirent * sd;

	down(&parent->d_inode->i_sem);
	/*如果已被实例化则只是从 dcache 中删除*/
	d_delete(d);
	sd = d->d_fsdata;
 	list_del_init(&sd->s_sibling);
	sysfs_put(sd);
	/* 如果已经实例化，且没有包含任何子目录项那么 dentry 将递减一次引用
	 * 只要上层调用释放引用计数，这基本上就是销毁目录项
	 */
	if (d->d_inode)
		simple_rmdir(parent->d_inode,d);

	pr_debug(" o %s removing done (%d)\n",d->d_name.name,
		 atomic_read(&d->d_count));

	up(&parent->d_inode->i_sem);
	dput(parent);
}

void sysfs_remove_subdir(struct dentry * d)
{
	remove_dir(d);
}


/**
 * 移除 kobj 关联的 所有目录项
 *	sysfs_remove_dir - remove an object's directory.
 *	@kobj:	object. 
 *
 *	The only thing special about this is that we remove any files in 
 *	the directory before we remove the directory, and we've inlined
 *	what used to be sysfs_rmdir() below, instead of calling separately.
 */

void sysfs_remove_dir(struct kobject * kobj)
{
	struct dentry * dentry = dget(kobj->dentry);
	struct sysfs_dirent * parent_sd;
	struct sysfs_dirent * sd, * tmp;

	if (!dentry)
		return;

	pr_debug("sysfs %s: removing dir\n",dentry->d_name.name);
	down(&dentry->d_inode->i_sem);
	parent_sd = dentry->d_fsdata;
	/*遍历目录项中子目录项，删除所有的文件，但是保留子目录*/
	list_for_each_entry_safe(sd, tmp, &parent_sd->s_children, s_sibling) {
		/*跳过 filp 中的光标 和 sysfs 目录*/
		if (!sd->s_element || !(sd->s_type & SYSFS_NOT_PINNED))
			continue;
		/*一个 sysfs 文件，从目录中移除*/
		list_del_init(&sd->s_sibling);
		sysfs_drop_dentry(sd, dentry);
		sysfs_put(sd);
	}
	up(&dentry->d_inode->i_sem);

	remove_dir(dentry);
	/*
	 * Drop reference from dget() on entrance.
	 */
	dput(dentry);
}

int sysfs_rename_dir(struct kobject * kobj, const char *new_name)
{
	int error = 0;
	struct dentry * new_dentry, * parent;

	if (!strcmp(kobject_name(kobj), new_name))
		return -EINVAL;

	if (!kobj->parent)
		return -EINVAL;

	down_write(&sysfs_rename_sem);
	parent = kobj->parent->dentry;

	down(&parent->d_inode->i_sem);
    
    /*使用 查找来判断是否存在，不存在则创建*/
	new_dentry = sysfs_get_dentry(parent, new_name);
	if (!IS_ERR(new_dentry)) {
  		if (!new_dentry->d_inode) {
            /*目录项是新创建的*/
			error = kobject_set_name(kobj, "%s", new_name);
			if (!error) {
				d_add(new_dentry, NULL);
				d_move(kobj->dentry, new_dentry);
			}
			else
				d_drop(new_dentry);
		} else
			error = -EEXIST;
		dput(new_dentry);
	}
	up(&parent->d_inode->i_sem);	
	up_write(&sysfs_rename_sem);

	return error;
}

static int sysfs_dir_open(struct inode *inode, struct file *file)
{
	struct dentry * dentry = file->f_dentry;
	struct sysfs_dirent * parent_sd = dentry->d_fsdata;
	/* 创建一个哑元，当做光标，和防止关联的目录被删除？*/
	down(&dentry->d_inode->i_sem);
	file->private_data = sysfs_new_dirent(parent_sd, NULL);
	up(&dentry->d_inode->i_sem);

	return file->private_data ? 0 : -ENOMEM;

}

static int sysfs_dir_close(struct inode *inode, struct file *file)
{
	struct dentry * dentry = file->f_dentry;
	struct sysfs_dirent * cursor = file->private_data;

	/*删除光标*/
	down(&dentry->d_inode->i_sem);
	list_del_init(&cursor->s_sibling);
	up(&dentry->d_inode->i_sem);

	release_sysfs_dirent(cursor);

	return 0;
}

/* Relationship between s_mode and the DT_xxx types */
static inline unsigned char dt_type(struct sysfs_dirent *sd)
{
	return (sd->s_mode >> 12) & 15;
}

static int sysfs_readdir(struct file * filp, void * dirent, filldir_t filldir)
{
	struct dentry *dentry = filp->f_dentry;
	struct sysfs_dirent * parent_sd = dentry->d_fsdata;
	struct sysfs_dirent *cursor = filp->private_data;
	struct list_head *p, *q = &cursor->s_sibling;
	ino_t ino;
	int i = filp->f_pos;

	switch (i) {
		case 0:
			ino = dentry->d_inode->i_ino;
			if (filldir(dirent, ".", 1, i, ino, DT_DIR) < 0)
				break;
			filp->f_pos++;
			i++;
			/* fallthrough */
		case 1:
			ino = parent_ino(dentry);
			if (filldir(dirent, "..", 2, i, ino, DT_DIR) < 0)
				break;
			filp->f_pos++;
			i++;
			/* fallthrough */
		default:
			if (filp->f_pos == 2) {
				/*首次遍历，始终将光标重置在链表的第一个位置，
				 *然后从下一个开始遍历，因为在open() 之后新加入的子目录可能改变了
				 *光标的位置*/
				list_del(q);
				list_add(q, &parent_sd->s_children);
			}
			for (p=q->next; p!= &parent_sd->s_children; p=p->next) {
				struct sysfs_dirent *next;
				const char * name;
				int len;

				next = list_entry(p, struct sysfs_dirent, s_sibling);
				if (!next->s_element)
					continue;

				name = sysfs_get_name(next);
				len = strlen(name);
				if (next->s_dentry)
					ino = next->s_dentry->d_inode->i_ino;
				else
					ino = iunique(sysfs_sb, 2);

				if (filldir(dirent, name, len,
						filp->f_pos, ino, dt_type(next)) < 0)
					return 0;

				/* 作为光标，cursor 将永远处于下一个节点的前面
				 * 因为可能由于缓存不足而退出该循环 */
				list_del(q);
				list_add(q, p);
				p = q;
				filp->f_pos++;
			}
	}
	return 0;
}

static loff_t sysfs_dir_lseek(struct file * file, loff_t offset, int origin)
{
	struct dentry * dentry = file->f_dentry;

	down(&dentry->d_inode->i_sem);
	switch (origin) {
		case 1:
			offset += file->f_pos;
		case 0:
			if (offset >= 0)
				break;
		default:
			up(&file->f_dentry->d_inode->i_sem);
			return -EINVAL;
	}
	if (offset != file->f_pos) {
		file->f_pos = offset;
		if (file->f_pos >= 2) {
			struct sysfs_dirent *sd = dentry->d_fsdata;
			struct sysfs_dirent *cursor = file->private_data;
			struct list_head *p;
			loff_t n = file->f_pos - 2;

			list_del(&cursor->s_sibling);
			p = sd->s_children.next;
			while (n && p != &sd->s_children) {
				struct sysfs_dirent *next;
				next = list_entry(p, struct sysfs_dirent,
						   s_sibling);
				if (next->s_element)
					n--;
				p = p->next;
			}
			list_add_tail(&cursor->s_sibling, p);
		}
	}
	up(&dentry->d_inode->i_sem);
	return offset;
}

struct file_operations sysfs_dir_operations = {
	.open		= sysfs_dir_open,
	.release	= sysfs_dir_close,
	.llseek		= sysfs_dir_lseek,
	.read		= generic_read_dir,
	.readdir	= sysfs_readdir,
};

EXPORT_SYMBOL_GPL(sysfs_create_dir);
EXPORT_SYMBOL_GPL(sysfs_remove_dir);
EXPORT_SYMBOL_GPL(sysfs_rename_dir);

