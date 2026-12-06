/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef CDL5_CTRL_UAPI_H
#define CDL5_CTRL_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

enum cdl5_ctrl_operation {
	CDL5_CTRL_SET_ADC_AC = 1,
	CDL5_CTRL_TRIGGER_SINGLE = 4,
	CDL5_CTRL_STOP = 5,
	CDL5_CTRL_SOFT_RESET = 6,
	CDL5_CTRL_SET_CAPTURE_CONFIG = 7,
};

#define CDL5_CTRL_MAX_ACCUM_COUNT	65535U

struct cdl5_ctrl_capture_config {
	__u32 trigger_period;
	__u32 accum_count;
	__u32 bin_start;
	__u32 power_shift;
	__u32 channel_map;
	__u32 range_mode;
};

struct cdl5_ctrl_command {
	__u32 operation;
	/* SET_CAPTURE_CONFIG supplies the whole configuration bank. */
	struct cdl5_ctrl_capture_config capture;
};

#define CDL5_CTRL_STOPPED		(1U << 0)
#define CDL5_CTRL_JESD_READY		(1U << 1)
#define CDL5_CTRL_ADC_AC_READY		(1U << 2)
#define CDL5_CTRL_ADC_BUSY		(1U << 3)
#define CDL5_CTRL_ADC_ERROR		(1U << 4)

struct cdl5_ctrl_status {
	__u32 flags;
	__u32 geometry;
	__u32 active_mask;
	__u32 frame_words;
	struct cdl5_ctrl_capture_config capture;
};

/*
 * Open the control device with O_RDWR.
 * COMMAND submits writes. QUERY reports hardware state and active parameters.
 */
#define CDL5_CTRL_COMMAND _IOW('C', 1, struct cdl5_ctrl_command)
#define CDL5_CTRL_QUERY   _IOR('C', 2, struct cdl5_ctrl_status)

#endif
