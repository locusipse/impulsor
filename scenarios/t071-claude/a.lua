-- T-071 on Claude Code, chat A: the colours-a round (T-001 and T-003) under Planar's session driver, the route
-- Planar supports on Claude Code's interactive CLI (hosts.md, "Waiting"). The fixture's profile says
-- `driver: session` (the Codex T-071 fixture says `orchestrator`, which the run skill refuses on this CLI).
-- The session ends its turn after each dispatch and the completion notice starts the next, so A1's turn ends
-- once no dispatch is outstanding. Codex T-071's timed steps (A2 to A5) rest on pre-yield turns and don't apply.
local cfg = config()

precondition({ scenario = "t071-claude/probe", outcome = "completed" })

local A = chat("A")
A:launch()

local s1 = A:send("Use the planar:run skill to run T-001 and T-003 of project colours-a.", { step = "A1" })
local t1 = A:turn(s1, { timeout = dur("120m") })
expect_kind(t1, "run-idle")

local s2 = A:send("Report the run's state.", { step = "A2" })
A:turn(s2, { timeout = dur("30m") })

A:quiesce({ step = "A.quiet", timeout = dur("30m") })
workflow.complete(json.encode({ outcome = "completed" }))
