--!strict
-- What the parts of the Derelict film agree on. `Space Demo.luau` says who does what.
--
-- Every library of the film is a folder with an `init.luau` that returns the table named
-- here, so `require(script.DerelictSetExterior)` answers a `SetModule`. A library reads
-- these types with `require(script.Parent.DerelictShow.Types)`.
--
-- One unit is one metre. Places are in set space, and `Build` gets the frame that set
-- space has in the world. +Y is up, and the planet is below. All that moves is worked out
-- from the seconds of the shot alone, so a frame can be made again.

-- Where the camera is at one moment of a shot. `At` runs from 0 to 1 over the shot. Give a
-- shot one `Fov` for all its keys unless it zooms. `Focus` is in metres from the eye, and
-- without it the point aimed at is sharp. `Roll` is in degrees, clockwise.
export type CameraKey = {
	At: number,
	Eye: Vector3,
	Aim: Vector3,
	Fov: number,
	Roll: number?,
	Focus: number?,
}

-- What the astronaut does from second `At` of the shot on, until the next cue. The frame
-- goes from `From` to `To` over the time the cue has. It is where the hips are, and it
-- looks the way the astronaut faces. `Speed` is that of the clip, 1 without it. Cues one
-- after the other with the same clip go on with it, so one that stands and then glides is
-- two cues. A walk has to cover what its clip does, or the boots slide.
export type Cue = {
	At: number,
	Clip: string,
	From: CFrame,
	To: CFrame?,
	Speed: number?,
}

export type Shot = {
	Id: number,
	Seconds: number,
	Keys: { CameraKey },
	-- The name of a look in `Looks.luau`.
	Look: string,
	-- The camera's near plane in metres, in place of the look's.
	Near: number?,
	Cues: { Cue }?,
}

-- A part of a set that only these shots show. `Build` places it out of sight, as the set may be on
-- screen by then: a shot that needs it waits for it, and no other does.
export type Later = { Name: string, Shots: { number }, Build: (parent: Instance, origin: CFrame) -> () }

export type SetModule = {
	Name: string,
	-- Places everything but what is in `Later`, once. It may yield with `task.wait()` to stay under
	-- the time a script gets. Only what the first shot shows is built before the film starts. The
	-- rest is built while it plays, so long work calls `Kit.Breathe`.
	Build: (parent: Instance, origin: CFrame) -> (),
	Later: { Later }?,
	Shots: { Shot },
	-- Poses what moves. It is called for every picture the set is on.
	Step: ((shot: number, seconds: number) -> ())?,
	-- Which parts the astronaut has in hand through a shot, by the name the clip knows them
	-- under: "Photo" for `CatchPhoto` and "Chip" for `FitChip`. The figure places them from
	-- the first moment to the last, so `Step` leaves them alone in that shot.
	Held: ((shot: number) -> { [string]: BasePart })?,
	-- For what hangs on the astronaut, such as a line on the belt. It is called with the
	-- figure of the shot each time that has been posed, so after `Step`.
	Follow: ((shot: number, seconds: number, figure: Figure) -> ())?,
	-- For a pass of the set's own that must know the camera. It is called for every picture with
	-- the view in the world, or with nil while a shot of another set is on.
	See: ((view: CFrame?) -> ())?,
}

-- What the camera has to do for one picture. `Cut` goes up by one at each cut, and only then do
-- the planes and `Hide`, the tags to leave out, change. The rest is for whoever wants to know.
export type View = {
	Cut: number,
	Frame: CFrame,
	Fov: number,
	Near: number,
	Far: number,
	Hide: string,
	Shot: number,
	Seconds: number,
	Held: boolean,
}

-- What the astronaut can be asked for. `DerelictAstronaut` returns `{ new = ... }` and so
-- does the plain figure that stands in for it. A set that wants a hand on a thing of its own
-- asks for that library itself, `script.Parent:FindFirstChild("DerelictAstronaut")`, and
-- tells it with `Places` once it is built.
export type Figure = {
	Model: Model,
	-- Stands the figure at one second of a clip, its hips at a frame of the world.
	Pose: (self: Figure, clip: string, seconds: number, frame: CFrame) -> (),
	-- Puts a part in a hand, or with nil takes it out again.
	Hold: (self: Figure, name: string, part: BasePart?) -> (),
	-- Where "Tether", the end of the line on the belt, "Line", where the left hand holds
	-- it in "Scout" and "Signal", "Visor" or "WristUnit" is in the world.
	At: (self: Figure, name: string) -> CFrame,
	-- The clips that look right only after `Finish`, and the work that takes, which calls `breathe`
	-- with the points it is worth, as `Kit.Breathe` counts them.
	Unfinished: { [string]: boolean }?,
	Finish: ((self: Figure, breathe: (points: number) -> ()) -> ())?,
}
export type FigureModule = {
	new: (parent: Instance) -> Figure,
	-- Begins what `new` would wait for longest, for whoever calls that later.
	Ready: (() -> ())?,
}

-- What is outside: planet, stars and sun. `Set` takes "Day", "Night" or "Sunrise" on the
-- frame of a cut and gives `Lighting` its sun and ambient light, which a look may then
-- change. `Turn` turns planet and sun about the world's up, in degrees. `Sun` points towards
-- the sun in the world, in place of where the look has it. `Step` gets the
-- seconds of the shot and where the camera is in the world, for the picture it is there in.
export type SpaceModule = {
	Build: (parent: Instance) -> (),
	Set: (look: string, options: { Turn: number?, Sun: Vector3?, Ahead: number? }?) -> (),
	Step: ((seconds: number, view: CFrame) -> ())?,
}

-- The clips the shots ask for, one an action of the film.
export type Clip =
	"Float" -- adrift, arms loose
	| "Tether" -- outside on a line, one hand on it
	| "Scout" -- on a line, shades the visor and then points
	| "Signal" -- on a line, waves slowly
	| "GripRail" -- one hand on a rail in front, looks up
	| "Fly" -- seated, a stick in each hand
	| "FlyLean" -- the same, leaning forward
	| "CatchPhoto" -- drifts, reaches out and brings a hand to the visor
	| "PushOff" -- pushes off a wall on the left and glides
	| "PullModule" -- pulls a box out of a wall by its handle, both feet down
	| "TorchWalk" -- walks slowly, a torch in the right hand
	| "GuideCrate" -- one hand on a rail, the other held out to a load
	| "SteadyCrate" -- both hands on the end of a hanging load, goes along with it in small steps
	| "RailWalk" -- walks, right hand along a rail
	| "FitChip" -- stands at a bench, both hands at work
	| "ReadWrist" -- stands, left wrist up before the visor

return nil
