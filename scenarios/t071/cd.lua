-- The t071 campaign's live test of Planar, chats C and D. One run, because
-- D's window depends on C1's turn end. Checked against the operator brief,
-- which is the authority.
local cfg = config()
local P = cfg.vars.prefix

precondition({ scenario = "t071/probe", outcome = "completed" })
precondition({ scenario = "t071/b", outcome = "completed" })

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

-- C stays running until D's work is done, and teardown waits until the
-- agents are quiet. In run 1, D's own orchestrator ran
-- 3.6 minutes past the last turn end. Wait for quiet in D's scope (which
-- includes C's subagents) before completing.
D:quiesce({ step = "CD.quiet", timeout = dur("60m") })
workflow.complete(json.encode({ outcome = "completed" }))
