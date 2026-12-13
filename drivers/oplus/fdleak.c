// SPDX-License-Identifier: GPL-2.0-only
/*
 * Reno11 fdleak trace ABI, with a direct __alloc_fd() hook for 4.19.
 */
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/oplus_fdleak.h>
#include <linux/proc_fs.h>
#include <linux/ratelimit.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>

#define CREATE_TRACE_POINTS
#include <trace/events/oplus_fdleak.h>

#define FDLEAK_APPID 20120

static bool fdleak_enabled;
static DEFINE_RATELIMIT_STATE(fdleak_limit, 5 * HZ, 10);
static DEFINE_SPINLOCK(fdleak_lock);

static struct {
	pid_t tgid;
	u64 start_time;
} fdleak_seen[128];

void oplus_fdleak_report(void)
{
	struct task_struct *leader;
	char comm[TASK_COMM_LEN];
	u64 start_time;
	pid_t tgid;
	unsigned int slot;

	if (!READ_ONCE(fdleak_enabled))
		return;

	rcu_read_lock();
	leader = current->group_leader;
	tgid = task_tgid_nr(current);
	start_time = leader->start_time;
	get_task_comm(comm, leader);
	rcu_read_unlock();

	slot = tgid % ARRAY_SIZE(fdleak_seen);
	spin_lock(&fdleak_lock);
	if (fdleak_seen[slot].tgid == tgid &&
	    fdleak_seen[slot].start_time == start_time) {
		spin_unlock(&fdleak_lock);
		return;
	}
	if (!__ratelimit(&fdleak_limit)) {
		spin_unlock(&fdleak_lock);
		return;
	}
	fdleak_seen[slot].tgid = tgid;
	fdleak_seen[slot].start_time = start_time;
	spin_unlock(&fdleak_lock);

	trace_oplus_fdleak(ktime_to_ms(ktime_get_real()), FDLEAK_APPID,
			  "CriticalLog", "oplus_fdleak", tgid, comm);
	pr_info("fdleak: %s [%d] exhausted its file descriptors\n", comm, tgid);
}

static ssize_t fdleak_read(struct file *file, char __user *buf, size_t count,
			   loff_t *pos)
{
	char status[32];
	size_t len;

	len = scnprintf(status, sizeof(status), "fdleak_enable = %d\n",
			READ_ONCE(fdleak_enabled));
	return simple_read_from_buffer(buf, count, pos, status, len);
}

static ssize_t fdleak_write(struct file *file, const char __user *buf,
			    size_t count, loff_t *pos)
{
	char command[16];
	int enabled;

	if (!count || count >= sizeof(command))
		return -EINVAL;
	if (copy_from_user(command, buf, count))
		return -EFAULT;
	command[count] = '\0';
	if (strncmp(command, "enable ", 7) ||
	    kstrtoint(command + 7, 10, &enabled) || (enabled != 0 && enabled != 1))
		return -EINVAL;

	spin_lock(&fdleak_lock);
	if (enabled && !fdleak_enabled)
		memset(fdleak_seen, 0, sizeof(fdleak_seen));
	WRITE_ONCE(fdleak_enabled, !!enabled);
	spin_unlock(&fdleak_lock);
	return count;
}

static const struct file_operations fdleak_fops = {
	.read = fdleak_read,
	.write = fdleak_write,
	.llseek = default_llseek,
};

static int __init fdleak_init(void)
{
	struct proc_dir_entry *entry;

	entry = proc_create("fdleak_detect", 0664, NULL, &fdleak_fops);
	if (!entry)
		return -ENOMEM;
	proc_set_user(entry, GLOBAL_ROOT_UID, KGIDT_INIT(1000));
	return 0;
}
late_initcall(fdleak_init);
