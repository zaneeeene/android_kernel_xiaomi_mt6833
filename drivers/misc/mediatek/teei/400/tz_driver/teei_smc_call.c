/*
 * Copyright (c) 2015-2019, MICROTRUST Incorporated
 * All Rights Reserved.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#include <linux/kernel.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/completion.h>
#include <linux/vmalloc.h>
#include <imsg_log.h>
#include <linux/cpu.h>
#include <linux/slab.h>
#include <linux/pm_wakeup.h>
#include "teei_smc_call.h"
#include "utdriver_macro.h"
#include "notify_queue.h"
#include "switch_queue.h"
#include "teei_common.h"
#include "nt_smc_call.h"
#include "teei_client_main.h"

#define IMSG_TAG "[tz_driver]"

static DEFINE_MUTEX(teei_call_ws_lock);
static struct wakeup_source *teei_call_ws;

static struct wakeup_source *teei_call_ws_get(void)
{
	struct wakeup_source *ws;

	mutex_lock(&teei_call_ws_lock);
	if (!teei_call_ws)
		teei_call_ws = wakeup_source_register(NULL, "teei_call");
	ws = teei_call_ws;
	mutex_unlock(&teei_call_ws_lock);

	return ws;
}

int teei_forward_call(unsigned long long cmd, unsigned long long cmd_addr,
				unsigned long long size)
{
	struct completion *wait_completion = NULL;
	struct wakeup_source *ws = NULL;
	unsigned long timeout = 0;
	int retVal = 0;

	KATRACE_BEGIN("teei_forward_call");

	teei_cpus_read_lock();

	wait_completion = kmalloc(sizeof(struct completion), GFP_KERNEL);
	if (wait_completion == NULL) {
		IMSG_ERROR("TEEI: Failed to alloc completion[%s]\n", __func__);
		teei_cpus_read_unlock();
		return -ENOMEM;
	}

	init_completion(wait_completion);

	teei_lock_protocol();
	retVal = add_work_entry(SMC_CALL_TYPE, N_INVOKE_T_NQ, 0, 0, 0);
	if (retVal != 0) {
		teei_unlock_protocol();
		IMSG_ERROR("TEEI: Failed to add_work_entry[%s]\n", __func__);
		kfree(wait_completion);
		teei_cpus_read_unlock();
		KATRACE_END("teei_forward_call");
		return retVal;
	}

	retVal = add_nq_entry(NEW_CAPI_CALL, cmd,
				(unsigned long long)(wait_completion),
				cmd_addr, size, 0);
	if (retVal != 0) {
		teei_unlock_protocol();
		IMSG_ERROR("TEEI: Failed to add one nq to n_t_buffer\n");
		kfree(wait_completion);
		teei_cpus_read_unlock();
		KATRACE_END("teei_forward_call");
		return retVal;
	}

	ws = teei_call_ws_get();
	if (ws)
		__pm_stay_awake(ws);

	teei_notify_switch_fn();
	teei_unlock_protocol();

	timeout = wait_for_completion_timeout(wait_completion,
			msecs_to_jiffies(TEEI_CALL_TIMEOUT_MS));

	if (ws)
		__pm_relax(ws);

	if (!timeout) {
		IMSG_ERROR("TEEI: forward call timed out (cmd=0x%llx)\n", cmd);
		/*
		 * The NQ entry still holds wait_completion, so a late TEE
		 * response must not complete freed memory. Keep it allocated.
		 */
		retVal = -ETIMEDOUT;
	} else {
		kfree(wait_completion);
	}

	teei_cpus_read_unlock();

	KATRACE_END("teei_forward_call");

	return retVal;
}
EXPORT_SYMBOL(teei_forward_call);
