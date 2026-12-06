SUMMARY = "CDL5 RX-only DMA proxy for AXI DMA S2MM capture"
SECTION = "kernel/modules"
LICENSE = "GPL-2.0"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-2.0;md5=801f80980d171dd6425610833a22dbe6"

inherit module

SRC_URI = "file://Makefile \
           file://cdl5-dma-proxy.c \
"

S = "${WORKDIR}"

KERNEL_MODULE_AUTOLOAD += "cdl5-dma-proxy"
