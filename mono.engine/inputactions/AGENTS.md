# inputactions - module invariants

L8, `shared` tier. Named, typed game actions over normalized controls: the
authored map, its compiler, the evaluator, contexts, profiles, rebinding and
virtual controls. The guide is
[`docs/engine/INPUT_ACTIONS.md`](../../docs/engine/INPUT_ACTIONS.md).

## Ownership

- It links `core`, `ecs`, `gui` and `scene`. Never SDL, `input`, `script` or a
  host. `input::DeviceAdapter` turns platform events into `PhysicalEvent`s.
- `InputActions` knows no store. `World.cpp` is the only file that reads one.
- One client's input is local: `inputactions.WorldActions` is not saved, not sent
  and not part of the simulation. What crosses to an authority is a character
  intent or a game's own remote.

## Events and rows

- The world's rows (`InputState`, `ControllerState`, `TouchState`) are the
  authority on what is held. `Feed` takes the events, then corrects every level
  the rows disagree with. A host masks a key by clearing its row, and a test that
  writes only rows drives actions.
- Events carry the order and the time. A tap between two ticks is only seen
  through them.
- An event is applied once: `Sequence` is remembered, because a host may write one
  frame's input twice.
- The queue never drops a release alone. When it is full, every control is let go
  and counted.

## Ticks and frames

- Time in the evaluator is ticks. A wall-clock second may not decide a hold, a tap
  or a sequence, or the frame rate would.
- A tick takes the events due by its end. The frame view is worked out from the
  same levels by the same `Pass` and never writes transitions or turns a toggle.
- `Pass` allocates nothing. Every table is sized when a plan is installed.
- A quiet player costs no pass. Whatever changes a level, a context or a map must
  clear `ActionView::Settled`.
- A map, profile or context change waits for the next tick. Do not evaluate half
  of one.

## Nothing stays held

- Focus loss, a disconnect, a closed source, a popped context, a removed player
  and a changed binding all end in `Cancelled`, never in `Completed`.
- A Boolean binding that was held while something else had its control is gated
  until it is let go. Without that, closing a menu fires what its button was
  bound to underneath.

## Touch

- `PlaceTouchControl` is the only code that says where a control is. The game, Studio's
  picture and the tests ask it, so a preview cannot differ from a game.
- `TouchSurface` is the only code that gives a finger to a control. A script draws what
  `GetTouchControls` says and never works out a hit of its own.
- A finger belongs to what it landed on until it lifts. What it had going away leaves it with
  nothing, never with the control underneath.
- A gesture is of free fingers only. How long a tap and a hold take is the input translator's
  to say, so `UserInputService` and an action agree.
- A row of a later map says only what it changes. A reader wants the merged map.

## A trace file

- `CaptureTrace` leaves out the keys the interface took. A person types passwords there, so
  nothing may put them back.
- It names controls and ticks, never a device, an account or a path.

## A person's file

- `ProfileKeeper` is the only code that reads or writes a profile file. It is told a
  world's identity, so it never saves one map's changes under another.
- A file it did not wholly understand is put aside as `.bak` before it is written over.
- What is changed for one model of pad is laid over the rest by `InputProfile::For`
  before anything reads a profile. Code that reads `Overrides` or `Access` directly is
  about every device.
- A calibration is the machine's, in `devices.json`, and corrects a level where it is read.
  The levels kept are what the pad reported, so a calibration can be changed or run at
  any time.
- An override without a binding stays in the profile as an orphan. A map that drops a
  binding for one version must not lose what people chose.

## Formats

- Whose a pad is has three answers in this order: somebody said so (`AssignDevice`, a
  join), `Seats` remembers it, or the rule of the map or of a lone player gives it one. The
  last never overrides the others, and `Settled` is where that is kept.
- `InputNames` is how a name reaches a person: the prompt, the page and a script go through
  it and share the labels' tables. `DisplayOf` alone is the source text. Studio shows that,
  because an author edits it.
- `ParseMap`, `DecodeMap` and `ParseProfile` read hostile bytes. Every count is
  checked before anything is sized by it, and what they accept survives its own
  writer. `just input-fuzz` holds them to it.
- `EncodeMap` is canonical: one meaning, one byte string. A field a shape or kind
  does not read is put back to its default by `NormalizeMap`.
- A new field goes in the JSON reader and writer, the codec, `NormalizeMap` and
  the plan. Moving the byte layout moves `MapDefinition::VERSION`.
- Names, paths, binding ids and enum spellings are a file format. Add; do not
  rename.
- A device's serial number or path never enters a record, a log or a file.
