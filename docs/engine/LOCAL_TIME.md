# Local time

A `TimeVolume` changes how fast time runs in a place. What is inside moves slower, faster or not
at all, and the world around it goes on.

```luau
local stop = Instance.new("TimeVolume")
stop.Shape = Enum.TimeVolumeShape.Ball
stop.Radius = 8
stop.Rate = 0.1 -- ten times slower
stop.CFrame = CFrame.new(0, 4, -20)
stop.Parent = workspace
```

| Property | What it does |
|---|---|
| `Rate` | 0 to 4. 1 is the time of the world, 0 stands still. |
| `Shape` | `Ball` uses `Radius`, `Box` uses `Size`, `Cone` uses `Length` and `Angle`, `Everywhere` is the whole world. |
| `CFrame` | Its place on the part or attachment it is under. Under `workspace` or a model, its place in the world. |
| `Feather` | How far inside its edge the full rate is reached, in metres. |
| `Priority` | Where two overlap, the higher one has the last word. |
| `KeepsPush` | Whether a thing keeps its momentum when its time speeds up again. |

At most 8 volumes count at once. Past that the lowest priorities are left out, and the log says so.
`workspace:GetTimeRate(position)` returns the rate of a place.

## A world that moves only in a beam of light

Stop the whole world, and put a cone of normal time above it on the lamp:

```luau
local still = Instance.new("TimeVolume")
still.Shape = Enum.TimeVolumeShape.Everywhere
still.Rate = 0
still.Parent = workspace

local beam = Instance.new("TimeVolume")
beam.Shape = Enum.TimeVolumeShape.Cone
beam.Length = 30
beam.Angle = 40
beam.Rate = 1
beam.Priority = 1
beam.Parent = lamp -- a part: the cone opens along its look
```

## One thing with a time of its own

A `LocalTime` sets a rate for what it is under, wherever that is. `Scale` multiplies the rate of the
place. With `Volumes` off no `TimeVolume` reaches it: give one to the player who holds the lamp.

```luau
local own = Instance.new("LocalTime")
own.Volumes = false
own.Parent = character
```

## How it works

- Set volumes on the server. They are ordinary instances: saved, and sent to every client.
- Each volume has a clock of its own, which waves and wind follow. A machine that joins late reads
  the same clock. Each time a volume is turned on, its clock starts with the one around it: in a
  stopped world, a wave falls from where it hangs.
- A wall does not stop a cone.
- Sound, sky, sun, weather, scripts, tweens, interfaces and parts that a script moves keep the time
  of the world.
- A world without a volume pays nothing.
