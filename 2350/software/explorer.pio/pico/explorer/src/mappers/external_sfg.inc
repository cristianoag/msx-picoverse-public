// External SFG bus
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static inline void __not_in_flash_func(sfg_write)(uint16_t addr, uint8_t data)
{
    switch (addr & 0x3FFFu)
    {
        case 0x3FF0u:
            ym2151_select_register(data);
            break;
        case 0x3FF1u:
            ym2151_write_register_data(data);
            break;
        case 0x3FF3u:
            ym2151_midi_irq_vector = data;
            break;
        case 0x3FF4u:
            ym2151_irq_vector = data;
            break;
        case 0x3FF5u:
            ym2151_midi_status |= 0x01u;
            break;
        case 0x3FF6u:
            ym2151_midi_status = 0x03u;
            break;
    }
}

static inline bool __not_in_flash_func(sfg_read)(const uint8_t *bios_base, uint16_t addr, uint8_t *data)
{
    switch (addr & 0x3FFFu)
    {
        case 0x3FF0u:
            *data = 0xFFu;
            return true;
        case 0x3FF1u:
            *data = ym2151_read_status();
            return true;
        case 0x3FF2u:
            *data = 0xFFu;
            return true;
        case 0x3FF5u:
            *data = 0xFFu;
            return true;
        case 0x3FF6u:
            *data = ym2151_midi_status;
            return true;
    }

    if (!bios_base) // AUTO exposes only the registers above.
        return false;

    if ((addr & 0x3F80u) == 0x3F80u)
    {
        *data = 0xFFu;
        return true;
    }

    *data = bios_base[addr & (SFG_BIOS_VARIANT_SIZE - 1u)];
    return true;
}

// Drain every pending MSX write from the capture FIFO and apply it to the
// active subslot (game mapper in subslot 0, SFG surface in subslot 1). This is
// called both before AND after dequeuing a read address so the read response
// always reflects the most recent bank/subslot state: a bank-switch or ENASLT
// (0xFFFF) write can land between the top-of-loop drain and the read dequeue,
// and servicing the read with the stale state routes the access to the wrong
// bank/device, returning a single corrupt byte. banked8_loop (the plain ASCII8
// path) already re-drains after dequeuing the read; the combined SFG loop must
// do the same or odd-paced ASCII8 games freeze after some time.
static inline void __not_in_flash_func(external_sfg_drain_writes)(external_scc_game_t *game, uint8_t *subslot_reg)
{
    uint16_t waddr;
    uint8_t wdata;
    while (pio_try_get_write(&waddr, &wdata))
    {
        if (waddr == 0xFFFFu)
        {
            *subslot_reg = wdata;
            continue;
        }

        uint8_t page = (waddr >> 14) & 0x03u;
        uint8_t active_subslot = (*subslot_reg >> (page * 2)) & 0x03u;
        if (active_subslot == 0)
            external_scc_game_write(game, waddr, wdata);
        else if (active_subslot == 1)
            sfg_write(waddr, wdata);
    }
}
