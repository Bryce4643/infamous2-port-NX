"""Run with a host build of bink_native.so and the US splash_america.bik."""
import ctypes as c
import hashlib
from pathlib import Path
import struct
import sys


def verify(library, clip):
    codec = c.CDLL(str(library.resolve()))
    codec.bink_native_open.argtypes = [c.c_uint32] * 4
    codec.bink_native_open.restype = c.c_void_p
    codec.bink_native_decode.argtypes = [
        c.c_void_p, c.c_char_p, c.c_size_t, c.c_uint, c.c_void_p, c.c_size_t,
    ]
    codec.bink_native_decode.restype = c.c_int
    codec.bink_native_close.argtypes = [c.c_void_p]
    codec.bink_native_close.restype = None
    tag, _, count, _, _, width, height, _, _, flags, tracks = struct.unpack_from("<11I", clip)
    assert (count, width, height, tracks) == (353, 1280, 720, 6)
    offsets = [v & ~1 for v in struct.unpack_from(f"<{count}I", clip, 44 + tracks * 12)]
    packets = [clip[a:b] for a, b in zip(offsets, offsets[1:] + [len(clip)])]
    surface = c.create_string_buffer(width * height * 3 // 2)
    digest = hashlib.sha256()
    assert not codec.bink_native_open(tag, width, height, 1)
    assert not codec.bink_native_open(tag, 0, height, flags)
    for pass_number in range(2):
        movie = codec.bink_native_open(tag, width, height, flags)
        assert movie
        try:
            assert not codec.bink_native_open(tag, width, height, flags)
            for frame_number, packet in enumerate(packets if pass_number == 0 else packets[:2]):
                percent = codec.bink_native_decode(movie, packet, len(packet), tracks, surface, len(surface))
                assert 0 <= percent <= 100
                frame_hash = hashlib.sha256(surface).digest()
                if pass_number == 0:
                    digest.update(frame_hash + bytes([percent]))
                if frame_number == 0:
                    assert frame_hash.hex() == "3214803d8be74416f3de93f30363f4c6b0703d0415ff259505189fd8f9c5d31d"
            previous = bytes(surface)
            packet = packets[0]
            if pass_number == 0:
                assert codec.bink_native_decode(movie, packet, len(packet), tracks, surface, len(surface)-1) < 0
            else:
                assert codec.bink_native_decode(movie, b"\xff"*4, 4, tracks, surface, len(surface)) < 0
            assert codec.bink_native_decode(movie, packet, len(packet), tracks, surface, len(surface)) < 0
            assert previous == bytes(surface)
        finally:
            codec.bink_native_close(movie)
    # Each entry is the original lifted game's Y/V/U SHA-256 and its one-byte completion code.
    assert digest.hexdigest() == "1fe29d2d1c214e36337e7feac2227712d279de3bafa131fa22496bf0cf071b78"
    print("353 original frame hashes and completion values matched; reopen and failure checks passed")


if __name__ == "__main__":
    library, clip = map(Path, sys.argv[1:])
    verify(library, clip.read_bytes())
