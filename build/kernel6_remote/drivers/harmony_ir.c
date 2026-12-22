// SPDX-License-Identifier: GPL-2.0
/*
 * IR transmitter of the Harmony Elite remote: McBSP0 shifts a bit pattern out of its DX pin
 * (the IR LED), fed by EDMA. Port of the stock 2.6.37 "ir" platform driver and the parts of the
 * TI McBSP library it used (read back from the stock kernel image), with its interface:
 *
 *   /dev/ir  write()      queues a buffer of the pattern, 32-bit words sent most significant bit
 *                         first (bytes in order: each word is byte-swapped for the shifter, as
 *                         stock), zero padded to a whole word; clears the repeat flag
 *            IR_SET_FREQ  _IOW('N', 0x20, int): word rate in Hz, the bit clock is 32 times it
 *            IR_START     _IOW('N', 0x21, int): send the queued buffers; argument != 0 repeats
 *                         the last one until the next write()
 *            IR_WAIT      _IOW('N', 0x22, int): wait until the transmission has ended
 *
 * McBSP set up as stock: internal clock and frame (PCR 0xf00), one 32-bit word per frame
 * (XCR/RCR 0x00a000a0), frame period 32 bits, bit clock = functional clock / (CLKGDV + 1).
 * Stock linked the EDMA slots, so buffers followed without a gap. Here IR_START joins the
 * queued buffers into one dmaengine transfer (issue #786): a transfer started from the completion
 * of the one before can miss the McBSP's transmit event (the EDMA clears the channel's pending
 * event when it starts it), and the McBSP then sends its last word on and on. A buffer written
 * while sending, and a repeat, are still transfers of their own; in that gap the McBSP sends its
 * last word again: patterns should end in silence (zero bits), as IR frames do.
 *
 * Each transfer is watched: when it has not completed well after its length at the word rate,
 * the DMA is stopped, the McBSP reset and IR_WAIT returns, so a lost event cannot leave the IR
 * LED sending until a restart.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#define DXR		0x04
#define SPCR		0x08
#define RCR		0x0c
#define XCR		0x10
#define SRGR		0x14
#define MCR		0x18
#define PCR		0x24
#define WFIFOCTL	0x810
#define RFIFOCTL	0x818

#define SPCR_RRST	BIT(0)
#define SPCR_DLB	BIT(15)
#define SPCR_XRST	BIT(16)
#define SPCR_XEMPTY	BIT(18)		/* 0: transmit shift register empty */
#define SPCR_GRST	BIT(22)
#define SPCR_FRST	BIT(23)

#define WORD_BITS	32
#define XCR_32BIT	0x00a000a0	/* single phase, one 32-bit word per frame */

#define IR_SET_FREQ	_IOW('N', 0x20, int)
#define IR_START	_IOW('N', 0x21, int)
#define IR_WAIT		_IOW('N', 0x22, int)

struct ir_buf {
	struct list_head node;
	void *cpu;
	dma_addr_t dma;
	size_t len;
};

struct harmony_ir {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	struct dma_chan *chan;
	struct miscdevice misc;
	struct mutex lock;		/* ioctls and writes */
	spinlock_t qlock;		/* queued, sent, repeat, busy */
	struct list_head queued;	/* written, not yet given to the DMA */
	struct list_head sent;		/* given to the DMA, in order */
	struct list_head done;		/* sent, to be freed (may sleep: not in the DMA callback) */
	struct work_struct free_work;
	bool repeat, busy;
	wait_queue_head_t idle;
	struct work_struct stop_work;
	struct delayed_work stall_work;	/* the transfer at the head of sent did not complete */
	unsigned long clk_hz;		/* functional clock (clk_get_rate() may sleep) */
};

static void mcbsp_rmw(struct harmony_ir *ir, u32 clear, u32 set)
{
	writel((readl(ir->base + SPCR) & ~clear) | set, ir->base + SPCR);
}

static void free_buf(struct harmony_ir *ir, struct ir_buf *b)
{
	dma_free_coherent(ir->dev, b->len, b->cpu, b->dma);
	kfree(b);
}

static void ir_dma_done(void *data);

/* How long a transfer of len bytes may take at the current word rate, with a margin */
static unsigned long xfer_timeout(struct harmony_ir *ir, size_t len)
{
	u32 div = readl(ir->base + SRGR) & 0xff;
	unsigned long word_hz = ir->clk_hz / (WORD_BITS * (div + 1));
	u64 ms = div64_u64((u64)(len / 4) * 1000, word_hz ? word_hz : 1);

	return msecs_to_jiffies(ms + ms / 4 + 500);
}

/* qlock held: watch the transfer the DMA is on now */
static void arm_stall(struct harmony_ir *ir)
{
	struct ir_buf *b = list_first_entry_or_null(&ir->sent, struct ir_buf, node);

	if (b)
		mod_delayed_work(system_wq, &ir->stall_work, xfer_timeout(ir, b->len));
}

/* qlock held */
static int submit(struct harmony_ir *ir, struct ir_buf *b)
{
	struct dma_async_tx_descriptor *d;

	d = dmaengine_prep_slave_single(ir->chan, b->dma, b->len, DMA_MEM_TO_DEV,
					DMA_PREP_INTERRUPT | DMA_CTRL_ACK);
	if (!d)
		return -ENOMEM;
	d->callback = ir_dma_done;
	d->callback_param = ir;
	list_add_tail(&b->node, &ir->sent);
	dmaengine_submit(d);
	dma_async_issue_pending(ir->chan);
	return 0;
}

/* qlock held: everything written goes to the DMA */
static void submit_queued(struct harmony_ir *ir)
{
	struct ir_buf *b, *n;

	list_for_each_entry_safe(b, n, &ir->queued, node) {
		list_del(&b->node);
		if (submit(ir, b)) {
			dev_err(ir->dev, "no DMA descriptor\n");
			list_add_tail(&b->node, &ir->done);
			schedule_work(&ir->free_work);
		}
	}
}

/* one buffer sent (dmaengine callback, atomic) */
static void ir_dma_done(void *data)
{
	struct harmony_ir *ir = data;
	struct ir_buf *b;
	unsigned long flags;
	bool stop = false;

	spin_lock_irqsave(&ir->qlock, flags);
	b = list_first_entry_or_null(&ir->sent, struct ir_buf, node);
	if (b) {
		list_del(&b->node);
		if (list_empty(&ir->sent) && list_empty(&ir->queued) && ir->repeat) {
			if (submit(ir, b))	/* send the last one again */
				stop = true;
			b = NULL;
		} else if (list_empty(&ir->sent)) {
			stop = true;
		}
	}
	if (b)
		list_add_tail(&b->node, &ir->done);
	if (stop)
		cancel_delayed_work(&ir->stall_work);
	else
		arm_stall(ir);
	spin_unlock_irqrestore(&ir->qlock, flags);
	if (b)
		schedule_work(&ir->free_work);
	if (stop)
		schedule_work(&ir->stop_work);
}

/* stock ir_dmafree_work */
static void ir_free_work(struct work_struct *w)
{
	struct harmony_ir *ir = container_of(w, struct harmony_ir, free_work);
	struct ir_buf *b, *n;
	LIST_HEAD(list);

	spin_lock_irq(&ir->qlock);
	list_splice_init(&ir->done, &list);
	spin_unlock_irq(&ir->qlock);
	list_for_each_entry_safe(b, n, &list, node)
		free_buf(ir, b);
}

/* stock davinci_mcbsp_stop_tx and the end of ir_mcbsp_dma_tx_cb */
static void ir_stop_work(struct work_struct *w)
{
	struct harmony_ir *ir = container_of(w, struct harmony_ir, stop_work);
	u32 v;

	if (readl_poll_timeout(ir->base + SPCR, v, !(v & SPCR_XEMPTY), 10, 100000))
		dev_warn(ir->dev, "transmitter did not empty\n");
	mcbsp_rmw(ir, SPCR_FRST, 0);
	mcbsp_rmw(ir, SPCR_XRST, 0);
	mcbsp_rmw(ir, SPCR_GRST, 0);
	spin_lock_irq(&ir->qlock);
	ir->busy = false;
	spin_unlock_irq(&ir->qlock);
	wake_up_all(&ir->idle);
}

/* A transfer did not complete in time (a lost DMA event): stop sending, end IR_WAIT */
static void ir_stall_work(struct work_struct *w)
{
	struct harmony_ir *ir = container_of(to_delayed_work(w), struct harmony_ir, stall_work);

	mutex_lock(&ir->lock);
	if (!READ_ONCE(ir->busy)) {
		mutex_unlock(&ir->lock);
		return;
	}
	dev_warn(ir->dev, "transfer did not complete: transmission stopped\n");
	dmaengine_terminate_sync(ir->chan);
	cancel_work_sync(&ir->stop_work);
	cancel_delayed_work(&ir->stall_work);	/* a callback before the terminate may have armed it */
	mcbsp_rmw(ir, SPCR_FRST, 0);
	mcbsp_rmw(ir, SPCR_XRST, 0);
	mcbsp_rmw(ir, SPCR_GRST, 0);
	spin_lock_irq(&ir->qlock);
	list_splice_tail_init(&ir->sent, &ir->done);
	ir->repeat = false;
	ir->busy = false;
	spin_unlock_irq(&ir->qlock);
	schedule_work(&ir->free_work);
	wake_up_all(&ir->idle);
	mutex_unlock(&ir->lock);
}

static ssize_t ir_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	struct harmony_ir *ir = container_of(f->private_data, struct harmony_ir, misc);
	struct ir_buf *b;
	u32 *w;
	size_t i;

	if (!len || len > SZ_1M)
		return -EINVAL;
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->len = ALIGN(len, 4);
	b->cpu = dma_alloc_coherent(ir->dev, b->len, &b->dma, GFP_KERNEL);
	if (!b->cpu) {
		kfree(b);
		return -ENOMEM;
	}
	memset(b->cpu + len, 0, b->len - len);
	if (copy_from_user(b->cpu, ubuf, len)) {
		free_buf(ir, b);
		return -EFAULT;
	}
	for (w = b->cpu, i = 0; i < b->len / 4; i++)
		w[i] = swab32(w[i]);

	spin_lock_irq(&ir->qlock);
	list_add_tail(&b->node, &ir->queued);
	ir->repeat = false;
	if (ir->busy)
		submit_queued(ir);
	spin_unlock_irq(&ir->qlock);
	return len;
}

/* stock davinci_mcbsp_config_clock: bit clock = word rate * 32 */
static int ir_set_freq(struct harmony_ir *ir, unsigned long word_hz)
{
	unsigned long div;

	if (!word_hz)
		return -EINVAL;
	div = clk_get_rate(ir->clk) / (WORD_BITS * word_hz);
	div = div ? div - 1 : 0;
	if (div > 255) {
		dev_warn(ir->dev, "clock divider overflow, rate %lu, freq %lu\n",
			 clk_get_rate(ir->clk), word_hz);
		div = 255;
	}
	/* CLKSM + FSGM: internal clock, frame per word; FPER 31, FWID 0 */
	writel((readl(ir->base + SRGR) & 0xc0000000) | 0x30000000 | (WORD_BITS - 1) << 16 | div,
	       ir->base + SRGR);
	return 0;
}

/* ir->lock held, not busy: the queued buffers become one, so they go out as one transfer. When
 * no memory is free for it, they stay as they are. */
static void join_queued(struct harmony_ir *ir)
{
	struct ir_buf *b, *n, *all;
	LIST_HEAD(list);
	size_t total = 0;
	int count = 0;

	spin_lock_irq(&ir->qlock);
	list_splice_init(&ir->queued, &list);
	spin_unlock_irq(&ir->qlock);
	list_for_each_entry(b, &list, node) {
		total += b->len;
		count++;
	}
	if (count > 1) {
		all = kzalloc(sizeof(*all), GFP_KERNEL);
		if (all) {
			all->len = total;
			all->cpu = dma_alloc_coherent(ir->dev, total, &all->dma, GFP_KERNEL);
			if (!all->cpu) {
				kfree(all);
				all = NULL;
			}
		}
		if (all) {
			total = 0;
			list_for_each_entry_safe(b, n, &list, node) {
				memcpy(all->cpu + total, b->cpu, b->len);	/* already swapped */
				total += b->len;
				list_del(&b->node);
				free_buf(ir, b);
			}
			list_add(&all->node, &list);
		} else {
			dev_warn(ir->dev, "no memory to join %d buffers: sent one by one\n", count);
		}
	}
	/* before anything written meanwhile */
	spin_lock_irq(&ir->qlock);
	list_splice(&list, &ir->queued);
	spin_unlock_irq(&ir->qlock);
}

static int ir_start(struct harmony_ir *ir, bool repeat)
{
	spin_lock_irq(&ir->qlock);
	if (ir->busy || list_empty(&ir->queued)) {
		int ret = ir->busy ? -EBUSY : -ENODATA;

		spin_unlock_irq(&ir->qlock);
		return ret;
	}
	spin_unlock_irq(&ir->qlock);

	join_queued(ir);

	spin_lock_irq(&ir->qlock);
	ir->busy = true;
	ir->repeat = repeat;
	spin_unlock_irq(&ir->qlock);

	/* stock davinci_mcbsp_start_tx: sample rate generator on, transmitter reset pulsed */
	usleep_range(2500, 3000);
	mcbsp_rmw(ir, 0, SPCR_GRST);
	usleep_range(2500, 3000);
	mcbsp_rmw(ir, 0, SPCR_XRST);
	usleep_range(2500, 3000);
	mcbsp_rmw(ir, SPCR_XRST, 0);
	usleep_range(2500, 3000);

	spin_lock_irq(&ir->qlock);
	submit_queued(ir);
	arm_stall(ir);
	spin_unlock_irq(&ir->qlock);

	/* out of reset: the first DMA event, then frame sync */
	mcbsp_rmw(ir, SPCR_DLB, SPCR_XRST);
	usleep_range(2500, 3000);
	mcbsp_rmw(ir, 0, SPCR_FRST);
	msleep(25);
	return 0;
}

static long ir_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct harmony_ir *ir = container_of(f->private_data, struct harmony_ir, misc);
	int ret;

	switch (cmd) {
	case IR_SET_FREQ:
		mutex_lock(&ir->lock);
		ret = READ_ONCE(ir->busy) ? -EBUSY : ir_set_freq(ir, arg);
		mutex_unlock(&ir->lock);
		return ret;
	case IR_START:
		mutex_lock(&ir->lock);
		ret = ir_start(ir, arg != 0);
		mutex_unlock(&ir->lock);
		return ret;
	case IR_WAIT:
		return wait_event_interruptible(ir->idle, !READ_ONCE(ir->busy));
	}
	return -ENOTTY;
}

static const struct file_operations ir_fops = {
	.owner = THIS_MODULE,
	.write = ir_write,
	.unlocked_ioctl = ir_ioctl,
	.llseek = noop_llseek,
};

static int harmony_ir_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct dma_slave_config cfg = {
		.direction = DMA_MEM_TO_DEV,
		.dst_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES,
		.dst_maxburst = 1,
	};
	struct harmony_ir *ir;
	struct resource *res;
	int ret;

	ir = devm_kzalloc(dev, sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;
	ir->dev = dev;
	mutex_init(&ir->lock);
	spin_lock_init(&ir->qlock);
	INIT_LIST_HEAD(&ir->queued);
	INIT_LIST_HEAD(&ir->sent);
	INIT_LIST_HEAD(&ir->done);
	INIT_WORK(&ir->free_work, ir_free_work);
	init_waitqueue_head(&ir->idle);
	INIT_WORK(&ir->stop_work, ir_stop_work);
	INIT_DELAYED_WORK(&ir->stall_work, ir_stall_work);

	ir->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(ir->base))
		return PTR_ERR(ir->base);
	ir->clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(ir->clk))
		return dev_err_probe(dev, PTR_ERR(ir->clk), "clock\n");
	ir->clk_hz = clk_get_rate(ir->clk);
	ir->chan = dma_request_chan(dev, "tx");
	if (IS_ERR(ir->chan))
		return dev_err_probe(dev, PTR_ERR(ir->chan), "DMA channel\n");
	cfg.dst_addr = res->start + DXR;
	ret = dmaengine_slave_config(ir->chan, &cfg);
	if (ret)
		goto err_dma;

	/* stock ir_probe: McBSP0 in reset, internal clocks, one 32-bit word per frame, FIFO off */
	mcbsp_rmw(ir, SPCR_FRST | SPCR_GRST | SPCR_XRST | SPCR_RRST, 0);
	writel(0xf00, ir->base + PCR);
	writel(XCR_32BIT, ir->base + XCR);
	writel(XCR_32BIT, ir->base + RCR);
	mcbsp_rmw(ir, 0x00300030, 0);	/* RJUST, XINTM 0 */
	writel(0, ir->base + MCR);
	writel(1, ir->base + WFIFOCTL);
	writel(0, ir->base + RFIFOCTL);

	ir->misc.minor = MISC_DYNAMIC_MINOR;
	ir->misc.name = "ir";
	ir->misc.fops = &ir_fops;
	ir->misc.parent = dev;
	ret = misc_register(&ir->misc);
	if (ret)
		goto err_dma;
	platform_set_drvdata(pdev, ir);
	dev_info(dev, "/dev/ir on McBSP0, %lu Hz\n", clk_get_rate(ir->clk));
	return 0;

err_dma:
	dma_release_channel(ir->chan);
	return ret;
}

static void harmony_ir_remove(struct platform_device *pdev)
{
	struct harmony_ir *ir = platform_get_drvdata(pdev);
	struct ir_buf *b, *n;

	misc_deregister(&ir->misc);
	cancel_delayed_work_sync(&ir->stall_work);
	dmaengine_terminate_sync(ir->chan);
	cancel_work_sync(&ir->stop_work);
	cancel_work_sync(&ir->free_work);
	mcbsp_rmw(ir, SPCR_FRST | SPCR_GRST | SPCR_XRST, 0);
	list_splice_init(&ir->sent, &ir->queued);
	list_splice_init(&ir->done, &ir->queued);
	list_for_each_entry_safe(b, n, &ir->queued, node)
		free_buf(ir, b);
	dma_release_channel(ir->chan);
}

static const struct of_device_id harmony_ir_of_match[] = {
	{ .compatible = "logitech,harmony-ir" },
	{}
};
MODULE_DEVICE_TABLE(of, harmony_ir_of_match);

static struct platform_driver harmony_ir_driver = {
	.probe = harmony_ir_probe,
	.remove = harmony_ir_remove,
	.driver = {
		.name = "harmony-ir",
		.of_match_table = harmony_ir_of_match,
	},
};
module_platform_driver(harmony_ir_driver);

MODULE_DESCRIPTION("Harmony remote IR transmitter (McBSP0)");
MODULE_LICENSE("GPL");
