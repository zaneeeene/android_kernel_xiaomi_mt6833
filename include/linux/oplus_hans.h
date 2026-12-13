/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_OPLUS_HANS_H
#define _LINUX_OPLUS_HANS_H

#include <linux/types.h>

struct task_struct;

#ifdef CONFIG_OPLUS_HANS
bool oplus_hans_binder_target(struct task_struct *from, struct task_struct *to,
			      bool binder_frozen);
void oplus_hans_binder_event(struct task_struct *from, struct task_struct *to,
			     bool reply, bool oneway, int code, const char *token);
void oplus_hans_binder_query(uid_t uid);
void oplus_hans_binder_pending(uid_t uid);
bool oplus_hans_signal_target(struct task_struct *task, int sig);
void oplus_hans_signal_event(struct task_struct *target, int sig);
#else
static inline bool oplus_hans_signal_target(struct task_struct *task, int sig)
{
	return false;
}

static inline void oplus_hans_signal_event(struct task_struct *target, int sig) {}
#endif

#endif
