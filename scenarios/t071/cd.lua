-- Planar T-071 live test, chats C and D (TEST-S85 third scenario). One run,
-- because D's window depends on C1's turn end.
-- Checked against operator-brief.md addenda 1 to 17. The brief is the
-- authority.
local cfg = workflow.input()
local P = cfg.vars.prefix

precondition({ scenario = "t071/probe", outcome = "completed" })
precondition({ scenario = "t071/b", outcome = "completed" })

local C = chat("C")
local D = chat("D", { orchestrator = C })   -- D's turns are classified against C's subagents too (R18)
C:launch()
D:launch()

local c1 = C:send(P .. "run T-001 of project colours-c", { step = "C1" })
local tc1 = C:turn(c1)
expect_kind(tc1, "pre-yield")

local d1 = D:send(P .. "continue the run of project colours-c",
                  { step = "D1", within = { from = tc1.ended_at, d = dur("30s") } })
D:turn(d1)

continue_while_running(D, "Continue.", { step = "D2", at = after(d1.sent_at, dur("5m")) })

-- C stays running until D's work is done, and teardown waits until the
-- agents are quiet (addenda 2 and 13). In run 1, D's own orchestrator ran
-- 3.6 minutes past the last turn end. Wait for quiet in D's scope (which
-- includes C's subagents) before completing (R23).
D:quiesce({ step = "CD.quiet", timeout = dur("60m") })
workflow.complete(json.encode({ outcome = "completed" }))
