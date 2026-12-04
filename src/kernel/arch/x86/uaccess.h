/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <lib/types.h>

/*
 * Copies between kernel memory and the user address space described by the
 * page directory pd (physical). All return 0 on success, -1 on a bad address.
 */
int copy_user_byte(uint32_t pd, uint32_t uaddr, uint8_t *out);
int write_user_byte(uint32_t pd, uint32_t uaddr, uint8_t value);
int copy_user_string(uint32_t pd, uint32_t uaddr, char *dst, size_t maxlen);
int copy_user_u32(uint32_t pd, uint32_t uaddr, uint32_t *out);
int write_user_u32(uint32_t pd, uint32_t uaddr, uint32_t value);
int copy_from_user(uint32_t pd, void *dst, uint32_t uaddr, size_t length);
int copy_to_user(uint32_t pd, uint32_t uaddr, const void *src, size_t length);
