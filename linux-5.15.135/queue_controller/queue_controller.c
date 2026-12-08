#include <linux/kernel.h>
#include <linux/syscalls.h>
#include <linux/wait.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <linux/mm_types.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/sched/task_stack.h>
#include "my_queue_stats.h"

/* Userspace syscall signatures (in kernel SYSCALL_DEFINE1, pointers are __user) */
// long enter_wait_queue(int queue_id);	/* 0 = success */
// long clean_wait_queue(int queue_id);	/* 0 = success */
// long get_wait_queue_stats(struct my_queue_stats *stats);	/* 0 = success */
// long my_get_thread_kernel_info(void *user_buf);	 /* > 0 = success (e.g. 1); 0 or negative = error */


struct WQ {
	wait_queue_head_t  wait_queue[3];
	atomic64_t wait_attempts;
	atomic64_t waiter_returns;
	atomic_t q_active[3];
	atomic_t q_woken_broadcast[3];
	atomic64_t q_event_seq[3];
};

static struct WQ my_queue;


SYSCALL_DEFINE1(enter_wait_queue, int, queue_id)
{
	int reg;
	__u64 wait_id;

	if (queue_id < 1 || queue_id > 3)
		return -EINVAL;
	queue_id -= 1;

	wait_id = atomic64_read(&my_queue.q_event_seq[queue_id]);
	atomic64_inc(&my_queue.wait_attempts);
	atomic_inc(&my_queue.q_active[queue_id]);
	reg = wait_event_interruptible(my_queue.wait_queue[queue_id], wait_id != atomic64_read(&my_queue.q_event_seq[queue_id]));
	atomic_dec(&my_queue.q_active[queue_id]);
	atomic64_inc(&my_queue.waiter_returns);
	return reg;
}


SYSCALL_DEFINE1(clean_wait_queue, int, queue_id)
{
	if (queue_id < 1 || queue_id > 3)
		return -EINVAL;
	queue_id -= 1;

	atomic64_inc(&my_queue.q_event_seq[queue_id]);
	atomic_inc(&my_queue.q_woken_broadcast[queue_id]);
	wake_up_all(&my_queue.wait_queue[queue_id]);

	return 0;
}

SYSCALL_DEFINE1(get_wait_queue_stats, struct my_queue_stats __user *, u_stats)
{
	struct my_queue_stats k;
	__u64 total_active = 0;
	int i;

	if (!u_stats)
		return -EINVAL;

	memset(&k, 0, sizeof(k));
	
	/* Best-effort; not one atomic snapshot. Prefer returns <= attempts. */
	k.waiter_returns = (__u64)atomic64_read(&my_queue.waiter_returns);
	smp_rmb();
	k.wait_attempts = (__u64)atomic64_read(&my_queue.wait_attempts);
	k.wake_calls = 0;

	for (i = 0; i < 3; i++) {
		int active = atomic_read(&my_queue.q_active[i]);

		if (unlikely(active < 0)) {
			pr_warn_once("my_queue: negative active_waiters q%d\n", i + 1);
			active = 0;
		}

		total_active += (__u64)active;
		k.q_active[i] = (__u32)active;
		k.q_woken_broadcast[i] =
			(__u32)atomic_read(&my_queue.q_woken_broadcast[i]);
		k.q_event_seq[i] =
			(__u64)atomic64_read(&my_queue.q_event_seq[i]);
		k.wake_calls +=
		k.q_woken_broadcast[i];
	}

	k.version = MY_QUEUE_STATS_VERSION;
	k.size = (__u32)sizeof(k);
	k.tid = (__u32)task_pid_vnr(current);
	k.tgid = (__u32)task_tgid_vnr(current);
	k.active_waiters = total_active;

	if (copy_to_user(u_stats, &k, sizeof(k)))
		return -EFAULT;

	return 0;
}

SYSCALL_DEFINE1(my_get_thread_kernel_info, struct my_thread_info_record __user *, u_info)
{
	struct my_thread_info_record info;
	struct mm_struct *mm;

	memset(&info, 0, sizeof(info));
	mm = current->mm ? current->mm : current->active_mm;

	if (!u_info)
		return -EINVAL;
	if (mm)
		info.pgd_table_address = mm->pgd;

	info.pid = task_pid_vnr(current);
	info.tgid = task_tgid_vnr(current);
	info.process_descriptor_address = (void *)current;
	info.kernel_mode_stack_address = task_stack_page(current);

	if (copy_to_user(u_info, &info, sizeof(info)))
		return -EFAULT;
	return 1;
}


static int __init init_queue(void)
{
	int i;

	for (i = 0; i < 3; ++i) {
		init_waitqueue_head(&my_queue.wait_queue[i]);

		atomic_set(&my_queue.q_active[i], 0);
		atomic_set(&my_queue.q_woken_broadcast[i], 0);
		atomic64_set(&my_queue.q_event_seq[i], 0);
	}

	atomic64_set(&my_queue.wait_attempts, 0);
	atomic64_set(&my_queue.waiter_returns, 0);

	return 0;
}
core_initcall(init_queue);
