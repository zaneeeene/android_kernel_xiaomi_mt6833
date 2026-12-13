/* SPDX-License-Identifier: GPL-2.0-only */
#undef TRACE_SYSTEM
#define TRACE_SYSTEM oplus_fdleak

#if !defined(_TRACE_OPLUS_FDLEAK_H) || defined(TRACE_HEADER_MULTI_READ)
#define _TRACE_OPLUS_FDLEAK_H

#include <linux/tracepoint.h>

TRACE_EVENT(oplus_fdleak,
	TP_PROTO(long fault_timestamp_ms, int app_id, const char *log_tag,
		 const char *event_id, int pid, const char *comm),
	TP_ARGS(fault_timestamp_ms, app_id, log_tag, event_id, pid, comm),
	TP_STRUCT__entry(
		__field(long, fault_timestamp_ms)
		__field(int, app_id)
		__string(log_tag, log_tag)
		__string(event_id, event_id)
		__field(int, pid)
		__string(comm, comm)
	),
	TP_fast_assign(
		__entry->fault_timestamp_ms = fault_timestamp_ms;
		__entry->app_id = app_id;
		__assign_str(log_tag, log_tag);
		__assign_str(event_id, event_id);
		__entry->pid = pid;
		__assign_str(comm, comm);
	),
	TP_printk("fault_timestamp_ms:%ld app_id:%d log_tag:%s event_id:%s, pid:%d comm:%s",
		  __entry->fault_timestamp_ms, __entry->app_id,
		  __get_str(log_tag), __get_str(event_id), __entry->pid,
		  __get_str(comm))
);

#endif

#include <trace/define_trace.h>
