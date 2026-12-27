// Puts in RAM the routines and tables used for each audio sample. In flash they
// competed for the cache with the reads of the game ROM.
#ifndef IN_RAM_H
#define IN_RAM_H
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#define IN_RAM(name) __not_in_flash_func(name)
#define TABLE_IN_RAM __not_in_flash("sound_tables")
#else
#define IN_RAM(name) name
#define TABLE_IN_RAM
#endif
#endif
