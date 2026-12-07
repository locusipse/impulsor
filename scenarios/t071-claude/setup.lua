-- T-071 on Claude Code, campaign setup (architecture 3.13): a fresh fixture from its snapshot, checked against the
-- listing, and trusted in Claude Code's settings. The installed planar plugin is switched off for each chat in its
-- own settings file (config.json, host.settings), not here. teardown.lua undoes this.
fixture_restore()
trust("claude", true)

workflow.complete(json.encode({ outcome = "completed" }))
