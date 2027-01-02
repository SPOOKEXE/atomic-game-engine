--!strict
-- Under the sea: shot 14, Tuft swims through an arch of drowned roots, and shot 17, close to Tuft among fish.
--
-- No water is here. `Water` is murk with light in it, drawn over the picture; the waves above are painted by it
-- too. The two shots have a place each, 60 metres apart.

local Actor = require(script.Parent.TuftShow.Actor)
local Director = require(script.Parent.TuftShow.Director)
local Types = require(script.Parent.TuftShow.Types)
local Nature = require(script.Parent.TuftNature)
local Shapes = require(script.Parent.TuftNature.Shapes)

local Arch = require(script.Arch)
local Drift = require(script.Drift)
local Fish = require(script.Fish)
local Strokes = require(script.Strokes)
local Water = require(script.Water)
local Weeds = require(script.Weeds)

local Chance = Shapes.Chance

-- The middle of the close shot's place.
local CLOSE = Vector3.new(60, 0, 0)

-- ---- The sea bed ----------------------------------------------------------------------------------------------

local function bump(x: number, z: number, cx: number, cz: number, wide: number, high: number): number
	local away = ((x - cx) ^ 2 + (z - cz) ^ 2) / (wide * wide)
	return high * math.exp(-away)
end

-- A lane down the middle for the swimmer, banks at the arch's feet, a rise behind it.
local function archBed(x: number, z: number): number
	local rough = math.noise(x * 0.35, 1.5, z * 0.35) * 0.5 + math.noise(x * 0.9, 4.5, z * 0.9) * 0.22
	return rough + bump(x, z, -7, -3.5, 3.4, 1) + bump(x, z, 7.5, -3.5, 3.4, 1.1) + bump(x, z, 1, -14, 9, 0.9) - 0.1
end

local function closeBed(x: number, z: number): number
	local rough = math.noise(x * 0.3, 8.5, z * 0.3) * 0.7 + math.noise(x * 0.85, 2.5, z * 0.85) * 0.25
	return rough + bump(x, z, -4.5, -6.5, 3, 1) + bump(x, z, 5, -9, 4, 1.4)
end

-- ---- What moves ------------------------------------------------------------------------------------------------

type Swimmer = { Fish: Fish.One, Path: (seconds: number) -> Vector3 }
local origin = CFrame.identity
local archDrift: { Drift.Cloud } = {}
local closeDrift: { Drift.Cloud } = {}
local wake: Drift.Cloud? = nil
local swimmers: { Swimmer } = {}
local water: any = nil

-- A smooth way through places, each with its second.
type Stop = { At: number, Place: Vector3 }
local function along(stops: { Stop }, seconds: number): Vector3
	local index = 1
	while index < #stops - 1 and stops[index + 1].At < seconds do
		index += 1
	end
	local from, to = stops[index], stops[index + 1]
	local before, after = stops[math.max(index - 1, 1)], stops[math.min(index + 2, #stops)]
	local long = to.At - from.At
	-- Before the first and after the last it goes straight on.
	local t = (seconds - from.At) / long
	local go = (to.Place - before.Place) / math.max(to.At - before.At, 0.01) * long
	local come = (after.Place - from.Place) / math.max(after.At - from.At, 0.01) * long
	if t < 0 then
		return from.Place + go * t
	elseif t > 1 then
		return to.Place + come * (t - 1)
	end
	local t2, t3 = t * t, t * t * t
	return from.Place * (2 * t3 - 3 * t2 + 1) + go * (t3 - 2 * t2 + t) + to.Place * (3 * t2 - 2 * t3) + come * (t3 - t2)
end

-- The fish Tuft looks at: it comes from the left, stops nearly nose to nose, turns away before the lens and leaves by the
-- left to the school behind Tuft, so that nothing is between us and the face when Tuft waves.
local LEADER: { Stop } = {
	{ At = 0, Place = Vector3.new(-0.98, 3.66, 0.62) },
	{ At = 1, Place = Vector3.new(-0.7, 3.68, 0.68) },
	{ At = 2, Place = Vector3.new(-0.56, 3.7, 0.7) },
	{ At = 2.6, Place = Vector3.new(-0.66, 3.74, 0.86) },
	{ At = 3.2, Place = Vector3.new(-0.88, 3.8, 0.55) },
	{ At = 4, Place = Vector3.new(-0.92, 3.68, -0.1) },
	{ At = 5, Place = Vector3.new(-0.7, 3.66, -0.75) },
}
local function leader(seconds: number): Vector3
	return CLOSE + along(LEADER, seconds) + Vector3.yAxis * 0.025 * math.sin(seconds * 1.9)
end
-- Two more that keep close: one behind the first, one that passes on Tuft's other side.
local SECOND: { Stop } = {
	{ At = 0, Place = Vector3.new(-1.3, 3.42, 0.3) },
	{ At = 1.4, Place = Vector3.new(-1.0, 3.3, 0.35) },
	{ At = 2.6, Place = Vector3.new(-1.02, 3.2, 0.3) },
	{ At = 3.4, Place = Vector3.new(-1.12, 3.2, 0) },
	{ At = 5, Place = Vector3.new(-1.05, 3.3, -0.6) },
}
local THIRD: { Stop } = {
	{ At = 0, Place = Vector3.new(0.4, 3.5, -0.6) },
	{ At = 1.8, Place = Vector3.new(0.62, 3.56, -0.45) },
	{ At = 3.4, Place = Vector3.new(0.82, 3.64, -0.4) },
	{ At = 5, Place = Vector3.new(1.02, 3.68, -0.36) },
}
-- The school goes by behind, from left to right, low enough to stay in the picture.
local function passing(seconds: number): Vector3
	local t = seconds / 5
	return CLOSE + Vector3.new(-1.5 + 2.9 * t, 3.62 + 0.1 * t + 0.05 * math.sin(seconds * 1.7), -0.5 - 0.3 * t)
end

Strokes.Join()

-- ---- The shots -------------------------------------------------------------------------------------------------

-- A place on the way: where, which way Tuft goes, how far the nose is up, and how far over to the right, in degrees.
local function course(at: Vector3, turn: number, rise: number, over: number): CFrame
	return CFrame.new(at) * CFrame.Angles(0, math.rad(turn), 0) * CFrame.Angles(math.rad(rise), 0, 0) * CFrame.Angles(0, 0, -math.rad(over))
end

local TUFT = CLOSE + Vector3.new(0, 2.75, 0)
local close17: { Types.CameraKey } = {
	{ At = 0, Eye = CLOSE + Vector3.new(-0.75, 4.75, 2.45), Aim = CLOSE + Vector3.new(0.02, 3.42, 0), Fov = 42, Focus = 2.8 },
	{ At = 0.55, Eye = CLOSE + Vector3.new(-0.3, 4.55, 2.25), Aim = CLOSE + Vector3.new(0, 3.4, 0), Fov = 40, Focus = 2.5 },
	{ At = 1, Eye = CLOSE + Vector3.new(0.12, 4.3, 2.05), Aim = CLOSE + Vector3.new(0, 3.36, 0), Fov = 38, Focus = 2.25 },
}

-- Tuft drifts a little to the right all the time and tips slowly from one side to the other.
local watching: Types.Cue = {
	At = 0, Clip = "SeaHang", Seconds = 2.9, Speed = 1,
	Path = {
		course(TUFT + Vector3.new(-0.16, -0.03, 0), 150, -4, -9), course(TUFT + Vector3.new(-0.05, 0.05, -0.03), 162, -6, -13),
		course(TUFT + Vector3.new(0.03, 0.02, 0), 180, -5, -11),
	},
	Face = "Surprise", FaceAmount = 0.35, LookAt = leader(0),
}
local waving: Types.Cue = {
	At = 2.9, Clip = "SeaGreet", Seconds = 2.1, Speed = 1,
	Path = { course(TUFT + Vector3.new(0.03, 0.02, 0), 180, -5, -11), course(TUFT + Vector3.new(0.09, 0.07, 0.02), 188, -4, -14) },
	Face = "Happy", FaceAmount = 1, LookAt = "Camera",
}

local shots: { Types.Shot } = {
	{
		-- Tuft swims across the picture from right to left under the arch, seen from the side and a little from above.
		Id = 14, Seconds = 4, Look = "SeaArch", Follow = 0.5, Wear = { "Backpack" }, Handheld = 0.7,
		Keys = {
			{ At = 0, Eye = Vector3.new(0.5, 2.4, 3.1), Aim = Vector3.new(1.05, 2.1, -1), Fov = 48, Focus = 4.2 },
			{ At = 0.5, Eye = Vector3.new(0.5, 2.25, 2.75), Aim = Vector3.new(0.5, 2.1, -1), Fov = 46, Focus = 3.8 },
			{ At = 1, Eye = Vector3.new(0.4, 2.15, 2.5), Aim = Vector3.new(-0.1, 2.2, -1), Fov = 44, Focus = 3.6 },
		},
		Cues = {
			{
				At = 0, Clip = "SeaStroke", Seconds = 4, Speed = 1,
				Path = {
					course(Vector3.new(2.4, 1.5, -1.1), 98, -9, -14), course(Vector3.new(1.4, 1.75, -1.05), 102, -4, -16),
					course(Vector3.new(0.35, 1.8, -0.95), 104, -10, -12), course(Vector3.new(-0.7, 1.75, -0.85), 108, -6, -14), course(Vector3.new(-1.7, 2.0, -0.7), 108, -2, -16),
				},
				LookAt = Vector3.new(-3.6, 2.3, 2.6),
			},
		},
	},
	{ Id = 17, Seconds = 5, Look = "SeaClose", Wear = { "Backpack" }, Handheld = 0.8, Keys = close17, Cues = { watching, waving } },
}

local module: Types.SetModule
local scenes: { [number]: Director.Scene } = {}

local function sceneOf(shot: number): Director.Scene
	local found = scenes[shot]
	if found then
		return found
	end
	for _, one in shots do
		if one.Id == shot then
			local scene: Director.Scene = { Set = module, Shot = one, Origin = origin, Score = Actor.Read(one, origin) }
			scenes[shot] = scene
			return scene
		end
	end
	error(`the sea has no shot {shot}`)
end

-- ---- Building --------------------------------------------------------------------------------------------------

local function buildArch(parent: Instance)
	local bed = Nature.Ground({
		Name = "SeaBed", Size = Vector2.new(34, 34), Height = archBed, Cell = 0.34,
		Paint = { "Stones", "Soil", "Moss", "Soil" }, Relief = 1.5,
	} :: any, origin * CFrame.new(0, 0, -4), parent)
	local function ground(x: number, z: number): Vector3
		return Vector3.new(x, (bed.At(x, z + 4)), z)
	end
	local archAt = CFrame.new(0, 0, -3.5)
	local hang, back = Arch.Build(origin * archAt, parent)
	local plants = Nature.Bed(parent, origin, "SeaPlants")
	for index, place in hang do
		Nature.Put(plants, "Ivy", index, archAt * CFrame.new(place) * CFrame.Angles(0, Chance(index, 1, 5) * 6.28, 0), 0.9)
	end
	for index, place in back do
		local kind = if index % 3 == 0 then "Weed" elseif index % 3 == 1 then "Grass" else "Fern"
		local scale = if kind == "Fern" then 0.45 elseif kind == "Grass" then 1.5 else 0.6
		Nature.Put(plants, kind, index, archAt * CFrame.new(place) * CFrame.Angles(0, index * 1.9, 0), scale)
	end
	-- Weed on top of the arch and grass at its feet.
	local stems: { Weeds.Place } = {}
	-- Where the eye of shot 14 passes and where Tuft does. A stem that stood in the eye's way would hang a leaf on the
	-- lens, one in Tuft's way would go through the fur.
	local passes: { Vector3 } = {}
	local scene = sceneOf(14)
	for index = 0, 16 do
		local seconds = index / 4
		table.insert(passes, origin:PointToObjectSpace((Director.Eye(scene, seconds)).Position))
		table.insert(passes, (Actor.Feet(scene.Score, seconds) :: CFrame).Position)
	end
	local function stem(x: number, z: number, scale: number)
		for _, place in passes do
			if (x - place.X) ^ 2 + (z - place.Z) ^ 2 < 0.8 then
				return
			end
		end
		table.insert(stems, { At = ground(x, z) - Vector3.yAxis * 0.05, Scale = scale })
	end
	-- Near the eye: right low, left low. Then beside the way, then behind the arch.
	for _, one in {
		{ 2.6, 4, 0.8 }, { 3.1, 3.3, 1 }, { 2.3, 3.1, 0.55 }, { -1.5, 3.9, 0.55 }, { -2.3, 3.1, 0.9 }, { -3.1, 2.2, 1.1 }, { 2.7, 1.7, 1 },
		{ 3.6, 0.9, 1.2 }, { -3.7, 0.4, 0.8 }, { -3.8, -1.2, 1.2 }, { 2.1, -0.4, 0.7 }, { 2.9, -1.6, 1.25 }, { 1.7, -5, 1.3 }, { -2.2, -5.6, 1.2 },
	} do
		stem(one[1], one[2], one[3])
	end
	for index = 1, 26 do
		local side = if index % 2 == 0 then 1 else -1
		stem(side * (2.6 + 8 * Chance(index, 1, 6)), 1 - 17 * Chance(index, 2, 6), 0.8 + 0.7 * Chance(index, 3, 6))
	end
	Weeds.Plant(parent, origin, stems)
	for index = 1, 260 do
		local x, z = (Chance(index, 4, 6) - 0.5) * 18, 6 - 20 * Chance(index, 5, 6)
		local kind = if index % 5 == 0 then "Weed" elseif index % 6 == 0 then "Clover" else "Grass"
		local scale = if kind == "Grass" then 1.5 elseif kind == "Weed" then 0.7 else 1.6
		Nature.Put(plants, kind, index, CFrame.new(ground(x, z)) * CFrame.Angles(0, Chance(index, 6, 6) * 6.28, 0), scale)
	end
	Nature.Flush(plants)
	for index = 1, 34 do
		local x, z = (Chance(index, 7, 6) - 0.5) * 20, 5 - 20 * Chance(index, 8, 6)
		Nature.Rock(if index % 3 == 0 then "Mossy" else "River", index, 0.35 + 1.5 * Chance(index, 9, 6) ^ 2, origin * CFrame.new(ground(x, z)), parent)
	end
	archDrift = {
		Drift.Bubbles("ArchBubbles", 1, {
			Vector3.new(-0.6, 0.3, -2.6), Vector3.new(2.6, 0.4, -3.6), Vector3.new(-4.4, 0.6, -3.4),
		}, 13, 8, origin, parent),
		Drift.Motes("ArchMotes", 2, 420, Vector3.new(-5, 0.2, -7), Vector3.new(5, 5.5, 7), origin, parent),
	}
end

local function buildClose(parent: Instance)
	local here = CFrame.new(CLOSE)
	local bed = Nature.Ground({
		Name = "SeaBedClose", Size = Vector2.new(30, 30), Height = closeBed, Cell = 0.34,
		Paint = { "Stones", "Soil", "Moss", "Soil" }, Relief = 1.5,
	} :: any, origin * here * CFrame.new(0, 0, -6), parent)
	local function ground(x: number, z: number): Vector3
		return Vector3.new(x, (bed.At(x, z + 6)), z)
	end
	local plants = Nature.Bed(parent, origin * here, "SeaPlantsClose")
	local stems: { Weeds.Place } = {}
	local function stem(x: number, z: number, scale: number)
		table.insert(stems, { At = ground(x, z) + CLOSE - Vector3.yAxis * 0.05, Scale = scale })
	end
	for index = 1, 34 do
		local x, z = (Chance(index, 1, 8) - 0.5) * 15, -1.4 - 10 * Chance(index, 2, 8)
		if math.abs(x) > 0.9 then
			stem(x, z, 1 + 0.8 * Chance(index, 3, 8))
		end
	end
	-- Where the eye looks down past Tuft: a stand at the left, a lower one at the right.
	for _, one in {
		{ -1.7, -1.5, 1.15 }, { -2.3, -1.9, 1.4 }, { -2.9, -2.4, 1.6 }, { -2.1, -2.9, 1.5 }, { -3.4, -1.7, 1.3 }, { -1.5, -0.5, 0.8 },
		{ 1.5, -0.4, 0.75 }, { 1.95, -0.8, 0.95 }, { 2.4, -1.3, 1.1 }, { 1.7, -1.6, 0.9 },
	} do
		stem(one[1], one[2], one[3])
	end
	Weeds.Plant(parent, origin, stems)
	for index = 1, 240 do
		local x, z = (Chance(index, 4, 8) - 0.5) * 14, 1 - 11 * Chance(index, 5, 8)
		local kind = if index % 4 == 0 then "Weed" elseif index % 6 == 0 then "Clover" else "Grass"
		local scale = if kind == "Grass" then 1.7 elseif kind == "Weed" then 1 else 1.8
		Nature.Put(plants, kind, index, CFrame.new(ground(x, z)) * CFrame.Angles(0, Chance(index, 6, 8) * 6.28, 0), scale)
	end
	Nature.Flush(plants)
	for index = 1, 26 do
		local x, z = (Chance(index, 7, 8) - 0.5) * 15, -0.6 - 11 * Chance(index, 8, 8)
		Nature.Rock(if index % 3 == 0 then "River" else "Mossy", index + 40, 0.5 + 2 * Chance(index, 9, 8) ^ 2, origin * here * CFrame.new(ground(x, z)), parent)
	end
	-- No string between the eye and Tuft: a ring of light on the face looks drawn there.
	closeDrift = {
		Drift.Bubbles("CloseBubbles", 5, {
			CLOSE + Vector3.new(0.95, 0.4, -0.3), CLOSE + Vector3.new(-0.9, 0.4, -0.7), CLOSE + Vector3.new(1.3, 0.4, -1.2),
			CLOSE + Vector3.new(-1.7, 0.4, -2.2), CLOSE + Vector3.new(1.3, 0.4, 0.6), CLOSE + Vector3.new(-1.6, 0.4, 0.5),
		}, 15, 7, origin, parent),
		Drift.Motes("CloseMotes", 6, 420, CLOSE + Vector3.new(-3.5, 1, -5), CLOSE + Vector3.new(3.5, 5.5, 2.4), origin, parent),
	}
	table.insert(swimmers, { Fish = Fish.New("Orange", 0.3, 1, parent), Path = leader })
	for index, one in { { "Striped", 0.19, SECOND }, { "Striped", 0.21, THIRD } } do
		local stops = one[3] :: { Stop }
		table.insert(swimmers, {
			Fish = Fish.New(one[1] :: string, one[2] :: number, index + 30, parent),
			Path = function(seconds: number)
				return CLOSE + along(stops, seconds) + Vector3.new(0, 0.03 * math.sin(seconds * 1.6 + index * 2), 0.03 * math.cos(seconds * 1.3 + index))
			end,
		})
	end
	-- Behind Tuft and not before: they must not cross the face, and further back there is room above the horns.
	local school = {
		{ "Orange", 0.27, Vector3.new(-0.3, -0.1, -1), 0.25 },
		{ "Striped", 0.2, Vector3.new(0.3, -0.7, -1.9), 0 },
		{ "Striped", 0.23, Vector3.new(-0.62, -0.02, -0.75), 0.35 },
		{ "Striped", 0.15, Vector3.new(-0.55, -0.35, -2.3), 0.5 },
		{ "Orange", 0.32, Vector3.new(-1.3, -0.62, -1.7), 0.6 },
		{ "Striped", 0.21, Vector3.new(-1, -0.35, -1.35), 1 },
		{ "Orange", 0.17, Vector3.new(-0.2, -0.75, -2.9), 0.3 },
		{ "Striped", 0.17, Vector3.new(-1.7, -0.6, -2.6), 0.9 },
	}
	for index: number, one in school do
		local kind, size, off, late = one[1] :: string, one[2] :: number, one[3] :: Vector3, one[4] :: number
		table.insert(swimmers, {
			Fish = Fish.New(kind, size, index + 1, parent),
			Path = function(seconds: number)
				local t = seconds - late
				return passing(t) + off + Vector3.new(
					0.1 * math.sin(t * (0.9 + 0.13 * index) + index * 2.3),
					0.07 * math.sin(t * (1.1 + 0.17 * index) + index * 4.1),
					0.12 * math.cos(t * (0.8 + 0.11 * index) + index * 1.7)
				)
			end,
		})
	end
	for index = 1, 7 do
		local at = CLOSE + Vector3.new(-1.2 + 0.75 * index, 2.5 + 0.8 * Chance(index, 1, 12), -3.2 - 1.4 * Chance(index, 2, 12))
		table.insert(swimmers, {
			Fish = Fish.New(if index % 3 == 0 then "Orange" else "Striped", 0.13 + 0.14 * Chance(index, 3, 12), index + 20, parent),
			Path = function(seconds: number)
				return at + Vector3.new(-0.32 * seconds, 0.05 * math.sin(seconds + index), 0.1 * math.sin(seconds * 0.6 + index))
			end,
		})
	end
end

local function build(parent: Instance, at: CFrame)
	origin = at
	water = Water.new()
	buildArch(parent)
	buildClose(parent)
	-- Off Tuft's feet all the way of shot 14 and a little before it; one in five each from the mouth, the paws and
	-- the fur. Tuft swims on under what has left it, so breath on the side of the eye (-X) would lie over the face: it goes up
	-- on the far side, and what is to be seen before the body starts behind the head.
	local score = sceneOf(14).Score
	wake = Drift.Trail("Wake", 9, 260, -1.3, 3.95, function(seconds, index)
		local side = if math.floor(seconds / 0.375) % 2 == 0 then 0.09 else -0.09
		local from = if index % 5 == 0 then Vector3.new(0.3, 0.42, -0.62) elseif index % 5 == 1 then Vector3.new(-0.32, 0.12, -0.3) elseif index % 5 == 2 then Vector3.new(-0.34, 0.5, 0) else Vector3.new(side, 0.2, 0.26)
		return (Actor.Feet(score, seconds) :: CFrame):PointToWorldSpace(from)
	end, origin, parent)
end

local function step(shot: number, seconds: number)
	local eye = origin:ToObjectSpace((Director.Eye(sceneOf(shot), seconds)))
	if shot == 14 then
		water.Step(eye, seconds, Rect.new(0.15, 3, 2, 1), Rect.new(0, -0.28, 0, 0))
		for _, cloud in archDrift do
			Drift.Step(cloud, seconds + 20)
		end
		if wake ~= nil then
			Drift.Step(wake, seconds)
		end
		return
	end
	water.Step(eye, seconds + 30, Rect.new(0.5, 2.6, 1.2, 1), Rect.new(1, 0.5, 0, 0))
	for _, cloud in closeDrift do
		Drift.Step(cloud, seconds + 20)
	end
	for _, one in swimmers do
		local place = one.Path(seconds)
		local way = one.Path(seconds + 0.05) - place
		Fish.Place(one.Fish, origin * CFrame.lookAlong(place, way.Unit), seconds)
	end
	-- The eyes keep to the fish, and then go to us without a jerk.
	local turn = math.clamp((seconds - 2.5) / 0.6, 0, 1)
	turn = turn * turn * (3 - 2 * turn)
	local gaze = leader(seconds):Lerp(eye.Position, turn)
	watching.LookAt = gaze
	waving.LookAt = gaze
end

module = { Name = "Undersea", Build = build, Shots = shots, Step = step } :: Types.SetModule
return module
