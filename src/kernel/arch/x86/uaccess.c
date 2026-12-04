/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <lib/c/string.h>
#include <memory/frame.h>
#include "paging.h"
#include "uaccess.h"

/* Kernel address of user byte user_address, or NULL if it is not mapped. */
static uint8_t *
user_ptr(uint32_t page_directory, uint32_t user_address)
{
	uint32_t frame;

	if (user_address >= KERNEL_VIRTUAL_BASE)
	{
		return NULL;
	}

	frame = page_lookup(page_directory, user_address);

	if (!frame)
	{
		return NULL;
	}

	return (uint8_t *)PA2VA(frame & ~(uint32_t)PAGE_MASK) + (user_address & PAGE_MASK);
}

int
copy_user_byte(uint32_t page_directory, uint32_t user_address, uint8_t *out)
{
	uint8_t *p = user_ptr(page_directory, user_address);

	if (!p)
	{
		return -1;
	}

	*out = *p;
	return 0;
}

int
write_user_byte(uint32_t page_directory, uint32_t user_address, uint8_t value)
{
	uint8_t *p = user_ptr(page_directory, user_address);

	if (!p)
	{
		return -1;
	}

	*p = value;
	return 0;
}

int
copy_user_string(uint32_t page_directory, uint32_t user_address, char *dst, size_t maxlen)
{
	size_t i;

	if (!user_address || !dst || maxlen == 0)
	{
		return -1;
	}

	for (i = 0; i < maxlen; i++)
	{
		uint8_t b;

		if (copy_user_byte(page_directory, user_address + i, &b) != 0)
		{
			return -1;
		}

		dst[i] = (char)b;

		if (b == '\0')
		{
			return 0;
		}
	}

	return -1;	/* not NUL-terminated within maxlen */
}

int
copy_user_u32(uint32_t page_directory, uint32_t user_address, uint32_t *out)
{
	return copy_from_user(page_directory, out, user_address, sizeof(*out));
}

int
write_user_u32(uint32_t page_directory, uint32_t user_address, uint32_t value)
{
	return copy_to_user(page_directory, user_address, &value, sizeof(value));
}

/* One page-bounded chunk at a time: pages need not be physically contiguous. */
int
copy_from_user(uint32_t page_directory, void *dst, uint32_t user_address, size_t length)
{
	uint8_t *d = dst;

	if (!dst || length == 0)
	{
		return -1;
	}

	if (user_address + length < user_address)
	{
		return -1;
	}

	while (length > 0)
	{
		size_t chunk = PAGE_SIZE - (user_address & PAGE_MASK);
		uint8_t *src = user_ptr(page_directory, user_address);

		if (!src)
		{
			return -1;
		}

		if (chunk > length)
		{
			chunk = length;
		}

		memcpy_s(d, chunk, src, chunk);
		d += chunk;
		user_address += chunk;
		length -= chunk;
	}

	return 0;
}

int
copy_to_user(uint32_t page_directory, uint32_t user_address, const void *src, size_t length)
{
	const uint8_t *s = src;

	if (!src || length == 0)
	{
		return -1;
	}

	if (user_address + length < user_address)
	{
		return -1;
	}

	while (length > 0)
	{
		size_t chunk = PAGE_SIZE - (user_address & PAGE_MASK);
		uint8_t *dst = user_ptr(page_directory, user_address);

		if (!dst)
		{
			return -1;
		}

		if (chunk > length)
		{
			chunk = length;
		}

		memcpy_s(dst, chunk, s, chunk);
		s += chunk;
		user_address += chunk;
		length -= chunk;
	}

	return 0;
}
