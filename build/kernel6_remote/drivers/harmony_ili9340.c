// SPDX-License-Identifier: GPL-2.0
/*
 * ILI9340/ILI9341 RGB panel of the Harmony screen remotes (240x320, 16 bit), as a DRM panel for
 * tilcdc. Port of the stock 2.6.37 "ili9340_lcd" board driver (read back from the stock kernel
 * image): the controller is set up over a bit-banged 3-wire SPI (9-bit words, first bit 0 for a
 * command, 1 for data; clock idle low, data valid on the rising edge, chip select low) on four
 * GPIOs: reset, sck, sdi, cs. ID1 (command 0xda) picks one of three register sets (module
 * vendors): 0x59, 0x58/0x5a, other.
 *
 * Stock U-Boot already starts the panel; the stock driver set it up again when the screen came
 * back from blanking (display_on: reset, registers, display on) and sent display off + sleep in
 * when it went dark. Here: prepare = reset, registers and sleep out, enable = display on,
 * disable = display off, unprepare = sleep in.
 *
 * The panel loses its set-up in a suspend to RAM, and tilcdc's suspend and resume switch the
 * display pipeline off and back to its saved state. So the panel is set up again at every resume
 * with the pipeline on (Clean Wake on) and at every unblank after a powerdown blank (Clean Wake
 * off: the resume leaves the pipeline off), and remote_ui lights the backlight right after. The
 * atomic helpers turn the CRTC on first (the LCDC sends frames from then on), then call prepare,
 * then enable. Display on used to come at the end of prepare, about 5 ms after sleep out, before
 * the panel had settled, and the panel showed static under the backlight. Now prepare waits
 * SLEEP_OUT_MS after sleep out (as the mainline ILI9341 drivers do), and display on comes in
 * enable, followed by one frame.
 *
 * Mode: the timing a stock remote programs into the LCDC (228 MHz / 35 = 6.514 MHz pixel clock,
 * h 240+11+11+21, v 320+4+3+2, syncs active low, about 70 Hz).
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <drm/drm_connector.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#define CMD(c)	(0x8000 | (c))	/* stock table encoding: bit 15 = command */

static const u16 init_59[] = {
	CMD(0xcf), 0x00, 0xc1, 0x30, CMD(0xed), 0x64, 0x03, 0x12, 0x81, CMD(0xe8), 0x85, 0x10, 0x78,
	CMD(0xcb), 0x39, 0x2c, 0x00, 0x34, 0x02, CMD(0xf7), 0x20, CMD(0xea), 0x00, 0x00,
	CMD(0xc0), 0x21, CMD(0xc1), 0x12, CMD(0xc5), 0x32, 0x3c, CMD(0xc7), 0xb2, CMD(0x36), 0x08,
	CMD(0xb1), 0x00, 0x17, CMD(0xb6), 0x0a, 0xa2, CMD(0xf2), 0x00, CMD(0x26), 0x01,
	CMD(0xe0), 0x0f, 0x20, 0x1e, 0x07, 0x0a, 0x03, 0x52, 0x63, 0x44, 0x08, 0x17, 0x09, 0x19,
	0x13, 0x00,
	CMD(0xe1), 0x00, 0x16, 0x19, 0x02, 0x0f, 0x03, 0x2f, 0x13, 0x40, 0x01, 0x08, 0x07, 0x2e,
	0x3c, 0x0f,
	CMD(0x11),
};

static const u16 init_5a[] = {
	CMD(0xcf), 0x00, 0xc9, 0x30, CMD(0xed), 0x64, 0x03, 0x12, 0x81, CMD(0xe8), 0x85, 0x10, 0x78,
	CMD(0xcb), 0x39, 0x2c, 0x00, 0x34, 0x02, CMD(0xf7), 0x20, CMD(0xea), 0x00, 0x00,
	CMD(0xc0), 0x21, CMD(0xc1), 0x10, CMD(0xc5), 0x32, 0x3c, CMD(0xc7), 0xbd, CMD(0x36), 0x08,
	CMD(0xb1), 0x00, 0x17, CMD(0xb6), 0x0a, 0xa2, CMD(0xf2), 0x00, CMD(0x26), 0x01,
	CMD(0xe0), 0x0f, 0x20, 0x1e, 0x07, 0x0a, 0x03, 0x52, 0x63, 0x44, 0x08, 0x17, 0x09, 0x19,
	0x13, 0x00,
	CMD(0xe1), 0x00, 0x16, 0x19, 0x02, 0x0f, 0x03, 0x2f, 0x13, 0x40, 0x01, 0x08, 0x07, 0x2e,
	0x3c, 0x0f,
	CMD(0x11),
};

static const u16 init_other[] = {
	CMD(0xcf), 0x00, 0x8a, 0x30, CMD(0xed), 0x64, 0x03, 0x12, 0x81, CMD(0xe8), 0x85, 0x10, 0x7a,
	CMD(0xcb), 0x39, 0x2c, 0x00, 0x34, 0x02, CMD(0xf7), 0x20, CMD(0xea), 0x00, 0x00,
	CMD(0xc0), 0x21, CMD(0xc1), 0x11, CMD(0xc5), 0x35, 0x32, CMD(0xc7), 0xc0, CMD(0x36), 0x08,
	CMD(0xb1), 0x00, 0x1b, CMD(0xb6), 0x0a, 0xa2, CMD(0xf2), 0x10, CMD(0x26), 0x01,
	CMD(0xe0), 0x00, 0x21, 0x1d, 0x0a, 0x10, 0x09, 0x4b, 0xa9, 0x3a, 0x0a, 0x10, 0x04, 0x14,
	0x15, 0x00,
	CMD(0xe1), 0x0f, 0x1c, 0x22, 0x05, 0x11, 0x06, 0x34, 0x56, 0x46, 0x05, 0x0f, 0x0b, 0x29,
	0x3a, 0x0f,
	CMD(0x11),
};

/* RGB interface, porches, 16 bit */
static const u16 seq_rgb[] = {
	CMD(0xf6), 0x01, 0x00, 0x06, CMD(0xb5), 0x04, 0x02, 0x09, 0x15, CMD(0xb0), 0xc2,
	CMD(0x3a), 0x55,
};

static const u16 cmd_display_on = CMD(0x29), cmd_display_off = CMD(0x28), cmd_sleep_in = CMD(0x10);

#define SLEEP_OUT_MS	120	/* from sleep out to a steady panel (ILI9341 data sheet) */
#define FRAME_MS	20	/* one frame at about 70 Hz, with margin */

static const struct drm_display_mode juniper_mode = {
	.clock = 6514,
	.hdisplay = 240,
	.hsync_start = 240 + 11,
	.hsync_end = 240 + 11 + 11,
	.htotal = 240 + 11 + 11 + 21,
	.vdisplay = 320,
	.vsync_start = 320 + 4,
	.vsync_end = 320 + 4 + 3,
	.vtotal = 320 + 4 + 3 + 2,
	.flags = DRM_MODE_FLAG_NHSYNC | DRM_MODE_FLAG_NVSYNC,
	.width_mm = 37,
	.height_mm = 49,
};

struct ili {
	struct drm_panel panel;
	struct gpio_desc *reset, *sck, *sdi, *cs;
};

static void bit_out(struct ili *p, int v)
{
	gpiod_set_value(p->sdi, v);
	udelay(1);
	gpiod_set_value(p->sck, 1);
	udelay(1);
	gpiod_set_value(p->sck, 0);
}

static void write_words(struct ili *p, const u16 *w, int n)
{
	for (int i = 0; i < n; i++) {
		gpiod_set_value(p->sck, 0);
		udelay(1);
		gpiod_set_value(p->cs, 0);
		udelay(1);
		bit_out(p, !(w[i] & 0x8000));
		for (int b = 7; b >= 0; b--)
			bit_out(p, (w[i] >> b) & 1);
		udelay(1);
		gpiod_set_value(p->cs, 1);
	}
}

static u8 read_id1(struct ili *p)
{
	u8 v = 0;

	gpiod_set_value(p->sck, 0);
	gpiod_set_value(p->cs, 0);
	udelay(1);
	bit_out(p, 0);
	for (int b = 7; b >= 0; b--)
		bit_out(p, (0xda >> b) & 1);
	gpiod_direction_input(p->sdi);
	for (int b = 7; b >= 0; b--) {
		udelay(1);
		v |= gpiod_get_value(p->sdi) << b;
		gpiod_set_value(p->sck, 1);
		udelay(1);
		gpiod_set_value(p->sck, 0);
	}
	gpiod_direction_output(p->sdi, 0);
	udelay(1);
	gpiod_set_value(p->cs, 1);
	return v;
}

static int ili_prepare(struct drm_panel *panel)
{
	struct ili *p = container_of(panel, struct ili, panel);
	u8 id;

	/* reset pulse (the GPIO line: high, low, high) */
	gpiod_set_value_cansleep(p->reset, 0);
	udelay(10);
	gpiod_set_value_cansleep(p->reset, 1);
	udelay(10);
	gpiod_set_value_cansleep(p->reset, 0);
	usleep_range(5000, 6000);
	id = read_id1(p);
	dev_dbg(panel->dev, "module id 0x%x\n", id);
	if (id == 0x59)
		write_words(p, init_59, ARRAY_SIZE(init_59));
	else if (id == 0x5a || id == 0x58)
		write_words(p, init_5a, ARRAY_SIZE(init_5a));
	else
		write_words(p, init_other, ARRAY_SIZE(init_other));
	usleep_range(5000, 6000);
	write_words(p, seq_rgb, ARRAY_SIZE(seq_rgb));
	msleep(SLEEP_OUT_MS);
	return 0;
}

static int ili_enable(struct drm_panel *panel)
{
	struct ili *p = container_of(panel, struct ili, panel);

	write_words(p, &cmd_display_on, 1);
	msleep(FRAME_MS);	/* a real frame on the panel before the backlight is lit */
	return 0;
}

static int ili_disable(struct drm_panel *panel)
{
	struct ili *p = container_of(panel, struct ili, panel);

	write_words(p, &cmd_display_off, 1);
	return 0;
}

static int ili_unprepare(struct drm_panel *panel)
{
	struct ili *p = container_of(panel, struct ili, panel);

	write_words(p, &cmd_sleep_in, 1);
	usleep_range(1000, 2000);
	return 0;
}

static int ili_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct drm_display_mode *mode = drm_mode_duplicate(connector->dev, &juniper_mode);

	if (!mode)
		return -ENOMEM;
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(mode);
	drm_mode_probed_add(connector, mode);
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;
	connector->display_info.bpc = 6;
	connector->display_info.bus_flags = DRM_BUS_FLAG_PIXDATA_DRIVE_POSEDGE;
	return 1;
}

static const struct drm_panel_funcs ili_funcs = {
	.prepare = ili_prepare,
	.enable = ili_enable,
	.disable = ili_disable,
	.unprepare = ili_unprepare,
	.get_modes = ili_get_modes,
};

static int ili_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct ili *p;

	p = devm_drm_panel_alloc(dev, struct ili, panel, &ili_funcs, DRM_MODE_CONNECTOR_DPI);
	if (IS_ERR(p))
		return PTR_ERR(p);
	/* GPIOD_ASIS: U-Boot left the panel running, the lines keep their level until prepare */
	p->reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(p->reset))
		return dev_err_probe(dev, PTR_ERR(p->reset), "reset-gpios\n");
	p->sck = devm_gpiod_get(dev, "sck", GPIOD_OUT_LOW);
	if (IS_ERR(p->sck))
		return dev_err_probe(dev, PTR_ERR(p->sck), "sck-gpios\n");
	p->sdi = devm_gpiod_get(dev, "sdi", GPIOD_OUT_LOW);
	if (IS_ERR(p->sdi))
		return dev_err_probe(dev, PTR_ERR(p->sdi), "sdi-gpios\n");
	p->cs = devm_gpiod_get(dev, "cs", GPIOD_OUT_HIGH);
	if (IS_ERR(p->cs))
		return dev_err_probe(dev, PTR_ERR(p->cs), "cs-gpios\n");
	gpiod_direction_output(p->reset, 0);	/* logical 0: out of reset (active low) */
	drm_panel_add(&p->panel);
	platform_set_drvdata(pdev, p);
	return 0;
}

static void ili_remove(struct platform_device *pdev)
{
	struct ili *p = platform_get_drvdata(pdev);

	drm_panel_remove(&p->panel);
}

static const struct of_device_id ili_of_match[] = {
	{ .compatible = "logitech,harmony-ili9340" },
	{}
};
MODULE_DEVICE_TABLE(of, ili_of_match);

static struct platform_driver ili_driver = {
	.probe = ili_probe,
	.remove = ili_remove,
	.driver = {
		.name = "harmony-ili9340",
		.of_match_table = ili_of_match,
	},
};
module_platform_driver(ili_driver);

MODULE_DESCRIPTION("Harmony remote ILI9340/ILI9341 RGB panel");
MODULE_LICENSE("GPL");
