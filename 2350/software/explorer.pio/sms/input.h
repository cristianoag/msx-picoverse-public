#pragma once
#include "analyze.h"
#include "../pico/explorer/src/romdb/sha1.h"

#define SMS_INPUT_COPY_SIZE (128u * 1024u)

enum { SMS_JOY_DIRECT, SMS_JOY_ALEX, SMS_JOY_ALESTE,
       SMS_JOY_C, SMS_JOY_BC, SMS_JOY_LOOP, SMS_JOY_GHOULS, SMS_JOY_ALTERED, SMS_JOY_MASK };
typedef struct {
    uint8_t digest[20];
    uint16_t first;
    uint8_t count, mode;
} sms_joy_entry;
#include "smsjoydb.h"

static const sms_joy_entry *sms_joy_lookup(const uint8_t *rom, uint32_t size) {
    uint8_t digest[20];
    sha1_from_buffer(rom,size,digest);
    unsigned lo=0, hi=sizeof(smsjoydb)/sizeof(*smsjoydb);
    while (lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        int cmp=memcmp(digest,smsjoydb[mid].digest,20);
        if (!cmp) return smsjoydb+mid;
        if (cmp<0) hi=mid;
        else lo=mid+1;
    }
    return NULL;
}

// Exact matches take precedence over control-flow analysis. The copy buffer
// must hold the payload. Work RAM is scratch until sms_init resets it.
static const uint8_t *sms_joystick(const uint8_t *rom, uint32_t size, uint8_t *copy,
                                    sms_analysis *scratch, unsigned board) {
    const sms_joy_entry *entry=sms_joy_lookup(rom,size);
    if (entry && entry->count) {
        // Validate every offset before touching the staged payload. A large
        // SD image may share the destination, including a copier header.
        if (entry->mode==SMS_JOY_ALTERED &&
            (size!=262144 || rom[0x2fa]!=0x3e || rom[0x2fb]!=0x76 ||
             rom[0x31b]!=0x38 || rom[0x31c]!=0xf9)) return rom;
        const uint32_t *sites=smsjoy_offsets+entry->first;
        for (unsigned i=0;i<entry->count;i++) {
            unsigned pc=sites[i];
            if (pc+1>=size) return rom;
            if (entry->mode==SMS_JOY_GHOULS) {
                if (pc!=0x9ea || size!=262144 || rom[pc]!=0xdb || rom[pc+1]!=0xdc ||
                    rom[0x9fb]!=0x7b || rom[0x9fc]!=0x0f || rom[0x9fd]!=0x0f ||
                    rom[0xa0d]!=0x32 || rom[0xa0e]!=0x2c || rom[0xa0f]!=0xc1) return rom;
            } else if (entry->mode==SMS_JOY_DIRECT || entry->mode==SMS_JOY_ALTERED ||
                       entry->mode==SMS_JOY_MASK) {
                if (rom[pc]!=0xdb || (rom[pc+1]!=0xdc && rom[pc+1]!=0xc0)) return rom;
            } else {
                // IN A,(C) routines. Only redirect the load for player one.
                if (rom[pc]!=(entry->mode==SMS_JOY_BC ? 0x01 : 0x0e) ||
                    rom[pc+1]!=0xdc) return rom;
                if (entry->mode==SMS_JOY_LOOP &&
                    (pc+3>=size || rom[pc+2]!=6 || rom[pc+3]!=2)) return rom;
            }
        }
        if (copy!=rom) memmove(copy,rom,size);
        if (entry->mode==SMS_JOY_ALTERED) {
            // Altered Beast (UE) waits for 113 line interrupts to set C21A.
            // Keep frame IRQs and input, skip only the title raster effect.
            copy[0x2fb]=0x66; // VDP R0, line IRQ off
            copy[0x31c]=0;    // JR C,+0 instead of looping back to 0316
        }
        for (unsigned i=0;i<entry->count;i++) {
            copy[sites[i]+1]=0xa2;
            // Ghouls n Ghosts ORs both pads. AY bits 6/7 would become
            // P2 Up/Down. Skip P2 decoding and store neutral at C12C.
            if (entry->mode==SMS_JOY_GHOULS) {
                copy[0x9fb]=0xaf; // XOR A
                copy[0x9fc]=0x18; // JR 0A0D
                copy[0x9fd]=0x0f;
            }
            // Rainbow Islands increments C for player two. Stop after P1
            // so the loop cannot read the unrelated MSX port A3.
            if (entry->mode==SMS_JOY_LOOP) copy[sites[i]+3]=1;
            // AY bits 6/7 are not pad lines. Narrow CPL; AND FF "any input"
            // tests so they cannot register as a held button.
            if (entry->mode==SMS_JOY_MASK && sites[i]+4<size && copy[sites[i]+2]==0x2f &&
                copy[sites[i]+3]==0xe6 && copy[sites[i]+4]==0xff) copy[sites[i]+4]=0x3f;
        }
        return copy;
    }
    if (entry && entry->mode==SMS_JOY_ALEX && size==131072) {
        // Alex Kidd in Miracle World (UE). Both original input paths join
        // at 03C4. Keep the game's own held/pressed update there intact.
        const unsigned end = 0x367 + sizeof(sms_controls)-1;
        _Static_assert(0x367 + sizeof(sms_controls)+2 <= 0x3c4, "Alex input space");
        memcpy(copy,rom,size);
        memcpy(copy+0x367,sms_controls,sizeof(sms_controls)-1);
        copy[end]=0xc3; copy[end+1]=0xc4; copy[end+2]=0x03;
        return copy;
    }
    if (entry && entry->mode==SMS_JOY_ALESTE && size==131072) {
        // Aleste (JUE) [!]. Both startup (060B) and gameplay (19E7) call
        // 0411 for an active-high six-bit result. Replace the optional keyboard
        // scan. Preserve BC/DE/HL and finish with the original logical flags.
        static const uint8_t read_player_one[] = {
#include "aleste_controls.inc"
        };
        _Static_assert(sizeof(read_player_one)==0x44c-0x411, "Aleste input routine");
        memcpy(copy,rom,size);
        memcpy(copy+0x411,read_player_one,sizeof(read_player_one));
        return copy;
    }
    // The diagnostic leaves the launcher's AY index alone.
    static const uint8_t identity[] = {
#include "identity.inc"
    };
    const unsigned end = sizeof(identity)-16;
    if (size == 32768 && !memcmp(rom,identity,end) && !memcmp(rom+32752,identity+end,16)) {
        unsigned i=end;
        while (i<32752 && !rom[i]) ++i;
        if (i==32752) {
            memcpy(copy,rom,size);
            // 00A0..00FF is unused in our diagnostic. Replay BIT 0,A.
            memcpy(copy+0xa0,sms_controls,sizeof(sms_controls)-1);
            unsigned tail=0xa0+sizeof(sms_controls)-1;
            copy[tail]=0xcb; copy[tail+1]=0x47; copy[tail+2]=0xc9;
            copy[0x200]=0xcd; copy[0x201]=0xa0; copy[0x202]=copy[0x203]=0;
            return copy;
        }
    }
    return sms_auto_input(rom,size,copy,scratch,board==SMS_SEGA);
}
