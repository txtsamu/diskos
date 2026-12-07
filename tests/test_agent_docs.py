"""Agent instructions stay small, linked, and backed by executable checks."""
import json
import os
import pathlib
import re
import stat
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
AGENT_DOCS = [
    ROOT / "CLAUDE.md",
    ROOT / "agents" / "AGENTS.md",
    ROOT / "docs" / "agents" / "domain.md",
    ROOT / "docs" / "agents" / "issue-tracker.md",
]
SIZE_CAPS = {
    "CLAUDE.md": 1200,
    "agents/AGENTS.md": 3500,
    "docs/agents/domain.md": 900,
    "docs/agents/issue-tracker.md": 1800,
}
LINK = re.compile(r"\[[^\]]*\]\(([^)]+)\)")


class Layout(unittest.TestCase):
    def test_agent_docs_exist(self):
        for path in AGENT_DOCS:
            self.assertTrue(path.is_file(), path)

    def test_redundant_docs_are_gone(self):
        self.assertFalse((ROOT / "agents" / "README.md").exists())
        self.assertFalse((ROOT / "docs" / "agents" / "triage-labels.md").exists())

    def test_docs_stay_small(self):
        for rel, cap in SIZE_CAPS.items():
            size = (ROOT / rel).stat().st_size
            self.assertLessEqual(size, cap, f"{rel} is {size} bytes; cap is {cap}")

    def test_relative_links_resolve(self):
        broken = []
        for doc in AGENT_DOCS:
            for target in LINK.findall(doc.read_text(encoding="utf-8")):
                if target.startswith(("http://", "https://", "#", "mailto:")):
                    continue
                path = (doc.parent / target.split("#")[0]).resolve()
                if not path.exists():
                    broken.append(f"{doc.relative_to(ROOT)} -> {target}")
        self.assertEqual(broken, [])


class Labels(unittest.TestCase):
    def test_five_canonical_roles(self):
        data = json.loads((ROOT / "docs" / "agents" / "labels.json").read_text())
        self.assertEqual(data["repo"], "txtsamu/diskos")
        self.assertEqual(set(data["roles"]), {
            "needs-triage", "needs-info", "ready-for-agent", "ready-for-human", "wontfix",
        })

    def test_roles_map_to_themselves(self):
        data = json.loads((ROOT / "docs" / "agents" / "labels.json").read_text())
        for role, label in data["roles"].items():
            self.assertEqual(role, label)


class Tracker(unittest.TestCase):
    def test_wrapper_pins_the_fork(self):
        wrapper = ROOT / "tools" / "gh-diskos"
        mode = wrapper.stat().st_mode
        self.assertTrue(mode & stat.S_IXUSR, "tools/gh-diskos must be executable")
        out = subprocess.run([str(wrapper), "repo"], capture_output=True, text=True, check=True)
        self.assertEqual(out.stdout.strip(), "txtsamu/diskos")

    def test_checkpoint_is_executable(self):
        path = ROOT / "tools" / "checkpoint.sh"
        self.assertTrue(path.stat().st_mode & stat.S_IXUSR)
        self.assertIn("origin dev", path.read_text())

    def test_claude_points_at_enforcement(self):
        text = (ROOT / "CLAUDE.md").read_text(encoding="utf-8")
        for needle in ("tests/source_hygiene.py", "tools/checkpoint.sh", "tools/gh-diskos",
                       "docs/agents/labels.json"):
            self.assertIn(needle, text)


if __name__ == "__main__":
    unittest.main()
