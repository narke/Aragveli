#pragma once

#include <lib/c/stdbool.h>

void net_setup(void);
void net_wakeup(void);

/* False until the stack and at least one card are up. */
bool net_ready(void);
