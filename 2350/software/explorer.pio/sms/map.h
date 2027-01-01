#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "neos.h"

typedef struct {
    const uint8_t *rom;
    uint8_t *ram, *save;
    uint32_t size, offset[3];
    uint8_t bank[3], control, board;
} sms_map;

static inline bool sms_board(unsigned id) {
    return id == SMS_SEGA || id == SMS_CODEMASTERS;
}

static inline size_t sms_title_length(const char *name) {
    size_t n = strlen(name);
    if (n > 4 && name[n-4] == '.' && (name[n-3] | 32) == 's' &&
        (name[n-2] | 32) == 'm' && (name[n-1] | 32) == 's') return n-4;
    return n;
}

static inline uint16_t sms_checksum(const uint8_t *rom, uint32_t size, uint32_t header) {
    uint16_t sum = 0;
    for (uint32_t i = 0; i < size; i++)
        if (i < header || i >= header + 16) sum += rom[i];
    return sum;
}

// Raw homebrew may lack a tag. A 512-byte residue alone never justifies stripping.
static inline bool sms_image(const uint8_t **data, uint32_t *length) {
    static const uint16_t kib[16] = {256,512,1024,0,0,0,0,0,0,0,8,16,32,48,64,128};
    uint32_t skip = *length % 8192;
    uint32_t size = *length - skip;
    if ((skip && skip != 512) || size < 8192 || size > 4194304 ||
        (size != 8192 && size % 16384)) return false;
    const uint8_t *rom = *data + skip;
    uint32_t pos = (size < 32768 ? size : 32768) - 16;
    const uint8_t *h = rom + pos;
    if (memcmp(h,"TMR SEGA",8) == 0) {
        unsigned region = h[15] >> 4;
        uint32_t declared = kib[h[15] & 15] * 1024u;
        if (region > 4 || declared > size) return false;
        if (skip && (region < 3 || declared != size ||
            sms_checksum(rom,size,pos) != (uint16_t)(h[10] | h[11]<<8))) return false;
    } else if (skip) return false;
    *data = rom;
    *length = size;
    return true;
}

static inline void sms_select(sms_map *m, unsigned page, uint8_t value) {
    m->bank[page] = value;
    unsigned shift = ((0u - m->control) & 3u) * 8u;
    m->offset[page] = ((value + shift) * 16384u) % m->size;
}

static inline void sms_init(sms_map *m, const uint8_t *rom, uint32_t size,
                            unsigned board, uint8_t *work) {
    *m = (sms_map){.rom=rom,.size=size,.ram=work,.save=work+8192,.board=board};
    memset(m->ram,0,8192);
    memset(m->save,255,32768);
    for (unsigned i=0;i<3;i++) {
        sms_select(m,i,i==2 && board==SMS_CODEMASTERS ? 0 : i);
        m->ram[0x1ffd+i] = m->bank[i];
    }
}

static inline uint8_t *sms_writable(sms_map *m, uint16_t a) {
    if (a >= 0xc000) {
        if (m->control & 16) return m->save + (a & 0x3fff);
        return m->ram + (a & 8191);
    }
    if (a >= 0x8000 && (m->control & 8))
        return m->save + ((m->control & 4) << 12) + (a & 0x3fff);
    if (a >= 0xa000 && m->board == SMS_CODEMASTERS && (m->bank[1] & 128))
        return m->save + (a & 8191);
    return NULL;
}

static inline uint8_t sms_read(sms_map *m, uint16_t a) {
    uint8_t *p = sms_writable(m,a);
    if (p) return *p;
    if (m->board == SMS_SEGA && a < 1024) return m->rom[a];
    return m->rom[m->offset[a>>14] + (a & (m->size==8192 ? 8191 : 16383))];
}

static inline void sms_write(sms_map *m, uint16_t a, uint8_t v) {
    uint8_t *p = sms_writable(m,a);
    if (p) *p = v;
    if (m->board == SMS_CODEMASTERS) {
        if (a == 0 || a == 0x4000 || a == 0x8000) {
            sms_select(m,a>>14,a==0x4000 ? v&127 : v);
            m->bank[a>>14] = v;
        }
    } else if (a >= 0xfffd) {
        sms_select(m,a-0xfffd,v);
    } else if (a == 0xfffc) {
        m->control = v;
        for (unsigned i=0;i<3;i++) sms_select(m,i,m->bank[i]);
    }
}
