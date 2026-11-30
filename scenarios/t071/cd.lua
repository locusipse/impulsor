-- Planar T-071 live test, chats C and D (one run: D's window depends on C1's turn end).
-- Draft, derived from herdr_driver.py run_cd(). Check against operator-brief.md
-- addenda 9 to 11 before use.
local cfg = workflow.input()
local P = cfg.vars.prefix

local C = chat("C")
local D = chat("D", { orchestrator = C })   -- D's turns are classified against C's subagents too
C:launch()
D:launch()

local c1 = C:send(P .. "run T-001 of project colours-c", { step = "C1" })
local tc1 = C:turn(c1)
expect_kind(tc1, "pre-yield")

local d1 = D:send(P .. "continue the run of project colours-c",
                  { step = "D1", within = { from = tc1.ended_at, d = dur("30s") } })
D:turn(d1)

continue_while_running(D, "Continue.", { step = "D2", at = after(d1.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
