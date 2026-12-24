// SPDX-License-Identifier: GPL-2.0
/*
 * Boot state shared with U-Boot-NG, the Hub's USB recovery bootloader: 16 bytes in a reserved
 * RAM page (ar9330_logitech_harmony-hub.dts, bootstate@1e20000) that a warm reset keeps.
 *
 *   u32 magic   "HBNG"
 *   u32 count   boots U-Boot-NG started since the last healthy one; past bootlimit (7) it
 *               starts fastboot instead of Linux
 *   u32 cmd     one-shot command for the next start: "FAST" = fastboot
 *   u32 check   magic ^ count ^ cmd ^ ~0; U-Boot-NG starts over when it does not match
 *
 * Native byte order, as U-Boot-NG writes it (CPU words, KSEG1). The page is mapped uncached, so
 * a write is in RAM before any reset.
 *
 *   /sys/devices/platform/bootstate/count  read: the count (empty when the state is not valid,
 *                                          e.g. after a power cut or under the stock U-Boot);
 *                                          write 0: this boot is healthy (build/kernel6/rc.sh)
 *   /sys/devices/platform/bootstate/next   read: "fastboot" or "linux"; write "fastboot" or
 *                                          "linux": what the next start does
 *   reboot with the argument "fastboot" (LINUX_REBOOT_CMD_RESTART2): as next = fastboot
 *
 * Under the stock U-Boot nothing reads the page; writing it is harmless.
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/spinlock.h>
#include <linux/string.h>

#define BOOTSTATE_MAGIC		0x48424e47	/* "HBNG" */
#define BOOTSTATE_CMD_FASTBOOT	0x46415354	/* "FAST" */

enum { MAGIC, COUNT, CMD, CHECK };

struct bootstate {
	void __iomem *base;
	spinlock_t lock;
	struct notifier_block reboot_nb;
};

static u32 bs_read(struct bootstate *bs, int word)
{
	return __raw_readl(bs->base + 4 * word);
}

/* count and cmd of a valid state; false when the check word does not match */
static bool bs_get(struct bootstate *bs, u32 *count, u32 *cmd)
{
	u32 magic = bs_read(bs, MAGIC), c = bs_read(bs, COUNT), m = bs_read(bs, CMD);

	if (magic != BOOTSTATE_MAGIC || bs_read(bs, CHECK) != (magic ^ c ^ m ^ ~0u))
		return false;
	*count = c;
	*cmd = m;
	return true;
}

static void bs_set(struct bootstate *bs, u32 count, u32 cmd)
{
	__raw_writel(BOOTSTATE_MAGIC, bs->base + 4 * MAGIC);
	__raw_writel(count, bs->base + 4 * COUNT);
	__raw_writel(cmd, bs->base + 4 * CMD);
	__raw_writel(BOOTSTATE_MAGIC ^ count ^ cmd ^ ~0u, bs->base + 4 * CHECK);
	wmb();
}

/* sets the command, keeping a valid count */
static void bs_set_cmd(struct bootstate *bs, u32 cmd)
{
	unsigned long flags;
	u32 count = 0, old;

	spin_lock_irqsave(&bs->lock, flags);
	bs_get(bs, &count, &old);
	bs_set(bs, count, cmd);
	spin_unlock_irqrestore(&bs->lock, flags);
}

static ssize_t count_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct bootstate *bs = dev_get_drvdata(dev);
	u32 count, cmd;

	if (!bs_get(bs, &count, &cmd))
		return sysfs_emit(buf, "\n");
	return sysfs_emit(buf, "%u\n", count);
}

static ssize_t count_store(struct device *dev, struct device_attribute *attr, const char *buf,
			   size_t len)
{
	struct bootstate *bs = dev_get_drvdata(dev);
	unsigned long flags;
	u32 count, cmd = 0;

	/* only 0: a healthy boot; U-Boot-NG does the counting */
	if (!sysfs_streq(buf, "0"))
		return -EINVAL;
	spin_lock_irqsave(&bs->lock, flags);
	if (!bs_get(bs, &count, &cmd))
		cmd = 0;
	bs_set(bs, 0, cmd);
	spin_unlock_irqrestore(&bs->lock, flags);
	return len;
}
static DEVICE_ATTR_RW(count);

static ssize_t next_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct bootstate *bs = dev_get_drvdata(dev);
	u32 count, cmd;

	return sysfs_emit(buf, "%s\n", bs_get(bs, &count, &cmd) && cmd == BOOTSTATE_CMD_FASTBOOT ?
			  "fastboot" : "linux");
}

static ssize_t next_store(struct device *dev, struct device_attribute *attr, const char *buf,
			  size_t len)
{
	struct bootstate *bs = dev_get_drvdata(dev);

	if (sysfs_streq(buf, "fastboot"))
		bs_set_cmd(bs, BOOTSTATE_CMD_FASTBOOT);
	else if (sysfs_streq(buf, "linux"))
		bs_set_cmd(bs, 0);
	else
		return -EINVAL;
	return len;
}
static DEVICE_ATTR_RW(next);

static struct attribute *bootstate_attrs[] = {
	&dev_attr_count.attr,
	&dev_attr_next.attr,
	NULL
};
ATTRIBUTE_GROUPS(bootstate);

static int bootstate_reboot(struct notifier_block *nb, unsigned long action, void *data)
{
	struct bootstate *bs = container_of(nb, struct bootstate, reboot_nb);

	if (action == SYS_RESTART && data && !strcmp(data, "fastboot"))
		bs_set_cmd(bs, BOOTSTATE_CMD_FASTBOOT);
	return NOTIFY_DONE;
}

static int bootstate_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *mem;
	struct bootstate *bs;
	struct resource res;
	int ret;

	bs = devm_kzalloc(dev, sizeof(*bs), GFP_KERNEL);
	if (!bs)
		return -ENOMEM;
	spin_lock_init(&bs->lock);

	mem = of_parse_phandle(dev->of_node, "memory-region", 0);
	if (!mem)
		return dev_err_probe(dev, -EINVAL, "no memory-region\n");
	ret = of_address_to_resource(mem, 0, &res);
	of_node_put(mem);
	if (ret)
		return dev_err_probe(dev, ret, "bad memory-region\n");
	if (resource_size(&res) < 16)
		return dev_err_probe(dev, -EINVAL, "memory-region too small\n");

	/* a no-map page: ioremap gives an uncached (KSEG1) mapping on MIPS32 */
	bs->base = devm_ioremap(dev, res.start, 16);
	if (!bs->base)
		return -ENOMEM;
	platform_set_drvdata(pdev, bs);

	bs->reboot_nb.notifier_call = bootstate_reboot;
	ret = devm_register_reboot_notifier(dev, &bs->reboot_nb);
	if (ret)
		return dev_err_probe(dev, ret, "reboot notifier\n");
	return 0;
}

static const struct of_device_id bootstate_of_match[] = {
	{ .compatible = "logitech,harmony-hub-bootstate" },
	{ }
};
MODULE_DEVICE_TABLE(of, bootstate_of_match);

static struct platform_driver bootstate_driver = {
	.probe = bootstate_probe,
	.driver = {
		.name = "harmony-bootstate",
		.of_match_table = bootstate_of_match,
		.dev_groups = bootstate_groups,
	},
};
module_platform_driver(bootstate_driver);

MODULE_DESCRIPTION("Harmony Hub boot state shared with U-Boot-NG");
MODULE_LICENSE("GPL");
