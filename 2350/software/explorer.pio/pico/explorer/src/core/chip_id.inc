// Board unique ID
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static void init_pico_chip_id(void) {
    pico_get_unique_board_id_string(pico_chip_id, sizeof(pico_chip_id));
    pico_chip_id[CTRL_CHIP_ID_SIZE - 1u] = '\0';
}
