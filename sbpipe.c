// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/uaccess.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>

#define DEVICE_NAME "sbpipe"
#define DEVICE_COUNT 2
#define SBPIPE_ATOMIC_WRITE 64

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Ring buffer capacity in bytes");

struct sbpipe_device {
    struct cdev cdev;
    dev_t devt;

    /* Ring buffer */
    char *buffer;
    size_t head;
    size_t tail;
    size_t count;
    unsigned int writers;
    struct mutex lock; /* Dong bo truy cap */
    wait_queue_head_t read_queue;
    wait_queue_head_t write_queue;
};

/* Hai thiet bi co trang thai doc lap */
static struct sbpipe_device devices[DEVICE_COUNT];
static dev_t first_dev;
static struct class *sbclass;

static int sbpipe_open(struct inode *inode, struct file *filp)
{
    struct sbpipe_device *dev;

    dev = container_of(inode->i_cdev, struct sbpipe_device, cdev);
    filp->private_data = dev;

    if (filp->f_mode & FMODE_WRITE) {
        mutex_lock(&dev->lock);
        dev->writers++;
        mutex_unlock(&dev->lock);
    }

    pr_info("sbpipe: opened minor=%u\n", MINOR(dev->devt));
    return stream_open(inode, filp);
}

static int sbpipe_release(struct inode *inode, struct file *filp)
{
    struct sbpipe_device *dev = filp->private_data;

    if (filp->f_mode & FMODE_WRITE) {
        mutex_lock(&dev->lock);
        dev->writers--;
        mutex_unlock(&dev->lock);

        wake_up_interruptible(&dev->read_queue);
    }

    pr_info("sbpipe: released minor=%u\n", MINOR(dev->devt));
    return 0;
}

static ssize_t sbpipe_read(struct file *filp, char __user *buf,
                              size_t count, loff_t *ppos)
{
    struct sbpipe_device *dev = filp->private_data;
    size_t n, first;
    ssize_t ret;

    if (count == 0)
        return 0;

    while (1) {
        if (mutex_lock_interruptible(&dev->lock))
            return -ERESTARTSYS;

        if (dev->count > 0)
            break;

        if (dev->writers == 0) {
            ret = 0;
            goto out;
        }

        mutex_unlock(&dev->lock);

        if (filp->f_flags & O_NONBLOCK)
            return -EAGAIN;

        ret = wait_event_interruptible(dev->read_queue,
                            READ_ONCE(dev->count) > 0 ||
                            READ_ONCE(dev->writers) == 0);
        if (ret)
            return ret;
    }

    n = min(count, dev->count);
    first = min(n, (size_t)capacity - dev->head);

    if (copy_to_user(buf, dev->buffer + dev->head, first)) {
        ret = -EFAULT;
        goto out;
    }

    if (n > first) {
        if (copy_to_user(buf + first, dev->buffer, n - first)) {
            ret = -EFAULT;
            goto out;
        }
    }

    dev->head = (dev->head + n) % capacity;
    dev->count -= n;

    wake_up_interruptible(&dev->write_queue);

    ret = n;

out:
    mutex_unlock(&dev->lock);
    return ret;
}

static ssize_t sbpipe_write(struct file *filp, const char __user *buf,
                               size_t count, loff_t *ppos)
{
    struct sbpipe_device *dev = filp->private_data;
    size_t n, first, needed;
    char *tmp;
    ssize_t ret;

    if (count == 0)
        return 0;

    needed = (count <= SBPIPE_ATOMIC_WRITE) ? count : 1;

    while (1) {
        if (mutex_lock_interruptible(&dev->lock))
            return -ERESTARTSYS;

        if ((size_t)capacity - dev->count >= needed)
            break;

        mutex_unlock(&dev->lock);

        if (filp->f_flags & O_NONBLOCK)
            return -EAGAIN;

        ret = wait_event_interruptible(dev->write_queue,
                (size_t)capacity - READ_ONCE(dev->count) >= needed);

        if (ret)
            return ret;
    }

    n = min(count, (size_t)capacity - dev->count);
    first = min(n, (size_t)capacity - dev->tail);

    tmp = memdup_user(buf, n);
    if (IS_ERR(tmp)) {
        ret = PTR_ERR(tmp);
        goto out;
    }


    memcpy(dev->buffer + dev->tail, tmp, first);

    if (n > first) {
        memcpy(dev->buffer, tmp + first, n - first);
    }

    kfree(tmp);

    dev->tail = (dev->tail + n) % capacity;
    dev->count += n;

    wake_up_interruptible(&dev->read_queue);

    ret = n;

out:
    mutex_unlock(&dev->lock);
    return ret;
}


static __poll_t sbpipe_poll(struct file *filp, poll_table *wait)
{
    struct sbpipe_device *dev = filp->private_data;
    __poll_t mask = 0;
    size_t used;

    poll_wait(filp, &dev->read_queue, wait);
    poll_wait(filp, &dev->write_queue, wait);

    used = READ_ONCE(dev->count);

    if (used > 0)
        mask |= EPOLLIN | EPOLLRDNORM;

    if (used < (size_t)capacity)
        mask |= EPOLLOUT | EPOLLWRNORM;

    return mask;
}


static const struct file_operations sbpipe_fops = {
    .owner   = THIS_MODULE,
    .open    = sbpipe_open,
    .release = sbpipe_release,
    .read    = sbpipe_read,
    .write   = sbpipe_write,
    .poll    = sbpipe_poll,
};

static int __init sbpipe_init(void)
{
    struct device *dev;
    int ret, i;

    if (capacity < SBPIPE_ATOMIC_WRITE) {
        pr_err("sbpipe: capacity must be at least 64 bytes\n");
        return -EINVAL;
    }
    /* Cap phat hai so hieu thiet bi */
    ret = alloc_chrdev_region(&first_dev, 0, DEVICE_COUNT, DEVICE_NAME);
    if (ret < 0)
        return ret;

    /* Tao class dung chung */
    sbclass = class_create(THIS_MODULE, DEVICE_NAME);
    if (IS_ERR(sbclass)) {
        ret = PTR_ERR(sbclass);
        goto err_region;
    }

    /* Khoi tao tung thiet bi */
    for (i = 0; i < DEVICE_COUNT; i++) {
        devices[i].devt = MKDEV(MAJOR(first_dev), i);
        
        devices[i].head = 0;
        devices[i].tail = 0;
        devices[i].count = 0;
        devices[i].writers = 0;
        mutex_init(&devices[i].lock);
        init_waitqueue_head(&devices[i].read_queue);
        init_waitqueue_head(&devices[i].write_queue);

        devices[i].buffer = kzalloc(capacity, GFP_KERNEL);
        if (!devices[i].buffer) {
            ret = -ENOMEM;
            goto err_devices;
        }

        cdev_init(&devices[i].cdev, &sbpipe_fops);
        devices[i].cdev.owner = THIS_MODULE;

        ret = cdev_add(&devices[i].cdev, devices[i].devt, 1);
        if (ret < 0)
            goto err_devices;

        dev = device_create(sbclass, NULL, devices[i].devt,
                            NULL, "sbpipe%d", i);

        if (IS_ERR(dev)) {
            ret = PTR_ERR(dev);
            cdev_del(&devices[i].cdev);
            goto err_devices;
        }

        pr_info("sbpipe: registered sbpipe%d (major=%u, minor=%u)\n",
                i, MAJOR(devices[i].devt), MINOR(devices[i].devt));
    }

    return 0;

err_devices:
    while (i > 0) {
        i--;
        device_destroy(sbclass, devices[i].devt);
        cdev_del(&devices[i].cdev);
    }

    for (i = 0; i < DEVICE_COUNT; i++) {
        kfree(devices[i].buffer);
        devices[i].buffer = NULL;
    }

    class_destroy(sbclass);

err_region:
    unregister_chrdev_region(first_dev, DEVICE_COUNT);
    return ret;
}

static void __exit sbpipe_exit(void)
{
    int i;

    /* Huy tung thiet bi */
    for (i = DEVICE_COUNT - 1; i >= 0; i--) {
        device_destroy(sbclass, devices[i].devt);
        cdev_del(&devices[i].cdev);

        kfree(devices[i].buffer);
        devices[i].buffer = NULL;
    }

    class_destroy(sbclass);
    unregister_chrdev_region(first_dev, DEVICE_COUNT);

    pr_info("sbpipe: unregistered\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("LDD Final Exam");
MODULE_DESCRIPTION("Modern sbpipe character driver (independent devices)");