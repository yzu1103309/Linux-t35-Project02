/* ========== Statistics (for official verifier) ========== */
SYSCALL_DEFINE1(get_wait_queue_stats, struct my_queue_stats __user *, u_stats)
{
	struct my_queue_stats k;
	__u64 total_active = 0;
	int i;

	if (!u_stats)
		return -EINVAL;

	memset(&k, 0, sizeof(k));

	/* Best-effort; not one atomic snapshot. Prefer returns <= attempts. */
	k.waiter_returns = (__u64)atomic64_read(&global_waiter_returns);
	smp_rmb();
	k.wait_attempts = (__u64)atomic64_read(&global_wait_attempts);
	k.wake_calls = (__u64)atomic64_read(&global_wake_calls);

	for (i = 0; i < MY_QUEUE_COUNT; i++) {
		int active = atomic_read(&custom_queues[i].active_waiters);

		if (unlikely(active < 0)) {
			pr_warn_once("my_queue: negative active_waiters q%d\n", i + 1);
			active = 0;
		}

		total_active += (__u64)active;
		k.q_active[i] = (__u32)active;
		k.q_woken_broadcast[i] =
			(__u32)atomic_read(&custom_queues[i].woken_broadcast);
		k.q_event_seq[i] =
			(__u64)atomic64_read(&custom_queues[i].event_seq);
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
