"""The no-comments rule, enforced instead of described."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import source_hygiene as sh


class Lexer(unittest.TestCase):
    def test_c_line_and_block_comments(self):
        text = 'int a; // one\n/* two\nthree */\nchar *s = "// not";\n'
        self.assertEqual([sh.normalise(c) for c in sh.c_comments(text)], ["one", "two three"])

    def test_c_string_with_comment_marker_is_data(self):
        text = 'const char *u = "http://x";\nconst char c = \'/\';\n'
        self.assertEqual(list(sh.c_comments(text)), [])

    def test_python_docstring_is_not_a_comment(self):
        text = '"""docs # not a comment"""\n# real\nx = 1  # trailing\n'
        self.assertEqual([sh.normalise(c) for c in sh.python_comments(text)], ["real", "trailing"])

    def test_shell_heredoc_body_is_data(self):
        text = "cat <<'EOF' > f\n#include <x>\n# not a comment\nEOF\n# real\n"
        self.assertEqual([sh.normalise(c) for c in sh.hash_comments(text, heredocs=True)], ["real"])

    def test_shebang_and_tool_directives_are_allowed(self):
        for body in ("! /bin/sh", " SPDX-License-Identifier: MIT", " noqa: E501",
                     " NOLINT", " shellcheck disable=SC2046", " fall through"):
            self.assertIsNotNone(sh.ALLOWED.search(body), body)


class Tree(unittest.TestCase):
    def test_no_new_comments(self):
        extra = sh.new_violations(sh.violations(), sh.load_baseline())
        lines = [f"{rel}: {body}" for rel in sorted(extra) for body in extra[rel]]
        self.assertEqual(lines, [], "new comments in first-party source:\n" + "\n".join(lines))

    def test_baseline_matches_current_legacy_count(self):
        found = sum(len(v) for v in sh.violations().values())
        baseline = sum(len(v) for v in sh.load_baseline().values())
        self.assertEqual(found, baseline, "remove stale baseline entries when legacy comments are deleted")


if __name__ == "__main__":
    unittest.main()
