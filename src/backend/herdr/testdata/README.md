# herdr backend test data

`herdr-api-schema.json` is herdr's API schema, written by

```sh
herdr api schema --json > herdr-api-schema.json
```

from herdr 0.8.2 (protocol 20, schema version 1), unchanged. It is herdr's
own description of its socket API, bundled in the binary; producing it starts
nothing and reads no state. The contract tests in `../herdr.t.cpp` check every
request the client sends, and every answer the client is tested with, against
it.

When herdr changes protocol, regenerate this file from the new release, update
`protocol_checked` and `version_checked` in `../herdr.cppm`, and fix whatever
the contract tests then reject.

herdr is licensed under the
[Apache License 2.0](https://github.com/herdrdev/herdr/blob/main/LICENSE),
which allows redistributing this file; it is copied unchanged, and herdr ships
no NOTICE file.
