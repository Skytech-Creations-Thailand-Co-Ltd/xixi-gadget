# Agent connector protocol

The connections hub is the client for the conversation data plane. A supported
local Agent exposes a passive HTTP endpoint on loopback; the hub sends one
request for each completed PTT turn and streams the response back to the
gadget. Separately, the user's Agent may call the hub's loopback management API
for one-shot setup when the user asks it to. These management calls do not
create a turn session. The Agent does not poll for work, read gadget state in
the background, or schedule a task.

## v0 HTTP shape

The hub sends:

```http
POST /v1/turns HTTP/1.1
Host: 127.0.0.1:<agent-port>
Content-Type: application/json
Accept: text/event-stream, text/plain

{"id":"<opaque-turn-id>","text":"<final ASR transcript>"}
```

The endpoint returns `200` and a streaming text body. `text/event-stream` is
preferred for adapters that emit typed deltas; plain UTF-8 text is accepted by
the initial hub skeleton. The hub forwards response bytes as they arrive and
cancels the request when the PTT turn is cancelled or the gadget disconnects.
Non-2xx responses fail that turn; the hub does not retry a completed turn
automatically.

## Slot and lifecycle

- The user or an Agent acting on a direct user request selects one supported
  endpoint through the hub's loopback control API or CLI. The hub validates it
  and owns every outbound conversation request.
- Only one turn may be active. A concurrent turn gets a busy response.
- Switching endpoints is explicit. The current turn is finished or cancelled
  before the hub uses the replacement.
- Current v0 accepts loopback Agent endpoints only. Remote Agent endpoints and
  agent-initiated hub connections are out of scope.
- There are no scheduled tasks, long-running read jobs, or periodic polls.

This protocol is a narrow adapter boundary, not a claim that every Agent
already exposes this endpoint. Each supported Agent needs a documented adapter
that translates this request to its own local interface.
