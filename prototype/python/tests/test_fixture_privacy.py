"""The committed fixtures carry no account, email, token or personal path.

The user name and home directory are read at test time, so they are never
written into the repository.
"""
import getpass
import os
import re
import subprocess
import unittest

from tests.helpers import FIXTURES

FORBIDDEN = ("@", "auth", "token", "creator_user_id", "creator_account_id", "base_instructions\": {\"text\": \"You")


def fixture_texts():
    for p in sorted(FIXTURES.rglob("*")):
        if p.is_file() and p.suffix == ".jsonl":
            yield p, p.read_text()


def personal_words():
    words = set()
    try:
        words.add(getpass.getuser())
    except Exception:
        pass
    try:
        name = subprocess.run(["git", "config", "user.name"], capture_output=True, text=True).stdout
        words |= {w for w in re.split(r"\W+", name) if len(w) >= 3}
    except FileNotFoundError:
        pass
    return {w for w in words if w}


class Privacy(unittest.TestCase):
    def test_fixtures_exist(self):
        self.assertGreaterEqual(len(list(fixture_texts())), 20)

    def test_no_forbidden_strings(self):
        for p, text in fixture_texts():
            for s in FORBIDDEN:
                with self.subTest(file=p.name, s=s):
                    self.assertNotIn(s, text.lower() if s.isalpha() else text)

    def test_no_home_or_user_name(self):
        home = os.path.expanduser("~")
        words = personal_words()
        for p, text in fixture_texts():
            with self.subTest(file=p.name):
                self.assertNotIn(home, text)
                self.assertIsNone(re.search(r"/(?:Users|home)/(?!HOME)", text))
                for w in words:
                    self.assertIsNone(re.search(r"(?i)\b" + re.escape(w) + r"\b", text), "a personal name is present")

    def test_only_placeholders_for_text(self):
        for p, text in fixture_texts():
            for m in re.finditer(r'"(?:text|last_agent_message|input|output)": "([^"]*)"', text):
                with self.subTest(file=p.name):
                    self.assertTrue(m.group(1).startswith("[redacted "), m.group(1)[:60])
