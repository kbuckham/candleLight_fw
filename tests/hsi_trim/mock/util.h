#pragma once
#include <stdbool.h>
static inline bool disable_irq(void) { return true; }
static inline void restore_irq(bool b) { (void)b; }
