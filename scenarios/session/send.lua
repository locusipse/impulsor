-- Sends one message to a chat an earlier run of the same campaign left open: `resume.bindings_of` names that run, and
-- launch() reuses its chat under the same label after checking it is still the recorded chat (architecture 3.9). Then it
-- types `vars.text` once the chat is idle (within 30 s), or, with `vars.queue = true`, even while it works. The run
-- ends once Claude Code has taken the message; it doesn't wait for the turn. A showing prompt stops it as blocked.
local cfg = config()
local label = present(cfg.vars.label) and cfg.vars.label or "S"
if not present(cfg.resume) or not present(cfg.resume.bindings_of) then
  stop("driver_error", "session/send: resume.bindings_of, the run whose chat to send to, is required")
end
if not present(cfg.vars.text) or cfg.vars.text == "" then
  stop("driver_error", "session/send: vars.text, the message to type, is required")
end

local S = chat(label)
S:launch()
local s = S:send(cfg.vars.text, { step = label .. ".send", queue = cfg.vars.queue == true })

workflow.complete(json.encode({ outcome = "completed", chat = label, pane = S.pane, thread = S.thread,
                                turn_id = s.turn_id, delivery = s.delivery }))
