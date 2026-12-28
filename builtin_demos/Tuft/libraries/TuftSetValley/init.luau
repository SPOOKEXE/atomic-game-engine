--!strict
-- The great valley, seen from four places: a trunk over its edge, a meadow ridge, the air over its lake, and
-- the rock on which the film ends.
--
-- `Land` says how high the land is, `Country` builds what is far, `Fore` what Tuft stands on, `Flight` the
-- line over the lake with its rings, and `Air` the mist between the ridges.

local Air = require(script.Air)
local Country = require(script.Country)
local Flight = require(script.Flight)
local Fore = require(script.Fore)
local Clips = require(script.Parent.TuftCritter.Clips)
local Looks = require(script.Parent.TuftShow.Looks)
local Types = require(script.Parent.TuftShow.Types)

-- The mist of each shot. Its sun is the one of the shot's look.
type Weather = {
	Look: string, Amount: number, Rise: number, Cool: Vector3, Warm: Vector3, Far: number,
	Cover: number, Bright: Vector3, Dark: Vector3, Sky: number, Glow: number?, Rings: boolean?,
}
local SUNLIT, SHADED = Vector3.new(2, 1.45, 1), Vector3.new(0.15, 0.14, 0.24)
local WEATHER: { [number]: Weather } = {
	[7] = {
		Look = "ValleyEdge", Amount = 0.8, Rise = 24, Cool = Vector3.new(0.26, 0.33, 0.4), Warm = Vector3.new(0.9, 0.76, 0.6), Far = 3200,
		Cover = 0.58, Bright = SUNLIT, Dark = SHADED, Sky = 280,
	},
	[12] = {
		Look = "ValleyMeadow", Amount = 1.2, Rise = 40, Cool = Vector3.new(0.4, 0.52, 0.64), Warm = Vector3.new(0.86, 0.84, 0.76), Far = 5000,
		Cover = 0.48, Bright = Vector3.new(1.62, 1.54, 1.4), Dark = Vector3.new(0.5, 0.54, 0.6), Sky = 520,
	},
	[13] = {
		Look = "ValleyLake", Amount = 0.8, Rise = 16, Cool = Vector3.new(0.34, 0.36, 0.44), Warm = Vector3.new(0.95, 0.76, 0.58), Far = 1800,
		Cover = 0.56, Bright = SUNLIT, Dark = Vector3.new(0.2, 0.17, 0.26), Sky = 520, Rings = true,
	},
	[18] = {
		Look = "ValleyDusk", Amount = 1.1, Rise = 24, Cool = Vector3.new(0.26, 0.31, 0.4), Warm = Vector3.new(1.3, 0.86, 0.5), Far = 3400,
		Cover = 0.56, Bright = Vector3.new(2.2, 1.5, 1), Dark = SHADED, Sky = 0, Glow = 1.8,
	},
}

local function build(parent: Instance, origin: CFrame)
	Country.Build(origin, parent)
	Fore.Build(origin, parent)
	Flight.Build(origin, parent)
	Air.Build(origin, Flight.Hoops(), Flight.RADIUS)
end

local worn = 0
local function step(shot: number, seconds: number)
	if seconds == 0 or shot ~= worn then
		worn = shot
		Flight.Hide()
		local weather = WEATHER[shot]
		Air.Wear({
			Sun = Looks.All[weather.Look].Sun, Amount = weather.Amount, Rise = weather.Rise,
			Cool = weather.Cool, Warm = weather.Warm, Far = weather.Far,
			Cover = weather.Cover, Bright = weather.Bright, Dark = weather.Dark, Sky = weather.Sky, Glow = weather.Glow, Rings = weather.Rings,
		})
	end
	-- Each shot has its own banks of mist.
	Air.Step(seconds + shot * 40)
	if shot == 13 then
		Flight.Step(seconds)
	end
end

-- A direction over the ground, in degrees to the right of straight ahead.
local function toward(degrees: number): Vector3
	local turn = math.rad(degrees)
	return Vector3.new(math.sin(turn), 0, -math.cos(turn))
end

-- Adds cues in which Tuft goes on with a clip and turns its gaze from one side to another meanwhile, in degrees to the
-- right of the way it faces. A cue leads the head to a new gaze in a blink, so a slow turn is many cues, each a little
-- further on. `path` gives the frames from one second of the shot to another, `up` how far over Tuft it looks at
-- twenty metres, and the last gaze is kept until `Till`. The first cue only takes the head from the clip's own gaze to
-- `From`. Each cue goes on a little under the next one, or the legs would halt while one is led over into the other.
local LEAD = 0.16
type Turn = { Clip: string, At: number, Seconds: number, From: number, To: number, Till: number, Last: number, Up: number, Face: string, FaceAmount: number }
local function turnHead(cues: { Types.Cue }, turn: Turn, path: (from: number, till: number) -> { CFrame })
	local steps = math.ceil(turn.Seconds * 60)
	for step = 0, steps do
		local part = step / steps
		local side = turn.From + (turn.To - turn.From) * part * part * (3 - 2 * part)
		local starts = if step == 0 then turn.At - LEAD else turn.At + turn.Seconds * (step - 1) / steps
		local ends = math.min((if step == steps then turn.Till else turn.At + turn.Seconds * step / steps) + LEAD, turn.Last)
		local frames = path(starts, ends)
		local first, last = frames[1], frames[#frames]
		local way = (last.Position - first.Position) * Vector3.new(1, 0, 1)
		local faces = if way.Magnitude > 1e-3 then way.Unit else first.LookVector
		local heading = math.deg(math.atan2(faces.X, -faces.Z))
		table.insert(cues, {
			At = starts, Clip = turn.Clip, Seconds = ends - starts, Path = frames, Face = turn.Face, FaceAmount = turn.FaceAmount,
			LookAt = first.Position + toward(heading + side) * 20 + Vector3.yAxis * turn.Up,
		})
	end
end

-- --- the last shot ----------------------------------------------------------------------------------------

-- A place on the perch, on the rock.
local function perch(x: number, z: number): Vector3
	return Fore.Perch:PointToWorldSpace(Vector3.new(x, Fore.PerchHeight(x, z), z))
end

local SEAT = perch(0, -0.25)

-- The camera goes round Tuft: `look` is where it looks, in degrees to the right of straight ahead.
local function round(at: number, look: number, away: number, over: number, down: number, fov: number): Types.CameraKey
	local turn = math.rad(look)
	local ahead = Vector3.new(math.sin(turn), 0, -math.cos(turn))
	local eye = SEAT - ahead * away + Vector3.yAxis * over
	return { At = at, Eye = eye, Aim = eye + ahead * 10 - Vector3.yAxis * 10 * math.tan(math.rad(down)), Fov = fov, Focus = away }
end

-- Tuft sits half turned to the sunset on the right, so that from behind the feet lie beside the body and it is
-- plainly a seat, and a turned head shows its face.
local SEATED = CFrame.lookAlong(SEAT, toward(42))
local function seated(): { CFrame }
	return { SEATED }
end

local perchCues: { Types.Cue } = {
	{ At = 0, Clip = "Run", Seconds = 1.5, EaseOut = 0.4, Path = { CFrame.new(perch(-1.5, 2.1)), CFrame.new(perch(-1.1, 1.2)), CFrame.new(perch(-0.6, 0.4)), CFrame.new(SEAT) } },
	{ At = 1.5, Clip = "Sit", Seconds = 0.7, Path = { SEATED }, Face = "Happy", FaceAmount = 0.6 },
}
-- Once seated it looks round, so the face is seen before the title comes, and then out at the light again.
turnHead(perchCues, { Clip = "Sit", At = 2.2, Seconds = 0.55, From = 0, To = 82, Till = 5.2, Last = 9, Up = 2.2, Face = "Happy", FaceAmount = 0.6 }, seated)
turnHead(perchCues, { Clip = "Sit", At = 5.2, Seconds = 0.9, From = 82, To = 14, Till = 9, Last = 9, Up = 2.2, Face = "Happy", FaceAmount = 0.6 }, seated)

local perchShot: Types.Shot = {
	Id = 18,
	Seconds = 9,
	Look = "ValleyDusk",
	Title = 3.4,
	Wear = { "Backpack" },
	Handheld = 0.5,
	Keys = {
		round(0, -52, 6.1, 1.45, 4.4, 42),
		round(0.3, -36, 5.6, 1.5, 4.8, 42),
		round(0.64, -15, 5.2, 1.5, 5.3, 42),
		-- Hardly any more once the title stands, or the crag would come behind its last letter.
		round(1, -12, 5.1, 1.5, 5.4, 42),
	},
	Cues = perchCues,
}

-- --- the trunk over the edge --------------------------------------------------------------------------------

local function edge(place: Vector3): Vector3
	return Fore.Edge:PointToWorldSpace(place)
end
local function turf(x: number, z: number): CFrame
	return CFrame.new(edge(Vector3.new(x, Fore.EdgeHeight(x, z), z)))
end
local function trunk(t: number): CFrame
	return CFrame.new(edge(Fore.OnTrunk(t)))
end

-- On a slope the clip has to keep step with the ground as seen from above, for the feet are thrown out level: how fast it
-- plays so that a standing foot stays where it is.
local function level(clip: string, path: { CFrame }, seconds: number): number
	local length = 0
	for index = 2, #path do
		length += ((path[index].Position - path[index - 1].Position) * Vector3.new(1, 0, 1)).Magnitude
	end
	return length / seconds / Clips.All[clip].Speed
end
-- Up the trunk on all fours Tuft lies along the bark, so its frame is tilted as the bark is there.
local function bark(t: number): CFrame
	local ahead = trunk(math.min(t + 0.03, 1)).Position - trunk(t - 0.03).Position
	return CFrame.lookAlong(trunk(t).Position, ahead.Unit)
end
-- When the first hand takes hold of the trunk, and when Tuft gathers itself for the leap.
local HOLDS, GATHERS = 0.42, 2.12
local ON_TURF = { turf(-0.3, 1), turf(-0.12, 0.2), trunk(0.03) }
local ON_TRUNK = { bark(0.03), bark(0.25), bark(0.48), bark(0.7), bark(0.93) }

-- The leap from the trunk's end: the feet leave at `OFF`, and from then on Tuft flies one curve to the end of the shot,
-- whatever clip it plays on the way.
local OFF, LEAVES, PULL = 2.32, trunk(0.97).Position, 7
local BELOW, FLIES = edge(Fore.Tip + Vector3.new(0.6, -2.95, -6)), 4 - 2.32
local function leap(from: number, till: number): { CFrame }
	local frames = {}
	for step = 0, 6 do
		local aloft = from + (till - from) * step / 6 - OFF
		frames[step + 1] = CFrame.new(LEAVES:Lerp(BELOW, aloft / FLIES) + Vector3.yAxis * (PULL / 2 * aloft * (FLIES - aloft)))
	end
	return frames
end

local edgeShot: Types.Shot = {
	Id = 7,
	Seconds = 4,
	Look = "ValleyEdge",
	Follow = 0,
	Wear = { "Backpack" },
	Keys = {
		{ At = 0, Eye = edge(Vector3.new(0.5, 0.85, 5.6)), Aim = edge(Vector3.new(0.3, 1.6, -4)), Fov = 46, Focus = 5 },
		{ At = 0.35, Eye = edge(Vector3.new(0.3, 2.3, 2.2)), Aim = edge(Vector3.new(0.4, 2.1, -6)), Fov = 46, Focus = 5 },
		{ At = 0.65, Eye = edge(Vector3.new(0, 5.1, -2.6)), Aim = edge(Vector3.new(0.5, 3.4, -10)), Fov = 46, Focus = 6 },
		-- Over the trunk's end and after Tuft, who falls towards the lake and stays large.
		{ At = 1, Eye = edge(Vector3.new(0, 4.7, -9)), Aim = edge(Vector3.new(0.75, 1.5, -17)), Fov = 46, Focus = 6.3 },
	},
	Cues = {
		{ At = 0, Clip = "Sprint", Seconds = HOLDS, Path = ON_TURF, Speed = level("Sprint", ON_TURF, HOLDS) },
		-- Three pulls, and the last one ends with the feet under the body for the leap.
		{ At = HOLDS, Clip = "Scramble", Seconds = GATHERS - HOLDS, Path = ON_TRUNK },
		-- The clip crouches before its feet leave, so that much of it is played on the trunk.
		{ At = GATHERS, Clip = "LeapWide", Seconds = 0.2, Speed = 1, Path = { trunk(0.93), trunk(0.97) } },
		{ At = OFF, Clip = "LeapWide", Seconds = 0.33, Speed = 1, Path = leap(OFF, 2.65), Face = "Joy" },
		-- One stroke of arms and legs over the top, or Tuft would hang there.
		{ At = 2.65, Clip = "AirStroke", Seconds = 0.6, Speed = 1, Path = leap(2.65, 3.25), Face = "Joy" },
		{ At = 3.25, Clip = "Fall", Seconds = 0.75, Path = leap(3.25, 4), Face = "Joy" },
	},
}

-- --- the ridge ----------------------------------------------------------------------------------------------

local function meadow(x: number, z: number): CFrame
	return CFrame.new(Fore.Ridge:PointToWorldSpace(Vector3.new(x, Fore.RidgeHeight(x, z), z)))
end
local function above(x: number, y: number, z: number): Vector3
	return Fore.Ridge:PointToWorldSpace(Vector3.new(x, Fore.RidgeHeight(x, z) + y, z))
end

-- Tuft's run, as places at any second of it, so that a cue may begin anywhere on it.
local RUN_SECONDS = 3
local run = Spline.new((function(): { Vector3 }
	local places = {}
	for index, place in Fore.Run do
		places[index] = meadow(place.X, place.Y).Position
	end
	return places
end)())
local function running(from: number, till: number): { CFrame }
	local frames = {}
	local count = math.max(math.ceil((till - from) * 10), 2)
	for step = 0, count do
		frames[step + 1] = CFrame.new(run:PositionAtDistance(run.Length * (from + (till - from) * step / count) / RUN_SECONDS))
	end
	return frames
end
local ridgeCues: { Types.Cue } = { { At = 0, Clip = "WingsWide", Seconds = 0.8, Path = running(0, 0.8), Face = "Joy", FaceAmount = 1 } }
-- A look back over the left shoulder, where the camera is, and it stays there.
turnHead(ridgeCues, { Clip = "WingsWide", At = 0.8, Seconds = 0.4, From = 0, To = -84, Till = RUN_SECONDS, Last = RUN_SECONDS, Up = 5, Face = "Joy", FaceAmount = 1 }, running)

local ridgeShot: Types.Shot = {
	Id = 12,
	Seconds = RUN_SECONDS,
	Look = "ValleyMeadow",
	Follow = 0.92,
	Wear = { "Backpack" },
	-- While the head turns: the face is open from then on.
	Blinks = { 0.92 },
	Keys = {
		-- It begins behind and to the left, high enough to see the valley past the back, and goes round Tuft one way only, to
		-- beside the face, which Tuft turns to that side: the sun is on it there. Then it only creeps on.
		{ At = 0, Eye = above(-2.95, 2.1, 7.4), Aim = above(0.2, 0.85, 1.6), Fov = 53, Focus = 4.6 },
		{ At = 0.36, Eye = above(-2.4, 1.15, 3.7), Aim = above(0.3, 0.7, 3.1), Fov = 53, Roll = 2, Focus = 2.6 },
		{ At = 0.62, Eye = above(-2.15, 1, 2.9), Aim = above(0.3, 0.68, 3.35), Fov = 53, Roll = 1, Focus = 2.4 },
		{ At = 1, Eye = above(-1.95, 0.95, 2.45), Aim = above(0.3, 0.68, 3.45), Fov = 53, Focus = 2.3 },
	},
	Cues = ridgeCues,
}

-- --- over the lake ------------------------------------------------------------------------------------------

local lakeShot: Types.Shot = {
	Id = 13,
	Seconds = Flight.SECONDS,
	Look = "ValleyLake",
	Wear = { "Glider" },
	Handheld = 1.6,
	Keys = Flight.Keys(),
	Cues = {
		{ At = 0, Clip = "Glide", Seconds = Flight.SECONDS, Path = Flight.Path(), Face = "Joy" },
	},
}

return { Name = "Valley", Build = build, Shots = { edgeShot, ridgeShot, lakeShot, perchShot }, Step = step } :: Types.SetModule
