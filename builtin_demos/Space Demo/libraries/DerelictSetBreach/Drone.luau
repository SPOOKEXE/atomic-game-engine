--!strict
-- The small hauler that carries the crate on its cable: a worn white box with a black face,
-- two cold lamps and a winch under it. It is the work light of shots 10 and 11.
--
-- Built in decimetres. The front is +Z, and the origin is where the cable comes out below.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)

local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local QUARTER = math.pi / 2
local Shape = Kit.Shape

local COLD = Color3.fromRGB(212, 229, 255)

export type Drone = { Parts: { [BasePart]: CFrame }, Lights: { SpotLight } }

local Drone = {}

local function body(batch: Kit.Batch)
	Kit.Piece(batch)
	Forms.Prism(batch, "White", at(0, 2.4, -0.9), Forms.Octagon(5.8, 2.5, 0.55), 1.8, 0.09, true)
	Forms.Prism(batch, "Black", at(0, 2.45, 0.9), Forms.Octagon(3.0, 1.5, 0.3), 0.14, 0.05)
	Forms.Prism(batch, "Black", at(0, 2.4, -0.9) * turned(0, math.pi, 0), Forms.Octagon(4.4, 1.7, 0.4), 0.12, 0.05)
	for slat = -4, 4 do
		Shape.Box(batch, "Metal", at(slat * 0.42, 2.4, -1.06), v(0.12, 1.3, 0.08), 0.02)
	end
	for side = -1, 1, 2 do
		-- A bumper, a lamp housing and a thruster at each end.
		Kit.Piece(batch)
		Shape.Box(batch, "Yellow", at(side * 2.95, 2.4, 0), v(0.28, 1.7, 1.3), 0.07)
		Forms.Prism(batch, "Metal", at(side * 2.15, 2.75, 0.9), Forms.Octagon(1.0, 0.75, 0.15), 0.2, 0.05)
		for slat = 0, 3 do
			Shape.Box(batch, "Hazard", at(side * 2.15, 1.9 - slat * 0.13, 0.93), v(0.8, 0.06, 0.06), 0.015)
		end
		Kit.Piece(batch)
		Forms.Turned(batch, "Metal", at(side * 2.0, 3.6, -0.1), { 0.3, 0, 0.42, 0.55, 0.36, 0.55, 0.22, 0.1 }, 0.03, 20)
		Shape.Screw(batch, "Metal", at(side * 2.55, 3.3, 0.9), 0.09)
		for _, z in { -0.75, 0.75 } do
			Shape.Pipe(batch, "Metal", { v(side * 1.6, 1.2, z * 0.6), v(side * 1.9, 0.5, z), v(side * 1.9, 0.1, z) }, 0.07, { Bend = 0.2, Sides = 10 })
		end
	end
	-- The winch the cable runs off.
	Kit.Piece(batch)
	Shape.Box(batch, "Black", at(0, 0.98, 0), v(1.5, 0.45, 1.1), 0.08)
	Shape.Cylinder(batch, "Yellow", at(0, 0.55, 0) * turned(0, 0, QUARTER), 0.36, 1.0, { Bevel = 0.05 })
	Shape.Cylinder(batch, "Metal", at(0, 0.2, 0), 0.1, 0.4, { Bevel = 0.03 })
	Kit.Mark.Text(batch, Shape.FlatPatch(at(0, 3.42, 0.9), 2.8, 0.36), 1.4, 0.18, "MOTH 6", { Height = 0.24, Lift = 0.01 })
	Shape.Pipe(batch, "Rubber", { v(1.4, 3.6, -0.5), v(1.4, 5.6, -0.7) }, 0.03, { Sides = 8 })
end

-- @param origin Where the cable comes out, in the world.
-- @param aims Places in the world the two lamps shine at: the load, and the wreck beyond it.
-- @param boom Where the lamp on the load hangs, in the world, on an arm of its own that reaches
--   out past the load. Without one it is the lamps in the hauler's face.
function Drone.Build(parent: Instance, origin: CFrame, aims: { Vector3 }, boom: Vector3?): Drone
	local shell, glass = Kit.Batch(0.7, 91), Kit.Batch(0.7, 92)
	body(shell)
	for side = -1, 1, 2 do
		Shape.Box(glass, "LampCold", at(side * 2.15, 2.75, 1.08), v(0.78, 0.5, 0.08), 0.03)
		-- A guard before the glass, coarse enough to be seen from four metres.
		for bar = -1, 1 do
			Shape.Box(shell, "Black", at(side * 2.15 + bar * 0.21, 2.75, 1.17), v(0.05, 0.62, 0.05), 0.012)
		end
		Shape.Box(shell, "Black", at(side * 2.15, 2.75, 1.17), v(0.9, 0.05, 0.05), 0.012)
	end
	Shape.Box(glass, "LampCold", at(0, 1.13, 0.6), v(1.1, 0.14, 0.12), 0.03)
	if boom ~= nil then
		local head: CFrame = CFrame.lookAt(origin:PointToObjectSpace(boom) * 10, origin:PointToObjectSpace(aims[1]) * 10)
		local root = v(math.sign(head.X) * 2.9, 2.0, 0)
		Kit.Piece(shell)
		Shape.Pipe(shell, "Metal", { root, root + (head.Position - root) * 0.5 + v(0, 0.9, 0), head:PointToWorldSpace(v(0, 0, 0.7)) }, 0.1, { Bend = 0.8, Sides = 10 })
		Shape.Box(shell, "Black", head * at(0, 0, 0.35), v(1.1, 0.7, 0.6), 0.08)
		Shape.Box(glass, "LampCold", head * at(0, 0, 0.03), v(0.9, 0.5, 0.06), 0.02)
		Shape.Box(shell, "Black", head * at(0, 0, -0.03), v(1.0, 0.05, 0.05), 0.012)
	end
	local drone: Drone = { Parts = {}, Lights = {} }
	for _, set in {
		Forms.Put(shell, parent, origin, { Scale = 0.1, Grain = 2, Name = "Drone" }),
		Forms.Put(glass, parent, origin, { Scale = 0.1, Shadow = false, Name = "Drone", Glows = { LampCold = 3 } }),
	} do
		for _, part in set do
			drone.Parts[part] = origin:ToObjectSpace(part.CFrame)
		end
	end
	for index, aim in aims do
		local from = origin:PointToWorldSpace(if index == 1 then v(0, 0.24, 0.17) else v(0.2, 0.28, -0.25))
		if index == 1 and boom ~= nil then
			from = boom + (aim - boom).Unit * 0.03
		end
		local holder = Instance.new("Part")
		holder.Name = "LightHolder"
		holder.Size = Vector3.one * 0.01
		holder.Transparency = 1
		holder.Anchored = true
		holder.CanCollide = false
		holder.CastShadow = false
		holder.CFrame = CFrame.lookAt(from, aim)
		holder.Parent = parent
		local light = Instance.new("SpotLight")
		light.Face = Enum.NormalId.Front
		light.Color = COLD
		light.Angle = if index == 2 then 46 elseif boom ~= nil then 130 else 64
		-- On its arm it hangs close over the helmet. Without one it is kept to the crate: a wider cone
		-- draws its rim across the back of the astronaut. It is weak, as most of it lands on the deck,
		-- which must stay darker than the crate.
		light.Brightness = if index == 2 then 16 elseif boom ~= nil then 3.4 else 1.8
		light.Range = if index == 1 then 6 else 15
		-- Only the one on the load: each shadow draws the whole set once more.
		light.Shadows = index == 1
		light.Parent = holder
		drone.Parts[holder] = origin:ToObjectSpace(holder.CFrame)
		table.insert(drone.Lights, light)
	end
	return drone
end

return Drone
