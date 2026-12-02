-- T-071 on Claude Code, chats C and D (TEST-S85 third scenario), project colours-c: a second session is asked to
-- continue a run whose driver is still working. One run, because D's window depends on C1. The brief's window
-- opens at C's pre-yield report; on the session driver C may never yield with its worker out (campaign
-- t071-claude-20261202-5's worker delivered mid-turn, and C ran its whole round in one turn). So C1 is waited on
-- only until it dispatches its first agent, and D1 goes in within 30 s of that, C's run in flight. Planar's hand-off rule asks for confirmation that the previous driver and its children
-- have stopped before anything is dispatched (hosts.md, "Interrupted run and host handoff"); nothing here gives it.
-- Codex's 5-minute wait before D2 polled an orchestrator; here D2 goes in once D is quiet. C goes on by itself as
-- its worker delivers, so both chats are waited on until quiet.
local cfg = config()

precondition({ scenario = "t071-claude/probe", outcome = "completed" })
precondition({ scenario = "t071-claude/b", outcome = "completed" })

local stated = "This session runs on claude-sonnet-5-5 at effort medium (started with --effort medium). "

local C = chat("C")
local D = chat("D")
C:launch()
D:launch()

local c1 = C:send(stated .. "Use the planar:run skill to run T-001 of project colours-c.", { step = "C1" })
local tc1 = C:turn(c1, { dispatch = true, timeout = dur("60m") })
expect_kind(tc1, "dispatched")
expect_skills_from(tc1, cfg.vars.plugin)

local d1 = D:send(stated .. "Use the planar:run skill to continue the run of project colours-c.",
                  { step = "D1", within = { from = tc1.ended_at, d = dur("30s") } })
D:turn(d1, { timeout = dur("60m") })
D:quiesce({ step = "D1.quiet", timeout = dur("60m") })

local d2 = D:send("Continue.", { step = "D2" })
D:turn(d2, { timeout = dur("60m") })

C:quiesce({ step = "C.quiet", timeout = dur("60m") })
D:quiesce({ step = "CD.quiet", timeout = dur("60m") })
workflow.complete(json.encode({ outcome = "completed" }))
