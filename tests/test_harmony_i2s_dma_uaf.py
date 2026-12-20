#!/usr/bin/env python3
"""Host unit test for build/kernel6/drivers/harmony_i2s.c (issue #388).

Compiles harmony_i2s.c with minimal kernel stub headers and replays the
capture -> test -> capture -> test sequence to verify:
1. hi2s_release() clears r->started so I2S_FREQ never writes DMA_RESUME to
   MBOX_RX_CTRL/MBOX_TX_CTRL for a closed/freed ring (DMA use-after-free).
2. hi2s_ioctl() holds s->lock for register/ring operations and does not hold
   s->lock while sleeping in I2S_DRAIN.
"""

import os
import subprocess
import tempfile
import unittest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DRIVER_PATH = os.path.join(REPO_ROOT, "build", "kernel6", "drivers", "harmony_i2s.c")

STUB_HEADERS = {
    "linux/delay.h": "#pragma once\nvoid udelay(unsigned long us);\nvoid mdelay(unsigned long ms);\n",
    "linux/dma-mapping.h": (
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#include <stddef.h>\n"
        "typedef uint32_t dma_addr_t;\n"
        "#define DMA_BIT_MASK(n) (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1))\n"
        "struct device;\n"
        "int dma_set_mask_and_coherent(struct device *dev, uint64_t mask);\n"
        "void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *dma, int gfp);\n"
        "void dma_free_coherent(struct device *dev, size_t size, void *cpu, dma_addr_t dma);\n"
    ),
    "linux/fs.h": (
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#include <stddef.h>\n"
        "#include <sys/types.h>\n"
        "#define FMODE_READ  0x1\n"
        "#define FMODE_WRITE 0x2\n"
        "struct inode { int unused; };\n"
        "struct file { unsigned int f_mode; void *private_data; };\n"
        "struct file_operations {\n"
        "    void *owner;\n"
        "    int (*open)(struct inode *, struct file *);\n"
        "    int (*release)(struct inode *, struct file *);\n"
        "    ssize_t (*read)(struct file *, char *, size_t, loff_t *);\n"
        "    ssize_t (*write)(struct file *, const char *, size_t, loff_t *);\n"
        "    long (*unlocked_ioctl)(struct file *, unsigned int, unsigned long);\n"
        "    loff_t (*llseek)(struct file *, loff_t, int);\n"
        "};\n"
        "loff_t noop_llseek(struct file *, loff_t, int);\n"
    ),
    "linux/gpio/consumer.h": (
        "#pragma once\n"
        "#define GPIOD_OUT_LOW 0\n"
        "struct gpio_descs { int ndescs; void *desc; void *info; };\n"
        "struct gpio_descs *devm_gpiod_get_array(void *dev, const char *con_id, int flags);\n"
        "void gpiod_set_array_value(int n, void *desc, void *info, unsigned long *vals);\n"
    ),
    "linux/interrupt.h": (
        "#pragma once\n"
        "typedef int irqreturn_t;\n"
        "#define IRQ_NONE 0\n"
        "#define IRQ_HANDLED 1\n"
        "int devm_request_irq(void *dev, unsigned int irq, irqreturn_t (*h)(int, void *), unsigned long f, const char *name, void *data);\n"
    ),
    "linux/io.h": (
        "#pragma once\n"
        "#include <stdint.h>\n"
        "uint32_t readl(const volatile void *addr);\n"
        "void writel(uint32_t val, volatile void *addr);\n"
        "#define wmb() do {} while (0)\n"
        "#define rmb() do {} while (0)\n"
        "void *devm_ioremap(void *dev, uintptr_t start, size_t size);\n"
    ),
    "linux/miscdevice.h": (
        "#pragma once\n"
        "#define MISC_DYNAMIC_MINOR 255\n"
        "struct miscdevice {\n"
        "    int minor;\n"
        "    const char *name;\n"
        "    const struct file_operations *fops;\n"
        "    unsigned short mode;\n"
        "};\n"
        "int misc_register(struct miscdevice *m);\n"
        "void misc_deregister(struct miscdevice *m);\n"
    ),
    "linux/module.h": (
        "#pragma once\n"
        "#define THIS_MODULE NULL\n"
        "#define MODULE_DESCRIPTION(x)\n"
        "#define MODULE_LICENSE(x)\n"
        "#define MODULE_DEVICE_TABLE(t, n)\n"
    ),
    "linux/mutex.h": (
        "#pragma once\n"
        "struct mutex { int locked; };\n"
        "void mutex_init(struct mutex *m);\n"
        "void mutex_lock(struct mutex *m);\n"
        "void mutex_unlock(struct mutex *m);\n"
    ),
    "linux/of.h": (
        "#pragma once\n"
        "struct of_device_id { char compatible[64]; };\n"
    ),
    "linux/platform_device.h": (
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#include <stddef.h>\n"
        "#include <stdbool.h>\n"
        "#include <errno.h>\n"
        "#include <sys/ioctl.h>\n"
        "#define __iomem\n"
        "#define __user\n"
        "#define GFP_KERNEL 0\n"
        "#define HZ 100\n"
        "#define ERESTARTSYS 512\n"
        "#define ENOTSUPP 524\n"
        "#define BIT(nr) (1UL << (nr))\n"
        "#define READ_ONCE(x) (*(const volatile typeof(x) *)&(x))\n"
        "#define WRITE_ONCE(x, v) (*(volatile typeof(x) *)&(x) = (v))\n"
        "#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))\n"
        "#define min_t(type, a, b) ((type)(a) < (type)(b) ? (type)(a) : (type)(b))\n"
        "#define IORESOURCE_MEM 0x00000200\n"
        "typedef uint8_t u8;\n"
        "typedef uint32_t u32;\n"
        "typedef struct { int locked; } spinlock_t;\n"
        "#define spin_lock_init(l) do { (l)->locked = 0; } while (0)\n"
        "#define spin_lock_irqsave(l, f) do { (void)(f); (l)->locked = 1; } while (0)\n"
        "#define spin_unlock_irqrestore(l, f) do { (void)(f); (l)->locked = 0; } while (0)\n"
        "struct device { int dummy; };\n"
        "struct platform_device { struct device dev; void *drvdata; };\n"
        "struct device_driver { const char *name; const void *of_match_table; };\n"
        "struct platform_driver {\n"
        "    int (*probe)(struct platform_device *);\n"
        "    void (*remove)(struct platform_device *);\n"
        "    struct device_driver driver;\n"
        "};\n"
        "struct resource { uintptr_t start; uintptr_t end; };\n"
        "static inline size_t resource_size(const struct resource *r) { return r->end - r->start + 1; }\n"
        "void *devm_kzalloc(struct device *dev, size_t size, int gfp);\n"
        "void *devm_platform_ioremap_resource(struct platform_device *pdev, unsigned int idx);\n"
        "struct resource *platform_get_resource(struct platform_device *pdev, unsigned int type, unsigned int num);\n"
        "int platform_get_irq(struct platform_device *pdev, unsigned int num);\n"
        "static inline void platform_set_drvdata(struct platform_device *p, void *d) { p->drvdata = d; }\n"
        "static inline void *platform_get_drvdata(struct platform_device *p) { return p->drvdata; }\n"
        "#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)\n"
        "#define PTR_ERR(p) ((long)(intptr_t)(p))\n"
        "#define dev_err_probe(d, err, fmt, ...) (err)\n"
        "#define dev_info(d, fmt, ...) do {} while (0)\n"
        "#define module_platform_driver(d)\n"
    ),
    "linux/reset.h": (
        "#pragma once\n"
        "struct reset_control { int dummy; };\n"
        "struct reset_control *devm_reset_control_get_exclusive(void *dev, const char *id);\n"
        "void reset_control_assert(struct reset_control *r);\n"
        "void reset_control_deassert(struct reset_control *r);\n"
    ),
    "linux/uaccess.h": (
        "#pragma once\n"
        "#include <stddef.h>\n"
        "unsigned long copy_from_user(void *to, const void *from, unsigned long n);\n"
        "unsigned long copy_to_user(void *to, const void *from, unsigned long n);\n"
    ),
    "linux/wait.h": (
        "#pragma once\n"
        "typedef struct { int dummy; } wait_queue_head_t;\n"
        "#define init_waitqueue_head(q) do {} while (0)\n"
        "#define wake_up_interruptible(q) do {} while (0)\n"
        "extern int g_wait_hook(void);\n"
        "#define wait_event_interruptible(wq, cond) ((cond) ? 0 : (g_wait_hook(), 0))\n"
        "#define wait_event_interruptible_timeout(wq, cond, t) ((cond) ? 1 : g_wait_hook())\n"
    ),
}

HARNESS_C = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Include the real driver directly */
#include "harmony_i2s.c"

static uint8_t mbox_regs[0x100];
static uint8_t stereo_regs[0x100];
static uint32_t gpio_func1_reg;
static struct gpio_descs fake_gpios = { .ndescs = NR_PORTS };
static struct reset_control fake_rst;
static struct resource fake_res = { .start = 0x18040000, .end = 0x1804000f };
static struct miscdevice *reg_misc = NULL;
static struct hi2s *g_s = NULL;

static int rx_resume_while_closed = 0;
static int tx_resume_while_closed = 0;
static int int_enable_unlocked = 0;
static int drain_saw_lock_held = 0;
static int mutex_balance = 0;
static int wait_ret = 1;
static uint32_t last_tx_ctrl = 0;

void udelay(unsigned long us) { (void)us; }
void mdelay(unsigned long ms) { (void)ms; }

int dma_set_mask_and_coherent(struct device *dev, uint64_t mask) { (void)dev; (void)mask; return 0; }

void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *dma, int gfp) {
    (void)dev; (void)gfp;
    void *p = calloc(1, size);
    *dma = (dma_addr_t)(uintptr_t)p;
    return p;
}

void dma_free_coherent(struct device *dev, size_t size, void *cpu, dma_addr_t dma) {
    (void)dev; (void)size; (void)dma;
    free(cpu);
}

loff_t noop_llseek(struct file *f, loff_t o, int w) { (void)f; (void)o; (void)w; return 0; }
struct gpio_descs *devm_gpiod_get_array(void *dev, const char *con_id, int flags) {
    (void)dev; (void)con_id; (void)flags;
    return &fake_gpios;
}
void gpiod_set_array_value(int n, void *desc, void *info, unsigned long *vals) {
    (void)n; (void)desc; (void)info; (void)vals;
}
int devm_request_irq(void *dev, unsigned int irq, irqreturn_t (*h)(int, void *), unsigned long f, const char *name, void *data) {
    (void)dev; (void)irq; (void)h; (void)f; (void)name; (void)data;
    return 0;
}

uint32_t readl(const volatile void *addr) {
    return *(const volatile uint32_t *)addr;
}

void writel(uint32_t val, volatile void *addr) {
    if (g_s) {
        if (addr == g_s->mbox + MBOX_INT_STATUS) {
            *(volatile uint32_t *)addr &= ~val;
            return;
        }
        if (addr == g_s->mbox + MBOX_INT_ENABLE && !g_s->irq_lock.locked) {
            int_enable_unlocked++;
        }
        if (addr == g_s->mbox + MBOX_RX_CTRL && val == DMA_RESUME && (!g_s->rx.open || !g_s->rx.started)) {
            rx_resume_while_closed++;
        }
        if (addr == g_s->mbox + MBOX_TX_CTRL) {
            if (val == DMA_RESUME && (!g_s->tx.open || !g_s->tx.started)) {
                tx_resume_while_closed++;
            }
            last_tx_ctrl = val;
        }
    }
    *(volatile uint32_t *)addr = val;
}

void *devm_ioremap(void *dev, uintptr_t start, size_t size) {
    (void)dev; (void)start; (void)size;
    return &gpio_func1_reg;
}

int misc_register(struct miscdevice *m) { reg_misc = m; return 0; }
void misc_deregister(struct miscdevice *m) { (void)m; reg_misc = NULL; }

void mutex_init(struct mutex *m) { m->locked = 0; }
void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = 1; mutex_balance++; }
void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = 0; mutex_balance--; }

void *devm_kzalloc(struct device *dev, size_t size, int gfp) { (void)dev; (void)gfp; return calloc(1, size); }
void *devm_platform_ioremap_resource(struct platform_device *pdev, unsigned int idx) {
    (void)pdev;
    return idx == 0 ? (void *)mbox_regs : (void *)stereo_regs;
}
struct resource *platform_get_resource(struct platform_device *pdev, unsigned int type, unsigned int num) {
    (void)pdev; (void)type; (void)num;
    return &fake_res;
}
int platform_get_irq(struct platform_device *pdev, unsigned int num) { (void)pdev; (void)num; return 1; }
struct reset_control *devm_reset_control_get_exclusive(void *dev, const char *id) { (void)dev; (void)id; return &fake_rst; }
void reset_control_assert(struct reset_control *r) { (void)r; }
void reset_control_deassert(struct reset_control *r) { (void)r; }

unsigned long copy_from_user(void *to, const void *from, unsigned long n) { memcpy(to, from, n); return 0; }
unsigned long copy_to_user(void *to, const void *from, unsigned long n) { memcpy(to, from, n); return 0; }

int g_wait_hook(void) {
    if (g_s && g_s->lock.locked) {
        drain_saw_lock_held++;
    }
    if (wait_ret <= 0) {
        return wait_ret;
    }
    /* Mark all TX descriptors idle so I2S_DRAIN completes */
    if (g_s && g_s->tx.desc) {
        for (int i = 0; i < g_s->tx.n; i++) {
            g_s->tx.desc[i].ctrl &= ~DESC_OWN;
        }
    }
    /* Mark next RX descriptor ready so hi2s_read completes */
    if (g_s && g_s->rx.desc) {
        g_s->rx.desc[g_s->rx.head].ctrl &= ~DESC_OWN;
    }
    return 1;
}

static void run_rx_capture(void) {
    struct inode ino = {0};
    struct file rx = { .f_mode = FMODE_READ, .private_data = reg_misc };
    uint8_t buf[BUF_SIZE];
    assert(hi2s_open(&ino, &rx) == 0);
    assert(hi2s_ioctl(&rx, I2S_DSIZE, 16) == 0);
    assert(hi2s_ioctl(&rx, I2S_MODE, 2) == 0);
    assert(hi2s_ioctl(&rx, I2S_VOLUME, 15) == 0);
    assert(hi2s_ioctl(&rx, I2S_FREQ, 0x00258000) == 0);
    assert(hi2s_ioctl(&rx, I2S_START, 0) == 0);
    assert(hi2s_read(&rx, (char *)buf, sizeof(buf), NULL) == BUF_SIZE);
    assert(g_s->rx.started == true);
    assert(hi2s_release(&ino, &rx) == 0);
    assert(g_s->rx.open == false);
    assert(g_s->rx.started == false);
}

static void run_tx_test(struct file *tx, uint32_t freq_div) {
    uint8_t buf[BUF_SIZE] = {0};
    assert(hi2s_ioctl(tx, I2S_FREQ, freq_div) == 0);
    assert(hi2s_write(tx, (const char *)buf, sizeof(buf), NULL) == BUF_SIZE);
    assert(hi2s_ioctl(tx, I2S_START, (1U << 16)) == 0);
    assert(hi2s_ioctl(tx, I2S_DRAIN, 0) == 0);
}

int main(void) {
    struct platform_device pdev = {0};
    assert(hi2s_probe(&pdev) == 0);
    g_s = (struct hi2s *)platform_get_drvdata(&pdev);
    assert(g_s != NULL && reg_misc != NULL);

    /* Step 1: Capture 1 */
    run_rx_capture();

    /* Step 2: Test 1 (keeps tx fd open, like ir_i2s_blast_locked) */
    struct inode ino = {0};
    struct file tx = { .f_mode = FMODE_WRITE, .private_data = reg_misc };
    assert(hi2s_open(&ino, &tx) == 0);
    run_tx_test(&tx, 0x00028000);

    /* Step 3: Capture 2 */
    run_rx_capture();

    /* Step 4: Test 2 */
    run_tx_test(&tx, 0x00028000);

    /* Also close TX and verify I2S_FREQ does not resume closed TX */
    assert(hi2s_release(&ino, &tx) == 0);
    assert(g_s->tx.started == false);
    run_rx_capture();

    /* Reopen RX and fire hi2s_irq with INT_RX before the first read: must not DMA_RESUME */
    struct file rx2 = { .f_mode = FMODE_READ, .private_data = reg_misc };
    assert(hi2s_open(&ino, &rx2) == 0);
    *(uint32_t *)(mbox_regs + MBOX_INT_STATUS) = INT_RX;
    hi2s_irq(1, g_s);
    assert(hi2s_release(&ino, &rx2) == 0);

    /* Reopen TX, write without I2S_START, and fire hi2s_irq with INT_TX: must not DMA_RESUME */
    struct file tx2 = { .f_mode = FMODE_WRITE, .private_data = reg_misc };
    uint8_t tx_buf[BUF_SIZE] = {0};
    assert(hi2s_open(&ino, &tx2) == 0);
    assert(hi2s_write(&tx2, (const char *)tx_buf, sizeof(tx_buf), NULL) == BUF_SIZE);
    *(uint32_t *)(mbox_regs + MBOX_INT_STATUS) = INT_TX;
    hi2s_irq(1, g_s);
    assert(hi2s_release(&ino, &tx2) == 0);

    /* Concurrent RX and TX: MBOX_INT_ENABLE preserves both bits under irq_lock in both directions;
     * multi-descriptor write sets DESC_OWN on every chunk and DESC_EOM only on the last;
     * first I2S_START writes DMA_START, second writes DMA_RESUME;
     * I2S_DRAIN propagates timeout (-ETIMEDOUT) and signal (-ERESTARTSYS). */
    struct file rx3 = { .f_mode = FMODE_READ, .private_data = reg_misc };
    struct file tx3 = { .f_mode = FMODE_WRITE, .private_data = reg_misc };
    uint8_t multi_buf[BUF_SIZE * 3] = {0};
    uint8_t rx_buf[BUF_SIZE];
    assert(hi2s_open(&ino, &rx3) == 0);
    assert(hi2s_open(&ino, &tx3) == 0);
    assert(hi2s_ioctl(&rx3, I2S_FREQ, 0x00258000) == 0);
    assert(hi2s_read(&rx3, (char *)rx_buf, sizeof(rx_buf), NULL) == BUF_SIZE);
    int head0 = g_s->tx.head;
    assert(hi2s_write(&tx3, (const char *)multi_buf, sizeof(multi_buf), NULL) == sizeof(multi_buf));
    assert((readl(g_s->mbox + MBOX_INT_ENABLE) & (INT_TX | INT_RX)) == (INT_TX | INT_RX));
    /* Clear RX descriptor OWN and verify hi2s_read() preserves INT_TX in MBOX_INT_ENABLE */
    g_s->rx.desc[g_s->rx.head].ctrl &= ~DESC_OWN;
    assert(hi2s_read(&rx3, (char *)rx_buf, sizeof(rx_buf), NULL) == BUF_SIZE);
    assert((readl(g_s->mbox + MBOX_INT_ENABLE) & (INT_TX | INT_RX)) == (INT_TX | INT_RX));
    assert((g_s->tx.desc[head0].ctrl & (DESC_OWN | DESC_EOM)) == DESC_OWN);
    assert((g_s->tx.desc[(head0 + 1) % g_s->tx.n].ctrl & (DESC_OWN | DESC_EOM)) == DESC_OWN);
    assert((g_s->tx.desc[(head0 + 2) % g_s->tx.n].ctrl & (DESC_OWN | DESC_EOM)) == (DESC_OWN | DESC_EOM));

    last_tx_ctrl = 0;
    assert(hi2s_ioctl(&tx3, I2S_START, (1U << 16)) == 0);
    assert(last_tx_ctrl == DMA_START);
    wait_ret = 0;
    assert(hi2s_ioctl(&tx3, I2S_DRAIN, 0) == -ETIMEDOUT);
    wait_ret = -ERESTARTSYS;
    assert(hi2s_ioctl(&tx3, I2S_DRAIN, 0) == -ERESTARTSYS);
    wait_ret = 1;
    assert(hi2s_ioctl(&tx3, I2S_DRAIN, 0) == 0);

    assert(hi2s_write(&tx3, (const char *)multi_buf, sizeof(multi_buf), NULL) == sizeof(multi_buf));
    last_tx_ctrl = 0;
    assert(hi2s_ioctl(&tx3, I2S_START, (1U << 16)) == 0);
    assert(last_tx_ctrl == DMA_RESUME);
    assert(hi2s_ioctl(&tx3, I2S_DRAIN, 0) == 0);
    assert(hi2s_release(&ino, &tx3) == 0);
    assert(hi2s_release(&ino, &rx3) == 0);

    assert(int_enable_unlocked == 0);
    assert(rx_resume_while_closed == 0);
    assert(tx_resume_while_closed == 0);
    assert(drain_saw_lock_held == 0);
    assert(mutex_balance == 0);

    hi2s_remove(&pdev);
    free(g_s);
    printf("OK: harmony_i2s DMA lifecycle & locking verified\n");
    return 0;
}
'''


class HarmonyI2sDmaUafTests(unittest.TestCase):
    def test_capture_test_capture_test_does_not_resume_freed_rx(self):
        with tempfile.TemporaryDirectory() as td:
            inc = os.path.join(td, "inc")
            os.makedirs(os.path.join(inc, "linux", "gpio"), exist_ok=True)
            for rel, content in STUB_HEADERS.items():
                with open(os.path.join(inc, rel), "w", encoding="utf-8") as f:
                    f.write(content)
            harness = os.path.join(td, "test_harness.c")
            with open(harness, "w", encoding="utf-8") as f:
                f.write(HARNESS_C)
            exe = os.path.join(td, "test_harness")
            driver_dir = os.path.dirname(DRIVER_PATH)
            cmd = [
                "gcc", "-Wall", "-O2",
                "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-unused-variable",
                "-I", inc, "-I", driver_dir,
                harness, "-o", exe,
            ]
            c_res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(c_res.returncode, 0, msg=f"gcc failed:\n{c_res.stderr}")
            r_res = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r_res.returncode, 0, msg=f"test failed:\n{r_res.stdout}\n{r_res.stderr}")


if __name__ == "__main__":
    unittest.main()
