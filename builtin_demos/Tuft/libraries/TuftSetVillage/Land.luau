--!strict
-- The village's land: two grounds, a fine one where the cameras go and a coarse one to the edge of the haze,
-- the creek with its fall and stones, the trees, and what grows between the houses.

local Nature = require(script.Parent.Parent.TuftNature)
local Scatter = require(script.Parent.Parent.TuftNature.Scatter)

local Layout = require(script.Parent.Layout)

local Land = {}

local Smooth = Layout.Smooth
local PAINT = { "Moss", "Soil", "Path", "Stones" }

-- The fine ground, from corner to corner.
local LOW, HIGH = Vector2.new(-15, -33), Vector2.new(21, 10)

-- Where feet have worn the moss away: the yard behind the bridge, the lane to it, and before the stall.
local function trodden(x: number, z: number): number
	local rough = 1.3 * math.noise(x * 0.35, 3.1, z * 0.35) + 0.4 * math.noise(x * 1.2, 5.1, z * 1.2)
	local function spot(cx: number, cz: number, wide: number, deep: number): number
		return 1 - Smooth(0.6, 1.15, math.sqrt(((x - cx) / wide) ^ 2 + ((z - cz) / deep) ^ 2) + rough * 0.16)
	end
	return math.max(spot(5.4, -21.5, 6.2, 4.6), spot(3.4, -15.2, 3, 2), spot(-4.6, -15.8, 2.4, 1.8), spot(-7.5, -21.8, 5.4, 2.6), spot(3.6, -10.6, 1.4, 1.6))
end

type Line = { Vector2 }
-- How far a place is from a line through some points.
local function apart(line: Line, x: number, z: number): number
	local best = math.huge
	for index = 1, #line - 1 do
		local a, b = line[index], line[index + 1]
		local way, to = b - a, Vector2.new(x, z) - a
		best = math.min(best, (to - way * math.clamp(to:Dot(way) / way:Dot(way), 0, 1)).Magnitude)
	end
	return best
end

-- The path Tuft runs on in shot 1: pale earth, for the dark feet to be seen on. It ends before shot 2 can see it.
local WORN: Line = { Vector2.new(0, 7.5), Vector2.new(-0.1, 3), Vector2.new(-0.4, 0), Vector2.new(0.3, -3.6), Vector2.new(1.5, -7), Vector2.new(1.9, -8.6) }
local function worn(x: number, z: number): number
	if x < -2 or x > 3.5 or z < -10 then
		return 0
	end
	local rough = 0.13 * math.noise(x * 1.1, 6.3, z * 1.1) + 0.07 * math.noise(x * 3.1, 8.7, z * 3.1)
	return 1 - Smooth(0.3, 0.72, apart(WORN, x, z) + rough)
end

local function weights(x: number, z: number, slope: number): (number, number, number)
	local bed = Layout.Height(x, z)
	if bed < 0.12 then
		local wet = Smooth(-0.15, 0.12, bed)
		return wet * 0.6, wet * 0.3, 0
	end
	local drift = math.noise(x * 0.17, 3.7, z * 0.17) + 0.45 * math.noise(x * 0.6, 9.1, z * 0.6)
	local moss = Smooth(-0.42, 0.02, drift) * (1 - 0.3 * slope)
	local path = math.max(trodden(x, z), worn(x, z))
	return moss * (1 - path), math.max(1 - moss, 0.05) * (1 - path), path
end

local function ground(low: Vector2, high: Vector2, cell: number, name: string, origin: CFrame, parent: Instance, height: (number, number) -> number)
	local middle = (low + high) * 0.5
	return Nature.Ground({
		Name = name,
		Size = high - low,
		Cell = cell,
		Paint = PAINT,
		Height = function(x: number, z: number): number
			return height(x + middle.X, z + middle.Y)
		end,
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			return weights(x + middle.X, z + middle.Y, slope)
		end,
		Waterline = origin.Y + 0.02,
		Relief = 1.3,
	}, origin * CFrame.new(middle.X, 0, middle.Y), parent),
		middle
end

local function creek(origin: CFrame, parent: Instance)
	local river = Instance.new("WaterBody")
	river.Name = "Creek"
	river.Shape = Enum.WaterShape.River
	river.Color = Color3.fromRGB(26, 40, 38)
	river.Absorption = Color3.new(0.75, 0.5, 0.55)
	-- The engine foams wherever something is close under the water, a frond of a fern too: only at the very edge here, and
	-- faint, or every leaf that dips in is a white stripe.
	river.Foam = 0.45
	river.ShoreFoamDepth = 0.07
	river.Ripples = 0.8
	for index = 0, 16 do
		local z = -44 + index * 4
		local point = Instance.new("WaterPoint")
		point.Name = `{index}`
		point.CFrame = origin * CFrame.new(Layout.CreekX(z), 0, z)
		point.Width = 5.2
		point.Depth = 0.6
		point.Speed = 1.1
		point.Parent = river
	end
	river.Parent = parent
	local x = Layout.CreekX(-46)
	Nature.Cliff(5, { Vector3.new(18, 0, -50), Vector3.new(8, 0, -47), Vector3.new(x, 0, -46.6), Vector3.new(-9, 0, -47), Vector3.new(-20, 0, -51) }, 9, origin, parent, "CliffGrey")
	Nature.Waterfall(origin:PointToWorldSpace(Vector3.new(x, 8.6, -45.6)), origin:PointToWorldSpace(Vector3.new(x, 0, -44.6)), 2.6, parent, { Before = 2, After = 1.5, Mist = 1.6 })
	-- Stones along both banks, and some in the water, where alone it breaks white.
	local STONES = 116
	for index = 1, STONES do
		local function chance(salt: number): number
			return (math.sin(index * 12.9898 + salt * 78.233) * 43758.5453) % 1
		end
		local z = 9 - (index - 1) / STONES * 50
		local side = if index % 2 == 0 then 1 else -1
		if math.abs(z - Layout.Bridge.Z) < 1.2 then
			continue
		end
		local inside = index % 9 == 0
		local size = if inside then 0.55 + 0.4 * chance(1) else 0.45 + 0.75 * chance(1) ^ 1.6
		local at = Layout.CreekX(z) + side * (if inside then 0.8 * chance(2) else Layout.CREEK_HALF + 0.12 + 0.3 * chance(2))
		local up = if inside then -0.12 else math.max(Layout.Height(at, z), -0.1) - size * 0.12
		Nature.Rock(if inside then "River" else "Mossy", index, size, origin * CFrame.new(at, up, z), parent)
	end
end

local function trees(origin: CFrame, parent: Instance)
	for index, trunk in Layout.Trunks do
		local foot = Layout.On(trunk.At.X, trunk.At.Y)
		Nature.Trunk(index, origin * foot, parent, {
			Radius = trunk.Radius,
			Height = trunk.Height,
			Boughs = 7.5,
			Ground = function(x: number, z: number): number
				return Layout.Height(trunk.At.X + x, trunk.At.Y + z) - foot.Y
			end,
		})
	end
	for _, oak in Layout.Oaks do
		Nature.Oak(oak.Seed, origin * Layout.On(oak.At.X, oak.At.Y, -0.05) * CFrame.Angles(0, math.rad(oak.Turn), 0), parent, oak.Height)
	end
	-- Spruces all round, thicker towards the back, none before a camera.
	local places: { Vector3 } = {}
	for index = 1, 620 do
		local angle = index * 2.39996
		local out = 25 + 55 * math.sqrt(index / 620)
		local x, z = math.cos(angle) * out + 1.8 * math.sin(index * 7.1), -16 + math.sin(angle) * out + 1.8 * math.cos(index * 5.3)
		local open = z > 8
			or (x > 14 and z > -15)
			or (x < -12 and x > -23 and z > -28)
			or (Vector2.new(x, z) - Layout.CapTrunk - Vector2.new(1, -6)).Magnitude < 13
			or math.abs(x - Layout.CreekX(-46)) < 4.5 and z > -58
		if not open then
			table.insert(places, Layout.On(x, z, -0.2).Position)
		end
	end
	-- All of one variant of the three, which is every third seed: each takes a quarter of a second to make, the film
	-- waits for this set, and in the haze the turns and sizes are difference enough.
	local wood = Nature.Bed(parent, origin, "Forest")
	for index, place in places do
		Nature.Put(wood, "Spruce", index * 3, CFrame.new(place) * CFrame.Angles(0, index * 2.39996, 0), 21 / 18)
	end
	Nature.Flush(wood)
end

-- Tuft's way in shot 1: nothing tall stands on it. And over the banks from the low camera of shot 2 to Tuft, as the
-- leap begins and as Tuft leaves the bridge.
local ROUTE: Line = { Vector2.new(-0.1, 4), Vector2.new(-0.4, 0), Vector2.new(0.3, -3.6), Vector2.new(1.7, -7.4), Vector2.new(2, -11.4) }
local SIGHT: { Line } = { { Vector2.new(-1, -9.5), Vector2.new(2, -11) }, { Vector2.new(-1.6, -10.5), Vector2.new(-3.8, -14.8) } }
local function fromRoute(x: number, z: number): number
	local best = apart(ROUTE, x, z)
	for _, line in SIGHT do
		best = math.min(best, apart(line, x, z))
	end
	return best
end

type Layer = Scatter.Layer
local CARPET: { Layer } = {
	{ Kind = "Clover", Density = 11, Drift = 4, Share = 0.62, On = { Soil = 0.3, Path = 0.04, Stones = 0 }, Follow = 0.7 },
	{ Kind = "Grass", Density = 7, Drift = 4, Share = 0.5, On = { Soil = 0.5, Path = 0.05, Stones = 0 }, Follow = 0.3 },
	{ Kind = "Daisy", Density = 0.8, Drift = 3, Share = 0.25, On = { Path = 0.03, Stones = 0 }, Follow = 0.3 },
	{ Kind = "Poppy", Density = 0.14, Drift = 4, Share = 0.25, On = { Path = 0, Stones = 0 }, Follow = 0.2, Scale = 0.65 },
}
local UNDERGROWTH: { Layer } = {
	{ Kind = "Fern", Density = 3, Drift = 5, Share = 0.75, On = { Soil = 0.9, Path = 0, Stones = 0 }, Follow = 0.35 },
	{ Kind = "Lupin", Density = 0.45, Drift = 4, Share = 0.22, On = { Path = 0, Stones = 0 }, Follow = 0.2 },
	{ Kind = "Bush", Density = 0.12, Drift = 5, Share = 0.4, On = { Path = 0, Stones = 0 }, Scale = 0.6 },
}
local BANK: { Layer } = {
	{ Kind = "Lily", Density = 1.1, Drift = 3, Share = 0.4, On = { Stones = 0 }, Scale = 0.75 },
	{ Kind = "Grass", Density = 9, Drift = 3, Share = 0.6, On = { Stones = 0 }, Follow = 0.3, Scale = 1.2 },
	{ Kind = "Fern", Density = 1.2, Drift = 3, Share = 0.5, On = { Stones = 0 }, Follow = 0.5, Scale = 0.8 },
}

local function plants(fine: any, fineMiddle: Vector2, wide: any, wideMiddle: Vector2, parent: Instance)
	local function freely(middle: Vector2, more: (number, number) -> number): (number, number) -> number
		return function(x: number, z: number): number
			local sx, sz = x + middle.X, z + middle.Y
			-- The cheap question first: most places are not asked the second.
			local much = more(sx, sz)
			return if much > 0 then much * Layout.Free(sx, sz) else 0
		end
	end
	local focus = { Vector2.new(0, 3), Vector2.new(0, -2), Vector2.new(1, -8), Vector2.new(17, 0) }
	for index, place in focus do
		focus[index] = place - fineMiddle
	end
	local count = Nature.Scatter(parent, fine, CARPET, { Seed = 3, Focus = focus, Near = 11, Keep = freely(fineMiddle, function()
		return 1
	end) })
	count += Nature.Scatter(parent, fine, UNDERGROWTH, { Seed = 4, Focus = focus, Near = 16, Keep = freely(fineMiddle, function(x, z)
		-- Wider where shot 1 begins: a frond over the feet there hides the first steps of the film.
		local room = 0.6 * Smooth(0.6, 1.8, z)
		return Smooth(0.45 + room, 0.8 + room, fromRoute(x, z))
	end) })
	count += Nature.Scatter(parent, fine, BANK, { Seed = 5, Keep = freely(fineMiddle, function(x, z)
		local away = math.abs(x - Layout.CreekX(z))
		if away < 1.6 or away > 3.4 then
			return 0
		end
		return Smooth(1.6, 2, away) * (1 - Smooth(2.6, 3.4, away)) * Smooth(0.35, 0.7, fromRoute(x, z))
	end) })
	-- The coarse ground is seen from the rope bridge, round the great trunk and in the haze.
	count += Nature.Scatter(parent, wide, UNDERGROWTH, { Seed = 6, Density = 0.8, Keep = freely(wideMiddle, function(x, z)
		if x > LOW.X + 0.3 and x < HIGH.X - 0.3 and z > LOW.Y + 0.3 and z < HIGH.Y - 0.3 then
			return 0
		end
		return 1 - Smooth(16, 30, math.min((Vector2.new(x, z) - Layout.CapTrunk).Magnitude, (Vector2.new(x, z) - Vector2.new(-17, -12)).Magnitude, (Vector2.new(x, z) - Vector2.new(2, -36)).Magnitude))
	end) })
	return count
end

-- Great ferns and two poppies close to the lens on its way behind Tuft in shot 1, now left and now right, so that the
-- picture has something near that slides past.
local BESIDE: { { Kind: string, At: Vector2, Scale: number } } = {
	{ Kind = "Fern", At = Vector2.new(-2.2, 4.6), Scale = 2 },
	{ Kind = "Fern", At = Vector2.new(2.4, 4.7), Scale = 2 },
	{ Kind = "Poppy", At = Vector2.new(1.25, 4.4), Scale = 1.5 },
	{ Kind = "Fern", At = Vector2.new(-1.75, 2.5), Scale = 2.4 },
	{ Kind = "Fern", At = Vector2.new(1.9, 1.5), Scale = 1.6 },
	{ Kind = "Fern", At = Vector2.new(-1.8, -0.7), Scale = 2.3 },
	{ Kind = "Poppy", At = Vector2.new(1.05, 0.2), Scale = 1.5 },
	{ Kind = "Fern", At = Vector2.new(2.1, -2.2), Scale = 2.3 },
	{ Kind = "Fern", At = Vector2.new(-0.75, -4.6), Scale = 2.2 },
	{ Kind = "Fern", At = Vector2.new(3.6, -6.2), Scale = 1.7 },
}
local function beside(origin: CFrame, parent: Instance)
	local bed = Nature.Bed(parent, origin, "Beside")
	for index, plant in BESIDE do
		Nature.Put(bed, plant.Kind, index, Layout.On(plant.At.X, plant.At.Y, -0.03) * CFrame.Angles(0, index * 2.4, 0), plant.Scale)
	end
	Nature.Flush(bed)
end

-- The trunk of the caps with the wood round it, which only shot 4 sees.
function Land.Trunk(origin: CFrame, parent: Instance)
	local foot = Layout.CapTrunk
	Nature.Trunk(11, origin * Layout.On(foot.X, foot.Y), parent, { Radius = 1.2, Height = 46, Boughs = 11 })
	-- Great trunks in the haze behind it.
	local eye = CFrame.new(foot.X, 0, foot.Y) * CFrame.Angles(0, math.rad(-50), 0)
	Nature.Backdrop(7, origin * eye, parent, {
		Near = 13, Far = 52, Reach = 85, Trees = 0.03, Bushes = 0.09,
		Ground = function(x: number, z: number): number
			local at = eye:PointToWorldSpace(Vector3.new(x, 0, z))
			return Layout.Height(at.X, at.Z)
		end,
	})
	-- Dark spruces close behind, in two rows with a gap where the sun comes through.
	local wood = Nature.Bed(parent, origin, "CapWood")
	for index = 1, 26 do
		local compass = -62 + index * 8.4 + 4 * math.sin(index * 5.1)
		if compass > 48 and compass < 76 then
			continue
		end
		local out = (if index % 2 == 0 then 8.6 else 11.8) + 1.3 * math.sin(index * 3.7)
		local x, z = foot.X + math.sin(math.rad(compass)) * out, foot.Y - math.cos(math.rad(compass)) * out
		Nature.Put(wood, "Spruce", index * 3, Layout.On(x, z, -0.3) * CFrame.Angles(0, index * 2.4, 0), 0.8, Vector3.new(0.72, 0.85, 0.7))
	end
	Nature.Flush(wood)
end

-- Everything that grew or flowed there before the village. Answers how many plants there are.
function Land.Build(origin: CFrame, parent: Instance): number
	local fine, fineMiddle = ground(LOW, HIGH, 0.27, "Near ground", origin, parent, Layout.Height)
	local wide, wideMiddle = ground(Vector2.new(-62, -72), Vector2.new(62, 26), 0.85, "Far ground", origin, parent, function(x, z)
		local inside = math.min(x - LOW.X, HIGH.X - x, z - LOW.Y, HIGH.Y - z)
		return Layout.Height(x, z) - 1.6 * Smooth(0.2, 1.8, inside)
	end)
	creek(origin, parent)
	trees(origin, parent)
	beside(origin, parent)
	return plants(fine, fineMiddle, wide, wideMiddle, parent)
end

return Land
