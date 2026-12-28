--!strict
-- The grounds Tuft stands on, close to the camera: the perch of the last shot, the edge with the dead trunk,
-- and the ridge with its path. The heights are functions, so a cue's path lies on what is drawn.

local Growth = require(script.Parent.Growth)
local Land = require(script.Parent.Land)
local Nature = require(script.Parent.Parent.TuftNature)
local Peaks = require(script.Parent.Peaks)
local Plants = require(script.Parent.Parent.TuftNature.Plants)
local Scatter = require(script.Parent.Parent.TuftNature.Scatter)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)
local Woods = require(script.Parent.Woods)

local Fore = {}

local smooth, noise = Land.Smooth, math.noise

local function site(at: Land.Site): CFrame
	return CFrame.new(at.X, at.Y, at.Z) * CFrame.Angles(0, math.rad(at.Turn), 0)
end

-- The frames of the three places: -Z is where the picture looks.
Fore.Perch = site(Land.Perch)
Fore.Edge = site(Land.Edge)
Fore.Ridge = site(Land.Ridge)

-- --- the perch: a mossy back of rock that breaks off in front and on the right ----------------------------

-- Blocks the rock is broken into: a number for each, how near a place is to the crack beside it, and how
-- high it lies on the block's own slant, so that every block has a flat face of its own.
local function blocks(x: number, z: number, size: number, seed: number): (number, number, number)
	local px, pz = x / size + 0.35 * noise(x * 0.6, seed, z * 0.6), z / size + 0.35 * noise(x * 0.6, seed + 5.5, z * 0.6)
	local cx, cz = math.floor(px), math.floor(pz)
	local best, second, own, slant = 9, 9, 0, 0
	for dx = -1, 1 do
		for dz = -1, 1 do
			local index = (cx + dx) * 57 + (cz + dz)
			local ox = px - (cx + dx + 0.15 + 0.7 * Shapes.Chance(seed, index, 3))
			local oz = pz - (cz + dz + 0.15 + 0.7 * Shapes.Chance(seed, index, 4))
			local away = ox * ox + oz * oz
			if away < best then
				best, second, own = away, best, index
				slant = (ox * (Shapes.Chance(seed, index, 6) - 0.5) + oz * (Shapes.Chance(seed, index, 7) - 0.5)) * size
			elseif away < second then
				second = away
			end
		end
	end
	return Shapes.Chance(seed, own, 5), math.sqrt(second) - math.sqrt(best), slant
end

function Fore.PerchHeight(x: number, z: number): number
	local away = math.sqrt(x * x + (z - 0.2) ^ 2)
	local far = smooth(0.7, 2, away)
	local tone, crack, slant = blocks(x, z, 1.7, 8)
	local small, chip, tilt = blocks(x + 7, z - 3, 0.62, 23)
	-- The edge follows the blocks, so it breaks off in corners.
	local front = -0.85 - 0.5 * (tone - 0.4) * far + 0.12 * math.max(-x, 0) * smooth(0, 5, -x)
	local right = 0.85 + 0.55 * (tone - 0.3) * far + math.max(z + 0.3, 0) * 0.14
	local over = math.max(front - z, 0) + math.max(x - right, 0)
	local top = -0.1 * math.max(z, 0) - 0.05 * math.max(-x, 0) - 0.02 * math.max(-x - 3, 0) ^ 1.5
	top += far * ((tone - 0.45) * 0.5 + slant * 0.55 - 0.22 * (1 - smooth(0, 0.13, crack))) + 0.02 * x
	-- Smaller breaks where the moss has not closed over them, most of them near the edge.
	local bare = far * (0.35 + 0.65 * smooth(0.9, 0, math.min(z - front, right - x)))
	top += bare * ((small - 0.5) * 0.16 + tilt * 0.5 - 0.07 * (1 - smooth(0, 0.14, chip)))
	top += 0.05 * noise(x * 1.7, 9.4, z * 1.7) + 0.018 * noise(x * 6, 4.1, z * 6)
	-- Down the face in steps.
	local step = over * 1.15 + 0.3 * tone + 0.25 * noise(x * 0.9, 3.1, z * 0.9)
	local whole = math.floor(step)
	local down = (whole + smooth(0.1, 0.5, step - whole)) * 2.6 + over * 0.9
	return top - (if over > 0 then math.min(down, over * 7) else 0)
end

-- --- the edge: turf that rises to a lip, and the trunk over it ---------------------------------------------

-- The trunk lies up and out over the drop: its foot, its broken end, and its radius there.
local FOOT, TIP = Vector3.new(0.1, 0.05, -0.6), Vector3.new(0.55, 3.15, -8.2)
local THICK, THIN = 0.62, 0.36
Fore.Tip = TIP

function Fore.EdgeHeight(x: number, z: number): number
	local lip = -2.6 + 0.6 * noise(x * 0.23, 5.2, 0.7) + 0.02 * x * x * 0.4
	local over = math.max(lip - z, 0)
	return 0.28 * noise(x * 0.21, 8.1, z * 0.21) + 0.07 * noise(x * 0.8, 1.6, z * 0.8) - 0.1 * math.max(z, 0) + 0.02 * math.abs(x) - over * 1.9 - 0.4 * noise(x * 0.5, 2, z * 0.5) * math.min(over, 1)
end

-- The middle of the trunk's upper side, 0 at its foot and 1 at its end.
function Fore.OnTrunk(t: number): Vector3
	local middle = FOOT:Lerp(TIP, t) + Vector3.yAxis * (0.18 * math.sin(t * math.pi))
	return middle + Vector3.new(0, (THICK + (THIN - THICK) * t) * 0.94, 0)
end

-- --- the ridge: a green back with a path beside its crest ---------------------------------------------------

local TRACK = { Vector2.new(11, 26), Vector2.new(7.4, 12), Vector2.new(5.8, 0), Vector2.new(4.9, -11), Vector2.new(3.6, -22), Vector2.new(4.2, -32), Vector2.new(8, -44) }

-- Where Tuft runs over the ridge.
Fore.Run = { Vector2.new(0.2, 4), Vector2.new(-0.6, 1.2), Vector2.new(0.6, -1.9), Vector2.new(0.3, -5) }

-- How far a place is to the right of that run, below 0 on its left.
local function besideRun(x: number, z: number): number
	local from, till = Fore.Run[1], Fore.Run[#Fore.Run]
	for index = 2, #Fore.Run do
		local here = Fore.Run[index]
		if z <= from.Y and z >= here.Y then
			till = here
			break
		elseif index < #Fore.Run then
			from = here
		end
	end
	local share = math.clamp((z - from.Y) / (till.Y - from.Y), 0, 1)
	return x - from.X - (till.X - from.X) * share
end

function Fore.RidgeHeight(x: number, z: number): number
	local crest = -1.3 - 0.075 * z + 1.1 * noise(z * 0.06, 2.2, 0.4)
	local left = math.max(crest - x, 0)
	local right = math.max(x - crest - 5, 0)
	-- The back is round where Tuft runs and soon falls away on the left, so the valley is seen past it.
	local y = 0.045 * -z - 0.06 * left * left / (1 + left * 0.05) - 0.5 * left * smooth(0.5, 4, left) + 0.02 * right
	return y + 0.35 * noise(x * 0.13, 4.4, z * 0.13) + 0.08 * noise(x * 0.6, 1.4, z * 0.6)
end

-- Spruces placed by their tops, for those that stand far down and only show the upper part.
local function spruces(at: CFrame, parent: Instance, name: string, tops: { any })
	local bed = Nature.Bed(parent, at, name)
	local plan = Plants.Kinds[Woods.Kind]
	for index, one in tops do
		local top, tall = one[1] :: Vector3, one[2] :: number
		-- `Put` gives each plant a size of its own; this takes it out again.
		local own = plan.Low + (plan.High - plan.Low) * Shapes.Chance(index, 1, 61)
		Nature.Put(bed, Woods.Kind, index, CFrame.new(top - Vector3.yAxis * tall) * CFrame.Angles(0, index * 1.9, 0), tall / Woods.TALL / own)
	end
	Nature.Flush(bed)
end

-- Firs for close by, placed by their tops: a stem, and boughs all the way down, each crown as wide as it is
-- deep there. The plant kit's spruce is made to be seen from further off and has gaps in its crown.
local function firs(at: CFrame, parent: Instance, name: string, tops: { any })
	local bed = Nature.Bed(parent, at, name)
	local b = Shapes.New(#tops * 90)
	local plan = Plants.Kinds.Bough
	for tree, one in tops do
		local top, tall = one[1] :: Vector3, one[2] :: number
		Shapes.Tube(b, {
			{ At = top - Vector3.yAxis * tall, Radius = tall * 0.021 }, { At = top - Vector3.yAxis * tall * 0.5, Radius = tall * 0.012 },
			{ At = top - Vector3.yAxis * tall * 0.12, Radius = tall * 0.004 }, { At = top + Vector3.yAxis * 0.08, Radius = 0.006 },
		}, { Sides = 8 })
		local count = math.round(36 + tall * 13)
		for index = 1, count do
			local own = tree * 211 + index
			local deep = 0.12 + (tall * 0.94 - 0.12) * ((index - 0.5 * Shapes.Chance(own, 1, 1)) / count) ^ 0.72
			local reach = (0.2 + 0.46 * deep ^ 0.86) * (0.78 + 0.36 * Shapes.Chance(own, 2, 1))
			-- The young ones on top point up, the old ones hang.
			local lift = 0.75 - 0.95 * smooth(0, tall * 0.55, deep) + 0.24 * (Shapes.Chance(own, 3, 1) - 0.5)
			local grown = plan.Low + (plan.High - plan.Low) * Shapes.Chance(own, 1, 61)
			Nature.Put(
				bed,
				"Bough",
				own,
				CFrame.new(top - Vector3.yAxis * deep) * CFrame.Angles(0, index * 2.39996 + tree, 0) * CFrame.Angles((Shapes.Chance(own, 4, 1) - 0.5) * 0.6, 0, lift),
				reach / 2.2 / grown
			)
		end
	end
	Nature.Flush(bed)
	Shapes.Part(`{name}Stems`, Shapes.Finish(b, `Valley{name}Stems`, true), Skins.Make({ Skin = "Oak", Metres = 0.9, Along = true, Relief = 1 }), at, parent)
end

-- --- building them ------------------------------------------------------------------------------------------

local function perch(origin: CFrame, parent: Instance)
	local at = origin * Fore.Perch
	Nature.Ground({
		Name = "Perch",
		Size = Vector2.new(20, 15),
		Height = function(x: number, z: number): number
			return math.max(Fore.PerchHeight(x - 5, z + 3), -14)
		end,
		Cell = 0.125,
		Paint = { "Moss", "Stone", "Turf", "CliffWarm" },
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			local moss = smooth(-0.24, 0.16, noise(x * 0.5, 3.7, z * 0.5) + 0.5 * noise(x * 1.6, 9.1, z * 1.6)) * (1 - smooth(0.35, 0.95, slope))
			-- Yellow turf in the moss, and warm rock beside the grey.
			local turf = 0.4 * smooth(-0.1, 0.3, noise(x * 0.8, 12.4, z * 0.8))
			local grey = smooth(-0.25, 0.25, noise(x * 0.6, 21.3, z * 0.6))
			return moss * (1 - turf), (1 - moss) * grey, moss * turf
		end,
		Relief = 1.4,
	}, at * CFrame.new(-5, 0, 3), parent)
	for index, one in {
		{ -4.6, -0.4, 2.2 }, { -6.3, 1.2, 3 }, { -8.4, -0.6, 3.6 }, { -3.9, 4.6, 1.4 },
	} do
		Nature.Rock("Mossy", 30 + index, one[3], at * CFrame.new(one[1], Fore.PerchHeight(one[1], one[2]) - 0.1, one[2]), parent)
	end
	local bed = Nature.Bed(parent, at, "PerchPlants")
	for index, one in {
		{ -1.55, -0.6, 1.2 }, { -2.3, 0.1, 0.9 }, { 0.92, 0.15, 0.55 }, { -3.3, 1.6, 1.1 }, { -1.9, 2.1, 0.9 }, { 0.85, 1.5, 0.6 }, { -4.2, 0.6, 1.2 },
	} do
		Nature.Put(bed, "Fern", 50 + index, CFrame.new(one[1], Fore.PerchHeight(one[1], one[2]) - 0.03, one[2]), one[3])
	end
	-- Tufts and clover where moss lies and earth can gather, none under Tuft's seat or in the way to it.
	for index = 1, 900 do
		local x, z = -8 + 9.4 * Shapes.Chance(21, index, 1), -1.6 + 5.6 * Shapes.Chance(21, index, 2)
		local seat = math.sqrt(x * x + (z + 0.25) ^ 2)
		local patch = noise(x * 0.9, 6.2, z * 0.9) + 0.5 * noise(x * 0.5, 3.7, z * 0.5)
		if seat < 0.7 or patch < 0.16 or (x > -1.9 and z > 0 and z < 2.7 and math.abs(x + z * 0.62) < 0.45) then
			continue
		end
		local y = Fore.PerchHeight(x, z)
		local slope = math.abs(Fore.PerchHeight(x + 0.12, z) - y) + math.abs(Fore.PerchHeight(x, z + 0.12) - y)
		if slope > 0.11 then
			continue
		end
		local kind = if index % 5 == 0 then "Clover" elseif index % 11 == 0 then "Daisy" else "Grass"
		Nature.Put(bed, kind, 300 + index, CFrame.new(x, y - 0.02, z) * CFrame.Angles(0, index * 2.4, 0), if kind == "Grass" then 0.62 else 0.8)
	end
	Nature.Flush(bed)
	-- One spruce stands behind the edge, clear of Tuft on the right and with its tip under the title. Others lift their tops
	-- into the picture on the right.
	firs(at, parent, "PerchFirs", {
		{ Vector3.new(0.2, 1.5, -9.2), 7.5 }, { Vector3.new(4.9, 0.95, -5.4), 6.8 }, { Vector3.new(3.7, -0.35, -5.2), 5.8 },
		{ Vector3.new(8.6, 0.7, -9.2), 8.5 }, { Vector3.new(6.6, -0.9, -7.4), 7 }, { Vector3.new(3.2, -3.2, -8.6), 7 },
		{ Vector3.new(7.4, -0.6, -4.2), 6.5 }, { Vector3.new(-6.4, -0.6, -11), 8 }, { Vector3.new(-8.2, 0.4, -13), 9 },
	})
end

-- The turf over the edge: short grass, daisies and pink flowers in drifts, lupins at the back.
local MEADOW: { Scatter.Layer } = {
	{ Kind = "Grass", Density = 15, Drift = 14, Share = 0.92, On = { Soil = 0.3 }, Follow = 0.2 },
	-- Long and short in patches: an even height would be a lawn.
	{ Kind = "TallGrass", Density = 4.5, Drift = 5, Share = 0.6, Follow = 0.15 },
	{ Kind = "GoldenGrass", Density = 3, Drift = 9, Share = 0.45, Follow = 0.2, Scale = 0.85 },
	{ Kind = "Daisy", Density = 5, Drift = 3.4, Share = 0.42, Follow = 0.2 },
	{ Kind = "Poppy", Density = 1.1, Drift = 4, Share = 0.26, Follow = 0.1 },
	{ Kind = "Lupin", Density = 1.3, Drift = 6, Share = 0.24 },
	{ Kind = "Clover", Density = 3, Drift = 5, Share = 0.4, Follow = 0.4 },
}

-- The ridge in full sun: more dry grass between the green, and flowers in loose groups with bare turf between them.
local TURF: { Scatter.Layer } = {
	{ Kind = "Grass", Density = 15, Drift = 14, Share = 0.92, On = { Soil = 0.3 }, Follow = 0.2 },
	{ Kind = "TallGrass", Density = 1.6, Drift = 5, Share = 0.4, Follow = 0.15 },
	{ Kind = "GoldenGrass", Density = 2.6, Drift = 7, Share = 0.5, Follow = 0.2, Scale = 0.75 },
	{ Kind = "Clover", Density = 3, Drift = 5, Share = 0.4, Follow = 0.4 },
}
-- Round Tuft's way, half as high: hips and feet are seen.
local LOW: { Scatter.Layer } = {
	{ Kind = "Grass", Density = 20, Drift = 14, Share = 0.94, On = { Soil = 0.3 }, Follow = 0.2, Scale = 0.48 },
	{ Kind = "GoldenGrass", Density = 3, Drift = 4, Share = 0.5, Follow = 0.2, Scale = 0.36 },
	{ Kind = "Clover", Density = 4, Drift = 3, Share = 0.5, Follow = 0.4, Scale = 0.8 },
	{ Kind = "Daisy", Density = 7, Drift = 1.6, Share = 0.4, Follow = 0.2, Scale = 0.6 },
	{ Kind = "Poppy", Density = 1, Drift = 1.8, Share = 0.3, Follow = 0.1, Scale = 0.45 },
}
local FLOWERS: { Scatter.Layer } = {
	{ Kind = "Daisy", Density = 6, Drift = 2.6, Share = 0.27, Follow = 0.2 },
	{ Kind = "Poppy", Density = 1, Drift = 3, Share = 0.14, Follow = 0.1, Scale = 0.8 },
	{ Kind = "Lupin", Density = 1.6, Drift = 4.5, Share = 0.13 },
}

-- On both sides of Tuft's track, where the lens passes close: knee-high grass and large flowers.
local HIGH: { Scatter.Layer } = {
	{ Kind = "TallGrass", Density = 16, Drift = 3, Share = 0.85, Follow = 0.1, Scale = 1 },
	{ Kind = "GoldenGrass", Density = 4, Drift = 3, Share = 0.5, Follow = 0.1, Scale = 1.1 },
	{ Kind = "Daisy", Density = 5, Drift = 1.8, Share = 0.34, Follow = 0.1, Scale = 1.9 },
	{ Kind = "Poppy", Density = 1.2, Drift = 1.8, Share = 0.2, Follow = 0.1, Scale = 1.2 },
}

local function edge(origin: CFrame, parent: Instance)
	local at = origin * Fore.Edge
	local surface = Nature.Ground({
		Name = "Edge",
		Size = Vector2.new(26, 22),
		Height = function(x: number, z: number): number
			return math.max(Fore.EdgeHeight(x, z + 5), -12)
		end,
		Cell = 0.16,
		Paint = { "Moss", "Soil", "CliffGrey", "Turf" },
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			local rock = smooth(0.55, 1, slope)
			return 0.35 * smooth(-0.1, 0.3, noise(x * 0.4, 2, z * 0.4)) * (1 - rock), 0.1, rock
		end,
	}, at * CFrame.new(0, 0, 5), parent)
	Nature.Scatter(parent, surface, MEADOW, {
		Seed = 7,
		Keep = function(x: number, z: number): number
			return if z + 5 < -2.4 then 0.1 else 1
		end,
		Focus = { Vector2.new(0, 0), Vector2.new(0, -6) },
		Near = 6,
	})
	-- The dead trunk: bark in cords, broken at its end.
	local knots: { Shapes.Knot } = {}
	for step = 0, 40 do
		local t = step / 40
		knots[step + 1] = { At = Fore.OnTrunk(t) - Vector3.yAxis * (THICK + (THIN - THICK) * t) * 0.94, Radius = THICK + (THIN - THICK) * t }
	end
	local b = Shapes.New(3000)
	Shapes.Tube(b, knots, {
		Sides = 44,
		Close = true,
		Relief = function(turn: number, along: number): number
			local x, z = math.cos(turn * 2 * math.pi), math.sin(turn * 2 * math.pi)
			local broken = math.max(along - 7.6, 0)
			return (0.5 - math.abs(noise(x * 3, along * 0.35, z * 3)) * 2) * 0.09 + 0.1 * noise(x * 1.4, along * 0.9, z * 1.4)
				- broken * 0.35 * math.max(noise(x * 2.6, 4.1, z * 2.6) + 0.25, 0)
		end,
		Paint = function(): (number, number)
			return 0.18, 0
		end,
	})
	Shapes.Part("DeadTrunk", Shapes.Finish(b, "ValleyDeadTrunk", true), Skins.Make({ Skin = "Redwood", Metres = 1.3, Along = true, Moss = 0.44, Relief = 2 }), at, parent)
	-- It lies in the grass on the right, along the ground as that is under its two ends.
	local near, far = Vector3.new(2.3, Fore.EdgeHeight(2.3, -0.7), -0.7), Vector3.new(7.6, Fore.EdgeHeight(7.6, 0.5), 0.5)
	local along = (far - near).Unit
	local across = along:Cross(Vector3.yAxis).Unit
	Nature.Log(5, at * CFrame.fromMatrix((near + far) * 0.5 - Vector3.yAxis * 0.12, along, across:Cross(along), across), parent, 5.4, 0.42)
	Nature.Rock("Boulder", 4, 4.6, at * CFrame.new(-5.2, -0.5, -2.2), parent)
	Nature.Rock("Mossy", 9, 2.2, at * CFrame.new(-2.7, -0.6, -2.6), parent)
	Nature.Rock("Mossy", 12, 1.8, at * CFrame.new(5.4, -0.2, -1.2), parent)
	local caps = Nature.Bed(parent, at, "TrunkFerns")
	for index = 1, 9 do
		local t = 0.05 + index * 0.095
		local side = if index % 2 == 0 then 1 else -1
		local foot = Fore.OnTrunk(t) + Vector3.new(side * 0.3, -0.12, 0)
		Nature.Put(caps, "Fern", 80 + index, CFrame.new(foot) * CFrame.Angles(0, index * 2.1, -side * 0.7), 0.62)
	end
	Nature.Flush(caps)
	local clumps = {}
	for index = 1, 26 do
		local t = 0.04 + 0.9 * (index + Shapes.Chance(12, index, 1)) / 27
		local side = if index % 2 == 0 then 1 else -1
		-- From the flank up to the shoulder, never where Tuft runs.
		local round = side * math.rad(48 + 40 * Shapes.Chance(12, index, 2))
		local thick = THICK + (THIN - THICK) * t
		local middle = Fore.OnTrunk(t) - Vector3.yAxis * thick * 0.94
		local out = Vector3.new(math.sin(round), math.cos(round), 0)
		clumps[index] = {
			At = CFrame.new(middle + out * thick * 1.02) * CFrame.Angles(0, 0, -round * 0.55),
			Size = 0.22 + 0.2 * Shapes.Chance(12, index, 3) ^ 2,
			Count = 2 + math.floor(Shapes.Chance(12, index, 4) * 3.5),
		}
	end
	Growth.Caps("TrunkCaps", clumps, at, parent)
	Growth.Snag(3, 4.6, at * CFrame.new(4.4, -2.6, -6.4) * CFrame.Angles(0, 0.6, -0.14), parent)
	firs(at, parent, "EdgeFirs", {
		{ Vector3.new(-6.8, 5.6, -4.4), 6.5 }, { Vector3.new(-3.6, 0.9, -8), 8 }, { Vector3.new(-9.5, 0.6, -10), 10 }, { Vector3.new(8, -1.5, -11), 9 }, { Vector3.new(5.6, -4, -13), 9 },
	})
end

local function ridge(origin: CFrame, parent: Instance)
	local at = origin * Fore.Ridge
	local surface = Nature.Ground({
		Name = "Ridge",
		Size = Vector2.new(58, 76),
		Height = function(x: number, z: number): number
			return Fore.RidgeHeight(x, z - 16)
		end,
		Cell = 0.5,
		Path = Nature.Path((function()
			local places = {}
			for _, place in TRACK do
				table.insert(places, place + Vector2.new(0, 16))
			end
			return places
		end)(), 1.7),
		Paint = { "Moss", "Soil", "Path", "Turf" },
		Weights = function(x: number, z: number): (number, number, number)
			return 0.3 * smooth(0, 0.35, noise(x * 0.2, 2, z * 0.2)), 0.06, 0
		end,
	}, at * CFrame.new(0, 0, -16), parent)
	-- Thick where the camera runs, a strip of its own. What lies beyond is thinner, and is asked for fewer places.
	local STRIP, AHEAD = Vector2.new(28, 38), 11
	local strip: any = table.clone(surface)
	strip.Size, strip.Path, strip.Frame = STRIP, nil, surface.Frame * CFrame.new(0, 0, AHEAD)
	strip.At = function(x: number, z: number): (number, Vector3)
		return surface.At(x, z + AHEAD)
	end
	strip.Shown = function(x: number, z: number): (number, number, number, number)
		return surface.Shown(x, z + AHEAD)
	end
	local STRIP_FOCUS = { Vector2.new(0, 5), Vector2.new(0, -1), Vector2.new(0, -7) }
	-- How much a place of the strip belongs to Tuft's way. `strip` begins `AHEAD` metres nearer than the surface, whose own
	-- middle is sixteen metres ahead.
	local function way(x: number, z: number): number
		local ahead = z + AHEAD - 16
		return smooth(2, 1.4, math.abs(besideRun(x, ahead))) * smooth(-9, -7, ahead)
	end
	Nature.Scatter(parent, strip, TURF, {
		Seed = 19,
		Keep = function(x: number, z: number): number
			return 1 - way(x, z)
		end,
		Focus = STRIP_FOCUS,
		Near = 9,
	})
	Nature.Scatter(parent, strip, LOW, { Seed = 29, Keep = way, Focus = STRIP_FOCUS, Near = 9 })
	Nature.Scatter(parent, surface, TURF, {
		Seed = 20,
		Density = 0.45,
		Keep = function(x: number, z: number): number
			return if math.abs(x) < STRIP.X / 2 and math.abs(z - AHEAD) < STRIP.Y / 2 then 0 else 1
		end,
	})
	Nature.Scatter(parent, surface, FLOWERS, {
		Seed = 20,
		-- Tuft's legs are seen: hardly a flower stands on its way or between it and the camera.
		Keep = function(x: number, z: number): number
			return if z > 6 then smooth(1.6, 2.8, math.abs(besideRun(x, z - 16))) else 1
		end,
		Focus = { Vector2.new(0, 16), Vector2.new(0, 6) },
		Near = 14,
	})
	Nature.Scatter(parent, strip, HIGH, {
		Seed = 23,
		Keep = function(x: number, z: number): number
			local ahead = z + AHEAD - 16
			local aside = besideRun(x, ahead)
			-- On the left the camera itself comes close to Tuft.
			local clear = if aside < 0 then 2.3 else 1.6
			return smooth(clear, clear + 0.6, math.abs(aside)) * smooth(5.4, 3.8, math.abs(aside)) * smooth(-7, -3, ahead) * smooth(8.5, 7.5, ahead)
		end,
	})
	-- The great rock beside the path: a few huge blocks with moss on top, and what has broken off them.
	local function stand(x: number, z: number, sink: number): CFrame
		return at * CFrame.new(x, Fore.RidgeHeight(x, z) - sink, z)
	end
	-- Built four times as large, so that its joints and blocks are those of a crag but large for its size.
	Peaks.Crag("RidgeRock", Vector3.zero, {
		Seed = 17, Low = -6, Sides = 190, Step = 1.1, Metres = 3.2, Moss = 0.55, Scale = 1 / 4, Skin = "Stone",
		Pillars = {
			{ X = 0, Z = 0, Radius = 22, Top = 39, Point = 12 },
			{ X = -14, Z = 7, Radius = 12, Top = 25, Point = 9 },
			{ X = 15, Z = 5, Radius = 14, Top = 31, Point = 10 },
			{ X = -3, Z = 17, Radius = 10, Top = 14, Point = 7 },
		},
	}, stand(11, -24, 0.3), parent)
	Peaks.Crag("RidgeRockBehind", Vector3.zero, {
		Seed = 23, Low = -6, Sides = 170, Step = 1.2, Metres = 3.2, Moss = 0.6, Scale = 1 / 4, Skin = "Stone",
		Pillars = {
			{ X = 0, Z = 0, Radius = 23, Top = 30, Point = 9 },
			{ X = -14, Z = 9, Radius = 13, Top = 19, Point = 8 },
			{ X = 18, Z = 3, Radius = 15, Top = 28, Point = 8 },
		},
	}, stand(22, -27, 0.3), parent)
	Nature.Rock("Boulder", 6, 3.4, stand(6.4, -16.6, 0.3), parent)
	Nature.Rock("Boulder", 11, 2.2, stand(13.4, -15.4, 0.3), parent)
	Nature.Rock("Mossy", 14, 1.3, stand(-2.6, -7.5, 0.2), parent)
	-- Two old spruces where the path goes over, and the tops of those that stand on the slope below.
	local tops = {
		{ Vector3.new(1.2, 13, -27), 11.5 }, { Vector3.new(4.6, 14, -39), 12 }, { Vector3.new(0.4, 6.4, -33), 6 }, { Vector3.new(27, 13, -24), 12 }, { Vector3.new(31, 15, -33), 14 },
	}
	-- They stand on the valley's own land, and none so high that it hides the way out over it.
	for index = 1, 48 do
		local x, z = -9 - 42 * Shapes.Chance(4, index, 2), 2 - 66 * Shapes.Chance(4, index, 1)
		local place = Fore.Ridge:PointToWorldSpace(Vector3.new(x, 0, z))
		local foot = Land.Height(place.X, place.Z) - Land.Ridge.Y - 0.5
		local tall = math.min(12 + 9 * Shapes.Chance(4, index, 4), 1.2 - 0.09 * z - foot)
		if tall > 6 then
			table.insert(tops, { Vector3.new(x, foot + tall, z), tall })
		end
	end
	-- Behind the rock, on the slope the camera looks at from Tuft's left side: two groups, with the open hill between.
	for index, one in {
		{ 33, -17, 11 }, { 36, -13, 13 }, { 37, -19, 9 }, { 41, -15, 12 }, { 35, -9, 7 }, { 44, -21, 14 },
		{ 36, 3, 8 }, { 41, 1, 12 }, { 43, 6, 10 }, { 47, 2, 14 }, { 46, -3, 9 }, { 39, 9, 7 },
	} do
		local x, z = one[1], one[2]
		local place = Fore.Ridge:PointToWorldSpace(Vector3.new(x, 0, z))
		table.insert(tops, { Vector3.new(x, Land.Height(place.X, place.Z) - Land.Ridge.Y - 0.4 + one[3], z), one[3] })
		if index % 3 == 0 then
			Nature.Rock("Mossy", 40 + index, 1.6 + index % 2, at * CFrame.new(x - 3, Land.Height(place.X - 3, place.Z) - Land.Ridge.Y - 0.3, z + 1), parent)
		end
	end
	spruces(at, parent, "RidgeSpruces", tops)
end

function Fore.Build(origin: CFrame, parent: Instance)
	perch(origin, parent)
	edge(origin, parent)
	ridge(origin, parent)
end

return Fore
