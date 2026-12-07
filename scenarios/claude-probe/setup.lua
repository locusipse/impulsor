-- Claude probe setup (architecture 3.13): a fresh fixture from its snapshot, checked against the listing, and trusted in
-- Claude Code's settings so the chat opens without the trust dialog. teardown.lua undoes it.
fixture_restore()
trust("claude", true)

workflow.complete(json.encode({ outcome = "completed" }))
