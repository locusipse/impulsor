-- T-071 campaign teardown (architecture 3.13). The operator runs it when ready, after every run has ended: a stopped run's
-- chats stay open for a human until then (R8). It closes the campaign's chats and waits for their agents to exit,
-- releases the campaign, puts Codex's settings back as they were before setup, and archives the fixture.
release_campaign()
restore_settings("codex")
fixture_archive()

workflow.complete(json.encode({ outcome = "completed" }))
