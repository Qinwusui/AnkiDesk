"""Tests for refusing unsigned or malformed PE images before release verification."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from windows_signing import verify


def pe_with_table(magic, offset, length):
    pe = 64
    header = pe+24
    directories = 96 if magic == 0x10b else 112
    data = bytearray(512)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 60, pe)
    data[pe:pe+4] = b'PE\0\0'
    struct.pack_into('<H', data, pe+20, directories+16*8)
    struct.pack_into('<H', data, header, magic)
    struct.pack_into('<I', data, header+directories-4, 16)
    struct.pack_into('<II', data, header+directories+32, offset, length)
    return data


class WindowsSigning(unittest.TestCase):
    @patch('windows_signing.subprocess.run')
    def test_requires_embedded_certificate_table_for_both_pe_formats(self, run):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp)/'candidate.exe'
            for magic in (0x10b, 0x20b):
                for offset, size in ((0, 0), (497, 15), (496, 8), (496, 17), (496, 15)):
                    with self.subTest(magic=magic, offset=offset, size=size):
                        exe.write_bytes(pe_with_table(magic, offset, size))
                        with self.assertRaises(ValueError):
                            verify('test-signer', exe)
                run.assert_not_called()
                exe.write_bytes(pe_with_table(magic, 496, 16))
                verify('test-signer', exe)
                run.assert_called_once_with(['test-signer', 'verify', exe], check=True, timeout=180)
                run.reset_mock()


if __name__ == '__main__':
    unittest.main()
