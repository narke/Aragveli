#pragma once

#include <lib/types.h>
#include <lib/queue.h>
#include <lib/status.h>

#define BLOCKDEV_NAME_MAX 16

struct block_device
{
	char     name[BLOCKDEV_NAME_MAX]; /* Flawfinder: ignore */
	uint32_t sector_size;
	uint32_t sector_count;
	/* Bumped whenever the medium goes away or is replaced. */
	volatile uint32_t media_gen;
	status_t (*read)(struct block_device *dev, uint32_t lba,
			void *buf, uint32_t count);
	status_t (*write)(struct block_device *dev, uint32_t lba,
			const void *buf, uint32_t count);
	/* Optional: flushes the device write cache. */
	status_t (*flush)(struct block_device *dev);
	void    *data;
	LIST_ENTRY(block_device) next;
};

status_t blockdev_register(struct block_device *dev);
struct block_device *blockdev_find(const char *name);
