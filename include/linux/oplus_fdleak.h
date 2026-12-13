/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_OPLUS_FDLEAK_H
#define _LINUX_OPLUS_FDLEAK_H

#ifdef CONFIG_OPLUS_FDLEAK
void oplus_fdleak_report(void);
#else
static inline void oplus_fdleak_report(void) {}
#endif

#endif
