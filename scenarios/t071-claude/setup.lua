-- The t071 campaign on Claude Code, setup: a fresh fixture from its snapshot, checked against the
-- listing, and trusted in Claude Code's settings. The installed planar plugin is switched off for each chat in its
-- own settings file (config.json, host.settings), not here. teardown.lua undoes this.
fixture_restore()
trust("claude", true)

workflow.complete(json.encode({ outcome = "completed" }))
