// SPDX-License-Identifier: GPL-2.0
/*
 * Suspend to RAM board code of the Harmony Elite remote (DA850 "Juniper"), ported from the stock
 * 2.6.37 kernel (da850_juniper_pm_enter, da850_juniper_pm_wake and the juniper changes to
 * davinci_cpu_suspend, read back from its image).
 *
 * Before the CPU sleeps (syscore, interrupts off, all devices suspended):
 *   - pins of SPI1, LCD_D_8..15 and others go to GPIO mode, a set of GPIOs is driven low,
 *     another made an input, GPIOs 47 and 61 driven high, GPIO 60 (RF enable) low;
 * Then, from davinci_pm_enter (patches/0004: past the kernel's last check for a wakeup event,
 * right before the PLL bypass and the SRAM sleep code, as the stock sleep code did it):
 *   - the handshake with the MSP430, which holds the CPU in deep sleep through the DEEPSLEEP
 *     pin: its interrupt line (GPIO 31) pulled low for 1 ms. A low line means a key event is
 *     pending, and the stock code then did not sleep: suspend is refused. Once the pulse is
 *     sent, the CPU always sleeps.
 * The MSP430 driver has already set its power state to 3 (suspend to RAM). The SRAM sleep code
 * waits for SLEEPCOMPLETE (patches/0002) once SLEEPENABLE is set.
 *
 * After wake: pin mux and GPIOs back as they were, GPIO 60 high again, 25 ms for the RF chip.
 *
 * Power off (stock da850_juniper_power_off): the sleep pin mux, the sleep-low GPIOs, GPIO 60 and
 * GPIO 68 (power hold) low.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/syscore_ops.h>

#define DA850_PINMUX	0x01c14120	/* PINMUX0..19 */
#define NPINMUX		20
#define DA850_GPIO	0x01e26000
#define NPAIRS		5		/* GPIO banks 0..8, two per register set */
#define PAIR(n)		(0x10 + 0x28 * (n))
#define DIR		0x00		/* 1: input */
#define OUT		0x04
#define SET		0x08
#define CLR		0x0c
#define IN		0x10

#define MSP430_IRQ_GPIO	31
#define RF_ENABLE_GPIO	60
#define POWER_HOLD_GPIO	68

/* patches/0004 (arch/arm/mach-davinci/pm.c) */
extern int (*davinci_pm_board_enter)(void);

struct mux { u8 reg, shift, mode; };

/* da850_juniper_suspend_pins */
static const struct mux sleep_pins[] = {
	{ 4, 28, 8 }, { 5, 8, 8 }, { 5, 20, 8 }, { 18, 4, 8 }, { 18, 0, 8 }, { 17, 28, 8 },
	{ 17, 24, 8 }, { 17, 20, 8 }, { 17, 16, 8 }, { 17, 12, 8 }, { 17, 8, 8 }, { 3, 28, 4 },
	{ 3, 24, 4 }, { 18, 20, 8 }, { 18, 16, 8 }, { 18, 12, 8 }, { 0, 24, 8 }, { 0, 20, 8 },
	{ 2, 16, 4 }, { 2, 12, 4 }, { 2, 8, 4 }, { 2, 4, 4 }, { 5, 12, 8 }, { 6, 28, 8 },
	{ 6, 24, 8 }, { 6, 20, 8 }, { 6, 16, 8 }, { 6, 12, 8 }, { 6, 8, 8 }, { 6, 4, 8 },
	{ 6, 0, 8 }, { 7, 24, 8 }, { 5, 0, 8 }, { 7, 8, 8 },
};

/* da850_juniper_suspend_gpio_output_low, _gpio_input, _gpio_output_high */
static const u8 sleep_low[] = {
	16, 45, 42, 140, 141, 142, 9, 10, 27, 28, 29, 30, 44, 32, 33, 34, 35, 36, 37, 38, 39, 57,
	RF_ENABLE_GPIO,
};
static const u8 sleep_input[] = { 112, 113, 114, 115, 116, 117, 118, 119, 129, 130 };
static const u8 sleep_high[] = { 47, 61 };

struct juniper_pm {
	void __iomem *mux, *gpio;
	u32 mux_saved[NPINMUX];
	u32 dir_saved[NPAIRS], out_saved[NPAIRS];
	struct syscore syscore;
};

static void gpio_out(struct juniper_pm *pm, unsigned int n, bool high)
{
	void __iomem *g = pm->gpio + PAIR(n / 32);

	writel(BIT(n % 32), g + (high ? SET : CLR));
	writel(readl(g + DIR) & ~BIT(n % 32), g + DIR);
}

static void gpio_in(struct juniper_pm *pm, unsigned int n)
{
	void __iomem *g = pm->gpio + PAIR(n / 32);

	writel(readl(g + DIR) | BIT(n % 32), g + DIR);
}

static void sleep_pins_and_lines(struct juniper_pm *pm)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(sleep_low); i++)
		gpio_out(pm, sleep_low[i], false);
	for (i = 0; i < ARRAY_SIZE(sleep_input); i++)
		gpio_in(pm, sleep_input[i]);
	for (i = 0; i < ARRAY_SIZE(sleep_high); i++)
		gpio_out(pm, sleep_high[i], true);
	for (i = 0; i < ARRAY_SIZE(sleep_pins); i++) {
		void __iomem *r = pm->mux + 4 * sleep_pins[i].reg;
		u32 v = readl(r) & ~(0xf << sleep_pins[i].shift);

		writel(v | sleep_pins[i].mode << sleep_pins[i].shift, r);
	}
}

static struct juniper_pm *the_pm;	/* for davinci_pm_board_enter */

/* "the CPU sleeps now": GPIO 31 low for 1 ms, then an input again; not when it is low already
 * (a key event pending) */
static int juniper_pm_enter(void)
{
	void __iomem *g31 = the_pm->gpio + PAIR(MSP430_IRQ_GPIO / 32);
	u32 bit31 = BIT(MSP430_IRQ_GPIO % 32), dir;

	if (!(readl(g31 + IN) & bit31))
		return -EBUSY;
	dir = readl(g31 + DIR);
	writel(bit31, g31 + CLR);
	writel(dir & ~bit31, g31 + DIR);
	udelay(1000);
	writel(dir | bit31, g31 + DIR);
	return 0;
}

static int juniper_pm_suspend(void *data)
{
	struct juniper_pm *pm = data;
	int i;

	if (pm_suspend_target_state != PM_SUSPEND_MEM)
		return 0;
	for (i = 0; i < NPINMUX; i++)
		pm->mux_saved[i] = readl(pm->mux + 4 * i);
	for (i = 0; i < NPAIRS; i++) {
		pm->dir_saved[i] = readl(pm->gpio + PAIR(i) + DIR);
		pm->out_saved[i] = readl(pm->gpio + PAIR(i) + OUT);
	}
	sleep_pins_and_lines(pm);
	return 0;
}

static void juniper_pm_resume(void *data)
{
	struct juniper_pm *pm = data;
	int i;

	if (pm_suspend_target_state != PM_SUSPEND_MEM)
		return;
	for (i = 0; i < NPINMUX; i++)
		writel(pm->mux_saved[i], pm->mux + 4 * i);
	for (i = 0; i < NPAIRS; i++) {
		writel(pm->out_saved[i], pm->gpio + PAIR(i) + OUT);
		writel(pm->dir_saved[i], pm->gpio + PAIR(i) + DIR);
	}
	mdelay(25);		/* stock, after RF enable (GPIO 60) is high again */
}

static int juniper_power_off(struct sys_off_data *data)
{
	struct juniper_pm *pm = data->cb_data;

	sleep_pins_and_lines(pm);	/* RF enable (GPIO 60) is in the low list */
	gpio_out(pm, POWER_HOLD_GPIO, false);
	mdelay(1000);
	return NOTIFY_DONE;		/* still running (on USB power): the kernel halts */
}

static const struct syscore_ops juniper_pm_ops = {
	.suspend = juniper_pm_suspend,
	.resume = juniper_pm_resume,
};

static int juniper_pm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct juniper_pm *pm;
	int ret;

	pm = devm_kzalloc(dev, sizeof(*pm), GFP_KERNEL);
	if (!pm)
		return -ENOMEM;
	/* registers the pinctrl and GPIO drivers own: only touched with interrupts off */
	pm->mux = devm_ioremap(dev, DA850_PINMUX, 4 * NPINMUX);
	pm->gpio = devm_ioremap(dev, DA850_GPIO, PAIR(NPAIRS));
	if (!pm->mux || !pm->gpio)
		return -ENOMEM;
	ret = devm_register_sys_off_handler(dev, SYS_OFF_MODE_POWER_OFF, SYS_OFF_PRIO_DEFAULT,
					    juniper_power_off, pm);
	if (ret)
		return ret;
	pm->syscore.ops = &juniper_pm_ops;
	pm->syscore.data = pm;
	register_syscore(&pm->syscore);
	the_pm = pm;
	davinci_pm_board_enter = juniper_pm_enter;
	platform_set_drvdata(pdev, pm);
	return 0;
}

static void juniper_pm_remove(struct platform_device *pdev)
{
	struct juniper_pm *pm = platform_get_drvdata(pdev);

	davinci_pm_board_enter = NULL;
	unregister_syscore(&pm->syscore);
}

static const struct of_device_id juniper_pm_of_match[] = {
	{ .compatible = "logitech,harmony-juniper-pm" },
	{}
};
MODULE_DEVICE_TABLE(of, juniper_pm_of_match);

static struct platform_driver juniper_pm_driver = {
	.probe = juniper_pm_probe,
	.remove = juniper_pm_remove,
	.driver = {
		.name = "harmony-juniper-pm",
		.of_match_table = juniper_pm_of_match,
	},
};
module_platform_driver(juniper_pm_driver);

MODULE_DESCRIPTION("Harmony remote suspend to RAM board code");
MODULE_LICENSE("GPL");
