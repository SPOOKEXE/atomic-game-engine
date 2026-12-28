--!strict
--!native
-- The yellow gantry of shot 3, a work platform on a boom off the near end of the station, with
-- a caged lamp and a box for the tether on its rail. Its origin is the floor under the
-- astronaut, who looks to -Z over the rail.
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)
local Stock = require(script.Parent.Stock)

type Batch = Kit.Batch
local S, M = Kit.Shape, Kit.Mark
local v3, C = Vector3.new, CFrame.new
local rad = math.rad

local Gantry = {}

-- Where the hand of `GripRail` finds the rail: 0.97 of leg and 0.10 above the hips.
local RAIL_Y, RAIL_Z = 1.07, -0.44
local LEFT, RIGHT = -1.15, 1.05
-- The tether box stands on the rail between the hand and the corner, turned to the lens over the
-- right shoulder: under the rail the body or the edge of the picture hides it.
local BOX = C(0.72, RAIL_Y + 0.15, RAIL_Z) * CFrame.Angles(0, rad(24), 0) * CFrame.Angles(rad(-14), 0, 0)
-- The hook on the rail beside it: where it holds, the way it is pulled, and where the line begins.
local HOLD, PULL = v3(RIGHT - 0.1, RAIL_Y, RAIL_Z), v3(0.42, 0.72, -0.5).Unit
local KNOT = HOLD + PULL * 0.175

local function rig(batch: Batch)
	local random = batch.Random
	-- The rail: a round frame of thick pipe with worn paint, clamps where pieces join.
	Kit.Piece(batch)
	S.Pipe(batch, "Yellow", { v3(LEFT, -0.9, RAIL_Z), v3(LEFT, RAIL_Y, RAIL_Z), v3(RIGHT, RAIL_Y, RAIL_Z), v3(RIGHT, -0.9, RAIL_Z) }, 0.023, { Bend = 0.13 })
	Kit.Piece(batch)
	S.Pipe(batch, "Yellow", { v3(LEFT, 0.55, RAIL_Z), v3(RIGHT, 0.55, RAIL_Z) }, 0.018)
	Kit.Piece(batch)
	S.Pipe(batch, "Yellow", { v3(RIGHT, 0.98, RAIL_Z), v3(RIGHT, 0.98, 1.9) }, 0.021)
	S.Pipe(batch, "Yellow", { v3(RIGHT, 0.5, RAIL_Z), v3(RIGHT, 0.5, 1.9) }, 0.017)
	S.Pipe(batch, "Yellow", { v3(RIGHT, 0, 1.2), v3(RIGHT, 0.98, 1.2) }, 0.02)
	for _, x in { -0.75, -0.42, 0.55 } do
		S.Collar(batch, "Metal", v3(x, RAIL_Y, RAIL_Z), Vector3.xAxis, 0.023, 0.034)
	end
	for _, place in { v3(LEFT, 0.55, RAIL_Z), v3(RIGHT, 0.55, RAIL_Z), v3(LEFT, 0.1, RAIL_Z), v3(RIGHT, 0.1, RAIL_Z) } do
		S.Collar(batch, "Metal", place, Vector3.yAxis, 0.024, 0.07)
		S.Screw(batch, "Aluminium", C(place + v3(0, 0, 0.034)), 0.009)
	end
	-- The floor: open grating in a frame, over two beams that go back to the boom.
	Kit.Piece(batch)
	local floor = S.FlatPatch(CFrame.fromMatrix(v3((LEFT + RIGHT) / 2, 0, 0.62), Vector3.xAxis, -Vector3.zAxis, Vector3.yAxis), RIGHT - LEFT, 2.3)
	S.Ground(batch, "Grating", floor)
	S.Ground(batch, "Grating", S.FlatPatch(CFrame.fromMatrix(v3((LEFT + RIGHT) / 2, -0.03, 0.62), -Vector3.xAxis, -Vector3.zAxis, -Vector3.yAxis), RIGHT - LEFT, 2.3))
	for _, x in { LEFT, RIGHT } do
		S.Box(batch, "Metal", C(x, -0.03, 0.62), v3(0.06, 0.09, 2.36), 0.01)
		S.Box(batch, "Metal", C(x * 0.6, -0.12, 0.7), v3(0.1, 0.12, 3.2), 0.015)
	end
	for _, z in { RAIL_Z - 0.06, 0.62, 1.8 } do
		S.Box(batch, "Metal", C((LEFT + RIGHT) / 2, -0.03, z), v3(RIGHT - LEFT, 0.09, 0.06), 0.01)
	end
	Kit.Piece(batch)
	S.Box(batch, "Hazard", C((LEFT + RIGHT) / 2, 0.045, RAIL_Z - 0.02), v3(RIGHT - LEFT - 0.05, 0.09, 0.012), 0.003)
	S.Truss(batch, "Metal", v3(-0.2, -0.4, 0.9), v3(-1.6, -7, 3.2), 0.7, { Radius = 0.04 })
	-- The caged lamp on the corner of the rail.
	local lamp = v3(LEFT + 0.17, RAIL_Y + 0.045, RAIL_Z)
	Kit.Piece(batch)
	S.Box(batch, "Metal", C(lamp), v3(0.13, 0.05, 0.1), 0.008)
	S.Cylinder(batch, "Metal", C(lamp + v3(0, 0.045, 0)), 0.052, 0.045, { Sides = 24 })
	for ring = 0, 5 do
		S.Cylinder(batch, "LampAmber", C(lamp + v3(0, 0.082 + ring * 0.021, 0)), 0.036, 0.016, { Sides = 20, Bevel = 0.005 })
	end
	S.Cylinder(batch, "Metal", C(lamp + v3(0, 0.225, 0)), 0.05, 0.03, { Sides = 24, Top = 0.036, Bevel = 0.005 })
	S.Cylinder(batch, "Metal", C(lamp + v3(0, 0.245, 0)), 0.022, 0.02, { Sides = 16 })
	for bar = 0, 7 do
		local angle = bar / 8 * math.pi * 2
		local out = v3(math.cos(angle), 0, math.sin(angle)) * 0.05
		S.Pipe(batch, "Metal", { lamp + out + v3(0, 0.05, 0), lamp + out + v3(0, 0.222, 0) }, 0.0035, { Sides = 6 })
	end
	local hook: { Vector3 } = {}
	for step = 0, 10 do
		local angle = step / 10 * math.pi
		table.insert(hook, lamp + v3(math.cos(angle) * 0.02, 0.255 + math.sin(angle) * 0.03, 0))
	end
	S.Pipe(batch, "Aluminium", hook, 0.004)
	-- The tether box, its screen in a steel frame under a small hood.
	Kit.Piece(batch)
	S.Box(batch, "Black", BOX, v3(0.27, 0.2, 0.07), 0.012)
	S.Panel(batch, "Aluminium", BOX * C(0, 0, 0.035), 0.25, 0.18, { Depth = 0.008, Screws = 0.2, ScrewSize = 0.006 })
	S.Plate(batch, "Black", S.FlatPatch(BOX * C(0, 0.006, 0.0432), 0.21, 0.13), 0, 0, 0.21, 0.13, 0.003, 0.001)
	S.Box(batch, "Yellow", BOX * C(0, 0.105, 0.03), v3(0.27, 0.012, 0.1), 0.003)
	for _, x in { -0.09, 0.09 } do
		local foot = BOX:PointToWorldSpace(v3(x, -0.09, -0.01))
		S.Pipe(batch, "Metal", { foot, v3(foot.X, RAIL_Y, RAIL_Z) }, 0.012)
		S.Collar(batch, "Metal", v3(foot.X, RAIL_Y, RAIL_Z), Vector3.xAxis, 0.023, 0.03)
	end
	S.Cable(batch, "Rubber", { BOX:PointToWorldSpace(v3(-0.12, -0.07, -0.03)), v3(0.5, RAIL_Y - 0.09, RAIL_Z - 0.05), v3(0.42, RAIL_Y - 0.3, RAIL_Z - 0.02), v3(0.4, 0.55, RAIL_Z) }, 0.007)
	-- A mast beside the platform with two canisters.
	Kit.Piece(batch)
	S.Pipe(batch, "Metal", { v3(LEFT - 0.32, -0.6, RAIL_Z - 0.25), v3(LEFT - 0.4, 2.7, RAIL_Z - 0.3) }, 0.036)
	for index, y in { 1.72, 1.2 } do
		local at = v3(LEFT - 0.25, y, RAIL_Z - 0.18)
		Kit.Piece(batch)
		S.Cylinder(batch, "Metal", C(at), 0.062, 0.2, { Sides = 24, Bevel = 0.008 })
		S.Cylinder(batch, "Black", C(at + v3(0, 0.11, 0)), 0.066, 0.03, { Sides = 24, Bevel = 0.006 })
		S.Box(batch, "White", C(at + v3(0.01, -0.02, 0.0625)), v3(0.05, 0.04, 0.003), 0.001)
		S.Box(batch, "Metal", C(at + v3(-0.07, 0, -0.03)), v3(0.08, 0.05, 0.04), 0.006)
		S.Cable(batch, "Rubber", { at + v3(0, -0.1, 0), at + v3(0.03, -0.18, 0.02), at + v3(-0.09, -0.2 - index * 0.02, -0.06) }, 0.007)
	end
	S.Pipe(batch, "Yellow", { v3(LEFT, 0.78, RAIL_Z), v3(LEFT - 0.36, 0.7, RAIL_Z - 0.27) }, 0.02)
	-- Cables strapped along the lower rail.
	for wire = 0, 2 do
		local line: { Vector3 } = {}
		for step = 0, 6 do
			table.insert(line, v3(LEFT + (RIGHT - LEFT) * step / 6, 0.525 - 0.012 * wire, RAIL_Z + 0.02 + random:NextNumber(-0.004, 0.012)))
		end
		S.Cable(batch, if wire == 1 then "Copper" else "Rubber", line, 0.006, 0.012)
	end
	M.Label(batch, S.FlatPatch(C(0.62, 0.55, RAIL_Z + 0.02), 0.4, 0.06), 0.2, 0.03, "CLIP ON", { Height = 0.024, Plate = "Yellow" })
end

-- Where the paint of the rail is knocked off: round the clamps, under the hand and at the hook.
-- Each flake is two thin skins on the pipe, old primer and in the middle of it bare steel.
local CHIPS = { Black = Stock.Shade(74, 54, 42), Metal = Stock.Shade(176, 172, 164) }
local function chips(batch: Batch)
	local random = batch.Random
	local function skin(surface: string, x: number, turn: number, long: number, wide: number, high: number, shape: { number })
		local bag = Mesh.Bag(batch, surface)
		local function put(along: number, round: number): number
			local angle = turn + round / 0.023
			local out = v3(0, math.cos(angle), math.sin(angle))
			return Mesh.Vertex(bag, v3(x + along, RAIL_Y, RAIL_Z) + out * (0.023 + high), out, along, round, batch.Seed, 0.5, 0)
		end
		local middle, first = put(0, 0), bag.VertexCount
		for corner, reach in shape do
			local angle = corner / #shape * math.pi * 2
			put(math.cos(angle) * long * reach, math.sin(angle) * wide * reach)
		end
		for corner = 0, #shape - 1 do
			Mesh.Triangle(bag, middle, first + (corner + 1) % #shape, first + corner)
		end
	end
	-- Middle, how far to both sides, how many, and how long the longest are: a palm wears long ones.
	for _, place in { { 0.41, 0.15, 16, 0.024 }, { 0.55, 0.045, 9, 0.012 }, { 0.72, 0.13, 12, 0.014 }, { 0.93, 0.06, 7, 0.016 }, { -0.42, 0.06, 6, 0.014 } } do
		for _ = 1, place[3] do
			Kit.Piece(batch)
			local x, turn = place[1] + random:NextNumber(-1, 1) * place[2], random:NextNumber(-0.5, 1.9)
			local size = random:NextNumber(0.25, 1) ^ 1.5
			local long, wide = place[4] * size, random:NextNumber(0.004, 0.011) * (0.4 + 0.6 * size)
			local shape = {}
			for corner = 1, 10 do
				shape[corner] = random:NextNumber(0.35, 1.3)
			end
			skin("Black", x, turn, long, wide, 0.0008, shape)
			skin("Metal", x, turn, long * 0.72, wide * 0.68, 0.0013, shape)
		end
	end
end

-- The words on the box glow by themselves, and light its frame a little by a thin line round them.
local function words(batch: Batch)
	local face = S.FlatPatch(BOX * C(0, 0.006, 0.0465), 0.21, 0.13)
	M.Text(batch, face, 0.105, 0.098, "TETHER", { Height = 0.03, Ink = "LampGreen" })
	M.Text(batch, face, 0.105, 0.058, "LOCKED", { Height = 0.03, Ink = "LampGreen" })
	M.Band(batch, "LampGreen", face, 0.02, 0.018, 0.16, 0.03)
	for _, edge in { { 0.006, 0.006, 0.204, 0.0085 }, { 0.006, 0.1215, 0.204, 0.124 }, { 0.006, 0.006, 0.0085, 0.124 }, { 0.2015, 0.006, 0.204, 0.124 } } do
		M.Band(batch, "LampGreen", face, edge[1], edge[2], edge[3], edge[4])
	end
end

-- The steel hook round the rail that the loose line is on, pulled up and out by it.
local function clip(batch: Batch)
	local wide = PULL:Cross(v3(0.9, 0, 0.45)).Unit
	local loop: { Vector3 } = {}
	for step = 0, 18 do
		local angle = step / 18 * math.pi * 2
		table.insert(loop, HOLD + PULL * (0.052 + math.cos(angle) * 0.082) + wide * math.sin(angle) * (0.043 - 0.008 * math.cos(angle)))
	end
	Kit.Piece(batch)
	S.Pipe(batch, "Aluminium", loop, 0.0085, { Bend = 0.008, Caps = false, Sides = 10 })
	-- The sleeve that locks its gate, the swivel, and the sewn end of the line.
	local side = HOLD + PULL * 0.052 + wide * 0.043
	S.Pipe(batch, "Orange", { side - PULL * 0.024, side + PULL * 0.024 }, 0.0125, { Sides = 12 })
	Kit.Piece(batch)
	S.Pipe(batch, "Metal", { HOLD + PULL * 0.128, HOLD + PULL * 0.158 }, 0.016, { Sides = 14 })
	S.Pipe(batch, "White", { HOLD + PULL * 0.156, KNOT, KNOT + PULL * 0.05 }, 0.0115, { Sides = 10 })
end

-- Points of the loose line at a moment: from the hook out into the dark, waving slowly.
local LINE = 14
local function loose(seconds: number): { Vector3 }
	local points: { Vector3 } = {}
	for step = 0, LINE do
		local t = step / LINE
		local sway = t * t
		-- It leaves the hook the way it pulls, and bends only further out.
		table.insert(points, KNOT + PULL * math.min(t * 1.4, 0.35) + v3(
			t * 0.9 * t + math.sin(t * 6.4 + seconds * 0.4) * 0.5 * sway,
			-math.sin(t * 4.4 + seconds * 0.3) * 0.55 * sway + sway * 0.4,
			-t * 3.4 + math.sin(t * 6 + seconds * 0.42) * 0.3 * sway
		))
	end
	return points
end
Gantry.Loose = loose

export type Built = { Line: { BasePart }, Parts: { [BasePart]: CFrame }, Origin: CFrame }

-- A line that moves is short tubes end to end, as a mesh would have to be sent to the card anew for each picture.
function Gantry.Tubes(name: string, parent: Instance, count: number, radius: number, colour: Color3): { BasePart }
	local parts: { BasePart } = {}
	for index = 1, count do
		local part = Instance.new("Part")
		part.Name = name
		part.Shape = Enum.PartType.Cylinder
		part.Anchored, part.CanCollide, part.CanQuery, part.CanTouch = true, false, false, false
		part.Size = Vector3.one * radius * 2
		part.Color = colour
		part.Parent = parent
		parts[index] = part
	end
	return parts
end

-- Lays tubes along places, smoothly between them.
function Gantry.Lay(parts: { BasePart }, points: { Vector3 }, origin: CFrame)
	local count = #parts
	local function at(share: number): Vector3
		local place = share * (#points - 1)
		local index = math.min(math.floor(place) + 1, #points - 1)
		local t = place - (index - 1)
		local b, c = points[index], points[index + 1]
		local a, d = points[index - 1] or b * 2 - c, points[index + 2] or c * 2 - b
		return 0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t)
	end
	local from = at(0)
	for index, part in parts do
		local to = at(index / count)
		local way = to - from
		local long = math.max(way.Magnitude, 1e-4)
		local side = if math.abs(way.Unit.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis
		-- A little longer than the step, so no gap opens at a bend.
		part.Size = v3(part.Size.X, long * 1.12, part.Size.Z)
		part.CFrame = origin * CFrame.lookAt((from + to) / 2, to, side) * CFrame.Angles(math.pi / 2, 0, 0)
		from = to
	end
end

function Gantry.Stock(): Stock.Item
	return Stock.Group({
		{ Item = Stock.Make("Gantry", rig, { Detail = 1, Seed = 51 }), At = CFrame.identity },
		{ Item = Stock.Make("GantryChips", chips, { Detail = 1, Seed = 54, Near = true, Paint = CHIPS }), At = CFrame.identity },
		{ Item = Stock.Make("GantryWords", words, { Detail = 1, Seed = 52 }), At = CFrame.identity },
		{ Item = Stock.Make("GantryClip", clip, { Detail = 1, Seed = 53 }), At = CFrame.identity },
	})
end

-- Puts the gantry up, once Stock.Finish has made its parts.
function Gantry.Build(parent: Instance, origin: CFrame, stock: Stock.Item): Built
	local parts = Stock.Put(stock, parent, origin)
	local lamp = Kit.Lamp(parent, origin * C(LEFT + 0.17, RAIL_Y + 0.34, RAIL_Z), Color3.fromRGB(255, 164, 70), 1.1, 3, { Name = "GantryLamp" })
	parts[lamp.Parent :: BasePart] = CFrame.identity
	local line = Gantry.Tubes("LooseLine", parent, 56, 0.007, Stock.Shade(126, 113, 92))
	for _, part in line do
		parts[part] = CFrame.identity
	end
	return { Line = line, Parts = parts, Origin = origin }
end

function Gantry.Step(self: Built, seconds: number)
	Gantry.Lay(self.Line, loose(seconds), self.Origin)
end

return Gantry
