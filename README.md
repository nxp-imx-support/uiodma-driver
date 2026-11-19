<div align="center">

# UIODMA Driver

[![License badge](https://img.shields.io/badge/License-GPL--2.0--only-blue)](./LICENSE)
[![Kernel badge](https://img.shields.io/badge/Type-Out--of--tree_Kernel_Module-green)]()
[![Platform badge](https://img.shields.io/badge/Platform-x86_|_ARM-orange)]()

</div>

## Overview

The UIO DMA driver is an out-of-tree Linux kernel module for PCIe-connected ARA devices that enables userspace applications
to allocate, manage, and exchange DMA (Direct Memory Access) buffers with ARA devices through the UIO framework.
This unified driver consolidates the previously separate implementations for coherent and non-coherent memory 
systems into a single codebase, providing a consistent programming model across x86 and ARM64 platforms while 
maintaining compatibility with existing user-space applications.

### DMA Buffer Management for NPU

The UIO DMA driver enables:
- Zero-copy data transfer to supported ARA NPUs
- Efficient input tensor allocation
- Direct memory access for inference results
- Reduced latency for AI/ML pipelines

## Supported Devices

| Device | PCI vendor ID | PCI device ID |
| --- | --- | --- |
| ARA240 | `1e58` | `0002` |
| ARA260 | `1e58` | `0003` |

## Features

- Unified UIODMA implementation for x86/x86_64 and ARM64 platforms.
- Application-facing sysfs ABI and DMA-buffer mapping.
- PCIe MSI-based HIF notifications delivered through an `eventfd`
  registered by the user-space application.
- Coherent and streaming DMA buffer backends.
- Support for ARA240 and ARA260 PCIe devices.

## Repository Layout

```text
repository-root/
├── README.md
└── uiodma/
    ├── Makefile
    └── uiodma.c
```

The commands in this document are run from the repository root unless a
different working directory is explicitly shown.

## DMA Buffer Modes

The current unified driver supports the `buffer_mode` module parameter.

| Mode | Selection | Intended use |
| --- | --- | --- |
| `auto` | Selects `streaming` on ARM64 and `coherent` on other architectures. | Recommended default when the same deployment flow is used on x86/x86_64 and ARM64 systems. |
| `coherent` | Forces the coherent DMA buffer backend. | Recommended for cache-coherent hosts, including supported x86/x86_64 systems. |
| `streaming` | Forces the streaming DMA mapping backend. | Intended for ARM64 or other deployments that require streaming DMA mappings and explicit DMA ownership synchronization. |

If `buffer_mode` is not specified, the driver uses `auto`.

Example:

```bash
sudo modprobe uiodma buffer_mode=auto
```

## Cache synchronization
Selecting buffer_mode=streaming does not eliminate cache-synchronization requirements.

For streaming DMA mappings, CPU access and device DMA access must follow the ownership and synchronization rules implemented by the driver:

Before the device reads data written by the CPU, the buffer must be synchronized for device access.
Before the CPU reads data written by the device, the buffer must be synchronized for CPU access.
The CPU and device must not access the buffer concurrently unless the platform and driver explicitly support that access pattern.
Do not assume that a cached CPU mapping is automatically coherent with device DMA accesses when buffer_mode=streaming is selected.

## Build Instructions

### For x86 Platforms

```bash
cd uiodma/
make clean
make
```

### NXP i.MX cross-build

An i.MX cross-build requires:

- An NXP Yocto SDK generated for the target image and machine.
- The SDK environment setup script.
- A configured and built target kernel tree.
- A kernel configuration, compiler, ABI, and release matching the kernel
  installed on the target.
- `KERNEL_SRC` set to the target kernel build directory, not to the
  host's `/lib/modules/$(uname -r)/build` directory.

The kernel must be prepared and built before the external module is
compiled. In particular, the kernel build directory must contain the
generated configuration and symbol-version information required by
external modules.


### Cross-compiling for NXP i.MX

Source the environment setup script supplied by the NXP Yocto SDK.
The exact script name depends on the SDK release and target machine.

```bash
source /opt/<nxp-sdk>/environment-setup-<target-triplet>
```

Set `KERNEL_SRC` to the configured and built kernel directory used for
the target image:

```bash
export KERNEL_SRC=/absolute/path/to/kernel-build
```

From the repository root, build the module with:

```bash
cd uiodma
make clean
make KERNEL_SRC=<path-to-kernel-build-directory>
```

Copy `uiodma/uiodma.ko` to the target only after confirming that it was
built against the same kernel release and configuration used by the
target.

## Loading the module manually

Load the module directly from the repository:

```bash
cd uiodma
sudo insmod uiodma.ko buffer_mode=auto
```

Confirm that the module is loaded:

```bash
lsmod | grep '^uiodma'
```

Inspect driver messages:

```bash
sudo dmesg | tail -n 100
```

Unload the module:

```bash
sudo rmmod uiodma
```

## Compatibility

This README applies to the unified UIODMA implementation on kernel drivers branch `lf-6.18.54-2.2.0`.


## License

This driver is licensed under `GPL-2.0-only`.

This is an out-of-tree Linux kernel module. It must be rebuilt against
the applicable target kernel and maintained separately from the
mainline Linux kernel.