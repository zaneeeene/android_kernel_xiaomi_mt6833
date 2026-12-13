/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_OPLUS_CHARGER_H
#define _LINUX_OPLUS_CHARGER_H

#include <linux/types.h>

#ifdef CONFIG_OPLUS_CHG_COMPAT
bool oplus_charger_paused(void);
#else
static inline bool oplus_charger_paused(void)
{
	return false;
}
#endif

#endif
