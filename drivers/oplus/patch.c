// SPDX-License-Identifier: GPL-2.0-only
/*
 * Oplus patch diagnostic proc ABI on the 4.19 kprobes interface.
 * Copyright (C) 2018-2025 Oplus. All rights reserved.
 */
#include <linux/init.h>
#include <linux/kprobes.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#define PATCH_LOG_ENTRIES 1024

struct patch_event {
	const char *probe;
	pid_t pid;
	char comm[TASK_COMM_LEN];
};

static struct patch_event patch_log[PATCH_LOG_ENTRIES];
static unsigned int patch_head;
static bool patch_logging = true;
static DEFINE_SPINLOCK(patch_log_lock);
static DEFINE_MUTEX(patch_ctl_lock);

static void patch_record(const char *name)
{
	struct patch_event *event;
	unsigned long flags;

	if (!READ_ONCE(patch_logging))
		return;
	spin_lock_irqsave(&patch_log_lock, flags);
	event = &patch_log[patch_head];
	event->probe = name;
	event->pid = task_pid_nr(current);
	memcpy(event->comm, current->comm, sizeof(event->comm) - 1);
	patch_head = (patch_head + 1) % PATCH_LOG_ENTRIES;
	spin_unlock_irqrestore(&patch_log_lock, flags);
}
NOKPROBE_SYMBOL(patch_record);

static int patch_on_open(struct kprobe *probe, struct pt_regs *regs)
{
	patch_record(probe->symbol_name);
	return 0;
}
NOKPROBE_SYMBOL(patch_on_open);

static int patch_on_alloc(struct kretprobe_instance *instance, struct pt_regs *regs)
{
	patch_record("__alloc_fd");
	return 0;
}
NOKPROBE_SYMBOL(patch_on_alloc);

static struct kprobe patch_open = {
	.symbol_name = "do_sys_open",
	.pre_handler = patch_on_open,
	.flags = KPROBE_FLAG_DISABLED,
};

static struct kretprobe patch_alloc = {
	.kp = {
		.symbol_name = "__alloc_fd",
		.flags = KPROBE_FLAG_DISABLED,
	},
	.handler = patch_on_alloc,
};

static int patch_log_show(struct seq_file *m, void *v)
{
	struct patch_event *snapshot;
	unsigned int i, head;
	unsigned long flags;

	snapshot = kmalloc(sizeof(patch_log), GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;

	spin_lock_irqsave(&patch_log_lock, flags);
	head = patch_head;
	memcpy(snapshot, patch_log, sizeof(patch_log));
	spin_unlock_irqrestore(&patch_log_lock, flags);
	for (i = 0; i < PATCH_LOG_ENTRIES; i++) {
		struct patch_event *event = &snapshot[(head + i) % PATCH_LOG_ENTRIES];

		if (event->probe)
			seq_printf(m, "[%4u] %16s (%5d): %s\n", i, event->comm,
				   event->pid, event->probe);
	}
	kfree(snapshot);
	return 0;
}

static int patch_ctl_show(struct seq_file *m, void *v)
{
	mutex_lock(&patch_ctl_lock);
	seq_printf(m, "%s [kprobe]: %s\n", patch_open.symbol_name,
		   kprobe_disabled(&patch_open) ? "disabled" : "enabled");
	seq_printf(m, "%s [kretprobe]: %s\n", patch_alloc.kp.symbol_name,
		   kprobe_disabled(&patch_alloc.kp) ? "disabled" : "enabled");
	mutex_unlock(&patch_ctl_lock);
	return 0;
}

static int patch_set_probes(bool enabled, bool open, bool alloc)
{
	bool open_was_disabled;
	int ret = 0;

	mutex_lock(&patch_ctl_lock);
	open_was_disabled = kprobe_disabled(&patch_open);
	if (open)
		ret = enabled ? enable_kprobe(&patch_open) : disable_kprobe(&patch_open);
	if (!ret && alloc) {
		ret = enabled ? enable_kretprobe(&patch_alloc) :
				disable_kretprobe(&patch_alloc);
		if (ret && open && enabled == open_was_disabled) {
			if (open_was_disabled)
				disable_kprobe(&patch_open);
			else
				enable_kprobe(&patch_open);
		}
	}
	mutex_unlock(&patch_ctl_lock);
	return ret;
}

static ssize_t patch_ctl_write(struct file *file, const char __user *buf,
			       size_t count, loff_t *pos)
{
	unsigned long flags;
	char command[64], *cmd;
	int ret = 0;

	if (!count || count >= sizeof(command))
		return -EINVAL;
	if (copy_from_user(command, buf, count))
		return -EFAULT;
	command[count] = '\0';
	cmd = strim(command);
	if (!strcmp(cmd, "enable")) {
		WRITE_ONCE(patch_logging, true);
	} else if (!strcmp(cmd, "disable")) {
		WRITE_ONCE(patch_logging, false);
	} else if (!strcmp(cmd, "clear")) {
		spin_lock_irqsave(&patch_log_lock, flags);
		memset(patch_log, 0, sizeof(patch_log));
		patch_head = 0;
		spin_unlock_irqrestore(&patch_log_lock, flags);
	} else if (!strcmp(cmd, "enable_all") || !strcmp(cmd, "disable_all")) {
		ret = patch_set_probes(cmd[0] == 'e', true, true);
	} else if (!strcmp(cmd, "enable_kprobe:do_sys_open") ||
		   !strcmp(cmd, "disable_kprobe:do_sys_open")) {
		ret = patch_set_probes(cmd[0] == 'e', true, false);
	} else if (!strcmp(cmd, "enable_kretprobe:__alloc_fd") ||
		   !strcmp(cmd, "disable_kretprobe:__alloc_fd")) {
		ret = patch_set_probes(cmd[0] == 'e', false, true);
	} else {
		return -EINVAL;
	}
	return ret ? ret : count;
}

static int patch_ctl_open(struct inode *inode, struct file *file)
{
	return single_open(file, patch_ctl_show, NULL);
}

static const struct file_operations patch_ctl_fops = {
	.open = patch_ctl_open,
	.read = seq_read,
	.write = patch_ctl_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int patch_log_open(struct inode *inode, struct file *file)
{
	return single_open(file, patch_log_show, NULL);
}

static const struct file_operations patch_log_fops = {
	.open = patch_log_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init patch_init(void)
{
	int ret;

	ret = register_kprobe(&patch_open);
	if (ret)
		return ret;
	ret = register_kretprobe(&patch_alloc);
	if (ret)
		goto unregister_open;
	ret = -ENOMEM;
	if (!proc_create("kprobe_log", 0400, NULL, &patch_log_fops))
		goto unregister_alloc;
	if (proc_create("kprobe_ctl", 0600, NULL, &patch_ctl_fops))
		return 0;
	remove_proc_entry("kprobe_log", NULL);
unregister_alloc:
	unregister_kretprobe(&patch_alloc);
unregister_open:
	unregister_kprobe(&patch_open);
	return ret;
}
late_initcall(patch_init);
