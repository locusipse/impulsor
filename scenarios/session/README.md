# Session scenarios

Three generic scenarios for a tool that supervises long Claude Code sessions
through impulsor. They know nothing about the tool or the work it starts.

| Scenario | What it does | Ends when |
| --- | --- | --- |
| `launch.lua` | Opens one chat in an existing directory with a given launch command, and types one request. | Claude Code has taken the request as a turn. |
| `send.lua` | Types one message into a chat an earlier run of the campaign left open. | Claude Code has taken the message. |
| `capture.lua` | Reads a chat an earlier run left open, once: whether it waits at its input box, and any prompt showing. | The chat was read. |

Each run's completion names the chat: `chat`, `pane`, `thread`, plus
`turn_id` for launch and send, and `status`, `input_ready`, `blocked`,
`screen` and `recent` for capture. Read it, and every step, with
`impulsor export <run>`.

## Configuration

Write a configuration file for each run, from `config.json` here, and pass
it with `--config`. Put the text to type in the file, never on the command
line:

```json
{
  "campaign": "orchestration-7",
  "fixture": { "dir": "/path/to/repository", "launch": "claude --permission-mode manual" },
  "host": { "kind": "claude", "require": { "cli_version": "2.1.335", "entrypoint": "cli" } },
  "precheck": {},
  "isolation": { "opening_context_excludes": [], "scope": "descendants" },
  "vars": { "label": "S", "request": "Run task T-003." },
  "resume": null
}
```

```sh
impulsor run scenarios/session/launch.lua --config launch.json
impulsor run scenarios/session/send.lua --config send.json      # resume: {"bindings_of": "<launch run id>"}, vars.text
impulsor run scenarios/session/capture.lua --config capture.json  # resume: {"bindings_of": "<launch run id>"}
```

- **`fixture.dir`** is the directory the chat works in. The scenarios
  don't copy, archive or trust it, and they change no setting. The
  directory must already be trusted in Claude Code. If the trust dialog
  shows, the launch stops as `blocked` with the dialog's text and answers
  nothing. The run locks the directory to its campaign until
  `impulsor release <campaign>`.
- **`fixture.launch`** is the command, flags included. impulsor adds only
  `--settings` with its hooks. `host.settings` is left out, so the chat's
  settings file holds the hooks and no permission rule.
- **send and capture** need `resume.bindings_of`, the run whose chat they
  use, in the same campaign. The chat is checked before anything happens:
  its workspace, its process and pid, and its session
  ([scenario API](../../docs/scenario-api.md#resuming-after-a-stop)). A
  chat that changed stops the run with `needs_session`.
- **`vars.queue = true`** lets send type into a chat that is working. By
  default it waits up to 30 s for the chat to be idle and stops with
  `needs_session` if it isn't.

## Outcomes

A prompt or a question showing stops launch and send with `blocked` and its
text, and capture reports it in `blocked`. impulsor never answers one. Every
outcome leaves the chat open and registered: an ended run is not an ended
chat. Only `impulsor release <campaign>` closes a campaign's chats.
