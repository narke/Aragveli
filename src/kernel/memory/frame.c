/*
 * Copyright (c) 2017 Konstantin Tcholokachvili
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <arch/x86-pc/bootstrap/multiboot.h>
#include <arch/x86/paging.h>
#include <arch/x86/spinlock.h>
#include <arch/x86/smp.h>
#include <lib/queue.h>
#include <lib/types.h>
#include <lib/c/string.h>
#include <lib/c/assert.h>
#include "frame.h"

/* EBDA, VGA memory and BIOS ROMs: not RAM, never hand these out. */
#define LEGACY_HOLE_START	0x9F000
#define LEGACY_HOLE_END		0x100000

typedef struct frame
{
	uint32_t address;
	uint32_t ref_count;
	LIST_ENTRY(frame) next;
} frame_t;

LIST_HEAD(, frame) free_frames;
static spinlock_t frame_lock = SPINLOCK_INIT;

extern char __kernel_start, __kernel_end;

static uint32_t physical_memory_start;
static uint32_t physical_memory_end;
static frame_t *frames_array;


status_t
frame_setup(size_t ram_size,
		struct vbe_mode_info *vbe_mode_info,
		paddr_t *identity_mapping_start,
		paddr_t *identity_mapping_end,
		paddr_t initrd_end)
{
	frame_t *frame;
	paddr_t frame_address;

#define FRAMES_ARRAY_ADDRSS PAGE_ALIGN_UP(initrd_end)

	LIST_INIT(&free_frames);

	ram_size = PAGE_ALIGN_DOWN(ram_size);

	// Update the addresses managed by the physical memory allocator
	*identity_mapping_start = PAGE_ALIGN_DOWN((paddr_t)VA2PA(&__kernel_start));
	*identity_mapping_end = FRAMES_ARRAY_ADDRSS
		+ PAGE_ALIGN_UP((ram_size >> PAGE_SHIFT) * sizeof(frame_t));
	/* One extra page for heap allocation-record metadata. */
	*identity_mapping_end = PAGE_ALIGN_UP(*identity_mapping_end) + PAGE_SIZE;

	// Is there enough memory to fit the kernel?
	if (*identity_mapping_end > ram_size)
		return -KERNEL_NO_MEMORY;

	/* The first page can't be allocated because it serves
	 * to indicate un unavailable page by return address 0 */
	physical_memory_start = PAGE_SIZE;
	physical_memory_end   = ram_size;

	/*
	 * Access the allocator metadata through the higher-half mapping so
	 * frame_alloc works after CR3 switches to a process page directory
	 * (process PDs do not keep the low identity map).
	 */
	frames_array = (frame_t *)PA2VA(FRAMES_ARRAY_ADDRSS);

	enum {RESERVED, HARDWARE, FREE, KERNEL} action;

	for (frame_address = 0, frame = frames_array;
		frame_address < physical_memory_end;
		frame_address += PAGE_SIZE, frame++)
	{
		memset(frame, 0, sizeof(frame_t));
		frame->address = frame_address;

		if (frame_address < physical_memory_start
			|| frame_address == AP_TRAMPOLINE_BASE
			|| (frame_address >= LEGACY_HOLE_START
			    && frame_address < LEGACY_HOLE_END))
		{
			action = RESERVED;
		}
		/* The image is loaded at 1 MiB; __kernel_start follows the boot code. */
		else if ((frame_address >= LEGACY_HOLE_END)
			&& (frame_address < *identity_mapping_end))
		{
			action = KERNEL;
		}
		else if((frame_address >= vbe_mode_info->framebuffer_addr)
			&& (frame_address < (vbe_mode_info->framebuffer_addr
				+ vbe_mode_info->pitch
				* vbe_mode_info->y_res)))
		{
			action = HARDWARE;
		}
		else
		{
			action = FREE;
		}

		switch (action)
		{
			case FREE:
				frame->ref_count = 0;
				LIST_INSERT_HEAD(&free_frames, frame, next);
				break;

			/*
			 * A nonzero count keeps frame_alloc_contiguous(), which
			 * scans the array rather than the free list, off them.
			 */
			case RESERVED:
			case HARDWARE:
			case KERNEL:
				frame->ref_count = 1;
				break;
		}
	}

	return KERNEL_OK;
}

static frame_t *
frame_at_address(paddr_t frame_address)
{
	if (frame_address & PAGE_MASK)
		return NULL;

	if ((frame_address < physical_memory_start)
		|| (frame_address >= physical_memory_end))
		return NULL;

	return frames_array + (frame_address >> PAGE_SHIFT);
}

paddr_t
frame_alloc(void)
{
	frame_t *frame;
	uint32_t flags = spinlock_lock_irqsave(&frame_lock);

	frame = LIST_FIRST(&free_frames);

	if (frame)
	{
		LIST_REMOVE(frame, next);
		assert(frame->ref_count == 0);
		frame->ref_count = 1;
	}

	spinlock_unlock_irqrestore(&frame_lock, flags);
	return frame ? frame->address : (paddr_t)NULL;
}

paddr_t
frame_alloc_contiguous(size_t nb_pages)
{
	paddr_t candidate;
	paddr_t result = (paddr_t)NULL;
	uint32_t flags;
	size_t i;

	if (nb_pages == 0)
		return (paddr_t)NULL;

	if (nb_pages == 1)
		return frame_alloc();

	flags = spinlock_lock_irqsave(&frame_lock);

	for (candidate = physical_memory_start;
		candidate + nb_pages * PAGE_SIZE <= physical_memory_end;
		candidate += PAGE_SIZE)
	{
		for (i = 0; i < nb_pages; i++)
		{
			frame_t *frame = frame_at_address(candidate + i * PAGE_SIZE);

			if (!frame || frame->ref_count != 0)
				break;
		}

		if (i < nb_pages)
			continue;

		for (i = 0; i < nb_pages; i++)
		{
			frame_t *frame = frame_at_address(candidate + i * PAGE_SIZE);

			LIST_REMOVE(frame, next);
			frame->ref_count = 1;
		}

		result = candidate;
		break;
	}

	spinlock_unlock_irqrestore(&frame_lock, flags);
	return result;
}

status_t
frame_free(paddr_t frame_address)
{
	status_t status = !KERNEL_OK;
	frame_t *frame = frame_at_address(frame_address);
	uint32_t flags;

	if (!frame)
		return -KERNEL_INVALID_VALUE;

	flags = spinlock_lock_irqsave(&frame_lock);

	assert(frame->ref_count > 0);

	if (--frame->ref_count == 0)
	{
		LIST_INSERT_HEAD(&free_frames, frame, next);
		status = KERNEL_OK;
	}

	spinlock_unlock_irqrestore(&frame_lock, flags);

	return status;
}

void
frame_free_contiguous(paddr_t base, size_t nb_pages)
{
	for (size_t i = 0; i < nb_pages; i++)
		frame_free(base + i * PAGE_SIZE);
}
