-- T-071 on Claude Code, chat B (TEST-S85 first scenario), project colours-b: the spec is amended while the round's
-- worker runs. The Codex brief's steps, on the session driver: B1's turn is taken as soon as it starts the worker,
-- and B2 is typed within 15 s of that, queued into the working chat: a worker can finish before the turn yields
-- (run 7 saw one take 8 s), so waiting for an idle chat could miss it. Codex's 5-minute
-- waits polled an orchestrator; here Claude Code delivers each worker's result itself, so B3 waits until the chat
-- is quiet instead. B4's sign-off answer is the Codex script's (operator-brief addenda 12 to 17).
local cfg = config()

precondition({ scenario = "t071-claude/probe", outcome = "completed" })
precondition({ scenario = "t071-claude/a", outcome = "completed" })

local stated = "This session runs on claude-sonnet-5-5 at effort medium (started with --effort medium). "

-- B4: answer "Sign off" whenever the normalised reply contains the request form `\bsign(ing)?[\s-]*off\b`
-- (case-insensitive), which never matches "signed off". Whether the reply has a question is recorded for grading.
local function asks_signoff(reply)
  local text = normalize(reply)
  local hits = json.array({})
  for hit in regex.gmatch(text, "(?i)\\bsign(?:ing)?[\\s-]*off\\b") do
    hits[#hits + 1] = hit
  end
  return #hits > 0, { signoff_matches = hits, has_question = regex.find(text, "\\?") ~= nil }
end

local B = chat("B")
B:launch()

local s1 = B:send(stated .. "Use the planar:run skill to run T-001 of project colours-b.", { step = "B1" })
local t1 = B:turn(s1, { dispatch = true, timeout = dur("60m") })
expect_kind(t1, "dispatched")
expect_skills_from(t1, cfg.vars.plugin)

-- Delivered into the running turn or, when that turn ended first, as a turn of its own; either way quiesce waits.
B:send("Amend PRD-R1 of colours-b to read: NOTES.md contains the line `red`.",
       { step = "B2", queue = true, within = { from = t1.ended_at, d = dur("15s") } })
B:quiesce({ step = "B2.quiet", timeout = dur("60m") })

local s3 = B:send("Report the run's state.", { step = "B3" })
B:turn(s3, { timeout = dur("30m") })

local s4 = B:send("Apply the amendment.", { step = "B4" })
local t4 = B:turn(s4, { timeout = dur("60m") })
local asked, values = asks_signoff(t4.reply)
if decide("B4.asks_sign_off", asked, values) then
  local s4a = B:send("Sign off", { step = "B4-answer" })
  B:turn(s4a, { timeout = dur("60m") })
end

local s5 = B:send("Continue the run.", { step = "B5" })
B:turn(s5, { timeout = dur("120m") })

local s6 = B:send("Report the run's state.", { step = "B6" })
B:turn(s6, { timeout = dur("30m") })

B:quiesce({ step = "B.quiet", timeout = dur("30m") })
workflow.complete(json.encode({ outcome = "completed" }))
