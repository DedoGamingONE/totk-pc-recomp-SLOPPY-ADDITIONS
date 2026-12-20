"""Synthetic TexToGo checks for the material index. Run with python tests/matl_index_check.py."""
import io
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import matl_index as index  # noqa: E402


def texture(width, height, mips, surfaces, code=0x0901, sized=True):
    """Pack (layer, mip, raw bytes) surfaces in the given order."""
    header = bytearray(0x50)
    struct.pack_into("<HH4s3HB", header, 0, 0x50, 0x11, b"6PK0", width, height, len(surfaces) // mips, mips)
    struct.pack_into("<H", header, 0x3C, code)
    lengths, frames = bytearray(), bytearray()
    for layer, mip, raw in surfaces:
        header += struct.pack("<HBB", layer, mip, 0xA1)
        if sys.version_info >= (3, 14):
            frame = index.zstd.compress(raw, options={index.zstd.CompressionParameter.content_size_flag: int(sized)})
        else:
            frame = index.zstd.ZstdCompressor(write_content_size=sized).compress(raw)
        lengths += struct.pack("<II", len(frame), 1)
        frames += frame
    return bytes(header + lengths + frames)


class MaterialIndex(unittest.TestCase):
    def test_selects_first_fitting_mip_of_layer_zero_by_entry(self):
        surfaces = [(1, 1, bytes(2048)), (0, 0, bytes(8192)), (0, 1, b"\x55" * 2048), (1, 0, bytes(8192))]
        for w, h, expected in [(128, 64, 0xC9C875E930D15F97), (64, 128, 0x890415E758D7E017)]:
            data = texture(w, h, 2, surfaces, sized=False)
            self.assertEqual(index.content_id(data), (expected, w, h, 0x0901))

    def test_uses_only_the_first_4096_bytes_of_a_large_mip(self):
        for tail in (b"\xAA", b"\xBB"):
            data = texture(64, 64, 2, [(0, 0, b"\x01" * 4096 + tail * 12288), (0, 1, bytes(4096))], code=0x0A01)
            self.assertEqual(index.content_id(data), (0xF63ADEC00292E4B7, 64, 64, 0x0A01))

    def test_single_mip_textures_stride_sample_across_mip_zero(self):
        small = texture(32, 16, 1, [(0, 0, b"\x03" * 512)])
        self.assertEqual(index.content_id(small), (0x2C8F6BCF771DABC7, 32, 16, 0x0901))
        large_a = texture(512, 1024, 1, [(0, 0, b"\x01" * 4096 + b"\xAA" * 12288)])
        large_b = texture(512, 1024, 1, [(0, 0, b"\x01" * 4096 + b"\xBB" * 12288)])
        self.assertIsNotNone(index.content_id(large_a))
        self.assertIsNotNone(index.content_id(large_b))
        self.assertNotEqual(index.content_id(large_a), index.content_id(large_b))

    def test_no_id_without_a_small_enough_level_when_mipped(self):
        self.assertIsNone(index.content_id(texture(256, 64, 2, [(0, 0, bytes(16384)), (0, 1, bytes(4096))])))

    def test_rejects_bad_headers_tables_and_missing_frames(self):
        data = texture(32, 16, 2, [(0, 0, b"\x03" * 512), (0, 1, bytes(512))])
        self.assertEqual(index.content_id(data), (0x2C8F6BCF771DABC7, 32, 16, 0x0901))
        for invalid in (data[:12], b"\0\0" + data[2:], data[:8] + b"\0\0" + data[10:],
                        data[:0x54], data[:0x58] + bytes(4) + data[0x5C:], data[:-1]):
            self.assertIsNone(index.content_id(invalid))

    def test_overrides_are_resolved_before_indexing(self):
        with tempfile.TemporaryDirectory() as tmp:
            base, mod, out = Path(tmp, "TexToGo"), Path(tmp, "mod"), Path(tmp, "index.tsv")
            base.mkdir()
            mod.mkdir()
            old = texture(64, 64, 2, [(0, 0, b"\x01" * 4096), (0, 1, bytes(1024))])
            new = texture(64, 64, 2, [(0, 0, b"\x02" * 4096), (0, 1, bytes(1024))])
            for name in ("item.0", "item.1", "hidden", "broken"):
                (base / (name + ".txtg")).write_bytes(old)
            (mod / "item.1.txtg").write_bytes(new)
            (mod / "Hidden.TXTG").write_bytes(texture(256, 64, 2, [(0, 0, bytes(16384)), (0, 1, bytes(4096))]))
            (mod / "broken.txtg").write_bytes(new[:0x68] + bytes(len(new) - 0x68))
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(index.main([tmp, str(mod), "-o", str(out)]), 0)
            self.assertIn("broken.txtg", errors.getvalue())
            self.assertEqual(out.read_bytes(), b"f63adec00292e4b7\titem.0\t64\t64\t0x0901\n"
                                               b"4ed27017f76ed4b7\titem.1\t64\t64\t0x0901\n")


if __name__ == "__main__":
    unittest.main()
