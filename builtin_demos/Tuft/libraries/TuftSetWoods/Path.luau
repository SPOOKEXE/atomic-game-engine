--!strict
-- Shot 5: a dirt path that climbs through an old wood. A great trunk with its roots on the left, trunks and
-- ferns on both sides, and a bright gap where the path goes over the top.

local Clips = require(script.Parent.Parent.TuftCritter.Clips)
local Acts = require(script.Parent.Acts)
local Kit = require(script.Parent.Kit)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Path = {}

local SECONDS = 4
-- Where the run begins and ends, along Z.
local FROM, TO = 3, -10.2
-- Whole rounds of the run before the one that ends in a leap.
local ROUNDS = 4

-- The middle of the path. It winds a little and leaves to the left at the top.
local function middleOf(z: number): number
	return 0.5 * math.sin(-z * 0.17) - 0.0011 * z * z * (if z < 0 then 1 else 0)
end

-- How steep the hill is, and how far up it begins to level off.
local GRADE, CREST = 0.3, 24
local function climb(z: number): number
	local up = -z
	if up < CREST then
		return up * GRADE
	end
	local over = up - CREST
	return CREST * GRADE + GRADE * (over - over * over / 26) - 0.0006 * math.max(over - 13, 0) ^ 3
end

local function height(x: number, z: number): number
	local side = x - middleOf(z)
	local away = math.max(math.abs(side) - 1.2, 0)
	local bank = (if side < 0 then 0.2 else 0.13) * away ^ 1.12
	local rough = math.min(away / 2, 1)
	return climb(z)
		+ math.min(bank, 3)
		+ rough * (0.5 * math.noise(x * 0.16, 1.5, z * 0.16) + 0.12 * math.noise(x * 0.6, 4.5, z * 0.6))
		+ 0.025 * math.noise(x * 1.3, 7.5, z * 1.3)
end

-- Where the sun stands, as in the look. The trunks before it are bare, so that they throw long shadows and
-- not a roof of shade.
local SUN = 32
local TREES: { Kit.Tree } = {
	{ X = -3.75, Z = -1.1, Radius = 1.3, Seed = 1, Boughs = 6, Tangle = 1.5, Ivy = 10 },
	{ X = -7.6, Z = -9.5, Radius = 0.75, Seed = 2 },
	{ X = -5.2, Z = -14.5, Radius = 0.62, Seed = 3 },
	{ X = 5.4, Z = -8.8, Radius = 0.66, Seed = 5, Boughs = false },
	{ X = 9.2, Z = -5.4, Radius = 0.9, Seed = 4, Boughs = false },
	{ X = 6.6, Z = -15.5, Radius = 0.7, Seed = 6, Boughs = false },
	{ X = -9.5, Z = -18, Radius = 0.8, Seed = 7 },
	{ X = 10.5, Z = -19, Radius = 0.85, Seed = 8, Boughs = false },
	{ X = -5.6, Z = -23, Radius = 0.7, Seed = 9 },
	{ X = 4.6, Z = -23.5, Radius = 0.66, Seed = 10, Boughs = 16 },
	{ X = -8, Z = -30, Radius = 0.75, Seed = 11 },
	-- So far to the right that its crown leaves Tuft in the sun when the shot ends.
	{ X = 10, Z = -31, Radius = 0.7, Seed = 12, Boughs = 16 },
	-- These two stand over the top on both sides of the path, and their low crowns close the sky. The sun throws their
	-- shade to the left behind them.
	{ X = -4.4, Z = -28.5, Radius = 0.55, Seed = 13, Boughs = 4 },
	{ X = 1.6, Z = -30.5, Radius = 0.5, Seed = 14, Boughs = 5 },
}
Path.At = Vector3.new(-300, 0, 0)

-- Boughs that close the upper half of the picture. On the right they point away from Tuft's way, or their shade would
-- lie on it.
local CROWNS: { Kit.Crown } = {
	{ X = -3.75, Z = -1.1, Radius = 1.3, Seed = 1, Count = 6, Low = 3.3, High = 4.7, Way = 20, Fan = 45, Long = 1 },
	{ X = -5.2, Z = -14.5, Radius = 0.62, Seed = 3, Count = 12, Low = 3.4, High = 9, Way = 20, Fan = 60, Long = 1.3 },
	{ X = -5.6, Z = -23, Radius = 0.7, Seed = 9, Count = 10, Low = 3.5, High = 9, Way = 20, Fan = 60, Long = 1.3 },
	{ X = 4.6, Z = -23.5, Radius = 0.66, Seed = 10, Count = 14, Low = 3.5, High = 10, Way = 170, Fan = 80, Long = 1.2 },
	{ X = 5.4, Z = -8.8, Radius = 0.66, Seed = 5, Count = 9, Low = 3.2, High = 5.6, Way = 25, Fan = 55, Long = 1.1 },
	{ X = 6.6, Z = -15.5, Radius = 0.7, Seed = 6, Count = 10, Low = 3.2, High = 8, Way = 15, Fan = 50, Long = 1.2 },
}

-- Roots of the trees beside it that cross the path, between the places where Tuft sets a foot.
local ROOTS: { Kit.Root } = {
	{ Thick = 0.12, Way = { Vector2.new(-2.5, -0.3), Vector2.new(-1.3, 0.5), Vector2.new(-0.1, 0.85), Vector2.new(1.4, 1.2) } },
	{ Thick = 0.1, Way = { Vector2.new(-2.4, -1.7), Vector2.new(-1.1, -2.1), Vector2.new(0.3, -2), Vector2.new(1.7, -2.6) } },
	-- Tuft leaps over this one.
	{ Thick = 0.13, Way = { Vector2.new(-2.6, -2.2), Vector2.new(-1.3, -2.9), Vector2.new(-0.2, -3.2), Vector2.new(0.7, -3.9) } },
	{ Thick = 0.09, Way = { Vector2.new(4.7, -8.2), Vector2.new(2.7, -7.5), Vector2.new(0.9, -7.2), Vector2.new(-0.6, -7.05) } },
	{ Thick = 0.1, Way = { Vector2.new(-4.6, -14), Vector2.new(-2.4, -13), Vector2.new(-0.5, -13), Vector2.new(1.1, -13.7) } },
	{ Thick = 0.08, Way = { Vector2.new(-4.7, -14.9), Vector2.new(-2.3, -15.4), Vector2.new(-0.4, -15.2), Vector2.new(0.9, -15.8) } },
}

-- Many small stones, a few larger ones between them, and here and there a big one.
local TRODDEN = {
	{ Kind = "Pebbles", Density = 14, Drift = 1.5, Share = 0.7, On = { Path = 1, Moss = 0.05, Soil = 0.3 }, Follow = 1, Scale = 0.3 },
	{ Kind = "Pebbles", Density = 4, Drift = 1.2, Share = 0.45, On = { Path = 1, Moss = 0.05, Soil = 0.3 }, Follow = 1, Scale = 0.55 },
	{ Kind = "Pebbles", Density = 0.7, Drift = 2, Share = 0.4, On = { Path = 1, Moss = 0, Soil = 0.2 }, Follow = 1, Scale = 0.95 },
}

-- Covers a bare spot of soil at the right edge of the first picture.
local PATCH = Vector2.new(3.2, 2.4)
local COVER = {
	{ Kind = "Clover", Density = 13, Follow = 0.6 },
	{ Kind = "Grass", Density = 6, Follow = 0.3 },
	{ Kind = "Fern", Density = 1.6, Follow = 0.4 },
}

-- What stands so near that the camera brushes it.
local NEAR: { Kit.Sprig } = {
	{ Kind = "Fern", X = 1.75, Z = 4.6, Scale = 1.1 },
	{ Kind = "Fern", X = 2.3, Z = 2.4, Scale = 1.25 },
	{ Kind = "Fern", X = 2.9, Z = 0.4, Scale = 1.3 },
	{ Kind = "Fern", X = 2.35, Z = -1.6, Scale = 1.1 },
	{ Kind = "Fern", X = 3.4, Z = -2.4, Scale = 1.35 },
	{ Kind = "Fern", X = -1.95, Z = 5, Scale = 0.95 },
	{ Kind = "Lupin", X = 1.9, Z = 0.9, Scale = 1.2 },
	{ Kind = "Lupin", X = 2.1, Z = 0.5, Scale = 1 },
	{ Kind = "Lupin", X = -1.75, Z = -5.8, Scale = 1.2 },
	{ Kind = "Lupin", X = -2, Z = -6.3, Scale = 1.35 },
	{ Kind = "Lupin", X = -1.6, Z = -6.6, Scale = 1.1 },
	{ Kind = "Lupin", X = 1.75, Z = -5.2, Scale = 1.3 },
	{ Kind = "Lupin", X = 1.95, Z = -5.7, Scale = 1.1 },
	{ Kind = "Fern", X = -2.4, Z = -7.6, Scale = 1.2 },
	{ Kind = "Fern", X = -1.95, Z = -9.4, Scale = 1.1 },
	{ Kind = "Fern", X = 2.2, Z = -8.6, Scale = 1.2 },
	{ Kind = "Stick", X = 0.55, Z = 1.3, Scale = 2 },
	{ Kind = "Stick", X = 0.7, Z = -4.6, Scale = 1.8 },
	{ Kind = "Stick", X = -0.6, Z = -9, Scale = 1.8 },
}

function Path.Build(parent: Instance, frame: CFrame): Types.Shot
	local places: { Vector2 } = {}
	for z = 14, -46, -3 do
		table.insert(places, Vector2.new(middleOf(z), z))
	end
	local land = Kit.Land(parent, frame, {
		Name = "Hill",
		Middle = Vector2.new(0, -14),
		Size = Vector2.new(52, 60),
		Cell = 0.3,
		Height = height,
		Trees = TREES,
		Path = places,
		Width = 2.3,
		Depth = 0.12,
	})
	Kit.Trunks(land, TREES)
	Kit.Crowns(land, CROWNS)
	Kit.Roots(land, 5, ROOTS)

	local focus = {}
	for z = 6, -12, -3 do
		table.insert(focus, Vector2.new(middleOf(z), z))
	end
	local clear = Kit.ClearOf(TREES)
	Kit.Floor(land, 5, { Middle = Vector2.new(0, -10), Size = Vector2.new(26, 34) }, function(x: number, z: number): number
		-- Tuft's way stays free.
		return if math.abs(x - middleOf(z)) < 0.85 then 0 else clear(x, z)
	end, focus, { "Pebbles" })
	Kit.Grow(land, COVER, 7, function(x: number, z: number): number
		return 1 - Kit.Smooth(0.9, 1.5, (Vector2.new(x, z) - PATCH).Magnitude)
	end, focus, 9, { Middle = PATCH, Size = Vector2.new(3, 3) })
	Kit.Grow(land, TRODDEN, 6, function(): number
		return 1
	end, focus, 9, { Middle = Vector2.new(0, -9), Size = Vector2.new(4, 32) })
	Kit.Set(land, "Near", NEAR)
	-- The wood goes on to both sides, and over the top there is sky between a few far trees.
	-- The lane goes on past the end of the run by as much as the far crowns are wide, so that Tuft ends in the sun.
	local lane = Kit.Lane(SUN, Vector2.new(0, 3), Vector2.new(0, -26), 36)
	local function open(x: number, z: number): boolean
		if lane(x, z) then
			return false
		end
		local away = math.abs(x - middleOf(math.max(z, -40)))
		return away > 9 + (if z < -30 then (-30 - z) * 0.25 else 0)
	end
	Kit.Backdrop(land, 3, Vector2.new(0, 6), open, function(x: number, z: number): number
		return height(math.clamp(x, -24, 24), math.max(z, -44)) - math.max(-44 - z, 0) * 0.3
	end)
	local feet: { CFrame } = {}
	for step = 0, 8 do
		local z = Kit.Mix(FROM, TO, step / 8)
		-- On the crown of the path and not in a dead straight line.
		local x = middleOf(z) - 0.12 + 0.18 * math.sin(z * 0.5)
		table.insert(feet, CFrame.new(land.Point(x, z)))
	end
	-- The run is one line at one pace, cut in three for the leap over the third root.
	local whole = Spline.new((function()
		local points = {}
		for index, foot in feet do
			points[index] = foot.Position
		end
		return points
	end)())
	local pace = whole.Length / SECONDS
	local leap = Acts.Leap
	local leaves, lands = (ROUNDS + leap.Leaves) * leap.Round, (ROUNDS + 2) * leap.Round
	local looked = lands + Acts.Glance.Rounds * leap.Round
	local function part(from: number, to: number): { CFrame }
		local frames: { CFrame } = {}
		for step = 0, 6 do
			frames[step + 1] = CFrame.new(whole:PositionAtDistance(Kit.Mix(from, to, step / 6)))
		end
		return frames
	end
	local start = feet[1].Position
	local slope = (feet[9].Position - start).Unit
	-- Metres behind, to the right of and above the place where Tuft starts, along the hill.
	local function by(behind: number, right: number, up: number): Vector3
		return start - slope * behind + Vector3.new(right, up, 0)
	end
	return {
		Id = 5, Seconds = SECONDS, Look = "WoodsPath", Follow = 1, Wear = { "Backpack" },
		Keys = {
			{ At = 0, Eye = by(4.1, 0.75, 1.75), Aim = by(-4, -0.15, 0.35), Fov = 50, Focus = 4.4 },
			{ At = 0.35, Eye = by(4.2, 0.1, 1.8), Aim = by(-4, 0.1, 0.4), Fov = 50, Focus = 4.4 },
			-- Round to the side over which Tuft looks: hips and legs keep running, so the head alone does not reach
			-- a lens that stays behind. It goes close by the great trunk, and round it before Tuft looks, and so
			-- high that the flowers between them end below the face.
			{ At = 0.63, Eye = by(2.1, -2.5, 1.6), Aim = by(-4, 2.1, 0.15), Fov = 49, Focus = 3.5 },
			{ At = 1, Eye = by(2.15, -2.55, 1.65), Aim = by(-4, 2.2, 0.1), Fov = 47, Focus = 3.5 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = leaves / pace, Path = part(0, leaves) },
			{ At = leaves / pace, Clip = "WoodsLeap", Speed = leap.Long * pace / (lands - leaves), Seconds = (lands - leaves) / pace, Path = part(leaves, lands), Face = "Joy" },
			-- Back on its feet Tuft looks round at us, and runs on.
			{ At = lands / pace, Clip = "WoodsGlance", Speed = pace / Clips.All.Run.Speed, Seconds = (looked - lands) / pace, Path = part(lands, looked), Face = "Joy" },
			{ At = looked / pace, Clip = "Run", Seconds = SECONDS - looked / pace, Path = part(looked, whole.Length), Face = "Happy" },
		},
	}
end

return Path :: Kit.Place
