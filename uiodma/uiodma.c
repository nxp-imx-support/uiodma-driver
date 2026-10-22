/*
 * Copyright (C) 2021 Amazon, Inc or one of its affiliates
 * Copyright (c) 2021-25, Kinara, Inc.
 * Copyright 2026 NXP
 *
 * SPDX-License-Identifier: GPL-2.0
 *
 * Scope:
 *   - Preserve the existing UIODMA sysfs ABI.
 *   - Preserve the existing HIF MSI/eventfd path.
 *   - Use the coherent buffer backend on non-ARM64 builds.
 *   - Use the existing streaming/non-coherent buffer backend on ARM64 builds.
 */

#include <linux/version.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/sysfs.h>
#include <linux/eventfd.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/string.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 16, 0)
#define UIO_BIN_ATTR_RW const struct bin_attribute *
#else
#define UIO_BIN_ATTR_RW struct bin_attribute *
#endif

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 13, 0)
#define UIO_BIN_ATTR_MMAP const struct bin_attribute *
#else
#define UIO_BIN_ATTR_MMAP struct bin_attribute *
#endif

/* --- Supported ARA PCI IDs --- */
#define ARA_PCI_VENDOR_ID       0x1E58
#define ARA240_PCI_DEVICE_ID    0x0002
#define ARA260_PCI_DEVICE_ID    0x0003

static const struct pci_device_id uiodma_pci_ids[] = {
  { PCI_DEVICE(ARA_PCI_VENDOR_ID, ARA240_PCI_DEVICE_ID), },
  { PCI_DEVICE(ARA_PCI_VENDOR_ID, ARA260_PCI_DEVICE_ID), },
  { 0, }
};
MODULE_DEVICE_TABLE(pci, uiodma_pci_ids);

#define DEFAULT_UIODMA_SIZE (4 * SZ_1M)

struct uiodma {
  void *hostptr;
  dma_addr_t dmaaddr;
  struct eventfd_ctx *efd_ctx;
  bool streaming_buffer;
};

static ssize_t uiodma_dmaaddr_show(struct device *dev,
                                   struct device_attribute *attr, char *buf) {
  struct pci_dev *pdev = to_pci_dev(dev);
  struct uiodma *uiodma = pci_get_drvdata(pdev);

  return scnprintf(buf, PAGE_SIZE, "%llx\n",
                   (unsigned long long)uiodma->dmaaddr);
}

DEVICE_ATTR_RO(uiodma_dmaaddr);

static char *buffer_mode = "auto";
module_param(buffer_mode, charp, 0444);
MODULE_PARM_DESC(buffer_mode, "DMA buffer mode: auto, coherent, or streaming");

static int uiodma_select_buffer_mode(struct pci_dev *pdev, bool *streaming_buffer) {
  if (!buffer_mode || !strcmp(buffer_mode, "auto")) {
#ifdef CONFIG_ARM64
    *streaming_buffer = true;
#else
    *streaming_buffer = false;
#endif
  } else if (!strcmp(buffer_mode, "streaming")) {
    *streaming_buffer = true;
  } else if (!strcmp(buffer_mode, "coherent")) {
    *streaming_buffer = false;
  } else {
    dev_err(&pdev->dev,
            "Invalid buffer_mode='%s'; expected auto, coherent, or streaming\n",
            buffer_mode);
    return -EINVAL;
  }

  dev_info(&pdev->dev, "UIODMA buffer mode: requested=%s selected=%s\n",
           buffer_mode ? buffer_mode : "auto",
           *streaming_buffer ? "streaming" : "coherent");

  return 0;
}

static int uiodma_mmap(struct file *file, struct kobject *kobj,
                        UIO_BIN_ATTR_MMAP attr, struct vm_area_struct *vma) {
  struct pci_dev *pdev = to_pci_dev(kobj_to_dev(kobj));
  struct uiodma *uiodma = pci_get_drvdata(pdev);
  size_t size = vma->vm_end - vma->vm_start;

  if (!uiodma || !uiodma->hostptr)
    return -ENODEV;

  if (size > DEFAULT_UIODMA_SIZE)
    return -EINVAL;

  if (!uiodma->streaming_buffer) {
    return dma_mmap_coherent(&pdev->dev, vma, uiodma->hostptr,
                             uiodma->dmaaddr, size);
  }

  /*
   * ARM streaming-buffer.
   */
  vma->vm_pgoff = virt_to_phys(uiodma->hostptr) >> PAGE_SHIFT;

  return remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff, size,
                         vma->vm_page_prot);
}

static ssize_t uiodma_read(struct file *file, struct kobject *kobj,
                           UIO_BIN_ATTR_RW  attr, char *buf,
                           loff_t offset, size_t size) {
  struct pci_dev *pdev = to_pci_dev(kobj_to_dev(kobj));
  struct uiodma *uiodma = pci_get_drvdata(pdev);
  u32 cache_management;
  size_t avail;

  if (!uiodma)
    return -ENODEV;

  cache_management = uiodma->streaming_buffer ? 1 : 0;

  if (offset >= sizeof(cache_management))
    return 0;

  avail = sizeof(cache_management) - offset;
  if (size > avail)
    size = avail;

  memcpy(buf, ((u8 *)&cache_management) + offset, size);
  return size;
}

/* write an eventfd fd to /sys/.../uiodma for HIF events. */
static ssize_t uiodma_write(struct file *file, struct kobject *kobj,
                            UIO_BIN_ATTR_RW  attr, char *buf,
                            loff_t offset, size_t size) {
  struct pci_dev *pdev = to_pci_dev(kobj_to_dev(kobj));
  struct uiodma *uiodma = pci_get_drvdata(pdev);
  struct eventfd_ctx *new_ctx;
  int eventfd_fd;

  if (!uiodma)
    return -ENODEV;

  if (size < sizeof(eventfd_fd))
    return -EINVAL;

  memcpy(&eventfd_fd, buf, sizeof(eventfd_fd));
  new_ctx = eventfd_ctx_fdget(eventfd_fd);
  if (IS_ERR(new_ctx))
    return PTR_ERR(new_ctx);

  if (uiodma->efd_ctx)
    eventfd_ctx_put(uiodma->efd_ctx);

  uiodma->efd_ctx = new_ctx;
  return size;
}

static const struct attribute *uiodma_attrs[] = {
  &dev_attr_uiodma_dmaaddr.attr,
  NULL,
};

static const struct bin_attribute uiodma_bin_attr = {
  .attr = {
    .name = "uiodma",
    .mode = 0600,
  },
  .size = DEFAULT_UIODMA_SIZE,
  .mmap = uiodma_mmap,
  .read = uiodma_read,
  .write = uiodma_write,
};

static irqreturn_t uiodma_btm_irq_handler(int irq, void *pdata) {
  struct uiodma *uiodma = pdata;

  if (uiodma && uiodma->efd_ctx) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 8, 0)
    eventfd_signal(uiodma->efd_ctx);
#else
    eventfd_signal(uiodma->efd_ctx, 1);
#endif
    return IRQ_HANDLED;
  }

  return IRQ_NONE;
}

static irqreturn_t uiodma_top_irq_handler(int irq, void *pdata) {
  return IRQ_WAKE_THREAD;
}

static int uiodma_assign_bars(struct pci_dev *pdev) {
  int i;
  int ret;

  for (i = 0; i < 3; i++) {
    int bar_idx = i * 2;
    struct resource *res = &pdev->resource[bar_idx];

    if (!res->parent) {
      ret = pci_assign_resource(pdev, bar_idx);
      if (ret) {
        dev_err(&pdev->dev, "Could not assign address to BAR %d\n", bar_idx);
        return ret;
      }
    }
  }

  return 0;
}

static int uiodma_setup_dma_mask(struct pci_dev *pdev) {
  int ret;

  ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
  if (!ret)
    return 0;

  dev_info(&pdev->dev, "64 bit DMA not supported; trying 32 bit\n");

  ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
  if (ret) {
    dev_err(&pdev->dev,
            "Neither 64 bit nor 32 bit DMA is supported\n");
    return ret;
  }

  return 0;
}

static int uiodma_alloc_buffer(struct pci_dev *pdev, struct uiodma *uiodma) {
  if (!uiodma->streaming_buffer) {
    uiodma->hostptr = dma_alloc_coherent(&pdev->dev, DEFAULT_UIODMA_SIZE,
                                         &uiodma->dmaaddr, GFP_KERNEL);
    if (!uiodma->hostptr)
      return -ENOMEM;

    return 0;
  }

  /* ARM streaming/non-coherent allocation */
  uiodma->hostptr = kzalloc(DEFAULT_UIODMA_SIZE, GFP_KERNEL);
  if (!uiodma->hostptr)
    return -ENOMEM;

  uiodma->dmaaddr = dma_map_single(&pdev->dev, uiodma->hostptr,
                                   DEFAULT_UIODMA_SIZE, DMA_BIDIRECTIONAL);
  if (dma_mapping_error(&pdev->dev, uiodma->dmaaddr)) {
    dev_err(&pdev->dev, "Couldn't map the streaming DMA buffer\n");
    kfree(uiodma->hostptr);
    uiodma->hostptr = NULL;
    return -ENOMEM;
  }

  return 0;
}

static void uiodma_free_buffer(struct pci_dev *pdev, struct uiodma *uiodma) {
  if (!uiodma || !uiodma->hostptr)
    return;

  if (uiodma->streaming_buffer) {
    dma_unmap_single(&pdev->dev, uiodma->dmaaddr, DEFAULT_UIODMA_SIZE,
                     DMA_BIDIRECTIONAL);
    kfree(uiodma->hostptr);
  } else {
    dma_free_coherent(&pdev->dev, DEFAULT_UIODMA_SIZE,
                      uiodma->hostptr, uiodma->dmaaddr);
  }

  uiodma->hostptr = NULL;
}

static int uiodma_probe(struct pci_dev *pdev, const struct pci_device_id *id) {
  struct uiodma *uiodma;
  int ret;
  bool irq_requested = false;

  ret = uiodma_assign_bars(pdev);
  if (ret)
    return ret;

  ret = pci_enable_device(pdev);
  if (ret) {
    dev_err(&pdev->dev, "Could not enable the PCI device: %d\n", ret);
    return ret;
  }

  ret = uiodma_setup_dma_mask(pdev);
  if (ret)
    goto err_disable_device;

  pci_set_master(pdev);

  ret = pci_alloc_irq_vectors(pdev, 1, 32, PCI_IRQ_MSI);
  if (ret < 0) {
    dev_err(&pdev->dev, "could not alloc irq vectors %d\n", ret);
    goto err_clear_master;
  }

  uiodma = kzalloc(sizeof(*uiodma), GFP_KERNEL);
  if (!uiodma) {
    ret = -ENOMEM;
    goto err_free_vectors;
  }

  ret = uiodma_select_buffer_mode(pdev, &uiodma->streaming_buffer);
  if (ret)
    goto err_free_uiodma;

  ret = request_threaded_irq(pdev->irq,
                             uiodma_top_irq_handler,
                             uiodma_btm_irq_handler,
                             IRQF_SHARED, "uiodma_efd_irq", uiodma);
  if (ret) {
    dev_err(&pdev->dev, "could not request irq=%d, ret=%d\n",
            pdev->irq, ret);
    goto err_free_uiodma;
  }
  irq_requested = true;

  ret = uiodma_alloc_buffer(pdev, uiodma);
  if (ret) {
    dev_err(&pdev->dev, "Couldn't allocate/map the UIODMA buffer: %d\n", ret);
    goto err_free_irq;
  }

  ret = sysfs_create_files(&pdev->dev.kobj, uiodma_attrs);
  if (ret) {
    dev_err(&pdev->dev, "Couldn't create UIODMA sysfs attributes: %d\n", ret);
    goto err_free_buffer;
  }

  ret = sysfs_create_bin_file(&pdev->dev.kobj, &uiodma_bin_attr);
  if (ret) {
    dev_err(&pdev->dev, "Couldn't create the uiodma binary attribute: %d\n",
            ret);
    goto err_remove_files;
  }

  pci_set_drvdata(pdev, uiodma);

  dev_info(&pdev->dev,
           "uiodma Phase-1A loaded: buffer=%s size=%u HIF-IRQ=enabled\n",
           uiodma->streaming_buffer ? "streaming" : "coherent",
           DEFAULT_UIODMA_SIZE);

  return 0;

err_remove_files:
  sysfs_remove_files(&pdev->dev.kobj, uiodma_attrs);
err_free_buffer:
  uiodma_free_buffer(pdev, uiodma);
err_free_irq:
  if (irq_requested)
    free_irq(pdev->irq, uiodma);
err_free_uiodma:
  kfree(uiodma);
err_free_vectors:
  pci_free_irq_vectors(pdev);
err_clear_master:
  pci_clear_master(pdev);
err_disable_device:
  pci_disable_device(pdev);
  return ret;
}

static void uiodma_remove(struct pci_dev *pdev) {
  struct uiodma *uiodma = pci_get_drvdata(pdev);

  if (!uiodma)
    return;

  sysfs_remove_bin_file(&pdev->dev.kobj, &uiodma_bin_attr);
  sysfs_remove_files(&pdev->dev.kobj, uiodma_attrs);

  free_irq(pdev->irq, uiodma);

  if (uiodma->efd_ctx) {
    eventfd_ctx_put(uiodma->efd_ctx);
    uiodma->efd_ctx = NULL;
  }

  uiodma_free_buffer(pdev, uiodma);

  kfree(uiodma);
  pci_set_drvdata(pdev, NULL);

  pci_clear_master(pdev);
  pci_free_irq_vectors(pdev);
  pci_disable_device(pdev);
}

static struct pci_driver uiodma_driver = {
  .name = "uiodma",
  .id_table = uiodma_pci_ids,
  .probe = uiodma_probe,
  .remove = uiodma_remove,
};

module_pci_driver(uiodma_driver);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("UIODMA integrated Driver");
