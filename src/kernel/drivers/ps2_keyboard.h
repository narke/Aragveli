/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <lib/types.h>

void keyboard_setup(void);

/*
 * Read into a kernel buffer: blocks until at least one byte is buffered, then
 * returns what is available, up to len (0 if len == 0).
 */
size_t keyboard_read(void *buf, size_t len);
void keyboard_push(char c);

/* Bytes buffered and readable without blocking. */
size_t keyboard_available(void);
