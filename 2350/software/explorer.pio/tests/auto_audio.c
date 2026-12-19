#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define MSX_MUSIC_PORT_REG 0x7c
#define MSX_MUSIC_PORT_DATA 0x7d
#define PSG_PORT_DATA 0x11
#define PSG_SAMPLE_RATE 44100
#define PSG_VOLUME_SHIFT 2
#define MSXSTEREO_SAMPLE_RATE 49716
#define SCC_AUDIO_BUFFER_SAMPLES 4
typedef int sn76489_t, sn76489_bus_t;
static struct { unsigned base_adr; bool active; } scc_instance = {0x9000, false};
static struct { unsigned status; } opna, *makoto_sh = &opna;
static int16_t pcm[10];
static struct payload { int16_t *bytes; } payload = {pcm};
static struct audio_buffer { struct payload *buffer; unsigned sample_count; } dma = {&payload, 0};
static int32_t opl4_prev_out[2];
static unsigned drains, clocks, fm_clocks;
static void auto_drain(void);
#define auto_update_irq() ((void)0)
#define opl4_audio_pool true
#define opl4_audio_started true
#define take_audio_buffer(p,b) (&dma)
#define give_audio_buffer(p,b) assert((b)->sample_count == SCC_AUDIO_BUFFER_SAMPLES)
#define opl4_handle_io_write(p,d) (((p)>=0xc4 && (p)<=0xc7) || (p)==0x7e || (p)==0x7f)
#define msxstereo_handle_io_write(p,d) (((p)&0xfe)==0x7c || ((p)&0xfe)==0xc0)
#define makoto_handle_io_write(p,d) ((p)>=0x14 && (p)<=0x17)
#define dual_psg_handle_io_write(p,d) (((p)&0xfe)==0x10)
#define dual_psg_write_ring_push(p,d) ((void)0)
#define sn76489_franky_write(b,p) ((void)0)
#define opl4_handle_io_read(p,d) opl4_handle_io_write(p,d)
#define msxstereo_handle_io_read(p,d) (((p)&0xfe)==0xc0)
#define makoto_handle_io_read(p,d) ((p)==0x16)
#define sn76489_franky_read(b,p,t,d) true
#define SCC_write(s,a,d) do { if ((a)==0x9000) (s)->active = ((d)==63); } while (0)
#define sfg_write(a,d) ((void)0)
#define sfg_read(b,a,d) (assert(!(b)), ((a)&0x3fff)==0x3ff1)
#define external_scc_read(a,d) ((a)==0x9000)
#define OPL4_Clock(c,o) do { ++clocks; (o)[0]=10; (o)[1]=20; } while (0)
#define OPNA_Clock(o) ((void)0)
#define OPNA_Read(i) 0
#define YMFM2413_Clock() (++fm_clocks, 12)
#define Y8950_Clock() 11
#define clamp_i16(s) (s)
#define ym2151_calc_stereo_sample(s,i) ((void)0)
#define scc_apply_gain(s) 0
#define PSG_calc(s) 0
#define sn76489_sample(s) 0
#define apply_audio_volume(s) (s)
#include "auto-production.h"

static void auto_drain(void)
{
    // One drain before acquiring the buffer, then one per frame.
    if (++drains == 5)
        assert(auto_audio_write(0x7f, 1));
}

int main(void)
{
    auto_state_t state = {0};
    auto_state = &state;
    uint8_t value;
    assert(!auto_audio_write(0xfc, 3) && !auto_audio_read(0xfc, &value));
    assert(auto_audio_write(0xc4, 1) && state.selected == AUTO_IDLE);
    assert(auto_audio_write(0xc5, 1) && state.selected == AUTO_OPL4);
    assert(auto_audio_read(0xc0, &value) && auto_audio_write(0x14, 1));
    assert(state.selected == AUTO_OPL4);
    assert(auto_audio_write(0x17, 1) && state.selected == AUTO_OPNA);
    assert(auto_audio_write(0x11, 1) && state.selected == AUTO_AY);
    assert(auto_audio_write(0x48, 1) && state.selected == AUTO_SN);
    assert(!auto_memory_read(0x4000, &value) && auto_memory_read(0x3ff1, &value));
    auto_memory_write(0x7ff6, 1);
    assert(auto_memory_read(0x7ff6, &value) && value == 1);
    auto_memory_write(0x7ff4, 0x20);
    assert(state.selected == AUTO_SN);
    auto_memory_write(0x7ff5, 0x10);
    assert(state.selected == AUTO_MSX_FM);
    auto_memory_write(0x7ff1, 1);
    assert(state.selected == AUTO_SFG);
    auto_memory_write(0x9800, 1);
    assert(state.selected == AUTO_SFG);
    auto_memory_write(0x9000, 63);
    auto_memory_write(0x9800, 1);
    assert(state.selected == AUTO_SCC);
    assert(auto_audio_write(0x7d, 1) && state.selected == AUTO_MSX_FM);
    assert(auto_audio_write(0xc1, 1) && state.selected == AUTO_MSX_FM);
    pcm[8] = pcm[9] = 999;
    auto_audio_service();
    assert(pcm[0] == 23 && pcm[6] == 5 && pcm[7] == 10);
    assert(pcm[8] == 999 && pcm[9] == 999 && clocks == 1);
    auto_audio_service();
    assert(pcm[0] == 10 && pcm[1] == 20 && clocks == 3);
    assert(pcm[8] == 999 && pcm[9] == 999);
    auto_audio_write(0x7d, 1);
    state.phase = fm_clocks = 0;
    for (int i = 0; i < 44100 / 4; ++i) auto_audio_service();
    assert(fm_clocks == 49716);
    puts("PASS: AUTO probes, switches, register-only access, rate and buffer bounds");
}
