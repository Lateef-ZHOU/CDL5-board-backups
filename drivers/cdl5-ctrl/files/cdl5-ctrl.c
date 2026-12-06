// SPDX-License-Identifier: GPL-2.0
#include <linux/bits.h>
#include <linux/compat.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "cdl5-ctrl.h"

#define CDL5_PL_VERSION		0x26111901
#define CDL5_CTRL_WINDOW_SIZE	0x1000
#define CDL5_MAX_BIN_START	432U

enum cdl5_register {
	PL_VERSION		= 0x00,
	PL_ENABLE		= 0x04,
	PL_BUSY			= 0x08,
	PL_ACTIVE_MASK		= 0x0c,
	PL_FRAME_WORDS		= 0x10,
	PL_PERIOD_PENDING	= 0x14,
	PL_PERIOD_ACTIVE	= 0x1c,
	PL_JESD_STATUS		= 0x24,
	PL_ACCUM_PENDING	= 0x5c,
	PL_SHIFT_PENDING	= 0x60,
	PL_ACCUM_ACTIVE		= 0x64,
	PL_SHIFT_ACTIVE		= 0x68,
	PL_BIN_PENDING		= 0x7c,
	PL_BIN_ACTIVE		= 0x80,
	PL_GEOMETRY		= 0x84,
	PL_MAP_PENDING		= 0x88,
	PL_MAP_ACTIVE		= 0x8c,
	PL_TRIGGER_STATUS	= 0xb0,
	PL_RANGE_PENDING	= 0xb8,
	PL_RANGE_ACTIVE		= 0xbc,
	PL_CONFIG_APPLY		= 0xc0,
	PL_ADC_REQUEST		= 0xc4,
	PL_ADC_CONTROL_STATUS	= 0xc8,
};

#define PL_ENABLE_RUN		BIT(0)
#define PL_ENABLE_SINGLE	(BIT(0) | BIT(1))
#define PL_ENABLE_SOFT_RESET	BIT(16)
#define PL_TRIGGER_RUN_STATE	GENMASK(2, 1)
#define PL_JESD_READY		0x00000ff8U
#define PL_JESD_ERROR		0x00003007U

#define ADC_REQUESTED_AC	BIT(0)
#define ADC_ACTIVE_AC		BIT(1)
#define ADC_RECONFIG_BUSY	BIT(2)
#define ADC_INIT_DONE		BIT(3)
#define ADC_INIT_ERROR		BIT(4)
#define ADC_APPLY_REJECTED	BIT(5)
#define ADC_AC_READY		(ADC_REQUESTED_AC | ADC_ACTIVE_AC | ADC_INIT_DONE)

struct cdl5_ctrl {
	struct miscdevice misc;
	struct mutex lock;
	struct kref ref;
	void __iomem *regs;
	bool opened;
};

static bool cdl5_ctrl_stopped(struct cdl5_ctrl *ctrl)
{
	return !(readl(ctrl->regs + PL_ENABLE) & PL_ENABLE_RUN) &&
	       !(readl(ctrl->regs + PL_TRIGGER_STATUS) & PL_TRIGGER_RUN_STATE) &&
	       !readl(ctrl->regs + PL_BUSY);
}

static bool cdl5_ctrl_jesd_ready(struct cdl5_ctrl *ctrl)
{
	u32 jesd = readl(ctrl->regs + PL_JESD_STATUS);

	return (jesd & PL_JESD_READY) == PL_JESD_READY && !(jesd & PL_JESD_ERROR);
}

static u32 cdl5_ctrl_adc_flags(struct cdl5_ctrl *ctrl)
{
	u32 adc = readl(ctrl->regs + PL_ADC_CONTROL_STATUS);

	if (adc & ADC_RECONFIG_BUSY)
		return CDL5_CTRL_ADC_BUSY;
	if (adc & (ADC_INIT_ERROR | ADC_APPLY_REJECTED))
		return CDL5_CTRL_ADC_ERROR;
	return (adc & ADC_AC_READY) == ADC_AC_READY ? CDL5_CTRL_ADC_AC_READY : 0;
}

static void cdl5_ctrl_query(struct cdl5_ctrl *ctrl, struct cdl5_ctrl_status *status)
{
	struct cdl5_ctrl_capture_config *config = &status->capture;

	status->flags = cdl5_ctrl_adc_flags(ctrl);
	if (cdl5_ctrl_stopped(ctrl))
		status->flags |= CDL5_CTRL_STOPPED;
	if (cdl5_ctrl_jesd_ready(ctrl))
		status->flags |= CDL5_CTRL_JESD_READY;
	status->geometry = readl(ctrl->regs + PL_GEOMETRY);
	status->active_mask = readl(ctrl->regs + PL_ACTIVE_MASK);
	status->frame_words = readl(ctrl->regs + PL_FRAME_WORDS);
	config->trigger_period = readl(ctrl->regs + PL_PERIOD_ACTIVE);
	config->accum_count = readl(ctrl->regs + PL_ACCUM_ACTIVE);
	config->bin_start = readl(ctrl->regs + PL_BIN_ACTIVE);
	config->power_shift = readl(ctrl->regs + PL_SHIFT_ACTIVE);
	config->channel_map = readl(ctrl->regs + PL_MAP_ACTIVE);
	config->range_mode = readl(ctrl->regs + PL_RANGE_ACTIVE);
}

static int cdl5_ctrl_command(struct cdl5_ctrl *ctrl, const struct cdl5_ctrl_command *cmd)
{
	const struct cdl5_ctrl_capture_config *config = &cmd->capture;

	switch (cmd->operation) {
	case CDL5_CTRL_SET_ADC_AC:
		writel(1, ctrl->regs + PL_ADC_REQUEST);
		writel(1, ctrl->regs + PL_ADC_CONTROL_STATUS);
		break;
	case CDL5_CTRL_TRIGGER_SINGLE:
		writel(PL_ENABLE_SINGLE, ctrl->regs + PL_ENABLE);
		break;
	case CDL5_CTRL_STOP:
		writel(0, ctrl->regs + PL_ENABLE);
		break;
	case CDL5_CTRL_SOFT_RESET:
		writel(PL_ENABLE_SOFT_RESET, ctrl->regs + PL_ENABLE);
		break;
	case CDL5_CTRL_SET_CAPTURE_CONFIG:
		if (!config->accum_count || config->accum_count > CDL5_CTRL_MAX_ACCUM_COUNT ||
		    config->bin_start > CDL5_MAX_BIN_START)
			return -EINVAL;
		writel(config->trigger_period, ctrl->regs + PL_PERIOD_PENDING);
		writel(config->power_shift, ctrl->regs + PL_SHIFT_PENDING);
		writel(config->channel_map, ctrl->regs + PL_MAP_PENDING);
		writel(config->range_mode, ctrl->regs + PL_RANGE_PENDING);
		writel(config->accum_count, ctrl->regs + PL_ACCUM_PENDING);
		writel(config->bin_start, ctrl->regs + PL_BIN_PENDING);
		writel(1, ctrl->regs + PL_CONFIG_APPLY);
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static long cdl5_ctrl_ioctl(struct file *file, unsigned int request, unsigned long arg)
{
	struct cdl5_ctrl *ctrl = file->private_data;
	void __user *user = (void __user *)arg;
	struct cdl5_ctrl_command command;
	struct cdl5_ctrl_status status = {};
	int ret = 0;

	switch (request) {
	case CDL5_CTRL_COMMAND:
		if (copy_from_user(&command, user, sizeof(command)))
			return -EFAULT;
		break;
	case CDL5_CTRL_QUERY:
		break;
	default:
		return -ENOTTY;
	}

	mutex_lock(&ctrl->lock);
	if (!ctrl->regs)
		ret = -ENODEV;
	else if (request == CDL5_CTRL_COMMAND)
		ret = cdl5_ctrl_command(ctrl, &command);
	else
		cdl5_ctrl_query(ctrl, &status);
	mutex_unlock(&ctrl->lock);

	if (!ret && request == CDL5_CTRL_QUERY &&
	    copy_to_user(user, &status, sizeof(status)))
		return -EFAULT;
	return ret;
}

#ifdef CONFIG_COMPAT
static long cdl5_ctrl_compat_ioctl(struct file *file, unsigned int request, unsigned long arg)
{
	return cdl5_ctrl_ioctl(file, request, (unsigned long)compat_ptr(arg));
}
#endif

static void cdl5_ctrl_free(struct kref *ref)
{
	struct cdl5_ctrl *ctrl = container_of(ref, struct cdl5_ctrl, ref);

	kfree(ctrl);
}

static int cdl5_ctrl_open(struct inode *inode, struct file *file)
{
	struct cdl5_ctrl *ctrl = container_of(file->private_data, struct cdl5_ctrl, misc);
	int ret = -EBUSY;

	if ((file->f_mode & (FMODE_READ | FMODE_WRITE)) != (FMODE_READ | FMODE_WRITE))
		return -EACCES;

	mutex_lock(&ctrl->lock);
	if (!ctrl->opened) {
		ctrl->opened = true;
		kref_get(&ctrl->ref);
		file->private_data = ctrl;
		ret = nonseekable_open(inode, file);
	}
	mutex_unlock(&ctrl->lock);
	return ret;
}

static int cdl5_ctrl_release(struct inode *inode, struct file *file)
{
	struct cdl5_ctrl *ctrl = file->private_data;

	mutex_lock(&ctrl->lock);
	ctrl->opened = false;
	mutex_unlock(&ctrl->lock);
	kref_put(&ctrl->ref, cdl5_ctrl_free);
	return 0;
}

static const struct file_operations cdl5_ctrl_fops = {
	.owner = THIS_MODULE,
	.open = cdl5_ctrl_open,
	.release = cdl5_ctrl_release,
	.unlocked_ioctl = cdl5_ctrl_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = cdl5_ctrl_compat_ioctl,
#endif
};

static int cdl5_ctrl_probe(struct platform_device *pdev)
{
	struct resource *resource = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	struct cdl5_ctrl *ctrl;
	void __iomem *regs;
	int ret;
	u32 version;

	if (!resource || resource_size(resource) != CDL5_CTRL_WINDOW_SIZE)
		return -EINVAL;

	regs = devm_ioremap_resource(&pdev->dev, resource);
	if (IS_ERR(regs))
		return PTR_ERR(regs);

	version = readl(regs + PL_VERSION);
	if (version != CDL5_PL_VERSION) {
		dev_err(&pdev->dev, "unsupported CDL5 PL version 0x%08x\n", version);
		return -ENODEV;
	}

	ctrl = kzalloc(sizeof(*ctrl), GFP_KERNEL);
	if (!ctrl)
		return -ENOMEM;
	ctrl->regs = regs;
	mutex_init(&ctrl->lock);
	kref_init(&ctrl->ref);
	ctrl->misc.minor = MISC_DYNAMIC_MINOR;
	ctrl->misc.name = "cdl5_ctrl";
	ctrl->misc.fops = &cdl5_ctrl_fops;
	ctrl->misc.parent = &pdev->dev;
	ctrl->misc.mode = 0600;

	ret = misc_register(&ctrl->misc);
	if (ret) {
		kref_put(&ctrl->ref, cdl5_ctrl_free);
		return ret;
	}

	platform_set_drvdata(pdev, ctrl);
	return 0;
}

static int cdl5_ctrl_remove(struct platform_device *pdev)
{
	struct cdl5_ctrl *ctrl = platform_get_drvdata(pdev);

	misc_deregister(&ctrl->misc);
	mutex_lock(&ctrl->lock);
	ctrl->regs = NULL;
	mutex_unlock(&ctrl->lock);
	kref_put(&ctrl->ref, cdl5_ctrl_free);
	return 0;
}

static const struct of_device_id cdl5_ctrl_of_match[] = {
	{ .compatible = "xlnx,cdl5-pl-ctrl" },
	{ }
};
MODULE_DEVICE_TABLE(of, cdl5_ctrl_of_match);

static struct platform_driver cdl5_ctrl_driver = {
	.probe = cdl5_ctrl_probe,
	.remove = cdl5_ctrl_remove,
	.driver = {
		.name = "cdl5-ctrl",
		.of_match_table = cdl5_ctrl_of_match,
	},
};
module_platform_driver(cdl5_ctrl_driver);

MODULE_DESCRIPTION("CDL5 FPGA acquisition control");
MODULE_LICENSE("GPL");
