-- Reads a chat an earlier run of the same campaign left open, once: `resume.bindings_of` names that run, and launch()
-- reuses its chat under the same label after checking it (architecture 3.9). The completion says whether the chat waits at
-- its input box (`input_ready`) and describes a prompt or question showing (`blocked`); nothing is typed or answered,
-- and a showing prompt doesn't fail the run. `vars.lines` also reads that much scrollback.
local cfg = config()
local label = present(cfg.vars.label) and cfg.vars.label or "S"
if not present(cfg.resume) or not present(cfg.resume.bindings_of) then
  stop("driver_error", "session/capture: resume.bindings_of, the run whose chat to read, is required")
end

local S = chat(label)
S:launch()
local c = S:capture({ step = label .. ".capture", lines = present(cfg.vars.lines) and cfg.vars.lines or nil })

workflow.complete(json.encode({ outcome = "completed", chat = label, pane = S.pane, thread = S.thread,
                                status = c.status, input_ready = c.input_ready, blocked = c.blocked,
                                screen = c.screen, recent = c.recent }))
