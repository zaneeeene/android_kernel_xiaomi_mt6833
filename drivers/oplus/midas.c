// SPDX-License-Identifier: GPL-2.0-only
/*
 * MIDAS CPU and memory ABI from the Reno11 power/midas/v2 driver.
 * Copyright (C) 2020-2021 Oplus. All rights reserved.
 */
#include <linux/atomic.h>
#include <linux/cdev.h>
#include <linux/cred.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/hash.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/oom.h>
#include <linux/oplus_midas.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#define MIDAS_GET_CPU		_IOR('m', 1, unsigned int)
#define MIDAS_GET_VERSION	_IOR('m', 5, int)
#define MIDAS_SELECT		_IOW('m', 6, int)
#define MIDAS_GET_MEMORY	_IOR('m', 7, int)
#define MIDAS_GET_TOTALMEM	_IOR('m', 8, unsigned long)
#define MIDAS_VERSION		2
#define MIDAS_MAX_CLIENTS	10
#define MIDAS_ENTRIES		1024
#define MIDAS_STATES		60
#define MIDAS_CPUS		8
#define MIDAS_HASH_BITS		11
#define MIDAS_HASH_SIZE		(1U << MIDAS_HASH_BITS)

enum midas_map_type {
	MIDAS_MAP_CPU,
	MIDAS_MAP_MEMORY,
	MIDAS_MAP_OCH,
};

enum midas_time_type {
	MIDAS_TIME_PROCESS = 1,
	MIDAS_TIME_UID,
};

struct midas_time_entry {
	u32 pid;
	u32 tgid;
	u32 uid;
	u32 type;
	char name[2][TASK_COMM_LEN];
	u64 time_in_state[MIDAS_STATES];
};

struct midas_cpu_snapshot {
	u32 count;
	struct midas_time_entry entries[MIDAS_ENTRIES];
	u64 cpu[MIDAS_CPUS][MIDAS_STATES];
};

struct midas_cpu_pool {
	struct midas_cpu_snapshot buf[2];
};

struct midas_memory_entry {
	int tgid;
	int uid;
	char comm[TASK_COMM_LEN];
	int oom_score_adj;
	unsigned long rss;
	unsigned long gl_dev;
};

struct midas_memory_snapshot {
	u32 count;
	struct midas_memory_entry entries[MIDAS_ENTRIES];
	unsigned long meminfo[10];
};

struct midas_session {
	struct mutex mutex;
	struct list_head cpu_node;
	int type;
	void *mapped;
	u32 active;
	u32 count;
	u16 slots[MIDAS_HASH_SIZE];
};

static LIST_HEAD(midas_cpu_sessions);
static DEFINE_SPINLOCK(midas_cpu_lock);
static unsigned int midas_cpu_clients;
static atomic_t midas_clients = ATOMIC_INIT(0);

static void midas_add_time(struct midas_session *session,
			   struct midas_cpu_snapshot *snapshot,
			   struct task_struct *task, u32 uid,
			   enum midas_time_type type, u64 ms, unsigned int state)
{
	u32 pid = type == MIDAS_TIME_PROCESS ? task_pid_nr(task) : 0;
	u32 key = hash_64(((u64)uid << 32) | pid, MIDAS_HASH_BITS);
	struct midas_time_entry *entry;
	unsigned int i;

	for (i = 0; i < 16; i++, key = (key + 1) & (MIDAS_HASH_SIZE - 1)) {
		u16 slot = session->slots[key];

		if (slot) {
			entry = &snapshot->entries[slot - 1];
			if (entry->type == type && entry->pid == pid && entry->uid == uid) {
				entry->time_in_state[state] += ms;
				return;
			}
			continue;
		}
		if (session->count == MIDAS_ENTRIES)
			return;

		entry = &snapshot->entries[session->count++];
		session->slots[key] = session->count;
		memset(entry, 0, sizeof(*entry));
		entry->type = type;
		entry->uid = uid;
		entry->pid = pid;
		if (type == MIDAS_TIME_PROCESS) {
			const struct task_struct *leader;

			entry->tgid = task_tgid_nr(task);
			memcpy(entry->name[0], task->comm, TASK_COMM_LEN - 1);
			rcu_read_lock();
			leader = READ_ONCE(task->group_leader);
			memcpy(entry->name[1], leader->comm, TASK_COMM_LEN - 1);
			rcu_read_unlock();
		}
		entry->time_in_state[state] = ms;
		smp_store_release(&snapshot->count, session->count);
		return;
	}
}

void oplus_midas_account(struct task_struct *task, u64 cputime,
			 unsigned int state)
{
	struct midas_session *session;
	unsigned long flags;
	unsigned int cpu = task_cpu(task);
	u64 ms;
	u32 uid;

	if (!READ_ONCE(midas_cpu_clients) || state >= MIDAS_STATES ||
	    cpu >= MIDAS_CPUS)
		return;
	ms = DIV_ROUND_CLOSEST_ULL(cputime, NSEC_PER_MSEC);
	if (!ms)
		return;
	uid = from_kuid_munged(&init_user_ns, task_uid(task));

	spin_lock_irqsave(&midas_cpu_lock, flags);
	list_for_each_entry(session, &midas_cpu_sessions, cpu_node) {
		struct midas_cpu_pool *pool = session->mapped;
		struct midas_cpu_snapshot *snapshot = &pool->buf[session->active];

		midas_add_time(session, snapshot, task, uid, MIDAS_TIME_UID, ms, state);
		midas_add_time(session, snapshot, task, uid, MIDAS_TIME_PROCESS, ms,
			       state);
		snapshot->cpu[cpu][state] += ms;
	}
	spin_unlock_irqrestore(&midas_cpu_lock, flags);
}

static int midas_cpu_flip(struct midas_session *session)
{
	struct midas_cpu_pool *pool = session->mapped;
	struct midas_cpu_snapshot *snapshot;
	unsigned long flags;
	unsigned int previous;

	if (!pool || session->type != MIDAS_MAP_CPU)
		return -EINVAL;

	spin_lock_irqsave(&midas_cpu_lock, flags);
	previous = session->active;
	session->active ^= 1;
	session->count = 0;
	memset(session->slots, 0, sizeof(session->slots));
	snapshot = &pool->buf[session->active];
	memset(snapshot->cpu, 0, sizeof(snapshot->cpu));
	smp_store_release(&snapshot->count, 0);
	spin_unlock_irqrestore(&midas_cpu_lock, flags);
	return previous;
}

static int midas_memory_snapshot(struct midas_session *session)
{
	struct midas_memory_snapshot *snapshot = session->mapped;
	struct task_struct *task;
	struct sysinfo info;
	unsigned int count = 0;

	if (!snapshot || session->type != MIDAS_MAP_MEMORY)
		return -EINVAL;

	memset(snapshot, 0, sizeof(*snapshot));
	si_meminfo(&info);
	snapshot->meminfo[0] = info.freeram << (PAGE_SHIFT - 10);
	snapshot->meminfo[1] = si_mem_available() << (PAGE_SHIFT - 10);

	rcu_read_lock();
	for_each_process(task) {
		struct midas_memory_entry *entry = &snapshot->entries[count];
		struct task_struct *thread = find_lock_task_mm(task);

		if (!thread)
			continue;
		entry->tgid = task_tgid_nr(task);
		entry->uid = from_kuid_munged(&init_user_ns, task_uid(thread));
		memcpy(entry->comm, thread->comm, TASK_COMM_LEN);
		entry->oom_score_adj = READ_ONCE(thread->signal->oom_score_adj);
		entry->rss = (get_mm_rss(thread->mm) << (PAGE_SHIFT - 10)) +
			     (mm_pgtables_bytes(thread->mm) >> 10);
		task_unlock(thread);
		if (++count == MIDAS_ENTRIES)
			break;
	}
	rcu_read_unlock();
	smp_store_release(&snapshot->count, count);
	return 0;
}

static long midas_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct midas_session *session = file->private_data;
	void __user *user_arg = (void __user *)arg;
	struct sysinfo info;
	int type, ret;

	switch (cmd) {
	case MIDAS_GET_VERSION:
		return put_user(MIDAS_VERSION, (int __user *)user_arg);
	case MIDAS_GET_TOTALMEM:
		si_meminfo(&info);
		return put_user(info.totalram << (PAGE_SHIFT - 10),
				(unsigned long __user *)user_arg);
	case MIDAS_SELECT:
		if (get_user(type, (int __user *)user_arg))
			return -EFAULT;
		if (type == MIDAS_MAP_OCH)
			return -EOPNOTSUPP;
		if (type < MIDAS_MAP_CPU || type > MIDAS_MAP_MEMORY)
			return -EINVAL;

		mutex_lock(&session->mutex);
		ret = 0;
		if (session->mapped && type != session->type)
			ret = -EBUSY;
		else
			session->type = type;
		mutex_unlock(&session->mutex);
		return ret;
	case MIDAS_GET_CPU:
		mutex_lock(&session->mutex);
		ret = midas_cpu_flip(session);
		mutex_unlock(&session->mutex);
		return ret < 0 ? ret : put_user(ret, (unsigned int __user *)user_arg);
	case MIDAS_GET_MEMORY:
		mutex_lock(&session->mutex);
		ret = midas_memory_snapshot(session);
		mutex_unlock(&session->mutex);
		return ret < 0 ? ret : put_user(ret, (int __user *)user_arg);
	default:
		return -ENOTTY;
	}
}

static int midas_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct midas_session *session = file->private_data;
	unsigned long flags;
	size_t size;
	void *mapped;
	int ret = -EINVAL;

	mutex_lock(&session->mutex);
	if (session->type < 0 || vma->vm_pgoff ||
	    !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC))
		goto unlock;
	size = session->type == MIDAS_MAP_CPU ? sizeof(struct midas_cpu_pool) :
					       sizeof(struct midas_memory_snapshot);
	if (vma->vm_end - vma->vm_start != PAGE_ALIGN(size))
		goto unlock;
	if (session->mapped) {
		ret = -EBUSY;
		goto unlock;
	}

	mapped = vmalloc_user(size);
	if (!mapped) {
		ret = -ENOMEM;
		goto unlock;
	}
	ret = remap_vmalloc_range(vma, mapped, 0);
	if (ret) {
		vfree(mapped);
		goto unlock;
	}
	vma->vm_flags &= ~VM_MAYEXEC;
	session->mapped = mapped;
	if (session->type == MIDAS_MAP_CPU) {
		spin_lock_irqsave(&midas_cpu_lock, flags);
		list_add(&session->cpu_node, &midas_cpu_sessions);
		WRITE_ONCE(midas_cpu_clients, midas_cpu_clients + 1);
		spin_unlock_irqrestore(&midas_cpu_lock, flags);
	}
unlock:
	mutex_unlock(&session->mutex);
	return ret;
}

static int midas_open(struct inode *inode, struct file *file)
{
	struct midas_session *session;
	kuid_t uid = current_euid();

	if (!uid_eq(uid, GLOBAL_ROOT_UID) && !uid_eq(uid, KUIDT_INIT(1000)))
		return -EACCES;
	if (!atomic_add_unless(&midas_clients, 1, MIDAS_MAX_CLIENTS))
		return -EBUSY;
	session = kzalloc(sizeof(*session), GFP_KERNEL);
	if (!session) {
		atomic_dec(&midas_clients);
		return -ENOMEM;
	}
	session->type = -1;
	mutex_init(&session->mutex);
	file->private_data = session;
	return nonseekable_open(inode, file);
}

static int midas_release(struct inode *inode, struct file *file)
{
	struct midas_session *session = file->private_data;
	unsigned long flags;

	if (session->mapped && session->type == MIDAS_MAP_CPU) {
		spin_lock_irqsave(&midas_cpu_lock, flags);
		list_del(&session->cpu_node);
		WRITE_ONCE(midas_cpu_clients, midas_cpu_clients - 1);
		spin_unlock_irqrestore(&midas_cpu_lock, flags);
	}
	vfree(session->mapped);
	kfree(session);
	atomic_dec(&midas_clients);
	return 0;
}

static const struct file_operations midas_fops = {
	.owner = THIS_MODULE,
	.open = midas_open,
	.release = midas_release,
	.unlocked_ioctl = midas_ioctl,
	.mmap = midas_mmap,
	.llseek = no_llseek,
};

static struct cdev midas_cdev;

static char *midas_devnode(struct device *dev, umode_t *mode)
{
	if (mode)
		*mode = 0660;
	return NULL;
}

static int __init midas_init(void)
{
	struct class *class;
	struct device *dev;
	dev_t devt;
	int ret;

	ret = alloc_chrdev_region(&devt, 0, 1, "midas_dev");
	if (ret)
		return ret;

	class = class_create(THIS_MODULE, "midas");
	if (IS_ERR(class)) {
		ret = PTR_ERR(class);
		goto unregister_region;
	}
	class->devnode = midas_devnode;

	cdev_init(&midas_cdev, &midas_fops);
	ret = cdev_add(&midas_cdev, devt, 1);
	if (ret)
		goto destroy_class;

	dev = device_create(class, NULL, devt, NULL, "midas_dev");
	if (!IS_ERR(dev))
		return 0;

	ret = PTR_ERR(dev);
	cdev_del(&midas_cdev);
destroy_class:
	class_destroy(class);
unregister_region:
	unregister_chrdev_region(devt, 1);
	return ret;
}
late_initcall(midas_init);
