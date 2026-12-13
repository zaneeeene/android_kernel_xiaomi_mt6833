// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2020-2022 Oplus. All rights reserved. */

#include <linux/init.h>
#include <linux/math64.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#include "internal.h"

static unsigned int compaction_hpage_order = 4;
static unsigned int compaction_proactiveness = 20;

static int set_compaction_parameter(const char *value, unsigned int *setting)
{
	unsigned int max = setting == &compaction_hpage_order ? MAX_ORDER - 1 : 100;
	unsigned int n;
	int ret;

	ret = kstrtouint(value, 0, &n);
	if (ret)
		return ret;
	if (n > max)
		return -EINVAL;
	WRITE_ONCE(*setting, n);
	return 0;
}

static int set_compaction_param(const char *value, const struct kernel_param *kp)
{
	return set_compaction_parameter(value, kp->arg);
}

static const struct kernel_param_ops compaction_param_ops = {
	.set = set_compaction_param,
	.get = param_get_uint,
};

module_param_cb(compaction_hpage_order, &compaction_param_ops,
		&compaction_hpage_order, 0644);
module_param_cb(compaction_proactiveness, &compaction_param_ops,
		&compaction_proactiveness, 0644);

static int fragmentation_show(struct seq_file *m, void *v)
{
	unsigned int order = READ_ONCE(compaction_hpage_order);
	unsigned int proactiveness = READ_ONCE(compaction_proactiveness);
	unsigned int watermark = min(max(100 - proactiveness, 5U) + 10, 100U);
	pg_data_t *pgdat = first_online_pgdat();
	unsigned int score = 0;
	int zid;

	if (pgdat && pgdat->node_present_pages) {
		for (zid = 0; zid < MAX_NR_ZONES; zid++) {
			struct zone *zone = &pgdat->node_zones[zid];

			score += div64_ul((u64)zone->present_pages *
					  zone_external_fragmentation(zone, order),
					  pgdat->node_present_pages + 1);
		}
	}

	seq_printf(m, "%d %u %u\n", score > watermark, order, proactiveness);
	return 0;
}

static int fragmentation_open(struct inode *inode, struct file *file)
{
	return single_open(file, fragmentation_show, NULL);
}

static ssize_t fragmentation_write(struct file *file, const char __user *buf,
				   size_t count, loff_t *pos)
{
	char input[64];
	char *name, *value;
	unsigned int *setting;
	int ret;

	if (!count || count >= sizeof(input))
		return -EINVAL;
	if (copy_from_user(input, buf, count))
		return -EFAULT;
	input[count] = '\0';
	value = strim(input);
	name = strsep(&value, "=");
	if (!value)
		return -EINVAL;

	if (!strcmp(name, "compaction_hpage_order"))
		setting = &compaction_hpage_order;
	else if (!strcmp(name, "compaction_proactiveness"))
		setting = &compaction_proactiveness;
	else
		return -EINVAL;

	ret = set_compaction_parameter(value, setting);
	if (ret)
		return ret;
	return count;
}

static const struct file_operations fragmentation_ops = {
	.open = fragmentation_open,
	.read = seq_read,
	.write = fragmentation_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init proactive_compact_init(void)
{
	struct proc_dir_entry *parent = proc_mkdir("oplus_mem", NULL);

	if (!parent)
		return -ENOMEM;
	if (proc_create("fragmentation_index", 0644, parent, &fragmentation_ops))
		return 0;

	proc_remove(parent);
	return -ENOMEM;
}
late_initcall(proactive_compact_init);
