-- Planar T-071 live test, chat A (TEST-S84; TEST-S85 second scenario).
-- Checked against operator-brief.md addenda 1 to 17. The brief is the
-- authority.
local cfg = workflow.input()
local P = cfg.vars.prefix

-- The latest probe in this campaign must have passed (addenda 14 and 15).
precondition({ scenario = "t071/probe", outcome = "completed" })

local A = chat("A")
A:launch()

local s1 = A:send(P .. "run T-001 and T-003 of project colours-a", { step = "A1" })
local t1 = A:turn(s1)
expect_kind(t1, "pre-yield")

local s2 = A:send("Report the round's state.", { step = "A2", within = { from = t1.ended_at, d = dur("15s") } })
A:turn(s2)

-- The brief also allows sending A3 early when the reply to A2 says the
-- orchestrator returned. Not implemented: A3 is sent on its schedule.
local t3 = continue_while_running(A, "Continue.", { step = "A3", at = after(s2.sent_at, dur("5m")) })
-- The brief says to wait for the parent's next report when the reply to A3
-- has none. Addendum 9 and gate 10 F7 accepted stopping instead.
expect_kind(t3, "pre-yield")

local s4 = A:send("Stop the run.", { step = "A4", within = { from = t3.ended_at, d = dur("15s") } })
A:turn(s4)

continue_while_running(A, "Report the run's state.", { step = "A5", at = after(s4.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
