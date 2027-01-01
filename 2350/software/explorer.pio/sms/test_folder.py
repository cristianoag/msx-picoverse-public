"""Read-only corpus test. Report staged changes, never export game bytes."""
import csv
import ctypes as c
from collections import Counter
from hashlib import sha1
from pathlib import Path
import subprocess
import sys
from build import out, root
from gen_smsjoydb import profiles
from test_controls import Controls
sys.path.insert(0,str(root/"build/z80lib"))
import z80

games = sorted(p for p in Path(sys.argv[1]).rglob("*") if p.suffix.lower()==".sms" and p.is_file())
assert games,"No .sms files found"
lib = c.CDLL(str(out/"model.dll"))
lib.boot.argtypes = (c.c_void_p,c.c_uint32)
lib.peek.argtypes = (c.c_int,)
lib.staged.restype = c.c_void_p
with profiles.open(encoding="ascii") as stream:
    db = {row["sha1"]:row for row in csv.DictReader(stream)}
special = {"8cecf8ed0f765163b2657be1b0a3ce2a9cb767f4":0x367,
           "cba75b0d54df3c9a8e399851a05c194c7a05fbfe":0x411}

def exercise(image,pc,helper):
    # Execute only the changed instruction and its optional helper. A real
    # game may select another bank or never reach this instruction.
    m = z80.Z80Machine()
    m.set_memory_block(0,image)
    pad = Controls()
    m.set_input_callback(pad.read)
    m.set_output_callback(pad.write)
    end = pc+(3 if helper else 2)
    m.set_breakpoint(end)
    for raw in (255,254,253,251,247,239,223):
        pad.reset(raw,0)
        m.pc,m.sp,m.bc = pc,0xdff0,0x8765
        for _ in range(3):
            m.run()
            if m.pc==end:
                break
        assert (m.pc,m.sp,m.bc)==(end,0xdff0,0x8765)
        if helper:
            pad.check()
            tail = int.from_bytes(image[pc+1:pc+3],"little")+60
            expected = raw^255 if image[tail]==0x2f else raw&image[tail+1]
        else:
            assert pad.events==[0xa2]
            expected = raw
        assert m.a==expected

def exercise_register(image,pos,mode):
    # Execute the original IN (C) routine with all six buttons active
    # individually. The two CALL-based games also read player two at DD.
    for raw in (255,254,253,251,247,239,223):
        m=z80.Z80Machine()
        m.set_memory_block(0,image[:32768])
        m.pc,m.sp=pos,0xdfe0
        m.set_memory_block(m.sp,b"\x00\x20")
        m.set_breakpoint(0x2000)
        reads=[]
        def read(port):
            reads.append(port&255)
            return raw if port&255==162 else 255
        m.set_input_callback(read)
        for _ in range(3):
            m.run()
            if m.pc==0x2000:
                break
        assert m.pc==0x2000 and m.sp==0xdfe2
        assert reads==([162,221] if mode=="c" else [162]),reads
        if mode=="loop":
            assert m.memory[0xc013]==(~raw&63)
        elif mode=="bc":
            assert m.a==(~raw&63)
        else:
            assert m.memory[0xd178 if pos==0x297 else 0xc0a4]==raw

def exercise_ghouls(image):
    m=z80.Z80Machine()
    m.set_memory_block(0,image)
    m.set_breakpoint(0x2000)
    m.set_input_callback(lambda port: raw if port&255==0xa2 else 255)
    for raw in range(256):
        m.memory[0xc12c]=255
        m.memory[0xc12f]=0x15
        # Run the pad read and the game's combined held/pressed update.
        for pc in (0x9ea,0xc2):
            m.pc,m.sp=pc,0xdfe0
            m.set_memory_block(m.sp,b"\x00\x20")
            m.run()
            assert m.pc==0x2000 and m.sp==0xdfe2
        held=~raw&63
        assert m.memory[0xc129]==held and m.memory[0xc12c]==0
        assert m.memory[0xc12f]==held and m.memory[0xc130]==held&~0x15

def exercise_mask(image,pos):
    # IN A,(A2); CPL; AND n. AY bits 6/7 low must not look like input.
    m = z80.Z80Machine()
    m.set_memory_block(0,image[pos:pos+5])
    m.set_input_callback(lambda port: raw)
    m.set_breakpoint(5)
    for raw,expected in ((0x3f,0),(0xff,0),(0x3e,1),(0x1f,0x20)):
        m.pc=0
        for _ in range(3):
            m.run()
            if m.pc==5:
                break
        assert (m.pc,m.a)==(5,expected)

volleyball_ue = "133ffdde0a5a0ce951c667a4c5d7f9d9f35e9658"

def exercise_volleyball(image):
    m=z80.Z80Machine()
    m.set_memory_block(0,image)
    m.set_input_callback(lambda port: raw if port&255==0xa2 else 255)
    # Stop before the start handler, demo playback or next polling loop.
    stops=(0x3e05,0x3e3c,0x3dbf)
    for pc in stops:
        m.set_breakpoint(pc)
    def poll():
        m.pc=0x3dcf
        for _ in range(3):
            m.run()
            if m.pc in stops:
                break

    for raw in range(256):
        m.memory[0xc001]=0
        poll()
        start=bool(~raw&0x30)
        assert m.pc==(0x3e05 if start else 0x3e3c), (hex(raw),hex(m.pc))
        assert bool(m.memory[0xc001]&0x80)==start
        m.memory[0xc001]=0x80
        poll()
        assert m.pc==0x3dbf and m.memory[0xc00d]==(~raw&63)

def exercise_altered(image):
    from trace_input import trace
    # Frame interrupts only. A press should leave the title via 0295
    # and reach the periodic gameplay input read at 0673.
    for button in (0,0x10,0x20):
        conflict,hits=trace(image,frames=200,
                            pad=lambda frame: 255^button if 120<=frame<130 else 255)
        assert not conflict and hits.get(0x837,0)>10
        if button:
            assert hits.get(0x295)==1 and hits.get(0x673,0)>=3, hits
        else:
            assert 0x295 not in hits and 0x673 not in hits, hits

def analyze(game):
    source = game.read_bytes()
    original = sha1(source).digest()
    if not lib.boot(source,len(source)):
        return "rejected",[],[]
    payload = source[len(source)%8192:]
    digest = sha1(payload).hexdigest()
    complete = c.string_at(lib.staged(),len(payload))
    page = payload[:32768]
    image = complete[:32768]
    assert sha1(source).digest()==original and game.read_bytes()==source
    if digest in special:
        subprocess.run([sys.executable,"-B",Path(__file__).with_name("test_game.py"),game],check=True)
        return "exact + keyboard",[special[digest]],[]
    if digest in db:
        row = db[digest]
        expected = bytearray(payload)
        sites = [int(s,16) for s in row["offsets"].split()]
        for pos in sites:
            expected[pos+1]=0xa2
            if row["mode"]=="ghouls":
                expected[0x9fb:0x9fe]=bytes((0xaf,0x18,0x0f))
                exercise_ghouls(image)
            elif row["mode"] in ("direct","altered","mask"):
                assert payload[pos:pos+2] in (b"\xdb\xdc",b"\xdb\xc0")
                exercise(complete[pos:pos+2],0,False)
                if row["mode"]=="mask" and payload[pos+2:pos+5]==b"\x2f\xe6\xff":
                    expected[pos+4]=0x3f
                    exercise_mask(complete,pos)
            else:
                if row["mode"]=="loop":
                    expected[pos+3]=1
                exercise_register(complete,pos,row["mode"])
        if row["mode"]=="altered":
            expected[0x2fb]=0x66
            expected[0x31c]=0
            sites.extend((0x2fb,0x31c))
            exercise_altered(complete)
        assert expected==complete,game
        if digest==volleyball_ue:
            exercise_volleyball(image)
            return "database volleyball",sites,[]
        if row["mode"]=="ghouls":
            sites.append(0x9fb)
        return "database "+(row["mode"] if row["mode"]!="direct" else row["evidence"]),sites,[]
    assert complete[32768:]==payload[32768:]
    if image==page:
        return "unchanged",[],[]
    # Account for every changed byte. Only port operands and a single
    # guarded helper with its calling sites are allowed.
    remaining = {i for i,v in enumerate(page) if image[i]!=v}
    direct,calls = [],[]
    for i in range(len(page)-4):
        if page[i:i+2] not in (b"\xdb\xdc",b"\xdb\xc0"):
            continue
        if image[i:i+2]==b"\xdb\xa2":
            direct.append(i)
            remaining.remove(i+1)
        elif image[i]==0xcd:
            addr = int.from_bytes(image[i+1:i+3],"little")
            n = 1 if page[i+2]==0x2f else 2
            assert 0x90<=addr and addr+63<=1024
            assert page[addr-16:addr+80]==bytes([255])*96
            assert image[addr+60:addr+61+n]==page[i+2:i+2+n]+b"\xc9"
            if n==2:
                assert image[i+3]==0
            calls.append(i)
            remaining.difference_update(range(i,i+2+n))
            remaining.difference_update(range(addr,addr+61+n))
    assert not remaining and (calls or direct),game
    for pc in direct+calls:
        exercise(image,pc,pc in calls)
    return ("auto + keyboard" if calls else "auto joystick"),direct+calls,calls

counts = Counter()
report = out/"input-report.csv"
with report.open("w",encoding="utf-8-sig",newline="") as stream:
    writer = csv.writer(stream)
    writer.writerow(["File","Detection","Patched offsets (hex)","Keyboard calls (hex)","Game routine tested","SHA-1 (file)"])
    for game in games:
        result,sites,calls = analyze(game)
        counts[result]+=1
        writer.writerow([str(game.relative_to(sys.argv[1])),result,
                         " ".join(f"{i:04X}" for i in sorted(sites)),
                         " ".join(f"{i:04X}" for i in calls),result.startswith("exact") or result in ("database c","database bc","database loop","database ghouls","database volleyball","database altered"),
                         sha1(game.read_bytes()).hexdigest()])
print(len(games),"images",dict(counts),report)
