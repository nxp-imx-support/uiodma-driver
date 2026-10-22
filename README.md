# UIODMA Driver

## Overview

The UIODMA driver is a Linux PCIe driver that provides a UIO-based user-space DMA programming model for ARA devices. It consolidates the previously separate UIODMA implementations into one codebase, with the goal of maintaining a consistent user-space interface on x86 and ARM64 hosts.

## Features

- Unified UIODMA codebase for x86 and ARM64 platforms.
- Existing application-facing sysfs ABI and DMA-buffer mapping.
- PCIe MSI-based HIF notifications delivered to user space through an eventfd registered by the application.
- Support for coherent DMA buffers and streaming DMA mappings.
- PCI device support for ARA240 (1e58:0002) and ARA260 (1e58:0003).

## DMA Buffer Modes

The buffer backend depends on the selected source revision:

buffer_mode=auto       # ARM64 -> streaming; all other architectures -> coherent

buffer_mode=coherent   # Force coherent DMA buffers

buffer_mode=streaming  # Force streaming DMA buffers

## Build and Load

Prerequisites:

- Linux kernel headers for the running kernel
- GCC and build tools required for kernel module compilation

Build using the Makefile delivered with the driver and kernel headers for the running target kernel. A conventional out-of-tree kernel module build, if that Makefile supports it, is:

make -C /lib/modules/$(uname -r)/build M="$PWD" modules
sudo insmod ./uiodma.ko

or use modprobe after installing the module:
sudo modprobe uiodma

If the selected source implements buffer_mode, an example is:

bash
sudo modprobe uiodma buffer_mode=auto

## Version
1.0.0