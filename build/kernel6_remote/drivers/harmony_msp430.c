// SPDX-License-Identifier: GPL-2.0
/*
 * MSP430 keypad / RTC / power controller of the Harmony screen remotes (I2C 0x34), with the
 * interface of the stock 2.6.37 driver (board code of the "Juniper" kernel, read back from its
 * image) that remote_ui uses:
 *
 *   input "msp430"  the 33 hard keys (stock key codes); holding the power key 8 s restarts
 *   rtc             seconds since 1970 in register 10
 *   sysfs on the I2C device, as stock: version status bootcmd time alarm button extbutton kill
 *                   (raw registers, decimal), wakeup (alarm interval written at suspend, s),
 *                   wakeup_event (key / alarm / touch / lowbatt / none, from the last resume)
 *   next            "fastboot" or "linux": what the next restart starts. "fastboot" sets boot
 *                   command 3 at the restart, as the restart argument "fastboot" does
 *                   (LINUX_REBOOT_CMD_RESTART2): U-Boot-NG, the USB recovery bootloader chained
 *                   from the UBI "kernel" volume, then waits for fastboot. The stock U-Boot starts
 *                   normally on 3 (it acts on 0 without the power key, 1 and 2 only)
 *
 * Registers, SMBus block transfers, little endian:
 *   1 (2) version   2 (1) status: bit 0 key event; at resume the wake source (1 key, 2 alarm,
 *   4 touch, 32 low battery)   10 (4) time   11 (4) alarm interval   20/22 (4) key levels of
 *   keys 0-26 / 27-32   21/23 (4) key-went-down latches   30 (1) power state: 3 suspend to RAM,
 *   0 running, 1 shutdown   31 (1) boot command: 0 normal, 1 upgrade, 2 factory reset, 3 fastboot
 *   (U-Boot-NG), 0xff watchdog (set at probe, so a restart nobody announced counts as a watchdog one)   99 (2) kill
 *
 * Not ported: the MSP430 firmware updater (/dev/mspfw) and the reset-on-I2C-timeout path (its
 * reset drives the updater's programming lines). Instead a failed status read is tried again
 * (RETRIES times, RETRY_MS apart): the interrupt is edge triggered and the MSP430 keeps its line
 * low until the status is read, so without a read no new edge comes and keys would be lost.
 */
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/reboot.h>
#include <linux/rtc.h>
#include <linux/suspend.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#define REG_VERSION	1
#define REG_STATUS	2
#define REG_TIME	10
#define REG_ALARM	11
#define REG_LEVEL0	20
#define REG_LATCH0	21
#define REG_LEVEL1	22
#define REG_LATCH1	23
#define REG_POWER	30
#define REG_BOOTCMD	31
#define REG_KILL	99

#define BOOTCMD_NORMAL		0
#define BOOTCMD_UPGRADE		1
#define BOOTCMD_FACTORYRESET	2
#define BOOTCMD_FASTBOOT	3
#define BOOTCMD_WATCHDOG	0xff

#define NKEYS		33
#define BANK0_KEYS	27
#define POWER_HOLD_MS	8000
#define RETRIES		5	/* a failed status read */
#define RETRY_MS	20

static const unsigned short msp430_keymap[NKEYS] = {
	KEY_POWER, KEY_REWIND, KEY_RECORD, KEY_LEFT, KEY_OK, KEY_RIGHT, KEY_PLAY, KEY_PAUSE,
	KEY_VOLUMEDOWN, KEY_DOWN, KEY_CHANNELDOWN, KEY_FORWARD, KEY_STOP, KEY_RED, KEY_GREEN,
	KEY_YELLOW, KEY_VOLUMEUP, KEY_EXIT, KEY_UP, KEY_MENU, KEY_CHANNELUP, KEY_DVD, KEY_MUTE,
	KEY_LIST, KEY_PREVIOUS, KEY_INFO, KEY_BLUE, KEY_PROG1, KEY_PROG2, KEY_PROG3, KEY_PROG4,
	KEY_KPPLUS, KEY_KPMINUS,
};

struct msp430 {
	struct i2c_client *client;
	struct input_dev *input;
	struct mutex lock;
	struct delayed_work power_hold;
	struct delayed_work retry;
	int retries;		/* left for the failed status read; under lock */
	struct notifier_block reboot_nb;
	u32 down[2];		/* keys reported down, per bank */
	u32 wakeup;		/* alarm interval for suspend, s */
	u8 wakeup_event;
	bool next_fastboot;	/* the next restart starts fastboot (U-Boot-NG) */
};

static int msp_read(struct msp430 *m, u8 reg, u8 len, u8 *buf)
{
	int ret = i2c_smbus_read_i2c_block_data(m->client, reg, len, buf);

	return ret < 0 ? ret : (ret == len ? 0 : -EIO);
}

static int msp_write(struct msp430 *m, u8 reg, u8 len, const u8 *buf)
{
	return i2c_smbus_write_i2c_block_data(m->client, reg, len, buf);
}

static int msp_read32(struct msp430 *m, u8 reg, u32 *val)
{
	u8 b[4];
	int ret = msp_read(m, reg, 4, b);

	if (!ret)
		*val = get_unaligned_le32(b);
	return ret;
}

static int msp_write8(struct msp430 *m, u8 reg, u8 val)
{
	return msp_write(m, reg, 1, &val);
}

static void report_bank(struct msp430 *m, int bank, u32 latch, u32 level)
{
	int first = bank ? BANK0_KEYS : 0, n = bank ? NKEYS - BANK0_KEYS : BANK0_KEYS;

	for (int i = 0; i < n; i++) {
		u32 bit = BIT(i);

		if ((latch & bit) && !(m->down[bank] & bit)) {
			m->down[bank] |= bit;
			input_report_key(m->input, msp430_keymap[first + i], 1);
			input_sync(m->input);
		}
		if (!(level & bit) && (m->down[bank] & bit)) {
			m->down[bank] &= ~bit;
			input_report_key(m->input, msp430_keymap[first + i], 0);
			input_sync(m->input);
		}
	}
}

/* keep_event: store the status byte as the wake source (resume) */
static void msp430_read_status(struct msp430 *m, bool keep_event)
{
	u32 latch0, level0, latch1, level1;
	u8 status;

	mutex_lock(&m->lock);
	if (msp_read(m, REG_STATUS, 1, &status))
		goto err;
	if (keep_event)
		m->wakeup_event = status;
	if (!(status & 1))
		goto out;
	if (msp_read32(m, REG_LATCH0, &latch0) || msp_read32(m, REG_LEVEL0, &level0) ||
	    msp_read32(m, REG_LATCH1, &latch1) || msp_read32(m, REG_LEVEL1, &level1))
		goto err;
	/* the power key (key 0) held 8 s restarts, as the stock driver */
	if ((level0 & 1) && !(m->down[0] & 1))
		schedule_delayed_work(&m->power_hold, msecs_to_jiffies(POWER_HOLD_MS));
	else if (!(level0 & 1) && (m->down[0] & 1))
		cancel_delayed_work(&m->power_hold);
	report_bank(m, 0, latch0, level0);
	report_bank(m, 1, latch1, level1);
	goto out;
err:
	if (m->retries-- > 0) {
		schedule_delayed_work(&m->retry, msecs_to_jiffies(RETRY_MS));
	} else {
		dev_err_ratelimited(&m->client->dev, "status read failed\n");
		m->retries = RETRIES;
	}
	mutex_unlock(&m->lock);
	return;
out:
	m->retries = RETRIES;
	mutex_unlock(&m->lock);
}

static void msp430_retry(struct work_struct *work)
{
	msp430_read_status(container_of(to_delayed_work(work), struct msp430, retry), false);
}

static irqreturn_t msp430_irq(int irq, void *data)
{
	msp430_read_status(data, false);
	return IRQ_HANDLED;
}

static void msp430_power_hold(struct work_struct *work)
{
	pr_notice("msp430: power key held, restarting\n");
	orderly_reboot();
}

static int msp430_reboot(struct notifier_block *nb, unsigned long action, void *cmd)
{
	struct msp430 *m = container_of(nb, struct msp430, reboot_nb);
	u8 val = BOOTCMD_NORMAL;

	if (cmd && !strcmp(cmd, "upgrade"))
		val = BOOTCMD_UPGRADE;
	else if (cmd && !strcmp(cmd, "factoryreset"))
		val = BOOTCMD_FACTORYRESET;
	else if (cmd && !strcmp(cmd, "watchdog"))
		val = BOOTCMD_WATCHDOG;
	else if (action == SYS_RESTART &&
		 ((cmd && !strcmp(cmd, "fastboot")) || READ_ONCE(m->next_fastboot)))
		val = BOOTCMD_FASTBOOT;
	mutex_lock(&m->lock);
	msp_write8(m, REG_BOOTCMD, val);
	mutex_unlock(&m->lock);
	return NOTIFY_DONE;
}

static int msp430_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	struct msp430 *m = dev_get_drvdata(dev);
	u32 t;
	int ret;

	mutex_lock(&m->lock);
	ret = msp_read32(m, REG_TIME, &t);
	mutex_unlock(&m->lock);
	if (!ret)
		rtc_time64_to_tm(t, tm);
	return ret;
}

static int msp430_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	struct msp430 *m = dev_get_drvdata(dev);
	u8 b[4];
	int ret;

	put_unaligned_le32((u32)rtc_tm_to_time64(tm), b);
	mutex_lock(&m->lock);
	ret = msp_write(m, REG_TIME, 4, b);
	mutex_unlock(&m->lock);
	return ret;
}

static const struct rtc_class_ops msp430_rtc_ops = {
	.read_time = msp430_rtc_read_time,
	.set_time = msp430_rtc_set_time,
};

/* raw register attributes, as stock: little-endian value in decimal */
struct msp_attr {
	struct device_attribute attr;
	u8 reg, len;
};

static ssize_t reg_show(struct device *dev, struct device_attribute *da, char *buf)
{
	struct msp430 *m = dev_get_drvdata(dev);
	struct msp_attr *a = container_of(da, struct msp_attr, attr);
	u8 b[8];
	u64 val = 0;
	int ret;

	mutex_lock(&m->lock);
	ret = msp_read(m, a->reg, a->len, b);
	mutex_unlock(&m->lock);
	if (ret)
		return ret;
	for (int i = a->len - 1; i >= 0; i--)
		val = val << 8 | b[i];
	return sysfs_emit(buf, "%llu\n", val);
}

static ssize_t reg_store(struct device *dev, struct device_attribute *da, const char *buf, size_t count)
{
	struct msp430 *m = dev_get_drvdata(dev);
	struct msp_attr *a = container_of(da, struct msp_attr, attr);
	u8 b[8];
	u64 val;
	int ret;

	if (kstrtou64(buf, 0, &val))
		return -EINVAL;
	if (a->len < 8 && val >> (a->len * 8))
		return -ERANGE;
	for (int i = 0; i < a->len; i++, val >>= 8)
		b[i] = val;
	mutex_lock(&m->lock);
	ret = msp_write(m, a->reg, a->len, b);
	mutex_unlock(&m->lock);
	return ret < 0 ? ret : count;
}

#define MSP_ATTR(_name, _mode, _reg, _len) \
	static struct msp_attr msp_attr_##_name = { \
		.attr = __ATTR(_name, _mode, reg_show, reg_store), .reg = _reg, .len = _len }

MSP_ATTR(version, 0444, REG_VERSION, 2);
MSP_ATTR(status, 0444, REG_STATUS, 1);
MSP_ATTR(bootcmd, 0644, REG_BOOTCMD, 1);
MSP_ATTR(time, 0644, REG_TIME, 4);
MSP_ATTR(alarm, 0644, REG_ALARM, 4);
MSP_ATTR(button, 0444, REG_LEVEL0, 4);
MSP_ATTR(extbutton, 0444, REG_LEVEL1, 4);
MSP_ATTR(kill, 0200, REG_KILL, 2);

static ssize_t wakeup_show(struct device *dev, struct device_attribute *da, char *buf)
{
	return sysfs_emit(buf, "%u\n", ((struct msp430 *)dev_get_drvdata(dev))->wakeup);
}

static ssize_t wakeup_store(struct device *dev, struct device_attribute *da, const char *buf, size_t count)
{
	struct msp430 *m = dev_get_drvdata(dev);

	return kstrtou32(buf, 0, &m->wakeup) ? -EINVAL : count;
}
static DEVICE_ATTR_RW(wakeup);

static ssize_t wakeup_event_show(struct device *dev, struct device_attribute *da, char *buf)
{
	switch (((struct msp430 *)dev_get_drvdata(dev))->wakeup_event) {
	case 1: return sysfs_emit(buf, "key\n");
	case 2: return sysfs_emit(buf, "alarm\n");
	case 4: return sysfs_emit(buf, "touch\n");
	case 32: return sysfs_emit(buf, "lowbatt\n");
	}
	return sysfs_emit(buf, "none\n");
}
static DEVICE_ATTR_RO(wakeup_event);

static ssize_t next_show(struct device *dev, struct device_attribute *da, char *buf)
{
	struct msp430 *m = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", READ_ONCE(m->next_fastboot) ? "fastboot" : "linux");
}

static ssize_t next_store(struct device *dev, struct device_attribute *da, const char *buf, size_t count)
{
	struct msp430 *m = dev_get_drvdata(dev);

	if (sysfs_streq(buf, "fastboot"))
		WRITE_ONCE(m->next_fastboot, true);
	else if (sysfs_streq(buf, "linux"))
		WRITE_ONCE(m->next_fastboot, false);
	else
		return -EINVAL;
	return count;
}
static DEVICE_ATTR_RW(next);

static struct attribute *msp430_attrs[] = {
	&msp_attr_version.attr.attr, &msp_attr_status.attr.attr, &msp_attr_bootcmd.attr.attr,
	&msp_attr_time.attr.attr, &msp_attr_alarm.attr.attr, &msp_attr_button.attr.attr,
	&msp_attr_extbutton.attr.attr, &msp_attr_kill.attr.attr,
	&dev_attr_wakeup.attr, &dev_attr_wakeup_event.attr, &dev_attr_next.attr, NULL,
};
ATTRIBUTE_GROUPS(msp430);

static void msp430_unregister_reboot(void *data)
{
	unregister_reboot_notifier(data);
}

static int msp430_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct rtc_device *rtc;
	struct msp430 *m;
	u8 b[4];
	int ret;

	m = devm_kzalloc(dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	m->client = client;
	m->wakeup = 3600;
	mutex_init(&m->lock);
	INIT_DELAYED_WORK(&m->power_hold, msp430_power_hold);
	INIT_DELAYED_WORK(&m->retry, msp430_retry);
	m->retries = RETRIES;
	i2c_set_clientdata(client, m);

	if (msp_write8(m, REG_BOOTCMD, BOOTCMD_WATCHDOG) < 0)
		return dev_err_probe(dev, -ENODEV, "no answer at 0x%02x\n", client->addr);
	/* clear what is pending */
	msp_read(m, REG_STATUS, 1, b);
	msp_read(m, REG_LATCH0, 4, b);
	msp_read(m, REG_LATCH1, 4, b);

	m->input = devm_input_allocate_device(dev);
	if (!m->input)
		return -ENOMEM;
	m->input->name = "msp430";
	m->input->id.bustype = BUS_I2C;
	for (int i = 0; i < NKEYS; i++)
		input_set_capability(m->input, EV_KEY, msp430_keymap[i]);
	ret = input_register_device(m->input);
	if (ret)
		return ret;

	rtc = devm_rtc_device_register(dev, "msp430", &msp430_rtc_ops, THIS_MODULE);
	if (IS_ERR(rtc))
		return PTR_ERR(rtc);

	m->reboot_nb.notifier_call = msp430_reboot;
	ret = register_reboot_notifier(&m->reboot_nb);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, msp430_unregister_reboot, &m->reboot_nb);
	if (ret)
		return ret;

	/* stock: falling edge */
	ret = devm_request_threaded_irq(dev, client->irq, NULL, msp430_irq, IRQF_ONESHOT, "msp430", m);
	if (ret)
		return ret;
	/* no device_init_wakeup(): its wakeup class directory "wakeup" would collide with the
	 * stock sysfs file of that name. The MSP430 is the only wake source: always armed. */
	ret = msp_read(m, REG_VERSION, 2, b);
	dev_info(dev, "MSP430 firmware %u\n", ret ? 0 : get_unaligned_le16(b));
	return 0;
}

static void msp430_remove(struct i2c_client *client)
{
	struct msp430 *m = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&m->retry);
	cancel_delayed_work_sync(&m->power_hold);
}

static void msp430_shutdown(struct i2c_client *client)
{
	struct msp430 *m = i2c_get_clientdata(client);

	mutex_lock(&m->lock);
	msp_write8(m, REG_POWER, 1);
	mutex_unlock(&m->lock);
}

static int msp430_suspend(struct device *dev)
{
	struct msp430 *m = dev_get_drvdata(dev);
	u8 b[4];
	int ret;

	if (m->down[0] & 1)
		return -EBUSY;		/* power key held: the stock driver refuses too */
	cancel_delayed_work_sync(&m->retry);	/* resume reads the status anyway */
	put_unaligned_le32(m->wakeup, b);
	mutex_lock(&m->lock);
	ret = msp_write(m, REG_ALARM, 4, b);
	if (!ret && pm_suspend_target_state == PM_SUSPEND_MEM)
		ret = msp_write8(m, REG_POWER, 3);
	mutex_unlock(&m->lock);
	if (!ret) {
		/* no status read before the I2C controller is back (the wake edge, or the handshake
		 * pulse of harmony_juniper_pm, fires as soon as interrupts are on): resume reads the
		 * status first, as the wake source, then a latched edge replays */
		disable_irq(m->client->irq);
		enable_irq_wake(m->client->irq);
	}
	return ret < 0 ? ret : 0;
}

static int msp430_resume(struct device *dev)
{
	struct msp430 *m = dev_get_drvdata(dev);
	int ret;

	disable_irq_wake(m->client->irq);
	mutex_lock(&m->lock);
	ret = msp_write8(m, REG_POWER, 0);
	mutex_unlock(&m->lock);
	msp430_read_status(m, true);
	enable_irq(m->client->irq);
	return ret < 0 ? ret : 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(msp430_pm, msp430_suspend, msp430_resume);

static const struct of_device_id msp430_of_match[] = {
	{ .compatible = "logitech,harmony-msp430" },
	{}
};
MODULE_DEVICE_TABLE(of, msp430_of_match);

static const struct i2c_device_id msp430_ids[] = {
	{ "msp430" },
	{}
};
MODULE_DEVICE_TABLE(i2c, msp430_ids);

static struct i2c_driver msp430_driver = {
	.probe = msp430_probe,
	.remove = msp430_remove,
	.shutdown = msp430_shutdown,
	.id_table = msp430_ids,
	.driver = {
		.name = "msp430",
		.of_match_table = msp430_of_match,
		.dev_groups = msp430_groups,
		.pm = pm_sleep_ptr(&msp430_pm),
	},
};
module_i2c_driver(msp430_driver);

MODULE_DESCRIPTION("Harmony remote MSP430 keypad, RTC and power controller");
MODULE_LICENSE("GPL");
