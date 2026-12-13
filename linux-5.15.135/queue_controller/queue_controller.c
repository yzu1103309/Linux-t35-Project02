#include <linux/kernel.h>
#include <linux/syscalls.h>
#include <linux/sched.h>
#include <linux/sched/task_stack.h>
#include <linux/wait.h>
#include <linux/atomic.h>
#include <linux/uaccess.h>
#include <linux/mm_types.h>
#include <linux/string.h>
#include <linux/init.h>
#include "my_queue_stats.h"

#define NR_CHANNELS 3

struct wq_channel {
	wait_queue_head_t head;
	atomic64_t        seq;
	atomic_t          sleepers;
	atomic_t          broadcasts;
};

static struct wq_channel channels[NR_CHANNELS];

/* 全域統計 */
static atomic64_t stat_enter_calls;     /* 合法的 enter 呼叫次數 */
static atomic64_t stat_enter_returns;   /* enter 返回次數 (正常 + 被訊號打斷) */
static atomic64_t stat_clean_calls;     /* 成功的 clean 次數 */

/* queue_id (1..3) 轉成頻道指標;不合法回傳 NULL */
static struct wq_channel *channel_of(int queue_id)
{
	if (queue_id < 1 || queue_id > NR_CHANNELS)
		return NULL;
	return &channels[queue_id - 1];
}

static int __init wq_channels_init(void)
{
	int i;

	for (i = 0; i < NR_CHANNELS; i++) {
		init_waitqueue_head(&channels[i].head);   /* 就地初始化 */
		atomic64_set(&channels[i].seq, 0);
		atomic_set(&channels[i].sleepers, 0);
		atomic_set(&channels[i].broadcasts, 0);
	}
	atomic64_set(&stat_enter_calls, 0);
	atomic64_set(&stat_enter_returns, 0);
	atomic64_set(&stat_clean_calls, 0);
	return 0;
}
late_initcall(wq_channels_init);

/* ---------------------------------------------------------------
 * enter_wait_queue:睡到「下一次」廣播
 * --------------------------------------------------------------- */
SYSCALL_DEFINE1(enter_wait_queue, int, queue_id)
{
	struct wq_channel *ch = channel_of(queue_id);
	s64 start_seq;
	int err;

	if (!ch)
		return -EINVAL;		/* 不動任何狀態 */

	atomic64_inc(&stat_enter_calls);

	/* 先記下進場時的序號,再宣告自己在睡,順序不可對調 */
	start_seq = atomic64_read(&ch->seq);
	atomic_inc(&ch->sleepers);

	err = wait_event_interruptible(ch->head,
				       atomic64_read(&ch->seq) != start_seq);

	/* 不論正常醒來或被訊號打斷,離開前都要還原計數 */
	atomic_dec(&ch->sleepers);
	atomic64_inc(&stat_enter_returns);

	return err ? -EINTR : 0;
}

/* ---------------------------------------------------------------
 * clean_wait_queue:廣播,先改條件再喚醒
 * --------------------------------------------------------------- */
SYSCALL_DEFINE1(clean_wait_queue, int, queue_id)
{
	struct wq_channel *ch = channel_of(queue_id);

	if (!ch)
		return -EINVAL;

	atomic64_inc(&ch->seq);			/* 1. 先讓條件成立 */
	atomic_inc(&ch->broadcasts);
	atomic64_inc(&stat_clean_calls);

	wake_up_all(&ch->head);			/* 2. 再叫醒所有人 */
	return 0;
}

/* ---------------------------------------------------------------
 * get_wait_queue_stats:把計數器複製給使用者空間
 * --------------------------------------------------------------- */
SYSCALL_DEFINE1(get_wait_queue_stats, struct my_queue_stats __user *, u_stats)
{
	struct my_queue_stats out;
	u64 sleeping_total = 0;
	int i;

	if (!u_stats)
		return -EINVAL;

	memset(&out, 0, sizeof(out));

	/* 非單一瞬間的快照:先讀 returns 再讀 attempts,讓 returns <= attempts */
	out.waiter_returns = (u64)atomic64_read(&stat_enter_returns);
	smp_rmb();
	out.wait_attempts  = (u64)atomic64_read(&stat_enter_calls);
	out.wake_calls     = (u64)atomic64_read(&stat_clean_calls);

	for (i = 0; i < NR_CHANNELS; i++) {
		int n = atomic_read(&channels[i].sleepers);

		if (n < 0)
			n = 0;		/* 防呆:不回報負數 */

		sleeping_total       += (u64)n;
		out.q_active[i]       = (u32)n;
		out.q_woken_broadcast[i] = (u32)atomic_read(&channels[i].broadcasts);
		out.q_event_seq[i]    = (u64)atomic64_read(&channels[i].seq);
	}

	out.version        = MY_QUEUE_STATS_VERSION;
	out.size           = (u32)sizeof(out);
	out.tid            = (u32)task_pid_vnr(current);
	out.tgid           = (u32)task_tgid_vnr(current);
	out.active_waiters = sleeping_total;

	if (copy_to_user(u_stats, &out, sizeof(out)))
		return -EFAULT;
	return 0;
}

/* ---------------------------------------------------------------
 * my_get_thread_kernel_info:回報目前執行緒的身分
 * --------------------------------------------------------------- */
static void fill_thread_record(struct my_thread_info_record *rec)
{
	struct mm_struct *mm = current->mm ? current->mm : current->active_mm;

	memset(rec, 0, sizeof(*rec));	/* 避免洩漏核心堆疊殘留資料 */

	rec->pid  = (unsigned long)task_pid_vnr(current);	/* TID */
	rec->tgid = (unsigned long)task_tgid_vnr(current);	/* TGID */
	rec->process_descriptor_address = (void *)current;	/* task_struct */
	rec->kernel_mode_stack_address  = task_stack_page(current);
	rec->pgd_table_address          = mm ? (void *)mm->pgd : NULL;
}

SYSCALL_DEFINE1(my_get_thread_kernel_info, void __user *, user_buf)
{
	struct my_thread_info_record rec;

	if (!user_buf)
		return -EINVAL;

	fill_thread_record(&rec);

	if (copy_to_user(user_buf, &rec, sizeof(rec)))
		return -EFAULT;

	return 1;	/* 本作業:成功回傳正數 */
}
