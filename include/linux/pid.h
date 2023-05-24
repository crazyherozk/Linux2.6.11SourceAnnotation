#ifndef _LINUX_PID_H
#define _LINUX_PID_H

enum pid_type
{
	PIDTYPE_PID,//进程
	PIDTYPE_TGID,//线程组
	PIDTYPE_PGID,//进程组
	PIDTYPE_SID,//会话组
	PIDTYPE_MAX
};

struct pid
{
	/* Try to keep pid_chain in the same cacheline as nr for find_pid */
	int nr;/**< 进程(组)的pid值，作为Hash表的key存在，
			* 所有 pid_list 中的子节点中 这个 字段 都是一致的，
            * 因为当组首进程被杀死时，其他成员作为组内首进程存在，nr要成为Key用于比较
            */
	struct hlist_node pid_chain;/**< 链接到hash表中的节点*/
	/* list of pids with the same nr, only one of them is in the hash */
	struct list_head pid_list;/**< 进程组/线程组/回话组中的成员链表头节点*/
};

#define pid_task(elem, type) \
	list_entry(elem, struct task_struct, pids[type].pid_list)

/*
 * attach_pid() and detach_pid() must be called with the tasklist_lock
 * write-held.
 */
extern int FASTCALL(attach_pid(struct task_struct *task, enum pid_type type, int nr));

extern void FASTCALL(detach_pid(struct task_struct *task, enum pid_type));

/*
 * look up a PID in the hash table. Must be called with the tasklist_lock
 * held.
 */
extern struct pid *FASTCALL(find_pid(enum pid_type, int));

extern int alloc_pidmap(void);
extern void FASTCALL(free_pidmap(int));
extern void switch_exec_pids(struct task_struct *leader, struct task_struct *thread);

/**
 * 遍历Hash表中对应节点中的链表上的成员
 * @param who 进程组PID
 * @param type 进程组type
 * @param task 临时task_t类型变量，用于标示找到的进程组的进程
 */
#define do_each_task_pid(who, type, task)				\
	do { \
		if ((task = find_task_by_pid_type(type, who))) {	/* 查找到链表中的第一个*/\
			prefetch((task)->pids[type].pid_list.next);		\
			do {

#define while_each_task_pid(who, type, task)				\
			} while (task = pid_task((task)->pids[type].pid_list.next, type),	/* 查找到链表中的下一个*/	\
				prefetch((task)->pids[type].pid_list.next),	\
				hlist_unhashed(&(task)->pids[type].pid_chain));	/*如果下一个链表又在Hash表上，则已遍历完成*/\
		}	\
	} while (0)

#endif /* _LINUX_PID_H */
