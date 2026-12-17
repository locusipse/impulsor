<!--
Write for a reviewer who knows impulsor but has not seen your discussion.
Remove these prompts before submitting.
-->

Issue: #N (if any)

## What changed and why

<!--
What the change does, who or what it affects, and the problem it solves.
Say what breaks or must migrate for a user, a stored file or a pinned
version, or write "Nothing".
-->

## Verification

<!--
The commands or steps you ran and what you saw. For a bug fix, the failing
test committed first (subject starting `Red test:`).
-->

## Checklist

- [ ] `make test-all` passes (build, unit tests, test discovery, format check, documentation lint).
- [ ] `make test PRESET=asan` passes.
- [ ] A change to a command, an outcome or the export updates `docs/cli.md`; a change to the scenario library updates `docs/scenario-api.md`.
- [ ] Commits follow Conventional Commits and are signed off (`git commit -s`).
