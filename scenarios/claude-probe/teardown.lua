-- Claude probe teardown (architecture 3.13). The operator runs it when ready: it closes the probe's chat and waits for
-- Claude to exit, releases the campaign, puts the fixture's trust in Claude Code's settings back as it was, and
-- archives the fixture.
release_campaign()
restore_settings("claude")
fixture_archive()

workflow.complete(json.encode({ outcome = "completed" }))
