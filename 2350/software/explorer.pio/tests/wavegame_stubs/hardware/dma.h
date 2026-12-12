#pragma once
#include <stdbool.h>

#define NUM_DMA_CHANNELS 16
static inline bool dma_channel_is_claimed(int ch) { (void)ch; return false; }
static inline void dma_channel_abort(int ch) { (void)ch; }
static inline void dma_irqn_set_channel_enabled(int irq, int ch, bool enabled) { (void)irq; (void)ch; (void)enabled; }
static inline void dma_channel_unclaim(int ch) { (void)ch; }
