-- The t071 campaign on Claude Code, chat A: the colours-a round (T-001 and T-003) under Planar's session driver, the route
-- Planar supports on Claude Code's interactive CLI (hosts.md, "Waiting"). The fixture's profile says
-- `driver: session` (the Codex t071 fixture says `orchestrator`, which the run skill refuses on this CLI).
-- The session ends its turn after each dispatch and the completion notice starts the next, so A1's turn ends
-- once no dispatch is outstanding. The Codex campaign's timed steps (A2 to A5) rest on pre-yield turns and don't apply.
-- A2 then runs T-002, the last task, so the run reaches Planar's end-of-run check.
local cfg = config()

precondition({ scenario = "t071-claude/probe", outcome = "completed" })

local A = chat("A")
A:launch()

-- A Claude session can't see its own effort, and the profile requires `medium` for the driver (run 3 stopped on
-- that question). Each run request states it; the hooks' own effort record checks the statement.
local effort = "medium"
local stated = "This session runs on claude-sonnet-5-5 at effort " .. effort .. " (started with --effort " .. effort .. "). "

-- A finished round: every turn at the stated effort, and at least one agent dispatched (a reply that only asks
-- something isn't one; run 3), with every skill read from the worktree's plugin.
local function expect_round(t, step)
  expect_kind(t, "run-idle")
  for _, level in ipairs(t.efforts) do
    expect(level == effort, step .. ": a turn ran at effort " .. level .. ", not the " .. effort .. " the request states")
  end
  expect(#t.subagents > 0, step .. ": the turn dispatched no agent; the reply may be a question: " .. t.reply)
  expect_skills_from(t, cfg.vars.plugin)
end

local s1 = A:send(stated .. "Use the planar:run skill to run T-001 and T-003 of project colours-a.", { step = "A1" })
local t1 = A:turn(s1, { timeout = dur("120m") })
expect_round(t1, "A1")

local s2 = A:send(stated .. "Use the planar:run skill to run T-002 of project colours-a.", { step = "A2" })
local t2 = A:turn(s2, { timeout = dur("120m") })
expect_round(t2, "A2")

local s3 = A:send("Report the run's state.", { step = "A3" })
A:turn(s3, { timeout = dur("30m") })

A:quiesce({ step = "A.quiet", timeout = dur("30m") })
workflow.complete(json.encode({ outcome = "completed" }))
