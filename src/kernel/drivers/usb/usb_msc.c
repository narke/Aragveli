#include <lib/c/stdio.h>
#include <lib/c/stdlib.h>
#include <lib/c/string.h>
#include <drivers/blockdev.h>
#include <fs/vfs.h>
#include <process/mutex.h>
#include <process/semaphore.h>
#include <process/thread.h>
#include "tusb.h"
#include "usb.h"

#define MSC_SECTOR_SIZE    512
#define MSC_BOUNCE_SECTORS 8
#define MSC_MAX_LUNS       CFG_TUH_MSC_MAXLUN
#define MSC_TIMEOUT_TICKS  500	/* 5 s at the 100 Hz PIT */
#define SCSI_CMD_SYNCHRONIZE_CACHE_10 0x35

extern volatile uint32_t g_pit_ticks;

enum msc_op
{
	MSC_OP_READ,
	MSC_OP_WRITE,
	MSC_OP_SYNC,
};

struct msc_slot
{
	struct block_device dev;
	uint8_t             dev_addr;
	uint8_t             lun;
	bool                registered;
	bool                active;
};

struct msc_request
{
	uint8_t       dev_addr;
	uint8_t       lun;
	uint32_t      lba;
	uint16_t      count;
	uint8_t       op;
	uint32_t      deadline;	/* g_pit_ticks value */
	volatile bool ok;
};

static struct msc_slot slots[MSC_MAX_LUNS];
static bool msc_inited;
static uint8_t *bounce;
static mutex_t *msc_lock;
static mutex_t *msc_mount_lock;
static semaphore_t *msc_done;
static struct msc_request *volatile pending;
static volatile uint32_t pending_deadline;
/* Only the usb thread touches these. */
static struct msc_request *inflight;
static uintptr_t inflight_tag;
static volatile uint32_t inflight_deadline;
static volatile bool inflight_busy;
static uintptr_t next_tag;

static void msc_umount_thread(uint32_t arg);

static bool
msc_expired(uint32_t deadline)
{
	return (int32_t)(g_pit_ticks - deadline) >= 0;
}

static void
msc_finish(struct msc_request *req, bool ok)
{
	req->ok = ok;
	semaphore_up(msc_done);
}

/*
 * A timed-out transfer may still be using the bounce buffer, so every LUN of
 * the device stops accepting I/O until it is plugged in again.
 */
static void
msc_fail_device(uint8_t dev_addr)
{
	for (uint8_t i = 0; i < MSC_MAX_LUNS; i++)
	{
		if (slots[i].registered && slots[i].dev_addr == dev_addr)
		{
			slots[i].active = false;
			slots[i].dev.media_gen++;
		}
	}
}

static bool
msc_complete(uint8_t dev_addr, const tuh_msc_complete_data_t *cb_data)
{
	struct msc_request *req = inflight;

	(void)dev_addr;

	/* Late completion of a request that already timed out */
	if (req == NULL || cb_data->user_arg != inflight_tag)
	{
		return true;
	}

	inflight = NULL;
	inflight_busy = false;

	/* Devices without a write cache may reject SYNCHRONIZE CACHE. */
	msc_finish(req, req->op == MSC_OP_SYNC
			|| cb_data->csw->status == MSC_CSW_STATUS_PASSED);

	return true;
}

bool
usb_msc_pending(void)
{
	return pending != NULL
		|| (inflight_busy && msc_expired(inflight_deadline));
}

static bool
msc_submit(struct msc_request *req, uintptr_t tag)
{
	msc_cbw_t cbw;

	switch (req->op)
	{
		case MSC_OP_WRITE:
			return tuh_msc_write10(req->dev_addr, req->lun, bounce,
					req->lba, req->count, msc_complete, tag);
		case MSC_OP_READ:
			return tuh_msc_read10(req->dev_addr, req->lun, bounce,
					req->lba, req->count, msc_complete, tag);
		default:
			memset(&cbw, 0, sizeof(cbw));
			cbw.signature = MSC_CBW_SIGNATURE;
			cbw.tag       = 0x54555342; /* "TUSB" */
			cbw.lun       = req->lun;
			cbw.cmd_len   = 10;
			cbw.command[0] = SCSI_CMD_SYNCHRONIZE_CACHE_10;
			return tuh_msc_scsi_command(req->dev_addr, &cbw, NULL,
					msc_complete, tag);
	}
}

/* Runs in the usb thread only, so TinyUSB is never entered concurrently */
void
usb_msc_service(void)
{
	struct msc_request *req = inflight;

	if (req != NULL && msc_expired(inflight_deadline))
	{
		kprintf("USB storage: request timed out\n");
		inflight = NULL;
		inflight_busy = false;
		msc_fail_device(req->dev_addr);

		/* The controller may still DMA into the old buffer: leak it. */
		uint8_t *fresh = malloc(MSC_BOUNCE_SECTORS * MSC_SECTOR_SIZE);

		if (fresh)
		{
			bounce = fresh;
		}

		if (slots[0].registered && slots[0].dev_addr == req->dev_addr)
		{
			thread_kernel_create("usb-umount", msc_umount_thread, NULL);
		}

		msc_finish(req, false);
	}

	req = pending;

	if (req == NULL)
	{
		return;
	}

	if (!tuh_msc_mounted(req->dev_addr) || msc_expired(pending_deadline))
	{
		pending = NULL;
		msc_finish(req, false);
		return;
	}

	if (!tuh_msc_ready(req->dev_addr))
	{
		return;
	}

	pending = NULL;
	inflight = req;
	inflight_tag = ++next_tag;
	inflight_deadline = g_pit_ticks + MSC_TIMEOUT_TICKS;
	inflight_busy = true;

	if (!msc_submit(req, inflight_tag))
	{
		inflight = NULL;
		inflight_busy = false;
		msc_finish(req, false);
	}
}

/* Hands req to the usb thread and waits for its completion or timeout. */
static bool
msc_run(struct msc_request *req)
{
	req->ok = false;
	pending_deadline = g_pit_ticks + MSC_TIMEOUT_TICKS;
	pending = req;
	usb_wakeup();
	semaphore_down(msc_done);
	return req->ok;
}

static status_t
msc_transfer(struct msc_slot *slot, uint32_t lba, uint8_t *dst,
		const uint8_t *src, uint32_t count, bool write)
{
	status_t status = KERNEL_OK;

	if (lba >= slot->dev.sector_count ||
	    count > slot->dev.sector_count - lba)
	{
		return -KERNEL_INVALID_VALUE;
	}

	mutex_lock(msc_lock);

	while (count > 0)
	{
		uint16_t n = (uint16_t)(count < MSC_BOUNCE_SECTORS ? count : MSC_BOUNCE_SECTORS);
		size_t len = n * MSC_SECTOR_SIZE;
		struct msc_request req = {
			.dev_addr = slot->dev_addr,
			.lun      = slot->lun,
			.lba      = lba,
			.count    = n,
			.op       = write ? MSC_OP_WRITE : MSC_OP_READ,
		};

		if (req.dev_addr == 0 || !slot->active)
		{
			status = -KERNEL_NO_SUCH_DEVICE;
			break;
		}

		if (write)
		{
			memcpy(bounce, src, len);
		}

		if (!msc_run(&req))
		{
			status = -KERNEL_INTERNAL_FATAL_ERROR;
			break;
		}

		if (write)
		{
			src += len;
		}
		else
		{
			memcpy(dst, bounce, len);
			dst += len;
		}

		lba += n;
		count -= n;
	}

	mutex_unlock(msc_lock);

	return status;
}

static status_t
msc_read(struct block_device *dev, uint32_t lba, void *buf, uint32_t count)
{
	return msc_transfer(dev->data, lba, buf, NULL, count, false);
}

static status_t
msc_write(struct block_device *dev, uint32_t lba, const void *buf,
		uint32_t count)
{
	return msc_transfer(dev->data, lba, NULL, buf, count, true);
}

static status_t
msc_flush(struct block_device *dev)
{
	struct msc_slot *slot = dev->data;
	status_t status = KERNEL_OK;
	struct msc_request req = {
		.lun = slot->lun,
		.op  = MSC_OP_SYNC,
	};

	mutex_lock(msc_lock);
	req.dev_addr = slot->dev_addr;

	if (req.dev_addr == 0 || !slot->active)
	{
		status = -KERNEL_NO_SUCH_DEVICE;
	}
	else if (!msc_run(&req))
	{
		status = -KERNEL_INTERNAL_FATAL_ERROR;
	}

	mutex_unlock(msc_lock);
	return status;
}

static bool
msc_ensure_inited(void)
{
	if (msc_inited)
	{
		return true;
	}

	bounce         = malloc(MSC_BOUNCE_SECTORS * MSC_SECTOR_SIZE);
	msc_lock       = mutex_create();
	msc_done       = semaphore_create(0);
	msc_mount_lock = mutex_create();

	if (!bounce || !msc_lock || !msc_done || !msc_mount_lock)
	{
		return false;
	}

	msc_inited = true;
	return true;
}

static void
msc_slot_name(char *name, size_t n, uint8_t lun)
{
	/* "usb0" .. "usb9" — MSC_MAX_LUNS is small */
	if (n < 5)
	{
		return;
	}

	name[0] = 'u';
	name[1] = 's';
	name[2] = 'b';
	name[3] = (char)('0' + lun);
	name[4] = '\0';
}

static void
msc_mount_thread(uint32_t arg)
{
	(void)arg;

	mutex_lock(msc_mount_lock);

	// A previous stick may still be mounted if its removal unmount was busy
	status_t status = vfs_umount("/mnt/usb");

	if (status == KERNEL_OK || status == -KERNEL_NO_SUCH_FILE_OR_FOLDER)
	{
		status = vfs_create("/", "/mnt/usb", VFS_NODE_DIRECTORY);
	}

	if (status == KERNEL_OK || status == -KERNEL_FILE_ALREADY_EXISTS)
	{
		status = vfs_mount("usb0", "/mnt/usb", "fatfs", NULL);
	}

	if (status == KERNEL_OK)
	{
		kprintf("usb0 mounted on /mnt/usb\n");
	}
	else if (status == -KERNEL_BUSY)
	{
		/* The stale volume fails all I/O: its medium generation changed. */
		kprintf("mount usb0: previous /mnt/usb still in use, "
				"unmount it first\n");
	}
	else
	{
		kprintf("mount usb0 on /mnt/usb failed: %d\n", status);
	}

	mutex_unlock(msc_mount_lock);
	usb_notify_boot_ready();
	thread_exit();
}

static void
msc_umount_thread(uint32_t arg)
{
	(void)arg;

	mutex_lock(msc_mount_lock);

	// Skip if LUN 0 was plugged in again before this thread ran
	if (!slots[0].active)
	{
		status_t status = vfs_umount("/mnt/usb");

		if (status == KERNEL_OK)
		{
			kprintf("usb0 unmounted from /mnt/usb\n");
		}
		else if (status != -KERNEL_NO_SUCH_FILE_OR_FOLDER)
		{
			kprintf("umount /mnt/usb failed: %d\n", status);
		}
	}

	mutex_unlock(msc_mount_lock);
	thread_exit();
}

void
tuh_msc_mount_cb(uint8_t dev_addr)
{
	uint8_t maxlun;
	bool mount_lun0 = false;

	if (!msc_ensure_inited())
	{
		return;
	}

	maxlun = tuh_msc_get_maxlun(dev_addr);
	if (maxlun > MSC_MAX_LUNS)
	{
		maxlun = MSC_MAX_LUNS;
	}

	for (uint8_t lun = 0; lun < maxlun; lun++)
	{
		uint32_t block_size = tuh_msc_get_block_size(dev_addr, lun);
		struct msc_slot *slot = &slots[lun];

		if (block_size != MSC_SECTOR_SIZE)
		{
			kprintf("USB storage LUN %u: unsupported block size %lu\n",
					lun, block_size);
			continue;
		}

		if (!slot->registered)
		{
			msc_slot_name(slot->dev.name, sizeof(slot->dev.name), lun);
			slot->dev.sector_size = MSC_SECTOR_SIZE;
			slot->dev.read  = msc_read;
			slot->dev.write = msc_write;
			slot->dev.flush = msc_flush;
			slot->dev.data  = slot;
			slot->lun = lun;
			blockdev_register(&slot->dev);
			slot->registered = true;
		}

		/* A FatFs volume still bound to the previous medium must not see this one. */
		slot->dev.media_gen++;
		slot->dev_addr = dev_addr;
		slot->dev.sector_count = tuh_msc_get_block_count(dev_addr, lun);
		slot->active = true;

		kprintf("USB storage %s: %lu sectors (LUN %u)\n",
				slot->dev.name, slot->dev.sector_count, lun);

		if (lun == 0)
		{
			mount_lun0 = true;
		}
	}

	// vfs_mount() reads sectors, which needs this (usb) thread to be free
	if (mount_lun0)
	{
		thread_kernel_create("usb-mount", msc_mount_thread, NULL);
	}
}

void
tuh_msc_umount_cb(uint8_t dev_addr)
{
	bool had_lun0 = false;

	for (uint8_t i = 0; i < MSC_MAX_LUNS; i++)
	{
		/* Also matches LUNs already failed by a timeout */
		if (slots[i].registered && slots[i].dev_addr == dev_addr)
		{
			if (i == 0)
			{
				had_lun0 = true;
			}

			slots[i].dev_addr = 0;
			slots[i].active = false;
			slots[i].dev.media_gen++;
		}
	}

	if (inflight != NULL && inflight->dev_addr == dev_addr)
	{
		struct msc_request *req = inflight;

		inflight = NULL;
		inflight_busy = false;
		msc_finish(req, false);
	}

	kprintf("USB storage removed\n");

	// vfs_umount() takes VFS locks: keep it out of the usb thread
	if (had_lun0 && msc_inited)
	{
		thread_kernel_create("usb-umount", msc_umount_thread, NULL);
	}
}
