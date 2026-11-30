// SPDX-License-Identifier: GPL-2.0
/*
 * Synaptics ClearPad TM2176 touch sensor of the Harmony Elite (I2C 0x20), with the events of the
 * stock 2.6.37 clearpad.ko that remote_ui reads (input "Synaptics Clearpad"):
 *
 *   screen   BTN_TOUCH, ABS_X 0..xmax, ABS_Y 0..ymax-120 (0 at the top), ABS_PRESSURE,
 *            ABS_TOOL_WIDTH
 *   below the screen (the lowest 110 sensor rows): KEY_FAVORITES left of x 360, KEY_HOME right
 *   of x 380 (the capacitive Activities / Devices keys); a key stays down until the finger lifts
 *
 * After resume, a finger already on the screen is ignored until it lifts (the touch that woke
 * the remote must not press anything). The sensor registers are fixed for the TM2176 firmware
 * (RMI4 page 0): 0x82 product id, 0x7a firmware revision, 0x35 maximum X/Y, 0x2e interrupt
 * enables, 0x14 interrupt status, 0x15 finger data (status, X 11:4, Y 11:4, Y 3:0 | X 3:0,
 * width, Z).
 *
 * Not ported: the other stock sensor types (Juniper-01, Hops), the firmware updater
 * (/dev/clearpad), the sensor's own sleep mode (stock did not use it either).
 */
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>

#define REG_PAGE	0xff
#define REG_PRODUCT_ID	0x82
#define REG_FW_REV	0x7a
#define REG_MAX_XY	0x35
#define REG_INT_ENABLE	0x2e
#define REG_INT_STATUS	0x14
#define REG_FINGER	0x15

#define KEY_STRIP	120	/* sensor rows below the screen */
#define KEY_ROWS	110	/* of those, rows that count as a key */
#define KEY_LEFT_X	360
#define KEY_RIGHT_X	380

enum touch_state { IDLE, SCREEN, KEY_FAV, KEY_HOM };

struct clearpad {
	struct i2c_client *client;
	struct input_dev *input;
	struct mutex lock;
	int xmax, ymax;
	enum touch_state state;
	bool ignore_screen;	/* after resume, until the finger lifts */
};

static void report_keys_up(struct clearpad *c)
{
	input_report_key(c->input, KEY_FAVORITES, 0);
	input_report_key(c->input, KEY_HOME, 0);
}

static irqreturn_t clearpad_irq(int irq, void *data)
{
	struct clearpad *c = data;
	struct input_dev *in = c->input;
	u8 d[6];
	int x, y;

	mutex_lock(&c->lock);
	if (i2c_smbus_read_i2c_block_data(c->client, REG_FINGER, 6, d) != 6)
		d[0] = 0;
	i2c_smbus_read_byte_data(c->client, REG_INT_STATUS);	/* clears the interrupt */

	if (!(d[0] & 3)) {			/* lifted */
		c->ignore_screen = false;
		if (c->state != IDLE) {
			c->state = IDLE;
			report_keys_up(c);
			input_report_key(in, BTN_TOUCH, 0);
			input_report_abs(in, ABS_PRESSURE, 0);
			input_report_abs(in, ABS_TOOL_WIDTH, 0);
			input_sync(in);
		}
		goto out;
	}
	x = d[1] << 4 | (d[3] & 0xf);
	y = c->ymax - (d[2] << 4 | d[3] >> 4);	/* rows from the bottom */

	if (y >= KEY_STRIP) {			/* screen */
		if (c->ignore_screen) {
			c->state = SCREEN;
			goto out;
		}
		report_keys_up(c);
		if (c->state <= SCREEN) {
			c->state = SCREEN;
			input_report_key(in, BTN_TOUCH, 1);
			input_report_abs(in, ABS_X, x);
			input_report_abs(in, ABS_Y, y - KEY_STRIP);
			input_report_abs(in, ABS_PRESSURE, d[5]);
			input_report_abs(in, ABS_TOOL_WIDTH, d[4] >> 4);
		}
		input_sync(in);
	} else if (y < KEY_ROWS && x < KEY_LEFT_X) {
		c->ignore_screen = false;
		input_report_key(in, KEY_HOME, 0);
		input_report_key(in, BTN_TOUCH, 0);
		if (c->state == IDLE) {
			c->state = KEY_FAV;
			input_report_key(in, KEY_FAVORITES, 1);
		}
		input_sync(in);
	} else if (y < KEY_ROWS && x > KEY_RIGHT_X) {
		c->ignore_screen = false;
		input_report_key(in, KEY_FAVORITES, 0);
		input_report_key(in, BTN_TOUCH, 0);
		if (c->state == IDLE) {
			c->state = KEY_HOM;
			input_report_key(in, KEY_HOME, 1);
		}
		input_sync(in);
	}
out:
	mutex_unlock(&c->lock);
	return IRQ_HANDLED;
}

static ssize_t version_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct clearpad *c = dev_get_drvdata(dev);
	u8 id[10];
	int rev, ret;

	mutex_lock(&c->lock);
	i2c_smbus_write_byte_data(c->client, REG_PAGE, 0);
	rev = i2c_smbus_read_byte_data(c->client, REG_FW_REV);
	ret = i2c_smbus_read_i2c_block_data(c->client, REG_PRODUCT_ID, sizeof(id), id);
	mutex_unlock(&c->lock);
	if (rev < 0 || ret != sizeof(id))
		return -EIO;
	return sysfs_emit(buf, "%.10s-%d\n", id, rev);
}
static DEVICE_ATTR_RO(version);

static struct attribute *clearpad_attrs[] = { &dev_attr_version.attr, NULL };
ATTRIBUTE_GROUPS(clearpad);

static int clearpad_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct clearpad *c;
	u8 id[10], m[4];
	int v, ret;

	c = devm_kzalloc(dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->client = client;
	mutex_init(&c->lock);
	i2c_set_clientdata(client, c);

	if (i2c_smbus_write_byte_data(client, REG_PAGE, 0) ||
	    i2c_smbus_read_i2c_block_data(client, REG_PRODUCT_ID, sizeof(id), id) != sizeof(id))
		return dev_err_probe(dev, -ENODEV, "no answer at 0x%02x\n", client->addr);
	if (memcmp(id, "TM2176-003", sizeof(id)))
		return dev_err_probe(dev, -ENODEV, "product %.10s not supported\n", id);
	if (i2c_smbus_read_i2c_block_data(client, REG_MAX_XY, 4, m) != 4)
		return -EIO;
	c->xmax = m[0] | m[1] << 8;
	c->ymax = m[2] | m[3] << 8;
	v = i2c_smbus_read_byte_data(client, REG_INT_ENABLE);
	if (v < 0)
		return v;
	i2c_smbus_write_byte_data(client, REG_INT_ENABLE, (v & 0xc0) | 0x3f);
	i2c_smbus_read_byte_data(client, REG_INT_STATUS);
	dev_info(dev, "%.10s, sensor %dx%d\n", id, c->xmax, c->ymax);

	c->input = devm_input_allocate_device(dev);
	if (!c->input)
		return -ENOMEM;
	c->input->name = "Synaptics Clearpad";
	c->input->id.bustype = BUS_I2C;
	input_set_capability(c->input, EV_KEY, BTN_TOUCH);
	input_set_capability(c->input, EV_KEY, KEY_HOME);
	input_set_capability(c->input, EV_KEY, KEY_FAVORITES);
	input_set_abs_params(c->input, ABS_X, 0, c->xmax, 3, 0);
	input_set_abs_params(c->input, ABS_Y, 0, c->ymax - KEY_STRIP, 3, 0);
	input_set_abs_params(c->input, ABS_PRESSURE, 0, 255, 0, 0);
	input_set_abs_params(c->input, ABS_TOOL_WIDTH, 0, 15, 0, 0);
	ret = input_register_device(c->input);
	if (ret)
		return ret;
	/* stock: falling edge */
	return devm_request_threaded_irq(dev, client->irq, NULL, clearpad_irq, IRQF_ONESHOT,
					 "clearpad", c);
}

static int clearpad_suspend(struct device *dev)
{
	disable_irq(to_i2c_client(dev)->irq);
	return 0;
}

static int clearpad_resume(struct device *dev)
{
	struct clearpad *c = dev_get_drvdata(dev);

	mutex_lock(&c->lock);
	c->ignore_screen = true;
	mutex_unlock(&c->lock);
	enable_irq(c->client->irq);
	irq_wake_thread(c->client->irq, c);	/* read what is there now, as stock */
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(clearpad_pm, clearpad_suspend, clearpad_resume);

static const struct of_device_id clearpad_of_match[] = {
	{ .compatible = "logitech,harmony-clearpad" },
	{}
};
MODULE_DEVICE_TABLE(of, clearpad_of_match);

static const struct i2c_device_id clearpad_ids[] = {
	{ "clearpad" },
	{}
};
MODULE_DEVICE_TABLE(i2c, clearpad_ids);

static struct i2c_driver clearpad_driver = {
	.probe = clearpad_probe,
	.id_table = clearpad_ids,
	.driver = {
		.name = "clearpad",
		.of_match_table = clearpad_of_match,
		.dev_groups = clearpad_groups,
		.pm = pm_sleep_ptr(&clearpad_pm),
	},
};
module_i2c_driver(clearpad_driver);

MODULE_DESCRIPTION("Harmony Elite Synaptics ClearPad TM2176 touch sensor");
MODULE_LICENSE("GPL");
