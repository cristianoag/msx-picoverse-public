#pragma once
// Host stand-in for the Pico SDK pieces mp3.c uses.
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define GPIO_OUT 1
typedef unsigned int uint;
static inline void gpio_init(unsigned pin) { (void)pin; }
static inline void gpio_set_dir(unsigned pin, int dir) { (void)pin; (void)dir; }
static inline void gpio_put(unsigned pin, int value) { (void)pin; (void)value; }
static inline void sleep_us(uint64_t us) { (void)us; }
#define __mem_fence_release() ((void)0)
#define __mem_fence_acquire() ((void)0)
