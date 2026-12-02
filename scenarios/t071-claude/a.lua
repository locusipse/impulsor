-- T-071 on Claude Code, chat A: the colours-a round (T-001 and T-003) under Planar's session driver, the route
-- Planar supports on Claude Code's interactive CLI (hosts.md, "Waiting"). The fixture's profile says
-- `driver: session` (the Codex T-071 fixture says `orchestrator`, which the run skill refuses on this CLI).
-- The session ends its turn after each dispatch and the completion notice starts the next, so A1's turn ends
-- once no dispatch is outstanding. Codex T-071's timed steps (A2 to A5) rest on pre-yield turns and don't apply.
local cfg = config()

precondition({ scenario = "t071-claude/probe", outcome = "completed" })

local A = chat("A")
A:launch()

-- A Claude session can't see its own effort, and the profile requires `medium` for the driver (run 3 stopped on
-- that question). The run request states it; the hooks' own effort record checks the statement.
local effort = "medium"
local s1 = A:send("This session runs on claude-sonnet-5-5 at effort " .. effort .. " (started with --effort " .. effort
                  .. "). Use the planar:run skill to run T-001 and T-003 of project colours-a.", { step = "A1" })
local t1 = A:turn(s1, { timeout = dur("120m") })
expect_kind(t1, "run-idle")
for _, level in ipairs(t1.efforts) do
  expect(level == effort, "A1: a turn ran at effort " .. level .. ", not the " .. effort .. " the request states")
end
-- A round dispatches its workers. A reply that only asks something isn't a finished round.
expect(#t1.subagents > 0, "A1: the turn dispatched no agent; the reply may be a question: " .. t1.reply)
-- The run skill (and any skill its agents load) is the worktree's copy, not the installed plugin's.
expect_skills_from(t1, cfg.vars.plugin)

local s2 = A:send("Report the run's state.", { step = "A2" })
A:turn(s2, { timeout = dur("30m") })

A:quiesce({ step = "A.quiet", timeout = dur("30m") })
workflow.complete(json.encode({ outcome = "completed" }))
