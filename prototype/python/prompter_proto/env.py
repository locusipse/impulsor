"""The environment around a scenario: fixtures, host config, quiet and teardown.

Findings folded in:

- 12: :func:`snapshot`, :func:`verify` and :func:`rebuild` treat a fixture
  as "snapshot, run, archive, restore" with a digest manifest in
  ``shasum -a 256`` format, generalized from ``rebuild_fixture.sh``: verify
  every listed digest, no unlisted file, and every listed git repository at
  its base commit only.
- 30: :class:`TomlToggles` records each config change as a ``from``/``to``
  pair keyed by ``[table]`` header and key, and reverts by matching that
  header, key and value, never by line number (inserting the trust entry
  moved the plugin line from 365 to 368; gate 13 F8). Editing stays
  line-based; it is not a TOML parser.
- 9, 28: :func:`quiesce` waits until no rollout in a given thread tree has
  changed for N seconds, re-resolving the tree on each poll so late children
  count.
- 10, 30: :class:`Teardown` runs named steps in a fixed order, each with a
  model-free check, and stops at the first failure.
"""
from __future__ import annotations

import fnmatch
import json
import os
import re
import shutil
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable

from .evidence import sha256_file

# ---------- fixture manifests ----------

_MANIFEST_LINE = re.compile(r"^([0-9a-f]{64})  (.+)$")


def _excluded(rel: str, exclude: Iterable[str]) -> bool:
    """fnmatch globs; ``*`` also matches ``/``, so ``repos/origin-*`` covers a whole bare repository."""
    return any(fnmatch.fnmatch(rel, pat) for pat in exclude)


def list_files(root, exclude: Iterable[str] = ("*/.git/*", ".git/*")) -> list[str]:
    """Regular files under ``root`` (relative, sorted), skipping ``exclude`` globs."""
    root = Path(root)
    exclude = tuple(exclude)
    out = []
    for dirpath, _dirs, files in os.walk(root):
        for name in files:
            p = Path(dirpath, name)
            if p.is_symlink() or not p.is_file():
                continue
            rel = p.relative_to(root).as_posix()
            if not _excluded(rel, exclude):
                out.append(rel)
    return sorted(out)


def snapshot(root, exclude: Iterable[str] = ("*/.git/*", ".git/*")) -> dict[str, str]:
    """``{relative path: sha256}`` for every file under ``root``."""
    return {rel: sha256_file(Path(root, rel)) for rel in list_files(root, exclude)}


def write_manifest(manifest: dict[str, str], path) -> None:
    with open(path, "w") as f:
        for rel in sorted(manifest):
            f.write(f"{manifest[rel]}  {rel}\n")


def load_manifest(path) -> dict[str, str]:
    """Read a ``shasum -a 256`` listing; other lines (comments, notes) are ignored, as rebuild_fixture.sh does."""
    out = {}
    with open(path) as f:
        for line in f:
            m = _MANIFEST_LINE.match(line.rstrip("\n"))
            if m:
                out[m.group(2)] = m.group(1)
    return out


@dataclass
class VerifyResult:
    changed: list[str] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)
    unlisted: list[str] = field(default_factory=list)
    repos: dict[str, str] = field(default_factory=dict)  # repo -> problem

    @property
    def ok(self) -> bool:
        return not (self.changed or self.missing or self.unlisted or self.repos)


def verify(root, manifest: dict[str, str], exclude: Iterable[str] = ("*/.git/*", ".git/*"),
           repos: Iterable[str] = (), base: str | None = None, git: Callable = None) -> VerifyResult:
    """Check ``root`` against ``manifest``: digests, no missing and no unlisted file.

    For each path in ``repos`` (relative to ``root``) with ``base`` given, the
    repository must hold exactly one commit, ``base``, with a clean status
    including ignored files, as rebuild_fixture.sh checks.
    """
    root = Path(root)
    res = VerifyResult()
    have = set(list_files(root, exclude))
    for rel, digest in manifest.items():
        p = root / rel
        if not p.is_file():
            res.missing.append(rel)
        elif sha256_file(p) != digest:
            res.changed.append(rel)
    res.unlisted = sorted(have - set(manifest))
    git = git or _git
    for r in repos:
        if base is None:
            break
        path = root / r
        n = git(path, "rev-list", "--all").split()
        head = git(path, "rev-parse", "HEAD").strip()
        dirty = git(path, "status", "--porcelain", "--ignored").strip() if (path / ".git").exists() else ""
        if len(n) != 1 or not head.startswith(base):
            res.repos[r] = f"{len(n)} commits, HEAD {head[:12]}"
        elif dirty:
            res.repos[r] = "dirty"
    return res


def _git(path, *args) -> str:
    p = subprocess.run(["git", "-C", str(path), *args], capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"git -C {path} {' '.join(args)}: {p.stderr.strip()}")
    return p.stdout


class FixtureError(RuntimeError):
    pass


def rebuild(source, dest, manifest: dict[str, str], *, exclude: Iterable[str] = ("*/.git/*", ".git/*"),
            prepare: Callable[[Path], None] | None = None, repos: Iterable[str] = (), base: str | None = None,
            git: Callable = None) -> VerifyResult:
    """Restore a fixture at ``dest`` from an evidence copy at ``source``, then verify it.

    The pattern of rebuild_fixture.sh: refuse if ``dest`` exists or ``source``
    is missing; copy preserving metadata and symlinks; run the scenario's own
    ``prepare(dest)`` (for T-071, resetting the projects from colours-d);
    reset each repository in ``repos`` to ``base`` (``reset --hard``,
    ``clean -fdx``, expire the reflog, ``gc --prune=now``); and verify. The
    caller decides what to do with a failed :class:`VerifyResult`; nothing is
    removed on failure, so the state can be inspected.
    """
    source, dest = Path(source), Path(dest)
    if dest.exists():
        raise FixtureError(f"refuse: {dest} exists")
    if not source.is_dir():
        raise FixtureError(f"refuse: no evidence copy at {source}")
    shutil.copytree(source, dest, symlinks=True)
    if prepare:
        prepare(dest)
    git = git or _git
    if base:
        for r in repos:
            path = dest / r
            git(path, "reset", "-q", "--hard", base)
            git(path, "clean", "-qfdx")
            git(path, "reflog", "expire", "--expire=now", "--all")
            git(path, "gc", "-q", "--prune=now")
    return verify(dest, manifest, exclude, repos, base, git)


# ---------- host config toggles ----------

@dataclass
class Change:
    """One key set in one ``[table]``. ``before`` is None when the key (or table) did not exist."""
    file: str
    table: str
    key: str
    before: str | None
    after: str
    created_table: bool = False

    def as_dict(self) -> dict:
        return dict(self.__dict__)


def _header(table: str) -> str:
    return f"[{table}]"


_HEADER = re.compile(r"^\[\[?[A-Za-z0-9_\"'][^\]]*\]\]?\s*(?:#.*)?$")


def _find_table(lines: list[str], table: str) -> tuple[int, int] | None:
    """(header index, end index) of ``[table]``: from its header to the next table header or EOF.

    A header is a line that is only ``[...]`` or ``[[...]]`` (plus a comment),
    so a multi-line array element such as ``["git", "status"],`` is not one.
    """
    want = _header(table)
    start = None
    for i, line in enumerate(lines):
        s = line.strip()
        if start is None:
            if re.sub(r"\s*#.*$", "", s) == want:
                start = i
        elif _HEADER.match(s):
            return start, i
    return (start, len(lines)) if start is not None else None


def _key_line(lines, lo, hi, key) -> int | None:
    pat = re.compile(r"^\s*" + re.escape(key) + r"\s*=")
    for i in range(lo + 1, hi):
        if pat.match(lines[i]):
            return i
    return None


def _value(line: str) -> str:
    v = line.split("=", 1)[1].strip()
    return re.sub(r"\s+#.*$", "", v) if not v.startswith(('"', "'")) else v


class TomlToggles:
    """Set and revert single keys in a TOML file, by table and key, with a change log.

    ``log_path`` (optional) is a JSONL file of :class:`Change` records, so a
    later process can revert exactly what an earlier one set. Values are TOML
    literals as text (``false``, ``"trusted"``).
    """

    def __init__(self, path, log_path=None):
        self.path = Path(path)
        self.log_path = Path(log_path) if log_path else None

    def _read(self) -> list[str]:
        return self.path.read_text().split("\n") if self.path.exists() else [""]

    def _write(self, lines: list[str]) -> None:
        self.path.write_text("\n".join(lines))

    def get(self, table: str, key: str) -> str | None:
        lines = self._read()
        t = _find_table(lines, table)
        if not t:
            return None
        i = _key_line(lines, t[0], t[1], key)
        return _value(lines[i]) if i is not None else None

    def set(self, table: str, key: str, value: str) -> Change:
        lines = self._read()
        t = _find_table(lines, table)
        created = False
        if t is None:
            if lines and lines[-1].strip():
                lines.append("")
            lines += [_header(table), f"{key} = {value}", ""]
            before = None
            created = True
        else:
            i = _key_line(lines, t[0], t[1], key)
            if i is None:
                before = None
                lines.insert(t[0] + 1, f"{key} = {value}")
            else:
                before = _value(lines[i])
                lines[i] = re.sub(r"=.*$", f"= {value}", lines[i], count=1)
        self._write(lines)
        ch = Change(str(self.path), table, key, before, value, created)
        if self.log_path:
            with open(self.log_path, "a") as f:
                f.write(json.dumps(ch.as_dict()) + "\n")
        return ch

    def revert(self, ch: Change) -> None:
        """Undo ``ch``: the key must still hold ``ch.after``, else nothing is changed and ValueError is raised."""
        lines = self._read()
        t = _find_table(lines, ch.table)
        if t is None:
            raise ValueError(f"{ch.table} not found in {self.path}")
        i = _key_line(lines, t[0], t[1], ch.key)
        if i is None or _value(lines[i]) != ch.after:
            raise ValueError(f"[{ch.table}] {ch.key} is {None if i is None else _value(lines[i])!r}, "
                             f"not {ch.after!r}; refusing to revert")
        if ch.before is not None:
            lines[i] = re.sub(r"=.*$", f"= {ch.before}", lines[i], count=1)
        else:
            del lines[i]
            t = _find_table(lines, ch.table)
            body = [l for l in lines[t[0] + 1:t[1]] if l.strip()]
            if ch.created_table and not body:
                del lines[t[0]:t[1]]
                while len(lines) > 1 and lines[-1] == "" and lines[-2] == "":
                    lines.pop()
        self._write(lines)

    def logged_changes(self) -> list[Change]:
        if not self.log_path or not self.log_path.exists():
            return []
        return [Change(**json.loads(l)) for l in self.log_path.read_text().splitlines() if l.strip()]

    def revert_all(self) -> list[Change]:
        """Revert every logged change, newest first."""
        done = []
        for ch in reversed(self.logged_changes()):
            self.revert(ch)
            done.append(ch)
        return done


# ---------- quiet ----------

@dataclass
class QuietResult:
    quiet: bool
    waited_s: float
    newest_mtime: float | None
    files: list[str]


def quiesce(paths: Callable[[], Iterable], quiet_s: float = 120, timeout_s: float = 3600,
            poll_s: float = 5, clock=time.time, sleep=time.sleep) -> QuietResult:
    """Wait until no file returned by ``paths()`` has been modified for ``quiet_s`` seconds.

    ``paths`` is called on every poll, so a thread tree that grows while
    waiting is covered (pass ``lambda: index.tree_paths(threads)``). A file
    that vanishes is ignored. Returns with ``quiet=False`` at the timeout.
    """
    t0 = clock()
    while True:
        files = [Path(p) for p in paths()]
        mtimes = []
        for p in files:
            try:
                mtimes.append(p.stat().st_mtime)
            except FileNotFoundError:
                pass
        newest = max(mtimes) if mtimes else None
        now = clock()
        if newest is None or now - newest >= quiet_s:
            return QuietResult(True, now - t0, newest, [str(p) for p in files])
        if now - t0 >= timeout_s:
            return QuietResult(False, now - t0, newest, [str(p) for p in files])
        sleep(poll_s)


# ---------- teardown ----------

@dataclass
class Step:
    name: str
    action: Callable[[], object]
    check: Callable[[], bool] | None = None


class Teardown:
    """Ordered steps; each runs only if every earlier step and its check passed.

    T-071's order (finding 30): wait for quiet, archive the fixture with
    digests, quit each chat and confirm with ``pgrep``, close the tabs,
    revert the config, remove the fixture. The library provides the order
    and the record; the steps themselves are the scenario's.
    """

    def __init__(self, steps: list[Step], log=None):
        self.steps = steps
        self.log = log

    def run(self) -> list[dict]:
        out = []
        for s in self.steps:
            rec = {"step": s.name}
            try:
                rec["result"] = s.action()
                rec["check"] = s.check() if s.check else None
                rec["ok"] = rec["check"] is not False
            except Exception as e:  # recorded, then the teardown stops
                rec.update(ok=False, error=f"{type(e).__name__}: {e}")
            out.append(rec)
            if self.log:
                self.log.event("teardown_step", **{k: v for k, v in rec.items() if k != "result"},
                               result=repr(rec.get("result"))[:500])
            if not rec["ok"]:
                break
        return out
