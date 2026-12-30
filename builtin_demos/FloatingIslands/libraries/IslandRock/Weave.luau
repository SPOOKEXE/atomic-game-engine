--!strict
--!native
-- The leaves of ivy as meshes for a `FoliageField`: a mat that lies on rock, and strands that hang off it. Each leaf is
-- one square whose outline and veins the engine draws by its tissue, see docs/engine/FOLIAGE.md.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Weave = {}

-- Position, normal, coordinates, then colour with how open it is, then lean, shake, phase and tissue.
local STRIDE = 64
local LEAF, STEM = 1.06, 0.3

type Cloth = { Bytes: buffer, Order: buffer, Points: number, Corners: number }

local function cloth(leaves: number): Cloth
	return { Bytes = buffer.create(leaves * 4 * STRIDE), Order = buffer.create(leaves * 6 * 4), Points = 0, Corners = 0 }
end

local function point(b: Cloth, at: Vector3, normal: Vector3, u: number, v: number, colour: Vector3, open: number, lean: number, shake: number, phase: number, tissue: number)
	local o = b.Points * STRIDE
	for index, value in { at.X, at.Y, at.Z, normal.X, normal.Y, normal.Z, u, v, colour.X, colour.Y, colour.Z, open, lean, shake, phase, tissue } do
		buffer.writef32(b.Bytes, o + (index - 1) * 4, value)
	end
	b.Points += 1
end

-- A leaf from its stalk at `foot` along `way`, flat across `normal`.
local function leaf(b: Cloth, foot: Vector3, way: Vector3, normal: Vector3, long: number, colour: Vector3, open: number, lean: number, phase: number, tissue: number)
	local side = way:Cross(normal).Unit * long * 0.5
	local first = b.Points
	local tip = foot + way * long
	point(b, foot - side, normal, 0, 0, colour * 0.75, open * 0.8, lean, 0.004, phase, tissue)
	point(b, foot + side, normal, 1, 0, colour * 0.75, open * 0.8, lean, 0.004, phase, tissue)
	point(b, tip + side, normal, 1, 1, colour, open, lean, 0.02, phase, tissue)
	point(b, tip - side, normal, 0, 1, colour, open, lean, 0.02, phase, tissue)
	for index, corner in { 0, 1, 2, 0, 2, 3 } do
		buffer.writeu32(b.Order, (b.Corners + index - 1) * 4, first + corner)
	end
	b.Corners += 6
end

local function finish(b: Cloth, name: string): string
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	local points, order = buffer.create(b.Points * STRIDE), buffer.create(b.Corners * 4)
	buffer.copy(points, 0, b.Bytes, 0, b.Points * STRIDE)
	buffer.copy(order, 0, b.Order, 0, b.Corners * 4)
	local taken = mesh:SetGeometryFromBuffer({
		VertexCount = b.Points, IndexFormat = "u32", Stride = STRIDE,
		Position = 0, Normal = 12, UV = 24, Attribute0 = 32, Attribute1 = 48,
	}, points, order)
	assert(taken, `{name}: the mesh was refused`)
	return mesh.ContentId
end

-- Dark old leaves and light young ones, linear light.
local OLD, YOUNG = Vector3.new(0.034, 0.072, 0.018), Vector3.new(0.095, 0.165, 0.034)

-- A mat a metre across that lies on the plane of X and Z and runs down along +Z. Leaves lie over each other as shingles.
function Weave.Mat(seed: number, leaves: number, long: number, tissue: number?): string
	local random = Random.new(seed)
	local b = cloth(leaves)
	for index = 1, leaves do
		local angle, out = random:NextNumber(0, 2 * math.pi), math.sqrt(random:NextNumber()) * 0.62
		local foot = Vector3.new(math.cos(angle) * out, 0, math.sin(angle) * out * 1.25)
		-- Thickest in its middle.
		foot += Vector3.yAxis * (0.03 + random:NextNumber(0, 0.2) * (1 - out))
		local turn = random:NextNumber(-1, 1)
		local lift = random:NextNumber(0.1, 0.75)
		local way = Vector3.new(math.sin(turn), lift * 0.35, math.cos(turn)).Unit
		local up = (Vector3.yAxis + Vector3.new(random:NextNumber(-0.5, 0.5), 0, lift * 0.8 - 0.2))
		up = (up - way * up:Dot(way)).Unit
		local young = random:NextNumber() ^ 2
		leaf(b, foot, way, up, long * random:NextNumber(0.7, 1.25), OLD:Lerp(YOUNG, young), 0.55 + 0.45 * foot.Y / 0.23, 0.01, random:NextNumber(), tissue or LEAF)
	end
	return finish(b, `IvyMat{seed}`)
end

-- Some cords that hang `drop` metres from the plane of X and Z, +Z away from the rock. Leaves sit on both sides and
-- get smaller to the end.
function Weave.Strand(seed: number, drop: number, cords: number, apart: number, long: number, tissue: number?): string
	local random = Random.new(seed)
	local b = cloth(math.ceil(cords * (drop / apart + 2)) + cords * math.ceil(drop) * 2)
	for _ = 1, cords do
		local own = drop * random:NextNumber(0.45, 1)
		local x, z = random:NextNumber(-0.55, 0.55), random:NextNumber(0, 0.25)
		local sway, phase = random:NextNumber(-0.12, 0.12), random:NextNumber()
		local function on(down: number): Vector3
			return Vector3.new(x + sway * down * 0.5 + 0.05 * math.sin(down * 2.1 + phase * 9), -down, z + 0.12 * math.min(down, 1) + 0.03 * math.sin(down * 1.7))
		end
		local down = 0
		while down < own do
			local t = down / own
			local turn = random:NextNumber(-math.pi, math.pi)
			local way = Vector3.new(math.sin(turn) * 0.8, -0.75, math.cos(turn) * 0.8).Unit
			local up = Vector3.new(math.sin(turn), 0.9, math.cos(turn))
			up = (up - way * up:Dot(way)).Unit
			local young = math.clamp(random:NextNumber() ^ 2 + 0.35 * t, 0, 1)
			leaf(b, on(down), way, up, long * random:NextNumber(0.75, 1.2) * (1 - 0.55 * t), OLD:Lerp(YOUNG, young), 0.55 + 0.45 * t, 0.02 + 0.05 * down * down / math.max(drop, 1), phase, tissue or LEAF)
			down += apart * random:NextNumber(0.6, 1.4)
		end
		-- The cord itself, two crossed ribbons.
		for step = 0, math.ceil(own) - 1 do
			local from, to = on(step), on(math.min(step + 1, own))
			for side = 0, 1 do
				local across = if side == 0 then Vector3.xAxis else Vector3.zAxis
				local first = b.Points
				local normal = if side == 0 then Vector3.zAxis else Vector3.xAxis
				local leans, next_ = 0.02 + 0.05 * step * step / math.max(drop, 1), 0.02 + 0.05 * (step + 1) ^ 2 / math.max(drop, 1)
				for index, corner in { from - across * 0.008, from + across * 0.008, to + across * 0.006, to - across * 0.006 } do
					point(b, corner, normal, if index == 2 or index == 3 then 1 else 0, if index > 2 then 1 else 0, Vector3.new(0.035, 0.028, 0.016), 0.6, if index > 2 then next_ else leans, 0, phase, STEM)
				end
				for index, corner in { 0, 1, 2, 0, 2, 3 } do
					buffer.writeu32(b.Order, (b.Corners + index - 1) * 4, first + corner)
				end
				b.Corners += 6
			end
		end
	end
	return finish(b, `IvyStrand{seed}`)
end

return Weave
