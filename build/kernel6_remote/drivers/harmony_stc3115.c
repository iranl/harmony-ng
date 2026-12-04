// SPDX-License-Identifier: GPL-2.0
/*
 * STC3115 fuel gauge of the Harmony Elite remote (I2C 0x70), ported from the stock 2.6.37 driver
 * (stc3115x_*, read back from its image), which follows ST's reference gas gauge code.
 *
 * At probe the gauge is restarted from its own RAM when that holds a valid state (test word
 * 0x53a9, CRC-8) and the chip saw no reset or battery failure: the state of charge is written
 * back. Otherwise from the open circuit voltage. Every 2 s the measurements are read; the
 * state of charge is lowered below 3.5 V, held at 99 % while charging, and kept in the gauge's
 * RAM for the next start. Suspend puts the gauge in voltage mode (lower current), shutdown in
 * standby.
 *
 * sysfs (on the I2C device, as stock): soc (%, one decimal), vbat, ocv (V), cur (A), temperature
 * (degrees C), battery (1: gauge ready), tdeall (vbat mV, soc 0.1 %, cur mA, ocv mV).
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/workqueue.h>

#define REG_MODE	0x00	/* bit 0 VMODE, bit 4 GG_RUN */
#define REG_CTRL	0x01	/* bit 3 BATFAIL, bit 4 PORDET */
#define REG_SOC		0x02
#define REG_OCV		0x0d
#define REG_CC_CNF	0x0f
#define REG_VM_CNF	0x11
#define REG_ALARM_V	0x15
#define REG_ID		0x18
#define REG_RAM		0x20
#define REG_OCVTAB	0x30

#define STC3115_ID	0x14
#define RAM_SIZE	16
#define RAM_TESTWORD	0x53a9
/* RAM bytes: 0-1 test word, 2-3 HRSOC, 4-5 CC_CNF, 6-7 VM_CNF, 8 SOC %, 9 state, 15 CRC */
#define RAM_HRSOC	2
#define RAM_CC_CNF	4
#define RAM_VM_CNF	6
#define RAM_SOC		8
#define RAM_STATE	9
#define RAM_CRC		15
#define ST_INIT		'I'
#define ST_RUNNING	'R'
#define ST_POWERDN	'V'
#define ST_STANDBY	'D'

#define POLL_MS		2000
/* stock board values: battery model and OCV adjustment table */
#define CC_CNF		272
#define VM_CNF		271
#define ALARM_V		0x43
static const s8 ocv_table[RAM_SIZE] = { 0, 68, 99, 40, 19, 21, 4, 8, 3, 0, -17, -16, -17, -16, -19, -22 };

struct stc3115 {
	struct i2c_client *client;
	struct mutex lock;
	struct delayed_work work;
	u8 ram[RAM_SIZE];
	int status, hrsoc, soc, counter, cur, vbat, temp, ocv, battery;
};

static int rd8(struct stc3115 *g, u8 reg)
{
	return i2c_smbus_read_byte_data(g->client, reg);
}

static int wr8(struct stc3115 *g, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(g->client, reg, val);
}

static int wr16(struct stc3115 *g, u8 reg, u16 val)
{
	return i2c_smbus_write_word_data(g->client, reg, val);	/* low byte first, as the chip */
}

static u8 crc8_07(const u8 *b, int n)
{
	u8 crc = 0;
	int i, k;

	for (i = 0; i < n; i++) {
		crc ^= b[i];
		for (k = 0; k < 8; k++)
			crc = crc & 0x80 ? crc << 1 ^ 0x07 : crc << 1;
	}
	return crc;
}

static u16 ram16(struct stc3115 *g, int i)
{
	return g->ram[i] | g->ram[i + 1] << 8;
}

static void ram_set16(struct stc3115 *g, int i, u16 v)
{
	g->ram[i] = v;
	g->ram[i + 1] = v >> 8;
}

static bool ram_read_valid(struct stc3115 *g)
{
	if (i2c_smbus_read_i2c_block_data(g->client, REG_RAM, RAM_SIZE, g->ram) != RAM_SIZE)
		return false;
	return ram16(g, 0) == RAM_TESTWORD && crc8_07(g->ram, RAM_SIZE) == 0;
}

static int ram_write(struct stc3115 *g)
{
	g->ram[RAM_CRC] = crc8_07(g->ram, RAM_CRC);
	return i2c_smbus_write_i2c_block_data(g->client, REG_RAM, RAM_SIZE, g->ram);
}

static void ram_init(struct stc3115 *g)
{
	memset(g->ram, 0, RAM_SIZE);
	ram_set16(g, 0, RAM_TESTWORD);
	ram_set16(g, RAM_CC_CNF, CC_CNF);
	ram_set16(g, RAM_VM_CNF, VM_CNF);
}

/* the gauge's status word: REG_MODE, REG_CTRL << 8 */
static int status(struct stc3115 *g)
{
	int s = i2c_smbus_read_word_data(g->client, REG_MODE);

	return s < 0 ? s : s & 0x7fff;
}

static void setparam(struct stc3115 *g)
{
	wr8(g, REG_MODE, 0x01);		/* standby (voltage mode) while it is set up */
	i2c_smbus_write_i2c_block_data(g->client, REG_OCVTAB, RAM_SIZE, (const u8 *)ocv_table);
	wr8(g, REG_ALARM_V, ALARM_V);
	if (ram16(g, RAM_CC_CNF))
		wr16(g, REG_CC_CNF, ram16(g, RAM_CC_CNF));
	if (ram16(g, RAM_VM_CNF))
		wr16(g, REG_VM_CNF, ram16(g, RAM_VM_CNF));
	wr8(g, REG_CTRL, 0x03);		/* reset the conversion counter */
	wr8(g, REG_MODE, 0x10);		/* run, mixed mode */
}

/* from the open circuit voltage */
static int startup(struct stc3115 *g)
{
	int ocv;

	if (status(g) < 0)
		return -EIO;
	ocv = i2c_smbus_read_word_data(g->client, REG_OCV);
	if (ocv < 0)
		return ocv;
	setparam(g);
	return wr16(g, REG_OCV, ocv);
}

/* from the state of charge kept in the gauge's RAM */
static int restore(struct stc3115 *g)
{
	if (status(g) < 0)
		return -EIO;
	setparam(g);
	return wr16(g, REG_SOC, ram16(g, RAM_HRSOC));
}

/* a two's complement field of the given width, times factor / 4096, rounded (stock arithmetic) */
static int conv(u16 raw, int bits, int factor)
{
	int v = raw & ((1 << bits) - 1);

	if (v >= 1 << (bits - 1))
		v -= 1 << bits;
	v = (v * factor >> 11) + 1;
	return (v + (v < 0)) >> 1;
}

static void gauge_work(struct work_struct *w)
{
	struct stc3115 *g = container_of(to_delayed_work(w), struct stc3115, work);
	u8 b[15];
	int s;

	mutex_lock(&g->lock);
	s = status(g);
	if (s < 0)
		goto out;
	g->status = s;
	if (!ram_read_valid(g)) {
		ram_init(g);
		g->ram[RAM_STATE] = ST_INIT;
	}
	if (s & 0x800) {	/* BATFAIL: the battery was disconnected */
		dev_info(&g->client->dev, "battery disconnection found\n");
		g->battery = 0;
		ram_set16(g, 0, 0);
		g->ram[RAM_STATE] = 0;
		if (!ram_write(g))
			wr8(g, REG_CTRL, 0x10);
		mutex_unlock(&g->lock);
		return;		/* stock: no more rounds until a resume */
	}
	if (!(s & 0x10)) {	/* not running */
		if (g->ram[RAM_STATE] == ST_POWERDN)
			restore(g);
		else
			startup(g);
		g->ram[RAM_STATE] = ST_INIT;
	}
	if (i2c_smbus_read_i2c_block_data(g->client, REG_MODE, sizeof(b), b) != sizeof(b))
		goto out;
	g->hrsoc = b[2] | b[3] << 8;
	g->soc = (g->hrsoc * 10 + 256) >> 9;		/* 0.1 % */
	g->counter = b[4] | b[5] << 8;
	g->cur = conv(b[6] | b[7] << 8, 14, 2408);	/* mA */
	g->vbat = conv(b[8] | b[9] << 8, 12, 9011);	/* mV */
	g->temp = (s8)b[10];
	g->ocv = conv(b[13] | b[14] << 8, 14, 9011);
	g->ocv = (g->ocv + (g->ocv < 0 ? 5 : 2)) >> 2;	/* mV */

	if (g->ram[RAM_STATE] == ST_INIT && g->counter > 4) {
		g->ram[RAM_STATE] = ST_RUNNING;
		g->battery = 1;
	}
	if (g->ram[RAM_STATE] != ST_RUNNING) {
		g->cur = 0;
		g->temp = 25;
	} else {
		if (g->vbat < 3300)
			g->soc = 0;
		else if (g->vbat < 3500)
			g->soc = g->soc * (g->vbat - 3300) / 200;
		if (g->status & 0x01) {		/* voltage mode: no current measured */
			g->cur = 0;
		} else if (g->cur > 100 && g->soc > 990) {	/* charging: 99 % until it ends */
			g->soc = 990;
			wr16(g, REG_SOC, 99 * 512);
		}
		g->soc = clamp(g->soc, 0, 1000);
	}
	ram_set16(g, RAM_HRSOC, g->hrsoc);
	g->ram[RAM_SOC] = (g->soc + 5) / 10;
	ram_write(g);
out:
	mutex_unlock(&g->lock);
	schedule_delayed_work(&g->work, msecs_to_jiffies(POLL_MS));
}

static int value(struct device *dev, int *field)
{
	struct stc3115 *g = dev_get_drvdata(dev);
	int v;

	mutex_lock(&g->lock);
	v = *field;
	mutex_unlock(&g->lock);
	return v;
}

#define FIELD(dev, f)	value(dev, &((struct stc3115 *)dev_get_drvdata(dev))->f)

static ssize_t soc_show(struct device *d, struct device_attribute *a, char *buf)
{
	int v = FIELD(d, soc);

	return sysfs_emit(buf, "%d.%01d \n", v / 10, v % 10);
}

static ssize_t milli(char *buf, int v)
{
	return sysfs_emit(buf, "%s%d.%03d \n", v < 0 ? "-" : "", abs(v) / 1000, abs(v) % 1000);
}

static ssize_t vbat_show(struct device *d, struct device_attribute *a, char *buf)
{
	return milli(buf, FIELD(d, vbat));
}

static ssize_t ocv_show(struct device *d, struct device_attribute *a, char *buf)
{
	return milli(buf, FIELD(d, ocv));
}

/* stock printed "0.%03d" of the mA modulo 1000 (no whole amps): the same below 1 A */
static ssize_t cur_show(struct device *d, struct device_attribute *a, char *buf)
{
	return milli(buf, FIELD(d, cur));
}

static ssize_t temperature_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d \n", FIELD(d, temp));
}

static ssize_t battery_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d \n", FIELD(d, battery));
}

static ssize_t tdeall_show(struct device *d, struct device_attribute *a, char *buf)
{
	struct stc3115 *g = dev_get_drvdata(d);
	ssize_t n;

	mutex_lock(&g->lock);
	n = sysfs_emit(buf, "vbat,%d\nsoc,%d\ncur,%d\nocv,%d\n", g->vbat, g->soc, g->cur, g->ocv);
	mutex_unlock(&g->lock);
	return n;
}

static DEVICE_ATTR_RO(soc);
static DEVICE_ATTR_RO(vbat);
static DEVICE_ATTR_RO(ocv);
static DEVICE_ATTR_RO(cur);
static DEVICE_ATTR_RO(temperature);
static DEVICE_ATTR_RO(battery);
static DEVICE_ATTR_RO(tdeall);

static struct attribute *stc3115_attrs[] = {
	&dev_attr_soc.attr, &dev_attr_vbat.attr, &dev_attr_ocv.attr, &dev_attr_cur.attr,
	&dev_attr_temperature.attr, &dev_attr_battery.attr, &dev_attr_tdeall.attr, NULL,
};
ATTRIBUTE_GROUPS(stc3115);

static int stc3115_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct stc3115 *g;
	int ctrl, ret;

	g = devm_kzalloc(dev, sizeof(*g), GFP_KERNEL);
	if (!g)
		return -ENOMEM;
	g->client = client;
	mutex_init(&g->lock);
	INIT_DELAYED_WORK(&g->work, gauge_work);
	i2c_set_clientdata(client, g);

	ret = rd8(g, REG_ID);
	if (ret != STC3115_ID)
		return dev_err_probe(dev, ret < 0 ? ret : -ENODEV, "identification failed (%d)\n", ret);
	g->battery = 1;
	if (ram_read_valid(g)) {
		ctrl = rd8(g, REG_CTRL);
		ret = ctrl >= 0 && !(ctrl & 0x18) ? restore(g) : startup(g);
	} else {
		ram_init(g);
		ret = startup(g);
	}
	if (ret < 0)
		return dev_err_probe(dev, ret, "initialization failed\n");
	g->ram[RAM_STATE] = ST_INIT;
	ram_write(g);
	schedule_delayed_work(&g->work, msecs_to_jiffies(POLL_MS));
	return 0;
}

static void stc3115_remove(struct i2c_client *client)
{
	cancel_delayed_work_sync(&((struct stc3115 *)i2c_get_clientdata(client))->work);
}

/* stock: state "standby" in RAM, gauge to standby */
static void stc3115_shutdown(struct i2c_client *client)
{
	struct stc3115 *g = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&g->work);
	if (ram_read_valid(g)) {
		g->ram[RAM_STATE] = ST_STANDBY;
		ram_write(g);
	}
	wr8(g, REG_CTRL, 0x01);
	wr8(g, REG_MODE, 0x00);
}

/* voltage mode while asleep (no current measured), mixed mode again at resume */
static int stc3115_suspend(struct device *dev)
{
	struct stc3115 *g = dev_get_drvdata(dev);
	int m;

	cancel_delayed_work_sync(&g->work);
	m = rd8(g, REG_MODE);
	if (m >= 0)
		wr8(g, REG_MODE, m | 0x01);
	return 0;	/* a gauge that does not answer must not block the suspend */
}

static int stc3115_resume(struct device *dev)
{
	struct stc3115 *g = dev_get_drvdata(dev);
	int m = rd8(g, REG_MODE);

	if (m >= 0)
		wr8(g, REG_MODE, m & ~0x01);
	schedule_delayed_work(&g->work, msecs_to_jiffies(POLL_MS));
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(stc3115_pm, stc3115_suspend, stc3115_resume);

static const struct of_device_id stc3115_of_match[] = {
	{ .compatible = "logitech,harmony-stc3115" },
	{}
};
MODULE_DEVICE_TABLE(of, stc3115_of_match);

static struct i2c_driver stc3115_driver = {
	.driver = {
		.name = "harmony-stc3115",
		.of_match_table = stc3115_of_match,
		.dev_groups = stc3115_groups,
		.pm = pm_sleep_ptr(&stc3115_pm),
	},
	.probe = stc3115_probe,
	.remove = stc3115_remove,
	.shutdown = stc3115_shutdown,
};
module_i2c_driver(stc3115_driver);

MODULE_DESCRIPTION("Harmony remote STC3115 fuel gauge");
MODULE_LICENSE("GPL");
