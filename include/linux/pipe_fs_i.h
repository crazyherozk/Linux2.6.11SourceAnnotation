#ifndef _LINUX_PIPE_FS_I_H
#define _LINUX_PIPE_FS_I_H

#define PIPEFS_MAGIC 0x50495045

#define PIPE_BUFFERS (16)

struct pipe_buf_operations;
struct pipe_buffer {
	struct page *page; /**< 关联数据的页描述符*/
	unsigned int offset,/**<页内偏移*/ len;/**<页内数据量*/
	struct pipe_buf_operations *ops;/**<操作回调，没有数据时为空*/
};

/**@see anon_pipe_buf_ops
 * 为了访问页中的数据，需要映射页到页表
 */
struct pipe_buf_operations {
	int can_merge; /*是否可以合并小于PAGE_SIZE数据到当前缓存页中*/
	void * (*map)(struct file *, struct pipe_inode_info *, struct pipe_buffer *);
	void (*unmap)(struct pipe_inode_info *, struct pipe_buffer *);
	void (*release)(struct pipe_inode_info *, struct pipe_buffer *);
};

/**@see pipe_new()
 *@see read_pipe_fops
 *@see write_pipe_fops
 */
struct pipe_inode_info {
	wait_queue_head_t wait;
	unsigned int nrbufs,/**<待读数据的缓冲区数*/
				curbuf;/**<待读数据的当前缓冲区索引*/
	struct pipe_buffer bufs[PIPE_BUFFERS];/**< 缓冲区描述符，环形缓冲*/
	struct page *tmp_page;/**< 高速缓存页描述符，写时设置，读完时释放*/
	unsigned int start; /**<管道缓冲区读位置*/
	unsigned int readers;/**<读进程标志*/
	unsigned int writers;/**<写进程标志*/
	unsigned int waiting_writers;/**<在wait上等待写进程数目*/
	unsigned int r_counter;/**<等待读进程数目*/
	unsigned int w_counter;/**<等待写进程数目*/
	struct fasync_struct *fasync_readers;/**<通过信号进程异步I/O通知*/
	struct fasync_struct *fasync_writers;/**<通过信号进程异步I/O通知*/
};

/* Differs from PIPE_BUF in that PIPE_SIZE is the length of the actual
   memory allocation, whereas PIPE_BUF makes atomicity guarantees.  */
#define PIPE_SIZE		PAGE_SIZE

#define PIPE_SEM(inode)		(&(inode).i_sem)
#define PIPE_WAIT(inode)	(&(inode).i_pipe->wait)
#define PIPE_BASE(inode)	((inode).i_pipe->base)
#define PIPE_START(inode)	((inode).i_pipe->start)
#define PIPE_LEN(inode)		((inode).i_pipe->len)
#define PIPE_READERS(inode)	((inode).i_pipe->readers)
#define PIPE_WRITERS(inode)	((inode).i_pipe->writers)
#define PIPE_WAITING_WRITERS(inode)	((inode).i_pipe->waiting_writers)
#define PIPE_RCOUNTER(inode)	((inode).i_pipe->r_counter)
#define PIPE_WCOUNTER(inode)	((inode).i_pipe->w_counter)
#define PIPE_FASYNC_READERS(inode)     (&((inode).i_pipe->fasync_readers))
#define PIPE_FASYNC_WRITERS(inode)     (&((inode).i_pipe->fasync_writers))

/* Drop the inode semaphore and wait for a pipe event, atomically */
void pipe_wait(struct inode * inode);

struct inode* pipe_new(struct inode* inode);
void free_pipe_info(struct inode* inode);

#endif
