#include <linux/kernel.h>
#include <linux/syscalls.h>
#include <linux/mm.h>
#include <linux/wait.h>
#include <linux/init.h>
#include "my_queue_stats.h"

/* Userspace syscall signatures (in kernel SYSCALL_DEFINE1, pointers are __user) */
// long enter_wait_queue(int queue_id);                        /* 0 = success */
// long clean_wait_queue(int queue_id);                        /* 0 = success */
// long get_wait_queue_stats(struct my_queue_stats *stats);    /* 0 = success */
// long my_get_thread_kernel_info(void *user_buf);             /* > 0 = success (e.g. 1); 0 or negative = error */


#define NUM_WAIT_QUEUES	3
static wait_queue_head_t wait_queue[NUM_WAIT_QUEUES];

// event "version number" for each wait queue;
// will increment on each clean call.
static atomic64_t event_seq[NUM_WAIT_QUEUES];

// counter of times "clean_wait_queue" legally called
static atomic64_t wake_calls;

// counter of times each queue receives wake-up calls
static atomic_t q_woken_broadcast[NUM_WAIT_QUEUES];

// counter of times "enter_wait_queue" legally called
static atomic64_t wait_attempts;

// counter of times task returns from "wait_event"
static atomic64_t waiter_returns;

// counter of waiters in each queue
static atomic_t q_active[NUM_WAIT_QUEUES];


static bool qid_illegal(const int qid)
{
	return qid > NUM_WAIT_QUEUES || qid <= 0;
}


SYSCALL_DEFINE1(enter_wait_queue, int, queue_id)
{
	// check passed-in params first
	// return minus status code when queue_id illegal
	if(qid_illegal(queue_id)) {
		pr_err("wait queue %d does not exist\n", queue_id);
		return -EINVAL;
	}
	{
		const int queue_index = queue_id - 1;
		const s64 current_seq = atomic64_read(&event_seq[queue_index]);
		int ret;

		// queue id is legal, increase call counter
		atomic64_inc(&wait_attempts);
		atomic_inc(&q_active[queue_index]);

		/**
		 * threads waits until event_seq differs (queue clean called)
		 * interruptible: allow wake-up by signal
		 * return:
		 *	0, once wait condition satisfies; (no need to wait / after waiting)
		 *	else "-ERESTARTSYS", if interrupted by signal
		 */
		ret = wait_event_interruptible(
			wait_queue[queue_index],
			current_seq != atomic64_read(&event_seq[queue_index])
		);

		// increase counter (condition satisfied / interrupted by signal)
		atomic64_inc(&waiter_returns);
		atomic_dec(&q_active[queue_index]);

		return ret;
	}
}


SYSCALL_DEFINE1(clean_wait_queue, int, queue_id)
{
	// check passed-in params first
	// return minus status code when queue_id illegal
	if(qid_illegal(queue_id)) {
		pr_err("wait queue %d does not exist\n", queue_id);
		return -EINVAL;
	}
	{
		// init vars at block beginning
		const int queue_index = queue_id - 1;
		// increase version num of specified queue,
		// and wake up all waiters in that queue.
		atomic64_inc(&event_seq[queue_index]);
		// queue id is legal, increase counter
		atomic64_inc(&wake_calls);

		// wake up all tasks in specified queue
		wake_up_all(&wait_queue[queue_index]);

		// increase counter
		atomic_inc(&q_woken_broadcast[queue_index]);
	}
	return 0;
}

SYSCALL_DEFINE1(get_wait_queue_stats, struct my_queue_stats __user *, stats)
{
	// for calculating `active_waiters`,
	// we have to keep a current snapshot
	u32 q_active_snapshot[NUM_WAIT_QUEUES] = {
		atomic_read(&q_active[0]),
		atomic_read(&q_active[1]),
		atomic_read(&q_active[2]),
	};

	/**
	 * cannot directly access user space vaddr in kernel,
	 * so creating a struct in kernel stack is required.
	 * fill in info and use `copy_to_user` to copy data to user space
	*/
	struct my_queue_stats q_stats_kernel = {
		.version = MY_QUEUE_STATS_VERSION,
		.size = sizeof(struct my_queue_stats),
		// get tid of "callers' PID namespace"
		.tid = task_pid_vnr(current),
		// get tgid of "callers' PID namespace"
		.tgid = task_tgid_vnr(current),
		.wait_attempts = atomic64_read(&wait_attempts),
		.waiter_returns =  atomic64_read(&waiter_returns),
		.wake_calls = atomic64_read(&wake_calls),
		// only 3 queues considered, following struct design
		.active_waiters = (u64) q_active_snapshot[0]
				+ (u64) q_active_snapshot[1]
				+ (u64) q_active_snapshot[2],
		.q_event_seq = {
			atomic64_read(&event_seq[0]),
			atomic64_read(&event_seq[1]),
			atomic64_read(&event_seq[2]),
		},
		.q_active = {
			q_active_snapshot[0],
			q_active_snapshot[1],
			q_active_snapshot[2],
		},
		.q_woken_broadcast = {
			atomic_read(&q_woken_broadcast[0]),
			atomic_read(&q_woken_broadcast[1]),
			atomic_read(&q_woken_broadcast[2]),
		}
	};

	// return bytes failed to copy, 0 meaning success
	unsigned long ret = copy_to_user(
		stats,
		&q_stats_kernel,
		sizeof(q_stats_kernel)
	);

	if (ret > 0) {
		pr_err("copy_to_user() returns %lu\n", ret);
		return -EFAULT;
	}

	return 0;
}

SYSCALL_DEFINE1(my_get_thread_kernel_info, void __user *, user_buf)
{
	struct mm_struct *mm = current->mm;
	unsigned long ret;

	if (!mm) {
		pr_err("mm reference error\n");
		return -EFAULT;
	}

	/**
	 * cannot directly access user space vaddr in kernel,
	 * so creating a struct in kernel stack is required.
	 * fill in info and use `copy_to_user` to copy data to user space
	*/
	ret = copy_to_user(
		user_buf,
		&(struct my_thread_info_record) {
			.pid = task_pid_vnr(current),
			.tgid = task_tgid_vnr(current),
			.process_descriptor_address = current, // *task_struct
			.kernel_mode_stack_address = task_stack_page(current),
			.pgd_table_address = mm->pgd,
		},
		sizeof(struct my_thread_info_record)
	);

	if (ret > 0) {
		pr_err("copy_to_user() returns %lu\n", ret);
		return -EFAULT;
	}

	// return positive num indicating success
	return 1;
}

static int __init init_queue(void)
{
	int i;
	for(i = 0;i < 3;++ i) {
		init_waitqueue_head(&wait_queue[i]);
		atomic64_set(&event_seq[i], 0);
		atomic_set(&q_woken_broadcast[i], 0);
		atomic_set(&q_active[i], 0);
	}
	atomic64_set(&wait_attempts, 0);
	atomic64_set(&waiter_returns, 0);
	atomic64_set(&wake_calls, 0);
	return 0;
}

// execute "init_queue" on kernel startup
core_initcall(init_queue);
