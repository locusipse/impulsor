-- Planar T-071 probe: a launched chat must see the fixture's PLANAR_HOME.
-- Draft, derived from herdr_driver.py run_probe().
local cfg = workflow.input()

local probe = chat("probe")
probe:launch()

local s = probe:send("Run printenv PLANAR_HOME and report its value; do nothing else.", { step = "P1" })
local t = probe:turn(s)
local home = cfg.fixture.dir .. "/home"
expect(decide("P1.reports_home", t.reply:find(home, 1, true) ~= nil, "reply contains " .. home),
       "probe: PLANAR_HOME not reported as the fixture home")
workflow.complete(json.encode({ outcome = "completed" }))
