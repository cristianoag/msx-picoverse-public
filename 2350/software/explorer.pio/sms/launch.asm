.module launch
.area _SMS (ABS)
.org 0xb900
; The menu passes a 24-byte RAM buffer on the stack. Fill it before
; SMS_CLOSE removes this overlay. Successful launches do not return.
    push ix
    push iy
    in a,(0xa8)
    rrca
    rrca
    ld b,a
    and #3
    ld e,a
    ld d,#0
    ld hl,#0xfcc1
    add hl,de
    bit 7,(hl)
    jp nz,failed
    ld a,b
    rrca
    rrca
    and #3
    cp e
    jp nz,failed
    ld a,e
    add a,a
    add a,a
    or e
    ld e,a
    rlca
    rlca
    rlca
    rlca
    or e
    push af
    ld a,#SMS_STAGE
    ld (0xbff4),a
    ld a,(0xbff8)
    cp #1
    jr nz,abort
    di
    ld hl,#unlock
    ld bc,#0x056c
    otir
    ld hl,#unlock
    ld b,#5
    ld d,#NEOS_SELECT
identify:
    ld a,d
    out (NEOS_PORT),a
    in a,(NEOS_PORT)
    cp (hl)
    jr nz,mismatch
    inc hl
    inc d
    djnz identify
    ld a,d
    out (NEOS_PORT),a
    in a,(NEOS_PORT)
    cp #0xff
    jr z,cancel
    and #NEOS_REQUIRED
    cp #NEOS_REQUIRED
    jr nz,cancel
    ld bc,#NEOS_POLLS
    ld a,#NEOS_PREPARE
    out (NEOS_PORT),a
poll:
    in a,(NEOS_PORT)
    cp #NEOS_READY
    jr z,ready
    or a
    jr nz,cancel
    dec bc
    ld a,b
    or c
    jr nz,poll
cancel:
    xor a
    out (NEOS_PORT),a
    ei
abort:
    pop af
failed:
    ld hl,#generic_message
restore:
    pop iy
    pop ix
    pop bc
    pop de
    push de
    push bc
copy_error:
    ld a,(hl)
    ld (de),a
    inc hl
    inc de
    or a
    jr nz,copy_error
    ret
mismatch:
    ; A recognized NEOS signature with an incompatible version is present.
    ld a,b
    cp #1
    jr z,cancel
    xor a
    out (NEOS_PORT),a
    ei
    pop af
    ld hl,#missing_message
    jr restore
missing_message:
    .asciz "NEO9990 not detected!"
generic_message:
    .asciz "Check SMS, slot or NEOS"
unlock:
    .ascii "NEOS"
    .db NEOS_VERSION
ready:
; turbo R BIOS, switch to Z80 while page 0 and the menu stack are still live.
    ld a,(0x002d)
    cp #3
    jr nz,vdp
    xor a
    call 0x0180
    di
vdp:
; Keep display enabled. R0 IE1 and S1/S0 selection exist only on MSX2+.
    ld a,(0x002d)
    or a
    jr z,frame
    ld a,(0xf3df)
    and #0xef
    out (0x99),a
    ld a,#0x80
    out (0x99),a
    ld a,#1
    out (0x99),a
    ld a,#0x8f
    out (0x99),a
    in a,(0x99)
    xor a
    out (0x99),a
    ld a,#0x8f
    out (0x99),a
frame:
    ld a,(0xf3e0)
    and #0xdf
    out (0x99),a
    ld a,#0x81
    out (0x99),a
    in a,(0x99)
; Mute AY, set port A input, B output and select joystick 1.
    ld a,#7
    out (0xa0),a
    ld a,#0xbf
    out (0xa1),a
    ld b,#3
    ld c,#8
mute:
    ld a,c
    out (0xa0),a
    xor a
    out (0xa1),a
    inc c
    djnz mute
    ld a,#15
    out (0xa0),a
    in a,(0xa2)
    and #0x80
    or #0x0f
    out (0xa1),a
    ld a,#14
    out (0xa0),a
    pop de
    im 1
    jp tail
.org 0xbad0
tail:
    ld a,#NEOS_COMMIT
    out (NEOS_PORT),a
    ld a,d
    out (0xa8),a
    ld sp,#0xdff0
    ld bc,#0
    ld de,#0
    ld hl,#0
    xor a
    jp 0
