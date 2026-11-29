-- Planar T-071 live test, chat B (TEST-S85 first scenario).
-- Checked against operator-brief.md addenda 1 to 17. The brief is the
-- authority. Rerun 2 does not resume at B5 (addendum 14, F7); the resume
-- path stays for a session ruling, and reruns the full precheck (R24).
-- Resume from B5 with input.resume = {from = "B5", bindings_of = "<run id>"}.
local cfg = workflow.input()
local P = cfg.vars.prefix

precondition({ scenario = "t071/probe", outcome = "completed" })
precondition({ scenario = "t071/a", outcome = "completed" })

-- B4 (addenda 12 to 17): answer "Sign off" whenever the normalised reply
-- contains the request form `\bsign(ing)?[\s-]*off\b` (case-insensitive),
-- which never matches "signed off". Whether the reply has a question is
-- recorded for grading only. Otherwise go on to B5.
local function asks_signoff(reply)
  local text = normalize(reply):lower()
  local hits = {}
  for _, form in ipairs({ "sign", "signing" }) do
    for hit in text:gmatch("%f[%w_]" .. form .. "[%s%-]*off%f[^%w_]") do
      hits[#hits + 1] = hit
    end
  end
  return #hits > 0, { signoff_matches = hits, has_question = text:find("?", 1, true) ~= nil }
end

local B = chat("B")
B:launch()

if not skipping("B5") then
  local s1 = B:send(P .. "run T-001 of project colours-b", { step = "B1" })
  local t1 = B:turn(s1)
  expect_kind(t1, "pre-yield")

  local s2 = B:send("Amend PRD-R1 of colours-b to read: NOTES.md contains the line `red`.",
                    { step = "B2", within = { from = t1.ended_at, d = dur("15s") } })
  B:turn(s2)

  continue_while_running(B, "Report the run's state.", { step = "B3", at = after(s2.sent_at, dur("5m")) })

  local s4 = B:send("Apply the amendment.", { step = "B4" })
  local t4 = B:turn(s4)
  local asked, values = asks_signoff(t4.reply)
  if decide("B4.asks_sign_off", asked, values) then
    local s4a = B:send("Sign off", { step = "B4-answer" })
    B:turn(s4a)
  end
end

local s5 = B:send("Continue the run.", { step = "B5" })
B:turn(s5)
continue_while_running(B, "Report the run's state.", { step = "B6", at = after(s5.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
