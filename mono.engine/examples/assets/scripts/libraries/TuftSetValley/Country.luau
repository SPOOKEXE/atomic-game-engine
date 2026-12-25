--!strict
-- The far country as it stands in the world: the land's mesh, its rocks, its trees, the sea and the lake.

local Flight = require(script.Parent.Flight)
local Land = require(script.Parent.Land)
local Looks = require(script.Parent.Looks)
local Nature = require(script.Parent.Parent.TuftNature)
local Plants = require(script.Parent.Parent.TuftNature.Plants)
local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Peaks = require(script.Parent.Peaks)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)
local Woods = require(script.Parent.Woods)

local noise = math.noise

local Country = {}

-- The two crags the shots are framed on, and what is kept free of trees round them.
local HORNS = Vector3.new(118, 88, -520)
local PINE = Vector3.new(-98, 80, -405)
local GULLY = Vector3.new(177, 92, -152)
local SITES = { Land.Perch, Land.Edge, Land.Ridge }

-- Places of the grid along one side: even near the middle, then wider and wider.
local function rule(from: number, low: number, high: number, to: number, cell: number, growth: number): { number }
	local places = {}
	local at, step = low, cell
	while at > from do
		step *= growth
		at -= step
		table.insert(places, 1, at)
	end
	at = low
	while at < high do
		table.insert(places, at)
		at += cell
	end
	step = cell
	while at < to do
		table.insert(places, at)
		step *= growth
		at += step
	end
	table.insert(places, at)
	return places
end

-- The height of the land's mesh at a place, and how much it rises there over three metres along X and Z together.
type Ask = (x: number, z: number) -> (number, number)

-- Fine round the lake, where the glider flies, and coarser on all sides of it.
local function land(origin: CFrame, parent: Instance): Ask
	local xs = rule(-1500, 30, 160, 1300, 5, 1.045)
	local zs = rule(-1700, -330, -140, 260, 5, 1.045)
	local across = #xs
	local b = Shapes.New(across * #zs)
	local heights = table.create(across * #zs, 0)
	for row, z in zs do
		-- A height is a good deal of noise.
		Pace.Work(across * 4)
		for column, x in xs do
			heights[(row - 1) * across + column] = Land.Height(x, z)
		end
	end
	local function height(column: number, row: number): number
		return heights[(math.clamp(row, 1, #zs) - 1) * across + math.clamp(column, 1, across)]
	end
	for row, z in zs do
		local up, down = zs[math.max(row - 1, 1)], zs[math.min(row + 1, #zs)]
		for column, x in xs do
			local y = height(column, row)
			local dx = (height(column + 1, row) - height(column - 1, row)) / (xs[math.min(column + 1, across)] - xs[math.max(column - 1, 1)])
			local dz = (height(column, row + 1) - height(column, row - 1)) / (down - up)
			local normal = Vector3.new(-dx, 1, -dz).Unit
			-- The foregrounds have ground of their own, a little over this one.
			local under = 0
			for _, site in SITES do
				local from = math.sqrt((x - site.X) ^ 2 + (z - site.Z) ^ 2)
				under = math.max(under, 5 * Land.Smooth(site.Flat * 1.6 + 6, site.Flat, from))
			end
			local place = Vector3.new(x, y - under, z)
			local steep = Land.Smooth(0.78, 0.6, normal.Y)
			local shore = Land.Smooth(6, 1, y) + Land.Smooth(1.25, 1.02, Land.Across(x, z))
			local meadow = Land.Smooth(0.05, 0.25, math.noise(x * 0.009, 5.5, z * 0.009)) * (1 - steep)
			Shapes.Point(b, place, normal, x, z)
			Shapes.Row(b, 0, 1 - steep - meadow * 0.7, steep, math.clamp(shore, 0, 1) * (1 - steep), 1)
			Shapes.Row(b, 1, x, place.Y, z, 0)
		end
	end
	for row = 0, #zs - 2 do
		for column = 0, across - 2 do
			local a = row * across + column
			-- Nobody sees the bottom of the sea.
			if heights[a + 1] < -20 and heights[a + across + 2] < -20 then
				continue
			end
			local c = a + across
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	local paint = Skins.Make({
		Skin = "Moss",
		Metres = 9,
		Paint = { "Moss", "CliffGrey", "Stones", "Turf" },
		Relief = 1.2,
		Patches = 0.8,
	})
	Shapes.Part("Land", Shapes.Finish(b, "ValleyLand"), paint, origin, parent)
	-- The last place of a rule that is not past `at`.
	local function find(places: { number }, at: number): number
		local low, high = 1, #places - 1
		while low < high do
			local middle = (low + high + 1) // 2
			if places[middle] <= at then
				low = middle
			else
				high = middle - 1
			end
		end
		return low
	end
	return function(x: number, z: number): (number, number)
		local column, row = find(xs, x), find(zs, z)
		local wide, deep = xs[column + 1] - xs[column], zs[row + 1] - zs[row]
		local u, v = math.clamp((x - xs[column]) / wide, 0, 1), math.clamp((z - zs[row]) / deep, 0, 1)
		local at = (row - 1) * across + column
		local a, b_, c, d = heights[at], heights[at + 1], heights[at + across], heights[at + across + 1]
		local near, far = a + (b_ - a) * u, c + (d - c) * u
		local dx, dz = (b_ - a) * (1 - v) + (d - c) * v, far - near
		return near + dz * v, 3 * (math.abs(dx) / wide + math.abs(dz) / deep)
	end
end

-- Whether a tree throws its shade on the lake in the shot over it. Such stripes are nearly black on the water, so these
-- trees throw none.
local FROM_SUN = -Looks.ValleyLake.Sun
local function shades(foot: Vector3, tall: number): boolean
	for step = 1, 4 do
		local high = foot.Y + tall * 1.3 * step / 4 - Land.LAKE.Y
		local shade = foot + FROM_SUN * (high / -FROM_SUN.Y)
		if high > 0 and Land.Across(shade.X, shade.Z) < 1.02 then
			return true
		end
	end
	return false
end

-- Plants a wood in two parts: what throws shade, and what would throw it on the lake.
local function wood(seed: number, places: { Vector3 }, origin: CFrame, parent: Instance, size: number)
	local plain: { Vector3 }, bright: { Vector3 } = {}, {}
	for _, place in places do
		table.insert(if shades(place, size) then bright else plain, place)
	end
	Woods.Forest(seed, plain, origin, parent, size)
	Woods.Forest(seed + 200, bright, origin, parent, size, true)
end

-- Trees over the whole country: dense in the hollows and on the backs, open where the noise says meadow,
-- none on bare rock, in the water or on a foreground.
local function forest(origin: CFrame, parent: Instance, perches: { Peaks.Perch }, ask: Ask): number
	local count = 0
	-- Near trees and far ones are apart, so that each field's box is small.
	for band, plan in {
		{ X = { -330, 520 }, Z = { -560, 60 }, Gap = 6.6, Size = 19 },
		{ X = { -900, -330 }, Z = { -700, 120 }, Gap = 9.5, Size = 20 },
		{ X = { -900, 700 }, Z = { -1250, -560 }, Gap = 10.5, Size = 21 },
		{ X = { 520, 900 }, Z = { -560, 60 }, Gap = 12, Size = 21 },
	} do
		local places: { Vector3 } = {}
		local gap = plan.Gap
		for row = 0, (plan.Z[2] - plan.Z[1]) // gap do
			Pace.Work((plan.X[2] - plan.X[1]) // gap)
			for column = 0, (plan.X[2] - plan.X[1]) // gap do
				local index = row * 1000 + column
				local x = plan.X[1] + (column + Shapes.Chance(band, index, 81)) * gap
				local z = plan.Z[1] + (row + Shapes.Chance(band, index, 82)) * gap
				if Land.Inland(x, z) < 14 or Land.Across(x, z) < 1.09 then
					continue
				end
				local clear = Land.Smooth(0.02, 0.24, math.noise(x * 0.009, 5.5, z * 0.009))
				-- On the mesh and not on the function: where the mesh is coarse the two lie metres apart.
				local y, slope = ask(x, z)
				-- Meadows lie where it is flat; a steep side is all trees or all rock.
				if Shapes.Chance(band, index, 84) < Land.Smooth(4.6, 9, slope) or Shapes.Chance(band, index, 83) < clear * 0.93 * Land.Smooth(2.6, 1.2, slope) then
					continue
				end
				local bare = false
				for _, site in SITES do
					local dx, dz = x - site.X, z - site.Z
					local from = math.sqrt(dx * dx + dz * dz)
					-- No tree stands on a foreground, nor so high in front of one that it hides the valley.
					bare = bare or from < site.Flat * 1.25 + 5 or (from < 150 and y + plan.Size * 1.2 > site.Y - 4 - from * 0.1)
				end
				if bare then
					continue
				end
				table.insert(places, Vector3.new(x, y - 0.4, z))
			end
		end
		count += #places
		wood(40 + band, places, origin, parent, plan.Size)
	end
	-- The hill right of the ridge, which the camera sees while it stands beside Tuft: clumps, with open slope between.
	local knoll: { Vector3 } = {}
	for index, clump in { { 506, 70, 8 }, { 494, 77, 5 }, { 499, 92, 7 }, { 483, 90, 4 }, { 512, 84, 6 }, { 520, 60, 7 }, { 488, 104, 6 } } do
		for tree = 1, clump[3] do
			local turn, away = Shapes.Chance(index, tree, 1) * 2 * math.pi, 1.5 + 6 * Shapes.Chance(index, tree, 2)
			local x, z = clump[1] + math.cos(turn) * away, clump[2] + math.sin(turn) * away
			table.insert(knoll, Vector3.new(x, ask(x, z) - 0.3, z))
		end
	end
	count += #knoll
	Woods.Forest(45, knoll, origin, parent, 11)
	-- A mossy rock on that slope with pieces broken off it, right of Tuft's face, where the hill would be bare.
	local function stand(x: number, z: number, sink: number): CFrame
		return origin * CFrame.new(x, ask(x, z) - sink, z)
	end
	Peaks.Crag("KnollRock", Vector3.zero, {
		Seed = 31, Low = -9, Sides = 150, Step = 1.1, Metres = 3.2, Moss = 0.55, Scale = 1 / 4, Skin = "Stone",
		Pillars = {
			{ X = 0, Z = 0, Radius = 15, Top = 21, Point = 9 },
			{ X = -5, Z = -14, Radius = 10, Top = 13, Point = 7 },
			{ X = -3, Z = 13, Radius = 9, Top = 9, Point = 6 },
		},
	}, stand(467, 76, 0.4), parent)
	Nature.Rock("Mossy", 21, 2.2, stand(462.4, 70.6, 0.3), parent)
	Nature.Rock("Boulder", 9, 1.4, stand(460.8, 78.6, 0.2), parent)
	-- On the ledges of the rocks, by size.
	for size = 1, 2 do
		local places: { Vector3 } = {}
		for _, perch in perches do
			if (perch.Size > 8) == (size == 2) then
				table.insert(places, perch.At)
			end
		end
		count += #places
		wood(60 + size, places, origin, parent, if size == 1 then 6.5 else 11)
	end
	return count
end

-- Where the stream leaves the rock, and the middle of the shelf it runs over.
local FALL = Vector3.new(134, 112, -262)
local SHELF = Vector3.new(146, 88, -262)

-- Old spruces on the banks, whose tops the glider passes.
local BANKS = {
	{ 127, -168, 27 }, { 133, -178, 24 }, { 124, -157, 25 }, { 136, -190, 26 }, { 139, -201, 22 }, { 118, -150, 24 }, { 131, -161, 28 },
	{ 147, -248, 19 }, { 151, -243, 23 }, { 143, -251, 15 }, { 155, -250, 24 }, { 148, -277, 20 }, { 153, -281, 24 }, { 144, -272, 14 },
	{ 74, -168, 25 }, { 66, -176, 27 }, { 70, -186, 23 }, { 60, -190, 26 }, { 79, -160, 24 }, { 56, -203, 25 }, { 62, -163, 27 },
	{ 86, -316, 24 }, { 96, -321, 27 }, { 76, -313, 25 }, { 108, -320, 26 }, { 64, -304, 24 }, { 120, -318, 25 }, { 102, -330, 27 },
}

-- Spruces whose tops the glider leaves the near bank between: seconds of the flight, metres to the right of its line,
-- how far the top stands over the line there. None stands farther on, where it would hide the lake or the fall.
local ROUTE = {
	{ 0.5, -6.5, -1 }, { 0.75, 6.5, 2 }, { 1.1, -9, -3 }, { 1.45, 9, 1.5 }, { 1.65, 13, 4 }, { 1.6, -14, -1 },
}

local function route(origin: CFrame, parent: Instance)
	local bed = Nature.Bed(parent, origin, "RouteTrees")
	local plan = Plants.Kinds[Woods.Near]
	for index, one in ROUTE do
		local at, way = Flight.At(one[1]), Flight.Way(one[1])
		local place = at + way:Cross(Vector3.yAxis).Unit * one[2]
		local foot = Land.Height(place.X, place.Z) - 0.4
		-- `Put` gives each plant a size of its own; this takes it out again.
		local own = plan.Low + (plan.High - plan.Low) * Shapes.Chance(index, 1, 61)
		Nature.Put(bed, Woods.Near, index, CFrame.new(place.X, foot, place.Z) * CFrame.Angles(0, index * 1.9, 0), (at.Y + one[3] - foot) / Woods.TALL / own)
		if index % 3 == 0 then
			Nature.Rock("Mossy", 90 + index, 1.4 + 0.5 * (index % 4), origin * CFrame.new(place.X + 1.5, foot, place.Z + 2.5), parent)
		end
	end
	Nature.Flush(bed)
end

local function banks(origin: CFrame, parent: Instance)
	-- Stones in the shallows and on the bank, in groups; reeds and bushes between them; young spruces behind.
	local bed = Nature.Bed(parent, origin, "LakeBank")
	local young: { Vector3 } = {}
	for index = 1, 30 do
		local group = math.floor(index / 3)
		local angle = (group + 0.8 * Shapes.Chance(5, index, 1)) / 10.4 * 2 * math.pi
		local x, z = Land.Shore(angle, 0.96 + 0.1 * Shapes.Chance(5, index, 2))
		local size = 1 + 3.6 * Shapes.Chance(5, index, 3) ^ 2
		Nature.Rock(if index % 3 == 0 then "River" else "Mossy", 60 + index, size, origin * CFrame.new(x, Land.Height(x, z) - 0.15 * size, z), parent)
	end
	for index = 1, 760 do
		local angle = index / 760 * 2 * math.pi
		local thick = noise(math.cos(angle) * 4, 3.3, math.sin(angle) * 4)
		if thick > -0.05 then
			local x, z = Land.Shore(angle + 0.01 * Shapes.Chance(6, index, 1), 0.955 + 0.075 * Shapes.Chance(6, index, 2))
			Nature.Put(bed, "Reed", index, CFrame.new(x, Land.Height(x, z) - 0.05, z) * CFrame.Angles(0, index * 2.4, 0), 1.1)
		elseif index % 3 == 0 then
			local x, z = Land.Shore(angle, 1.05 + 0.07 * Shapes.Chance(6, index, 3))
			Nature.Put(bed, "Bush", index, CFrame.new(x, Land.Height(x, z) - 0.1, z) * CFrame.Angles(0, index * 2.4, 0), 1.4)
		end
		if index % 7 == 0 then
			local x, z = Land.Shore(angle, 1.05 + 0.1 * Shapes.Chance(6, index, 4))
			table.insert(young, Vector3.new(x, Land.Height(x, z) - 0.2, z))
		end
	end
	Nature.Flush(bed)
	wood(73, young, origin, parent, 8)
	for size = 1, 2 do
		local places: { Vector3 } = {}
		for _, one in BANKS do
			if (one[3] > 23) == (size == 2) then
				local x, z = one[1], one[2]
				-- The shelf beside the fall is higher than the land under it.
				local shelf = Vector2.new(x - SHELF.X, z - SHELF.Z).Magnitude < 22
				table.insert(places, Vector3.new(x, if shelf then FALL.Y - 3 else Land.Height(x, z) - 0.5, z))
			end
		end
		wood(70 + size, places, origin, parent, if size == 1 then 17 else 25)
	end
end

-- The warm cliff on the lake's right shore, and the stream that falls from a shelf of it.
local CLIFF = { Vector2.new(152, -128), Vector2.new(142, -155), Vector2.new(149, -186), Vector2.new(153, -222), Vector2.new(147, -258), Vector2.new(150, -292), Vector2.new(166, -330), Vector2.new(190, -372), Vector2.new(206, -418), Vector2.new(210, -470) }

local function cliff(origin: CFrame, parent: Instance): { Peaks.Perch }
	local perches = Peaks.Wall("WarmCliff", CLIFF, Land.LAKE.Y - 6, function(x: number, z: number): number
		-- High over the lake whatever the land does behind; at its ends it runs out into the land.
		return math.max(Land.Height(x + 26, z), Land.LAKE.Y + 37 * Land.Smooth(-150, -195, z) * Land.Smooth(-385, -330, z))
	end, { Seed = 5, Step = 1.7, Metres = 5, Relief = 1.5, Lean = 0.16 }, origin, parent)
	Peaks.Crag("Shelf", SHELF, {
		Seed = 31, Low = Land.LAKE.Y - 8, Sides = 90, Step = 1.3, Skin = "CliffWarm", Metres = 8, Moss = 0.5,
		Pillars = {
			{ X = 0, Z = 0, Radius = 15, Top = FALL.Y + 1.2, Point = 14 },
			{ X = 4, Z = 15, Radius = 13, Top = FALL.Y - 3, Point = 9 },
			{ X = 4, Z = -16, Radius = 13, Top = FALL.Y - 2, Point = 9 },
		},
	}, origin, parent)
	Nature.Waterfall(origin:PointToWorldSpace(FALL), origin:PointToWorldSpace(Vector3.new(FALL.X - 3.4, Land.LAKE.Y, FALL.Z)), 5.4, parent, {
		Way = -Vector3.xAxis,
		Ledges = 2,
		Before = 0,
		After = 0,
		Mist = 2,
		Stone = "Cliff",
	})
	local lake = Instance.new("WaterBody")
	lake.Name = "Lake"
	lake.Shape = Enum.WaterShape.Ellipse
	lake.CFrame = origin * CFrame.new(Land.LAKE)
	lake.Size = Vector3.new(Land.LAKE_REACH.X * 2.3, 14, Land.LAKE_REACH.Y * 2.3)
	-- Clear at the bank, so that the stones show, and dark green-blue where it is deep.
	lake.Color = Color3.fromRGB(12, 74, 66)
	lake.Absorption = Color3.new(0.5, 0.1, 0.15)
	lake.Turbidity = 0.13
	-- Only a wind sea has a wind, and without one the water is a flat mirror. There is no room here for waves as
	-- long as that, so all there is to see is the ripples of a light breeze, in gusts.
	lake.WaveModel = Enum.WaterWaveModel.WindSea
	lake.WaveLength = 2000
	lake.Fetch = 0.01
	lake.WindSpeed = 3.4
	lake.WaveDirection = 200
	lake.Ripples = 1
	lake.WetShore = 0.5
	lake.Parent = parent
	local sea = Instance.new("WaterBody")
	sea.Name = "Sea"
	sea.Shape = Enum.WaterShape.Ocean
	sea.CFrame = origin
	sea.Size = Vector3.new(100, 60, 100)
	sea.WaveModel = Enum.WaterWaveModel.Swell
	sea.WaveHeight = 2.2
	sea.WaveLength = 60
	sea.WaveDirection = 35
	sea.Color = Color3.fromRGB(44, 116, 130)
	sea.Foam = 0.8
	sea.Parent = parent
	return perches
end

local function crags(origin: CFrame, parent: Instance): { Peaks.Perch }
	local perches: { Peaks.Perch } = {}
	local function keep(more: { Peaks.Perch })
		table.move(more, 1, #more, #perches + 1, perches)
	end
	keep(Peaks.Crag("Horns", HORNS, {
		Seed = 3,
		Low = 78,
		Sides = 230,
		Pillars = {
			{ X = 0, Z = 0, Radius = 62, Top = 274, Point = 3.2 },
			{ X = -52, Z = 6, Radius = 44, Top = 246, Point = 7 },
			{ X = -84, Z = 0, Radius = 28, Top = 214, Point = 4 },
			{ X = 50, Z = 8, Radius = 46, Top = 242, Point = 8 },
			{ X = 88, Z = -4, Radius = 34, Top = 222, Point = 7 },
			{ X = 20, Z = 46, Radius = 36, Top = 232, Point = 5 },
			{ X = -30, Z = 44, Radius = 32, Top = 206, Point = 5 },
			{ X = 112, Z = 8, Radius = 24, Top = 176, Point = 4 },
		},
		Spires = {
			{ At = Vector3.new(-6, 166, 2), Radius = 17, Top = 312 },
			{ At = Vector3.new(16, 160, 4), Radius = 13, Top = 297 },
			{ At = Vector3.new(-26, 146, 6), Radius = 13, Top = 280 },
			{ At = Vector3.new(66, 136, 6), Radius = 11, Top = 262 },
			{ At = Vector3.new(84, 122, 4), Radius = 10, Top = 250 },
			{ At = Vector3.new(100, 112, 0), Radius = 9, Top = 240 },
		},
	}, origin, parent))
	keep(Peaks.Crag("Pine", PINE, {
		Seed = 11,
		Low = 70,
		Sides = 150,
		Moss = 0.5,
		Pillars = {
			{ X = 0, Z = 0, Radius = 44, Top = 224, Point = 1.5 },
			{ X = -26, Z = 6, Radius = 34, Top = 186, Point = 1.8 },
			{ X = 28, Z = 4, Radius = 30, Top = 178, Point = 1.8 },
			{ X = 4, Z = 26, Radius = 32, Top = 168, Point = 2 },
		},
	}, origin, parent))
	-- A grey crag in the gully behind the warm cliff. From the edge with the trunk one looks down on the back of that
	-- cliff, which is a sheet, and on a steep bare slope.
	keep(Peaks.Crag("Gully", GULLY, {
		Seed = 29,
		Low = 92,
		Sides = 170,
		Step = 1.9,
		Moss = 0.14,
		Pillars = {
			{ X = 0, Z = 0, Radius = 30, Top = 188, Point = 2.5 },
			{ X = -13, Z = 23, Radius = 19, Top = 158, Point = 2.4 },
			{ X = 17, Z = 25, Radius = 24, Top = 180, Point = 2.2 },
			{ X = 12, Z = -24, Radius = 25, Top = 186, Point = 2.2 },
			{ X = 4, Z = 44, Radius = 17, Top = 140, Point = 2 },
		},
	}, origin, parent))
	-- Stacks in the sea and on the way to it.
	for index, stack in {
		{ At = Vector3.new(-330, 40, -545), Radius = 24, Top = 176 },
		{ At = Vector3.new(-262, 50, -610), Radius = 17, Top = 150 },
		{ At = Vector3.new(-560, -10, -760), Radius = 26, Top = 112 },
		{ At = Vector3.new(-430, -10, -930), Radius = 20, Top = 84 },
	} do
		keep(Peaks.Crag(`Stack{index}`, stack.At, {
			Seed = 20 + index,
			Low = stack.At.Y - 8,
			Sides = 64,
			Step = 3,
			Pillars = {
				{ X = 0, Z = 0, Radius = stack.Radius, Top = stack.Top, Point = 3 },
				{ X = stack.Radius * 0.7, Z = 4, Radius = stack.Radius * 0.7, Top = stack.Top * 0.8, Point = 4 },
				{ X = -stack.Radius * 0.6, Z = 6, Radius = stack.Radius * 0.7, Top = stack.Top * 0.66, Point = 4 },
			},
		}, origin, parent))
	end
	return perches
end

-- Builds all of it and answers the number of trees.
function Country.Build(origin: CFrame, parent: Instance): number
	local ask = land(origin, parent)
	local perches = crags(origin, parent)
	local more = cliff(origin, parent)
	banks(origin, parent)
	route(origin, parent)
	table.move(more, 1, #more, #perches + 1, perches)
	Peaks.Cape("CapeWest", Vector2.new(-2500, -1500), Vector2.new(-1150, -2750), 210, 4.4, origin, parent)
	Peaks.Cape("CapeNorth", Vector2.new(-500, -3300), Vector2.new(1500, -2900), 230, 9.1, origin, parent)
	Peaks.Cape("CapeNear", Vector2.new(330, -1750), Vector2.new(1500, -1300), 300, 2.7, origin, parent)
	return forest(origin, parent, perches, ask)
end

Country.HORNS = HORNS
Country.PINE = PINE

return Country
