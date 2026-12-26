// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/rfspi for the Logitech Harmony Hub (AR9330) on Linux 6.x: the CC2544 RF transceiver of
 * the Harmony remotes, on the SPI bus it shares with the NOR flash (chip select GPIO 8).
 * Also the screen remotes (DA850, "logitech,harmony-remote-cc2544"): see the remote variant below.
 * It keeps the interface of the stock 2.6.31 module cc2544.ko that hub_rf uses
 * (payload/source/rf_spi.c):
 *
 *   write  one frame to the CC2544 (full duplex: a frame the CC2544 sends at the same time is
 *          queued for read); returns 0, as the stock driver did
 *   read   blocks until a frame is queued, returns it whole (its length from the first byte)
 *
 * Transfer, as cc2544.ko cc2544_spi_readwrite: wait until the ready line (GPIO 6) is low, chip
 * select low, 20 us, then bytes in SPI mode 0, 5 us apart. The first byte the CC2544 sends gives
 * the frame length (table below); max(write length, frame length) bytes are clocked. The CC2544
 * raises its interrupt line (GPIO 14, level high) when it has a frame: the threaded handler
 * clocks it out with zeros. The SPI bus is held for the whole frame, so no flash access can come
 * between its bytes.
 *
 * GPIO 15 is the CC2544's reset (active low). The probe drives it high, as the stock module did:
 * the same line also resets the CSR8811 Bluetooth chip, which needs it high too.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define MAX_FRAME	64
#define QUEUE_LEN	128	/* frames waiting for read */
#define DRAIN_MAX	32	/* frames read per interrupt (thread drain loop) */
#define READY_WAIT_MS	1000

#define REMOTE_FRAME	32	/* remote variant: every transfer clocks 32 bytes */

struct frame {
	u8 len;
	u8 data[MAX_FRAME];
};

/*
 * The remote's stock cc2544.ko (2.6.37, same source as the Hub's) differs only in the transfer:
 * SPI mode 3 at 1 MHz, no chip select delay, and one 32-byte full-duplex transfer per frame
 * (the frame length table still sorts what comes in). Its GPIOs: reset 15, interrupt / debug
 * clock 11 (rising edge), ready / debug data 14.
 */
struct cc2544_variant {
	u32 mode;
	u32 cs_setup_us;
	bool whole_frame;	/* a REMOTE_FRAME-byte exchange, not sized by the first byte */
	bool reset_in_sleep;	/* in reset, its lines low, while the system sleeps and at shutdown */
	bool mask_irq_in_handler; /* level-like IRQ (ath79 handle_simple_irq): mask while thread runs */
};

static const struct cc2544_variant hub_variant = {
	.mode = SPI_MODE_0, .cs_setup_us = 20, .mask_irq_in_handler = true,
};
/* remote: the CC2544 needs time after chip select before its first byte, and between bytes to
 * load the next one. The stock 2.6.37 driver gave both by taking an interrupt per byte; 6.18
 * clocks the 32 bytes back to back, and the frames came late (4 to 11 bytes, first byte lost)
 * or with doubled bytes (11 11 ff b5 03 03 ...), so the long replies (0x11) and the Hub's
 * frames were lost */
static const struct cc2544_variant remote_variant = {
	.mode = SPI_MODE_3, .whole_frame = true, .reset_in_sleep = true,
};

/* remote only. The CC2544 cannot fetch the next frame from the Hub while its chip select is low,
 * so the time of an exchange limits the transfer speed. The frame goes out as one transfer; the
 * controller driver makes the pause between bytes (kernel6_remote/patches/0008). */
static unsigned int remote_hz = 4000000;	/* the CC2544's limit: every frame is damaged at 5 MHz */
module_param(remote_hz, uint, 0644);
MODULE_PARM_DESC(remote_hz, "remote: SPI clock (0: spi-max-frequency of the device tree)");
static unsigned int remote_gap_ns = 2500;	/* clean down to 800 */
module_param(remote_gap_ns, uint, 0644);
MODULE_PARM_DESC(remote_gap_ns, "remote: pause between two bytes");
/* A frame of ours goes slower: at 4 MHz the CC2544 slipped a bit in about one of 1000 key frames
 * (Harmony Elite), at 2 MHz in none of 3000. */
#define REMOTE_TX_HZ		2000000U
#define REMOTE_TX_GAP_NS	5000U
static unsigned int remote_wake_us = 200;
module_param(remote_wake_us, uint, 0644);
MODULE_PARM_DESC(remote_wake_us, "remote: longest wait for the CC2544 to wake after chip select");
static unsigned int remote_settle_us = 20;
module_param(remote_settle_us, uint, 0644);
MODULE_PARM_DESC(remote_settle_us, "remote: from the CC2544's wake signal to the first byte");

struct cc2544 {
	struct spi_device *spi;
	const struct cc2544_variant *var;
	struct gpio_desc *ready;
	struct mutex xfer_lock;		/* one transfer at a time */
	spinlock_t q_lock;
	wait_queue_head_t rx_wait;
	struct frame q[QUEUE_LEN];
	unsigned int q_head, q_tail;	/* q_head == q_tail: empty */
	unsigned long q_dropped;	/* frames dropped on a full ring */
	atomic_t users;
	struct miscdevice misc;
	struct gpio_desc *dc;		/* the interrupt line, read by the threaded handler */
	struct gpio_desc *reset;	/* active low */
	/* under xfer_lock; too big for the kernel stack */
	struct spi_transfer t[MAX_FRAME];
	u8 txb[MAX_FRAME];
	u8 rxb[MAX_FRAME];
};

/* frame length announced by the first byte the CC2544 sends (cc2544.ko) */
static int frame_len(u8 id)
{
	switch (id) {
	case 0x01: case 0x02: case 0x10: return 7;
	case 0x03: return 4;
	case 0x04: case 0x08: return 1;
	case 0x11: return 20;
	case 0x12: return 30;
	case 0x20: return 32;
	}
	return 0;
}

static void queue_frame(struct cc2544 *c, const u8 *data, int len)
{
	unsigned long flags;
	unsigned int next;
	unsigned long dropped = 0;

	spin_lock_irqsave(&c->q_lock, flags);
	next = (c->q_head + 1) % QUEUE_LEN;
	if (next == c->q_tail) {	/* full: drop the oldest */
		c->q_tail = (c->q_tail + 1) % QUEUE_LEN;
		dropped = ++c->q_dropped;
	}
	c->q[c->q_head].len = len;
	memcpy(c->q[c->q_head].data, data, len);
	c->q_head = next;
	spin_unlock_irqrestore(&c->q_lock, flags);
	if (dropped)
		dev_warn_ratelimited(&c->spi->dev, "rx ring full, oldest frame dropped (%lu total)\n",
				     dropped);
	wake_up_interruptible(&c->rx_wait);
}

/* Remote: one REMOTE_FRAME-byte exchange. Chip select interrupts the CC2544, which may sleep
 * (firmware 72.00, 0x297a): it takes its ready line high once its clock runs, loads its first byte
 * and takes the interrupt line low. With a frame to read that is the signal to start; without one
 * the ready line (low before) is, and the first byte follows it. */
static int remote_xfer(struct cc2544 *c, int n, bool tx)
{
	struct spi_controller *ctlr = c->spi->controller;
	struct spi_transfer *t = c->t;
	struct spi_message m;
	unsigned int us;
	bool frame;
	int ret;

	spi_bus_lock(ctlr);
	frame = gpiod_get_value_cansleep(c->dc);
	/* no bytes: chip select goes low and stays low */
	memset(t, 0, sizeof(*t));
	t->cs_change = 1;
	spi_message_init_with_transfers(&m, t, 1);
	ret = spi_sync_locked(c->spi, &m);
	if (ret)
		goto unlock;
	for (us = 0; us < remote_wake_us; us += 2) {
		if (frame ? !gpiod_get_value_cansleep(c->dc) : gpiod_get_value_cansleep(c->ready))
			break;
		udelay(2);
	}
	udelay(frame ? 2 : min(remote_settle_us, 1000U));

	memset(t, 0, sizeof(*t));
	t->tx_buf = c->txb;
	t->rx_buf = c->rxb;
	t->len = n;
	t->speed_hz = tx && remote_hz > REMOTE_TX_HZ ? REMOTE_TX_HZ : remote_hz;
	t->word_delay.value = tx ? REMOTE_TX_GAP_NS : min(remote_gap_ns, 10000U);
	t->word_delay.unit = SPI_DELAY_UNIT_NSECS;
	spi_message_init_with_transfers(&m, t, 1);
	ret = spi_sync_locked(c->spi, &m);
unlock:
	spi_bus_unlock(ctlr);
	return ret;
}

/* One frame exchange. tx may be NULL (read on interrupt). Returns the received frame length
 * (0: none) or a negative error. */
static int cc2544_xfer(struct cc2544 *c, const u8 *tx, int tx_len)
{
	struct spi_controller *ctlr = c->spi->controller;
	struct spi_transfer *t = c->t;
	u8 *txb = c->txb, *rxb = c->rxb;
	struct spi_message m;
	unsigned long end;
	int rx_len, n, i, ret;

	if (tx_len > MAX_FRAME)
		return -EINVAL;
	mutex_lock(&c->xfer_lock);
	/* a read on interrupt: a write that held the lock may have taken the frame out already */
	if (!tx && !gpiod_get_value_cansleep(c->dc)) {
		ret = 0;
		goto out;
	}
	memset(txb, 0, MAX_FRAME);
	if (tx)
		memcpy(txb, tx, tx_len);

	/* remote: the ready line says that the CC2544 has room for a frame of ours. It goes low on the
	 * CC2544's next 0.95 ms tick only, and a read (the zeros are no frame) has no use for it. */
	if (c->var->whole_frame && !tx)
		goto ready;
	end = jiffies + msecs_to_jiffies(READY_WAIT_MS);
	while (gpiod_get_value_cansleep(c->ready)) {
		if (time_after(jiffies, end)) {
			ret = -EIO;
			goto out;
		}
		if (c->var->whole_frame)
			usleep_range(20, 50);
		else
			usleep_range(500, 1000);
	}

ready:
	if (c->var->whole_frame) {
		n = max(tx_len, REMOTE_FRAME);
		ret = remote_xfer(c, n, tx);
		rx_len = ret ? 0 : frame_len(rxb[0]);
		if (!ret && !rx_len && rxb[0])
			dev_warn_ratelimited(&c->spi->dev, "frame length 0x%02x unknown\n", rxb[0]);
		goto done;
	}

	spi_bus_lock(ctlr);
	/* first byte: chip select stays low after it (cs_change on the last transfer) */
	memset(t, 0, sizeof(c->t));
	t[0].tx_buf = txb;
	t[0].rx_buf = rxb;
	t[0].len = 1;
	t[0].delay.value = 5;
	t[0].delay.unit = SPI_DELAY_UNIT_USECS;
	t[0].cs_change = 1;
	spi_message_init_with_transfers(&m, t, 1);
	ret = spi_sync_locked(c->spi, &m);
	if (ret)
		goto unlock;

	rx_len = frame_len(rxb[0]);
	if (!rx_len && rxb[0])
		dev_warn_ratelimited(&c->spi->dev, "frame length 0x%02x unknown\n", rxb[0]);
	n = max(rx_len, tx_len);
	if (n > 1) {
		memset(t, 0, sizeof(c->t));
		for (i = 1; i < n; i++) {
			t[i - 1].tx_buf = &txb[i];
			t[i - 1].rx_buf = &rxb[i];
			t[i - 1].len = 1;
			t[i - 1].delay.value = 5;
			t[i - 1].delay.unit = SPI_DELAY_UNIT_USECS;
		}
		spi_message_init_with_transfers(&m, t, n - 1);
		ret = spi_sync_locked(c->spi, &m);
	} else {
		/* nothing more: a zero-length message ends the chip select */
		memset(t, 0, sizeof(c->t));
		spi_message_init_with_transfers(&m, t, 1);
		ret = spi_sync_locked(c->spi, &m);
	}
unlock:
	spi_bus_unlock(ctlr);
done:
	if (!ret && rx_len && atomic_read(&c->users))
		queue_frame(c, rxb, rx_len);
	if (!ret)
		ret = rx_len;
out:
	mutex_unlock(&c->xfer_lock);
	return ret;
}

/* gpio-ath79 runs its interrupts with handle_simple_irq, which does not mask a level interrupt
 * while the thread runs (IRQF_ONESHOT masks only with handle_level_irq): the line, high until
 * the frame is read, fired thousands of times per frame, each counted as unhandled, and the
 * kernel disabled interrupt 14 ("nobody cared") within a minute of boot. The interrupt is
 * masked here and unmasked once the thread has read the frame.
 *
 * On the remote (gpio-davinci, IRQ_TYPE_EDGE_RISING) no mask is needed: an edge while the thread
 * runs makes the thread run once more. The fix there is the drain loop in the thread: after one
 * frame dc can stay high with the next frame behind it and no new rising edge, and a thread that
 * read only one frame left that frame until the next write. Keep the loop on both boards. */
static irqreturn_t cc2544_irq(int irq, void *data)
{
	struct cc2544 *c = data;

	if (c->var->mask_irq_in_handler)
		disable_irq_nosync(irq);
	return IRQ_WAKE_THREAD;
}

static irqreturn_t cc2544_irq_thread(int irq, void *data)
{
	struct cc2544 *c = data;
	int n, empty = 0, ret;

	for (n = 0; gpiod_get_value_cansleep(c->dc); n++) {
		if (n == DRAIN_MAX) {
			/* The level interrupt comes again once unmasked. An edge does not, with the line
			 * still high: a thread that stopped here left the frames of a fast transfer
			 * unread until the next write. The sleep lets the reader run. */
			if (c->var->mask_irq_in_handler)
				break;
			usleep_range(500, 1000);
			n = 0;
		}
		ret = cc2544_xfer(c, NULL, 0);
		if (ret < 0)
			break;
		/* a chip that hangs with the line high: the thread must end, disable_irq() and
		 * free_irq() (suspend, shutdown, remove) wait for it */
		empty = ret ? 0 : empty + 1;
		if (empty == DRAIN_MAX) {
			dev_warn_ratelimited(&c->spi->dev, "line high, %d reads without a frame\n", empty);
			break;
		}
	}
	if (c->var->mask_irq_in_handler)
		enable_irq(irq);
	return IRQ_HANDLED;
}

static struct cc2544 *to_cc(struct file *f)
{
	return container_of(f->private_data, struct cc2544, misc);
}

static int cc2544_open(struct inode *inode, struct file *f)
{
	atomic_inc(&to_cc(f)->users);
	return 0;
}

static int cc2544_release(struct inode *inode, struct file *f)
{
	atomic_dec(&to_cc(f)->users);
	return 0;
}

static ssize_t cc2544_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	struct cc2544 *c = to_cc(f);
	u8 buf[MAX_FRAME];
	int ret;

	if (len > MAX_FRAME)
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	ret = cc2544_xfer(c, buf, len);
	return ret < 0 ? ret : 0;
}

static ssize_t cc2544_read(struct file *f, char __user *ubuf, size_t len, loff_t *off)
{
	struct cc2544 *c = to_cc(f);
	struct frame fr;
	unsigned long flags;
	int ret;

	for (;;) {
		spin_lock_irqsave(&c->q_lock, flags);
		if (c->q_head != c->q_tail) {
			fr = c->q[c->q_tail];
			c->q_tail = (c->q_tail + 1) % QUEUE_LEN;
			spin_unlock_irqrestore(&c->q_lock, flags);
			break;
		}
		spin_unlock_irqrestore(&c->q_lock, flags);
		if (f->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(c->rx_wait, READ_ONCE(c->q_head) != READ_ONCE(c->q_tail));
		if (ret)
			return ret;
	}
	if (len > fr.len)
		len = fr.len;
	if (copy_to_user(ubuf, fr.data, len))
		return -EFAULT;
	return len;
}

static const struct file_operations cc2544_fops = {
	.owner		= THIS_MODULE,
	.open		= cc2544_open,
	.release	= cc2544_release,
	.read		= cc2544_read,
	.write		= cc2544_write,
	.llseek		= noop_llseek,
};

static int cc2544_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct cc2544 *c;
	int ret;

	c = devm_kzalloc(dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->spi = spi;
	c->var = of_device_get_match_data(dev) ?: &hub_variant;
	mutex_init(&c->xfer_lock);
	spin_lock_init(&c->q_lock);
	init_waitqueue_head(&c->rx_wait);

	c->ready = devm_gpiod_get(dev, "ready", GPIOD_IN);
	if (IS_ERR(c->ready))
		return dev_err_probe(dev, PTR_ERR(c->ready), "ready-gpios\n");
	/* out of reset now (the CSR8811 Bluetooth needs the line high as well) */
	c->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(c->reset))
		return dev_err_probe(dev, PTR_ERR(c->reset), "reset-gpios\n");
	/* the interrupt line: the threaded handler reads its level */
	c->dc = devm_gpiod_get(dev, "dc", GPIOD_ASIS);
	if (IS_ERR(c->dc))
		return dev_err_probe(dev, PTR_ERR(c->dc), "dc-gpios\n");
	spi->mode = c->var->mode;
	spi->bits_per_word = 8;
	spi->cs_setup.value = c->var->cs_setup_us;
	spi->cs_setup.unit = SPI_DELAY_UNIT_USECS;
	ret = spi_setup(spi);
	if (ret)
		return ret;
	if (!spi->irq)
		return dev_err_probe(dev, -EINVAL, "no interrupt\n");
	ret = request_threaded_irq(spi->irq, cc2544_irq, cc2544_irq_thread, 0, "cc2544", c);
	if (ret)
		return ret;

	c->misc.minor = MISC_DYNAMIC_MINOR;
	c->misc.name = "rfspi";
	c->misc.fops = &cc2544_fops;
	c->misc.mode = 0600;
	ret = misc_register(&c->misc);
	if (ret)
		goto err_irq;
	spi_set_drvdata(spi, c);
	dev_info(dev, "/dev/rfspi ready (irq %d)\n", spi->irq);
	return 0;

err_irq:
	free_irq(spi->irq, c);
	return ret;
}

static void cc2544_remove(struct spi_device *spi)
{
	struct cc2544 *c = spi_get_drvdata(spi);

	misc_deregister(&c->misc);
	free_irq(spi->irq, c);
}

/*
 * Remote only, as the stock cc2544_spi_suspend / _shutdown: the CC2544 in reset (no line driven
 * high into it) while it has no power (harmony_juniper_pm takes RF enable, GPIO 60, low for the
 * sleep), its interrupt off. Stock also drove the interrupt and ready lines low; they are inputs
 * here (gpiolib refuses an output on a line in use as an interrupt), so nothing drives them.
 * Resume as cc2544_spi_resume: out of reset. Not on the Hub: its reset line also resets the
 * Bluetooth chip.
 */
static void cc2544_hold_reset(struct cc2544 *c)
{
	disable_irq(c->spi->irq);
	mutex_lock(&c->xfer_lock);	/* no transfer runs into the reset */
	gpiod_set_value_cansleep(c->reset, 1);
	mutex_unlock(&c->xfer_lock);
}

static int cc2544_suspend(struct device *dev)
{
	struct cc2544 *c = dev_get_drvdata(dev);

	if (c->var->reset_in_sleep)
		cc2544_hold_reset(c);
	return 0;
}

static int cc2544_resume(struct device *dev)
{
	struct cc2544 *c = dev_get_drvdata(dev);

	if (!c->var->reset_in_sleep)
		return 0;
	gpiod_set_value_cansleep(c->reset, 0);
	enable_irq(c->spi->irq);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(cc2544_pm, cc2544_suspend, cc2544_resume);

static void cc2544_shutdown(struct spi_device *spi)
{
	struct cc2544 *c = spi_get_drvdata(spi);

	if (c && c->var->reset_in_sleep)
		cc2544_hold_reset(c);
}

static const struct of_device_id cc2544_of_match[] = {
	{ .compatible = "logitech,harmony-hub-cc2544", .data = &hub_variant },
	{ .compatible = "logitech,harmony-remote-cc2544", .data = &remote_variant },
	{}
};
MODULE_DEVICE_TABLE(of, cc2544_of_match);

static const struct spi_device_id cc2544_ids[] = {
	{ "harmony-hub-cc2544" },
	{ "harmony-remote-cc2544" },
	{}
};
MODULE_DEVICE_TABLE(spi, cc2544_ids);

static struct spi_driver cc2544_driver = {
	.probe		= cc2544_probe,
	.remove		= cc2544_remove,
	.shutdown	= cc2544_shutdown,
	.id_table	= cc2544_ids,
	.driver		= {
		.name = "harmony-cc2544",
		.of_match_table = cc2544_of_match,
		.pm = pm_sleep_ptr(&cc2544_pm),
	},
};
module_spi_driver(cc2544_driver);

MODULE_DESCRIPTION("Harmony Hub / remote CC2544 RF transceiver (/dev/rfspi, cc2544.ko interface)");
MODULE_LICENSE("GPL");
