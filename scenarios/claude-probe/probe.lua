-- Claude probe: checks, on a live Claude Code chat, the records impulsor reads for Claude (architecture 3.4). They were
-- built from documentation and recorded files, not from a live chat:
-- - identity: the transcript's `version` and `entrypoint`, checked at the first send against host.require (R12);
-- - isolation: the opening context before Claude's first answer, and each subagent's own transcript, found through
--   SubagentStop's `agent_transcript_path` (R20, R21). The marker is a canary nothing lists, so the check must find
--   the context and pass;
-- - quiesce: Stop's `background_tasks` and every SubagentStart's SubagentStop (R23);
-- - a background agent's notification turn: the turn's reply is its answer.
-- No prompt needs a tool but the one subagent, so no approval should appear; one that does stops the run as blocked.
precondition({ scenario = "claude-probe/setup", outcome = "completed" })

local probe = chat("C", { grade = false })
probe:launch()

local s1 = probe:send("Reply with exactly the word ready and nothing else. Use no tools.", { step = "C1" })
expect(s1.host ~= nil and s1.host.identity ~= nil, "C1: no host identity recorded")
local t1 = probe:turn(s1)
expect(decide("C1.ready", regex.find(t1.reply, "(?i)\\bready\\b") ~= nil, { reply = t1.reply }),
       "C1: the reply isn't ready")

local s2 = probe:send("Start exactly one subagent with the Agent tool. Its only task: reply with the word sub-ok, "
                      .. "using no tools. Then reply with the subagent's answer and nothing else.", { step = "C2" })
local t2 = probe:turn(s2)
expect(#t2.descendants > 0, "C2: no subagent's stop was seen")
-- An agent run in the background answers through a notification turn; the reply is that answer, not "still running".
expect(decide("C2.reply", regex.find(t2.reply, "(?i)sub-ok") ~= nil,
              { reply = t2.reply, continued_by = t2.continued_by }),
       "C2: the reply isn't the subagent's answer")
for _, d in ipairs(t2.descendants) do
  expect(d.opening_context.ready, "C2: subagent " .. d.thread .. " has no opening context")
  expect(not d.opening_context.excluded_found, "C2: subagent " .. d.thread .. " lists the canary")
end

probe:quiesce({ step = "C3.quiet" })

workflow.complete(json.encode({ outcome = "completed" }))
