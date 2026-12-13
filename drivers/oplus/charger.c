// SPDX-License-Identifier: GPL-2.0-only
/*
 * Oplus charger class attributes for the MT6833 MediaTek charger in this
 * 4.14 tree. This tree has no pmic_voter/BBC_ENABLE votable, so the two
 * Oplus pause votes are stored locally and consumed by
 * charger_check_status() in mtk_charger.c (see oplus_charger_paused()).
 * The SOH and TYPEC_CC_ORIENTATION properties do not exist in 4.14
 * power_supply, so the battery_soh/typec_cc_orientation attributes are
 * dropped (usb sysfs device kept, empty).
 */
#include <linux/device.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/oplus_charger.h>
#include <linux/power_supply.h>

/* Defined in mtk_charger.c; wakes the charger manager thread (MTK_CHARGER=y is a Kconfig dependency of CONFIG_OPLUS_CHG_COMPAT). */
extern void mtk_charger_wake_up(void);

#define OPLUS_MMI_CHG_VOTER	"OPLUS_MMI_CHG"
#define OPLUS_CHARGE_LIMIT_VOTER	"OPLUS_CHARGE_LIMIT"

static DEFINE_MUTEX(oplus_charge_lock);
static bool oplus_mmi_chg_paused;
static bool oplus_charge_limit_paused;

bool oplus_charger_paused(void)
{
	bool paused;

	mutex_lock(&oplus_charge_lock);
	paused = oplus_mmi_chg_paused || oplus_charge_limit_paused;
	mutex_unlock(&oplus_charge_lock);
	return paused;
}

static bool charge_pause_get(const char *voter)
{
	bool paused;

	mutex_lock(&oplus_charge_lock);
	paused = !strcmp(voter, OPLUS_MMI_CHG_VOTER) ? oplus_mmi_chg_paused :
		 oplus_charge_limit_paused;
	mutex_unlock(&oplus_charge_lock);
	return paused;
}

static ssize_t charge_pause_show(const char *voter, bool inverted, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n",
			 charge_pause_get(voter) != inverted);
}

static ssize_t charge_pause_store(const char *voter, bool inverted,
			  const char *buf, size_t count)
{
	struct power_supply *battery;
	unsigned int value;
	bool paused, was_paused;

	if (kstrtouint(buf, 10, &value) || value > 1)
		return -EINVAL;

	paused = value != inverted;
	mutex_lock(&oplus_charge_lock);
	if (!strcmp(voter, OPLUS_MMI_CHG_VOTER)) {
		was_paused = oplus_mmi_chg_paused;
		oplus_mmi_chg_paused = paused;
	} else {
		was_paused = oplus_charge_limit_paused;
		oplus_charge_limit_paused = paused;
	}
	mutex_unlock(&oplus_charge_lock);

	if (was_paused != paused) {
		/* The MTK manager polls every CHARGING_INTERVAL; wake it now. */
		mtk_charger_wake_up();

		battery = power_supply_get_by_name("battery");
		if (battery) {
			power_supply_changed(battery);
			power_supply_put(battery);
		}
	}
	return count;
}

static ssize_t mmi_charging_enable_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	return charge_pause_show(OPLUS_MMI_CHG_VOTER, true, buf);
}

static ssize_t mmi_charging_enable_store(struct device *dev,
					 struct device_attribute *attr,
					 const char *buf, size_t count)
{
	return charge_pause_store(OPLUS_MMI_CHG_VOTER, true, buf, count);
}
static DEVICE_ATTR(mmi_charging_enable, 0664, mmi_charging_enable_show,
		   mmi_charging_enable_store);

static ssize_t charge_limit_pause_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	return charge_pause_show(OPLUS_CHARGE_LIMIT_VOTER, false, buf);
}

static ssize_t charge_limit_pause_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	return charge_pause_store(OPLUS_CHARGE_LIMIT_VOTER, false, buf, count);
}
static DEVICE_ATTR(charge_limit_pause, 0664, charge_limit_pause_show,
		   charge_limit_pause_store);

struct chg_attribute {
	struct device_attribute attr;
	enum power_supply_property prop;
	int divisor;
};

static ssize_t chg_read_property(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	const struct chg_attribute *entry =
		container_of(attr, struct chg_attribute, attr);
	union power_supply_propval value;
	struct power_supply *supply;
	int ret;

	supply = power_supply_get_by_name(dev_get_drvdata(dev));
	if (!supply)
		return -ENODEV;
	ret = power_supply_get_property(supply, entry->prop, &value);
	power_supply_put(supply);
	if (ret)
		return ret;
	return scnprintf(buf, PAGE_SIZE, "%d\n", value.intval / entry->divisor);
}

#define CHG_ATTRIBUTE(_name, _prop, _divisor)				\
	static struct chg_attribute chg_attr_##_name = {			\
		.attr = __ATTR(_name, 0444, chg_read_property, NULL),	\
		.prop = POWER_SUPPLY_PROP_##_prop,			\
		.divisor = _divisor,					\
	}

CHG_ATTRIBUTE(authenticate, AUTHENTIC, 1);
CHG_ATTRIBUTE(battery_cc, CYCLE_COUNT, 1);
CHG_ATTRIBUTE(battery_fcc, CHARGE_FULL, 1000);
CHG_ATTRIBUTE(battery_rm, CHARGE_COUNTER, 1000);
CHG_ATTRIBUTE(design_capacity, CHARGE_FULL_DESIGN, 1000);
CHG_ATTRIBUTE(online, ONLINE, 1);

static struct attribute *battery_attrs[] = {
	&chg_attr_authenticate.attr.attr,
	&chg_attr_battery_cc.attr.attr,
	&chg_attr_battery_fcc.attr.attr,
	&chg_attr_battery_rm.attr.attr,
	&chg_attr_design_capacity.attr.attr,
	&dev_attr_mmi_charging_enable.attr,
	&dev_attr_charge_limit_pause.attr,
	NULL,
};
ATTRIBUTE_GROUPS(battery);

/* No TYPEC_CC_ORIENTATION property exists in this 4.14 tree; the usb
 * device is kept (empty) so /sys/class/oplus_chg/usb still exists. */
static struct attribute *usb_attrs[] = {
	NULL,
};
ATTRIBUTE_GROUPS(usb);

static struct attribute *ac_attrs[] = {
	&chg_attr_online.attr.attr,
	NULL,
};
ATTRIBUTE_GROUPS(ac);

static int wired_adapter_power(struct power_supply *usb, int *power)
{
	union power_supply_propval value;
	int ret;

	*power = 0;
	ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &value);
	if (ret || !value.intval)
		return ret;
	ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_REAL_TYPE, &value);
	if (ret)
		return ret;

	switch (value.intval) {
	case POWER_SUPPLY_TYPE_USB_PD:
	case POWER_SUPPLY_TYPE_USB_PD_DRP:
		ret = power_supply_get_property(usb, POWER_SUPPLY_PROP_APDO_MAX, &value);
		if (ret)
			return ret;
		*power = value.intval > 0 ? value.intval * 1000 : 18000;
		break;
	case POWER_SUPPLY_TYPE_USB_DCP:
	case POWER_SUPPLY_TYPE_USB_ACA:
	case POWER_SUPPLY_TYPE_USB_TYPE_C:
		*power = 10000;
		break;
	case POWER_SUPPLY_TYPE_USB_CDP:
		*power = 7500;
		break;
	case POWER_SUPPLY_TYPE_USB:
		*power = 2500;
		break;
	}
	return 0;
}

static ssize_t adapter_power_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct power_supply *usb;
	int power, ret;

	usb = power_supply_get_by_name("usb");
	if (!usb)
		return -ENODEV;
	ret = wired_adapter_power(usb, &power);
	power_supply_put(usb);
	if (ret)
		return ret;
	return scnprintf(buf, PAGE_SIZE, "%d\n", power);
}
static DEVICE_ATTR_RO(adapter_power);

static struct attribute *common_attrs[] = {
	&dev_attr_adapter_power.attr,
	NULL,
};
ATTRIBUTE_GROUPS(common);

static int __init oplus_charger_init(void)
{
	struct device *battery, *usb, *common, *ac;
	struct class *class;
	int ret;

	class = class_create(THIS_MODULE, "oplus_chg");
	if (IS_ERR(class))
		return PTR_ERR(class);

	battery = device_create_with_groups(class, NULL, 0, "bms",
					    battery_groups, "battery");
	if (IS_ERR(battery)) {
		ret = PTR_ERR(battery);
		goto destroy_class;
	}
	usb = device_create_with_groups(class, NULL, 0, "usb",
					usb_groups, "usb");
	if (IS_ERR(usb)) {
		ret = PTR_ERR(usb);
		goto unregister_battery;
	}
	common = device_create_with_groups(class, NULL, 0, NULL,
					   common_groups, "common");
	if (IS_ERR(common)) {
		ret = PTR_ERR(common);
		goto unregister_usb;
	}
	ac = device_create_with_groups(class, NULL, 0, "ac", ac_groups, "ac");
	if (!IS_ERR(ac))
		return 0;

	ret = PTR_ERR(ac);
	device_unregister(common);
unregister_usb:
	device_unregister(usb);
unregister_battery:
	device_unregister(battery);
destroy_class:
	class_destroy(class);
	return ret;
}
late_initcall(oplus_charger_init);
