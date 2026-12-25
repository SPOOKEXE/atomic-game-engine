--!strict
-- The arch of roots that the sea has taken: one great limb from bank to bank, thinner ones that wind round it and
-- run into the ground, broken spikes, and threads that hang from below.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Arch = {}

local Chance = Shapes.Chance
-- Knots along the great limb.
local STEPS = 78

-- The places between knots, on one smooth line.
local function Smoothed(places: { Vector3 }, widths: { number }, steps: number, wander: number, seed: number): { Shapes.Knot }
	local line = Spline.new(places)
	local knots: { Shapes.Knot } = {}
	for step = 0, steps do
		local t = step / steps
		local index = t * (#widths - 1)
		local low = math.min(math.floor(index), #widths - 2)
		local part = index - low
		local width = widths[low + 1] + (widths[low + 2] - widths[low + 1]) * part * part * (3 - 2 * part)
		local at = line:PositionAtDistance(line.Length * t)
		local off = Vector3.new(math.noise(t * 6, seed, 0.5), math.noise(t * 6, seed, 9.5), math.noise(t * 6, seed, 4.5)) * wander
		knots[step + 1] = { At = at + off, Radius = width }
	end
	return knots
end

-- Twisted wood: ridges that run along it and turn round it.
local function Gnarl(seed: number, deep: number): (number, number, number) -> number
	return function(turn, along)
		local round = turn * 6.2831853 + along * 0.55
		local x, z = math.cos(round), math.sin(round)
		return deep * (math.noise(x * 2.1 + seed, along * 0.35, z * 2.1) * 0.9 + math.noise(x * 5.2, along * 0.9 + seed, z * 5.2) * 0.5 + math.noise(x * 9, along * 2.6 + seed, z * 9) * 0.25)
	end
end

-- Builds the arch and answers places on its under side, in the arch's space, where things may hang.
-- Also places on its back, where things may grow.
function Arch.Build(at: CFrame, parent: Instance): ({ Vector3 }, { Vector3 })
	local b = Shapes.New(12000)
	local main = Smoothed({
		Vector3.new(-6.6, -0.6, 0.6), Vector3.new(-5.4, 1.5, 0.3), Vector3.new(-3.6, 3.5, 0), Vector3.new(-0.8, 4.65, -0.2),
		Vector3.new(2.3, 4.35, 0), Vector3.new(4.5, 3.1, 0.2), Vector3.new(6, 1.5, 0.2), Vector3.new(7, -0.6, 0.4),
	}, { 1.05, 0.82, 0.68, 0.62, 0.66, 0.78, 0.9, 1.2 }, STEPS, 0.3, 2)
	local function wood(seed: number, sides: number, deep: number): Shapes.Tube
		return {
			Sides = sides,
			Close = true,
			Relief = Gnarl(seed, deep),
			Paint = function(turn, along)
				return 0.12 + 0.25 * math.noise(along * 0.6, turn * 5, seed), 0
			end,
		}
	end
	Shapes.Tube(b, main, wood(1, 26, 0.24))
	-- Roots that leave the limb and go to the ground, each with where it starts, where it bends and where it ends.
	local roots = {
		{ Vector3.new(4.9, 2.9, 0.3), Vector3.new(4.1, 1.6, 1.0), Vector3.new(4.5, -0.4, 1.6), 0.34 },
		{ Vector3.new(5.8, 2.0, 0), Vector3.new(4.9, 0.9, -1.2), Vector3.new(4.2, -0.4, -2.0), 0.3 },
		{ Vector3.new(-4.8, 2.4, 0.2), Vector3.new(-4.0, 1.1, 1.0), Vector3.new(-4.3, -0.4, 1.8), 0.32 },
		{ Vector3.new(-5.5, 1.6, 0), Vector3.new(-5.9, 0.9, -1.4), Vector3.new(-5.2, -0.4, -2.4), 0.36 },
		{ Vector3.new(-1.5, 4.9, 0.1), Vector3.new(0.4, 5.35, 0.5), Vector3.new(2.9, 4.5, 0.55), 0.24 },
		{ Vector3.new(-6.6, 1.2, 0.6), Vector3.new(-7.6, 2.6, 0.2), Vector3.new(-9.4, 3.4, -0.5), 0.36 },
		{ Vector3.new(6.4, 1.6, 0.2), Vector3.new(7.8, 2.4, 0.4), Vector3.new(9.6, 2.2, 0.2), 0.42 },
	}
	for index, root in roots do
		local from, bend, to, width = root[1] :: Vector3, root[2] :: Vector3, root[3] :: Vector3, root[4] :: number
		Shapes.Tube(b, Smoothed({ from, bend, to }, { width, width * 0.8, width * 0.7 }, 14, 0.3, index * 3), wood(index + 4, 11, width * 0.4))
	end
	-- Broken spikes, below and towards us.
	local spikes = {
		{ Vector3.new(1.4, 4.4, 0.1), Vector3.new(1.7, 3.7, 0.3), Vector3.new(1.62, 2.95, 0.35), 0.17 },
		{ Vector3.new(-2.5, 4.0, 0), Vector3.new(-2.3, 3.5, 0.3), Vector3.new(-2.5, 3.1, 0.35), 0.1 },
		{ Vector3.new(4.7, 1.7, 0.8), Vector3.new(3.6, 1.65, 1.1), Vector3.new(2.9, 2.3, 1.2), 0.2 },
		{ Vector3.new(4.4, 1.3, 0.9), Vector3.new(3.4, 0.95, 1.4), Vector3.new(2.75, 0.75, 1.5), 0.14 },
		{ Vector3.new(3.9, 4.0, 0), Vector3.new(4.4, 4.9, 0.1), Vector3.new(4.1, 5.8, 0.2), 0.16 },
		{ Vector3.new(-3.6, 3.9, 0), Vector3.new(-4.2, 4.6, 0.2), Vector3.new(-5.1, 4.9, 0.3), 0.13 },
	}
	for index, spike in spikes do
		local from, bend, to, width = spike[1] :: Vector3, spike[2] :: Vector3, spike[3] :: Vector3, spike[4] :: number
		Shapes.Tube(b, Smoothed({ from, bend, to }, { width, width * 0.6, 0.012 }, 9, 0.12, index * 7 + 1), wood(index + 20, 8, width * 0.35))
	end
	-- Threads that hang from below, thickest in the middle of the arch's shoulders.
	local hang: { Vector3 } = {}
	for index = 1, 90 do
		local t = 0.2 + 0.62 * Chance(3, index, 1)
		local knot = main[math.floor(t * STEPS) + 1]
		local from = knot.At + Vector3.new((Chance(3, index, 2) - 0.5) * 0.3, -knot.Radius * 0.8, (Chance(3, index, 3) - 0.5) * knot.Radius)
		if index % 5 < 3 then
			table.insert(hang, from)
		end
		local long = 0.35 + 1.3 * Chance(3, index, 4) ^ 2
		local drift = Vector3.new(Chance(3, index, 5) - 0.5, 0, Chance(3, index, 6) - 0.5) * 0.5
		Shapes.Tube(b, {
			{ At = from + Vector3.yAxis * 0.15, Radius = 0.022 },
			{ At = from - Vector3.yAxis * long * 0.5 + drift * 0.5, Radius = 0.013 },
			{ At = from - Vector3.yAxis * long + drift, Radius = 0.004 },
		}, { Sides = 4 })
	end
	local shape = Shapes.Finish(b, "SeaArch", true)
	Shapes.Part("Arch", shape, Nature.Material("BarkOak", { Tint = Color3.new(0.62, 0.6, 0.5), Moss = 0.3, Metres = 1.3, Relief = 1.6 }), at, parent)
	local back: { Vector3 } = {}
	for index = 1, 60 do
		local knot = main[math.floor((0.08 + 0.84 * Chance(4, index, 1)) * STEPS) + 1]
		local lean = (Chance(4, index, 2) - 0.5) * 1.5
		back[index] = knot.At + Vector3.new(0, math.cos(lean), math.sin(lean)) * knot.Radius * 0.97
	end
	return hang, back
end

return Arch
