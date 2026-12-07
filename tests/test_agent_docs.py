"""The root instruction file stays minimal and backed by executable checks."""
import json
import pathlib
import re
import stat
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
LINK = re.compile(r"\[[^\]]*\]\(([^)]+)\)")
REMOVED = [
    "agents/AGENTS.md",
    "agents/README.md",
    "docs/agents/domain.md",
    "docs/agents/issue-tracker.md",
    "docs/agents/triage-labels.md",
]


class Layout(unittest.TestCase):
    def test_root_is_minimal(self):
        text = (ROOT / "CLAUDE.md").read_text(encoding="utf-8")
        self.assertLessEqual(len(text.encode()), 300)
        self.assertIn("Do not add comments", text)
        self.assertIn("tools/checkpoint.sh", text)

    def test_no_prose_instruction_tree(self):
        for rel in REMOVED:
            self.assertFalse((ROOT / rel).exists(), f"{rel} came back")

    def test_relative_links_resolve(self):
        broken = []
        for doc in (ROOT / "CLAUDE.md", ROOT / "CONTRIBUTING.md"):
            for target in LINK.findall(doc.read_text(encoding="utf-8")):
                if target.startswith(("http://", "https://", "#", "mailto:")):
                    continue
                if not (doc.parent / target.split("#")[0]).resolve().exists():
                    broken.append(f"{doc.name} -> {target}")
        self.assertEqual(broken, [])


class Labels(unittest.TestCase):
    def test_five_canonical_roles(self):
        data = json.loads((ROOT / "docs" / "agents" / "labels.json").read_text())
        self.assertEqual(data["repo"], "txtsamu/diskos")
        self.assertEqual(set(data["roles"]), {
            "needs-triage", "needs-info", "ready-for-agent", "ready-for-human", "wontfix",
        })


class Tracker(unittest.TestCase):
    def test_wrapper_pins_the_fork(self):
        wrapper = ROOT / "tools" / "gh-diskos"
        self.assertTrue(wrapper.stat().st_mode & stat.S_IXUSR)
        out = subprocess.run([str(wrapper), "repo"], capture_output=True, text=True, check=True)
        self.assertEqual(out.stdout.strip(), "txtsamu/diskos")

    def test_checkpoint_runs_the_guards(self):
        text = (ROOT / "tools" / "checkpoint.sh").read_text(encoding="utf-8")
        self.assertTrue((ROOT / "tools" / "checkpoint.sh").stat().st_mode & stat.S_IXUSR)
        for needle in ("test_source_hygiene", "test_error_codes", "test_windows_flash",
                       "check-theme", "origin dev"):
            self.assertIn(needle, text)

    def test_enforcement_files_exist(self):
        for rel in ("tests/source_hygiene.py", "tests/test_source_hygiene.py",
                    "tests/test_error_codes.py", ".github/workflows/hygiene.yml"):
            self.assertTrue((ROOT / rel).is_file(), rel)


if __name__ == "__main__":
    unittest.main()
