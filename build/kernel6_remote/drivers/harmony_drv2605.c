// SPDX-License-Identifier: GPL-2.0
/*
 * DRV2605 haptic driver (LRA) of the Harmony Elite (I2C 0x5a), /dev/drv2605 as the stock 2.6.37
 * board driver (read back from the stock kernel image) offers it to remote_ui:
 *
 *   write {0x03, ms & 0xff, ms >> 8}  vibrate ms milliseconds (at most 10 s), real-time
 *                                     playback at full strength (RTP input 0x7f)
 *   write {0xff}                      stop
 *
 * Other stock commands (library effects, status, diagnostics, calibration) are accepted and
 * ignored. Setup as the stock "Juniper" (LRA) path: reset, rated voltage 0x50, overdrive clamp
 * 0x92, compensation 0x0a, back-EMF 0x80, feedback 0xba, control2 0xe5, control3 0x90, LRA
 * library 6, standby.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/hrtimer.h>
#include <linux/i2c.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#define REG_STATUS	0x00
#define REG_MODE	0x01
#define REG_RTP		0x02
#define REG_LIBRARY	0x03
#define REG_GO		0x0c

#define MODE_RTP	0x05
#define MODE_STANDBY	0x40
#define MODE_RESET	0x80
#define MAX_MS		10000

static const u8 reset_seq[][2] = { { REG_LIBRARY, 0x10 }, { REG_MODE, 0x03 }, { REG_MODE, 0x83 } };
/* out of standby first: after the reset the chip is in standby, and there it ignores writes to
 * the setup registers (it then stayed in its ERM defaults and the LRA motor did not move) */
static const u8 init_seq[][2] = {
	{ REG_MODE, 0x00 }, { 0x16, 0x50 }, { 0x17, 0x92 }, { 0x18, 0x0a }, { 0x19, 0x80 },
	{ 0x1a, 0xba }, { 0x1c, 0xe5 }, { 0x1d, 0x90 }, { REG_GO, 0x00 },
};

struct drv {
	struct i2c_client *client;
	struct miscdevice misc;
	struct mutex lock;
	struct hrtimer timer;
	struct work_struct off_work;
	bool playing;
};

static int write_seq(struct drv *d, const u8 (*seq)[2], int n)
{
	for (int i = 0; i < n; i++) {
		int ret = i2c_smbus_write_byte_data(d->client, seq[i][0], seq[i][1]);

		if (ret)
			return ret;
	}
	return 0;
}

/* under d->lock */
static void vib_off(struct drv *d)
{
	if (d->playing) {
		d->playing = false;
		i2c_smbus_write_byte_data(d->client, REG_MODE, MODE_STANDBY);
	}
}

static void off_work(struct work_struct *work)
{
	struct drv *d = container_of(work, struct drv, off_work);

	mutex_lock(&d->lock);
	vib_off(d);
	mutex_unlock(&d->lock);
}

static enum hrtimer_restart timer_fn(struct hrtimer *t)
{
	schedule_work(&container_of(t, struct drv, timer)->off_work);
	return HRTIMER_NORESTART;
}

static ssize_t drv_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	struct drv *d = container_of(f->private_data, struct drv, misc);
	u8 b[3] = {};
	unsigned int ms;
	int mode;

	if (!len)
		return 0;
	if (copy_from_user(b, ubuf, min(len, sizeof(b))))
		return -EFAULT;
	hrtimer_cancel(&d->timer);
	cancel_work_sync(&d->off_work);
	mutex_lock(&d->lock);
	vib_off(d);
	if (b[0] == 0x03 && len >= 3) {
		ms = min(b[1] | b[2] << 8, MAX_MS);
		mode = i2c_smbus_read_byte_data(d->client, REG_MODE);
		if (ms && mode >= 0) {
			if ((mode & 7) != MODE_RTP) {
				i2c_smbus_write_byte_data(d->client, REG_RTP, 0x7f);
				i2c_smbus_write_byte_data(d->client, REG_MODE, MODE_RTP);
			}
			d->playing = true;
			hrtimer_start(&d->timer, ms_to_ktime(ms), HRTIMER_MODE_REL);
		}
	}
	mutex_unlock(&d->lock);
	return len;
}

static const struct file_operations drv_fops = {
	.owner = THIS_MODULE,
	.write = drv_write,
	.llseek = noop_llseek,
};

static int drv_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct drv *d;
	int v, tries = 20, ret;

	v = i2c_smbus_read_byte_data(client, REG_STATUS);
	if (v < 0 || (v & 0xe0) != 0x60)
		return dev_err_probe(dev, -ENODEV, "no DRV2605 at 0x%02x\n", client->addr);
	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->client = client;
	mutex_init(&d->lock);
	INIT_WORK(&d->off_work, off_work);
	hrtimer_setup(&d->timer, timer_fn, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	i2c_set_clientdata(client, d);

	ret = write_seq(d, reset_seq, ARRAY_SIZE(reset_seq));
	while (!ret && --tries && (i2c_smbus_read_byte_data(client, REG_MODE) & MODE_RESET))
		msleep(15);
	ret = ret ?: write_seq(d, init_seq, ARRAY_SIZE(init_seq));
	tries = 50;
	while (!ret && --tries && (i2c_smbus_read_byte_data(client, REG_GO) & 1))
		msleep(5);
	ret = ret ?: i2c_smbus_write_byte_data(client, REG_LIBRARY, 6);
	ret = ret ?: i2c_smbus_write_byte_data(client, REG_MODE, MODE_STANDBY);
	if (ret)
		return dev_err_probe(dev, ret, "setup failed\n");

	d->misc.minor = MISC_DYNAMIC_MINOR;
	d->misc.name = "drv2605";
	d->misc.fops = &drv_fops;
	d->misc.mode = 0666;
	return misc_register(&d->misc);
}

static void drv_remove(struct i2c_client *client)
{
	struct drv *d = i2c_get_clientdata(client);

	misc_deregister(&d->misc);
	hrtimer_cancel(&d->timer);
	cancel_work_sync(&d->off_work);
}

static int drv_suspend(struct device *dev)
{
	struct drv *d = dev_get_drvdata(dev);

	hrtimer_cancel(&d->timer);
	cancel_work_sync(&d->off_work);
	mutex_lock(&d->lock);
	vib_off(d);
	mutex_unlock(&d->lock);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(drv_pm, drv_suspend, NULL);

static const struct of_device_id drv_of_match[] = {
	{ .compatible = "logitech,harmony-drv2605" },
	{}
};
MODULE_DEVICE_TABLE(of, drv_of_match);

static const struct i2c_device_id drv_ids[] = {
	{ "drv2605" },
	{}
};
MODULE_DEVICE_TABLE(i2c, drv_ids);

static struct i2c_driver drv_driver = {
	.probe = drv_probe,
	.remove = drv_remove,
	.id_table = drv_ids,
	.driver = {
		.name = "harmony-drv2605",
		.of_match_table = drv_of_match,
		.pm = pm_sleep_ptr(&drv_pm),
	},
};
module_i2c_driver(drv_driver);

MODULE_DESCRIPTION("Harmony Elite DRV2605 haptics (/dev/drv2605)");
MODULE_LICENSE("GPL");
