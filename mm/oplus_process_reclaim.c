// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2018-2020 Oplus. All rights reserved. */

#include <linux/capability.h>
#include <linux/ctype.h>
#include <linux/huge_mm.h>
#include <linux/hugetlb.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/proc_fs.h>
#include <linux/ptrace.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/seq_file.h>
#include <linux/swap.h>
#include <linux/uaccess.h>

#include "internal.h"

#define RECLAIM_PAGE_BUDGET ((200UL << 20) / PAGE_SIZE)
#define RECLAIM_TIMEOUT (HZ / 3)

enum reclaim_type {
	RECLAIM_ALL,
	RECLAIM_FILE,
	RECLAIM_ANON,
};

struct process_reclaim {
	enum reclaim_type type;
	bool inactive_only;
	unsigned long deadline;
	unsigned long remaining;
	unsigned long start;
	unsigned long end;
};

static bool process_reclaim_enable = true;
module_param(process_reclaim_enable, bool, 0644);
static DEFINE_MUTEX(reclaim_lock);

static bool reclaim_should_stop(struct mm_struct *mm, struct process_reclaim *reclaim)
{
	return !reclaim->remaining || signal_pending(current) ||
	       time_after_eq(jiffies, reclaim->deadline) ||
	       rwsem_is_contended(&mm->mmap_sem);
}

static int reclaim_pmd(pmd_t *pmd, unsigned long addr, unsigned long end,
		       struct mm_walk *walk)
{
	struct process_reclaim *reclaim = walk->private;
	struct vm_area_struct *vma = walk->vma;

	if (reclaim_should_stop(walk->mm, reclaim))
		return -EAGAIN;

	/* Only walk ordinary PTE tables. Large mappings may be left intact. */
	if (pmd_devmap(*pmd) || pmd_trans_unstable(pmd))
		return 0;

	while (addr < end) {
		LIST_HEAD(pages);
		unsigned long nr = min_t(unsigned long, SWAP_CLUSTER_MAX,
					  (end - addr) >> PAGE_SHIFT);
		pte_t *mapped, *pte;
		spinlock_t *ptl;
		unsigned long i;

		nr = min(nr, reclaim->remaining);
		mapped = pte = pte_offset_map_lock(walk->mm, pmd, addr, &ptl);
		for (i = 0; i < nr; i++, pte++, addr += PAGE_SIZE) {
			pte_t entry = *pte;
			struct page *page;

			if (!pte_present(entry))
				continue;
			page = vm_normal_page(vma, addr, entry);
			if (!page || PageCompound(page) || PageUnevictable(page))
				continue;
			if (reclaim->inactive_only && PageActive(page))
				continue;
			if (PageAnon(page) && !PageSwapBacked(page))
				continue;
			if (!isolate_lru_page(page))
				list_add(&page->lru, &pages);
		}
		pte_unmap_unlock(mapped, ptl);

		reclaim_isolated_pages(&pages, false);
		reclaim->remaining -= nr;
		cond_resched();
		if (reclaim_should_stop(walk->mm, reclaim))
			return -EAGAIN;
	}

	return 0;
}

static int parse_reclaim_address(char *str, unsigned long *value)
{
	static const char units[] = "KMGTPE";
	char *suffix;
	const char *unit;
	unsigned int shift;

	if (!isdigit(*str))
		return -EINVAL;
	if (!kstrtoul(str, 0, value))
		return 0;

	suffix = str + strlen(str) - 1;
	unit = strchr(units, toupper(*suffix));
	if (!unit)
		return -EINVAL;
	shift = 10 * (unit - units + 1);
	*suffix = '\0';
	if (shift >= BITS_PER_LONG || kstrtoul(str, 0, value) ||
	    *value > (ULONG_MAX >> shift))
		return -EINVAL;
	*value <<= shift;
	return 0;
}

static int reclaim_range(char *str, struct process_reclaim *reclaim)
{
	char *len;
	unsigned long start, bytes;

	len = strpbrk(str, " \t");
	if (!len)
		return -EINVAL;
	*len++ = '\0';

	if (parse_reclaim_address(str, &start) || !PAGE_ALIGNED(start) ||
	    parse_reclaim_address(skip_spaces(len), &bytes))
		return -EINVAL;
	if (!bytes || bytes > ULONG_MAX - (PAGE_SIZE - 1) ||
	    PAGE_ALIGN(bytes) > ULONG_MAX - start)
		return -EINVAL;

	reclaim->start = start;
	reclaim->end = start + PAGE_ALIGN(bytes);
	return 0;
}

static int parse_reclaim_mode(char *mode, struct process_reclaim *reclaim)
{
	if (!strcmp(mode, "inactive")) {
		reclaim->inactive_only = true;
		return 0;
	}
	if (!strncmp(mode, "inactive_", 9)) {
		reclaim->inactive_only = true;
		mode += 9;
		if (strcmp(mode, "file") && strcmp(mode, "anon"))
			return -EINVAL;
	}

	if (!strcmp(mode, "file"))
		reclaim->type = RECLAIM_FILE;
	else if (!strcmp(mode, "anon"))
		reclaim->type = RECLAIM_ANON;
	else if (strcmp(mode, "all"))
		return reclaim_range(mode, reclaim);
	return 0;
}

static int reclaim_process_mm(struct mm_struct *mm, struct process_reclaim *reclaim)
{
	struct mm_walk walk = {
		.mm = mm,
		.pmd_entry = reclaim_pmd,
		.private = reclaim,
	};
	struct vm_area_struct *vma;
	int ret;

	ret = down_read_killable(&mm->mmap_sem);
	if (ret)
		return ret;

	reclaim->deadline = jiffies + RECLAIM_TIMEOUT;
	for (vma = find_vma(mm, reclaim->start);
	     vma && vma->vm_start < reclaim->end; vma = vma->vm_next) {
		if (reclaim_should_stop(mm, reclaim))
			break;
		if (vma->vm_flags & (VM_LOCKED | VM_IO | VM_PFNMAP) ||
		    is_vm_hugetlb_page(vma))
			continue;
		if (reclaim->type == RECLAIM_ANON && vma->vm_file)
			continue;
		if (reclaim->type == RECLAIM_FILE && !vma->vm_file)
			continue;

		ret = walk_page_range(max(vma->vm_start, reclaim->start),
				      min(vma->vm_end, reclaim->end), &walk);
		if (ret)
			break;
	}
	up_read(&mm->mmap_sem);
	return ret == -EAGAIN ? 0 : ret;
}

static ssize_t process_reclaim_write(struct file *file, const char __user *buf,
				     size_t count, loff_t *pos)
{
	struct process_reclaim reclaim = {
		.remaining = RECLAIM_PAGE_BUDGET,
		.end = ULONG_MAX,
	};
	char input[64];
	char *pid_str, *mode;
	struct task_struct *task;
	struct mm_struct *mm;
	int pid, ret;

	if (!capable(CAP_SYS_PTRACE))
		return -EPERM;
	if (!READ_ONCE(process_reclaim_enable))
		return -EOPNOTSUPP;
	if (!count || count >= sizeof(input))
		return -EINVAL;
	if (copy_from_user(input, buf, count))
		return -EFAULT;
	input[count] = '\0';
	mode = strim(input);
	pid_str = strsep(&mode, " \t");
	if (!mode || kstrtoint(pid_str, 10, &pid) || pid <= 0)
		return -EINVAL;
	ret = parse_reclaim_mode(skip_spaces(mode), &reclaim);
	if (ret)
		return ret;

	rcu_read_lock();
	task = find_task_by_vpid(pid);
	if (task)
		get_task_struct(task);
	rcu_read_unlock();
	if (!task)
		return -ESRCH;
	if (same_thread_group(task, current)) {
		put_task_struct(task);
		return -EINVAL;
	}
	mm = mm_access(task, PTRACE_MODE_ATTACH_REALCREDS);
	put_task_struct(task);
	if (IS_ERR_OR_NULL(mm))
		return mm ? PTR_ERR(mm) : -ESRCH;

	ret = -EAGAIN;
	if (mutex_trylock(&reclaim_lock)) {
		ret = reclaim_process_mm(mm, &reclaim);
		mutex_unlock(&reclaim_lock);
	}
	mmput(mm);
	if (ret)
		return ret;
	return count;
}

static int reclaim_enable_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", READ_ONCE(process_reclaim_enable));
	return 0;
}

static int reclaim_enable_open(struct inode *inode, struct file *file)
{
	return single_open(file, reclaim_enable_show, NULL);
}

static ssize_t reclaim_enable_write(struct file *file, const char __user *buf,
				    size_t count, loff_t *pos)
{
	bool enabled;
	int ret;

	if (!capable(CAP_SYS_PTRACE))
		return -EPERM;
	ret = kstrtobool_from_user(buf, count, &enabled);
	if (ret)
		return ret;
	WRITE_ONCE(process_reclaim_enable, enabled);
	return count;
}

static const struct file_operations reclaim_ops = {
	.write = process_reclaim_write,
	.llseek = noop_llseek,
};

static const struct file_operations reclaim_enable_ops = {
	.open = reclaim_enable_open,
	.read = seq_read,
	.write = reclaim_enable_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init process_reclaim_init(void)
{
	struct proc_dir_entry *parent, *reclaim;

	parent = proc_mkdir("oplus_healthinfo", NULL);
	if (!parent)
		return -ENOMEM;
	reclaim = proc_create("process_reclaim", 0200, NULL, &reclaim_ops);
	if (reclaim && proc_create("process_reclaim_enable", 0644, parent,
				   &reclaim_enable_ops))
		return 0;

	proc_remove(reclaim);
	proc_remove(parent);
	return -ENOMEM;
}
late_initcall(process_reclaim_init);
