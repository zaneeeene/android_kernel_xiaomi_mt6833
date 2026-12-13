// SPDX-License-Identifier: GPL-2.0-only
/*
 * Theia event transport and power-key display checks, ported to MT6833.
 *
 * The ruby original uses Xiaomi's mi_disp notifier
 * (drivers/gpu/drm/mediatek/mi_disp), which does not exist in this tree.
 * Display state is therefore tracked through the fbdev notifier instead:
 * FB_EVENT_BLANK reports the blank value for the (primary) fbdev, and
 * FB_BLANK_UNBLANK (0) means the display is on. display_mode keeps the
 * original 1=on semantics used by the power-key logic below.
 * Caveat: this relies on fbdev blank notifications firing for the MTK
 * DRM fbdev emulation on this device.
 */
#include <linux/init.h>
#include <linux/input.h>
#include <linux/jiffies.h>
#include <linux/netlink.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <net/genetlink.h>

#include <linux/fb.h>

enum {
	THEIA_CMD_DOWNLINK = 1,
	THEIA_CMD_UPLINK,
};

enum {
	THEIA_ATTR_COMMON = 1,
	THEIA_ATTR_DCS,
	THEIA_ATTR_EVENT,
};

#define THEIA_LIGHT_UP		0x0201
#define THEIA_SHUTDOWN		0x0202
#define THEIA_DISPLAY_LOGS	0x4000104b
#define THEIA_TIMEOUT		(20 * HZ)

struct theia_packet {
	int type;
	char tag[128];
	char event_id[128];
	size_t len;
	char data[96];
} __packed;

static struct genl_family theia_family;
static u32 theia_portid;
static DEFINE_SPINLOCK(theia_lock);
static int display_mode = -1;
static unsigned long display_deadline;
static int pending_event;

static int theia_register_peer(struct sk_buff *skb, struct genl_info *info)
{
	kuid_t uid = NETLINK_CREDS(skb)->uid;
	unsigned int i;

	if (!uid_eq(uid, GLOBAL_ROOT_UID) && !uid_eq(uid, KUIDT_INIT(1000)))
		return -EPERM;

	for (i = THEIA_ATTR_COMMON; i <= THEIA_ATTR_EVENT; i++) {
		if (info->attrs[i] &&
		    !nla_strcmp(info->attrs[i], "theia_kevent")) {
			WRITE_ONCE(theia_portid, info->snd_portid);
			return 0;
		}
	}
	return -EINVAL;
}

static int theia_peer_closed(struct notifier_block *nb, unsigned long event,
			     void *data)
{
	struct netlink_notify *n = data;

	if (event == NETLINK_URELEASE && n->protocol == NETLINK_GENERIC &&
	    n->net == &init_net)
		cmpxchg(&theia_portid, n->portid, 0);
	return NOTIFY_DONE;
}

static struct notifier_block theia_netlink_notifier = {
	.notifier_call = theia_peer_closed,
};

static const struct nla_policy theia_policy[THEIA_ATTR_EVENT + 1] = {
	[THEIA_ATTR_COMMON] = { .type = NLA_BINARY, .len = sizeof("theia_kevent") },
	[THEIA_ATTR_DCS] = { .type = NLA_BINARY, .len = sizeof("theia_kevent") },
	[THEIA_ATTR_EVENT] = { .type = NLA_BINARY, .len = sizeof("theia_kevent") },
};

static const struct genl_ops theia_ops[] = {
	{
		.cmd = THEIA_CMD_DOWNLINK,
		.policy = theia_policy,
		.doit = theia_register_peer,
	},
};

static struct genl_family theia_family = {
	.name = "theia_monitor",
	.version = 1,
	.maxattr = THEIA_ATTR_EVENT,
	.ops = theia_ops,
	.n_ops = ARRAY_SIZE(theia_ops),
};

static void theia_send_display_event(int event)
{
	struct theia_packet packet = {
		.tag = "CriticalLog",
		.event_id = "Theia",
	};
	u32 portid = READ_ONCE(theia_portid);
	struct sk_buff *skb;
	size_t len;
	void *hdr;

	if (!portid)
		return;

	packet.len = scnprintf(packet.data, sizeof(packet.data),
			       "event_id: %d. loginfo: %d. pid: 0. extrainfo: null",
			       event, THEIA_DISPLAY_LOGS) + 1;
	len = offsetof(struct theia_packet, data) + packet.len;
	skb = genlmsg_new(nla_total_size(len), GFP_KERNEL);
	if (!skb)
		return;
	hdr = genlmsg_put(skb, portid, 0, &theia_family, 0, THEIA_CMD_UPLINK);
	if (!hdr || nla_put(skb, THEIA_ATTR_EVENT, len, &packet)) {
		nlmsg_free(skb);
		return;
	}
	genlmsg_end(skb, hdr);
	genlmsg_unicast(&init_net, skb, portid);
}

static void theia_display_timeout(struct work_struct *work)
{
	unsigned long flags;
	int event = 0;

	spin_lock_irqsave(&theia_lock, flags);
	if (pending_event && time_after_eq(jiffies, display_deadline)) {
		event = pending_event;
		pending_event = 0;
	}
	spin_unlock_irqrestore(&theia_lock, flags);

	if (event)
		theia_send_display_event(event);
}

static DECLARE_DELAYED_WORK(theia_display_work, theia_display_timeout);

static int theia_display_update(struct notifier_block *nb,
				unsigned long event, void *data)
{
	unsigned long flags;
	int mode;

	if (event != FB_EVENT_BLANK || !data)
		return NOTIFY_DONE;

	mode = (*(int *)data == FB_BLANK_UNBLANK) ? 1 : 0;
	spin_lock_irqsave(&theia_lock, flags);
	display_mode = mode;
	if ((pending_event == THEIA_LIGHT_UP && mode == 1) ||
	    (pending_event == THEIA_SHUTDOWN && mode != 1))
		pending_event = 0;
	spin_unlock_irqrestore(&theia_lock, flags);
	return NOTIFY_OK;
}

static struct notifier_block theia_display_notifier = {
	.notifier_call = theia_display_update,
};

static void theia_key_event(struct input_handle *handle, unsigned int type,
			     unsigned int code, int value)
{
	unsigned long flags;

	if (type != EV_KEY || code != KEY_POWER || value != 1 ||
	    !READ_ONCE(theia_portid))
		return;

	spin_lock_irqsave(&theia_lock, flags);
	if (display_mode >= 0 && !pending_event) {
		pending_event = display_mode == 1 ?
				THEIA_SHUTDOWN : THEIA_LIGHT_UP;
		display_deadline = jiffies + THEIA_TIMEOUT;
		mod_delayed_work(system_wq, &theia_display_work, THEIA_TIMEOUT);
	}
	spin_unlock_irqrestore(&theia_lock, flags);
}

static int theia_input_connect(struct input_handler *handler,
			       struct input_dev *dev,
			       const struct input_device_id *id)
{
	struct input_handle *handle;
	int ret;

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;
	handle->dev = dev;
	handle->handler = handler;
	handle->name = "theia_powerkey";

	ret = input_register_handle(handle);
	if (ret)
		goto free_handle;
	ret = input_open_device(handle);
	if (!ret)
		return 0;
	input_unregister_handle(handle);
free_handle:
	kfree(handle);
	return ret;
}

static void theia_input_disconnect(struct input_handle *handle)
{
	input_close_device(handle);
	input_unregister_handle(handle);
	kfree(handle);
}

static const struct input_device_id theia_input_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
		.evbit = { BIT_MASK(EV_KEY) },
		.keybit = { [BIT_WORD(KEY_POWER)] = BIT_MASK(KEY_POWER) },
	},
	{},
};

static struct input_handler theia_input_handler = {
	.name = "theia_powerkey",
	.event = theia_key_event,
	.connect = theia_input_connect,
	.disconnect = theia_input_disconnect,
	.id_table = theia_input_ids,
};

static int __init theia_init(void)
{
	int ret;

	ret = netlink_register_notifier(&theia_netlink_notifier);
	if (ret)
		return ret;
	ret = genl_register_family(&theia_family);
	if (ret)
		goto unregister_netlink_notifier;
	ret = fb_register_client(&theia_display_notifier);
	if (ret)
		goto unregister_family;
	ret = input_register_handler(&theia_input_handler);
	if (!ret)
		return 0;
	fb_unregister_client(&theia_display_notifier);
unregister_family:
	genl_unregister_family(&theia_family);
unregister_netlink_notifier:
	netlink_unregister_notifier(&theia_netlink_notifier);
	return ret;
}
late_initcall(theia_init);
