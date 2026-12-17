# Codex reader test data

`sessions/` holds 23 redacted Codex 0.172.0 rollouts from runs of the
`t071` campaign ([scenarios/t071/](../../../../scenarios/t071/)), in
the sessions-folder layout (`YYYY/MM/DD/rollout-<time>-<thread>.jsonl`):

- run 1, chat B (the positive control: the installed plugin is listed) and
  its six descendants at depths 1 and 2;
- rerun 3, chat B and its six descendants, and chats C (with its three
  descendants) and D (with its child); the plugin was disabled, so none is
  listed;
- three `codex exec` rollouts from a check, made before the campaign, of
  whether a rollout lists the installed plugin; the tests call them K7-1
  to K7-3 (K7-1 lists it; K7-2 and K7-3 don't).

They are byte-for-byte the fixtures of the maintainers' Python prototype
(`prototype/python/tests/fixtures/sessions` on this repository's
`prototype/host-reader` branch), made by its `tools/redact_rollout.py`. That tool keeps record types,
payload types, roles, timestamps, ordinals, turn and thread IDs, parent links,
tool names and argument keys (with numbers and a few enumerations), and only
the marker lines the isolation predicate needs (`### Available skills` and
the installed Planar plugin's skill-root line, with the home directory as
`/HOME`). Every other text is a placeholder such as
`[redacted reply, 581 chars]`; `base_instructions` keeps only its skill
heading; account fields and token records are dropped; the fixture directory
is `/FIXTURE`.

The privacy case in `codex.t.cpp` checks every file for account fields,
tokens, `@`, the home directory and the user name, which are read at test
time and never written here.

`zst/` holds the prototype's `.jsonl.zst` copy of K7-2, byte for byte
(`prototype/python/tests/fixtures/zst/` on `prototype/host-reader`). It decompresses to the
plain K7-2 rollout in `sessions/`.
