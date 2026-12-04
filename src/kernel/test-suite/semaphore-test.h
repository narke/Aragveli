/*
 * Copyright (c) 2026 Konstantin Tcholokachvili
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

/* Must run from a kernel thread with the scheduler started. */
void test_semaphore_timeout(void);
