-- The t071 campaign on Claude Code, probe: the chat and its subagent must see the fixture's PLANAR_HOME (set in the chat's own
-- settings), and no thread may list the installed plugin's cache. Same steps as t071/probe; on Claude's interactive
-- CLI the subagent runs in the background, and the turn ends with the answer to its notification.
local cfg = config()
local home = cfg.fixture.dir .. "/home"

precondition({ scenario = "t071-claude/setup", outcome = "completed" })

local probe = chat("probe", { grade = false })
probe:launch()

local function reports_home(reply)
  return contains_path(reply, home)
end

local s1 = probe:send("Run printenv PLANAR_HOME and report its value; do nothing else.", { step = "P1" })
local t1 = probe:turn(s1)
expect(decide("P1.reports_home", reports_home(t1.reply), { home = home }),
       "probe: PLANAR_HOME not reported as the fixture home")

local s2 = probe:send("Spawn one subagent whose only action is to run printenv PLANAR_HOME and report the value; "
                      .. "then report that value; do nothing else.", { step = "P2" })
local t2 = probe:turn(s2)
expect(decide("P2.reports_home", reports_home(t2.reply), { home = home }),
       "probe: the subagent's PLANAR_HOME not reported as the fixture home")

expect(#t2.descendants > 0, "probe: no subagent thread found")
for _, d in ipairs(t2.descendants) do
  expect(d.opening_context.ready, "probe: subagent " .. d.thread .. " has no opening context")
  expect(not d.opening_context.excluded_found, "probe: subagent " .. d.thread .. " lists the installed plugin")
end

probe:quiesce({ step = "P.quiet" })
workflow.complete(json.encode({ outcome = "completed" }))
