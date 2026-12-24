// SPDX-License-Identifier: GPL-2.0
/*
 * TPS6507x power management IC of the Harmony screen remotes (I2C 0x48): power source and
 * battery charger, battery voltage, keypad LED. Port of the stock 2.6.37 "tps6507x-juniper"
 * board driver (read back from the stock kernel image), with the interface remote_ui uses:
 *
 *   <i2c device>/tps6507x-juniper/powersource  battery cradle wall_adapter usb usb_charge
 *                                              (write one to force it, as stock)
 *   <i2c device>/tps6507x-juniper/vbat         "V.VV 0xRAW" from ADC channel 9
 *   <i2c device>/tps6507x-juniper/charger      CHGCONFIG1 bit 0 (charger enable), 0/1
 *   LED tps6507x:white                         the keypad LED (WLED, 0-99)
 *
 * Power source detection, as stock: PPATH1 bits 7/6 say whether USB or AC (cradle) power is
 * present; ADC channel 0 above 0xc0 is the cradle. Otherwise the USB port: with the USB PHY
 * powered down, the usbdet GPIO pulses and the usbdcp GPIO tells a dedicated charger (wall
 * adapter) from a computer port. The stock driver then forced CFGCHIP2 to its own USB device
 * setting; here CFGCHIP2 gets back the value it had, since phy-da8xx-usb owns it.
 * Unlike stock, an AC/USB interrupt is acted on only once the input has been steady for SETTLE
 * (on battery SETTLE_MAX after the first edge at the latest), and an unchanged source is left alone (no new
 * port probe on a computer port, no sysfs change; the charger is restarted only when it stopped). A
 * weak USB port sags under the remote's load: the TPS then reports USB removed and applied in
 * bursts, and a detection on each edge flipped powersource between usb and battery (remote_ui
 * took the USB network down and up for it) and rewrote the input path and the charger each time,
 * which kept the sag going: the USB link reset every second or so (seen with no remote_ui
 * running, after a stock to 6.18 switch, for minutes on end).
 * On battery the voltage is checked every 60 s; below ADC 0x255 (3.50 V) the remote
 * powers off.
 *
 * Not ported: the sysfs files ts, vdc, vsys, battcharge and tde, and the regulators (the
 * U-Boot settings stay; suspend and resume set DCDC3 and LDO2 as stock).
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/leds.h>
#include <linux/mfd/da8xx-cfgchip.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define REG_PPATH1	0x01
#define REG_INT		0x02
#define REG_CHGCONFIG1	0x04
#define REG_CHGCONFIG3	0x06
#define REG_ADCONFIG	0x07
#define REG_TSCMODE	0x08
#define REG_ADRESULT1	0x09
#define REG_ADRESULT2	0x0a
#define REG_DCDC3_HIGH	0x14
#define REG_LDO2	0x17
#define REG_WLED1	0x18
#define REG_WLED2	0x19

#define ADC_VDC		0
#define ADC_VBAT	9
#define VBAT_PANIC	0x255
#define CRADLE_VDC	0xc0
#define CHECK_PERIOD	(60 * HZ)
#define SETTLE		HZ		/* AC/USB input steady this long before the source is decided */
#define SETTLE_MAX	(5 * HZ)	/* on battery: decided this long after a series' first edge at the latest */
#define CHG_ACTIVE	0x02		/* CHGCONFIG3: the charger is charging */
#define PPATH_LIMITS	0x3f		/* PPATH1 enable and input current bits that set_source writes */

enum source { SRC_BATTERY, SRC_CRADLE, SRC_WALL, SRC_USB, SRC_USB_CHARGE, SRC_N };
static const char * const source_names[SRC_N] = {
	"battery", "cradle", "wall_adapter", "usb", "usb_charge",
};

struct tps {
	struct i2c_client *client;
	struct platform_device *juniper;	/* the stock sysfs directory */
	struct mutex lock;
	struct delayed_work detect;
	struct delayed_work check;
	struct led_classdev led;
	struct gpio_desc *usbdcp, *usbdet, *charge600;
	struct regmap *cfgchip;
	enum source source;
	u8 ppath;			/* the PPATH1 value set_source wrote */
	unsigned long series;		/* jiffies of the first edge of the series being waited out */
};

static int tps_read(struct tps *t, u8 reg, u8 *val)
{
	int ret = i2c_smbus_read_byte_data(t->client, reg);

	if (ret < 0)
		return ret;
	*val = ret;
	return 0;
}

static int tps_write(struct tps *t, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(t->client, reg, val);
}

/* 10-bit conversion of one ADC channel; under t->lock */
static int adc_read(struct tps *t, int channel)
{
	u8 v, lo, hi;
	int tries = 100;

	if (tps_write(t, REG_TSCMODE, 6) || tps_write(t, REG_ADCONFIG, 0x90 | (channel & 0xf)) ||
	    tps_write(t, REG_ADCONFIG, 0xd0 | (channel & 0xf)))
		return -EIO;
	do {
		if (tps_read(t, REG_ADCONFIG, &v))
			return -EIO;
		if (v & 0x20)
			break;
		usleep_range(100, 200);
	} while (--tries);
	if (!tries || tps_read(t, REG_ADRESULT2, &hi) || tps_read(t, REG_ADRESULT1, &lo))
		return -EIO;
	return hi << 8 | lo;
}

/* stock reset_battery_charger: input current path, then the charger restarted */
static void reset_charger(struct tps *t, bool high)
{
	t->ppath = high ? 0x0e : 0x0d;
	if (tps_write(t, REG_PPATH1, t->ppath))
		goto err;
	gpiod_set_value_cansleep(t->charge600, high);
	if (tps_write(t, REG_CHGCONFIG1, 0x39) || tps_write(t, REG_CHGCONFIG1, 0x31))
		goto err;
	return;
err:
	dev_err(&t->client->dev, "can't reset battery charger\n");
}

/* under t->lock */
static void set_source(struct tps *t, enum source src)
{
	t->source = src;
	cancel_delayed_work(&t->check);
	switch (src) {
	case SRC_BATTERY:
		reset_charger(t, false);
		mod_delayed_work(system_wq, &t->check, 0);
		break;
	case SRC_USB:
		reset_charger(t, false);
		break;
	default:
		reset_charger(t, true);
		break;
	}
	sysfs_notify(&t->juniper->dev.kobj, NULL, "powersource");
}

/* dedicated charger port? (USB PHY powered down meanwhile; CFGCHIP2 restored after) */
static bool usb_is_charger(struct tps *t)
{
	unsigned int saved, val;
	bool dcp;

	regmap_read(t->cfgchip, CFGCHIP(2), &saved);
	regmap_write(t->cfgchip, CFGCHIP(2), (saved & ~CFGCHIP2_OTGMODE_MASK) |
		     CFGCHIP2_OTGPWRDN | CFGCHIP2_PHYPWRDN);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(t->usbdet, 1);
	usleep_range(100, 200);
	dcp = gpiod_get_value_cansleep(t->usbdcp);
	gpiod_set_value_cansleep(t->usbdet, 0);
	regmap_write(t->cfgchip, CFGCHIP(2), saved);
	if (!(saved & CFGCHIP2_PHYPWRDN) &&
	    regmap_read_poll_timeout(t->cfgchip, CFGCHIP(2), val, val & CFGCHIP2_PHYCLKGD, 100, 100000))
		dev_warn(&t->client->dev, "USB PHY clock not good again\n");
	return dcp;
}

/* a source with a USB link to protect: a new probe powers the USB PHY down. A wall charger has
 * none, so it is probed again after a loss (the port may be a computer's now). */
static bool usb_link(enum source src)
{
	return src == SRC_USB || src == SRC_USB_CHARGE;
}

/*
 * under t->lock. force: probe and set the source even if it looks unchanged (probe, resume).
 * Otherwise a computer port that is still there keeps its type (no new probe, which powers the
 * USB PHY down), and an unchanged source changes nothing: the input path setting is put back if
 * the TPS lost it, and a charger that is not charging is started again.
 */
static int detect_source(struct tps *t, bool force)
{
	enum source src = SRC_BATTERY;
	u8 ppath;
	int vdc;

	if (tps_read(t, REG_PPATH1, &ppath))
		return -EIO;
	if (ppath & 0xc0) {
		vdc = adc_read(t, ADC_VDC);
		if (vdc < 0)
			dev_err(&t->client->dev, "can't read vdc\n");
		if (vdc > CRADLE_VDC)
			src = SRC_CRADLE;
		else if (!force && usb_link(t->source))
			src = t->source;
		else
			src = usb_is_charger(t) ? SRC_WALL : SRC_USB;
	}
	if (force || src != t->source) {
		set_source(t, src);
		return 0;
	}
	if (t->ppath && (ppath & PPATH_LIMITS) != t->ppath) {
		dev_info(&t->client->dev, "input path 0x%02x, set 0x%02x again\n", ppath, t->ppath);
		if (tps_write(t, REG_PPATH1, t->ppath))
			return -EIO;
	}
	/* the input went and came back within the wait: the charger that stopped with it is started
	 * again (only that: the input path and the port type stay) */
	if (src != SRC_BATTERY) {
		u8 chg;

		if (tps_read(t, REG_CHGCONFIG3, &chg))
			return -EIO;
		if (!(chg & CHG_ACTIVE) &&
		    (tps_write(t, REG_CHGCONFIG1, 0x39) || tps_write(t, REG_CHGCONFIG1, 0x31)))
			return -EIO;
	}
	return 0;
}

static void tps_detect(struct work_struct *work)
{
	struct tps *t = container_of(work, struct tps, detect.work);

	mutex_lock(&t->lock);
	if (detect_source(t, false))
		dev_err(&t->client->dev, "can't detect source\n");
	mutex_unlock(&t->lock);
}

/* an AC/USB edge (re)starts the wait: the source is decided SETTLE after the last one. On battery
 * it is decided SETTLE_MAX after the first one of a series at the latest: a port whose edges keep
 * coming is found. With external power there is no limit: decided within a burst, while the input
 * happens to be off, the source would be battery, and the next one a new probe of the port. */
static irqreturn_t tps_irq(int irq, void *data)
{
	struct tps *t = data;
	unsigned long now = jiffies, wait = SETTLE;
	u8 status;

	mutex_lock(&t->lock);
	if (!tps_read(t, REG_INT, &status) && (status & 3)) {
		if (!delayed_work_pending(&t->detect))
			t->series = now;
		if (t->source == SRC_BATTERY && time_after(now + SETTLE, t->series + SETTLE_MAX))
			wait = time_after(t->series + SETTLE_MAX, now) ? t->series + SETTLE_MAX - now : 0;
		mod_delayed_work(system_wq, &t->detect, wait);
	}
	mutex_unlock(&t->lock);
	return IRQ_HANDLED;
}

static void tps_check(struct work_struct *work)
{
	struct tps *t = container_of(work, struct tps, check.work);
	int vbat;

	schedule_delayed_work(&t->check, CHECK_PERIOD);
	if (t->source != SRC_BATTERY)
		return;
	mutex_lock(&t->lock);
	vbat = adc_read(t, ADC_VBAT);
	mutex_unlock(&t->lock);
	if (vbat < 0) {
		dev_err(&t->client->dev, "can't read vbat\n");
		return;
	}
	if (vbat < VBAT_PANIC) {		/* stock: below, not at */
		dev_emerg(&t->client->dev, "battery panic! %x\n", vbat);
		orderly_poweroff(true);
	}
}

static int led_set(struct led_classdev *led, enum led_brightness b)
{
	struct tps *t = container_of(led, struct tps, led);
	int ret;

	mutex_lock(&t->lock);
	if (!b)
		ret = tps_write(t, REG_WLED1, 0);
	else
		ret = tps_write(t, REG_WLED1, 0xb0) ?: tps_write(t, REG_WLED2, 0x80 | (b & 0x7f));
	mutex_unlock(&t->lock);
	return ret;
}

static struct tps *to_tps(struct device *dev)
{
	return dev_get_drvdata(dev);
}

static ssize_t vbat_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct tps *t = to_tps(dev);
	int raw, v;

	mutex_lock(&t->lock);
	raw = adc_read(t, ADC_VBAT);
	mutex_unlock(&t->lock);
	if (raw < 0)
		return raw;
	v = raw * 60000 / 102400;	/* hundredths of a volt, stock scale */
	return sysfs_emit(buf, "%d.%02d 0x%04x\n", v / 100, v % 100, raw);
}
static DEVICE_ATTR_RO(vbat);

static ssize_t charger_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct tps *t = to_tps(dev);
	u8 v;
	int ret;

	mutex_lock(&t->lock);
	ret = tps_read(t, REG_CHGCONFIG1, &v);
	mutex_unlock(&t->lock);
	return ret ? -EIO : sysfs_emit(buf, "%d\n", v & 1);
}

static ssize_t charger_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct tps *t = to_tps(dev);
	u8 v;
	int ret;

	mutex_lock(&t->lock);
	ret = tps_read(t, REG_CHGCONFIG1, &v);
	if (!ret)
		ret = tps_write(t, REG_CHGCONFIG1, (v & ~1) | (count && buf[0] == '1'));
	mutex_unlock(&t->lock);
	return ret ? -EIO : count;
}
static DEVICE_ATTR_RW(charger);

static ssize_t powersource_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", source_names[to_tps(dev)->source]);
}

static ssize_t powersource_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	struct tps *t = to_tps(dev);
	int src = sysfs_match_string(source_names, buf);

	if (src < 0)
		return src;
	mutex_lock(&t->lock);
	set_source(t, src);
	mutex_unlock(&t->lock);
	return count;
}
static DEVICE_ATTR_RW(powersource);

static struct attribute *juniper_attrs[] = {
	&dev_attr_vbat.attr, &dev_attr_charger.attr, &dev_attr_powersource.attr, NULL,
};
static const struct attribute_group juniper_group = { .attrs = juniper_attrs };

static void tps_cleanup(void *data)
{
	struct tps *t = data;

	/* first: a detection still waiting would notify the sysfs files below, and start check */
	cancel_delayed_work_sync(&t->detect);
	sysfs_remove_group(&t->juniper->dev.kobj, &juniper_group);
	platform_device_unregister(t->juniper);
	cancel_delayed_work_sync(&t->check);
}

static int tps_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct tps *t;
	u8 v;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->client = client;
	mutex_init(&t->lock);
	INIT_DELAYED_WORK(&t->detect, tps_detect);
	INIT_DELAYED_WORK(&t->check, tps_check);
	i2c_set_clientdata(client, t);

	t->usbdcp = devm_gpiod_get(dev, "usbdcp", GPIOD_IN);
	if (IS_ERR(t->usbdcp))
		return dev_err_probe(dev, PTR_ERR(t->usbdcp), "usbdcp-gpios\n");
	t->usbdet = devm_gpiod_get(dev, "usbdet", GPIOD_OUT_LOW);
	if (IS_ERR(t->usbdet))
		return dev_err_probe(dev, PTR_ERR(t->usbdet), "usbdet-gpios\n");
	t->charge600 = devm_gpiod_get(dev, "charge600", GPIOD_OUT_LOW);
	if (IS_ERR(t->charge600))
		return dev_err_probe(dev, PTR_ERR(t->charge600), "charge600-gpios\n");
	t->cfgchip = syscon_regmap_lookup_by_phandle(dev->of_node, "ti,cfgchip");
	if (IS_ERR(t->cfgchip))
		return dev_err_probe(dev, PTR_ERR(t->cfgchip), "ti,cfgchip\n");

	/* stock probe: running voltages, CHGCONFIG3 bits 6:5 = 10, INT bit 7 */
	mutex_lock(&t->lock);
	if (!tps_read(t, REG_DCDC3_HIGH, &v) && v != 0x17)	/* patch 0006 set it before 456 MHz */
		dev_info(dev, "core supply DCDC3 was 0x%02x, now 0x17 (1.3 V)\n", v);
	ret = tps_write(t, REG_LDO2, 0x53) ?: tps_write(t, REG_DCDC3_HIGH, 0x17) ?:
	      tps_read(t, REG_CHGCONFIG3, &v) ?: tps_write(t, REG_CHGCONFIG3, (v & ~0x60) | 0x40) ?:
	      tps_read(t, REG_INT, &v) ?: tps_write(t, REG_INT, v | 0x80);
	mutex_unlock(&t->lock);
	if (ret)
		return dev_err_probe(dev, -ENODEV, "no answer at 0x%02x\n", client->addr);

	/* the stock directory: <i2c device>/tps6507x-juniper/ */
	t->juniper = platform_device_register_data(dev, "tps6507x-juniper", PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(t->juniper))
		return PTR_ERR(t->juniper);
	dev_set_drvdata(&t->juniper->dev, t);
	ret = sysfs_create_group(&t->juniper->dev.kobj, &juniper_group);
	if (ret) {
		platform_device_unregister(t->juniper);
		return ret;
	}
	ret = devm_add_action_or_reset(dev, tps_cleanup, t);
	if (ret)
		return ret;

	t->led.name = "tps6507x:white";
	t->led.max_brightness = 99;
	t->led.brightness_set_blocking = led_set;
	ret = devm_led_classdev_register(dev, &t->led);
	if (ret)
		return ret;

	mutex_lock(&t->lock);
	if (detect_source(t, true))
		dev_err(dev, "can't detect source\n");
	mutex_unlock(&t->lock);
	schedule_delayed_work(&t->check, 0);

	/* stock: falling edge */
	return devm_request_threaded_irq(dev, client->irq, NULL, tps_irq, IRQF_ONESHOT, "tps6507x", t);
}

static int tps_suspend(struct device *dev)
{
	struct tps *t = dev_get_drvdata(dev);

	flush_delayed_work(&t->detect);	/* an input change still settling counts */
	if (t->source == SRC_USB || t->source == SRC_USB_CHARGE)
		return -EBUSY;		/* stock: no suspend on USB power */
	disable_irq(t->client->irq);	/* before the lock: the handler takes it */
	cancel_delayed_work_sync(&t->check);
	mutex_lock(&t->lock);
	if (tps_write(t, REG_DCDC3_HIGH, 0x13) || tps_write(t, REG_LDO2, 0x13))
		dev_err(dev, "error setting suspend voltage\n");
	mutex_unlock(&t->lock);
	return 0;
}

static int tps_resume(struct device *dev)
{
	struct tps *t = dev_get_drvdata(dev);
	u8 status;

	mutex_lock(&t->lock);
	if (tps_write(t, REG_LDO2, 0x53) || tps_write(t, REG_DCDC3_HIGH, 0x17))
		dev_err(dev, "error setting resume voltage\n");
	/* power plugged in or out while asleep: a new probe, as stock */
	if (!tps_read(t, REG_INT, &status) && (status & 3) && detect_source(t, true))
		dev_err(dev, "can't detect source\n");
	enable_irq(t->client->irq);
	mutex_unlock(&t->lock);
	mod_delayed_work(system_wq, &t->check, 0);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(tps_pm, tps_suspend, tps_resume);

static const struct of_device_id tps_of_match[] = {
	{ .compatible = "logitech,harmony-tps6507x" },
	{}
};
MODULE_DEVICE_TABLE(of, tps_of_match);

static const struct i2c_device_id tps_ids[] = {
	{ "harmony-tps6507x" },
	{}
};
MODULE_DEVICE_TABLE(i2c, tps_ids);

static struct i2c_driver tps_driver = {
	.probe = tps_probe,
	.id_table = tps_ids,
	.driver = {
		.name = "harmony-tps6507x",
		.of_match_table = tps_of_match,
		.pm = pm_sleep_ptr(&tps_pm),
	},
};
module_i2c_driver(tps_driver);

MODULE_DESCRIPTION("Harmony remote TPS6507x power source, charger, battery voltage and keypad LED");
MODULE_LICENSE("GPL");
