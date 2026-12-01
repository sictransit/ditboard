import importlib.util
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "tools" / "oled_dump.py"
spec = importlib.util.spec_from_file_location("oled_dump", SCRIPT)
oled_dump = importlib.util.module_from_spec(spec)
spec.loader.exec_module(oled_dump)


class OledDumpTests(unittest.TestCase):
    def test_requires_end_marker(self):
        lines = ["SCREEN"] + ["00" * 128] * 8
        with self.assertRaises(SystemExit):
            oled_dump.read_dump(lines)

    def test_scaled_pixel_positions(self):
        pages = [bytearray(128) for _ in range(8)]
        pages[0][1] = 0x80
        pages[1][2] = 0x01
        dump = "SCREEN\n" + "\n".join(page.hex() for page in pages) + "\nEND\n"
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "screen.png"
            subprocess.run([sys.executable, str(SCRIPT), "-", str(path), "2"],
                           input=dump, text=True, check=True)
            data = path.read_bytes()
        self.assertEqual(struct.unpack(">II", data[16:24]), (256, 128))
        length = struct.unpack(">I", data[33:37])[0]
        self.assertEqual(data[37:41], b"IDAT")
        raw = zlib.decompress(data[41:41 + length])
        for y in range(128):
            for x in range(256):
                expected = 255 if (x // 2, y // 2) in {(1, 7), (2, 8)} else 0
                self.assertEqual(raw[y * 257 + 1 + x], expected)


if __name__ == "__main__":
    unittest.main()
