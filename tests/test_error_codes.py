"""Every raised installer error code is documented in docs/INSTALL.md."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
INSTALLER = ROOT / "diskos_installer"
INSTALL_DOC = ROOT / "docs" / "INSTALL.md"

ABSTRACT = {"E000", "E100", "E200", "E300"}
NON_ERROR = {"F001"}


def raised_codes():
    codes = set()
    for path in INSTALLER.rglob("*.py"):
        text = path.read_text(encoding="utf-8")
        for match in re.finditer(r'code\s*=\s*["\']([EF]\d{3})["\']', text):
            codes.add(match.group(1))
        for match in re.finditer(r'\(\s*["\']([EF]\d{3})["\']\s*,', text):
            codes.add(match.group(1))
    return codes


def documented_codes():
    codes = set()
    for line in INSTALL_DOC.read_text(encoding="utf-8").splitlines():
        if not line.startswith("|"):
            continue
        cell = line.split("|")[1]
        for first, last in re.findall(r"([EF]\d{3})\s*-\s*([EF]\d{3})", cell):
            for number in range(int(first[1:]), int(last[1:]) + 1):
                codes.add(f"{first[0]}{number:03d}")
        codes.update(re.findall(r"[EF]\d{3}", cell))
    return codes


class ErrorCodes(unittest.TestCase):
    def test_every_raised_code_is_documented(self):
        missing = sorted(raised_codes() - documented_codes() - ABSTRACT - NON_ERROR)
        self.assertEqual(missing, [], f"raised but not in docs/INSTALL.md: {missing}")

    def test_codes_use_the_documented_namespaces(self):
        bad = sorted(c for c in raised_codes() if not re.fullmatch(r"[EF][0-9]{3}", c))
        self.assertEqual(bad, [])

    def test_doc_table_is_not_empty(self):
        self.assertGreater(len(documented_codes()), 40)


if __name__ == "__main__":
    unittest.main()
