-- The impulsor scenario library (docs/scenario-api.md). The bundle builder puts it in front of every scenario, so the
-- frozen source holds everything a run executes. It needs the engine's `lua-5.5-v5` surface (string, table, math,
-- json, regex).
--
-- Every effect is a `workflow.activity` call with the scenario's step ID as its key, so it is recorded once and
-- replayed from the history. Nothing here reads a clock: times come from activity results, in epoch milliseconds.
-- v5 has no Lua patterns (`string.find`, `match`, `gmatch`, `gsub`): text is searched with `regex` (RE2 syntax).
--
-- An activity result whose outcome isn't `ok` stops the run through `stop`, which fails the run with
-- `{"outcome", "reason"}` (architecture 3.5).

-- ---- Configuration ------------------------------------------------------------------------------------------------

local impulsor_config

-- The run input, decoded once: the scenario's configuration (docs/scenario-api.md, "Configuration").
local function config()
  if impulsor_config == nil then
    impulsor_config = json.decode(workflow.input())
  end
  return impulsor_config
end

-- Whether a decoded JSON value is present: neither missing nor `null`.
local function present(value)
  return value ~= nil and value ~= json.null
end

-- ---- Time ---------------------------------------------------------------------------------------------------------

local duration_units = { ms = 1, s = 1000, m = 60 * 1000, h = 60 * 60 * 1000 }

-- `dur("15s")` is 15000: a whole number and one of ms, s, m or h, in milliseconds.
local function dur(text)
  local count, unit = regex.match(tostring(text), "^([0-9]+)(ms|s|m|h)$")
  local scale = count and duration_units[unit]
  if not scale then
    error("dur: expected a whole number and ms, s, m or h, such as \"15s\", not " .. tostring(text), 2)
  end
  return math.tointeger(tonumber(count)) * scale
end

-- `after(t, d)` is `t + d`, both in epoch milliseconds.
local function after(t, d)
  return t + d
end

-- How long a send waits for an idle chat when no window is given.
local send_window = dur("30s")

-- ---- Activities and stops -----------------------------------------------------------------------------------------

local function call(key, name, input)
  return json.decode(workflow.activity(key, "impulsor." .. name .. "@1", json.encode(input)))
end

-- Ends the run with a structured failure: `{"outcome": ..., "reason": ...}`. `outcome` is `needs_session`,
-- `blocked` or `driver_error`. A run has one stop, so its key is `stop`.
local function stop(outcome, reason, detail)
  workflow.activity("stop", "impulsor.stop@1", json.encode({ outcome = outcome, reason = reason, detail = detail }))
  error("impulsor.stop returned, which it never does", 0)
end

-- The run outcome an activity's outcome stops with (docs/cli.md).
local stop_outcomes = {
  blocked = "blocked",
  missed_window = "needs_session",
  steered = "needs_session",
  driver_error = "driver_error",
  needs_session = "needs_session",
}

local function checked(key, result)
  if result.outcome ~= "ok" then
    local reason = key .. ": " .. tostring(result.outcome)
    if present(result.reason) then
      reason = reason .. ": " .. result.reason
    end
    stop(stop_outcomes[result.outcome] or "driver_error", reason, { step = key, outcome = result.outcome })
  end
  return result
end

-- ---- Expectations and decisions -----------------------------------------------------------------------------------

-- Stops with `needs_session` and `message` unless `cond` holds.
local function expect(cond, message)
  if not cond then
    stop("needs_session", message)
  end
  return cond
end

-- Claude Code: stops with `needs_session` unless the turn loaded a skill and read every skill it loaded from under
-- `folder` (R21). The skill listing names skills, so only the load tells which copy of a plugin served one.
local function expect_skills_from(t, folder)
  expect(#t.skills > 0, t.step .. ": no skill was loaded")
  for _, base in ipairs(t.skills) do
    expect(string.sub(base, 1, #folder) == folder, t.step .. ": a skill was read from " .. base .. ", not under " .. folder)
  end
end

-- Stops with `needs_session` unless the turn's kind is one of `...`.
local function expect_kind(t, ...)
  local kinds = { ... }
  for _, kind in ipairs(kinds) do
    if t.kind == kind then
      return t
    end
  end
  stop("needs_session",
       t.step .. ": turn kind " .. tostring(t.kind) .. ", expected " .. table.concat(kinds, " or "),
       { step = t.step, kind = t.kind, expected = kinds })
end

-- Records a reply-driven decision and the values that decided it (R5), and returns it. Use it for every branch on
-- reply text. Each name is recorded once per run.
local function decide(name, cond, detail)
  local value = cond and true or false
  call("decide." .. name, "decide", { name = name, value = value, detail = detail })
  return value
end

-- ---- Text ---------------------------------------------------------------------------------------------------------

-- Dashes, minus and non-breaking spaces become ASCII; the full-width question mark becomes `?`; Markdown's `*`, `_`,
-- backticks and brackets go.
local function normalize(text)
  text = regex.gsub(text, "[\u{2010}-\u{2015}\u{2212}]", "-")
  text = regex.gsub(text, "[\u{00A0}\u{202F}]", " ")
  text = regex.gsub(text, "\u{FF1F}", "?")
  text = regex.gsub(text, "[*_`\\[\\]]", "")
  return text
end

-- Whether `path` appears in `text` as a whole path: not followed by another path character. A `.` that ends a
-- sentence (followed by whitespace or the end of the text) ends the path.
local function contains_path(text, path)
  local literal = regex.escape(path)
  local from = 1
  while true do
    local first, last = regex.find(text, literal, from)
    if not first then
      return false
    end
    local following = string.sub(text, last + 1, last + 2)
    if following == "" or not regex.find(following, "^[A-Za-z0-9/._-]") or regex.find(following, "^\\.(\\s|$)") then
      return true
    end
    from = first + 1
  end
end

-- ---- Runs and chats -----------------------------------------------------------------------------------------------

-- The latest run of `opts.scenario` in this campaign must have ended with `opts.outcome` (R22).
local function precondition(opts)
  local key = "pre." .. opts.scenario
  return checked(key, call(key, "precondition",
                           { campaign = config().campaign, scenario = opts.scenario, outcome = opts.outcome }))
end

-- Whether the run resumes at `step`, so the steps before it are skipped.
local function skipping(step)
  local resume = config().resume
  return present(resume) and resume.from == step
end

local chat_methods = {}
chat_methods.__index = chat_methods

-- Declares a chat. `opts.orchestrator = C` adds C's subagents to this chat's turn classification and watches C's
-- pane while waiting (R18); `opts.grade = false` marks the chat as excluded from grading.
local function chat(label, opts)
  opts = opts or {}
  return setmetatable({ label = label, orchestrator = opts.orchestrator, grade = opts.grade ~= false, sends = 0 },
                      chat_methods)
end

function chat_methods:launch()
  local cfg = config()
  local key = self.label .. ".launch"
  local input = { label = self.label, cwd = cfg.fixture.dir, command = cfg.fixture.launch }
  -- Architecture 3.9: with `resume.bindings_of`, the chat is the one that run of this campaign bound under the same label,
  -- checked again (workspace, process, session) instead of launched.
  if present(cfg.resume) then
    if not present(cfg.resume.bindings_of) then
      stop("driver_error", key .. ": resume needs bindings_of, the run whose chats are reused")
    end
    input.reuse = { run_id = cfg.resume.bindings_of, chat = self.label }
  end
  if not self.grade then
    input.grade = false
  end
  if present(cfg.host) and present(cfg.host.kind) then
    input.agent = cfg.host.kind
  end
  if present(cfg.host) and present(cfg.host.settings) then
    if input.agent ~= "claude" then
      stop("driver_error", key .. ": host.settings is for Claude Code chats")
    end
    input.settings = cfg.host.settings
  end
  local status = present(cfg.precheck) and present(cfg.precheck.status) and cfg.precheck.status or {}
  if present(status.server) then
    input.server = status.server
  end
  if present(status.permissions) then
    input.permissions = status.permissions
  end
  -- R13 and R21: no stray agent in the fixture, no children at launch, and the host's plugins switched off.
  local process = present(cfg.precheck) and present(cfg.precheck.process) and cfg.precheck.process or {}
  if process.only_registered == true then
    input.only_registered = true
  end
  if process.no_children == true then
    input.no_children = true
  end
  local host_config = present(cfg.precheck) and present(cfg.precheck.host_config) and cfg.precheck.host_config or {}
  if present(host_config.plugins_disabled) and #host_config.plugins_disabled > 0 then
    if input.agent == "claude" then
      stop("driver_error", key .. ": precheck.host_config.plugins_disabled is for Codex; Claude Code's plugins aren't checked")
    end
    input.plugins_disabled = host_config.plugins_disabled
  end
  local launched = checked(key, call(key, "launch", input))
  self.pane, self.thread, self.pid = launched.pane_id, launched.thread_id, launched.pid
  if launched.host == "claude" then
    -- A Claude Code chat: its hooks' spool and its transcript carry what Codex's rollout does (architecture 3.4).
    self.claude = { spool = launched.spool }
    if present(launched.transcript) then
      self.claude.transcript = launched.transcript
    end
  end
  return launched
end

function chat_methods:require_launched(what)
  if self.pane == nil then
    error(self.label .. ":" .. what .. " before " .. self.label .. ":launch()", 3)
  end
end

-- Sends `text` as step `opts.step`. `opts.within = {from = t, d = dur}` sends in [t, t + d]; `opts.at = t` in
-- [t, t + 30 s]; with neither, as soon as the chat is idle, within 30 s. For Claude Code, `opts.queue = true` types
-- it even while the chat works (its input box showing): `s.delivery` is `mid_turn` when Claude handed it to the
-- running turn, which opens no turn to wait for (use `quiesce`), or `turn` when it opened one.
function chat_methods:send(text, opts)
  self:require_launched("send")
  opts = opts or {}
  local key = opts.step
  if type(key) ~= "string" or key == "" then
    error("send: opts.step is required", 2)
  end
  local cfg = config()
  local input = { pane_id = self.pane, thread_id = self.thread, text = text }
  if self.claude then
    input.claude = self.claude
  end
  if opts.queue == true then
    if not self.claude then
      error("send: opts.queue is for Claude Code chats", 2)
    end
    input.queue = true
  end
  if opts.within then
    input.not_before_ms = opts.within.from
    input.deadline_ms = opts.within.from + opts.within.d
  elseif opts.at then
    input.not_before_ms = opts.at
    input.deadline_ms = opts.at + send_window
  end
  if self.sends == 0 then
    -- The host writes its identity record at the first turn, so the first send checks it (R12, R21).
    input.first = true
    if present(cfg.host) and present(cfg.host.require) then
      input.host = cfg.host.require
    end
    local isolation = cfg.isolation
    if present(isolation) and present(isolation.opening_context_excludes) and #isolation.opening_context_excludes > 0 then
      input.isolation = { absent = isolation.opening_context_excludes }
    end
  end
  self.sends = self.sends + 1
  local sent = checked(key, call(key, "send", input))
  local result = { step = key, sent_at = sent.sent_at_ms, turn_id = sent.turn_id, host_started_at = sent.host_started_at_ms,
                   delivery = sent.delivery }
  if present(sent.identity) then
    result.host = { identity = sent.identity, opening = sent.opening }
  end
  return result
end

-- Waits for the turn that send `s` opened, by its ID (R1). An aborted turn stops the run (R19). For Claude Code,
-- `opts.follow = false` ends it at its own first Stop while the agents it started in the background still run
-- (`t.pending` lists them); by default it ends once they have delivered and the last notification turn stopped.
-- `opts.dispatch = true` ends it once it starts an agent, as `dispatched`, the turn still running; a turn that
-- stops first ends at that Stop.
function chat_methods:turn(s, opts)
  self:require_launched("turn")
  opts = opts or {}
  if s.delivery == "mid_turn" then
    error("turn: send " .. s.step .. " went into a running turn and opened none; wait with quiesce", 2)
  end
  local key = s.step .. ".turn"
  local cfg = config()
  local input = { pane_id = self.pane, thread_id = self.thread, turn_id = s.turn_id }
  if self.claude then
    input.claude = self.claude
  end
  if self.orchestrator then
    input.scope = { self.orchestrator.thread }
    input.watch_panes = { self.orchestrator.pane }
  end
  local isolation = cfg.isolation
  if present(isolation) and isolation.scope == "descendants" and present(isolation.opening_context_excludes)
      and #isolation.opening_context_excludes > 0 then
    input.isolation = { absent = isolation.opening_context_excludes }
  end
  if opts.timeout then
    input.timeout_ms = opts.timeout
  end
  if opts.follow == false then
    input.follow = false
  end
  if opts.dispatch == true then
    input.dispatch = true
  end
  local ended = checked(key, call(key, "await_turn", input))
  if ended.kind == "aborted" then
    stop("needs_session", key .. ": the turn was aborted", { step = key })
  end
  local descendants = {}
  for index, found in ipairs(ended.descendants or {}) do
    local excluded = false
    if present(found.found) then
      for _, listed in pairs(found.found) do
        excluded = excluded or listed
      end
    end
    descendants[index] = {
      thread = found.thread_id,
      depth = found.depth,
      parent = found.parent,
      running = found.running,
      opening_context = { ready = found.opening_ready == true, excluded_found = excluded },
    }
  end
  return {
    step = key,
    turn_id = ended.turn_id,
    started_at = ended.started_at_ms,
    ended_at = ended.ended_at_ms,
    end_type = ended.end_type,
    kind = ended.kind,
    reply = present(ended.reply) and ended.reply or "",
    reply_sha256 = ended.reply_sha256,
    calls = ended.tool_calls or {},
    subagents = ended.subagents or {},
    continued_by = ended.continued_by or {},
    efforts = ended.efforts or {},
    skills = ended.skills or {},
    pending = ended.pending or {},
    descendants = descendants,
    statuses_seen = present(ended.watch) and ended.watch.statuses or {},
  }
end

-- Waits until no subagent in this chat's scope is running (R23). For a Claude Code chat: until no turn is running
-- and its latest stop reports no background task.
function chat_methods:quiesce(opts)
  self:require_launched("quiesce")
  local input = { pane_id = self.pane, thread_id = self.thread }
  if self.claude then
    input.claude = self.claude
  end
  if self.orchestrator then
    input.scope = { self.orchestrator.thread }
  end
  if opts.timeout then
    input.timeout_ms = opts.timeout
  end
  return checked(opts.step, call(opts.step, "await_quiet", input))
end

-- Reads the chat once, as step `opts.step` (default `<label>.capture`): its status, its visible screen, and for a
-- Claude Code chat `input_ready`, whether it waits at its input box. `blocked` describes a prompt or question showing,
-- as a send would find it; it is reported, never answered, and it doesn't stop the run: the caller decides.
-- `opts.lines` also reads that many lines of scrollback into `recent`.
function chat_methods:capture(opts)
  self:require_launched("capture")
  opts = opts or {}
  local key = opts.step or (self.label .. ".capture")
  local input = { pane_id = self.pane }
  if opts.lines then
    input.lines = opts.lines
  end
  return checked(key, call(key, "capture", input))
end

-- Sends `text` at `opts.at`, then again `opts.every` (5 min) after each send while the turn ends `still-running`,
-- at most `opts.max` (4) extra times. Returns the last turn; still running after the last repeat stops the run.
local function continue_while_running(c, text, opts)
  local every = opts.every or dur("5m")
  local max = opts.max or 4
  local sent = c:send(text, { step = opts.step, at = opts.at })
  local ended = c:turn(sent)
  local repeats = 0
  while ended.kind == "still-running" do
    if repeats >= max then
      stop("needs_session", opts.step .. ": still running after " .. max .. " repeats", { step = opts.step })
    end
    repeats = repeats + 1
    sent = c:send(text, { step = opts.step .. "-repeat" .. repeats, at = after(sent.sent_at, every) })
    ended = c:turn(sent)
  end
  return ended
end

-- ---- Campaign setup and teardown (architecture 3.13) -------------------------------------------------------------
-- These act on the campaign's locked fixture (`fixture.dir`) and nothing else; each is one recorded step.

-- Copies `opts.snapshot` (default `fixture.snapshot`) to the fixture, which must not exist, and checks the copy against
-- the snapshot and against `opts.listing` (default `fixture.listing`, if any), a file of `<sha256>  <path>` lines.
local function fixture_restore(opts)
  opts = opts or {}
  local fixture = config().fixture
  local input = { action = "restore", snapshot = opts.snapshot or fixture.snapshot }
  if opts.listing or present(fixture.listing) then
    input.listing = opts.listing or fixture.listing
  end
  if not present(input.snapshot) then
    error("fixture_restore: no snapshot: give opts.snapshot or set fixture.snapshot", 2)
  end
  return checked("fixture.restore", call("fixture.restore", "fixture", input))
end

-- Moves the fixture to `to` (default `fixture.archive`), which must not exist, once no process works in it.
local function fixture_archive(to)
  to = to or config().fixture.archive
  if not present(to) then
    error("fixture_archive: no destination: give one or set fixture.archive", 2)
  end
  return checked("fixture.archive", call("fixture.archive", "fixture", { action = "archive", to = to }))
end

-- Trusts the fixture in `host`'s settings (`codex` or `claude`), or stops trusting it.
local function trust(host, value)
  local key = "trust." .. host .. "." .. (value and "on" or "off")
  return checked(key, call(key, "host_config", { host = host, trust = value }))
end

-- Switches a Codex plugin on or off, such as `plugin("planar@planar", false)`.
local function plugin(name, enabled)
  local key = "plugin." .. name .. "." .. (enabled and "on" or "off")
  return checked(key, call(key, "host_config", { host = "codex", plugin = name, enabled = enabled }))
end

-- Puts `host`'s settings back as they were before this campaign first changed them: the fixture's trust and, for
-- Codex, every plugin switch.
local function restore_settings(host)
  local key = "restore." .. host
  return checked(key, call(key, "host_config", { host = host, restore = true }))
end

-- Closes the chats of every earlier run in the campaign, waits for their agents to exit, and releases the campaign
-- (R23). Stops while any run of the campaign is still going.
local function release_campaign(opts)
  opts = opts or {}
  local input = {}
  if opts.timeout then
    input.timeout_ms = opts.timeout
  end
  return checked("release", call("release", "release", input))
end

-- ---- End of the impulsor library; the scenario follows. ----------------------------------------------------------
