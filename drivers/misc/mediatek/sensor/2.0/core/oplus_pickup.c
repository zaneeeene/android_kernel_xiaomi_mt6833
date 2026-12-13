// SPDX-License-Identifier: GPL-2.0-only
/* Reno11 pickup subset of the Oplus virtual sensor ABI, backed by ruby nanohub. */
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include "hf_manager.h"

/* Oplus sensor type 78 has zero-based event/command handle 77. */
#define PICKUP_HANDLE 77
#define PICKUP_DEVICE "m_virtual_sensor_misc"

/* Wire format from Oplus oplus_sensor_event.h. */
struct pickup_event {
	s64 timestamp;
	s8 handle, action, status, reserved;
	s32 word[6];
} __packed;

static struct hf_client *client;
static DEFINE_MUTEX(control_lock);
static bool enabled;
static s64 period_ns = 120 * NSEC_PER_MSEC;
static atomic_t report_count = ATOMIC_INIT(0);

static int pickup_command(int action, s64 period)
{
	struct hf_manager_cmd cmd = {
		.sensor_type = SENSOR_TYPE_PICK_UP_GESTURE,
		.action = action,
	};
	struct hf_manager_batch batch = { .delay = period };

	if (action == HF_MANAGER_SENSOR_ENABLE) {
		cmd.length = sizeof(batch);
		memcpy(cmd.data, &batch, sizeof(batch));
	}
	return hf_client_control_sensor(client, &cmd);
}

static ssize_t virtual_sensoractive_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	/* camera, free fall, pickup, fingerprint, flat, chop, AOD */
	return scnprintf(buf, PAGE_SIZE, "0,0,%d,0,0,0,0\n", READ_ONCE(enabled));
}

static ssize_t virtual_sensoractive_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	int handle, enable, ret;
	char extra;

	if (sscanf(buf, "%d,%d %c", &handle, &enable, &extra) != 2 ||
	    handle != PICKUP_HANDLE || (enable != 0 && enable != 1))
		return -EINVAL;
	mutex_lock(&control_lock);
	ret = pickup_command(enable ? HF_MANAGER_SENSOR_ENABLE :
			     HF_MANAGER_SENSOR_DISABLE, period_ns);
	if (!ret)
		WRITE_ONCE(enabled, enable);
	mutex_unlock(&control_lock);
	return ret < 0 ? ret : (ssize_t)count;
}
static DEVICE_ATTR_RW(virtual_sensoractive);

static ssize_t pickup_set_period(s64 period, size_t count)
{
	int ret = 0;

	mutex_lock(&control_lock);
	/* The donor pickup sensor does not buffer events for batched delivery. */
	if (enabled)
		ret = pickup_command(HF_MANAGER_SENSOR_ENABLE, period);
	if (!ret)
		period_ns = period;
	mutex_unlock(&control_lock);
	return ret < 0 ? ret : (ssize_t)count;
}

static ssize_t virtual_sensordelay_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	int handle;
	long long period;
	char extra;

	if (sscanf(buf, "%d,%lld %c", &handle, &period, &extra) != 2 ||
	    handle != PICKUP_HANDLE || period < 0)
		return -EINVAL;
	return pickup_set_period(period, count);
}

static ssize_t virtual_sensorbatch_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	int handle, flag;
	long long period, latency;
	char extra;

	if (sscanf(buf, "%d,%d,%lld,%lld %c", &handle, &flag, &period,
		   &latency, &extra) != 4 || handle != PICKUP_HANDLE ||
	    period < 0 || latency < 0)
		return -EINVAL;
	return pickup_set_period(period, count);
}

static ssize_t virtual_sensorflush_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	int handle, ret;

	if (kstrtoint(buf, 10, &handle) || handle != PICKUP_HANDLE)
		return -EINVAL;
	mutex_lock(&control_lock);
	ret = enabled ? pickup_command(HF_MANAGER_SENSOR_FLUSH, 0) : -EINVAL;
	mutex_unlock(&control_lock);
	return ret < 0 ? ret : (ssize_t)count;
}

static ssize_t zero_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR(virtual_sensordelay, 0644, zero_show, virtual_sensordelay_store);
static DEVICE_ATTR(virtual_sensorbatch, 0644, zero_show, virtual_sensorbatch_store);
static DEVICE_ATTR(virtual_sensorflush, 0644, zero_show, virtual_sensorflush_store);
static DEVICE_ATTR(virtual_sensordevnum, 0444, zero_show, NULL);

static struct attribute *pickup_attrs[] = {
	&dev_attr_virtual_sensoractive.attr,
	&dev_attr_virtual_sensordelay.attr,
	&dev_attr_virtual_sensorbatch.attr,
	&dev_attr_virtual_sensorflush.attr,
	&dev_attr_virtual_sensordevnum.attr,
	NULL,
};
ATTRIBUTE_GROUPS(pickup);

static unsigned int pickup_poll(struct file *file, poll_table *wait)
{
	struct hf_client_fifo *fifo = &client->hf_fifo;

	poll_wait(file, &fifo->wait, wait);
	return READ_ONCE(fifo->head) != READ_ONCE(fifo->tail) ?
		POLLIN | POLLRDNORM : 0;
}

static ssize_t pickup_read(struct file *file, char __user *buf, size_t count,
			   loff_t *pos)
{
	struct hf_manager_event sample;
	size_t copied = 0;
	int ret;

	BUILD_BUG_ON(sizeof(struct pickup_event) != 36);
	if (!count)
		return 0;
	if (count < sizeof(struct pickup_event))
		return -EINVAL;
	while (count - copied >= sizeof(struct pickup_event)) {
		struct pickup_event event = { .handle = PICKUP_HANDLE };
		long timeout = (copied || file->f_flags & O_NONBLOCK) ?
				0 : MAX_SCHEDULE_TIMEOUT;

		ret = hf_client_poll_sensor_timeout(client, &sample, 1, timeout);
		if (ret < 0)
			return copied ? (ssize_t)copied :
			       (ret == -ETIMEDOUT ? -EAGAIN : ret);
		if (!ret || sample.sensor_type != SENSOR_TYPE_PICK_UP_GESTURE ||
		    (sample.action != DATA_ACTION && sample.action != FLUSH_ACTION))
			continue;

		event.action = sample.action;
		if (sample.action == DATA_ACTION) {
			event.timestamp = sample.timestamp;
			event.word[0] = sample.word[0];
			event.word[1] = atomic_inc_return(&report_count);
		}
		if (copy_to_user(buf + copied, &event, sizeof(event)))
			return copied ? (ssize_t)copied : -EFAULT;
		copied += sizeof(event);
	}
	return copied;
}

static const struct file_operations pickup_fops = {
	.owner = THIS_MODULE,
	.open = nonseekable_open,
	.read = pickup_read,
	.poll = pickup_poll,
	.llseek = no_llseek,
};

static int __init pickup_init(void)
{
	struct class *cls;
	struct device *dev;
	int major, ret;

	client = hf_client_create();
	if (!client)
		return -ENOMEM;
	major = __register_chrdev(0, 0, 1, PICKUP_DEVICE, &pickup_fops);
	if (major < 0) {
		ret = major;
		goto free_client;
	}
	cls = class_create(THIS_MODULE, "oplus_sensor");
	if (IS_ERR(cls)) {
		ret = PTR_ERR(cls);
		goto unregister_chrdev;
	}
	dev = device_create_with_groups(cls, NULL, MKDEV(major, 0), NULL,
					pickup_groups, PICKUP_DEVICE);
	if (!IS_ERR(dev))
		return 0;
	ret = PTR_ERR(dev);
	class_destroy(cls);
unregister_chrdev:
	__unregister_chrdev(major, 0, 1, PICKUP_DEVICE);
free_client:
	hf_client_destroy(client);
	return ret;
}
late_initcall(pickup_init);
