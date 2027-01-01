// Native SMS session. Only the menu dispatcher can open the launcher.
// The Z80 runs the handshake. PicoVerse never decodes a management port.
#include "../../../../sms/input.h"
#include "../../../../sms/sound.h"
static sms_sound sms_dac;
static const uint8_t sms_client[] = {
#include "../../../../sms/launch.inc"
};
static sms_map sms;
static bool sms_open, sms_pending, sms_staged, sms_armed;
static volatile bool sms_live;
static uint8_t sms_volume;
static struct audio_buffer_pool *sms_pool;

static inline void sms_sound_writes(void) {
    uint16_t addr;
    uint8_t data;
    while (pio_try_get_io_write(&addr, &data)) {
        sms_output(&sms_dac,&sn_chip,addr,data);
    }
}

static void sms_audio(void) {
    while (!sms_live) tight_loop_contents();
    __dmb();
    for (;;) {
        sms_sound_writes();
        struct audio_buffer *buf = take_audio_buffer(sms_pool, false);
        if (!buf) continue;
        int16_t *dst = (int16_t *)buf->buffer->bytes;
        for (unsigned i=0; i<SCC_AUDIO_BUFFER_SAMPLES; ++i) {
            sms_sound_writes();
            int16_t sample = sms_sample(&sms_dac,&sn_chip);
            dst[2*i] = dst[2*i+1] = apply_audio_volume(sample);
        }
        buf->sample_count = SCC_AUDIO_BUFFER_SAMPLES;
        give_audio_buffer(sms_pool, buf);
    }
}

static bool sms_prepare_audio(bool fm) {
    // Keep menu-sized buffers so cancellation can return the pool to MP3.
    if (!rom_audio_handoff_pool) {
        mp3_init();
        rom_audio_handoff_pool = mp3_take_i2s_audio_pool();
    }
    if (!rom_audio_handoff_pool) return false;
    sms_dac = (sms_sound){0};
    if (fm) {
        sms_dac.fm = OPLL_new(MSX_MUSIC_CLOCK,MSX_MUSIC_SAMPLE_RATE);
        if (!sms_dac.fm) return false;
    }
    sms_pool = claim_rom_audio_handoff_pool();
    sn76489_reset(&sn_chip);
    // Install just the input-only PIO2 captor. No read SM, /WAIT or BUSDIR.
    msx_io_bus.pio_write = pio2;
    msx_io_bus.sm_io_write = 1;
    if (!msx_io_write_program_loaded) {
        msx_io_bus.offset_io_write = pio_add_program(pio2,&msx_io_write_captor_program);
        msx_io_write_program_loaded = true;
    }
    pio_sm_config cfg = msx_io_write_captor_program_get_default_config(msx_io_bus.offset_io_write);
    sm_config_set_in_pins(&cfg,PIN_A0);
    sm_config_set_in_shift(&cfg,false,false,32);
    sm_config_set_fifo_join(&cfg,PIO_FIFO_JOIN_RX);
    sm_config_set_jmp_pin(&cfg,PIN_WR);
    pio_sm_init(pio2,1,msx_io_bus.offset_io_write,&cfg);
    multicore_launch_core1(sms_audio);
    return true;
}

static void __attribute__((noinline)) sms_command(uint8_t cmd) {
    ctrl_ack_value = 0;
    if (cmd == SMS_OPEN && !sms_open) {
        uint16_t i = query_filtered_index();
        if (i >= total_record_count || filtered_indices[i] >= full_record_count) return;
        ROMRecord *rec = &records[filtered_indices[i]];
        if (!sms_board(mapper_code_from_record_byte(rec->Mapper)) ||
            (rec->Mapper & (FOLDER_FLAG | MP3_FLAG))) return;
        sms_open = true;
        ctrl_ack_value = 1;
    } else if (cmd == SMS_STAGE && sms_open && !sms_staged) {
        sms_pending = true;
    } else if (cmd == SMS_CLOSE) {
        if (sms_staged) {
            multicore_reset_core1();
            if (sms_dac.fm) OPLL_delete(sms_dac.fm);
            sms_dac = (sms_sound){0};
            rom_audio_handoff_pool = sms_pool;
            ctrl_audio_volume = sms_volume;
        }
        sms_open = sms_staged = sms_pending = sms_armed = false;
    }
}

static void __attribute__((noinline)) sms_stage(void) {
    sms_pending = false;
    uint16_t index = query_filtered_index();
    if (index >= total_record_count) return;
    uint16_t r = filtered_indices[index];
    if (r >= full_record_count) return;
    ROMRecord *rec = &records[r];
    uint8_t board = mapper_code_from_record_byte(rec->Mapper);
    if (!sms_board(board)) return;
    quiesce_mp3_core1_before_sd_work();
    const uint8_t *rom;
    uint32_t size = rec->Size;
    if (rec->Mapper & SOURCE_SD_FLAG) {
        if (!load_sd_image(r,size,0,true)) return;
        rom = sd_rom_region.ptr;
    } else {
        uint32_t limit = FLASH_STORE_SIZE - flash_store_base();
        if (rec->Offset < FLASH_ROM_AREA_OFFSET || rec->Offset > limit ||
            size > limit-rec->Offset) return;
        rom = flash_rom + rec->Offset;
    }
    if (!sms_image(&rom,&size)) return;
    sms_volume = ctrl_audio_volume;
    uint8_t profile = ctrl_audio_selection, psg = ctrl_psg_emulation;
    // Detail Run leaves the PVC query in place, even without a writable SD.
    // Space on the file list loads the saved settings directly.
    if (filter_query[11]) {
        process_load_options_request();
        board = mapper_code_from_record_byte(rec->Mapper);
    } else {
        board = (uint8_t)filter_query[4];
        if (!sms_board(board)) return;
        rec->Mapper = (rec->Mapper & SOURCE_SD_FLAG) | board;
        ctrl_audio_selection = (uint8_t)filter_query[2];
        ctrl_audio_volume = (uint8_t)filter_query[6];
    }
    bool fm = ctrl_audio_selection == AUDIO_PROFILE_MSX_MUSIC;
    ctrl_audio_selection = profile;
    ctrl_psg_emulation = psg;
    ctrl_ack_value = 0;
    if (!sms_board(board)) return;
    _Static_assert(CACHE_SIZE >= MENU_ROM_SIZE + 40960 + SMS_INPUT_COPY_SIZE, "SMS workspace");
    uint8_t *work = rom_sram + MENU_ROM_SIZE;
    uint8_t *copy = size <= SMS_INPUT_COPY_SIZE ? work+40960 : sd_rom_region.ptr;
    if (copy && (size<=SMS_INPUT_COPY_SIZE || sd_rom_region.size>=size))
        rom = sms_joystick(rom,size,copy,(sms_analysis *)work,board);
    sms_init(&sms,rom,size,board,work);
    if (!sms_prepare_audio(fm)) {
        ctrl_audio_volume = sms_volume;
        return;
    }
    process_save_last_selection_request();
    sms_staged = true;
    ctrl_ack_value = 1;
}

static void __attribute__((noinline)) __scratch_x("sms") sms_run(void) {
    // Called with the first 0000 read pending. Arm audio before releasing /WAIT.
    pio_sm_set_enabled(pio2,1,true);
    __dmb();
    sms_live = true;
    uint16_t a = 0;
    uint8_t v;
    for (;;) {
        pio_sm_put_blocking(msx_bus.pio,msx_bus.sm_read,pio_build_token(true,sms_read(&sms,a)));
        do {
            while (pio_try_get_write(&a,&v)) sms_write(&sms,a,v);
        } while (pio_sm_is_rx_fifo_empty(msx_bus.pio,msx_bus.sm_read));
        while (pio_try_get_write(&a,&v)) sms_write(&sms,a,v);
        a = (uint16_t)pio_sm_get(msx_bus.pio,msx_bus.sm_read);
    }
}
