--!strict
-- What opens behind and below the avionics wall: a machine hall 40 m deep. Only its shape against
-- the haze is seen, never its make, so things get coarser with their distance and the big round
-- ones and the yellow lattices do the work.
local Greebles = require(script.Parent.Parent.DerelictKit.Greebles)
local Frost = require(script.Parent.Frost)
local Kit = require(script.Parent.Parent.DerelictKit)

type Batch = Kit.Batch
local v = Vector3.new
local Shape = Kit.Shape

local Hall = {}

local FLOOR, ROOF, LEFT, RIGHT, FAR = -13, 11, -24, 8, -44

-- A walkway: grating between two beams, with yellow rails on the sides asked for.
local function walkway(batch: Batch, from: Vector3, to: Vector3, width: number, rails: string)
	local way = to - from
	local frame = CFrame.lookAt((from + to) / 2, to)
	Kit.Piece(batch)
	Shape.Box(batch, "Grating", frame * CFrame.new(0, -0.02, 0), v(width, 0.035, way.Magnitude), 0.002)
	for side = -1, 1, 2 do
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", frame * CFrame.new(side * width / 2, -0.09, 0), v(0.07, 0.2, way.Magnitude), 0.01)
		Shape.Box(batch, "Orange", frame * CFrame.new(side * (width / 2 + 0.04), -0.02, 0), v(0.012, 0.05, way.Magnitude), 0.003)
		if rails == "Both" or (rails == "Left" and side < 0) or (rails == "Right" and side > 0) then
			local a, b = frame:PointToWorldSpace(v(side * width / 2, 0, way.Magnitude / 2)), frame:PointToWorldSpace(v(side * width / 2, 0, -way.Magnitude / 2))
			Shape.Rail(batch, "Yellow", { a, b }, 1.08, { Radius = 0.024, Apart = 1.7 })
		end
	end
	local ribs = math.floor(way.Magnitude / 1.7)
	for rib = 1, ribs do
		Shape.Box(batch, "Metal", frame * CFrame.new(0, -0.12, way.Magnitude / 2 - rib * 1.7 + 0.85), v(width, 0.1, 0.06), 0.008)
	end
end

-- A round machine whose face looks along +Z of `at`: rings, a wheel of blades and a hub, and a
-- ribbed barrel behind.
local function turbine(batch: Batch, at: CFrame, radius: number, long: number, glow: string)
	local turn = at * CFrame.Angles(math.pi / 2, 0, 0)
	Kit.Piece(batch)
	Shape.Lathe(batch, "White", turn, Shape.BevelledOutline({
		Vector2.new(radius * 0.8, -0.3), Vector2.new(radius * 1.06, -0.3), Vector2.new(radius * 1.06, 0.12),
		Vector2.new(radius, 0.3), Vector2.new(radius * 0.86, 0.3), Vector2.new(radius * 0.8, 0.12),
	}, 0.04, false), 40)
	Kit.Piece(batch)
	Shape.Lathe(batch, "Metal", turn * CFrame.new(0, -0.25, 0), Shape.BevelledOutline({
		Vector2.new(0, -0.1), Vector2.new(radius * 0.82, -0.1), Vector2.new(radius * 0.82, 0), Vector2.new(radius * 0.3, 0.12),
		Vector2.new(radius * 0.26, 0.42), Vector2.new(radius * 0.1, 0.55), Vector2.new(0, 0.55),
	}, 0.03, false), 32)
	-- Lamps round the hub, small and in a dark channel: one bright ring would pull the eye from the module
	-- and, cut by the towers before it, look like torn paper.
	Shape.Lathe(batch, "Black", turn * CFrame.new(0, 0.2, 0), Shape.BevelledOutline({
		Vector2.new(radius * 0.25, -0.1), Vector2.new(radius * 0.25, 0.14), Vector2.new(radius * 0.28, 0.14), Vector2.new(radius * 0.285, -0.02),
		Vector2.new(radius * 0.4, -0.02), Vector2.new(radius * 0.405, 0.14), Vector2.new(radius * 0.45, 0.14), Vector2.new(radius * 0.45, -0.1),
	}, 0.01, false), 32)
	for step = 0, 11 do
		if step % 5 ~= 3 then
			local spin = turn * CFrame.Angles(0, step / 12 * math.pi * 2, 0)
			Shape.Box(batch, glow, spin * CFrame.new(radius * 0.335, 0.21, 0), v(radius * 0.04, 0.03, radius * 0.1), 0.006)
		end
	end
	Kit.Piece(batch)
	for blade = 0, 27 do
		local spin = turn * CFrame.Angles(0, blade / 28 * math.pi * 2, 0)
		Shape.Box(batch, "Aluminium", spin * CFrame.new(radius * 0.51, 0.06, 0) * CFrame.Angles(0.55, 0, 0), v(radius * 0.48, 0.03, radius * 0.13), 0.006)
	end
	for bolt = 0, 15 do
		local spin = turn * CFrame.Angles(0, bolt / 16 * math.pi * 2, 0)
		Shape.Box(batch, if bolt % 4 == 0 then "Yellow" else "Metal", spin * CFrame.new(radius * 0.93, 0.32, 0), v(radius * 0.1, 0.08, radius * (if bolt % 4 == 0 then 0.2 else 0.07)), 0.01)
	end
	if long > 0 then
		Kit.Piece(batch)
		Shape.Cylinder(batch, "Metal", turn * CFrame.new(0, -long / 2 - 0.3, 0), radius * 0.86, long, { Sides = 36 })
		local ribs = math.floor(long / 0.42)
		for rib = 0, ribs - 1 do
			Kit.Piece(batch)
			Shape.Lathe(batch, if rib % 5 == 4 then "White" else "Aluminium", turn * CFrame.new(0, -0.5 - rib * 0.42, 0), Shape.BevelledOutline({
				Vector2.new(radius * 0.85, -0.13), Vector2.new(radius * 0.99, -0.13), Vector2.new(radius * 0.99, 0.13), Vector2.new(radius * 0.85, 0.13),
			}, 0.05, false), 36)
		end
	end
end

-- A work lamp whose light leaves along +Z of `at`: a pale tray with a hood and two lenses, on an arm
-- that reaches `arm` metres back to what carries it.
local function lamp(batch: Batch, at: CFrame, kind: string, arm: number)
	Kit.Piece(batch)
	Shape.Box(batch, "Aluminium", at * CFrame.new(0, 0, -0.07), v(0.62, 0.34, 0.12), 0.02)
	Shape.Box(batch, "Yellow", at * CFrame.new(0, 0.18, 0.03), v(0.66, 0.03, 0.3), 0.006)
	Shape.Box(batch, "Metal", at * CFrame.new(0, -0.05, -0.13 - arm / 2), v(0.09, 0.09, arm), 0.01)
	for hand = -1, 1, 2 do
		Kit.Greeble.Lamp(batch, kind, Shape.FlatPatch(at * CFrame.new(hand * 0.145, 0, -0.01), 0.22, 0.16), 0, 0, 0.22, 0.16, 0.03)
	end
end

-- A trough with a strip of light on the floor of the hall.
local function trough(batch: Batch, at: CFrame)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", at * CFrame.new(0, 0, -0.2), v(1.7, 0.42, 0.4), 0.03)
	Kit.Greeble.Lamp(batch, "LampCold", Shape.FlatPatch(at, 1.3, 0.1), 0, 0, 1.3, 0.1, 0.03)
end

function Hall.Build(parent: Instance, origin: CFrame)
	local near = Kit.Batch(0.75, 81)
	-- The walkway of the shot runs on past the end of the wall into the hall.
	walkway(near, v(-0.25, -0.03, -4.3), v(-0.25, -0.03, -27), 1.4, "Both")
	-- A round stand on a lattice at the left, close enough to give the hall its scale.
	local stand = v(-4.9, -0.75, -5.6)
	Kit.Piece(near)
	Shape.Cylinder(near, "Metal", CFrame.new(stand), 1.15, 0.1, { Sides = 32 })
	Shape.Cylinder(near, "Orange", CFrame.new(stand + v(0, -0.1, 0)), 1.2, 0.16, { Sides = 32 })
	for _, high in { 0.55, 1.08 } do
		local ring: { Vector3 } = {}
		for step = 0, 28 do
			local angle = step / 28 * math.pi * 2
			table.insert(ring, stand + v(math.cos(angle) * 1.12, high, math.sin(angle) * 1.12))
		end
		Shape.Pipe(near, "Yellow", ring, 0.022, { Bend = 0.02, Caps = false })
	end
	for post = 0, 9 do
		local angle = post / 10 * math.pi * 2
		local foot = stand + v(math.cos(angle) * 1.12, 0, math.sin(angle) * 1.12)
		Shape.Pipe(near, "Yellow", { foot, foot + v(0, 1.08, 0) }, 0.02)
	end
	Shape.Truss(near, "Orange", v(-4.9, FLOOR, -5.6), stand - v(0, 0.2, 0), 0.8, { Radius = 0.035 })
	Shape.Truss(near, "Yellow", v(-2.9, FLOOR, -7.4), v(-2.9, ROOF, -7.4), 0.62, { Radius = 0.03 })
	-- A yellow load on a hoist between the walkway and the stand.
	local load = CFrame.new(-2.15, -0.75, -4.1) * CFrame.Angles(0, 0.5, 0)
	Kit.Piece(near)
	Shape.Box(near, "Yellow", load, v(0.95, 0.62, 0.7), 0.04)
	for x = -1, 1, 2 do
		for z = -1, 1, 2 do
			Shape.Box(near, "Black", load * CFrame.new(x * 0.43, 0, z * 0.3), v(0.16, 0.7, 0.16), 0.03)
			Shape.Cable(near, "Rubber", { load:PointToWorldSpace(v(x * 0.43, 0.33, z * 0.3)), load:PointToWorldSpace(v(0, 1.2, 0)) }, 0.008)
		end
	end
	Shape.Cable(near, "Rubber", { load:PointToWorldSpace(v(0, 1.2, 0)), v(-2.15, ROOF, -4.1) }, 0.012)
	local side = Shape.FlatPatch(load * CFrame.new(0, 0, 0.35), 0.6, 0.5)
	Kit.Mark.Text(near, side, 0.3, 0.3, "KR-209", { Height = 0.1 })
	Kit.Mark.Stripes(near, "InkBlack", side, 0.05, 0.08, 0.55, 0.15)
	local lid = Shape.FlatPatch(load * CFrame.new(0, 0.31, 0) * CFrame.Angles(-math.pi / 2, 0, 0), 0.6, 0.6)
	Kit.Greeble.Cover(near, lid, { Scale = 0.25, Density = 0.8, Height = 0.5, Ground = "", LampChance = 0.6, Lamps = { "LampGreen", "LampAmber" } })
	task.wait()

	local mid, far = Kit.Batch(0.5, 82), Kit.Batch(0.25, 83)
	-- The big barrel right of the walkway's end and the wheels at the left.
	turbine(mid, CFrame.lookAt(v(-7.6, 2.6, -16.5), v(-15.5, 2.0, -6)) * CFrame.Angles(0, math.pi, 0), 2.7, 6.5, "LampCold")
	turbine(mid, CFrame.lookAt(v(-12.5, -1.2, -11), v(-12.5 - 6, -1.6, -20)), 2.5, 2, "LampCold")
	turbine(mid, CFrame.new(-5.6, FLOOR + 3.2, -10.5) * CFrame.Angles(-math.pi / 2 + 0.25, 0, 0), 2.6, 1.6, "LampCold")
	turbine(mid, CFrame.new(-11.5, FLOOR + 2.6, -15.5) * CFrame.Angles(-math.pi / 2, 0, 0.12), 3.2, 1.6, "LampCold")
	turbine(mid, CFrame.new(-4.2, FLOOR + 2.2, -20) * CFrame.Angles(-math.pi / 2, 0, 0), 2.8, 1.4, "LampCold")
	turbine(far, CFrame.new(3.6, 3.5, -30), 3.4, 4, "LampCold")
	task.wait()
	-- Lattices from floor to roof, and beams between them.
	local towers = { v(-7.8, 0, -8.6), v(-2.7, 0, -13), v(-10.4, 0, -13.5), v(-5.2, 0, -21.5), v(2.6, 0, -17), v(-13.5, 0, -23), v(-2.4, 0, -29), v(-9, 0, -31), v(-17, 0, -29), v(4, 0, -34), v(-6, 0, -39) }
	for index, tower in towers do
		Shape.Truss(if tower.Z < -20 then far else mid, if index % 4 == 0 then "Orange" else "Yellow", tower + v(0, FLOOR, 0), tower + v(0, ROOF, 0), 0.85, { Radius = 0.045, Bays = 20 })
	end
	for index, link in {
		{ 1, 3, 4.4 }, { 2, 3, -4.6 }, { 1, 2, 6.8 }, { 2, 4, 3.4 }, { 4, 6, 5.2 }, { 4, 7, -2.4 }, { 7, 8, 1.8 }, { 8, 9, 6.2 }, { 2, 5, 5.8 }, { 5, 10, 2.6 }, { 8, 11, -5 },
	} do
		local a, b = towers[link[1]] + v(0, link[3], 0), towers[link[2]] + v(0, link[3], 0)
		Shape.Truss(if a.Z < -20 then far else mid, if index % 3 == 0 then "Orange" else "Yellow", a, b, 0.6, { Radius = 0.035 })
	end
	task.wait()
	-- Other walkways cross the hall at other heights.
	walkway(mid, v(-21, -4.6, -9.5), v(-1.2, -4.6, -9.5), 1.3, "Both")
	walkway(mid, v(-8.4, -7.5, -5), v(-8.4, -7.5, -34), 1.3, "Both")
	walkway(mid, v(-22, 4.2, -19.5), v(6, 4.2, -19.5), 1.3, "Both")
	walkway(mid, v(-3.2, -2.4, -11.5), v(-3.2, -2.4, -38), 1.2, "Both")
	walkway(far, v(-20, 0.6, -27), v(7, 0.6, -27), 1.3, "Both")
	-- Pipes from floor to roof in bundles, tanks and hanging cables.
	local dice = Random.new(77)
	for bundle = 1, 7 do
		local x, z = ({ -14.5, 1.9, -17, -7, 5.4, -12, 0.9 })[bundle], ({ -17, -9.5, -25, -27, -22, -36, -37 })[bundle]
		for pipe = 0, 3 do
			local radius = dice:NextNumber(0.09, 0.24)
			Kit.Piece(mid)
			Shape.Pipe(mid, ({ "Metal", "Aluminium", "Copper", "White" })[(bundle + pipe) % 4 + 1], { v(x + pipe * 0.55, FLOOR, z + dice:NextNumber(-0.3, 0.3)), v(x + pipe * 0.55, ROOF, z) }, radius, { Flanges = 2.6 })
		end
	end
	for cable = 1, 26 do
		local z = -5 - cable * 1.25
		local x = dice:NextNumber(-13, 1)
		local high = dice:NextNumber(5, 10)
		Shape.Cable(mid, if cable % 5 == 0 then "Red" else "Rubber", { v(x, high, z), v(x + dice:NextNumber(3, 7), high + dice:NextNumber(-2, 2), z + dice:NextNumber(-3, 3)) }, dice:NextNumber(0.02, 0.05), dice:NextNumber(0.6, 2.4))
	end
	-- Work lamps on the lattices, turned to the walkways, and troughs in rows into the depth.
	for index, tower in towers do
		-- Far back every other one is enough.
		for level = -2, 1, if tower.Z < -25 then 2 else 1 do
			local at = CFrame.new(tower + v(0, level * 4.2 + index % 3 * 1.1, 0.62)) * CFrame.Angles(0.3, (index % 3 - 1) * 0.35, 0)
			local kind = if (index + level) % 3 == 0 then "LampWhite" elseif (index + level) % 3 == 1 then "LampAmber" else "LampCold"
			lamp(mid, at, kind, 0.12)
		end
	end
	for row = 0, 5 do
		for lane = 0, 1 do
			trough(mid, CFrame.new(-3.5 - lane * 7 + row % 2, FLOOR + 0.6, -6 - row * 4) * CFrame.Angles(-math.pi / 2, 0, 0.5))
		end
	end
	task.wait()

	-- The shell far round it all.
	local wall: Greebles.CoverOptions = { Scale = 7, Density = 0.5, Height = 0.3, Panels = { "Black", "Metal", "Black", "Orange" }, Blocks = { "Metal", "Black", "Black", "Orange" }, LampChance = 0.08 }
	local wide, high, long = RIGHT - LEFT, ROOF - FLOOR, 4 - FAR
	Kit.Greeble.Cover(far, Shape.FlatPatch(CFrame.new((LEFT + RIGHT) / 2, (FLOOR + ROOF) / 2, FAR), wide, high), wall)
	Kit.Greeble.Cover(far, Shape.FlatPatch(CFrame.new(LEFT, (FLOOR + ROOF) / 2, 4 - long / 2) * CFrame.Angles(0, math.pi / 2, 0), long, high), wall)
	Kit.Greeble.Cover(far, Shape.FlatPatch(CFrame.new(RIGHT, (FLOOR + ROOF) / 2, -5 - (long - 9) / 2) * CFrame.Angles(0, -math.pi / 2, 0), long - 9, high), wall)
	Kit.Greeble.Cover(far, Shape.FlatPatch(CFrame.new((LEFT + RIGHT) / 2, FLOOR, 4 - long / 2) * CFrame.Angles(-math.pi / 2, 0, 0), wide, long), wall)
	Kit.Greeble.Cover(far, Shape.FlatPatch(CFrame.new((LEFT + RIGHT) / 2, ROOF, 4 - long / 2) * CFrame.Angles(math.pi / 2, 0, 0), wide, long), wall)
	Shape.Box(far, "Black", CFrame.new((LEFT - 0.95) / 2, (FLOOR + ROOF) / 2, 4.2), v(-LEFT, high, 0.4), 0.05)
	local parts = Kit.PlaceAll({
		{ Batch = near, Parent = parent, Origin = origin, Options = { Name = "HallNear" } },
		{ Batch = mid, Parent = parent, Origin = origin, Options = { Name = "HallMid" } },
		{ Batch = far, Parent = parent, Origin = origin, Options = { Name = "HallFar", Shadow = false } },
	})
	-- At the kit's strength the lamps of the hubs and the troughs would draw the eye from the module.
	parts[2].LampCold.EmissiveStrength *= 0.16
	parts[3].LampCold.EmissiveStrength *= 0.16
	-- The ribs of the drums and the blades answer the lamps, or they would be clay.
	parts[2].Aluminium.MaterialInstance = Frost.Brushed(Kit.Span("Aluminium"))
	parts[3].Aluminium.MaterialInstance = Frost.Brushed(Kit.Span("Aluminium"))
	parts[1].Grating.MaterialInstance = Frost.Grating(Kit.Span("Grating"))
end

-- The hall's own lamps, all from set places: blue light that rises from below, and the few warm
-- ones that say how far away the towers are.
function Hall.Light(parent: Instance, origin: CFrame)
	local blue, amber, ember = Color3.fromRGB(80, 150, 255), Color3.fromRGB(255, 160, 74), Color3.fromRGB(255, 120, 44)
	-- Cool light far down and far off, so the orange lattices stand against blue.
	Kit.Lamp(parent, origin * CFrame.new(-6, FLOOR + 1.6, -11), blue, 34, 9)
	Kit.Lamp(parent, origin * CFrame.new(-11, -2.5, -25.5), blue, 90, 14)
	Kit.Lamp(parent, origin * CFrame.new(-3, 1.5, -34.5), blue, 105, 17)
	-- One work lamp high in the hall cuts the towers and barrels out of the dark.
	Kit.Lamp(parent, origin * CFrame.lookAt(v(1.5, ROOF - 2, -9), v(-9, -3, -17)), amber, 190, 24, { Angle = 64, Shadows = true })
	-- A low one beside the big drum rakes over its ribs from the right and leaves its left to the blue.
	Kit.Lamp(parent, origin * CFrame.new(-0.6, 3.6, -15.5), amber, 34, 9)
	-- One over the catwalk past the wall, so its rails and plates lead the eye into the hall.
	Kit.Lamp(parent, origin * CFrame.new(-0.1, 2.5, -5.4), amber, 3.2, 4.6)
	-- A smaller warm one hangs where people worked.
	Kit.Lamp(parent, origin * CFrame.new(-3.6, 2.2, -10.6), ember, 7, 8)

	-- Haze takes the light of all of them, so what is far sinks into blue.
	local haze = Instance.new("FogVolume")
	haze.Name = "HallHaze"
	haze.CFrame = origin * CFrame.new((LEFT + RIGHT) / 2, (FLOOR + ROOF) / 2, (FAR - 4.5) / 2)
	haze.Bounds = v((RIGHT - LEFT) / 2, (ROOF - FLOOR) / 2, (-4.5 - FAR) / 2)
	haze.Shape = Enum.VolumeShape.Box
	haze.Color = Color3.fromRGB(226, 220, 214)
	haze.Density = 0.0055
	haze.Extinction = 0.7
	haze.Falloff = 0
	haze.NoiseScale = 0.16
	haze.NoiseStrength = 0.6
	haze.Steps = 24
	haze.ShadowSteps = 1
	haze.Seed = 9
	haze.Parent = parent
end

return Hall
