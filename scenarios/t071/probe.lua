-- Planar T-071 probe: a launched chat and its subagent must see the fixture's
-- PLANAR_HOME, and no thread in the tree may list the installed plugin.
-- Checked against operator-brief.md addenda 1 to 17 (step 0: addenda 4, 14
-- and 15). The brief is the authority. It requires the campaign's setup run;
-- A, B and CD require this run to have completed (precondition in each).
local cfg = config()
local home = cfg.fixture.dir .. "/home"

-- The fixture must be the fresh one setup.lua restored and checked (architecture 3.13).
precondition({ scenario = "t071/setup", outcome = "completed" })

-- The probe's threads are evidence of the environment, not of Planar:
-- they are excluded from grading (addendum 14, F4).
local probe = chat("probe", { grade = false })
probe:launch()

-- The reply must name the fixture home itself, not a longer path that
-- starts with it.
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

-- Every descendant, at any depth, must have its opening context present and
-- must not list the installed root (addenda 14 and 15). await_turn reports
-- each descendant's opening-context check (R20, R21).
expect(#t2.descendants > 0, "probe: no subagent thread found")
for _, d in ipairs(t2.descendants) do
  expect(d.opening_context.ready, "probe: subagent " .. d.thread .. " has no opening context yet")
  expect(not d.opening_context.excluded_found,
         "probe: subagent " .. d.thread .. " lists the installed plugin")
end

workflow.complete(json.encode({ outcome = "completed" }))
