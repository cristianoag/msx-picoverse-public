.module diagnostic
.area _SMS (ABS)
.org 0
    di
    ld sp,#0xdff0
    jp init
.org 0x38
    push af
    in a,(0xbf)
    ld a,(0xc000)
    inc a
    ld (0xc000),a
    pop af
    ei
    reti
.org 0x100
init:
    im 1
    ld hl,#registers
    ld b,#11
    ld c,#0x80
reg:
    ld a,(hl)
    out (0xbf),a
    ld a,c
    out (0xbf),a
    inc hl
    inc c
    djnz reg
    xor a
    out (0xbf),a
    ld a,#0xc0
    out (0xbf),a
    ld b,#32
    ld c,#0xbe
    otir
    xor a
    out (0xbf),a
    ld a,#0x40
    out (0xbf),a
    ld b,#128
    otir
    ld b,#0
    otir
    ld b,#0
    otir
    xor a
    out (0xbf),a
    ld a,#0x78
    out (0xbf),a
    ld de,#768
tiles:
    ld a,e
    and #1
    inc a
    out (0xbe),a
    xor a
    dec de
    out (0xbe),a
    ld a,d
    or e
    jr nz,tiles
    xor a
    ld (0xc000),a
    out (0xbf),a
    ld a,#0x7f
    out (0xbf),a
    ld a,#88
    out (0xbe),a
    ld a,#0xd0
    out (0xbe),a
    ld a,#0x8e
    out (0x7e),a
    ld a,#15
    out (0x7f),a
    ld a,#0x94
    out (0x7f),a
    in a,(0xbf)
    ld a,#0xe0
    out (0xbf),a
    ld a,#0x81
    out (0xbf),a
    ld d,#100
    ld e,#88
loop:
    ei
    halt
    di
    ld a,(0xc000)
    cp #18
    jr nz,move
    ld a,#0x9f
    out (0x7f),a
move:
    inc d
    jp joy
.org 0x200
joy:
    in a,(0xdc)
    bit 0,a
    jr nz,down
    dec e
down:
    bit 1,a
    jr nz,left
    inc e
left:
    bit 2,a
    jr nz,right
    dec d
    dec d
right:
    bit 3,a
    jr nz,fire
    inc d
fire:
    ld b,#3
    bit 4,a
    jr nz,second
    ld b,#1
second:
    bit 5,a
    jr nz,draw
    ld b,#2
draw:
    xor a
    out (0xbf),a
    ld a,#0x7f
    out (0xbf),a
    ld a,e
    out (0xbe),a
    ld a,#0x80
    out (0xbf),a
    ld a,#0x7f
    out (0xbf),a
    ld a,d
    out (0xbe),a
    ld a,b
    out (0xbe),a
    ld a,#0x84
    out (0xbf),a
    ld a,#0x78
    out (0xbf),a
    ld a,(0xc000)
    rrca
    rrca
    rrca
    rrca
    call digit
    ld a,(0xc000)
    call digit
    jp loop
digit:
    and #15
    add a,#4
    out (0xbe),a
    xor a
    nop
    out (0xbe),a
    ret
.org 0x300
registers:
    .db 0x04,0x80,0x0e,0xff,0xff,0x7e,0,0,0,0,0xff
    .db 0,3,12,48,63,0,0,0,0,0,0,0,0,0,0,0
    .db 0,15,51,63,63,0,0,0,0,0,0,0,0,0,0,0
; build.py appends four pattern tiles and hexadecimal glyphs.
