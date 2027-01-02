--!strict
-- One wheel about its own hub: axle along X with +X outwards. What turns (`Tyre`, `Rim`) is apart from what only steers
-- (`Brake`). `Blur` and `Tread` are rim and tyre as the eye sees them at speed. `Tread` looks the same however it is turned,
-- so it does not turn: the upscaler would take what goes round for the way the picture moves.

local Lettering = require(script.Parent.Lettering)
local Mesher = require(script.Parent.Mesher)
local Shape = require(script.Parent.Shape)
local Shell = require(script.Parent.Shell)

type Finish = Mesher.Finish

local Wheel = {}

local create, normalize = vector.create, vector.normalize
local OUT = create(1, 0, 0)
local R, HALF = Shape.TyreRadius, Shape.TyreWidth / 2
local SPOKES = 8
local BULGE = 0.017 -- metres that a loaded tyre swells out to each side where it stands
Wheel.Squash = 0.013 -- metres that it is pressed flat there
Wheel.Spokes = SPOKES
Wheel.RimRadius = 0.196

local TYRE: Finish = { Colour = Color3.new(0.017, 0.017, 0.018), Kind = 10, Roughness = 0.72, Mud = 1.5 }
local TREAD: Finish = { Colour = TYRE.Colour, Kind = 19, Roughness = 0.72, Mud = 1.5 }
local MARK: Finish = { Colour = Color3.new(0.4, 0.37, 0.28), Kind = 20, Roughness = 0.7, Mud = 1.1 }
local GOLD: Finish = { Colour = Color3.new(0.52, 0.33, 0.1), Kind = 14, Roughness = 0.34, Metalness = 0.55, Mud = 1.1 }
local INSIDE: Finish = { Colour = Color3.new(0.2, 0.13, 0.045), Kind = 14, Roughness = 0.5, Metalness = 0.5, Mud = 1.6 }
local SPOKE: Finish = { Colour = Color3.new(0.52, 0.33, 0.1), Kind = 11, Roughness = 0.34, Metalness = 0.55, Mud = 1.1 }
local BLUR: Finish = { Colour = Color3.new(0.52, 0.33, 0.1), Kind = 12, Roughness = 0.4, Metalness = 0.5, Mud = 1.1 }
local DISC: Finish = { Colour = Color3.new(0.36, 0.35, 0.34), Kind = 14, Roughness = 0.38, Metalness = 1, Mud = 0.2 }
local CALIPER: Finish = { Colour = Color3.new(0.5, 0.06, 0.02), Kind = 14, Roughness = 0.4, Mud = 0.6 }
local CAP: Finish = { Colour = Shell.Black.Colour, Kind = 14, Roughness = 0.4, Mud = 0.8 }
local NUT: Finish = { Colour = Shell.Steel.Colour, Kind = 20, Roughness = 0.35, Metalness = 1, Mud = 0.5 }

local function Tyre(): Mesher.Mesher
	local mesh = Mesher.new()
	-- Bead, sidewall with two steps, shoulder, crown.
	local side = {
		{ 0.196, 0.083 },
		{ 0.203, 0.094 },
		{ 0.215, 0.101 },
		{ 0.232, 0.1055 },
		{ 0.25, HALF },
		{ 0.262, HALF - 0.0002 },
		{ 0.264, HALF - 0.002 },
		{ 0.275, HALF - 0.0035 },
		{ 0.288, 0.1 },
		{ 0.299, 0.0935 },
		{ 0.3065, 0.0865 },
	}
	local profile = {}
	for _, point in side do
		table.insert(profile, { point[1], -point[2] })
	end
	for index = #side, 1, -1 do
		table.insert(profile, { side[index][1], side[index][2] })
	end
	Mesher.Lathe(mesh, vector.zero, OUT, profile, 56, TYRE)
	-- The maker's name round the outer sidewall, twice, in worn paint.
	local function Bulge(radius: number): number
		for index = 2, #side do
			local a, b = side[index - 1], side[index]
			if radius <= b[1] then
				return a[2] + (b[2] - a[2]) * (radius - a[1]) / (b[1] - a[1])
			end
		end
		return side[#side][2]
	end
	for turn, text in { "TARN", "TARN" } do
		local high = 0.03
		local long = Lettering.Width(text, high, 0.3)
		Lettering.Put(mesh, text, high, function(across, up)
			local radius = 0.2375 + up
			local angle = turn * math.pi + (across - long / 2) / 0.25
			return create(Bulge(radius) + 0.0012, math.cos(angle) * radius, -math.sin(angle) * radius)
		end, MARK, 0, 0.3)
	end
	-- Tread blocks stand on the carcass: two shoulder rows and two inner rows, staggered.
	local count = 44
	for index = 0, count - 1 do
		for row, block in { { -0.079, 0.032, 0 }, { -0.0265, 0.044, 0.5 }, { 0.0265, 0.044, 0 }, { 0.079, 0.032, 0.5 } } do
			local angle = (index + block[3]) / count * 2 * math.pi
			local up = create(0, math.cos(angle), math.sin(angle))
			local along = create(0, -math.sin(angle), math.cos(angle))
			local outer = row == 1 or row == 4
			local skew = (if row % 2 == 0 then 1 else -1) * (if outer then 0.1 else 0.32)
			local x, half = block[1], block[2] / 2
			local long = R * 2 * math.pi / count * 0.4
			local lean = if outer then math.sign(x) * 0.0035 else 0
			local function Corner(sideways: number, forwards: number, high: number): vector
				local out = R - high - (if sideways * x > 0 then math.abs(lean) else 0)
				return up * out + along * (forwards * long + sideways * half * skew) + OUT * (x + sideways * half)
			end
			local ring = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } }
			local top = {}
			for step, corner in ring do
				top[step] = Mesher.Vertex(mesh, Corner(corner[1], corner[2], 0), up, TYRE)
			end
			Mesher.Triangle(mesh, top[1], top[2], top[3])
			Mesher.Triangle(mesh, top[1], top[3], top[4])
			for step = 1, 4 do
				local a, b = ring[step], ring[step % 4 + 1]
				local face = OUT * ((a[1] + b[1]) / 2) + along * ((a[2] + b[2]) / 2)
				local one = Mesher.Vertex(mesh, Corner(a[1], a[2], 0), face, TYRE)
				local two = Mesher.Vertex(mesh, Corner(b[1], b[2], 0), face, TYRE)
				local three = Mesher.Vertex(mesh, Corner(a[1], a[2], 0.011), face, TYRE)
				local four = Mesher.Vertex(mesh, Corner(b[1], b[2], 0.011), face, TYRE)
				Mesher.Rows(mesh, { one, two }, { three, four })
			end
		end
	end
	return mesh
end

-- A sleeve just over the blocks, from shoulder to shoulder. Its rims lie in the sidewalls, or the road would show between.
local function Tread(): Mesher.Mesher
	local mesh = Mesher.new()
	local half =
		{ { 0.286, 0.0985 }, { 0.3005, 0.0989 }, { 0.312, 0.0978 }, { 0.3166, 0.095 }, { 0.317, 0.086 }, { 0.317, 0.043 }, { 0.317, 0 } }
	local profile = {}
	for _, point in half do
		table.insert(profile, { point[1], -point[2] })
	end
	for index = #half - 1, 1, -1 do
		table.insert(profile, { half[index][1], half[index][2] })
	end
	Mesher.Lathe(mesh, vector.zero, OUT, profile, 72, TREAD)
	-- The sleeve does not turn, so it can show the car's weight: its shoulders swell out over the ground.
	for index, at in mesh.Positions do
		local down = Shape.Smooth(0.72, 0.98, -at.y / math.max(vector.magnitude(create(0, at.y, at.z)), 0.01))
		mesh.Positions[index] = create(at.x * (1 + BULGE / HALF * down * Shape.Smooth(0.04, 0.09, math.abs(at.x))), at.y, at.z)
	end
	return mesh
end

-- The barrel, lip and hub, which look the same however fast they turn.
local function Hub(): Mesher.Mesher
	local mesh = Mesher.new()
	Mesher.Lathe(mesh, vector.zero, OUT, {
		{ 0.199, 0.086 },
		{ 0.2035, 0.0915 },
		{ 0.2035, 0.0955 },
		{ 0.199, 0.097 },
		{ 0.193, 0.0945 },
		{ 0.1885, 0.085 },
		{ 0.187, 0.066 },
		{ 0.1765, 0.05 },
		{ 0.176, 0.0 },
		{ 0.181, -0.06 },
		{ 0.186, -0.09 },
	}, 56, { GOLD, GOLD, GOLD, GOLD, GOLD, GOLD, GOLD, INSIDE, INSIDE, INSIDE })
	-- Its outside, between the tyre's beads.
	Mesher.Lathe(mesh, vector.zero, OUT, { { 0.19, -0.09 }, { 0.19, 0.088 } }, 28, INSIDE)
	-- Hub with a centre cap and five nuts.
	Mesher.Lathe(
		mesh,
		vector.zero,
		OUT,
		{ { 0.058, 0.02 }, { 0.056, 0.05 }, { 0.053, 0.056 }, { 0.034, 0.057 }, { 0.031, 0.054 }, { 0.03, 0.05 } },
		30,
		GOLD
	)
	Mesher.Lathe(mesh, vector.zero, OUT, { { 0.03, 0.05 }, { 0.029, 0.064 }, { 0.025, 0.068 }, { 0.0005, 0.07 } }, 24, CAP)
	for index = 0, 4 do
		local angle = index / 5 * 2 * math.pi + 0.3
		local at = create(0.052, math.cos(angle) * 0.044, math.sin(angle) * 0.044)
		Mesher.Lathe(mesh, at, OUT, { { 0.0085, 0 }, { 0.0085, 0.016 }, { 0.006, 0.0185 }, { 0.0005, 0.019 } }, 6, NUT)
	end
	return mesh
end

local function Rim(): Mesher.Mesher
	local mesh = Mesher.new()
	-- Spokes: broad at the rim, a rounded face with a hollow back, dished in to the hub.
	for spoke = 0, SPOKES - 1 do
		local angle = spoke / SPOKES * 2 * math.pi
		local up = create(0, math.cos(angle), math.sin(angle))
		local along = create(0, -math.sin(angle), math.cos(angle))
		local section = {
			{ -1, -0.03 },
			{ -1, -0.009 },
			{ -0.93, -0.0025 },
			{ -0.75, 0 },
			{ 0, 0.0018 },
			{ 0.75, 0 },
			{ 0.93, -0.0025 },
			{ 1, -0.009 },
			{ 1, -0.03 },
		}
		Mesher.Grid(
			mesh,
			12,
			#section,
			function(row, column)
				local point = section[math.round(column * (#section - 1)) + 1]
				local r = 0.046 + (0.189 - 0.046) * row
				local half = 0.0145
					+ 0.003 * (row - 0.4) ^ 2
					+ 0.013 * Shape.Smooth(0.72, 1, row)
					+ 0.007 * (1 - Shape.Smooth(0, 0.22, row))
				local face = 0.055 + 0.019 * Shape.Smooth(0.05, 0.95, row)
				return up * r + along * (half * point[1]) + OUT * (face + point[2])
			end,
			SPOKE,
			function(at)
				return OUT + along * vector.dot(at, along) * 60
			end
		)
	end
	return mesh
end

local function Blur(): Mesher.Mesher
	local mesh = Mesher.new()
	Mesher.Grid(mesh, 10, 57, function(row, column)
		local angle = column * 2 * math.pi
		local r = 0.046 + (0.189 - 0.046) * row
		-- In front of the spokes by more than their own bow.
		return create(0.0595 + 0.019 * Shape.Smooth(0.05, 0.95, row), math.cos(angle) * r, math.sin(angle) * r)
	end, BLUR, OUT, true)
	return mesh
end

local function Brake(): Mesher.Mesher
	local mesh = Mesher.new()
	Mesher.Lathe(mesh, vector.zero, OUT, {
		{ 0.05, -0.012 },
		{ 0.143, -0.012 },
		{ 0.144, -0.011 },
		{ 0.144, 0.011 },
		{ 0.143, 0.012 },
		{ 0.09, 0.012 },
		{ 0.09, 0.018 },
		{ 0.06, 0.018 },
	}, 40, DISC)
	Mesher.Lathe(mesh, create(-0.1, 0, 0), OUT, { { 0.05, 0 }, { 0.055, 0.02 }, { 0.055, 0.1 }, { 0.06, 0.118 } }, 16, Shell.Under)
	-- Caliper behind the axle.
	local corners = {}
	for index = 0, 5 do
		local angle = math.rad(-32 + index * 12.8)
		table.insert(corners, { math.cos(angle) * 0.155, math.sin(angle) * 0.155 })
	end
	for index = 5, 0, -1 do
		local angle = math.rad(-28 + index * 11.2)
		table.insert(corners, { math.cos(angle) * 0.1, math.sin(angle) * 0.1 })
	end
	Mesher.Slab(mesh, create(0.004, 0, 0), create(0, 0, -1) * -1, create(0, 1, 0), corners, 0.066, 0.006, CALIPER)
	return mesh
end

function Wheel.Meshes(): Shell.Parts
	return { Tyre = Tyre(), Tread = Tread(), Hub = Hub(), Rim = Rim(), Blur = Blur(), Brake = Brake() }
end

return Wheel
