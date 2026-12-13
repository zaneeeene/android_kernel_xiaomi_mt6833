// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2020-2022 Oplus. All rights reserved. */

#include <linux/moduleparam.h>
#include <linux/swap.h>

#include "internal.h"

static unsigned int background_swappiness __read_mostly = 160;
static unsigned int direct_swappiness __read_mostly = 60;

static int set_swappiness(const char *val, const struct kernel_param *kp)
{
	unsigned int swappiness;
	int ret = kstrtouint(val, 0, &swappiness);

	if (ret)
		return ret;
	if (swappiness > 200)
		return -EINVAL;

	WRITE_ONCE(*(unsigned int *)kp->arg, swappiness);
	return 0;
}

static const struct kernel_param_ops swappiness_ops = {
	.set = set_swappiness,
	.get = param_get_uint,
};

module_param_cb(vm_swappiness, &swappiness_ops, &background_swappiness, 0644);
module_param_cb(direct_vm_swappiness, &swappiness_ops, &direct_swappiness, 0644);

unsigned int oplus_reclaim_swappiness(void)
{
	if (current_is_kswapd())
		return READ_ONCE(background_swappiness);
	return READ_ONCE(direct_swappiness);
}
