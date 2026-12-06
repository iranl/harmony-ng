// SPDX-License-Identifier: GPL-2.0
/*
 * LIS3DH accelerometer of the Harmony screen remotes (I2C 0x19), with the interface of the stock
 * 2.6.37 board driver (read back from the stock kernel image) that remote_ui uses:
 *
 *   input "LIS3DH accelerometer"  on an INT1 interrupt (motion): ABS_MISC 1 (INT1), 2 (INT2),
 *                                 4 (click), then 0; ABS_X/Y/Z
 *   sysfs on the I2C device       data_rate (CTRL_REG1 bits 7:4, raw, e.g. 0x30 = 25 Hz; 0 = off),
 *                                 int1_threshold, int1_duration (raw INT1_THS / INT1_DURATION),
 *                                 xyz ("x y z", 12-bit)
 *
 * Register setup as the stock platform data: CTRL_REG1 0x3f (25 Hz, low power, X/Y/Z),
 * CTRL_REG2 0x03, CTRL_REG3 0x40 (IA1 on INT1), CTRL_REG4 0x80 (BDU), INT1_CFG 0x22 (X or Z
 * high), INT1_THS 10, INT1_DURATION 3, INT2_CFG 0x6a, INT2_THS 15, INT2_DURATION 10.
 */
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>

#define REG_WHO_AM_I	0x0f
#define REG_TEMP_CFG	0x1f
#define REG_CTRL1	0x20
#define REG_CTRL2	0x21
#define REG_CTRL3	0x22
#define REG_CTRL4	0x23
#define REG_CTRL5	0x24
#define REG_CTRL6	0x25
#define REG_OUT_X_L	0x28
#define REG_FIFO_SRC	0x2f
#define REG_INT1_CFG	0x30
#define REG_INT1_SRC	0x31
#define REG_INT1_THS	0x32
#define REG_INT1_DUR	0x33
#define REG_INT2_CFG	0x34
#define REG_INT2_SRC	0x35
#define REG_INT2_THS	0x36
#define REG_INT2_DUR	0x37
#define REG_CLICK_SRC	0x39
#define AUTO_INC	0x80

#define CTRL3_DEFAULT	0x40

struct lis {
	struct i2c_client *client;
	struct input_dev *input;
	struct mutex lock;
	u8 data_rate, int1_ths, int1_dur;
};

static const u8 init_regs[][2] = {
	{ REG_TEMP_CFG, 0x00 }, { REG_CTRL2, 0x03 }, { REG_CTRL3, CTRL3_DEFAULT },
	{ REG_CTRL4, 0x80 }, { REG_CTRL5, 0x00 }, { REG_CTRL6, 0x00 },
	{ REG_INT1_CFG, 0x22 }, { REG_INT1_THS, 10 }, { REG_INT1_DUR, 3 },
	{ REG_INT2_CFG, 0x6a }, { REG_INT2_THS, 15 }, { REG_INT2_DUR, 10 },
	{ REG_CTRL1, 0x3f },
};

static int read_xyz(struct lis *l, s16 xyz[3])
{
	u8 b[6];

	if (i2c_smbus_read_i2c_block_data(l->client, REG_OUT_X_L | AUTO_INC, 6, b) != 6)
		return -EIO;
	for (int i = 0; i < 3; i++)
		xyz[i] = (s16)(b[2 * i] | b[2 * i + 1] << 8) >> 4;
	return 0;
}

static void report_misc(struct input_dev *in, int v)
{
	input_report_abs(in, ABS_MISC, v);
	input_sync(in);
	input_report_abs(in, ABS_MISC, 0);
}

static irqreturn_t lis_irq(int irq, void *data)
{
	struct lis *l = data;
	struct i2c_client *c = l->client;
	int s1, s2, click;
	s16 xyz[3];

	mutex_lock(&l->lock);
	s1 = i2c_smbus_read_byte_data(c, REG_INT1_SRC);
	s2 = i2c_smbus_read_byte_data(c, REG_INT2_SRC);
	i2c_smbus_read_byte_data(c, REG_FIFO_SRC);
	click = i2c_smbus_read_byte_data(c, REG_CLICK_SRC);
	if (!read_xyz(l, xyz)) {
		if (s1 > 0 && (s1 & 0x40))
			report_misc(l->input, 1);
		if (s2 > 0 && (s2 & 0x40))
			report_misc(l->input, 2);
		if (click > 0 && (click & 0x40))
			report_misc(l->input, 4);
		input_report_abs(l->input, ABS_X, xyz[0]);
		input_report_abs(l->input, ABS_Y, xyz[1]);
		input_report_abs(l->input, ABS_Z, xyz[2]);
		input_sync(l->input);
	}
	mutex_unlock(&l->lock);
	return IRQ_HANDLED;
}

static struct lis *to_lis(struct device *dev)
{
	return dev_get_drvdata(dev);
}

static ssize_t data_rate_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%u\n", to_lis(dev)->data_rate);
}

static ssize_t data_rate_store(struct device *dev, struct device_attribute *a, const char *buf, size_t n)
{
	struct lis *l = to_lis(dev);
	u8 rate;
	int v, ret;

	if (kstrtou8(buf, 0, &rate))
		return -EINVAL;
	mutex_lock(&l->lock);
	/* as stock: INT1 routing off while the sensor is off */
	ret = i2c_smbus_write_byte_data(l->client, REG_CTRL3, rate ? CTRL3_DEFAULT : 0);
	v = ret ? ret : i2c_smbus_read_byte_data(l->client, REG_CTRL1);
	if (v >= 0) {
		ret = i2c_smbus_write_byte_data(l->client, REG_CTRL1, (rate & 0xf0) | (v & 0x0f));
		if (!ret)
			l->data_rate = rate & 0xf0;
	} else {
		ret = v;
	}
	mutex_unlock(&l->lock);
	return ret ? ret : n;
}
static DEVICE_ATTR_RW(data_rate);

static ssize_t store_reg(struct device *dev, const char *buf, size_t n, u8 reg, u8 *cache)
{
	struct lis *l = to_lis(dev);
	u8 v;
	int ret;

	if (kstrtou8(buf, 0, &v))
		return -EINVAL;
	mutex_lock(&l->lock);
	ret = i2c_smbus_write_byte_data(l->client, reg, v);
	if (!ret)
		*cache = v;
	mutex_unlock(&l->lock);
	return ret ? ret : n;
}

static ssize_t int1_threshold_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%u\n", to_lis(dev)->int1_ths);
}

static ssize_t int1_threshold_store(struct device *dev, struct device_attribute *a, const char *buf, size_t n)
{
	return store_reg(dev, buf, n, REG_INT1_THS, &to_lis(dev)->int1_ths);
}
static DEVICE_ATTR_RW(int1_threshold);

static ssize_t int1_duration_show(struct device *dev, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%u\n", to_lis(dev)->int1_dur);
}

static ssize_t int1_duration_store(struct device *dev, struct device_attribute *a, const char *buf, size_t n)
{
	return store_reg(dev, buf, n, REG_INT1_DUR, &to_lis(dev)->int1_dur);
}
static DEVICE_ATTR_RW(int1_duration);

static ssize_t xyz_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct lis *l = to_lis(dev);
	s16 xyz[3];
	int ret;

	mutex_lock(&l->lock);
	ret = read_xyz(l, xyz);
	mutex_unlock(&l->lock);
	return ret ? ret : sysfs_emit(buf, "%d %d %d\n", xyz[0], xyz[1], xyz[2]);
}
static DEVICE_ATTR_RO(xyz);

static struct attribute *lis_attrs[] = {
	&dev_attr_data_rate.attr, &dev_attr_int1_threshold.attr, &dev_attr_int1_duration.attr,
	&dev_attr_xyz.attr, NULL,
};
ATTRIBUTE_GROUPS(lis);

static int lis_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct lis *l;
	int ret;

	if (i2c_smbus_read_byte_data(client, REG_WHO_AM_I) != 0x33)
		return dev_err_probe(dev, -ENODEV, "no LIS3DH at 0x%02x\n", client->addr);
	l = devm_kzalloc(dev, sizeof(*l), GFP_KERNEL);
	if (!l)
		return -ENOMEM;
	l->client = client;
	mutex_init(&l->lock);
	i2c_set_clientdata(client, l);
	for (int i = 0; i < ARRAY_SIZE(init_regs); i++) {
		ret = i2c_smbus_write_byte_data(client, init_regs[i][0], init_regs[i][1]);
		if (ret)
			return dev_err_probe(dev, ret, "init failed\n");
	}
	l->data_rate = 0x30;
	l->int1_ths = 10;
	l->int1_dur = 3;

	l->input = devm_input_allocate_device(dev);
	if (!l->input)
		return -ENOMEM;
	l->input->name = "LIS3DH accelerometer";
	l->input->id.bustype = BUS_I2C;
	input_set_abs_params(l->input, ABS_MISC, 0, 8, 0, 0);
	input_set_abs_params(l->input, ABS_X, -32768, 32767, 0, 0);
	input_set_abs_params(l->input, ABS_Y, -32768, 32767, 0, 0);
	input_set_abs_params(l->input, ABS_Z, -32768, 32767, 0, 0);
	ret = input_register_device(l->input);
	if (ret)
		return ret;
	/* stock: rising edge */
	return devm_request_threaded_irq(dev, client->irq, NULL, lis_irq, IRQF_ONESHOT,
					 "LIS3DH accelerometer int1", l);
}

static int lis_suspend(struct device *dev)
{
	disable_irq(to_i2c_client(dev)->irq);
	return 0;
}

static int lis_resume(struct device *dev)
{
	enable_irq(to_i2c_client(dev)->irq);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(lis_pm, lis_suspend, lis_resume);

static const struct of_device_id lis_of_match[] = {
	{ .compatible = "logitech,harmony-lis3dh" },
	{}
};
MODULE_DEVICE_TABLE(of, lis_of_match);

static const struct i2c_device_id lis_ids[] = {
	{ "LIS3DH" },
	{}
};
MODULE_DEVICE_TABLE(i2c, lis_ids);

static struct i2c_driver lis_driver = {
	.probe = lis_probe,
	.id_table = lis_ids,
	.driver = {
		.name = "LIS3DH",
		.of_match_table = lis_of_match,
		.dev_groups = lis_groups,
		.pm = pm_sleep_ptr(&lis_pm),
	},
};
module_i2c_driver(lis_driver);

MODULE_DESCRIPTION("Harmony remote LIS3DH accelerometer (stock interface)");
MODULE_LICENSE("GPL");
