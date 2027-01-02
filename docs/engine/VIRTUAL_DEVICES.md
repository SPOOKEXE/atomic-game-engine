# Virtual devices

A virtual device is a controller that software feeds: a hand tracker, a wheel
drawn on a phone, a gesture model, a test. A script says what values it has,
raw data comes in, and the game gets typed values on a fixed tick.

## The parts

| Part | What it is |
|---|---|
| A definition | A name and a schema of 1 to 32 typed values. |
| A device | One instance of a definition, such as `Left`, with its own values, status and counters. |
| The queue | Raw samples that wait for the next tick. |
| `PreprocessData` | The script's function that turns raw data into the schema's values. |
| The bridge | A door on this machine for a program outside the engine. Closed unless a flag opens it. |

Devices are local to one client. They are not saved and not sent. What a server
needs, a game sends it by a remote.

## A device in a script

```lua
local Devices = game:GetService("VirtualDeviceService")
local Kind = Enum.VirtualDeviceValueType

local hand = Devices:DefineDevice("TrackedHand", Enum.VirtualDeviceDefinitions.Multiple, {
	Tracked = { Type = Kind.Boolean, Default = false },
	Pinch = { Type = Kind.Scalar, Default = 0, Min = 0, Max = 1 },
	IndexTip = { Type = Kind.Vector3, Optional = true, Units = "metres" },
})
local left = hand:CreateDevice("Left", { StaleAfterTicks = 12 })

left.PreprocessData = function(raw, source)
	if raw.confidence < 0.5 then
		return nil -- dropped on purpose, which is not an error
	end
	return { Tracked = raw.tracked, Pinch = raw.pinch }
end

left.OnDataReceived:Connect(function(sample, info)
	print(sample.Pinch, info.Tick)
end)

left:PushData({ tracked = true, pinch = 0.4, confidence = 0.9 })
```

A `Singleton` definition allows one device for each local player. A `Multiple`
one allows several with names of their own.

The script that made a device writes to it. Every other script reads: `GetDevice`
and `GetDevices` answer with a handle whose `PushData` raises `NotOwner`.

The value types are `Boolean`, `Scalar`, `Vector2`, `Vector3` and `Pose`. A `Pose`
is a `CFrame` with a validity of its own for the position and for the
orientation.

## What happens in a tick

1. `PushData` copies the data and queues it. It never calls anything.
2. At the start of the next tick the queue is taken. What a handler pushes from
   now on waits for the tick after.
3. For each sample, in the order they came: `PreprocessData`, the checks, the
   commit, the signals.
4. A device that heard nothing for `StaleAfterTicks` goes stale.

A sample is committed whole or not at all. An unknown field, a wrong type, a
number out of its range, NaN or a missing required field refuses it, leaves the
last values as they were, and fires `OnError`. An optional field that is missing
goes back to its default.

The signals of one sample come in this order: `OnDeviceConnected` when it is the
first good one, `OnStatusChanged`, `OnDataReceived`, and `OnValueChanged` for each
field that changed. A sample equal to the last one still fires `OnDataReceived`.
Handlers and `PreprocessData` may not wait.

## When it stops

| Status | Why |
|---|---|
| `Created` | Nothing good has come yet. |
| `Connected` | The last sample is recent. |
| `Stale` | Nothing came for `StaleAfterTicks`. |
| `Disconnected` | `Disconnect` was called, the window lost the focus, or the source went away. |
| `Destroyed` | It is gone, and its handles reach nothing. |

A device that stops being `Connected` goes back to its defaults, so no button
stays down. `OnDeviceDisconnected` fires once. Only a new good sample connects it
again. A device ends with the script that made it.

Without `StaleAfterTicks` a device goes stale after 60 ticks. A device that is stale or disconnected keeps its name and
its place among the 32 until `Destroy`. A handle of a destroyed device never reaches a new one of the same name.

A sample may carry `SourceSequence` and `SourceSession`. A number that is not after the last one is refused as
`DuplicateSequence`. A new session starts the numbers again and disconnects the device once, and packets of a session
that has ended are refused as `OldSession`. `SourceTimestamp` is for a person who reads it and never decides the order.

## Corrections

A `Profile` corrects values between `PreprocessData` and the range check:
`Scale`, `Offset`, `Deadzone` and `Transform`. For a `Boolean`, `From`, `Press`
and `Release` work it out of a scalar with a gap between on and off, and
`DebounceTicks` keeps it from flickering.

```lua
left:SetProfile({ Name = "Desk", Fields = {
	Pinched = { From = "Pinch", Press = 0.8, Release = 0.6, DebounceTicks = 3 },
} })
```

## As a control of an action

Every field is the control `virtual/<definition>/<device>/<field>`. An input
action map binds it like a key ([INPUT_ACTIONS.md](INPUT_ACTIONS.md)):

```json
{"name": "Grab", "bindings": ["virtual/TrackedHand/Left/Pinched", "gamepad/button/south"]}
```

An action reads a sample on the tick after the one that committed it. Every press
and release is passed on. Of other values an action gets the newest one of the
tick. A device that stops, and a pose that is lost, cancels its action once.

`LocalPlayer` counts from 1. A device of local player 2 drives that player's
actions only, and waits when nobody plays there.

## From another program

`--device-bridge PORT` makes the client or Studio listen on `127.0.0.1`. It writes
a new token to a file that only this user can read, and prints where. A program
connects over TCP, shows the token, and sends one JSON object per line:

```
{"type":"hello","version":1,"token":"...","name":"my tracker"}
{"type":"sample","source":"hand.left","sequence":1,"time":0.033,"data":{"tracked":true}}
{"type":"end","source":"hand.left"}
```

A script takes a source by name. A device without `ExternalSource` cannot be fed
from outside, and one source feeds one device:

```lua
local left = hand:CreateDevice("Left", { ExternalSource = "hand.left" })
```

The data then goes the way of `PushData`: the same queue, the same
`PreprocessData`, the same tick.

| Answer | Meaning |
|---|---|
| `welcome` | The token was right. `session` is this connection's name, as `info.SourceSession` shows it. |
| `refused` | A sample was not taken: `NotFound`, `QueueFull`, `NotFocused` and others. Told once for a run of the same reason. |
| `error` | The line was no message. The connection closes. |

A line is at most 64 KiB. Four programs connect at once, and each has five seconds
to say hello. A program that sends faster than the game takes is not read any
further until there is room. When a connection ends, its devices disconnect.

`--device-bridge-token FILE` names the file. One that holds a token of 16 to 128
bytes is used as it is.

`scripts/devices/atomic_devices.py` does all this with Python's standard library.
`scripts/devices/hand_tracker.py` sends two hands:

```bash
python3 scripts/devices/hand_tracker.py --synthetic 10
python3 scripts/devices/hand_tracker.py --replay scripts/devices/fixtures/two_hands.jsonl
uv run --with mediapipe --with opencv-python scripts/devices/hand_tracker.py --camera 0 --model hand_landmarker.task
```

The recording in `fixtures` comes from `--synthetic`, not from a camera. A
MediaPipe world landmark is in metres around the middle of the hand. It says how
the hand is shaped, not where it is in the room.

## Recording and replay

`scene::VirtualDeviceRecorder` takes the committed samples and cancellations of a
world by tick. `scene::PlayVirtualDeviceTrace` plays them to a world whose game
makes the same devices. Neither the producer nor `PreprocessData` runs, and the
scripts and actions see the same values on the same ticks. While a trace plays,
`PushData` answers `Replaying`.

## Seeing it in Studio

Windows, Engine, Virtual Devices lists the devices of the world you look at: the
status and its reason, the ticks since the last sample, what waits, and every
counter. Pick a device for its fields: the value now, the default, the range seen
and the range allowed. A closed panel reads nothing.

## Limits

| Limit | Value |
|---|---|
| Values in a definition | 32 |
| Devices, and definitions, in a world | 32 |
| Devices that drive actions at once | 21, with the free places of the input actions |
| Waiting samples | 32 a device, 256 a runtime |
| Raw data | 64 KiB a sample, 1 MiB waiting a runtime, 8 levels, 1024 entries |
| Names | 64 bytes, without `/` |

A limit refuses the new sample with a reason. It never drops an old one.
`GetDiagnostics` counts what was accepted, rejected, dropped and refused.

## Why it is so

| Choice | Why |
|---|---|
| A full queue refuses the newest sample | dropping old ones in silence would lose a tap |
| Programs push lines over a local TCP port | a script has no HTTP server, and asking again and again adds delay |
| An action reads a sample one tick later | samples are taken with the scripts, after that tick's actions were read |
| One device for each hand | a hand has up to 26 joints, and a definition holds 32 values |
| No motors or lights | a script may not claim to be hardware. Outputs for programs are [planned](../system-plans/input.md#ready-made-devices-and-outputs) |

## Where the code is

| Step | Code |
|---|---|
| Schemas, devices, status, transitions | `engine/scene/devices/VirtualDevices.hpp` |
| Recording and replay | `engine/scene/devices/VirtualDeviceTrace.hpp` |
| Queue, preprocessing, signals | `engine/script/VirtualDeviceService.hpp` |
| Actions | `engine/script/DeviceActions.hpp` |
| Lines from outside | `engine/script/DeviceFeed.hpp` |
| The socket | `engine/control/DeviceBridge.hpp` |

`just device-feed-fuzz` runs hostile lines and recordings against the readers,
`just device-feed-check` checks the Python side, and `just bench suite.engine.scripthost.bench.virtual-devices`
measures a tick with the fullest queue.
