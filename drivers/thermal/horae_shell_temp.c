// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2019-2021 Oplus. All rights reserved. */

#include <linux/horae_shell_temp.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/thermal.h>
#include <linux/uidgid.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>

#define AID_SYSTEM 1000

/* The index written by Horae is part of the userspace ABI. */
static struct horae_shell {
	const char *name;
	int temp;
	struct thermal_zone_device *zone;
} shells[] = {
	{ .name = "shell_front" },
	{ .name = "shell_frame" },
	{ .name = "shell_back" },
};

int get_current_shell_temp(void)
{
	int temp = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(shells); i++)
		temp = max(temp, READ_ONCE(shells[i].temp));
	return temp;
}
EXPORT_SYMBOL_GPL(get_current_shell_temp);

static int horae_get_temp(struct thermal_zone_device *zone, int *temp)
{
	struct horae_shell *shell = zone->devdata;

	*temp = READ_ONCE(shell->temp);
	return 0;
}

static struct thermal_zone_device_ops horae_zone_ops = {
	.get_temp = horae_get_temp,
};

static ssize_t horae_shell_write(struct file *file, const char __user *buf,
				 size_t count, loff_t *pos)
{
	char input[64];
	char *index_str, *temp_str;
	unsigned int index;
	int temp;

	if (!count || count >= sizeof(input))
		return -EINVAL;
	if (copy_from_user(input, buf, count))
		return -EFAULT;
	input[count] = '\0';
	index_str = strim(input);
	temp_str = strpbrk(index_str, " \t");
	if (!temp_str)
		return -EINVAL;
	*temp_str++ = '\0';

	if (kstrtouint(index_str, 10, &index) || index >= ARRAY_SIZE(shells) ||
	    kstrtoint(skip_spaces(temp_str), 10, &temp))
		return -EINVAL;

	WRITE_ONCE(shells[index].temp, temp);
	thermal_zone_device_update(shells[index].zone, THERMAL_EVENT_UNSPECIFIED);
	return count;
}

static int horae_shell_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d", get_current_shell_temp());
	return 0;
}

static int horae_shell_open(struct inode *inode, struct file *file)
{
	return single_open(file, horae_shell_show, NULL);
}

static const struct file_operations horae_shell_ops = {
	.open = horae_shell_open,
	.read = seq_read,
	.write = horae_shell_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init horae_shell_init(void)
{
	struct proc_dir_entry *entry;
	int ret = -ENOMEM;
	int i;

	/* Ruby ships its own DTB. Register these software sensors directly. */
	for (i = 0; i < ARRAY_SIZE(shells); i++) {
		shells[i].zone = thermal_zone_device_register(shells[i].name,
				0, 0, &shells[i], &horae_zone_ops, NULL, 0, 0);
		if (IS_ERR(shells[i].zone)) {
			ret = PTR_ERR(shells[i].zone);
			goto unregister_zones;
		}
	}

	entry = proc_create("shell-temp", 0644, NULL, &horae_shell_ops);
	if (entry) {
		/* Android runs the Horae daemon as the system user. */
		proc_set_user(entry, make_kuid(&init_user_ns, AID_SYSTEM),
			      GLOBAL_ROOT_GID);
		return 0;
	}

unregister_zones:
	while (i--)
		thermal_zone_device_unregister(shells[i].zone);
	return ret;
}
late_initcall(horae_shell_init);
