--!strict
-- Shot 10: a dark river between redwoods. Tuft hops out on mossy stones between which white water runs down, turns
-- round in the last hop and beams.

local Acts = require(script.Parent.Acts)
local Kit = require(script.Parent.Kit)
local Foam = require(script.Parent.Foam)
local Types = require(script.Parent.Parent.TuftShow.Types)

local River = {}

local SECONDS = 4
local HOP = Acts.Cross.Long
-- Stones after the first. The row goes on to the other bank, further than Tuft gets.
local HOPS = 6
-- The stones: the first is where the run ends. They go a little to the left on the way over.
local FIRST = Vector2.new(0.55, -2.6)
local WAY = Vector2.new(-0.16, -1).Unit
local TOP = 0.24

local function stoneAt(index: number): Vector2
	return FIRST + WAY * HOP * index
end

-- The river comes from the left behind the great trunk and leaves to the right.
local MIDDLE = -5.75
local function middleOf(x: number): number
	return MIDDLE - 0.035 * x + 0.006 * x * x * (if x > 0 then -0.6 else -1)
end
local function halfOf(x: number): number
	return 3.05 + 0.35 * math.noise(x * 0.3, 4.5) + 0.05 * math.abs(x)
end

-- The path on the far side.
local function pathOf(z: number): number
	local last = stoneAt(HOPS)
	local on = last.Y - z
	return last.X - 0.12 * on - 0.02 * math.max(on - 5, 0) ^ 1.6 + 0.35 * math.sin(on * 0.35)
end

local function height(x: number, z: number): number
	local off = z - middleOf(x)
	local away = math.abs(off)
	local half = halfOf(x)
	local bed = -0.55 + 0.1 * math.noise(x * 0.8, 3.5, z * 0.8)
	local out = math.max(away - half, 0)
	local bank = 0.42 + (if off > 0 then 0.03 else 0.13) * out
		+ math.min(out / 3, 1) * (0.5 * math.noise(x * 0.17, 6.5, z * 0.17) + 0.1 * math.noise(x * 0.7, 9.5, z * 0.7))
	return Kit.Mix(bed, bank, Kit.Smooth(half * 0.8, half + 0.7, away))
end

-- Where the sun stands, as in the look: over the river, ahead to the left, so that
-- its light lies on the water towards us.
local SUN = -24
local TREES: { Kit.Tree } = {
	{ X = -2.9, Z = -1.3, Radius = 1.2, Seed = 1, Boughs = 7, Tangle = 1.6, Ivy = 10 },
	{ X = 4, Z = -2.1, Radius = 0.62, Seed = 2, Boughs = 5, Roots = 2.4 },
	{ X = 2.4, Z = -15, Radius = 0.7, Seed = 3 },
	{ X = 5, Z = -13.5, Radius = 0.75, Seed = 4 },
	{ X = -5.5, Z = -14, Radius = 0.8, Seed = 5, Boughs = false },
	{ X = 8.6, Z = -16, Radius = 0.9, Seed = 6 },
	{ X = -8.8, Z = -11, Radius = 0.95, Seed = 7, Boughs = false },
	{ X = 0.4, Z = -23, Radius = 0.7, Seed = 8 },
	{ X = -9.6, Z = -23.5, Radius = 0.8, Seed = 9, Boughs = false },
}
River.At = Vector3.new(300, 0, 0)

local NEAR: { Kit.Sprig } = {
	{ Kind = "Fern", X = 2.5, Z = 3.4, Scale = 1.15 },
	{ Kind = "Fern", X = 2.3, Z = 2, Scale = 1.3 },
	{ Kind = "Fern", X = 3.3, Z = 1.2, Scale = 1.4 },
	{ Kind = "Fern", X = 2.2, Z = 0.6, Scale = 1.1 },
	{ Kind = "Fern", X = 3, Z = -0.4, Scale = 1.25 },
	{ Kind = "Fern", X = 2.1, Z = -0.9, Scale = 1.05 },
	{ Kind = "Fern", X = -0.6, Z = 2.9, Scale = 1.05 },
	{ Kind = "Fern", X = -1.3, Z = 1.8, Scale = 1.2 },
	{ Kind = "Lupin", X = -0.75, Z = -0.7, Scale = 1.2 },
	{ Kind = "Lupin", X = -1, Z = -1.1, Scale = 1.05 },
	{ Kind = "Lupin", X = -0.55, Z = -1.2, Scale = 1.1 },
	{ Kind = "Lupin", X = -1.25, Z = -0.6, Scale = 1.3 },
}

-- X, Z and size of the stones that nobody steps on.
local SHORE: { Vector3 } = {
	Vector3.new(1.75, -8.3, 0.9), Vector3.new(2.7, -8.7, 1.1), Vector3.new(3.7, -8.6, 0.8), Vector3.new(1.2, -9, 0.6),
	Vector3.new(4.9, -8.9, 0.7), Vector3.new(-1.5, -3, 0.9), Vector3.new(-2.3, -3.5, 0.6), Vector3.new(1.7, -2.5, 0.7),
	Vector3.new(2.7, -2.7, 0.9), Vector3.new(-2.6, -9, 0.8), Vector3.new(-3.6, -8.8, 0.6), Vector3.new(6.4, -4.6, 0.9),
	Vector3.new(4.4, -5.6, 0.45), Vector3.new(-3.6, -5.6, 0.55),
}

-- The water stands higher before the row of stones than behind it.
local BENDS: { { X: number, Y: number, Depth: number, Speed: number } } = {
	{ X = -24, Y = 0.14, Depth = 0.7, Speed = 0.6 },
	{ X = -12, Y = 0.12, Depth = 0.7, Speed = 0.7 },
	{ X = -4, Y = 0.06, Depth = 0.6, Speed = 0.9 },
	{ X = -0.6, Y = 0.05, Depth = 0.5, Speed = 1.3 },
	{ X = 0.9, Y = -0.03, Depth = 0.5, Speed = 1.7 },
	{ X = 2.6, Y = -0.06, Depth = 0.5, Speed = 1.6 },
	{ X = 6, Y = -0.08, Depth = 0.6, Speed = 1.3 },
	{ X = 14, Y = -0.16, Depth = 0.7, Speed = 1 },
	{ X = 24, Y = -0.2, Depth = 0.7, Speed = 1 },
}
local function surfaceAt(x: number): number
	for index = 1, #BENDS - 1 do
		local a, b = BENDS[index], BENDS[index + 1]
		if x < b.X then
			return Kit.Mix(a.Y, b.Y, math.clamp((x - a.X) / (b.X - a.X), 0, 1))
		end
	end
	return BENDS[#BENDS].Y
end

local streaks: MeshPart? = nil

function River.Step(seconds: number)
	if streaks ~= nil then
		Foam.Run(streaks, seconds, 1.9)
	end
end

function River.Build(parent: Instance, frame: CFrame): Types.Shot
	local places: { Vector2 } = {}
	for z = -9.4, -43, -2.8 do
		table.insert(places, Vector2.new(pathOf(z), z))
	end
	local land = Kit.Land(parent, frame, {
		Name = "Shores",
		Middle = Vector2.new(0, -13),
		Size = Vector2.new(50, 50),
		Cell = 0.25,
		Height = height,
		Trees = TREES,
		Path = places,
		Paint = { "Moss", "Soil", "Path", "Stones" },
		-- Trodden earth where Tuft comes to the water, moss and litter elsewhere.
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			local trodden = (1 - Kit.Smooth(0.35, 1.5, math.abs(x - 0.8 - 0.1 * z) + 0.5 * math.noise(x, z, 2.5))) * Kit.Smooth(-3, -1.8, z)
			local drift = math.noise(x * 0.16, 3.7, z * 0.16) + 0.45 * math.noise(x * 0.5, 9.1, z * 0.5)
			local moss = Kit.Smooth(-0.3, 0.15, drift) * (1 - 0.4 * slope) * (1 - trodden)
			local dry = Kit.Smooth(-0.02, 0.22, height(x, z))
			return moss * dry, math.max(1 - moss - trodden, 0) * dry, trodden * dry
		end,
		Width = 1.4,
		Depth = 0.1,
		Waterline = 0.06,
	})
	Kit.Trunks(land, TREES)
	local bends: { Kit.Bend } = {}
	for _, bend in BENDS do
		table.insert(bends, {
			X = bend.X,
			Y = bend.Y,
			Z = middleOf(bend.X),
			Width = 2 * halfOf(bend.X) + 1.8,
			Depth = bend.Depth,
			Speed = bend.Speed,
		})
	end
	Kit.River(land, "River", bends).Parent = parent

	local wakes: { Foam.Stone } = {}
	local function island(seed: number, x: number, z: number, size: number, top: number, moss: number)
		Kit.Island(land, seed, x, z, size, top + 0.62, top, moss)
		table.insert(wakes, {
			At = Vector3.new(x + size * 0.32, surfaceAt(x) + 0.03, z),
			Width = size,
			Way = Vector3.new(1, 0, 0.05),
			Reach = 1.6 + size,
			Strength = 0.95,
		})
	end
	for index = 0, HOPS do
		local at = stoneAt(index)
		island(11 + index, at.X, at.Y, 0.82 + 0.16 * (index * 0.618 % 1), TOP, 0.8)
	end
	-- What pours through between two stones is whiter and runs further.
	for index = 0, HOPS - 1 do
		local at = (stoneAt(index) + stoneAt(index + 1)) / 2
		table.insert(wakes, {
			At = Vector3.new(at.X + 0.1, surfaceAt(at.X + 0.6) + 0.03, at.Y),
			Width = 0.42,
			Way = Vector3.new(1, 0, 0.12 - 0.24 * (index * 0.618 % 1)),
			Reach = 2.6 + 1.2 * (index * 0.37 % 1),
			Strength = 1.25,
		})
	end
	-- Stones beside the row and along both shores.
	for index, one in SHORE do
		island(30 + index, one.X, one.Y, one.Z, 0.05 + one.Z * 0.28, 0.75)
	end
	streaks = Foam.Behind("Streaks", wakes, frame, parent)
	local focus = { Vector2.new(0.8, 4), Vector2.new(0.6, 0), Vector2.new(0, -9), Vector2.new(-0.8, -13) }
	local clear = Kit.ClearOf(TREES)
	Kit.Floor(land, 10, { Middle = Vector2.new(0, -9.5), Size = Vector2.new(24, 29) }, function(x: number, z: number): number
		if land.Y(x, z) < 0.16 or (math.abs(x - 0.8) < 0.7 and z > -2.6 and z < 4) then
			return 0
		end
		return clear(x, z)
	end, focus)
	Kit.Set(land, "Near", NEAR)
	-- Wider than the row of stones by the crowns of the far trees, so that Tuft hops in the sun.
	local lane = Kit.Lane(SUN, Vector2.new(2.4, 5.5), Vector2.new(-1.7, -19.5), 75)
	Kit.Backdrop(land, 10, Vector2.new(1, 4), function(x: number, z: number): boolean
		return not lane(x, z) and math.abs(z - middleOf(x)) > 7 and math.abs(x - pathOf(math.max(z, -30))) > (if z > -20 then 9 else 4.5)
	end, function(x: number, z: number): number
		return height(math.clamp(x, -24, 24), math.max(z, -37)) + math.max(-37 - z, 0) * 0.13
	end)

	local start = Vector2.new(0.85, -0.2)
	local first = stoneAt(0)
	local function over(place: Vector2): CFrame
		return CFrame.new(place.X, TOP, place.Y)
	end
	local run = (start - first).Magnitude / 3.4
	local cross = Acts.Cross
	-- The hops go on evenly along the stones until the feet leave for the last one, in which Tuft turns.
	local leaves, lands = run + cross.Leaves, run + cross.Leaves + cross.Air
	local ahead = Vector3.new(WAY.X, 0, WAY.Y)
	local function turned(hops: number, part: number): CFrame
		local place = FIRST + WAY * cross.Long * hops
		return CFrame.lookAlong(Vector3.new(place.X, TOP, place.Y), ahead) * CFrame.Angles(0, math.rad(cross.Turn) * part, 0)
	end
	local off = cross.Hops + cross.Ahead
	-- From here on the head can reach round to the camera.
	local sees = 0.55
	local middle = turned(Kit.Mix(off, cross.Hops + 1, sees), sees)
	return {
		Id = 10, Seconds = SECONDS, Look = "WoodsRiver", Follow = 0.9, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = Vector3.new(1.45, 2.9, 4.3), Aim = Vector3.new(0.35, 0.35, -3.4), Fov = 47, Focus = 5 },
			{ At = 0.7, Eye = Vector3.new(0.92, 2.62, 3.81), Aim = Vector3.new(0.42, 0.385, -3.4), Fov = 45, Focus = 5 },
			-- While Tuft turns in the air the lens goes in and down to its face, and is slowing still at the cut.
			{ At = 0.9, Eye = Vector3.new(0.78, 2.02, 2.6), Aim = Vector3.new(0.58, 0.35, -3.4), Fov = 45, Focus = 3.7 },
			{ At = 1, Eye = Vector3.new(0.75, 1.88, 2.34), Aim = Vector3.new(0.62, 0.33, -3.4), Fov = 45, Focus = 3.4 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = run, Path = { CFrame.new(land.Point(start.X, start.Y)), CFrame.new(land.Point(0.72, -1.5)), over(first) } },
			{ At = run, Clip = "WoodsCross", Speed = 1, Seconds = cross.Leaves, Path = { over(first), over(FIRST + WAY * cross.Long * off) } },
			{ At = leaves, Clip = "WoodsCross", Speed = 1, Seconds = cross.Air * sees, Path = { turned(off, 0), middle }, Face = "Happy" },
			{
				At = leaves + cross.Air * sees, Clip = "WoodsCross", Speed = 1, Seconds = cross.Air * (1 - sees),
				Path = { middle, turned(cross.Hops + 1, 1) }, Face = "Joy", LookAt = "Camera",
			},
			{ At = lands, Clip = "WoodsCross", Speed = 1, Seconds = SECONDS - lands, Path = { turned(cross.Hops + 1, 1) }, Face = "Joy", LookAt = "Camera" },
		},
	}
end

return River :: Kit.Place
