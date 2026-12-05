# SPDX-License-Identifier: MIT
# Copyright (c) 2026 diskOS contributors
"""Saved installer state: a damaged file stays distinguishable from a fresh install."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from diskos_installer import state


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


if __name__ == '__main__':
    unittest.main()
