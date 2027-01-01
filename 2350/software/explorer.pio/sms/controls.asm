.module controls
.area _SMS (ABS)
.org 0
; Position independent. Caller supplies the tail for its displaced operation.
; Keep AF (including carry) and BC, restore the original PPI row and outputs.
    push bc
    .if ACTIVE_LOW
    push af
    .endif
    in a,(0xaa)
    push af
    and #0xf0
    or #8
    out (0xaa),a
    in a,(0xa9)
    rlca
    rlca
    rlca
    ld b,a
    and #3
    ld c,a
    ld a,b
    rlca
    and #0x18
    or c
    bit 7,b
    jr z,left
    or #4
left:
    ld c,a
    pop af
    ld b,a
    and #0xf0
    or #6
    out (0xaa),a
    in a,(0xa9)
    bit 1,a
    jr z,ctrl
    set 5,c
ctrl:
    ld a,b
    out (0xaa),a
; R14 selected by launch. AND combines active-low controls.
    in a,(0xa2)
    and c
    .if ACTIVE_LOW
    or #0xc0
    ld b,a
    pop af
    ld a,b
    pop bc
    .else
    pop bc
    cpl
    and #0x3f
    or a
    .endif
    ret
