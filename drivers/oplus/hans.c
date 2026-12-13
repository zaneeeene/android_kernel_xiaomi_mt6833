// SPDX-License-Identifier: GPL-2.0-only
/*
 * Reno11 Hans protocol, adapted to the 4.19 Binder and freezer paths.
 * Copyright (C) 2008-2019 OPLUS Mobile Comm Corp., Ltd.
 */
#include <linux/cgroup.h>
#include <linux/freezer.h>
#include <linux/hashtable.h>
#include <linux/init.h>
#include <linux/ip.h>
#include <linux/jiffies.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/netlink.h>
#include <linux/oplus_hans.h>
#include <linux/sched/jobctl.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <net/genetlink.h>
#include <net/inet_sock.h>
#include <net/ipv6.h>
#include <net/tcp.h>

#define HANS_CMD			1
#define HANS_ATTR_MSG		1
#define HANS_KERNEL_PORT	0x15356
#define HANS_MIN_APP_UID	10000
#define HANS_MAX_WATCHES	1024
#define HANS_CGRPV2_QUERY	(-8000)
#define HANS_CGRPV2_SUPPORT	(-99)

enum hans_event_type {
	HANS_ASYNC_BINDER,
	HANS_SYNC_BINDER,
	HANS_FROZEN_TRANS,
	HANS_SIGNAL,
	HANS_PKG,
	HANS_LOOPBACK = 8,
};

enum hans_package_cmd {
	HANS_ADD_UID,
	HANS_DEL_UID,
	HANS_DEL_ALL,
};

struct hans_msg {
	int type;
	int port;
	int caller_uid;
	int caller_pid;
	int target_pid;
	int target_uid;
	int pkg_cmd;
	int code;
	char rpc_name[140];
	int persistent;
};

struct hans_watch {
	struct hlist_node node;
	uid_t uid;
	bool armed;
	bool persistent;
	bool seen_data;
	unsigned long last_rx;
};

static struct genl_family hans_family;
static DEFINE_SPINLOCK(hans_lock);
static DEFINE_HASHTABLE(hans_watches, 6);
static unsigned int hans_watch_count;
static u32 hans_portid;

static int hans_send(u32 portid, enum hans_event_type type,
		     int from_pid, int from_uid, int to_pid, int to_uid,
		     const char *rpc, int code)
{
	struct hans_msg msg = {
		.type = type,
		.port = HANS_KERNEL_PORT,
		.caller_uid = from_uid,
		.caller_pid = from_pid,
		.target_pid = to_pid,
		.target_uid = to_uid,
		.pkg_cmd = -1,
		.code = code,
	};
	struct sk_buff *skb;
	void *hdr;

	if (!portid || portid != READ_ONCE(hans_portid))
		return -ENOTCONN;
	strscpy(msg.rpc_name, rpc, sizeof(msg.rpc_name));
	skb = genlmsg_new(nla_total_size(sizeof(msg)), GFP_ATOMIC);
	if (!skb)
		return -ENOMEM;
	hdr = genlmsg_put(skb, portid, 0, &hans_family, 0, HANS_CMD);
	if (!hdr || nla_put(skb, HANS_ATTR_MSG, sizeof(msg), &msg)) {
		nlmsg_free(skb);
		return -EMSGSIZE;
	}
	genlmsg_end(skb, hdr);
	return genlmsg_unicast(&init_net, skb, portid);
}

static void hans_notify_uid(u32 portid, uid_t uid)
{
	hans_send(portid, HANS_PKG, -1, -1, -1, uid, "PKG", -1);
}

static struct hans_watch *hans_find_watch(uid_t uid)
{
	struct hans_watch *watch;

	hash_for_each_possible(hans_watches, watch, node, uid)
		if (watch->uid == uid)
			return watch;
	return NULL;
}

static void hans_delete_watch(struct hans_watch *watch)
{
	hash_del(&watch->node);
	kfree(watch);
	hans_watch_count--;
}

static void hans_clear_watches(void)
{
	struct hans_watch *watch;
	struct hlist_node *tmp;
	unsigned int bucket;

	hash_for_each_safe(hans_watches, bucket, tmp, watch, node)
		hans_delete_watch(watch);
}

static int hans_package_request(u32 portid, const struct hans_msg *msg)
{
	struct hans_watch *watch, *new = NULL;
	unsigned long flags;
	bool report = false;
	int ret = 0;

	if (msg->pkg_cmd < HANS_ADD_UID || msg->pkg_cmd > HANS_DEL_ALL ||
	    msg->persistent < 0 || msg->persistent > 2 ||
	    (msg->pkg_cmd != HANS_DEL_ALL && msg->target_uid < HANS_MIN_APP_UID))
		return -EINVAL;
	if (msg->pkg_cmd == HANS_ADD_UID && msg->persistent < 2) {
		new = kzalloc(sizeof(*new), GFP_KERNEL);
		if (!new)
			return -ENOMEM;
		new->uid = msg->target_uid;
	}

	spin_lock_irqsave(&hans_lock, flags);
	if (portid != hans_portid) {
		ret = -ENOTCONN;
		goto unlock;
	}
	if (msg->pkg_cmd == HANS_DEL_ALL) {
		hans_clear_watches();
		goto unlock;
	}
	watch = hans_find_watch(msg->target_uid);
	if (!watch) {
		if (!new)
			goto unlock;
		if (hans_watch_count == HANS_MAX_WATCHES) {
			ret = -ENOSPC;
			goto unlock;
		}
		watch = new;
		new = NULL;
		hash_add(hans_watches, &watch->node, watch->uid);
		hans_watch_count++;
	}
	if (msg->pkg_cmd == HANS_DEL_UID) {
		watch->armed = false;
	} else if (msg->persistent == 2) {
		watch->persistent = false;
		watch->seen_data = false;
	} else if (msg->persistent == 1) {
		watch->persistent = true;
	} else {
		report = watch->persistent && watch->seen_data &&
			 time_before(jiffies, watch->last_rx + HZ);
		watch->armed = !report;
	}
	if (!watch->armed && !watch->persistent)
		hans_delete_watch(watch);
unlock:
	spin_unlock_irqrestore(&hans_lock, flags);
	kfree(new);
	if (report)
		hans_notify_uid(portid, msg->target_uid);
	return ret;
}

static void hans_report_cgroupv2(u32 portid)
{
	hans_send(portid, HANS_PKG, -1, -1, -1, -1, "PKG", HANS_CGRPV2_SUPPORT);
}

static int hans_request(struct sk_buff *skb, struct genl_info *info)
{
	struct nlattr *attr = info->attrs[HANS_ATTR_MSG];
	u32 portid = info->snd_portid;
	kuid_t uid = NETLINK_CREDS(skb)->uid;
	struct hans_msg msg = {};
	unsigned long flags;
	int ret;

	BUILD_BUG_ON(sizeof(struct hans_msg) != 176);
	if (!uid_eq(uid, GLOBAL_ROOT_UID) && !uid_eq(uid, KUIDT_INIT(1000)))
		return -EPERM;
	if (!attr || !portid ||
	    (nla_len(attr) != offsetof(struct hans_msg, persistent) &&
	     nla_len(attr) != sizeof(struct hans_msg)))
		return -EINVAL;
	nla_memcpy(&msg, attr, sizeof(msg));
	if (msg.type == HANS_LOOPBACK) {
		spin_lock_irqsave(&hans_lock, flags);
		if (hans_portid != portid)
			hans_clear_watches();
		WRITE_ONCE(hans_portid, portid);
		spin_unlock_irqrestore(&hans_lock, flags);
		ret = hans_send(portid, HANS_LOOPBACK, -1, -1, -1, -1,
				"loop back", 1);
		if (!ret)
			hans_report_cgroupv2(portid);
		return ret;
	}

	if (portid != READ_ONCE(hans_portid))
		return -ENOTCONN;
	switch (msg.type) {
	case HANS_PKG:
		return hans_package_request(portid, &msg);
	case HANS_FROZEN_TRANS:
		if (msg.target_uid == HANS_CGRPV2_QUERY)
			hans_report_cgroupv2(portid);
		else if (msg.target_uid >= 0)
			oplus_hans_binder_query(msg.target_uid);
		else
			return -EINVAL;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static int hans_peer_closed(struct notifier_block *nb, unsigned long event,
			    void *data)
{
	struct netlink_notify *n = data;
	unsigned long flags;

	if (event != NETLINK_URELEASE || n->protocol != NETLINK_GENERIC ||
	    n->net != &init_net)
		return NOTIFY_DONE;

	spin_lock_irqsave(&hans_lock, flags);
	if (hans_portid == n->portid) {
		WRITE_ONCE(hans_portid, 0);
		hans_clear_watches();
	}
	spin_unlock_irqrestore(&hans_lock, flags);
	return NOTIFY_DONE;
}

static struct notifier_block hans_netlink_notifier = {
	.notifier_call = hans_peer_closed,
};

static const struct nla_policy hans_policy[HANS_ATTR_MSG + 1] = {
	[HANS_ATTR_MSG] = { .type = NLA_BINARY, .len = sizeof(struct hans_msg) },
};

static const struct genl_ops hans_ops[] = {
	{ .cmd = HANS_CMD, .policy = hans_policy, .doit = hans_request },
};

static struct genl_family hans_family = {
	.name = "oplus_hans",
	.version = 1,
	.maxattr = HANS_ATTR_MSG,
	.ops = hans_ops,
	.n_ops = ARRAY_SIZE(hans_ops),
};

static bool hans_task_frozen(struct task_struct *task)
{
	struct task_struct *leader;
	bool in_freezer;

	rcu_read_lock();
	leader = READ_ONCE(task->group_leader);
	in_freezer = cgroup_task_frozen(task) || cgroup_task_freeze(task) ||
		     cgroup_freezing(leader) || frozen(leader);
	rcu_read_unlock();
	return in_freezer;
}

bool oplus_hans_binder_target(struct task_struct *from, struct task_struct *to,
			      bool binder_frozen)
{
	return READ_ONCE(hans_portid) && from && to && from != to &&
	       from_kuid(&init_user_ns, task_uid(to)) >= HANS_MIN_APP_UID &&
	       (binder_frozen || hans_task_frozen(to));
}

void oplus_hans_binder_event(struct task_struct *from, struct task_struct *to,
			     bool reply, bool oneway, int code, const char *token)
{
	bool async = !reply && oneway;
	const char *rpc = reply ? "SYNC_BINDER_REPLY" : "SYNC_BINDER";

	hans_send(READ_ONCE(hans_portid), async ? HANS_ASYNC_BINDER : HANS_SYNC_BINDER,
		  task_tgid_nr(from), from_kuid(&init_user_ns, task_uid(from)),
		  task_tgid_nr(to), from_kuid(&init_user_ns, task_uid(to)),
		  async ? token : rpc, async ? code : -1);
}

void oplus_hans_binder_pending(uid_t uid)
{
	hans_send(READ_ONCE(hans_portid), HANS_FROZEN_TRANS, -1, -1, -1, uid,
		  "FROZEN_TRANS_PROC", 1);
}

bool oplus_hans_signal_target(struct task_struct *task, int sig)
{
	return READ_ONCE(hans_portid) &&
	       (sig == SIGKILL || sig == SIGTERM || sig == SIGABRT || sig == SIGQUIT) &&
	       hans_task_frozen(task);
}

void oplus_hans_signal_event(struct task_struct *target, int sig)
{
	hans_send(READ_ONCE(hans_portid), HANS_SIGNAL, task_tgid_nr(current),
		  from_kuid(&init_user_ns, current_uid()), task_tgid_nr(target),
		  from_kuid(&init_user_ns, task_uid(target)), "signal", sig);
}

static bool hans_tcp_data(const struct sk_buff *skb, u8 family)
{
	struct tcphdr buffer;
	const struct tcphdr *tcp;
	unsigned int offset;

	if (family == NFPROTO_IPV4) {
		offset = skb_network_offset(skb) + ip_hdrlen(skb);
	} else if (IS_BUILTIN(CONFIG_IPV6)) {
		offset = 0;
		if (ipv6_find_hdr(skb, &offset, IPPROTO_TCP, NULL, NULL) < 0)
			return false;
	} else {
		return false;
	}
	tcp = skb_header_pointer(skb, offset, sizeof(buffer), &buffer);
	return tcp && tcp->doff >= 5 && skb->len > offset + tcp->doff * 4;
}

static unsigned int hans_packet(void *priv, struct sk_buff *skb,
				const struct nf_hook_state *state)
{
	struct hans_watch *watch;
	struct sock *sk;
	unsigned long flags;
	u32 portid = 0;
	uid_t uid;

	if (!READ_ONCE(hans_portid) || !READ_ONCE(hans_watch_count))
		return NF_ACCEPT;
	sk = skb_to_full_sk(skb);
	if (!sk || !sk_fullsock(sk) || sk->sk_protocol != IPPROTO_TCP)
		return NF_ACCEPT;
	uid = from_kuid(&init_user_ns, sk->sk_uid);
	if (uid < HANS_MIN_APP_UID || uid == (uid_t)-1)
		return NF_ACCEPT;

	spin_lock_irqsave(&hans_lock, flags);
	watch = hans_find_watch(uid);
	if (watch) {
		if (watch->persistent && hans_tcp_data(skb, state->pf)) {
			watch->seen_data = true;
			watch->last_rx = jiffies;
		}
		if (watch->armed) {
			portid = hans_portid;
			watch->armed = false;
			if (!watch->persistent)
				hans_delete_watch(watch);
		}
	}
	spin_unlock_irqrestore(&hans_lock, flags);
	if (portid)
		hans_notify_uid(portid, uid);
	return NF_ACCEPT;
}

static const struct nf_hook_ops hans_packet_hooks[] = {
	{
		.hook = hans_packet,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_SELINUX_LAST + 1,
	},
#if IS_BUILTIN(CONFIG_IPV6)
	{
		.hook = hans_packet,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP6_PRI_SELINUX_LAST + 1,
	},
#endif
};

static int __init hans_init(void)
{
	int ret;

	ret = netlink_register_notifier(&hans_netlink_notifier);
	if (ret)
		return ret;
	ret = genl_register_family(&hans_family);
	if (ret)
		goto unregister_notifier;
	ret = nf_register_net_hooks(&init_net, hans_packet_hooks,
				    ARRAY_SIZE(hans_packet_hooks));
	if (!ret)
		return 0;
	genl_unregister_family(&hans_family);
unregister_notifier:
	netlink_unregister_notifier(&hans_netlink_notifier);
	return ret;
}
late_initcall(hans_init);
