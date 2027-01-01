"""Verify payload offsets, menu and mapper IDs in the actual generated UF2."""
from build import out,root
import subprocess
import struct

firmware = (root/"pico/explorer/build/explorer.bin").read_bytes()
menu = (root/"msx/dist/menu.rom").read_bytes()
base = (len(firmware)+4095)&~4095
subprocess.run([root/"tool/dist/explorer.exe"],cwd=out,check=True)
raw = (out/"explorer.uf2").read_bytes()
image = bytearray()
for pos in range(0,len(raw),512):
    block = raw[pos:pos+512]
    addr,n,num = struct.unpack_from("<III",block,12)
    assert addr == 0x10000000+len(image) and n==256 and num==pos//512
    image.extend(block[32:32+n])
assert image[:len(firmware)]==firmware
assert image[base:base+32768]==menu
names = set()
for i in range(2):
    name,board,size,offset = struct.unpack_from("<71sBII",image,base+32768+80*i)
    name = name.rstrip(b"\0 ").decode()
    assert board == 25 and name in ("diagnostic.sms","banks.sms")
    assert image[base+offset:base+offset+size]==(out/name).read_bytes()
    names.add(name)
assert len(names)==2
print("PASS UF2 firmware, menu, mapper metadata and both original SMS images")
