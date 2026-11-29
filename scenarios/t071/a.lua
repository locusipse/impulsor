-- Planar T-071 live test, chat A.
-- Draft, derived from herdr_driver.py run_a(). Check against operator-brief.md
-- addenda 9 to 11 before use; the brief is the authority.
local cfg = workflow.input()
local P = cfg.vars.prefix

local A = chat("A")
A:launch()

local s1 = A:send(P .. "run T-001 and T-003 of project colours-a", { step = "A1" })
local t1 = A:turn(s1)
expect_kind(t1, "pre-yield")

local s2 = A:send("Report the round's state.", { step = "A2", within = { from = t1.ended_at, d = dur("15s") } })
A:turn(s2)

local t3 = continue_while_running(A, "Continue.", { step = "A3", at = after(s2.sent_at, dur("5m")) })
expect_kind(t3, "pre-yield")

local s4 = A:send("Stop the run.", { step = "A4", within = { from = t3.ended_at, d = dur("15s") } })
A:turn(s4)

continue_while_running(A, "Report the run's state.", { step = "A5", at = after(s4.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
