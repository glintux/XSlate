"""Unit tests for scripts/patch_pngdec.py."""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from patch_pngdec import _patch_crc32, _patch_s3_simd


class PatchPngdecTest(unittest.TestCase):
    def test_s3_simd_guard_is_balanced_and_idempotent(self):
        original = (
            "#ifdef ARDUINO_ARCH_ESP32\n"
            '#include "dsps_fft2r_platform.h"\n'
            "#if (dsps_fft2r_sc16_aes3_enabled == 1)\n"
            "// asm body\n"
            "#endif // dsps_fft2r_sc16_aes3_enabled\n"
            "#endif\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            target = root / "PNGdec" / "src" / "s3_simd_rgb565.S"
            target.parent.mkdir(parents=True)
            target.write_text(original, encoding="utf-8")

            _patch_s3_simd(root, target)
            patched = target.read_text(encoding="utf-8")
            self.assertIn('#if __has_include("dsps_fft2r_platform.h")\n#include "dsps_fft2r_platform.h"', patched)
            self.assertIn("#endif // dsps_fft2r_sc16_aes3_enabled\n#endif // __has_include dsps_fft2r_platform.h\n#endif\n", patched)

            _patch_s3_simd(root, target)
            self.assertEqual(target.read_text(encoding="utf-8"), patched)

    def test_s3_simd_leaves_unexpected_layout_untouched(self):
        original = "#ifdef ARDUINO_ARCH_ESP32\n// changed upstream\n#endif\n"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            target = root / "s3_simd_rgb565.S"
            target.write_text(original, encoding="utf-8")
            _patch_s3_simd(root, target)
            self.assertEqual(target.read_text(encoding="utf-8"), original)

    def test_crc32_rom_patch_is_idempotent(self):
        original = (
            '#include "zutil.h"\n'
            "unsigned long ZEXPORT crc32_z(unsigned long crc, const unsigned char FAR *buf, z_size_t len) {\n"
            "    if (buf == Z_NULL) return 0UL;\n"
            "    return crc;\n"
            "}\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            target = root / "PNGdec" / "src" / "crc32.c"
            target.parent.mkdir(parents=True)
            target.write_text(original, encoding="utf-8")

            _patch_crc32(root, target)
            patched = target.read_text(encoding="utf-8")
            self.assertIn("uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *buf, uint32_t len);", patched)
            self.assertIn("return esp_rom_crc32_le((uint32_t)crc, (const uint8_t *)buf, (uint32_t)len);", patched)
            self.assertEqual(patched.count("esp_rom_crc32_le"), 2)

            _patch_crc32(root, target)
            self.assertEqual(target.read_text(encoding="utf-8"), patched)

    def test_crc32_leaves_unexpected_layout_untouched(self):
        original = '#include "zutil.h"\n#include "zutil.h"\n    if (buf == Z_NULL) return 0UL;\n'
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            target = root / "crc32.c"
            target.write_text(original, encoding="utf-8")
            _patch_crc32(root, target)
            self.assertEqual(target.read_text(encoding="utf-8"), original)


if __name__ == "__main__":
    unittest.main()
