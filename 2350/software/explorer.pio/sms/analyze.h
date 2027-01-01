#pragma once
#include "map.h"

// Analyze only the initial two ROM windows. No guessed bank numbers, jump
// tables or indirect jump destinations. Scratch is reused for RAM after launch.
enum { SMS_CODE_LIMIT = 32768, SMS_BRANCHES = 2048, SMS_MAX_INPUTS = 32 };
enum { SMS_START = 1, SMS_OPERAND = 2, SMS_TARGET = 4, SMS_REFERENCE = 8 };

typedef struct {
    uint8_t flags[SMS_CODE_LIMIT];
    uint16_t pending[SMS_BRANCHES], sites[SMS_MAX_INPUTS];
    unsigned count, inputs, limit;
    bool stack;
} sms_analysis;
_Static_assert(sizeof(sms_analysis) <= 40960, "analysis must fit before SMS RAM initialization");

static inline uint16_t sms_word(const uint8_t *p) {
    return p[0] | ((uint16_t)p[1] << 8);
}

// Length including CB/ED, IX/IY displacement and indexed CB operations.
// Repeated index prefixes stop this path rather than losing sync.
static unsigned sms_length(const uint8_t *p, unsigned left) {
    unsigned op = p[0];
    bool idx = op == 0xdd || op == 0xfd;
    if (idx) {
        if (left < 2) return 0;
        op = p[1];
        if (op == 0xdd || op == 0xfd || op == 0xed) return 0;
        if (op == 0xcb) return 4;
        if (op == 0x36) return 4;
        if (op == 0x34 || op == 0x35 ||
            (op >= 0x40 && op < 0xc0 && op != 0x76 &&
             ((op & 7)==6 || (op & 0xf8)==0x70))) return 3;
    }
    if (op == 0xcb) return 2;
    if (op == 0xed) return left >= 2 && (p[1]&0xc7)==0x43 ? 4 : 2;
    unsigned n = 1;
    if (op < 0x40) {
        if ((op&0xcf)==1 || (op&0xe7)==0x22) n = 3;
        else if ((op&7)==6 || (op>=0x10 && (op&7)==0)) n = 2;
    } else if (op >= 0xc0) {
        if ((op&0xc7)==0xc2 || (op&0xc7)==0xc4 || op==0xc3 || op==0xcd) n = 3;
        else if ((op&7)==6 || op==0xd3 || op==0xdb) n = 2;
    }
    return n + idx;
}

static bool sms_enqueue(sms_analysis *a, unsigned pc) {
    if (pc >= a->limit) return true;
    if (a->flags[pc]&SMS_OPERAND) return false;
    if (a->flags[pc]&SMS_TARGET) return true;
    if (a->count == SMS_BRANCHES) return false;
    a->flags[pc] |= SMS_TARGET;
    a->pending[a->count++] = (uint16_t)pc;
    return true;
}

// Common Sega edge detector. B or C holds the current state while XOR
// and AND derive new presses from the previous frame in (HL).
static bool sms_edges(const uint8_t *p) {
    unsigned reg=p[0]==0x4f;
    return (p[0]==0x47 || reg) && p[1]==0xae && p[2]==0x70+reg &&
           p[3]==0x23 && p[4]==0xa0+reg && p[5]==0x77;
}

// Indirect dispatch can hide a complete input function from the reset
// graph. Require a separate CALL, a RAM destination and the full state
// update signature before adding the function as a decoding root.
static bool sms_input_roots(sms_analysis *a, const uint8_t *rom) {
    for (unsigned i=0;i+3<=a->limit;i++) {
        if (rom[i]!=0xcd || (a->flags[i]&SMS_OPERAND)) continue;
        unsigned entry=sms_word(rom+i+1);
        if (entry+16>a->limit || (entry>>14)!=((entry+15)>>14) || a->flags[entry]) continue;
        unsigned pos=entry;
        bool load_first=rom[pos]==0x21 && rom[pos+2]>=0xc0;
        if (load_first) pos+=3;
        if (rom[pos]!=0xdb || (rom[pos+1]!=0xdc && rom[pos+1]!=0xc0)) continue;
        pos+=2;
        if (!load_first) {
            if (rom[pos]!=0x21 || rom[pos+2]<0xc0) continue;
            pos+=3;
        }
        if (rom[pos]==0xf6 && rom[pos+1]==0xc0) pos+=2;
        if (rom[pos++]!=0x2f) continue;
        if (rom[pos]==0xe6 && rom[pos+1]==0x3f) pos+=2;
        if (sms_edges(rom+pos) && !sms_enqueue(a,entry)) return false;
    }
    return true;
}

static bool sms_trace_code(sms_analysis *a, const uint8_t *rom, uint32_t size) {
    memset(a,0,sizeof(*a));
    a->limit = size < SMS_CODE_LIMIT ? size : SMS_CODE_LIMIT;
    sms_enqueue(a,0);
    bool searched=false;
    while (a->count || !searched) {
        if (!a->count) {
            searched=true;
            if (!sms_input_roots(a,rom)) return false;
            if (!a->count) break;
        }
        unsigned pc = a->pending[--a->count];
        while (pc < a->limit) {
            const uint8_t *p = rom+pc;
            if (a->flags[pc]&SMS_OPERAND) return false;
            if (a->flags[pc]&SMS_START) break;
            if (p[0]==0xff && pc+4<=a->limit && p[1]==0xff && p[2]==0xff && p[3]==0xff)
                break;
            unsigned len = sms_length(p,a->limit-pc);
            if (!len || pc+len > a->limit) break;
            unsigned next = pc+len;
            a->flags[pc] |= SMS_START;
            for (unsigned i=pc+1;i<next;i++) {
                if (a->flags[i] & (SMS_START|SMS_TARGET)) return false;
                a->flags[i] |= SMS_OPERAND;
            }
            unsigned op = p[0];
            if (op==0xdd || op==0xfd) {
                if (p[1]==0xe9) break;
                if (len==4 && p[1]!=0xcb && sms_word(p+2)<a->limit)
                    a->flags[sms_word(p+2)] |= SMS_REFERENCE;
                // Ignore index-prefixed control transfers conservatively.
                if (p[1]!=0xcb && (p[1]<0x21 || p[1]>=0xc0) &&
                    p[1]!=0xe1 && p[1]!=0xe3 && p[1]!=0xe5 && p[1]!=0xf9) break;
            } else if (op==0xed) {
                if ((p[1]&0xc7)==0x45) break; // RETN/RETI
                if (p[1]==0x56 && !sms_enqueue(a,0x38)) return false;
                if (len==4 && sms_word(p+2)<a->limit) a->flags[sms_word(p+2)] |= SMS_REFERENCE;
            } else if (op==0xc9 || op==0xe9) break;
            else if (op==0xc3 || op==0xcd || (op&0xc7)==0xc2 || (op&0xc7)==0xc4) {
                if (!sms_enqueue(a,sms_word(p+1))) return false;
                if (op==0xc3) break;
            } else if (op==0x10 || op==0x18 || (op&0xe7)==0x20) {
                if (!sms_enqueue(a,(uint16_t)(next+(int8_t)p[1]))) return false;
                if (op==0x18) break;
            } else if ((op&0xc7)==0xc7) {
                if (!sms_enqueue(a,op&0x38)) return false;
            } else if (len==3) {
                unsigned word = sms_word(p+1);
                if (word<a->limit) a->flags[word] |= SMS_REFERENCE;
                if (op==0x31 && pc<16 && word>=0xc010 && word<=0xfffc) a->stack = true;
            } else if (op==0xdb && (p[1]==0xdc || p[1]==0xc0)) {
                if (a->inputs==SMS_MAX_INPUTS) return false;
                a->sites[a->inputs++] = (uint16_t)pc;
            } else if (op==0xd3 && (p[1]==0xa0 || p[1]==0xa1 || p[1]==0xaa || p[1]==0xab)) {
                return false; // the game itself controls the host PSG or PPI
            }
            pc = next;
        }
    }
    return a->inputs!=0;
}

static const uint8_t sms_controls[] = {
#include "controls.inc"
};

// Require padding in the invariant 1 KiB and leave a guard on both sides.
// A direct instruction, branch or data pointer into the run disqualifies it.
static unsigned sms_padding(const sms_analysis *a, const uint8_t *rom) {
    if (!a->stack || a->limit<1024) return 0;
    unsigned run = 0;
    for (unsigned i=0x80;i<1024;i++) {
        run = (!a->flags[i] && rom[i]==0xff) ? run+1 : 0;
        if (run==96) return i-79;
    }
    return 0;
}

// Additional player-one consumers. Only change the IN operand here, so
// shared jump targets, register saves and conditional flags stay intact.
static bool sms_player_one(const uint8_t *rom, const sms_analysis *a, unsigned pc) {
    unsigned pos=pc+2;
    if (rom[pos]==0x47 && rom[pos+1]==0xcd) ++pos; // LD B,A / CALL
    if (pos+3>a->limit) return false;
    if (rom[pos]==0xc3 || rom[pos]==0x18 || rom[pos]==0xcd) {
        pos = rom[pos]==0x18 ? pos+2+(int8_t)rom[pos+1] : sms_word(rom+pos+1);
        if (pos>=a->limit || !(a->flags[pos]&SMS_TARGET) || (pos>>14)!=(pc>>14))
            return false;
    }
    unsigned limit = (pos | 0x3fff)+1;
    if (limit>a->limit) limit=a->limit;
    if (pos+3>limit || !(a->flags[pos]&SMS_START)) return false;
    // LD HL,work RAM before updating the held and newly pressed bits.
    if (rom[pos]==0x21 && rom[pos+2]>=0xc0) pos+=3;
    if (pos+3>limit || !(a->flags[pos]&SMS_START)) return false;
    if (rom[pos]==0xf6 && rom[pos+1]==0xc0) return true; // OR C0
    if (rom[pos]==0x2f) {
        ++pos;
        if (pos+6<=limit && sms_edges(rom+pos)) return true;
    } else if (rom[pos]==0xee && rom[pos+1]==0xff) pos+=2;
    // Some routines save the raw input in B/C/D/E before masking.
    if ((rom[pos]&0xe7)==0x47) ++pos;
    if (pos+2>limit || !(a->flags[pos]&SMS_START)) return false;
    if (rom[pos]==0xe6) return rom[pos+1] && rom[pos+1]<=63;
    // Leave alternate keyboard matrix scans after OUT (DE),A alone.
    if (pc>=2 && rom[pc-2]==0xd3 && rom[pc-1]==0xde) return false;
    // BIT 0..5,A followed by a conditional Z/NZ branch.
    return pos+2<limit && rom[pos]==0xcb && (rom[pos+1]&0xc7)==0x47 &&
           rom[pos+1]<=0x6f && ((rom[pos+2]&0xf7)==0x20 || (rom[pos+2]&0xf7)==0xc2);
}

static const uint8_t *sms_auto_input(const uint8_t *rom, uint32_t size,
                                      uint8_t *copy, sms_analysis *a, bool fixed_vectors) {
    if (!sms_trace_code(a,rom,size)) return rom;
    unsigned helper = fixed_vectors ? sms_padding(a,rom) : 0;
    unsigned helper_op = 0;
    bool changed = false;
    for (unsigned i=0;i<a->inputs;i++) {
        unsigned pc=a->sites[i], tail=pc+2;
        if (pc+5>a->limit || (pc>>14)!=((pc+4)>>14) || (pc<1024 && pc+4>=1024)) continue;
        // Only a decoded input immediately consumed as a player-one mask.
        bool complement = rom[tail]==0x2f;
        unsigned mask=tail+complement;
        if ((a->flags[pc]&SMS_REFERENCE) || (a->flags[pc+1]&SMS_REFERENCE) ||
            (a->flags[tail]&(SMS_TARGET|SMS_REFERENCE))) continue;
        bool simple = rom[mask]==0xe6 && rom[mask+1] && rom[mask+1]<=63 &&
                      (a->flags[mask]&SMS_START) &&
                      (complement || !(a->flags[tail+1]&SMS_REFERENCE));
        if (!simple && !sms_player_one(rom,a,pc)) continue;
        if (!changed && copy!=rom) {
            memmove(copy,rom,size);
            rom=copy; // staged SD payload may have overlapped its copier header
        }
        changed = true;
        unsigned op = complement ? 0x2f : sms_word(rom+tail);
        if (simple && helper && (!helper_op || helper_op==op)) {
            // Replay the displaced operation, preserving the original flags.
            helper_op = op;
            memcpy(copy+helper,sms_controls,sizeof(sms_controls)-1);
            unsigned end=helper+sizeof(sms_controls)-1;
            copy[end++]=rom[tail];
            if (!complement) {
                copy[end++]=rom[tail+1];
                copy[pc+3]=0; // NOP for the fourth displaced byte
            }
            copy[end]=0xc9;
            copy[pc]=0xcd;
            copy[pc+1]=(uint8_t)helper;
            copy[pc+2]=(uint8_t)(helper>>8);
        } else {
            copy[pc+1]=0xa2;
        }
    }
    return changed ? copy : rom;
}
