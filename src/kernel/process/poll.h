/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <lib/types.h>

struct syscall_frame;

/* Wake every thread sleeping in poll(); safe from IRQ and tcpip context. */
void poll_wake_all(void);

uint32_t sys_poll(struct syscall_frame *frame);
