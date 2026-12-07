#include <linux/kernel.h>
#include <linux/syscalls.h>
#include <linux/wait.h>
#include <linux/init.h>
#include "my_queue_stats.h"

/* Userspace syscall signatures (in kernel SYSCALL_DEFINE1, pointers are __user) */
// long enter_wait_queue(int queue_id);                        /* 0 = success */
// long clean_wait_queue(int queue_id);                        /* 0 = success */
// long get_wait_queue_stats(struct my_queue_stats *stats);    /* 0 = success */
// long my_get_thread_kernel_info(void *user_buf);             /* > 0 = success (e.g. 1); 0 or negative = error */


static wait_queue_head_t wait_queue[3];


SYSCALL_DEFINE1(enter_wait_queue, int, queue_id)
{
    return 0;
}


SYSCALL_DEFINE1(clean_wait_queue, int, queue_id)
{
    return 0;
}

SYSCALL_DEFINE1(get_wait_queue_stats, struct my_queue_stats __user *, stats)
{
    return 0;
}

SYSCALL_DEFINE1(my_get_thread_kernel_info, void __user *, user_buf)
{
    return 0;
}


static int __init init_queue(void)
{
    int i;
    for(i = 0;i < 3;++ i) {
        init_waitqueue_head(&wait_queue[i]);
    }
    return 0;
}
core_initcall(init_queue);
