"""Drive the linked SDCC detail handler, intercepting BIOS and display calls."""
from build import root
import re
import sys
sys.path.insert(0,str(root/"build/z80lib"))
import z80

msx = root/"msx"
symbols = {n:int(a,16) for a,n in re.findall(r"(?m)^\s*([\dA-F]{8})\s+_(\w+)",(msx/"build/menu.map").read_text())}
def run(wide,sd):
    m = z80.Z80Machine()
    mem = m.memory
    m.set_memory_block(0x4000,(msx/"dist/menu.rom").read_bytes())
    m.pc,m.sp = symbols["show_rom_screen"],0xf000
    mem[symbols["use_80_columns"]] = wide
    addr = symbols["records"]
    m.set_memory_block(addr,b"Test game\0")
    mem[addr+72] = 25 | sd
    mem[addr+75] = 1
    m.set_memory_block(0xb900,bytes(0x700))
    mem[0xbff7] = 25
    mem[0xbfff] = 100
    keys = iter([30,28,30,28,30,28,31,31,31,13])
    rows = {}
    def word(p):
        return mem[p] | (mem[p+1]<<8)
    hooks = {symbols[n]:n for n in ("menu_ui_render_detail_frame","menu_ui_render_footer",
        "menu_ui_clear_last_line","menu_ui_render_selectable_line","Locate","printf",
        "bios_chsns","bios_chget","run_ctrl_cmd","wait_ctrl_cmd","delay_ms","loadGame")}
    for a in hooks:
        m.set_breakpoint(a)
    for _ in range(300):
        m.run()
        fn = hooks.get(m.pc)
        if not fn:
            continue
        arg = m.sp+2
        if fn=="menu_ui_render_selectable_line":
            p = word(arg+1)
            text = bytes(mem[p:p+80]).split(b"\0")[0].decode()
            rows[mem[arg]] = (text.strip(),word(arg+3))
        elif fn=="bios_chsns":
            m.hl = 1
        elif fn=="bios_chget":
            assert set(rows)=={7,8,9,10},rows
            m.hl = next(keys)
        elif fn=="run_ctrl_cmd":
            assert mem[arg]==7
            m.hl = 1
        elif fn=="wait_ctrl_cmd":
            assert mem[0xbff4]==8
            mem[0xbff4]=0
        elif fn=="loadGame":
            assert rows=={7:("Mapper: Codemasters",0),8:("Audio: SN76489 + YM2413",0),
                          9:("Volume: 110%",0),10:("Action: Run",1)},rows
            assert mem[0xbfc2]==4 and mem[0xbfc4]==26 and mem[0xbfc6]==110
            assert word(arg)==0 and mem[arg+2]==0
            return
        m.pc = word(m.sp)
        m.sp += 2
    raise AssertionError(hex(m.pc))

for wide in (0,1):
    for sd in (0,128):
        run(wide,sd)
print("PASS linked SMS detail screen, SD/flash, 40/80, arrows, volume and Run")

def launch_failure(missing):
    from build import assemble
    m = z80.Z80Machine()
    mem = m.memory
    m.set_memory_block(0x4000,(msx/"dist/menu.rom").read_bytes())
    m.set_memory_block(0xb900,assemble("launch",0xb900,0x1e7))
    m.pc,m.sp = symbols["loadGame"],0xf000
    mem[symbols["records"]+72] = 25
    mem[0xbff8] = int(missing)  # stage succeeds only in the absent device case
    m.set_input_callback(lambda port: 0xc0 if port&255==0xa8 else 255)
    cmd = symbols["run_ctrl_cmd"]
    # ASlink may truncate long names in the map.
    status, = [a for name,a in symbols.items() if name.startswith("menu_ui_wait_key_with_blinking_")]
    m.set_breakpoint(cmd)
    m.set_breakpoint(status)
    commands = []
    for _ in range(20):
        m.run()
        if m.pc==cmd:
            commands.append(mem[m.sp+2])
            if commands[-1]==0x49:
                m.set_memory_block(0xb900,bytes(0x1e7))
            m.hl = 1
            m.pc = mem[m.sp] | mem[m.sp+1]<<8
            m.sp += 2
        elif m.pc==status:
            assert commands==[0x47,0x49]
            ptr = mem[m.sp+2] | mem[m.sp+3]<<8
            expected = b"NEO9990 not detected!" if missing else b"Check SMS, slot or NEOS"
            assert bytes(mem[ptr:ptr+24]).split(b"\0")[0]==expected
            return
    raise AssertionError(hex(m.pc))

launch_failure(True)
launch_failure(False)
print("PASS linked menu warnings after SMS_CLOSE for missing NEO9990 and staging failure")
