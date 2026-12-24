--!strict
-- The camera drones of shot 8: a white box on small arms, with two round lamps for eyes.
local Kit = require(script.Parent.Parent.DerelictKit)

local v = Vector3.new

export type Drone = { Parts: { { Part: BasePart, Offset: CFrame } }, Eyes: PointLight }

local Drone = {}

-- A drone about the middle of its body, 0.52 m wide, its eyes on +Z.
local function body(batch: Kit.Batch)
	local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(0, 0, -0.04), v(0.42, 0.18, 0.4), 0.028)
	Shape.Box(batch, "White", CFrame.new(0, 0.085, -0.06), v(0.34, 0.04, 0.3), 0.012)
	Shape.Box(batch, "Metal", CFrame.new(0, -0.09, -0.04), v(0.3, 0.05, 0.3), 0.01)
	for _, side in { -1, 1 } do
		-- Corner blocks stand out of the body, with dark seams between.
		for _, z in { 0.11, -0.2 } do
			Kit.Piece(batch)
			Shape.Box(batch, "White", CFrame.new(side * 0.215, 0.012, z), v(0.075, 0.15, 0.12), 0.02)
			Shape.Screw(batch, "Metal", CFrame.new(side * 0.2535, 0.03, z) * CFrame.Angles(0, side * math.pi / 2, 0), 0.012)
		end
		Shape.Box(batch, "Black", CFrame.new(side * 0.212, 0, -0.045), v(0.05, 0.1, 0.16), 0.008)
		-- An eye: rings round a lamp.
		local eye = CFrame.new(side * 0.098, -0.004, 0.172)
		local out = eye * CFrame.Angles(math.pi / 2, 0, 0)
		Kit.Piece(batch)
		Shape.Lathe(batch, "Metal", out, Shape.BevelledOutline({
			Vector2.new(0.036, -0.02), Vector2.new(0.057, -0.02), Vector2.new(0.057, 0.022), Vector2.new(0.05, 0.034), Vector2.new(0.04, 0.034), Vector2.new(0.036, 0.012),
		}, 0.003, true), 24)
		Shape.Cylinder(batch, "Aluminium", out * CFrame.new(0, 0.002, 0), 0.037, 0.012, { Sides = 24 })
		Shape.Cylinder(batch, "LampWhite", out * CFrame.new(0, 0.01, 0), 0.023, 0.012, { Sides = 20 })
		-- Arms fold under it and end in a small grip.
		Kit.Piece(batch)
		Shape.Box(batch, "Black", CFrame.new(side * 0.17, -0.115, 0.03), v(0.055, 0.05, 0.07), 0.01)
		Shape.Pipe(batch, "Metal", { v(side * 0.17, -0.12, 0.03), v(side * 0.21, -0.2, 0.0), v(side * 0.17, -0.25, 0.1) }, 0.014, { Bend = 0.02 })
		Shape.Box(batch, "White", CFrame.new(side * 0.2, -0.2, 0.01) * CFrame.Angles(0.5, 0, side * 0.3), v(0.042, 0.1, 0.045), 0.01)
		for _, finger in { -1, 1 } do
			Shape.Box(batch, "White", CFrame.new(side * 0.17 + finger * 0.018, -0.262, 0.125) * CFrame.Angles(0.5, finger * 0.3, 0), v(0.012, 0.02, 0.06), 0.004)
		end
	end
	Kit.Piece(batch)
	Shape.Box(batch, "Black", CFrame.new(0, -0.004, 0.155), v(0.35, 0.13, 0.03), 0.018)
	Shape.Box(batch, "Metal", CFrame.new(0, 0, 0.172), v(0.036, 0.07, 0.012), 0.004)
	local brow = Shape.FlatPatch(CFrame.new(0, 0.075, 0.161), 0.16, 0.018)
	for step = 0, 6 do
		Shape.Plate(batch, if step < 5 then "LampGreen" else "LampAmber", brow, 0.01 + step * 0.02, 0.003, 0.024 + step * 0.02, 0.013, 0.003)
	end
	local top = Shape.FlatPatch(CFrame.new(0, 0.105, -0.06) * CFrame.Angles(-math.pi / 2, 0, 0), 0.34, 0.3)
	Greeble.Vent(batch, "Black", Greeble.Part(top, 0.03, 0.03, 0.16, 0.13), 0.01)
	Mark.Text(batch, top, 0.23, 0.2, "M-6", { Height = 0.05 })
	Shape.Box(batch, "Yellow", top.At(0.25, 0.08, 0.004), v(0.1, 0.06, 0.012), 0.004)
	Shape.Pipe(batch, "Metal", { v(0.12, 0.1, -0.15), v(0.12, 0.2, -0.17) }, 0.004)
end

-- Two drones that share their meshes, at rest until `Set` moves them.
function Drone.Pair(parent: Instance, origin: CFrame): { Drone }
	local batch = Kit.Batch(1, 95)
	body(batch)
	local first = Kit.Place(batch, parent, origin, { Name = "Drone" })
	local pair: { Drone } = {}
	for index = 1, 2 do
		local parts = {}
		for _, part in first do
			local mine: MeshPart = part
			if index == 2 then
				mine = (part:Clone() :: any) :: MeshPart
				mine.Parent = parent
			end
			table.insert(parts, { Part = mine :: BasePart, Offset = origin:ToObjectSpace(part.CFrame) })
		end
		local holder = Instance.new("Part")
		holder.Name = "DroneEyes"
		holder.Size = Vector3.one * 0.03
		holder.Transparency = 1
		holder.Anchored = true
		holder.CanCollide = false
		holder.CastShadow = false
		local eyes = Instance.new("PointLight")
		eyes.Color = Color3.fromRGB(255, 240, 220)
		eyes.Brightness = 1.2
		eyes.Range = 2.5
		eyes.Shadows = false
		eyes.Parent = holder
		holder.Parent = parent
		table.insert(parts, { Part = holder :: BasePart, Offset = CFrame.new(0, 0, 0.3) })
		table.insert(pair, { Parts = parts, Eyes = eyes })
	end
	return pair
end

function Drone.Set(drone: Drone, at: CFrame)
	for _, piece in drone.Parts do
		piece.Part.CFrame = at * piece.Offset
	end
end

return Drone
