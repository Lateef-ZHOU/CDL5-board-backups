// SPDX-License-Identifier: GPL-2.0
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#define CDL5_DMA_IOC_MAGIC 'q'

struct cdl5_dma_ioc {
	__u32 length;
	__u32 timeout_ms;
	__s32 status;
	__u32 transferred;
};

#define CDL5_DMA_START _IOWR(CDL5_DMA_IOC_MAGIC, 1, struct cdl5_dma_ioc)
#define CDL5_DMA_WAIT  _IOWR(CDL5_DMA_IOC_MAGIC, 2, struct cdl5_dma_ioc)
#define CDL5_DMA_RESET _IO(CDL5_DMA_IOC_MAGIC, 3)
#define CDL5_DMA_WAIT_KEEP _IOWR(CDL5_DMA_IOC_MAGIC, 4, struct cdl5_dma_ioc)
#define CDL5_DMA_CAPS _IOR(CDL5_DMA_IOC_MAGIC, 5, __u32)
#define CDL5_DMA_CAPACITY _IOR(CDL5_DMA_IOC_MAGIC, 6, __u32)

/* Zero follows DT. Explicit override permits upgrading old 2 MiB DTs. */
static unsigned int buffer_size;
module_param(buffer_size, uint, 0444);
MODULE_PARM_DESC(buffer_size, "Coherent RX bytes; 0 uses DT, 1-4 MiB supported");

struct cdl5_dma_proxy {
	struct device *dev;
	struct dma_chan *rx_chan;
	struct miscdevice miscdev;
	struct completion done;
	struct mutex lock;
	void *buf;
	dma_addr_t dma_handle;
	u32 buf_size;
	u32 request_len;
	u32 last_len;
	bool in_flight;
	bool opened;
	int status;
};

static void cdl5_dma_complete(void *arg)
{
	struct cdl5_dma_proxy *proxy = arg;

	proxy->status = 0;
	proxy->last_len = proxy->request_len;
	complete(&proxy->done);
}

static int cdl5_dma_start(struct cdl5_dma_proxy *proxy, struct cdl5_dma_ioc *ioc)
{
	struct dma_async_tx_descriptor *desc;
	dma_cookie_t cookie;
	u32 len = ioc->length;
	int ret = 0;

	if (len == 0)
		len = 32;
	if (len > proxy->buf_size)
		return -EINVAL;

	mutex_lock(&proxy->lock);
	if (proxy->in_flight) {
		mutex_unlock(&proxy->lock);
		return -EBUSY;
	}

	memset(proxy->buf, 0, len);
	reinit_completion(&proxy->done);
	proxy->request_len = len;
	proxy->last_len = 0;
	proxy->status = -EINPROGRESS;

	desc = dmaengine_prep_slave_single(proxy->rx_chan, proxy->dma_handle, len,
					   DMA_DEV_TO_MEM,
					   DMA_PREP_INTERRUPT | DMA_CTRL_ACK);
	if (!desc) {
		mutex_unlock(&proxy->lock);
		return -EIO;
	}

	desc->callback = cdl5_dma_complete;
	desc->callback_param = proxy;
	cookie = dmaengine_submit(desc);
	if (dma_submit_error(cookie)) {
		mutex_unlock(&proxy->lock);
		return -EIO;
	}

	proxy->in_flight = true;
	dma_async_issue_pending(proxy->rx_chan);

	ioc->length = len;
	ioc->status = -EINPROGRESS;
	ioc->transferred = 0;
	mutex_unlock(&proxy->lock);
	return ret;
}

static int cdl5_dma_wait(struct cdl5_dma_proxy *proxy, struct cdl5_dma_ioc *ioc,
			 bool preserve)
{
	unsigned long timeout;
	long done;
	int status;

	mutex_lock(&proxy->lock);
	if (!proxy->in_flight) {
		mutex_unlock(&proxy->lock);
		return -EINVAL;
	}
	timeout = msecs_to_jiffies(ioc->timeout_ms ? ioc->timeout_ms : 2000);
	done = wait_for_completion_timeout(&proxy->done, timeout);
	if (!done && !try_wait_for_completion(&proxy->done)) {
		if (preserve) {
			/* Do not overwrite callback state if completion arrives at expiry. */
			ioc->length = proxy->request_len;
			ioc->status = -EAGAIN;
			ioc->transferred = 0;
			mutex_unlock(&proxy->lock);
			return -EAGAIN;
		}
		dmaengine_terminate_sync(proxy->rx_chan);
		proxy->status = -ETIMEDOUT;
		proxy->in_flight = false;
		proxy->last_len = 0;
	} else {
		proxy->in_flight = false;
	}

	status = proxy->status;
	ioc->length = proxy->request_len;
	ioc->status = status;
	ioc->transferred = (status == 0) ? proxy->last_len : 0;
	mutex_unlock(&proxy->lock);
	return status;
}

static int cdl5_dma_open(struct inode *inode, struct file *file)
{
	struct miscdevice *miscdev = file->private_data;
	struct cdl5_dma_proxy *proxy;

	proxy = container_of(miscdev, struct cdl5_dma_proxy, miscdev);
	mutex_lock(&proxy->lock);
	if (proxy->opened) {
		mutex_unlock(&proxy->lock);
		return -EBUSY;
	}
	proxy->opened = true;
	mutex_unlock(&proxy->lock);
	file->private_data = proxy;
	return 0;
}

static int cdl5_dma_release(struct inode *inode, struct file *file)
{
	struct cdl5_dma_proxy *proxy = file->private_data;
	mutex_lock(&proxy->lock);
	if (proxy->in_flight)
		dmaengine_terminate_sync(proxy->rx_chan);
	proxy->in_flight = false;
	proxy->opened = false;
	proxy->last_len = 0;
	mutex_unlock(&proxy->lock);
	return 0;
}

static ssize_t cdl5_dma_read(struct file *file, char __user *to, size_t count,
			     loff_t *ppos)
{
	struct cdl5_dma_proxy *proxy = file->private_data;
	ssize_t ret;

	mutex_lock(&proxy->lock);
	if (proxy->in_flight) {
		mutex_unlock(&proxy->lock);
		return -EBUSY;
	}
	ret = simple_read_from_buffer(to, count, ppos, proxy->buf, proxy->last_len);
	mutex_unlock(&proxy->lock);
	return ret;
}

static long cdl5_dma_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct cdl5_dma_proxy *proxy = file->private_data;
	struct cdl5_dma_ioc ioc;
	int ret;

	if (cmd == CDL5_DMA_CAPACITY) {
        __u32 capacity = proxy->buf_size;
        return copy_to_user((void __user *)arg, &capacity, sizeof(capacity)) ? -EFAULT : 0;
    }
	if (cmd == CDL5_DMA_CAPS) {
		__u32 caps = 1; /* bit 0: WAIT_KEEP preserves the submitted buffer */
		return copy_to_user((void __user *)arg, &caps, sizeof(caps)) ? -EFAULT : 0;
	}
	if (cmd == CDL5_DMA_RESET) {
		mutex_lock(&proxy->lock);
		if (proxy->in_flight)
			dmaengine_terminate_sync(proxy->rx_chan);
		proxy->in_flight = false;
		proxy->last_len = 0;
		proxy->status = 0;
		mutex_unlock(&proxy->lock);
		return 0;
	}

	if (copy_from_user(&ioc, (void __user *)arg, sizeof(ioc)))
		return -EFAULT;

	switch (cmd) {
	case CDL5_DMA_START:
		ret = cdl5_dma_start(proxy, &ioc);
		break;
	case CDL5_DMA_WAIT:
		ret = cdl5_dma_wait(proxy, &ioc, false);
		break;
	case CDL5_DMA_WAIT_KEEP:
		ret = cdl5_dma_wait(proxy, &ioc, true);
		break;
	default:
		return -ENOTTY;
	}

	if (copy_to_user((void __user *)arg, &ioc, sizeof(ioc)))
		return -EFAULT;
	return ret;
}

static const struct file_operations cdl5_dma_fops = {
	.owner = THIS_MODULE,
	.open = cdl5_dma_open,
	.release = cdl5_dma_release,
	.read = cdl5_dma_read,
	.unlocked_ioctl = cdl5_dma_ioctl,
	.llseek = default_llseek,
};

static int cdl5_dma_probe(struct platform_device *pdev)
{
	struct cdl5_dma_proxy *proxy;
	u32 size = 4194304;
	int ret;

	proxy = devm_kzalloc(&pdev->dev, sizeof(*proxy), GFP_KERNEL);
	if (!proxy)
		return -ENOMEM;

	proxy->dev = &pdev->dev;
	of_property_read_u32(pdev->dev.of_node, "buffer-size", &size);
    if (buffer_size)
        size = buffer_size;
    if (size < 1048576 || size > 4194304 || (size & 31))
        return -EINVAL;
	proxy->buf_size = size;
	mutex_init(&proxy->lock);
	init_completion(&proxy->done);

	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	if (ret)
		ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	proxy->rx_chan = dma_request_chan(&pdev->dev, "rx");
	if (IS_ERR(proxy->rx_chan)) {
		ret = PTR_ERR(proxy->rx_chan);
		dev_err(&pdev->dev, "failed to request rx DMA channel: %d\n", ret);
		return ret;
	}

	proxy->buf = dma_alloc_coherent(&pdev->dev, proxy->buf_size,
					&proxy->dma_handle, GFP_KERNEL);
	if (!proxy->buf) {
		ret = -ENOMEM;
		goto release_chan;
	}

	proxy->miscdev.minor = MISC_DYNAMIC_MINOR;
	proxy->miscdev.name = "cdl5_dma_proxy";
	proxy->miscdev.fops = &cdl5_dma_fops;
	proxy->miscdev.parent = &pdev->dev;

	ret = misc_register(&proxy->miscdev);
	if (ret)
		goto free_buf;

	platform_set_drvdata(pdev, proxy);
	dev_info(&pdev->dev, "registered /dev/%s buffer=%u dma=%pad\n",
		 proxy->miscdev.name, proxy->buf_size, &proxy->dma_handle);
	return 0;

free_buf:
	dma_free_coherent(&pdev->dev, proxy->buf_size, proxy->buf,
			  proxy->dma_handle);
release_chan:
	dma_release_channel(proxy->rx_chan);
	return ret;
}

static int cdl5_dma_remove(struct platform_device *pdev)
{
	struct cdl5_dma_proxy *proxy = platform_get_drvdata(pdev);

	misc_deregister(&proxy->miscdev);
	if (proxy->in_flight)
		dmaengine_terminate_sync(proxy->rx_chan);
	dma_free_coherent(&pdev->dev, proxy->buf_size, proxy->buf,
			  proxy->dma_handle);
	dma_release_channel(proxy->rx_chan);
	return 0;
}

static const struct of_device_id cdl5_dma_of_match[] = {
	{ .compatible = "xlnx,cdl5-dma-proxy" },
	{ }
};
MODULE_DEVICE_TABLE(of, cdl5_dma_of_match);

static struct platform_driver cdl5_dma_driver = {
	.probe = cdl5_dma_probe,
	.remove = cdl5_dma_remove,
	.driver = {
		.name = "cdl5-dma-proxy",
		.of_match_table = cdl5_dma_of_match,
	},
};
module_platform_driver(cdl5_dma_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("CDL5 RX-only DMA proxy");
MODULE_AUTHOR("Codex");
