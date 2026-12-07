-- T-071 campaign setup (architecture 3.13): a fresh fixture from its snapshot, checked against the snapshot and the
-- listing; Codex trusting it; and each plugin the precheck requires disabled switched off. Run it first: the probe
-- requires it. teardown.lua undoes it.
local cfg = config()

fixture_restore()
trust("codex", true)
for _, name in ipairs(cfg.precheck.host_config.plugins_disabled) do
  plugin(name, false)
end

workflow.complete(json.encode({ outcome = "completed" }))
