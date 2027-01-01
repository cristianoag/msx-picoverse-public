.module banks
.area _SMS (ABS)
.org 0
    di
    ld sp,#0xdff0
    ld hl,#0x1234
    push hl
    ld hl,(0xffee)
    ld de,#0x1234
    or a
    sbc hl,de
    jr nz,fail
    pop hl
    ld a,#3
    ld (0xffff),a
    ld a,(0x8000)
    cp #0xa3
    jr nz,fail
    ld a,(0xdfff)
    cp #3
    jr nz,fail
    ld a,#2
    ld (0xfffd),a
    ld a,(0x0400)
    cp #0xa2
    jr nz,fail
    ld a,(0x4000)
    cp #0xa1
    jr nz,fail
    xor a
    ld (0xfffd),a
    ld a,(0x0400)
    cp #0xa0
    jr nz,fail
    ld a,#0x94
    jr sound
fail:
    ld a,#0x9f
sound:
    ld (0xc000),a
    ld b,a
    ld a,#0x8e
    out (0x7f),a
    ld a,#15
    out (0x7f),a
    ld a,b
    out (0x7f),a
    halt
