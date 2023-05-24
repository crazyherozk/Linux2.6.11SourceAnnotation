/*
 * Wrapper functions for accessing the file_struct fd array.
 */

#ifndef __LINUX_FILE_H
#define __LINUX_FILE_H

#include <asm/atomic.h>
#include <linux/posix_types.h>
#include <linux/compiler.h>
#include <linux/spinlock.h>

/*
 * The default fd array needs to be at least BITS_PER_LONG,
 * as this is the granularity returned by copy_fdset().
 */
#define NR_OPEN_DEFAULT BITS_PER_LONG

/*
 * Open file table structure
 * 描述打开的文件表描述符
 */
struct files_struct {
        atomic_t count; /**< 进程对其的引用计数*/
        spinlock_t file_lock;     /**< 保护文件表 Protects all the below members.  Nests inside tsk->alloc_lock */
        int max_fds;/**<当前fd的数组大小*/
        int max_fdset;/**<当前open_fds的位图大小*/
        int next_fd;/**<下一个分配的描述符*/
        struct file ** fd;      /**< 文件表，文件对象集合，原始指向 fd_array[]，
                                 * 如果不够再动态分配一个新的数组，数组大小为max_fds，
                                 * 数组的索引就是文件描述符
                                 * current fd array */
        fd_set *close_on_exec;
        fd_set *open_fds;/**<当前打开的文件描述符集合，参见fd字段的用法*/
        fd_set close_on_exec_init;
        fd_set open_fds_init;/**< 初始化打开的文件描述符集合，参见f_array[]字段的用法*/
        struct file * fd_array[NR_OPEN_DEFAULT];
};

extern void FASTCALL(__fput(struct file *));
extern void FASTCALL(fput(struct file *));

static inline void fput_light(struct file *file, int fput_needed)
{
	if (unlikely(fput_needed))
		fput(file);
}

extern struct file * FASTCALL(fget(unsigned int fd));
extern struct file * FASTCALL(fget_light(unsigned int fd, int *fput_needed));
extern void FASTCALL(set_close_on_exec(unsigned int fd, int flag));
extern void put_filp(struct file *);
extern int get_unused_fd(void);
extern void FASTCALL(put_unused_fd(unsigned int fd));
struct kmem_cache_s;
extern void filp_ctor(void * objp, struct kmem_cache_s *cachep, unsigned long cflags);
extern void filp_dtor(void * objp, struct kmem_cache_s *cachep, unsigned long dflags);

extern struct file ** alloc_fd_array(int);
extern void free_fd_array(struct file **, int);

extern fd_set *alloc_fdset(int);
extern void free_fdset(fd_set *, int);

extern int expand_files(struct files_struct *, int nr);

static inline struct file * fcheck_files(struct files_struct *files, unsigned int fd)
{
    return (fd < files->max_fds) ? files->fd[fd] : NULL;
}

/*
 * Check whether the specified fd has an open file.
 */
#define fcheck(fd)	fcheck_files(current->files, fd)

extern void FASTCALL(fd_install(unsigned int fd, struct file * file));

struct task_struct;

struct files_struct *get_files_struct(struct task_struct *);
void FASTCALL(put_files_struct(struct files_struct *fs));

#endif /* __LINUX_FILE_H */
