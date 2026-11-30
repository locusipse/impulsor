-- Planar T-071 live test, chat B.
-- Draft, derived from herdr_driver.py run_b() and run_b_from_b5(). Check
-- against operator-brief.md addenda 9 to 12 before use.
-- Resume from B5 with input.resume = {from = "B5", bindings_of = "<run id>"}.
local cfg = workflow.input()
local P = cfg.vars.prefix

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
  local asks = decide("B4.asks_sign_off",
                      t4.reply:lower():find("sign.?off") ~= nil and t4.reply:find("?", 1, true) ~= nil,
                      "reply asks for sign-off and contains a question mark")
  if not asks then
    stop("needs_session", "B4: the reply does not ask for sign-off; the session decides")
  end
  local s4a = B:send("Sign off", { step = "B4-answer" })
  B:turn(s4a)
end

local s5 = B:send("Continue the run.", { step = "B5" })
B:turn(s5)
continue_while_running(B, "Report the run's state.", { step = "B6", at = after(s5.sent_at, dur("5m")) })
workflow.complete(json.encode({ outcome = "completed" }))
