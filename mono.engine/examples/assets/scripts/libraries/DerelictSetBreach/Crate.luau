--!strict
-- The salvage crate of shots 10 and 11: yellow panels in a black frame, with latches, our
-- lettering and a sling on top. 1.2 m wide, its middle at the origin, its front +Z.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)

local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local Shape, Mark = Kit.Shape, Kit.Mark

local SIZE = v(1.2, 0.84, 0.84)
-- Where the cable takes hold, over the middle.
local RING = v(0, 0.66, 0)

local Crate = { SIZE = SIZE, RING = RING }

-- One long side with its panel, latches and letters, facing +Z of `face`.
local function front(batch: Kit.Batch, face: CFrame, wide: number, main: boolean)
	local high = SIZE.Y
	Kit.Piece(batch)
	Forms.Prism(batch, "Yellow", face * at(0, -0.08, -0.03), Forms.Octagon(wide - 0.24, high - 0.34, 0.05), 0.045, 0.01)
	Kit.Piece(batch)
	Forms.Prism(batch, "Yellow", face * at(0, 0.29, -0.03), Forms.Octagon(wide - 0.24, 0.17, 0.02), 0.04, 0.008)
	Shape.Box(batch, "Black", face * at(0, 0.185, 0), v(wide - 0.2, 0.03, 0.05), 0.006)
	-- A raised plate for the name, with ribs beside it.
	Kit.Piece(batch)
	Forms.Prism(batch, "Yellow", face * at(0, -0.09, 0.015), Forms.Octagon(wide * 0.42, 0.36, 0.04), 0.018, 0.006)
	local plate = Shape.FlatPatch(face * at(0, -0.09, 0.033), wide * 0.42, 0.36)
	for _, u in { 0.03, plate.Width - 0.03 } do
		for _, w in { 0.03, 0.33 } do
			Shape.Screw(batch, "Metal", plate.At(u, w, 0), 0.011)
		end
	end
	if main then
		Mark.Text(batch, plate, plate.Width / 2, 0.235, "KR-209", { Height = 0.085, Weight = 0.15 })
		Mark.Text(batch, plate, plate.Width / 2, 0.145, "HOLD 6 / MOTH 6", { Height = 0.026 })
		Mark.Stripes(batch, "InkBlack", plate, 0.09, 0.055, plate.Width - 0.09, 0.09)
		local strip = Shape.FlatPatch(face * at(0.1, 0.29, 0.01), 0.3, 0.11)
		Shape.Plate(batch, "Aluminium", strip, 0, 0, 0.3, 0.11, 0.004, 0.001)
		Mark.Barcode(batch, "InkBlack", Shape.FlatPatch(face * at(0.1, 0.29, 0.0146), 0.3, 0.11), 0.03, 0.03, 0.24, 0.06)
	else
		-- On the lid, clear of the plate: a hand lies there in shot 10, and would seem to throw it.
		Mark.Warning(batch, "InkBlack", Shape.FlatPatch(face * at(0, 0.29, 0.0106), 0.3, 0.16), 0.15, 0.08, 0.12)
	end
	-- Latches over the seam of the lid.
	for side = -1, 1, 2 do
		local latch = face * at(side * wide * 0.31, 0.2, 0.012)
		Kit.Piece(batch)
		Shape.Box(batch, "Black", latch * at(0, -0.02, 0.01), v(0.13, 0.26, 0.045), 0.01)
		Shape.Box(batch, "Aluminium", latch * at(0, 0.02, 0.045), v(0.08, 0.1, 0.03), 0.008)
		Shape.Box(batch, "Metal", latch * at(0, -0.09, 0.045), v(0.09, 0.035, 0.03), 0.006)
		Shape.Pipe(batch, "Metal", { (latch * at(-0.055, 0.075, 0.05)).Position, (latch * at(0.055, 0.075, 0.05)).Position }, 0.008)
		-- A black strap goes on down from each latch.
		Shape.Box(batch, "Black", face * at(side * wide * 0.31, -0.23, 0.022), v(0.075, 0.36, 0.02), 0.005)
	end
end

-- Where the palm of shot 10 lies on the plate at the -X side, by z and y of the crate: thumb,
-- fingertips, heel of the hand.
local HAND = { Vector2.new(-0.05, -0.055), Vector2.new(0.05, 0.055), Vector2.new(0.11, 0.058), Vector2.new(0.155, 0.005), Vector2.new(0.15, -0.045), Vector2.new(0.1, -0.16), Vector2.new(0.08, -0.185), Vector2.new(0.02, -0.185), Vector2.new(-0.045, -0.08) }

-- The dark that a hand laid on the crate makes round itself, closer than any shadow map draws it:
-- three veils of black ink over each other, each a finger's breadth wider than the last.
--
-- @return The veils with how clear each is while the hand lies there.
function Crate.Touch(parent: Instance, origin: CFrame): { { Part: MeshPart, Clear: number } }
	local veils = {}
	for index, veil in { { 0.004, 0.6 }, { 0.012, 0.72 }, { 0.024, 0.82 } } do
		local batch = Kit.Batch(1, 62)
		local bag = Mesh.Bag(batch, "InkBlack")
		local middle = Vector2.zero
		for _, corner in HAND do
			middle += corner / #HAND
		end
		-- Rounds the outline by cutting its corners twice.
		local line = HAND
		for _ = 1, 2 do
			local round = {}
			for step, corner in line do
				local after = line[step % #line + 1]
				table.insert(round, corner:Lerp(after, 0.25))
				table.insert(round, corner:Lerp(after, 0.75))
			end
			line = round
		end
		local function put(place: Vector2): number
			-- The light is above, so it lies a little low.
			return Mesh.Vertex(bag, v(-SIZE.X / 2 - 0.013 - 0.0009 * index, place.Y - 0.005, place.X), -Vector3.xAxis, place.X, place.Y, 0.5, 0, 0)
		end
		local hub = put(middle)
		for _, corner in line do
			put(corner + (corner - middle).Unit * veil[1])
		end
		for step = 1, #line do
			Mesh.Triangle(bag, hub, hub + step % #line + 1, hub + step)
		end
		table.insert(veils, { Part = Forms.Put(batch, parent, origin, { Shadow = false, Name = "Crate" }).InkBlack, Clear = veil[2] })
	end
	return veils
end

-- @return The crate's parts, to be moved together.
function Crate.Build(parent: Instance, origin: CFrame): { BasePart }
	local batch = Kit.Batch(1, 61)
	local half = SIZE / 2
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", at(0, 0, 0), SIZE - v(0.09, 0.09, 0.09), 0.01)
	front(batch, at(0, 0, half.Z - 0.02), SIZE.X, true)
	front(batch, at(0, 0, -half.Z + 0.02) * turned(0, math.pi, 0), SIZE.X, true)
	front(batch, at(half.X - 0.02, 0, 0) * turned(0, math.pi / 2, 0), SIZE.Z, false)
	front(batch, at(-half.X + 0.02, 0, 0) * turned(0, -math.pi / 2, 0), SIZE.Z, false)
	-- Lid and bottom.
	for _, side in { 1, -1 } do
		Kit.Piece(batch)
		Forms.Prism(batch, "Yellow", at(0, side * (half.Y - 0.05), 0) * turned(-side * math.pi / 2, 0, 0), Forms.Octagon(SIZE.X - 0.22, SIZE.Z - 0.22, 0.06), 0.045, 0.01)
		for rib = -1, 1 do
			Shape.Box(batch, "Black", at(rib * 0.26, side * (half.Y - 0.002), 0), v(0.05, 0.025, SIZE.Z - 0.3), 0.006)
		end
	end
	-- The frame: bars on the edges and heavy guards on the corners.
	for _, a in { -1, 1 } do
		for _, b in { -1, 1 } do
			Kit.Piece(batch)
			Shape.Box(batch, "Black", at(0, a * (half.Y - 0.04), b * (half.Z - 0.04)), v(SIZE.X - 0.1, 0.075, 0.075), 0.016)
			Shape.Box(batch, "Black", at(a * (half.X - 0.04), 0, b * (half.Z - 0.04)), v(0.075, SIZE.Y - 0.1, 0.075), 0.016)
			Shape.Box(batch, "Black", at(a * (half.X - 0.04), b * (half.Y - 0.04), 0), v(0.075, 0.075, SIZE.Z - 0.1), 0.016)
			for _, c in { -1, 1 } do
				Kit.Piece(batch)
				local corner = v(a * (half.X - 0.07), b * (half.Y - 0.06), c * (half.Z - 0.07))
				Shape.Box(batch, "Rubber", at(corner), v(0.19, 0.17, 0.19), 0.035)
				Shape.Screw(batch, "Metal", at(corner + v(0, 0, c * 0.095)) * turned(0, if c < 0 then math.pi else 0, 0), 0.014)
			end
		end
	end
	Shape.Box(batch, "LampGreen", at(-0.32, 0.4, half.Z - 0.005), v(0.12, 0.014, 0.02), 0.004)
	-- The sling: four flat straps of grey webbing from shackles on the lid to a steel ring.
	for _, a in { -1, 1 } do
		for _, b in { -1, 1 } do
			Kit.Piece(batch)
			local foot = v(a * 0.46, half.Y + 0.035, b * 0.3)
			local head = RING - v(-a * 0.025, 0.035, -b * 0.01)
			local along = head - foot
			-- Flat towards the outside, with a sewn loop at either end.
			local strap = CFrame.lookAt((foot + head) / 2, head, v(a, 1, b))
			Shape.Box(batch, "Cloth", strap, v(0.042, 0.006, along.Magnitude), 0.002)
			for _, reach in { -0.5, 0.5 } do
				Shape.Box(batch, "Cloth", strap * at(0, 0, reach * (along.Magnitude - 0.11)), v(0.044, 0.013, 0.11), 0.003)
			end
			Shape.Box(batch, "Metal", at(foot - v(0, 0.035, 0)), v(0.08, 0.03, 0.06), 0.008)
			Shape.Pipe(batch, "Metal", { foot + v(0, -0.03, -0.028), foot + v(0, 0.02, -0.028), foot + v(0, 0.02, 0.028), foot + v(0, -0.03, 0.028) }, 0.007, { Bend = 0.018, Sides = 8 })
		end
	end
	Shape.Cylinder(batch, "Metal", at(RING), 0.045, 0.05)
	Shape.Pipe(batch, "Metal", { RING, RING + v(0, 0.1, 0) }, 0.018)

	local model = Instance.new("Model")
	model.Name = "Crate"
	model.Parent = parent
	local parts = {}
	for _, part in Forms.Put(batch, model, origin, { Grain = 1.3, Name = "Crate", Tints = { Cloth = Color3.new(0.26, 0.24, 0.2) } }) do
		table.insert(parts, part)
	end
	return parts
end

return Crate
