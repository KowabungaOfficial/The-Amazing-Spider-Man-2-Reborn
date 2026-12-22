# Unpacks Beenox Goliath .pkz archives as The Amazing Spider-Man 2 (2014) has them.
# Header: u32 magic 0xBABEB1B0, sector size (0x8000), first sector's offset, largest chunk; u64 packed size, unpacked size;
# u32 chunk count; then a map (one u32 for each 32 KB of unpacked data, plus one) of the chunk each block starts in, padding to
# 8 bytes (0xAA), and a u64 for each chunk: where it ends in the unpacked data. Chunk i is a zlib stream filling sector i
# after the header, cut at the sector's end (no final block), so it is read only until its unpacked size is reached.
import struct, zlib, sys
def header(d):
    magic, sec, start, maxchunk = struct.unpack_from('<4I', d, 0)
    assert magic == 0xBABEB1B0, hex(magic)
    psize, usize = struct.unpack_from('<2Q', d, 16)
    n = struct.unpack_from('<I', d, 32)[0]
    at = 36 + 4 * ((usize + 0x7fff) // 0x8000 + 1)
    at = (at + 7) & ~7
    return sec, start, maxchunk, psize, usize, n, at, list(struct.unpack_from('<%dQ' % n, d, at))
def _chunk(d, pos, sec, want, step):
    z = zlib.decompressobj(); got = bytearray(); k = pos
    while len(got) < want and k < pos + sec:
        got += z.decompress(d[k:k + step]); k += step
    return bytes(got[:want])
def unpack(path):
    d = open(path, 'rb').read()
    sec, start, maxchunk, psize, usize, n, at, ends = header(d)
    assert ends[-1] == usize, (hex(ends[-1]), hex(usize))
    out = bytearray(); prev = 0
    for i, e in enumerate(ends):
        want = e - prev; pos = start + i * sec
        try: c = _chunk(d, pos, sec, want, 512)
        except zlib.error: c = _chunk(d, pos, sec, want, 1)
        if len(c) != want: raise ValueError('chunk %d short' % i)
        out += c; prev = e
    return bytes(out)
if __name__ == '__main__':
    o = unpack(sys.argv[1]); open(sys.argv[2], 'wb').write(o); print(len(o))
