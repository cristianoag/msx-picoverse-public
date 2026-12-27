# moov_end.py IN OUT: the MP4's moov box after its mdat (the chunk offsets fixed)
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
boxes, i = [], 0
while i + 8 <= len(d):
    sz, ty = struct.unpack('>I4s', d[i:i + 8]); boxes.append((ty, i, sz)); i += sz
get = {t: bytearray(d[o:o + s]) for t, o, s in boxes}
moov = get[b'moov']
shift = -(len(moov))
def fix(b, start, end):
    j = start
    while j + 8 <= end:
        sz, ty = struct.unpack('>I4s', b[j:j + 8])
        if sz < 8: return
        if ty in (b'trak', b'mdia', b'minf', b'stbl'): fix(b, j + 8, j + sz)
        elif ty == b'stco':
            n = struct.unpack('>I', b[j + 12:j + 16])[0]
            for k in range(n):
                p = j + 16 + 4 * k
                b[p:p + 4] = struct.pack('>I', struct.unpack('>I', b[p:p + 4])[0] + shift)
        j += sz
fix(moov, 8, len(moov))
out = get[b'ftyp'] + get.get(b'free', b'') + get[b'mdat'] + moov
open(sys.argv[2], 'wb').write(out)
