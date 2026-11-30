// SPDX-License-Identifier: GPL-2.0
/*
 * AP3156 LED driver (screen backlight) of the Harmony screen remotes, "ap3156_backlight" as the
 * stock 2.6.37 board driver (read back from the stock kernel image) and remote_ui expect:
 * brightness 0-31, default 26.
 *
 * One GPIO line, pulse-count commands with interrupts off: line high, then address pulses
 * (low 1 us, high 1 us each), 256 us, data pulses, 256 us. Reset: line high, 1 us, 33 address
 * pulses and no data. Brightness b: address 13, 32 - b data pulses. Off (suspend, shutdown):
 * line low for 500 us.
 */
#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define MAX_BRIGHTNESS	31
#define DEF_BRIGHTNESS	26
#define ADDR_RESET	33
#define ADDR_LEVEL	13

struct ap3156 {
	struct gpio_desc *gpio;
	int level;
};

static void pulses(struct ap3156 *a, int n)
{
	for (int i = 0; i < n; i++) {
		gpiod_set_value(a->gpio, 0);
		udelay(1);
		gpiod_set_value(a->gpio, 1);
		udelay(1);
	}
	udelay(256);
}

static void send_cmd(struct ap3156 *a, int addr, int data)
{
	unsigned long flags;

	local_irq_save(flags);
	gpiod_set_value(a->gpio, 1);
	udelay(1);
	pulses(a, addr);
	pulses(a, data);
	local_irq_restore(flags);
}

static void led_reset(struct ap3156 *a)
{
	send_cmd(a, ADDR_RESET, 0);
}

static void led_off(struct ap3156 *a)
{
	gpiod_set_value(a->gpio, 0);
	udelay(500);
}

static int ap3156_update(struct backlight_device *bl)
{
	struct ap3156 *a = bl_get_data(bl);

	a->level = backlight_get_brightness(bl);
	send_cmd(a, ADDR_LEVEL, 32 - min(a->level, MAX_BRIGHTNESS));
	return 0;
}

static const struct backlight_ops ap3156_ops = {
	.update_status = ap3156_update,
};

static int ap3156_probe(struct platform_device *pdev)
{
	struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.max_brightness = MAX_BRIGHTNESS,
		.brightness = DEF_BRIGHTNESS,
	};
	struct backlight_device *bl;
	struct ap3156 *a;

	a = devm_kzalloc(&pdev->dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	a->gpio = devm_gpiod_get(&pdev->dev, NULL, GPIOD_OUT_HIGH);
	if (IS_ERR(a->gpio))
		return dev_err_probe(&pdev->dev, PTR_ERR(a->gpio), "gpios\n");
	bl = devm_backlight_device_register(&pdev->dev, "ap3156_backlight", &pdev->dev, a,
					    &ap3156_ops, &props);
	if (IS_ERR(bl))
		return PTR_ERR(bl);
	platform_set_drvdata(pdev, bl);
	led_reset(a);
	return backlight_update_status(bl);
}

static void ap3156_shutdown(struct platform_device *pdev)
{
	led_off(bl_get_data(platform_get_drvdata(pdev)));
}

static int ap3156_suspend(struct device *dev)
{
	led_off(bl_get_data(dev_get_drvdata(dev)));
	return 0;
}

static int ap3156_resume(struct device *dev)
{
	struct backlight_device *bl = dev_get_drvdata(dev);

	led_reset(bl_get_data(bl));
	return backlight_update_status(bl);
}

static DEFINE_SIMPLE_DEV_PM_OPS(ap3156_pm, ap3156_suspend, ap3156_resume);

static const struct of_device_id ap3156_of_match[] = {
	{ .compatible = "logitech,harmony-ap3156" },
	{}
};
MODULE_DEVICE_TABLE(of, ap3156_of_match);

static struct platform_driver ap3156_driver = {
	.probe = ap3156_probe,
	.shutdown = ap3156_shutdown,
	.driver = {
		.name = "ap3156_backlight",
		.of_match_table = ap3156_of_match,
		.pm = pm_sleep_ptr(&ap3156_pm),
	},
};
module_platform_driver(ap3156_driver);

MODULE_DESCRIPTION("Harmony remote AP3156 backlight");
MODULE_LICENSE("GPL");
