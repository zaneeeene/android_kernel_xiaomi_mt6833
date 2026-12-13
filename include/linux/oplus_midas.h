/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_OPLUS_MIDAS_H
#define _LINUX_OPLUS_MIDAS_H

#include <linux/types.h>

struct task_struct;

#ifdef CONFIG_OPLUS_MIDAS
void oplus_midas_account(struct task_struct *task, u64 cputime,
			 unsigned int state);
#else
static inline void oplus_midas_account(struct task_struct *task, u64 cputime,
				       unsigned int state) {}
#endif

#endif
