"""Cut a relocatable SPU module's bytes (the image a GET lands in a context slot) out of the game's EBOOT elf, for the replay tests that need
the module's own constants and tables in the local store (aud_dec_native.c: the shuffle patterns at 0x5870.., the twiddle table at 0x6010..).

    python -I module_image.py <eboot.elf> <ea hex> <span hex> <out file>     e.g. EBOOT_upd104.elf 8F7300 8080 module.bin

The first LOAD segment maps VA -> file offset 1:1 minus its VirtAddr (0x10000 in this game); anything else stops. The output is game data: it
is written under the test's scratch directory only, never into the source tree."""
import struct
import sys


def main():
    elf, ea, span, out = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16), sys.argv[4]
    d = open(elf, "rb").read()
    if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 2:
        sys.exit("FAIL: %s is not a 64-bit big-endian ELF" % elf)
    phoff, = struct.unpack(">Q", d[0x20:0x28])
    phentsize, phnum = struct.unpack(">HH", d[0x36:0x3A])
    for i in range(phnum):
        p_type, p_flags, p_off, p_va, p_pa, p_filesz, p_memsz, p_align = struct.unpack(">IIQQQQQQ", d[phoff + i * phentsize:phoff + i * phentsize + 56])
        if p_type == 1 and p_va <= ea and ea + span <= p_va + p_filesz:
            b = d[p_off + (ea - p_va):p_off + (ea - p_va) + span]
            open(out, "wb").write(b)
            print("module image: %d bytes at EA 0x%X -> %s" % (len(b), ea, out))
            return
    sys.exit("FAIL: EA 0x%X..0x%X is not inside one LOAD segment of %s" % (ea, ea + span, elf))


if __name__ == "__main__":
    main()
