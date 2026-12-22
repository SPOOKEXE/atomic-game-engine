# discord - module invariants

What a person's Discord profile says while an Atomic program runs. `shared` tier, above `Engine::core` and below every
program. The Studio, the client, the server and the content origin link it.

## An activity is state, not an event

An `Activity` says what is true now. Three behaviours depend on that: an update that cannot go out is dropped and not
queued, the link stays quiet while the activity is unchanged, and a reconnect forgets what was sent. Something that
happened once does not belong in this module, and there is no queue to put it in.

## Time is passed in, never read

Every backoff, throttle and deadline is an argument to `Link::Pump`, so the suite runs the retry ladder without sleeping.
The one wall clock the protocol needs is `Activity::StartedUnixSeconds`, and the caller supplies it.

## Discord not running is not an error

It is the normal state of a headless program. A failed connection logs at `TRACE`, or the log fills with one sentence. An
`ERROR` frame before `READY` is different: it is almost always a wrong application id, and retrying does not fix it.

## The socket is local and still hostile

Any program on the machine can bind `discord-ipc-0`. Check the length against `MAXIMUM_FRAME_BYTES` before it sizes
anything, refuse an opcode outside the five, ignore a payload that is not JSON, and check each field's type before
reading it.

## Privacy

- Off by default (`Settings::Enabled`), because it shows the open file's name to a friends list. An empty
  `ApplicationId` is inert. `HideNames` removes the file name.
- The application id is public: it ships in every game's binary. It may sit in preferences. A signing seed may not.

## Keep every socket candidate

`SocketCandidates` includes the Flatpak, Snap and Vesktop layouts, which many Linux users run. Removing one reports
"Discord is not running" to somebody looking at it. The list follows `vionya/discord-rich-presence`.

## Names

The connection is `Link` and the payload is `Activity`. Do not add a `Presence` type: `network::Presence` exists and the
programs include both headers.

Suites are `discord.*`.
