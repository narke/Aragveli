#pragma once

#include <lib/c/stdbool.h>

bool ohci_pci_probe(void);
void usb_wakeup(void);
void usb_setup(void);
void usb_tick(void);
void usb_msc_service(void);
bool usb_msc_pending(void);

/* Wait until the first MSC auto-mount finishes, or timeout_ms elapses.
 * Returns immediately if USB was not set up (no OHCI). */
void usb_wait_boot_ready(uint32_t timeout_ms);
void usb_notify_boot_ready(void);
