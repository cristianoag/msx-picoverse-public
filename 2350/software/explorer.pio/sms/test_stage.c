/* Real SD loading and staging code with host file I/O and mocked audio hardware. */
#include <stdio.h>
#include <assert.h>
#include "input.h"

#define FLASH_STORE_SIZE 131072u
#define FLASH_ROM_AREA_OFFSET 49152u
#define MENU_ROM_SIZE 32768u
#define CACHE_SIZE 262144u
#define SOURCE_SD_FLAG 128u
#define MP3_FLAG 32u
#define FOLDER_FLAG 64u
#define MAX_ROM_RECORDS 1
#define FR_OK 0
#define FA_READ 1
#define PIN_WAIT 28
#define GPIO_OUT 1
#define GPIO_IN 0
#define gpio_init(pin) assert(0)
#define gpio_set_dir(pin,d) assert(0)
#define gpio_put(pin,d) assert(0)
#define sd_activity_note() ((void)0)
#define quiesce_mp3_core1_before_sd_work() ((void)0)
#define flash_store_base() 0u
#define sd_mount_card() true
#define psram_bring_up_once() true
#define query_filtered_index() 0
#define mapper_code_from_record_byte(m) ((m)&31)
#define process_load_options_request() ((void)0)
#define AUDIO_PROFILE_MSX_MUSIC 4
static unsigned saves;
#define multicore_reset_core1() ((void)0)

typedef struct { uint8_t Mapper; uint32_t Offset,Size; char Name[72]; } ROMRecord;
typedef struct { FILE *fp; unsigned bytes; } FIL;
typedef int FRESULT;
typedef unsigned UINT;
#define FA_WRITE 2
#define FA_CREATE_ALWAYS 4
typedef int FILINFO;
#define f_stat(path,info) ((void)(info),strcmp(path,"build/sms/diagnostic.sms"))
#define fatfs_set_fattime_override(t) ((void)0)
#define equals_ignore_case(a,b) (strcmp(a,b)==0)
#define trim_name_copy(a,b) strcpy(a,b)
static FRESULT f_open(FIL *f,const char *name,int mode) {
    if (!strcmp(name,"/PICOVERSE.PVL")) {
        name="build/sms/test.pvl";
        if (mode&FA_WRITE) saves++;
    } else assert(mode==FA_READ);
    f->fp=fopen(name,(mode&FA_WRITE)?"wb":"rb");
    if (!f->fp) return 1;
    fseek(f->fp,0,SEEK_END);
    f->bytes=ftell(f->fp);
    rewind(f->fp);
    return 0;
}
#define f_size(f) ((f)->bytes)
#define f_close(f) fclose((f)->fp)
static FRESULT f_read(FIL *f,void *dest,UINT n,UINT *got) {
    *got=fread(dest,1,n,f->fp);
    return ferror(f->fp);
}
static FRESULT f_write(FIL *f,const void *src,UINT n,UINT *written) {
    *written=fwrite(src,1,n,f->fp);
    return ferror(f->fp);
}

static const char *sd_path_buffer="build/sms/diagnostic.sms";
static uint16_t sd_path_offsets[1],filtered_indices[1],total_record_count=1,full_record_count=1;
static uint8_t flash_rom[FLASH_STORE_SIZE],rom_sram[CACHE_SIZE],storage[65536];
static struct { uint8_t *ptr; uint32_t size; } sd_rom_region={storage,sizeof(storage)};
static ROMRecord records[1];
static uint8_t ctrl_ack_value,ctrl_psg_emulation,ctrl_audio_selection,ctrl_audio_volume,filter_query[16];
static uint8_t sms_volume;
static bool sms_open,sms_armed,sms_staged,sms_pending;
static void *sms_pool,*rom_audio_handoff_pool;
static sms_map sms;
static bool audio_ok=true;
typedef struct { void *fm; } sms_sound;
static sms_sound sms_dac;
#define OPLL_delete(ptr) assert(0)
static bool sms_prepare_audio(bool fm) { (void)fm; return audio_ok; }

static uint8_t ctrl_mapper_value,last_selection_source;
static char last_selection_path[512],last_selection_dir[512];
static bool last_selection_restore_pending,last_selection_unsaved;
static uint16_t match_index;
#include "selection.h"
#include "stage.h"

static void attempt(bool success, uint8_t key) {
    unsigned previous = saves;
    filter_query[11]=key==13;
    filter_query[4]=key=='c'?SMS_CODEMASTERS:SMS_SEGA;
    sms_command(SMS_OPEN);
    assert(sms_open && ctrl_ack_value);
    sms_command(SMS_STAGE);
    assert(sms_pending && !ctrl_ack_value);
    sms_stage();
    assert(!sms_pending && sms_staged==success && ctrl_ack_value==success);
    if (!success) assert(saves==previous);
    if (success) {
        assert(sms_read(&sms,0)==0xf3 && sms_read(&sms,0x200)==0xcd);
        assert(sms_read(&sms,0x38)==0xf5);
    }
    sms_command(SMS_CLOSE);
    assert(!sms_open && !sms_staged && !sms_armed);
}
int main(void) {
    records[0]=(ROMRecord){SOURCE_SD_FLAG|SMS_SEGA,0,32768,"diagnostic.sms"};
    attempt(true,13);
    assert(saves==1);
    process_load_last_selection_request();
    resolve_last_selection_match();
    assert(match_index==0 && last_selection_source==SOURCE_MODE_SD);
    assert(!strcmp(last_selection_dir,"build/sms"));
    assert(storage[0x201]==0xdc);
    memcpy(flash_rom+FLASH_ROM_AREA_OFFSET,storage,32768);
    records[0].Size=16384;
    attempt(false,13);
    records[0]=(ROMRecord){SMS_SEGA,FLASH_ROM_AREA_OFFSET,32768,"diagnostic.sms"};
    attempt(true,13);
    assert(saves==2);
    process_load_last_selection_request();
    resolve_last_selection_match();
    assert(match_index==0 && last_selection_source==SOURCE_MODE_FLASH);
    assert(!strcmp(last_selection_path,"diagnostic.sms"));
    assert(flash_rom[FLASH_ROM_AREA_OFFSET+0x201]==0xdc);
    attempt(true,'c');
    assert(sms.board==SMS_CODEMASTERS);
    audio_ok=false;
    attempt(false,'s');
    audio_ok=true;
    records[0].Offset=FLASH_STORE_SIZE-1;
    attempt(false,13);
    puts("PASS production stage, SD file, flash bounds, manual board and rollback");
}
