// SPDX-License-Identifier: GPL-2.0
/*
 * SNN Kernel Driver - Xilinx KV260 Spiking Neural Network Accelerator
 *
 * Drives the snn_top_hls IP core via AXI4-Lite at 0xA0000000.
 * Provides /dev/snn char device with register R/W, control, and interrupt.
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/interrupt.h>
#include <linux/cdev.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/poll.h>
#include <linux/mm.h>

#include "snn_driver.h"

#define DRIVER_NAME     "snn"
#define DRIVER_VERSION  "1.0"

/* ========================================================================
 * Device private data
 * ======================================================================== */

struct snn_dev {
    struct device      *dev;
    void __iomem       *base;           /* mmap'd AXI4-Lite base */
    phys_addr_t         phys_base;      /* physical base address */
    resource_size_t     map_size;       /* mapped region size */

    int                 irq;
    bool                irq_registered;

    struct cdev         cdev;
    dev_t               devno;
    struct class        *cls;
    struct device       *cdevice;

    wait_queue_head_t   done_wait;      /* wait for ap_done interrupt */
    atomic_t            done_flag;

    spinlock_t          lock;
};

static struct snn_dev *snn_drvdata;  /* singleton for ioctl helpers */

/* ========================================================================
 * Register access helpers
 * ======================================================================== */

static inline u32 snn_reg_read(struct snn_dev *snn, u32 offset)
{
    return ioread32(snn->base + offset);
}

static inline void snn_reg_write(struct snn_dev *snn, u32 offset, u32 val)
{
    iowrite32(val, snn->base + offset);
}

/* ========================================================================
 * AP Control (HLS handshaking)
 * ======================================================================== */

static void snn_ap_start(struct snn_dev *snn)
{
    u32 val = snn_reg_read(snn, SNN_AP_CTRL_OFFSET);
    snn_reg_write(snn, SNN_AP_CTRL_OFFSET, val | AP_START);
}

static void snn_ap_stop(struct snn_dev *snn)
{
    u32 val = snn_reg_read(snn, SNN_AP_CTRL_OFFSET);
    snn_reg_write(snn, SNN_AP_CTRL_OFFSET, val & ~AP_START);
}

/* ========================================================================
 * Interrupt handler
 * ======================================================================== */

static irqreturn_t snn_irq_handler(int irq, void *data)
{
    struct snn_dev *snn = data;
    u32 isr;

    isr = snn_reg_read(snn, SNN_AP_ISR_OFFSET);

    if (isr & AP_ISR_DONE) {
        /* Clear done interrupt (COR - clear on read) */
        snn_reg_read(snn, SNN_AP_ISR_OFFSET);
        atomic_set(&snn->done_flag, 1);
        wake_up_interruptible(&snn->done_wait);
        return IRQ_HANDLED;
    }

    if (isr & AP_ISR_READY) {
        snn_reg_read(snn, SNN_AP_ISR_OFFSET);
        return IRQ_HANDLED;
    }

    return IRQ_NONE;
}

/* ========================================================================
 * Char device: open / close
 * ======================================================================== */

static int snn_open(struct inode *inode, struct file *filp)
{
    struct snn_dev *snn = container_of(inode->i_cdev, struct snn_dev, cdev);
    int ret;

    filp->private_data = snn;

    return 0;
}

static int snn_release(struct inode *inode, struct file *filp)
{
    return 0;
}

/* ========================================================================
 * Char device: read / write registers
 * ======================================================================== */

static ssize_t snn_fops_read(struct file *filp, char __user *buf,
                             size_t count, loff_t *f_pos)
{
    struct snn_dev *snn = filp->private_data;
    size_t nbytes;
    u32 *kbuf;
    int i, ret;

    if (*f_pos >= snn->map_size)
        return 0;

    /* Align to 4 bytes, cap at register space */
    if (*f_pos + count > snn->map_size)
        count = snn->map_size - *f_pos;
    count = min(count, (size_t)(snn->map_size - *f_pos));
    nbytes = count & ~3u;  /* round down to 4-byte boundary */
    if (nbytes == 0)
        return 0;

    kbuf = kcalloc(nbytes / 4, sizeof(u32), GFP_KERNEL);
    if (!kbuf)
        return -ENOMEM;

    for (i = 0; i < nbytes / 4; i++)
        kbuf[i] = snn_reg_read(snn, *f_pos + i * 4);

    ret = copy_to_user(buf, kbuf, nbytes);
    kfree(kbuf);
    if (ret)
        return -EFAULT;

    *f_pos += nbytes;
    return nbytes;
}

static ssize_t snn_fops_write(struct file *filp, const char __user *buf,
                              size_t count, loff_t *f_pos)
{
    struct snn_dev *snn = filp->private_data;
    size_t nbytes;
    u32 *kbuf;
    int i, ret;

    if (*f_pos >= snn->map_size)
        return -ENOSPC;

    if (*f_pos + count > snn->map_size)
        count = snn->map_size - *f_pos;
    count = min(count, (size_t)(snn->map_size - *f_pos));
    nbytes = count & ~3u;
    if (nbytes == 0)
        return 0;

    kbuf = kcalloc(nbytes / 4, sizeof(u32), GFP_KERNEL);
    if (!kbuf)
        return -ENOMEM;

    ret = copy_from_user(kbuf, buf, nbytes);
    if (ret) {
        kfree(kbuf);
        return -EFAULT;
    }

    for (i = 0; i < nbytes / 4; i++)
        snn_reg_write(snn, *f_pos + i * 4, kbuf[i]);

    kfree(kbuf);
    *f_pos += nbytes;
    return nbytes;
}

/* ========================================================================
 * Char device: mmap for direct userspace register access
 * ======================================================================== */

static int snn_mmap(struct file *filp, struct vm_area_struct *vma)
{
    struct snn_dev *snn = filp->private_data;
    unsigned long size = vma->vm_end - vma->vm_start;

    if (size > snn->map_size)
        return -EINVAL;

    vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
    vm_flags_set(vma, VM_IO);

    if (io_remap_pfn_range(vma, vma->vm_start,
                           snn->phys_base >> PAGE_SHIFT,
                           size, vma->vm_page_prot))
        return -EAGAIN;

    return 0;
}

/* ========================================================================
 * Char device: poll (wait for ap_done interrupt)
 * ======================================================================== */

static __poll_t snn_poll(struct file *filp, poll_table *wait)
{
    struct snn_dev *snn = filp->private_data;
    __poll_t mask = 0;

    poll_wait(filp, &snn->done_wait, wait);

    if (atomic_read(&snn->done_flag))
        mask |= POLLIN | POLLRDNORM;

    /* Always writable */
    mask |= POLLOUT | POLLWRNORM;

    return mask;
}

/* ========================================================================
 * Char device: ioctl
 * ======================================================================== */

static long snn_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    struct snn_dev *snn = filp->private_data;
    struct snn_reg_io reg_io;
    struct snn_reg_burst reg_burst;
    struct snn_status status;
    u32 *burst_buf;
    int ret = 0;

    if (_IOC_TYPE(cmd) != SNN_MAGIC)
        return -ENOTTY;

    switch (cmd) {
    case SNN_IOCTL_REG_READ:
        if (copy_from_user(&reg_io, (void __user *)arg, sizeof(reg_io)))
            return -EFAULT;
        if (reg_io.offset >= snn->map_size)
            return -EINVAL;
        reg_io.value = snn_reg_read(snn, reg_io.offset);
        if (copy_to_user((void __user *)arg, &reg_io, sizeof(reg_io)))
            return -EFAULT;
        break;

    case SNN_IOCTL_REG_WRITE:
        if (copy_from_user(&reg_io, (void __user *)arg, sizeof(reg_io)))
            return -EFAULT;
        if (reg_io.offset >= snn->map_size)
            return -EINVAL;
        snn_reg_write(snn, reg_io.offset, reg_io.value);
        break;

    case SNN_IOCTL_REG_READ_BURST: {
        u32 cnt, i;
        if (copy_from_user(&reg_burst, (void __user *)arg, sizeof(reg_burst)))
            return -EFAULT;
        if (reg_burst.base_offset + reg_burst.count * 4 > snn->map_size)
            return -EINVAL;
        if (reg_burst.count > 256)
            return -EINVAL;
        cnt = reg_burst.count;
        burst_buf = kcalloc(cnt, sizeof(u32), GFP_KERNEL);
        if (!burst_buf)
            return -ENOMEM;
        for (i = 0; i < cnt; i++)
            burst_buf[i] = snn_reg_read(snn, reg_burst.base_offset + i * 4);
        if (copy_to_user((void __user *)reg_burst.values, burst_buf, cnt * 4)) {
            kfree(burst_buf);
            return -EFAULT;
        }
        kfree(burst_buf);
        break;
    }

    case SNN_IOCTL_REG_WRITE_BURST: {
        u32 cnt, i;
        if (copy_from_user(&reg_burst, (void __user *)arg, sizeof(reg_burst)))
            return -EFAULT;
        if (reg_burst.base_offset + reg_burst.count * 4 > snn->map_size)
            return -EINVAL;
        if (reg_burst.count > 256)
            return -EINVAL;
        cnt = reg_burst.count;
        burst_buf = kcalloc(cnt, sizeof(u32), GFP_KERNEL);
        if (!burst_buf)
            return -ENOMEM;
        if (copy_from_user(burst_buf, (void __user *)reg_burst.values, cnt * 4)) {
            kfree(burst_buf);
            return -EFAULT;
        }
        for (i = 0; i < cnt; i++)
            snn_reg_write(snn, reg_burst.base_offset + i * 4, burst_buf[i]);
        kfree(burst_buf);
        break;
    }

    case SNN_IOCTL_ENABLE:
        atomic_set(&snn->done_flag, 0);
        snn_ap_start(snn);
        break;

    case SNN_IOCTL_DISABLE:
        snn_ap_stop(snn);
        break;

    case SNN_IOCTL_RESET:
        atomic_set(&snn->done_flag, 0);
        /* Assert software reset */
        snn_reg_write(snn, SNN_CTRL_OFFSET, SNN_CTRL_RESET);
        udelay(10);
        snn_reg_write(snn, SNN_CTRL_OFFSET, 0);
        /* Re-enable interrupts */
        snn_reg_write(snn, SNN_AP_GIE_OFFSET, AP_GIE_ENABLE);
        snn_reg_write(snn, SNN_AP_IER_OFFSET, AP_IER_DONE | AP_IER_READY);
        break;

    case SNN_IOCTL_WAIT_DONE:
        if (filp->f_flags & O_NONBLOCK) {
            if (!atomic_read(&snn->done_flag))
                return -EAGAIN;
        } else {
            ret = wait_event_interruptible(snn->done_wait,
                                           atomic_read(&snn->done_flag));
            if (ret)
                return ret;
        }
        atomic_set(&snn->done_flag, 0);
        break;

    case SNN_IOCTL_GET_STATUS:
        status.ap_ctrl   = snn_reg_read(snn, SNN_AP_CTRL_OFFSET);
        status.status     = snn_reg_read(snn, SNN_STATUS_OFFSET);
        status.spike_count = snn_reg_read(snn, SNN_SPIKE_COUNT_OFFSET);
        status.weight_sum  = snn_reg_read(snn, SNN_WEIGHT_SUM_OFFSET);
        status.version     = snn_reg_read(snn, SNN_VERSION_OFFSET);
        status.busy  = !(status.ap_ctrl & AP_IDLE);
        status.ready = !!(status.ap_ctrl & AP_READY);
        status.idle  = !!(status.ap_ctrl & AP_IDLE);
        status.done  = !!(status.ap_ctrl & AP_DONE);
        if (copy_to_user((void __user *)arg, &status, sizeof(status)))
            return -EFAULT;
        break;

    case SNN_IOCTL_REGISTER_IRQ:
        if (snn->irq_registered)
            break;
        if (snn->irq <= 0) {
            dev_err(snn->dev, "no IRQ available\n");
            return -ENODEV;
        }
        ret = request_irq(snn->irq, snn_irq_handler,
                          0, DRIVER_NAME, snn);
        if (ret) {
            dev_err(snn->dev, "failed to request IRQ %d: %d\n",
                    snn->irq, ret);
            return ret;
        }
        snn->irq_registered = true;
        snn_reg_write(snn, SNN_AP_GIE_OFFSET, AP_GIE_ENABLE);
        snn_reg_write(snn, SNN_AP_IER_OFFSET, AP_IER_DONE | AP_IER_READY);
        break;

    case SNN_IOCTL_FREE_IRQ:
        if (!snn->irq_registered)
            break;
        snn_reg_write(snn, SNN_AP_GIE_OFFSET, 0);
        snn_reg_write(snn, SNN_AP_IER_OFFSET, 0);
        free_irq(snn->irq, snn);
        snn->irq_registered = false;
        break;

    default:
        return -ENOTTY;
    }

    return ret;
}

static const struct file_operations snn_fops = {
    .owner          = THIS_MODULE,
    .open           = snn_open,
    .release        = snn_release,
    .read           = snn_fops_read,
    .write          = snn_fops_write,
    .mmap           = snn_mmap,
    .poll           = snn_poll,
    .unlocked_ioctl = snn_ioctl,
    .compat_ioctl   = compat_ptr_ioctl,
};

/* ========================================================================
 * Platform driver: probe / remove
 * ======================================================================== */

static int snn_probe(struct platform_device *pdev)
{
    struct snn_dev *snn;
    struct resource *res;
    int ret;

    snn = devm_kzalloc(&pdev->dev, sizeof(*snn), GFP_KERNEL);
    if (!snn)
        return -ENOMEM;

    snn->dev = &pdev->dev;
    platform_set_drvdata(pdev, snn);
    snn_drvdata = snn;

    /* Map register space */
    res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (!res) {
        dev_err(&pdev->dev, "no register resource\n");
        return -ENODEV;
    }

    snn->phys_base = res->start;
    snn->map_size  = resource_size(res);

    snn->base = devm_ioremap_resource(&pdev->dev, res);
    if (IS_ERR(snn->base))
        return PTR_ERR(snn->base);

    dev_dbg(&pdev->dev, "mapped registers at 0x%llx (size 0x%llx)\n",
             (u64)snn->phys_base, (u64)snn->map_size);

    /* Get IRQ number but defer registration to userspace open */
    snn->irq = platform_get_irq(pdev, 0);
    if (snn->irq < 0) {
        dev_dbg(&pdev->dev, "no IRQ, falling back to polling\n");
        snn->irq = -1;
    } else {
        dev_dbg(&pdev->dev, "IRQ %d available (deferred)\n", snn->irq);
    }

    /* Init wait queue and lock */
    init_waitqueue_head(&snn->done_wait);
    atomic_set(&snn->done_flag, 0);
    spin_lock_init(&snn->lock);

    /* Create char device */
    ret = alloc_chrdev_region(&snn->devno, 0, 1, DRIVER_NAME);
    if (ret) {
        dev_err(&pdev->dev, "failed to alloc chrdev region\n");
        return ret;
    }

    cdev_init(&snn->cdev, &snn_fops);
    snn->cdev.owner = THIS_MODULE;
    ret = cdev_add(&snn->cdev, snn->devno, 1);
    if (ret) {
        dev_err(&pdev->dev, "failed to add cdev\n");
        goto err_cdev;
    }

    snn->cls = class_create(DRIVER_NAME);
    if (IS_ERR(snn->cls)) {
        ret = PTR_ERR(snn->cls);
        goto err_class;
    }

    snn->cdevice = device_create(snn->cls, NULL, snn->devno,
                                 NULL, DRIVER_NAME);
    if (IS_ERR(snn->cdevice)) {
        ret = PTR_ERR(snn->cdevice);
        goto err_device;
    }

    dev_dbg(&pdev->dev, "SNN driver v%s registered (major %d)\n",
             DRIVER_VERSION, MAJOR(snn->devno));

    /* Print version */
    dev_dbg(&pdev->dev, "SNN version: 0x%08x\n",
             snn_reg_read(snn, SNN_VERSION_OFFSET));

    return 0;

err_device:
    class_destroy(snn->cls);
err_class:
    cdev_del(&snn->cdev);
err_cdev:
    unregister_chrdev_region(snn->devno, 1);
    return ret;
}

static int snn_remove(struct platform_device *pdev)
{
    struct snn_dev *snn = platform_get_drvdata(pdev);

    /* Disable interrupts */
    snn_reg_write(snn, SNN_AP_GIE_OFFSET, 0);
    snn_reg_write(snn, SNN_AP_IER_OFFSET, 0);

    /* Stop SNN */
    snn_ap_stop(snn);

    device_destroy(snn->cls, snn->devno);
    class_destroy(snn->cls);
    cdev_del(&snn->cdev);
    unregister_chrdev_region(snn->devno, 1);

    dev_info(&pdev->dev, "SNN driver removed\n");
    return 0;
}

/* ========================================================================
 * Device tree match table
 * ======================================================================== */

static const struct of_device_id snn_of_match[] = {
    { .compatible = "xlnx,snn-top-wrapper-1.0" },
    { /* sentinel */ },
};
MODULE_DEVICE_TABLE(of, snn_of_match);

static struct platform_driver snn_driver = {
    .driver = {
        .name           = DRIVER_NAME,
        .of_match_table = snn_of_match,
    },
    .probe  = snn_probe,
    .remove = snn_remove,
};

module_platform_driver(snn_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("SNN Project");
MODULE_DESCRIPTION("Xilinx KV260 Spiking Neural Network Accelerator Driver");
MODULE_VERSION(DRIVER_VERSION);
