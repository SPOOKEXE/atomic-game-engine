--!strict
-- Shot 8: a stream between mossy boulders that runs out of the redwoods to the evening sea. Tuft wades
-- into the light, stops to throw a handful of water at the sun, shakes itself, and turns round to laugh with us.

local Nature = require(script.Parent.Parent.TuftNature)
local Acts = require(script.Parent.Acts)
local Kit = require(script.Parent.Kit)
local Crown = require(script.Parent.Crown)
local Evening = require(script.Parent.Evening)
local Foam = require(script.Parent.Foam)
local Looks = require(script.Parent.Looks)
local Spray = require(script.Parent.Spray)
local Swell = require(script.Parent.Swell)
local Actor = require(script.Parent.Parent.TuftShow.Actor)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Stream = {}

local SECONDS = 4
-- Tuft wades from one place to the other, and stands there from this second on.
local FROM, STOP = 1.2, -0.85
local STOPS = 1.7
-- The wood ends here, high over the sea.
local EDGE = -16
local SEA = -28

local function middleOf(z: number): number
	return 0.18 * math.sin(z * 0.6) + 1.1 * Kit.Smooth(-7, -13, z)
end

local function height(x: number, z: number): number
	local away = math.abs(x - middleOf(z))
	local half = 1.05 + 0.18 * math.noise(z * 0.5, 2.5, if x > 0 then 1.5 else 8.5)
	local bed = -0.29 + 0.05 * math.noise(x * 1.4, 3.5, z * 1.4)
	-- The banks sink towards the edge, so that the sea shows over them.
	local far = Kit.Smooth(-6, -14, z)
	local bank = 0.55 - 0.3 * far + 0.05 * away + 0.35 * (1 - 0.7 * far) * math.noise(x * 0.22, 6.5, z * 0.22) + 0.06 * math.noise(x * 0.9, 9.5, z * 0.9)
	local y = Kit.Mix(bed, bank, Kit.Smooth(half * 0.72, half + 0.55, away))
	return y - 0.35 * math.max(EDGE - z, 0) ^ 1.7
end

local TREES: { Kit.Tree } = {
	{ X = -5.6, Z = -7.6, Radius = 0.85, Seed = 1, Boughs = 6, Ivy = 26 },
	{ X = -3.8, Z = -8.6, Radius = 0.8, Seed = 2, Boughs = 8, Ivy = 26 },
	{ X = 0.35, Z = -14, Radius = 0.72, Seed = 3, Boughs = 8, Ivy = 26 },
	{ X = 4.9, Z = -7.4, Radius = 1.2, Seed = 4, Boughs = 6, Tangle = 1.6, Ivy = 26 },
	{ X = 7.4, Z = -4.6, Radius = 1.0, Seed = 5, Boughs = 5, Ivy = 26 },
	{ X = 2.2, Z = -15.2, Radius = 0.35, Seed = 6, Boughs = 4 },
	{ X = 4.1, Z = -14.6, Radius = 0.42, Seed = 8, Boughs = 4 },
}
Stream.At = Vector3.zero

-- More ferns than the floor of the wood has, close behind the boulders.
local FERNS = { { Kind = "Fern", Density = 2.6, Drift = 5, Share = 0.85, Follow = 0.3, Scale = 1.15 } }

-- No Waterline on the boulders, nor on the banks: the wet band it paints is smooth as a mirror, and on this relief,
-- this near the lens and against the low sun, it breaks into single white pixels. The river darkens its shore itself.
local MOSSY: Nature.Look = { Skin = "Stone", Metres = 1.6, Moss = 1, Rough = 1 }
-- Boulders of the banks: place, size, and how far they are sunk or raised.
type Boulder = { X: number, Z: number, Size: number, Seed: number, Up: number }
local BOULDERS: { Boulder } = {
	{ X = -2.05, Z = 2, Size = 1.6, Seed = 1, Up = -0.2 },
	{ X = 1.95, Z = 1.6, Size = 1.75, Seed = 2, Up = -0.25 },
	{ X = 1.6, Z = 3.6, Size = 0.8, Seed = 3, Up = -0.15 },
	{ X = -1.7, Z = 0, Size = 1.3, Seed = 4, Up = 0 },
	{ X = 1.6, Z = -0.7, Size = 1.35, Seed = 5, Up = -0.25 },
	{ X = -1.5, Z = -2, Size = 1.35, Seed = 6, Up = 0 },
	{ X = 1.55, Z = -2.9, Size = 1.4, Seed = 7, Up = -0.15 },
	{ X = -1.5, Z = -4, Size = 1.1, Seed = 8, Up = -0.15 },
	{ X = -1.3, Z = -5.6, Size = 1.2, Seed = 9, Up = -0.1 },
	{ X = 1.75, Z = -5, Size = 1.3, Seed = 10, Up = -0.1 },
	{ X = 1.7, Z = -7, Size = 1.1, Seed = 11, Up = -0.1 },
	{ X = -0.9, Z = -8.6, Size = 1.5, Seed = 12, Up = -0.1 },
	{ X = -0.5, Z = -11.3, Size = 1.8, Seed = 13, Up = 0 },
	{ X = 2.6, Z = -9.4, Size = 1.4, Seed = 14, Up = 0 },
}

local streaks: MeshPart? = nil
local wade: Foam.Wade? = nil
local spray: Spray.Spray? = nil
local crown: Crown.Crown? = nil
local swell: Swell.Swell? = nil

function Stream.Step(seconds: number)
	Evening.Step(seconds)
	if wade ~= nil then
		wade.Step(seconds)
	end
	if spray ~= nil then
		spray.Step(seconds)
	end
	if crown ~= nil then
		crown.Step(seconds)
	end
	if swell ~= nil then
		swell.Step(seconds)
	end
	if streaks ~= nil then
		Foam.Run(streaks, seconds, 1)
	end
end

function Stream.Build(parent: Instance, frame: CFrame): Types.Shot
	local land = Kit.Land(parent, frame, {
		Name = "Banks",
		Middle = Vector2.new(0, -8),
		Size = Vector2.new(40, 36),
		Cell = 0.2,
		Height = height,
		Trees = TREES,
		Paint = { "Moss", "Soil", "Twigs", "Stones" },
		Weights = function(x: number, z: number): (number, number, number)
			local dry = Kit.Smooth(0.02, 0.2, height(x, z))
			local moss = Kit.Smooth(-0.35, 0, math.noise(x * 0.3, 3.7, z * 0.3) + 0.4 * math.noise(x * 0.8, 9.1, z * 0.8))
			-- Between the boulders all is moss: bare soil is black against the low sun.
			moss = math.max(moss, 1 - Kit.Smooth(2.4, 3.6, math.abs(x - middleOf(z))))
			return dry * moss, dry * (1 - moss), 0
		end,
	})
	Kit.Trunks(land, TREES)
	local water = Kit.River(land, "Stream", {
		{ X = middleOf(10), Y = 0.03, Z = 10, Width = 3.4, Depth = 0.45, Speed = 0.7 },
		{ X = middleOf(4), Y = 0.02, Z = 4, Width = 3.4, Depth = 0.45, Speed = 0.8 },
		{ X = middleOf(-1), Y = 0.01, Z = -1, Width = 3.4, Depth = 0.45, Speed = 0.9 },
		{ X = middleOf(-6), Y = 0, Z = -6, Width = 3.4, Depth = 0.45, Speed = 1 },
		{ X = middleOf(-10), Y = -0.02, Z = -10, Width = 3.4, Depth = 0.4, Speed = 1.4 },
		{ X = middleOf(-15), Y = -0.1, Z = -15, Width = 3.4, Depth = 0.3, Speed = 2 },
		{ X = middleOf(-17), Y = -1.4, Z = -17, Width = 3.4, Depth = 0.3, Speed = 3 },
	})
	water.Parent = parent
	-- Lilies stand on the boulders, where the sun behind them lights the leaves.
	local lilies: { Kit.Sprig } = {}
	local wet: { Foam.Stone } = {}
	for index, one in BOULDERS do
		local stone = Kit.Stone(land, "Mossy", one.Seed, one.X, one.Z, one.Size, 0.12 + one.Up - 0.25 * Kit.Smooth(-6, -14, one.Z), MOSSY)
		local top = frame:PointToObjectSpace(stone.Position).Y + stone.Size.Y * 0.44
		local side = if one.X < middleOf(one.Z) then -1 else 1
		-- The first stands beside the place where the lens ends: a lily there would hang before the sun.
		for sprig = 1, if index == 1 then 0 else 2 + index % 2 do
			local angle = sprig * 2.1 + index
			table.insert(lilies, {
				Kind = "Lily",
				X = one.X + side * one.Size * 0.1 + math.cos(angle) * one.Size * 0.2,
				Z = one.Z + math.sin(angle) * one.Size * 0.2,
				Up = top - 0.05,
				-- The far ones stay under the line of the sea.
				Scale = (0.68 + 0.25 * (index * 0.37 % 1)) * (1 - 0.5 * Kit.Smooth(-4, -11, one.Z)),
				Seed = index * 13 + sprig,
			})
		end
		table.insert(lilies, {
			Kind = if index % 3 == 0 then "Grass" else "Clover",
			X = one.X + side * one.Size * 0.28,
			Z = one.Z + one.Size * 0.15,
			Up = top - 0.12,
			Scale = 1.1,
		})
		-- The two at the right beside the lens stand on the bank, where foam would lie on dry stones.
		if index ~= 2 and index ~= 3 then
			table.insert(wet, {
				At = Vector3.new(one.X - side * one.Size * 0.42, 0.045, one.Z - one.Size * 0.2),
				Width = 0.4,
				Way = Vector3.new(0, 0, -1),
				Reach = 1.1,
				Strength = 0.7,
			})
		end
	end
	-- Ferns hang over the bare wet bank that the lens comes down to, away from the first boulder: a frond that went into
	-- it would come out higher up.
	for index, z in { 2.1, 1.7, 1.2, 0.7, 0.25 } do
		table.insert(lilies, { Kind = "Fern", X = (if index < 3 then -0.98 else -1.22) - 0.1 * (index % 2), Z = z, Up = 0.12, Scale = (if index < 3 then 0.68 else 0.8) + 0.12 * (index % 3), Lean = Vector2.new(0, -0.65) })
	end
	Kit.Set(land, "Lilies", lilies)
	streaks = Foam.Behind("Streaks", wet, frame, parent)
	local trunks = Kit.ClearOf(TREES)
	-- Nothing grows so near to where the lens ends that one leaf fills the picture.
	local function clear(x: number, z: number): number
		-- Nor in the first boulder, through whose side the fronds would show.
		local inside = (x + 2.05) ^ 2 + (z - 2) ^ 2 < 1.7 ^ 2
		return if inside or (x + 0.35) ^ 2 + (z - 0.7) ^ 2 < 2.4 ^ 2 then 0 else trunks(x, z)
	end
	local focus = { Vector2.new(0, 3), Vector2.new(0, -2), Vector2.new(0, -7) }
	Kit.Floor(land, 8, { Middle = Vector2.new(0, -5), Size = Vector2.new(22, 24) }, function(x: number, z: number): number
		return if land.Y(x, z) < 0.12 then 0 else clear(x, z) * Kit.Smooth(1.35, 1.85, math.abs(x - middleOf(z)))
	end, focus)
	-- Ferns keep behind the boulders, which stand free over the water.
	Kit.Grow(land, FERNS, 18, function(x: number, z: number): number
		return clear(x, z) * Kit.Smooth(2.3, 3.1, math.abs(x - middleOf(z)))
	end, focus, 10, { Middle = Vector2.new(0, -5), Size = Vector2.new(16, 24) })
	-- The sun and the sea stand in a wide gap to the left of the middle trunk; to the right leaves close it.
	local function open(x: number, z: number): boolean
		if z > -14 then
			return math.abs(x) > 8
		end
		return x < -6 - (-14 - z) * 0.45 or x > 3.4 + (-14 - z) * 0.3
	end
	local function floor(x: number, z: number): number
		return math.max(height(x, math.max(z, -21)), -9)
	end
	Kit.Forest(land, 8, Vector2.new(-24, -15), Vector2.new(24, 0), 3.6, 16, open, floor)
	Kit.Backdrop(land, 8, Vector2.new(0, 5), open, floor)
	local sea = Instance.new("WaterBody")
	sea.Name = "Sea"
	sea.Shape = Enum.WaterShape.Ocean
	sea.Position = frame:PointToWorldSpace(Vector3.new(0, SEA, 0))
	sea.Size = Vector3.new(1, 60, 1)
	-- Darker than the evening sky, so that the horizon is a line, and rough: a smooth sea throws the low sun back
	-- many times brighter than white.
	sea.Color = Color3.fromRGB(30, 36, 42)
	sea.Roughness = 0.6
	sea.Parent = parent
	local look = Looks.WoodsGold
	Evening.Build(look.Sun, (look.Fog :: any).Color, 8)

	local function way(from: number, to: number): { CFrame }
		local feet: { CFrame } = {}
		for step = 0, 4 do
			local z = Kit.Mix(from, to, step / 4)
			feet[step + 1] = CFrame.new(land.Point(middleOf(z), z))
		end
		return feet
	end
	local scoop = Acts.Scoop
	local stands = land.Point(middleOf(STOP), STOP)
	-- Two steps to the left and a little back, up to so much of the turn.
	local function turned(part: number): CFrame
		return CFrame.new(stands + Vector3.new(-0.05, 0, 0.06) * part) * CFrame.Angles(0, math.rad(scoop.Turn) * part, 0)
	end
	local turns, faces = STOPS + scoop.Turns, STOPS + scoop.Turned
	local shot: Types.Shot = {
		Id = 8, Seconds = SECONDS, Look = "WoodsGold", Follow = 0.8, Wear = { "Backpack" },
		-- The eye sinks from over Tuft's head to just over the water and slides to the left, until the sun stands free
		-- beside the head and the drops fly up in front of it.
		Keys = {
			{ At = 0, Eye = Vector3.new(0.5, 1.7, 5.4), Aim = Vector3.new(0.1, 0.25, -3), Fov = 45, Focus = 4.3 },
			{ At = 0.52, Eye = Vector3.new(-0.02, 0.52, 4.75), Aim = Vector3.new(-0.02, 0.86, -3), Fov = 45, Focus = 3.8 },
			{ At = 1, Eye = Vector3.new(-0.12, 0.44, 3.75), Aim = Vector3.new(-0.05, 0.92, -3.7), Fov = 45, Focus = 2.9 },
		},
		Cues = {
			{ At = 0, Clip = "Wade", Seconds = STOPS, EaseOut = 0.35, Path = way(FROM, STOP) },
			{ At = STOPS, Clip = "WoodsScoop", Speed = 1, Seconds = scoop.Turns, Path = { turned(0) } },
			{
				At = turns, Clip = "WoodsScoop", Speed = 1, Seconds = scoop.Turned - scoop.Turns, EaseIn = 0.12, EaseOut = 0.16,
				Path = { turned(0), turned(1 / 3), turned(2 / 3), turned(1) }, Face = "Happy",
			},
			{ At = faces, Clip = "WoodsScoop", Speed = 1, Seconds = SECONDS - faces, Path = { turned(1) }, Face = "Joy", LookAt = "Camera" },
		},
	}
	-- The water follows the same cues as Tuft.
	local score = Actor.Read(shot, CFrame.identity)
	local function wades(seconds: number): Vector3
		local feet = Actor.Feet(score, seconds) :: CFrame
		return Vector3.new(feet.X, 0.05, feet.Z)
	end
	wade = Foam.Wade(function(seconds: number): CFrame
		return CFrame.new(wades(seconds))
	end, frame, parent)
	local breaks = STOPS + scoop.Throws - 0.02
	crown = Crown.Build(Vector3.new(stands.X, 0.01, stands.Z), breaks, frame, parent)
	swell = Swell.Build(Vector3.new(stands.X, 0.03, stands.Z), breaks, frame, parent)
	spray = Spray.Build(stands, 0.02, STOPS, wades, SECONDS, frame, parent)
	return shot
end

return Stream :: Kit.Place
