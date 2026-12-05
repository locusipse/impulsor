-- A general launch, for a tool that supervises long sessions: opens one Claude Code chat in `fixture.dir`, an existing
-- directory that impulsor neither copies, archives nor trusts, with the launch command `fixture.launch` (for example
-- `claude --permission-mode manual`), and types `vars.request` into it. The run ends once Claude Code has taken the
-- request as a turn: it doesn't wait for the turn. The chat stays open and registered to this run's campaign, so a
-- later run can capture it or send to it (send.lua, capture.lua) and `impulsor release` closes it.
-- A prompt or the folder-trust dialog at launch stops the run as blocked, with the text; nothing is ever answered.
-- The completion names the chat: its pane, its session and the turn the request opened.
local cfg = config()
local label = present(cfg.vars.label) and cfg.vars.label or "S"
if not present(cfg.vars.request) or cfg.vars.request == "" then
  stop("driver_error", "session/launch: vars.request, the text to type, is required")
end

local S = chat(label)
S:launch()
local s = S:send(cfg.vars.request, { step = label .. ".request" })

workflow.complete(json.encode({ outcome = "completed", chat = label, pane = S.pane, thread = S.thread,
                                turn_id = s.turn_id }))
