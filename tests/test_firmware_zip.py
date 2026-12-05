# SPDX-License-Identifier: MIT
# Copyright (c) 2026 diskOS contributors
"""Damaged, conflicting or encrypted stock-firmware zips are refused with a coded error."""
from pathlib import Path
import tempfile
import unittest
from unittest import mock
import zipfile

from diskos_installer import imagebuild as ib


class FirmwareZipTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='diskos-fwzip-')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.work = self.root / 'work'
        self.work.mkdir()
        self.archive = self.root / 'fw.zip'
        self.out = self.root / 'stock.squashfs'

    def refused(self, build):
        build(self.archive)
        with self.assertRaises(ib.BuildError) as caught:
            ib.extract_stock_rootfs(str(self.archive), str(self.out), str(self.work), rep=mock.Mock())
        self.assertEqual(caught.exception.code, 'E202')
        self.assertFalse(self.out.exists())

    def test_a_file_that_is_also_a_directory_is_refused(self):
        def build(path):
            with zipfile.ZipFile(path, 'w') as zf:
                zf.writestr('main_os/ota_v1/file', b'x')
                zf.writestr('main_os/ota_v1/file/child', b'y')
        self.refused(build)

    def test_a_member_with_a_bad_crc_is_refused(self):
        def build(path):
            with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_STORED) as zf:
                zf.writestr('main_os/ota_v1/file', b'payload-bytes')
            raw = path.read_bytes()
            path.write_bytes(raw.replace(b'payload-bytes', b'payload-BYTES'))
        self.refused(build)

    def test_an_encrypted_member_is_refused(self):
        def build(path):
            with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_STORED) as zf:
                zf.writestr('main_os/ota_v1/file', b'secret')
            raw = bytearray(path.read_bytes())
            raw[6] |= 1
            raw[raw.rfind(b'PK\x01\x02') + 8] |= 1
            path.write_bytes(bytes(raw))
        self.refused(build)


if __name__ == '__main__':
    unittest.main()
