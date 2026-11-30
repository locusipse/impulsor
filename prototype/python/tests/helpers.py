"""Shared test helpers: fixture paths, cut copies and a fake clock."""
import json
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures"
SESSIONS = FIXTURES / "sessions"
INSTALLED_ROOT = "plugins/cache/planar/"

# Thread IDs of the redacted fixtures (provenance in the README).
RUN1_B = "01a22851-e500-7602-b6f6-6daf8829db47"
RUN1_B_DESC = {"01a2285a-558c-7cb2-99dd-85aefc9625c6": 1, "01a2285d-43c8-7cb0-bfac-eba0074f78b0": 1,
               "01a22860-6dc8-7992-b56e-c451df19b581": 2, "01a2285e-d86d-7392-9d74-060fe0c8e47c": 2,
               "01a22856-7a56-7103-8f55-2743e9fafc60": 1, "01a22854-d364-7f41-a356-1b4b03159376": 1}
RERUN3_B = "01a2295e-f25d-7ea3-9bfe-a649bcff0196"
RERUN3_B_DESC = {"01a22962-24db-7013-ad1f-9e48959be706": 1, "01a22964-918a-7793-96d5-a460b60d4c96": 1,
                 "01a22967-b6cb-77e3-954f-968521b6b8d6": 1, "01a2296a-7533-7363-a778-1a738e5d370f": 1,
                 "01a2296d-fc6c-77d1-bae7-87a446e8e3e6": 2, "01a2296c-0f7b-7493-b3a7-959f8246edf5": 2}
RERUN3_C = "01a2296f-d05c-7423-9eff-75e7e6bf7eb9"
RERUN3_D = "01a22970-0cc3-7821-9d7b-3c3e72813ad1"
K7 = {"01a218c2-57ca-7242-ab03-0d41c3772271": True,   # K7-1, plugin enabled: listed
      "01a22937-aa12-7a00-97f7-20fdc1e60641": False,  # K7-2, plugin disabled
      "01a2297a-4a34-7932-8b31-530ba94833f5": False}  # K7-3, plugin disabled


def fixture_lines(thread_id):
    p = next(SESSIONS.glob(f"*/*/*/rollout-*-{thread_id}.jsonl"))
    return p.read_text().splitlines(keepends=True)


def records(lines):
    return [json.loads(l) for l in lines]


class FakeClock:
    def __init__(self, t=1_800_000_000.0):
        self.t = t

    def __call__(self):
        return self.t

    def sleep(self, s):
        self.t += s


def tmpdir(testcase):
    d = tempfile.TemporaryDirectory()
    testcase.addCleanup(d.cleanup)
    return Path(d.name)
