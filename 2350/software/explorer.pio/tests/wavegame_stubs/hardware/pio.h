#pragma once
#include <stdbool.h>

#define pio0 0
#define pio1 1
#define pio2 2
static inline bool pio_sm_is_claimed(int pio, unsigned sm) { (void)pio; (void)sm; return false; }
static inline void pio_sm_unclaim(int pio, unsigned sm) { (void)pio; (void)sm; }
