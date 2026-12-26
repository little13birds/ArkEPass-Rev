// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual battery power_supply driver for Passport QEMU simulator.
 * Reports 100% capacity + Charging so epass_drm_app battery.c lights up
 * the full charging indicator identically to a plugged-in real device.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>

static struct platform_device *g_pdev;
static struct power_supply *g_psy;

static enum power_supply_property sim_batt_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_TECHNOLOGY,
};

static int sim_batt_get_prop(struct power_supply *psy,
			     enum power_supply_property psp,
			     union power_supply_propval *val)
{
	(void)psy;
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = POWER_SUPPLY_STATUS_CHARGING;
		return 0;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = 100;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = 4200000;
		return 0;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = POWER_SUPPLY_HEALTH_GOOD;
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct power_supply_desc sim_batt_desc = {
	.name = "passport-battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = sim_batt_props,
	.num_properties = ARRAY_SIZE(sim_batt_props),
	.get_property = sim_batt_get_prop,
};

static int __init sim_batt_init(void)
{
	struct power_supply_config cfg = {};
	g_pdev = platform_device_register_simple("passport-sim-batt", -1, NULL, 0);
	if (IS_ERR(g_pdev))
		return PTR_ERR(g_pdev);
	g_psy = power_supply_register(&g_pdev->dev, &sim_batt_desc, &cfg);
	if (IS_ERR(g_psy)) {
		int ret = PTR_ERR(g_psy);
		platform_device_unregister(g_pdev);
		return ret;
	}
	pr_info("passport-sim-batt: registered Battery (100%% Charging)\n");
	return 0;
}

static void __exit sim_batt_exit(void)
{
	if (!IS_ERR_OR_NULL(g_psy))
		power_supply_unregister(g_psy);
	if (!IS_ERR_OR_NULL(g_pdev))
		platform_device_unregister(g_pdev);
}

module_init(sim_batt_init);
module_exit(sim_batt_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Passport QEMU virtual battery (100% Charging)");
