"""Generate small synthetic PNGs used by the offline example package."""
from pathlib import Path
import struct
import zlib


def write_png(path, x0, y0, width, height):
    """Write RGB pixels with stable nonconstant texture; crops share exact pixels."""
    pixels = bytearray()
    for y in range(y0, y0 + height):
        pixels.append(0)
        for x in range(x0, x0 + width):
            value = ((x * 73 + y * 31) ^ (x * y * 17)) & 255
            pixels.extend((value, (value * 3) & 255, (value * 7) & 255))

    def chunk(kind, content):
        """Serialize a PNG chunk with its CRC."""
        return struct.pack(">I", len(content)) + kind + content + struct.pack(
            ">I", zlib.crc32(kind + content) & 0xffffffff)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                          chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1] / "script/examples/offline/template_smoke.gcase"
    write_png(root / "scene.png", 0, 0, 64, 48)
    write_png(root / "target.png", 11, 9, 9, 7)
