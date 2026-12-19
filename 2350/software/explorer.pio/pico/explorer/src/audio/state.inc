// Audio engine state and forward declarations
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// SCC emulation state + I2S audio
//
// SCC output headroom: a channel peaks at volume(15) * wave(-128) = -1920, so
// all five channels together span +/-9600.  The old 4x shift mapped that to
// +/-38400 and hard-clipped everything above 32767, which turned a sustained
// loud chord into continuous buzz.  9600 * 109/32 = 32700 instead fills the
// output range exactly without the SCC ever clipping on its own.
#define SCC_GAIN_NUM   109
#define SCC_GAIN_SHIFT 5
#define SCC_AUDIO_BUFFER_SAMPLES 256
static SCC scc_instance;
static struct audio_buffer_pool *scc_audio_pool;
static bool scc_audio_started = false;
static struct audio_buffer_pool *rom_audio_handoff_pool;

#if EXPLORER_AUDIO_TRACE
// Route every SCC register write in this file through the tracer.  The wrapper
// is defined before the macro so the call below still reaches the real
// emulator entry point rather than recursing into itself.
static inline void __not_in_flash_func(scc_write_traced)(SCC *scc, uint32_t adr, uint32_t val)
{
    atrace_note_scc_write((uint16_t)adr, (uint8_t)val);
    SCC_write(scc, adr, val);
}
#define SCC_write(scc, adr, val) scc_write_traced((scc), (adr), (val))
#endif

static union {
    PSG ay;
    struct {
        sn76489_t chip;
        sn76489_bus_t bus;
    } sn;
} secondary_psg;
_Static_assert(sizeof(secondary_psg) == sizeof(PSG), "Secondary audio must not grow the AY state allocation");
#define psg_instance secondary_psg.ay
#define sn_chip secondary_psg.sn.chip
#define sn_bus secondary_psg.sn.bus

static bool sn_audio_selected(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY;
}

// Profiles that answer I/O reads themselves and therefore need /WAIT held on
// every I/O read cycle (the SN76489 discovery reads, the OPL4 ports, the
// Makoto status port and the MSX-AUDIO / MSX-STEREO ports).
static bool io_wait_reads_selected(void)
{
    return ctrl_audio_selection == AUDIO_PROFILE_SN76489_FRANKY ||
           AUDIO_PROFILE_IS_OPL4(ctrl_audio_selection) ||
           ctrl_audio_selection == AUDIO_PROFILE_MAKOTO_OPNA ||
           ctrl_audio_selection == AUDIO_PROFILE_MSX_AUDIO ||
           ctrl_audio_selection == AUDIO_PROFILE_MSX_STEREO ||
           ctrl_audio_selection == AUDIO_PROFILE_AUTO;
}

static spin_lock_t *dual_psg_lock = NULL;
static struct audio_buffer_pool *dual_psg_audio_pool;
static bool dual_psg_ready = false;
static bool dual_psg_audio_started = false;
static bool dual_psg_core1_services_io = true;

static PSG main_psg_instance;
static spin_lock_t *main_psg_lock = NULL;
static struct audio_buffer_pool *main_psg_audio_pool;
static bool main_psg_ready = false;
static bool main_psg_audio_started = false;
static bool main_psg_core1_services_io = true;

// Lock-free single-producer/single-consumer ring used when core0 owns the MSX
// I/O write FIFO (Sunrise mapper mode). core0 pushes primary-PSG port writes
// here without taking main_psg_lock so it can never stall and drop the mapper
// segment-register writes (0xFC-0xFF) that share the lossy I/O capture FIFO.
// core1 drains the ring and applies the PSG writes while producing audio.
#define MAIN_PSG_WRITE_RING_SIZE 256u
#define MAIN_PSG_WRITE_RING_MASK (MAIN_PSG_WRITE_RING_SIZE - 1u)
// The ring lives in the spare scratch SRAM bank so it does not take heap from
// MP3 playback. Only data goes there: the banks next to the stacks absorb the
// occasional deep stack excursion, which would corrupt code placed in them. The
// 16-bit stamp is time_us_32() at capture.
static volatile uint16_t main_psg_write_ring[MAIN_PSG_WRITE_RING_SIZE] __scratch_y("psg_ring");
static volatile uint16_t main_psg_write_stamp[MAIN_PSG_WRITE_RING_SIZE] __scratch_y("psg_ring");
static volatile uint32_t main_psg_write_ring_head; // written by producer (core0)
static volatile uint32_t main_psg_write_ring_tail; // written by consumer (core1)

// Volume-register digitized sound (e.g. Snake It's speech, Prince of Persia's
// pulse-width music) toggles a volume register every ~5-300 us. Core 1 renders
// audio in bursts far faster than real time, so applying the writes at render
// time collapses a whole buffer of them onto one state. While such a stream is
// detected the writes are applied against a virtual clock that follows the
// rendered samples and trails real time by MAIN_PSG_PCM_LAG_US, which restores
// their original spacing. Channels that are plain DC levels (tone and noise
// off, no envelope) are taken out of the emulator and integrated by dwell time
// inside each output sample, so a pulse much shorter than one sample still
// contributes its width. Ordinary music keeps the immediate path, with no added
// latency.
#define MAIN_PSG_PCM_LAG_US        8000u
#define MAIN_PSG_PCM_MIN_LAG_US    (-3000)
#define MAIN_PSG_PCM_MAX_LAG_US    20000
#define MAIN_PSG_PCM_GAP_US        1500u
#define MAIN_PSG_PCM_DETECT_WRITES 12u
#define MAIN_PSG_PCM_IDLE_US       40000u
static volatile bool main_psg_pcm_detected;     // producer: sustained volume-register writes seen
static volatile uint32_t main_psg_pcm_last_us;  // producer: time of the last volume-register write
static uint8_t main_psg_pcm_score;              // producer
static uint8_t main_psg_reg_latch;              // producer: register selected through port 0xA0
static bool main_psg_pcm_paced;                 // consumer: writes are timed against main_psg_pcm_v
static bool main_psg_pcm_window;                // consumer: a sample is being integrated
static uint32_t main_psg_pcm_v;                 // consumer: virtual time in us
static uint32_t main_psg_pcm_frac;              // consumer: Q16 fraction of main_psg_pcm_v
static uint32_t main_psg_pcm_step;              // consumer: Q16 microseconds per sample
static uint32_t main_psg_pcm_step_rate;
static uint32_t main_psg_pcm_start_v;           // consumer: virtual time at the start of the sample
static uint32_t main_psg_pcm_start_frac;
static int32_t main_psg_pcm_len;                // consumer: sample length, Q8 microseconds
static int32_t main_psg_pcm_pos;                // consumer: integrated up to here, Q8 microseconds
static int32_t main_psg_pcm_acc;                // consumer: level x time accumulated in the sample
static int32_t main_psg_pcm_dc_sum;             // consumer: summed level of the DC channels
static int32_t main_psg_pcm_lp_x1, main_psg_pcm_lp_x2, main_psg_pcm_lp_y1, main_psg_pcm_lp_y2;
static int32_t main_psg_pcm_dc_x1, main_psg_pcm_dc_y1, main_psg_pcm_env_lp, main_psg_pcm_env_raw;
#define MAIN_PSG_PCM_TARGET 1400 // audio-band peak the gain aims for, in emulator units (a full-volume 1-bit stream has about this much below 5 kHz)

// Same decoupling for the secondary (Dual PSG) and MSX-MUSIC (YM2413) audio
// register writes: in Sunrise mapper mode core0 must never block on an audio
// spinlock while it owns the lossy MSX I/O write FIFO, otherwise queued mapper
// segment writes (0xFC-0xFF) get dropped. core0 enqueues these chip writes and
// core1 applies them next to audio generation.
#define DUAL_PSG_WRITE_RING_SIZE 256u
#define DUAL_PSG_WRITE_RING_MASK (DUAL_PSG_WRITE_RING_SIZE - 1u)
static volatile uint16_t dual_psg_write_ring[DUAL_PSG_WRITE_RING_SIZE];
static volatile uint32_t dual_psg_write_ring_head; // written by producer (core0)
static volatile uint32_t dual_psg_write_ring_tail; // written by consumer (core1)

#define MSX_MUSIC_WRITE_RING_SIZE 256u
#define MSX_MUSIC_WRITE_RING_MASK (MSX_MUSIC_WRITE_RING_SIZE - 1u)
static volatile uint16_t msx_music_write_ring[MSX_MUSIC_WRITE_RING_SIZE];
static volatile uint32_t msx_music_write_ring_head; // written by producer (core0)
static volatile uint32_t msx_music_write_ring_tail; // written by consumer (core1)

typedef enum {
    SYSTEM_AUDIO_PROFILE_NONE = 0,
    SYSTEM_AUDIO_PROFILE_MAIN_PSG,
    SYSTEM_AUDIO_PROFILE_DUAL_PSG,
    SYSTEM_AUDIO_PROFILE_MSX_MUSIC,
    SYSTEM_AUDIO_PROFILE_YM2151_SFG05,
    SYSTEM_AUDIO_PROFILE_YM2151_SFG01,
    SYSTEM_AUDIO_PROFILE_SCC_EXTERNAL,
    SYSTEM_AUDIO_PROFILE_SCC_PLUS_EXTERNAL,
    SYSTEM_AUDIO_PROFILE_MAKOTO,
    SYSTEM_AUDIO_PROFILE_OPL4,
    SYSTEM_AUDIO_PROFILE_MSX_AUDIO,
    SYSTEM_AUDIO_PROFILE_MSX_STEREO,
    SYSTEM_AUDIO_PROFILE_AUTO,
} system_audio_profile_t;

static void auto_audio_init(void);
static bool auto_audio_write(uint8_t port, uint8_t data);
static bool auto_audio_read(uint8_t port, uint8_t *data);
static void auto_audio_service(void);
static void auto_memory_write(uint16_t addr, uint8_t data);
static bool auto_memory_read(uint16_t addr, uint8_t *data);

static volatile system_audio_profile_t system_audio_profile = SYSTEM_AUDIO_PROFILE_NONE;

static OPLL *msx_music_instance = NULL;
static spin_lock_t *msx_music_lock = NULL;
static struct audio_buffer_pool *msx_music_audio_pool;
static bool msx_music_ready = false;
static bool msx_music_audio_started = false;
static bool msx_music_core1_services_io = true;
#if EXPLORER_AUDIO_TRACE || EXPLORER_USB_STDIO_DEBUG
static void audio_trace_dump_opll_state(void);
#endif

typedef enum {
    YM2151_SFG05 = 0,
    YM2151_SFG01 = 1,
} ym2151_sfg_variant_t;

static opm_t ym2151_instance;
static spin_lock_t *ym2151_lock = NULL;
static struct audio_buffer_pool *ym2151_audio_pool;
static bool ym2151_ready = false;
static bool ym2151_audio_started = false;
static uint32_t ym2151_clock_hz = YM2151_CLOCK;
static uint32_t ym2151_clock_accum = 0;
static int32_t ym2151_last_output[2] = {0, 0};
static volatile uint8_t ym2151_status_latch = 0;
static uint8_t ym2151_address_latch = 0;
static uint8_t ym2151_write_queue_reg[YM2151_WRITE_QUEUE_SIZE];
static uint8_t ym2151_write_queue_data[YM2151_WRITE_QUEUE_SIZE];
static uint16_t ym2151_write_queue_head = 0;
static uint16_t ym2151_write_queue_tail = 0;
static bool ym2151_write_queue_overflow = false;
static uint8_t ym2151_irq_vector = 0xFFu;
static uint8_t ym2151_midi_irq_vector = 0xFFu;
static uint8_t ym2151_midi_status = 0x03u;

static void msx_music_init(void);
static void msx_music_audio_init(void);
static inline void __not_in_flash_func(msx_music_write_io)(uint8_t port, uint8_t data);
static void i2s_audio_init_scc(void);
static void scc_audio_init_for_type(uint32_t scc_type);
static inline void __not_in_flash_func(scc_audio_service_buffer)(void);
static inline void __not_in_flash_func(msx_music_service_io)(void);
static inline void __not_in_flash_func(msx_music_write_stereo_sample)(int16_t *samples, int index);
static inline void msx_music_reset_filters(void);
static inline void __not_in_flash_func(msx_music_audio_service_buffer)(void);
static void ym2151_init(ym2151_sfg_variant_t variant);
static void ym2151_audio_init(void);
static inline void __not_in_flash_func(ym2151_audio_service_buffer)(bool service_psg_io);
static void start_ym2151_audio_output(void);
static void __attribute__((noinline)) makoto_init(bool core1_services_io);
static bool makoto_handle_io_write(uint8_t port, uint8_t data);
static bool makoto_handle_io_read(uint8_t port, uint8_t *data);
static void makoto_audio_service_buffer(void);
static bool __attribute__((noinline)) opl4_start(bool core1_owns_io);
static bool opl4_handle_io_write(uint8_t port, uint8_t data);
static bool opl4_handle_io_read(uint8_t port, uint8_t *data);
static void __attribute__((noinline)) opl4_audio_service_buffer(void);
static bool __attribute__((noinline)) msxaudio_start(bool core1_owns_io);
static bool msxaudio_handle_io_write(uint8_t port, uint8_t data);
static bool msxaudio_handle_io_read(uint8_t port, uint8_t *data);
static void __attribute__((noinline)) msxaudio_audio_service_buffer(void);
static bool __attribute__((noinline)) msxstereo_start(bool core1_owns_io);
static bool __attribute__((noinline)) msxstereo_handle_io_write(uint8_t port, uint8_t data);
static bool __attribute__((noinline)) msxstereo_handle_io_read(uint8_t port, uint8_t *data);
static void __attribute__((noinline)) msxstereo_audio_service_buffer(void);
static inline bool __not_in_flash_func(pio_try_get_io_write)(uint16_t *addr_out, uint8_t *data_out);
static inline bool __not_in_flash_func(pio_try_get_io_read)(uint16_t *addr_out);
static inline void __not_in_flash_func(io_read_respond)(bool in_window, uint8_t data);
static inline bool __not_in_flash_func(external_scc_read)(uint16_t addr, uint8_t *data);
static inline bool __not_in_flash_func(megaram_scc_audio_selected)(void);
static inline uint32_t __not_in_flash_func(megaram_scc_type_selected)(void);
static inline bool __not_in_flash_func(megaram_scc_write)(uint16_t addr, uint8_t data);
static inline bool __not_in_flash_func(megaram_scc_read)(uint16_t addr, uint8_t *data);
static inline void __not_in_flash_func(sfg_write)(uint16_t addr, uint8_t data);
static inline bool __not_in_flash_func(sfg_read)(const uint8_t *bios_base, uint16_t addr, uint8_t *data);
// Expanded-slot "BIOS" subslot shared by the SFG and MSX-AUDIO profiles: the
// loops that host it call these two, which pick the device by msxaudio_bios_slot.
static bool msxaudio_bios_slot;
static void __no_inline_not_in_flash_func(bios_slot_write)(uint16_t addr, uint8_t data);
static bool __no_inline_not_in_flash_func(bios_slot_read)(const uint8_t *sfg_bios_base, uint16_t addr, uint8_t *data);
