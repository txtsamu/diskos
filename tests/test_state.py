# SPDX-License-Identifier: MIT
# Copyright (c) 2026 diskOS contributors
"""Saved installer state: a damaged file stays distinguishable from a fresh install."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from diskos_installer import imagebuild, service, state


class LoadTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='diskos-state-')
        self.addCleanup(self.tmp.cleanup)
        self.home = Path(self.tmp.name, 'state')
        patcher = mock.patch.dict(os.environ, {'DISKOS_INSTALLER_HOME': str(self.home)})
        patcher.start()
        self.addCleanup(patcher.stop)
        state.state_dir()

    def write(self, text):
        (self.home / 'state.json').write_text(text, encoding='utf-8')

    def test_a_missing_state_file_is_an_empty_dict(self):
        self.assertEqual(state.load(), {})

    def test_a_saved_state_round_trips(self):
        state.save({'phase': 'prepared', 'installed': False})
        self.assertEqual(state.load()['phase'], 'prepared')

    def test_unparsable_json_is_reported_as_damaged(self):
        self.write('{not json')
        self.assertEqual(state.load(), {'_corrupt': True})

    def test_valid_json_that_is_not_an_object_is_reported_as_damaged(self):
        for text in ('null', '[]', '42', '"text"', 'true'):
            with self.subTest(state=text):
                self.write(text)
                self.assertEqual(state.load(), {'_corrupt': True})

    def test_saving_over_a_damaged_state_clears_the_marker(self):
        self.write('[]')
        saved = state.load()
        saved.update({'phase': 'prepared'})
        state.save(saved)
        loaded = state.load()
        self.assertNotIn('_corrupt', loaded)
        self.assertEqual(loaded['phase'], 'prepared')

    def test_a_damaged_state_does_not_claim_diskos_is_installed(self):
        self.write('null')
        self.assertFalse(state.load().get('installed'))


class GenerationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='diskos-state-')
        self.addCleanup(self.tmp.cleanup)
        self.home = Path(self.tmp.name, 'state')
        patcher = mock.patch.dict(os.environ, {'DISKOS_INSTALLER_HOME': str(self.home)})
        patcher.start()
        self.addCleanup(patcher.stop)
        state.state_dir()
        self.image = Path(self.tmp.name, 'stock.bin')
        self.image.write_bytes(b'hsqs' + bytes(range(8)))

    def stage(self):
        gen, _ = state.stage_stock_generation(str(self.image), {'main_os_ver': '240'})
        return gen

    def directory(self, gen):
        return Path(state.generation_paths(gen)[0]).parent

    def test_the_restore_pad_lands_in_scratch_not_in_the_backup_generation(self):
        gen = self.stage()
        state.promote_generation(gen)
        padded = service._ensure_full_size(state.stock_paths()[0], mock.Mock())
        self.assertEqual(os.path.getsize(padded), imagebuild.IMG_SIZE)
        self.assertEqual(Path(padded).parent, self.home / 'build')
        self.assertEqual(sorted(os.listdir(self.directory(gen))),
                         ['stock.bin', 'stock.json', 'stock.sha256'])

    def test_prune_reclaims_a_backup_that_was_repadded_for_restore(self):
        old = self.stage()
        state.promote_generation(old)
        service._ensure_full_size(state.stock_paths()[0], mock.Mock())
        keeper = self.stage()
        state.promote_generation(keeper)
        self.stage()
        newest = self.stage()
        self.assertEqual(state.prune_generations(newest), [old])
        self.assertNotIn(old, state._gen_names())
        self.assertFalse(self.directory(old).exists())

    def test_a_stray_file_does_not_wedge_discard(self):
        old = self.stage()
        state.promote_generation(old)
        newer = self.stage()
        state.promote_generation(newer)
        (self.directory(old) / 'stray.bin').write_bytes(b'x')
        self.assertTrue(state.discard_generation(old))
        self.assertFalse(self.directory(old).exists())
        self.assertEqual(state._gen_names(), [newer])


if __name__ == '__main__':
    unittest.main()
