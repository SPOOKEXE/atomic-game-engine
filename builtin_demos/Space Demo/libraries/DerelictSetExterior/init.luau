--!strict
-- The outside of the ring station KR-209 HALCYON and the tug MOTH 6, for shots 1 to 5 and 14.
--
-- The station lies along X with its near end at +X. Ring 1 at x = 130 is the torn one. The tug
-- comes from +Z into the round port on the side of the head. Everything is where the shader of
-- the plating expects it, so this set has to be built at the origin of the world.
--
-- | File | Holds |
-- |---|---|
-- | `Stock` | pieces that are built once and placed many times |
-- | `Plating` | the white tiles of rings and head, as shaders that stay sharp and calm at any distance |
-- | `Ring` | sectors, the torn ends, what hangs between them, scrap |
-- | `Spine` | modules, hubs, tanks, solar wings, masts |
-- | `Head` | neck, head module, name band, port and tunnel |
-- | `Tug` | the cabin with its sticks and the radar |
-- | `Gantry` | the yellow platform of shot 3 and lines that move |
local Kit = require(script.Parent.DerelictKit)
local Types = require(script.Parent.DerelictShow.Types)
local Gantry = require(script.Gantry)
local Head = require(script.Head)
local Machine = require(script.Machine)
local Plating = require(script.Plating)
local Ring = require(script.Ring)
local Spine = require(script.Spine)
local Stock = require(script.Stock)
local Tug = require(script.Tug)

type Key = Types.CameraKey
local v3, C = Vector3.new, CFrame.new
local rad = math.rad

local RINGS = { 130, -20, -170 }
-- The torn ends of ring 1, in degrees above the side that looks to +Z.
local TEAR_HIGH, TEAR_LOW = -20, -80
-- How far the skin reaches past those ends: metres along the station from the ring's middle, metres
-- of hull. The upper end lost all of its far side, the lower one is nearly level.
local BITE_HIGH = { Vector2.new(-13.5, -9), Vector2.new(-6.4, -7.4), Vector2.new(-5.2, -3), Vector2.new(0.6, -1.6), Vector2.new(1.8, 3), Vector2.new(8, 5.4), Vector2.new(13.5, 2.4) }
local BITE_LOW = { Vector2.new(-13.5, 0.6), Vector2.new(-5, 2.4), Vector2.new(-3.6, -1.4), Vector2.new(5, -2.6), Vector2.new(6.4, 0.8), Vector2.new(13.5, 1.8) }

-- Flights of the tug: the frame of its pilot's hips at both ends. A shot has a cabin of its own.
local PORT = Head.Port
local FLIGHTS: { [number]: { From: CFrame, To: CFrame, Clip: string, Title: string, Pace: number } } = {
	[4] = {
		-- The nose stands up a little in both, so the station lies in the middle of the glass and not
		-- at its top for a camera that also sees the hands.
		From = CFrame.lookAt(PORT + v3(7, 15, 140), PORT + v3(-3, 27, 0)),
		To = CFrame.lookAt(PORT + v3(4, 10, 108), PORT + v3(-1, 20, 0)),
		Clip = "Fly", Title = "KR-209 / MOTH 6", Pace = 6.6,
	},
	[5] = {
		-- The last seconds before the mouth: the opening grows from a fifth of the picture to all of it,
		-- and the nose crosses the lip as the shot ends. Slower than 4, as the limit on the screen says,
		-- and the way is as long as five seconds of that speed. The nose stands up so that the upper
		-- arch lies between sill and roof.
		From = C(PORT + v3(0.5, 0.35, 27.3)) * CFrame.Angles(rad(6), rad(1), 0),
		To = C(PORT + v3(0, 0, 1.3)) * CFrame.Angles(rad(6), 0, 0),
		Clip = "Fly", Title = "CORRIDOR LIMIT 5.5", Pace = 5.2,
	},
}
-- The platform of shot 3, and its camera in the platform's own space.
local GANTRY = C(168.6, -6, 159) * CFrame.Angles(0, rad(16), 0)

-- Shot 2: where the astronaut hangs, before the dark inside of the ring and drifting along with
-- the camera, and where the line is tied to the ring.
local FACING = CFrame.lookAt(v3(58.9, 27.3, 104.4), v3(0, 34, 60)).Rotation * CFrame.Angles(0, 0, rad(-14))
local TETHERED, TETHERED_TO = C(61, 25.4, 118.2) * FACING, C(53.4, 24.4, 116.3) * FACING * CFrame.Angles(rad(3), rad(-7), rad(4))
-- The eye on the tread of the middle ring that the line of shot 2 is tied to, near its edge.
local EYE = Ring.Frame(RINGS[2], 17.8, Ring.Radius, 6)
local ANCHOR = EYE:PointToWorldSpace(v3(0, 1.05, 0))
-- Shots 1 and 14: the astronaut hangs ten metres before the lens and drifts along with it, as at
-- the station a figure would be a few pixels high. In 1 the back is to the lens and the face to the
-- torn ring, in 14 the figure looks at the sun with its boots on the bright edge of the planet: any
-- lower and it is a dark spot among the lights of the towns.
local WATCHING = CFrame.lookAt(v3(210, 24, 184), v3(82, -60, 2)).Rotation * CFrame.Angles(0, rad(-28), rad(10))
local OUT, OUT_TO = C(201.1, 17.8, 179.4) * WATCHING, C(193.3, 17, 175.8) * WATCHING * CFrame.Angles(rad(-4), rad(8), rad(-3))
local FACING_SUN = CFrame.lookAt(v3(14, -88, 345), v3(76, -43, 0)).Rotation * CFrame.Angles(0, rad(38), rad(-22))
local DAWNED, DAWNED_TO = C(14.59, -87.02, 333.93) * FACING_SUN, C(26.09, -85.12, 341.33) * FACING_SUN * CFrame.Angles(rad(3), rad(-10), rad(5))

-- The safety lines: where each ends and how thick it is. One that ends beside the lens goes along
-- with the astronaut. Every shot has a line of its own, as the next shot's is laid before the cut.
type Tether = { To: Vector3, Along: boolean, Radius: number, Parts: { BasePart } }
local tethers: { [number]: Tether } = {
	[1] = { To = v3(3.2, -1.8, 6.9), Along = true, Radius = 0.012, Parts = {} },
	[2] = { To = ANCHOR, Along = false, Radius = 0.03, Parts = {} },
	[14] = { To = v3(-2.8, -4.4, 4.6), Along = true, Radius = 0.012, Parts = {} },
}

-- Shot 14: the way to the sun of the look, as long as the edge it draws on the rings is bright.
local DAWN = v3(-0.35, -0.01, -0.93) * 1.05
-- What the planet throws back at the dark machinery by day and by night.
local DAY_SKY, NIGHT_SKY = v3(0.06, 0.08, 0.11), v3(0.012, 0.016, 0.024)

type Mover = { Parts: { [BasePart]: CFrame }, At: CFrame, Axis: Vector3, Turn: number, Drift: Vector3 }
local movers: { Mover } = {}
-- When each shot begins on the clock of what drifts, which runs on over the cuts.
local begins: { [number]: number } = {}
local cabins: { [number]: Tug.Cabin } = {}
local gantry: Gantry.Built? = nil
-- The shot whose own things are to be seen.
local dressed = -1
-- `Only` is the one shot a lamp burns in; the others burn in both shots that see the port.
local portLamps: { { Light: PointLight | SpotLight, Only: number? } } = {}
local earth: { PointLight | SpotLight } = {}
-- The sun on the astronaut of shot 14. The sun stands on the world's horizon, where the engine has
-- no light left, and the rim on the rings is painted by their own shaders.
local rim: Light? = nil
local RIM_AT = v3(-2.57, 1.16, -2.55)
local home = CFrame.identity

local function rings(parent: Instance, origin: CFrame)
	-- The clamps and hatches on the skin wear it too: in clean white they burn in the low sun.
	local skin = Plating.Ring(TEAR_HIGH, TEAR_LOW, 4)
	local wear = { Hull = { Material = skin }, White = { Material = skin, Color = Color3.new(0.85, 0.85, 0.85) } }
	local sectors, streets = Ring.Sectors(wear)
	local hub = Spine.Hub()
	task.wait()
	-- Which sector stands where, so that no two alike meet and no ring repeats another.
	local order = { "152634153624", "341526251436", "613254361425" }
	for index, x in RINGS do
		local middle = origin * C(x, 0, 0) * Ring.Stand
		Stock.Put(hub, parent, middle)
		for place = 0, 11 do
			local from = place * 30
			-- 180 to 270 degrees of the kit hold the tear.
			if index == 1 and from >= 180 and from < 270 then
				continue
			end
			local kind = tonumber(string.sub(order[index], place + 1, place + 1)) :: number
			Stock.Put(sectors[kind], parent, middle * CFrame.Angles(0, 0, rad(from)))
		end
	end
	-- The kit counts its angles the other way round and from the back.
	local high, low = 180 - TEAR_HIGH, 180 - TEAR_LOW
	local middle = origin * C(RINGS[1], 0, 0) * Ring.Stand
	Stock.Put(streets[2], parent, middle * CFrame.Angles(0, 0, rad(180)))
	Stock.Put(Ring.Broken("TornHigh", 11, 180, high - 180, 1, BITE_HIGH, false, wear), parent, middle)
	task.wait()
	Stock.Put(Ring.Broken("TornLow", 12, low, 270 - low, -1, BITE_LOW, true, wear), parent, middle)
	Stock.Put(Ring.Strands("Strands", high, low), parent, middle)
	task.wait()

	Stock.Build("Eye", parent, origin * EYE, function(batch)
		local S = Kit.Shape
		Kit.Piece(batch)
		S.Box(batch, "Metal", C(0, 0.15, 0), v3(2.6, 0.3, 1.8), 0.06)
		S.Box(batch, "Orange", C(0, 0.34, 0), v3(1.5, 0.14, 1.1), 0.04)
		local loop: { Vector3 } = {}
		for step = 0, 10 do
			local angle = step / 10 * math.pi
			table.insert(loop, v3(math.cos(angle) * 0.5, 0.4 + math.sin(angle) * 0.65, 0))
		end
		S.Pipe(batch, "Aluminium", loop, 0.12, { Bend = 0.1, Sides = 8 })
		S.Pipe(batch, "Metal", { v3(-0.24, 1.05, 0), v3(0.24, 1.05, 0) }, 0.2, { Sides = 8 })
	end, { Detail = 0.5, Seed = 16 })

	-- A slab of the ring came loose and drifts beside the gap, turned half about.
	local slab = C(RINGS[1] - 21, 0, 0) * Ring.Stand * CFrame.Angles(0, 0, rad(180 + 24)) * C(69, 0, 3) * CFrame.Angles(rad(24), rad(-38), rad(17))
	table.insert(movers, { Parts = Stock.Put(Ring.Slab(wear), parent, origin * slab, 0.5), At = slab, Axis = Vector3.xAxis, Turn = 0.008, Drift = v3(-0.03, -0.05, 0.02) })

	-- Scrap that drifts in and round the gap.
	local random = Random.new(8)
	local function way(): Vector3
		return v3(random:NextNumber(-1, 1), random:NextNumber(-1, 1), random:NextNumber(0.1, 1)).Unit
	end
	-- Seen in shot 3 past the lit box on the rail, a scrap would look stuck to it.
	local lens = GANTRY:PointToWorldSpace(v3(1.32, 2, 1.69))
	local sight = (GANTRY:PointToWorldSpace(v3(0.72, 1.22, -0.44)) - lens).Unit
	local function clear(place: () -> Vector3): Vector3
		local at = place()
		for _ = 1, 20 do
			if (at - lens).Unit:Dot(sight) < math.cos(rad(8)) then
				break
			end
			at = place()
		end
		return at
	end
	for kind = 1, 3 do
		local scrap = Ring.Scrap("Scrap" .. kind, 20 + kind, 1.4 + kind * 1.1, wear)
		-- Small pieces hang close to both wounds.
		for piece = 1, 4 do
			local angle = if piece % 2 == 0 then TEAR_LOW + random:NextNumber(3, 11) else TEAR_HIGH - random:NextNumber(-5, 9)
			local at = clear(function()
				return Ring.Out(angle) * random:NextNumber(57, 71) + v3(RINGS[1] + random:NextNumber(-15, 8), 0, 0)
			end)
			local frame = C(at) * CFrame.Angles(random:NextNumber(0, 6), random:NextNumber(0, 6), 0)
			table.insert(movers, { Parts = Stock.Put(scrap, parent, origin * frame, random:NextNumber(0.12, 0.34)), At = frame, Axis = way(), Turn = random:NextNumber(-0.12, 0.12), Drift = way() * 0.06 })
		end
		for _ = 1, 5 do
			local at = clear(function()
				return Ring.Out(random:NextNumber(TEAR_LOW - 4, TEAR_HIGH + 6)) * random:NextNumber(58, 76) + v3(RINGS[1] + random:NextNumber(-20, 18), 0, 0)
			end)
			local frame = C(at) * CFrame.Angles(random:NextNumber(0, 6), random:NextNumber(0, 6), 0)
			table.insert(movers, {
				Parts = Stock.Put(scrap, parent, origin * frame, random:NextNumber(0.35, 1)),
				At = frame,
				Axis = way(),
				Turn = random:NextNumber(-0.09, 0.09),
				Drift = way() * 0.14,
			})
		end
	end
end

local function spine(parent: Instance, origin: CFrame)
	local modules = Spine.Modules("Module", 4.6)
	task.wait()
	local random = Random.new(14)
	local last = 0
	local function put(x: number, scale: number)
		local kind = random:NextInteger(1, #modules)
		if kind == last then
			kind = kind % #modules + 1
		end
		last = kind
		-- Quarter turns and the other way round make eight of each kind.
		local flip = if random:NextNumber() < 0.5 then CFrame.Angles(math.pi, 0, 0) else CFrame.identity
		local turn = CFrame.Angles(0, 0, random:NextInteger(0, 3) * math.pi / 2 + random:NextInteger(0, 1) * rad(22))
		Stock.Put(modules[kind], parent, origin * C(x, 0, 0) * Ring.Stand * turn * flip, scale)
	end
	for gap = 1, 2 do
		local from = RINGS[gap + 1] + 13
		for step = 0, 7 do
			put(from + (step + 0.5) * 124 / 8, 1.03)
		end
	end
	-- The tail gets thinner to its end.
	local x, scale = RINGS[3] - 13, 1
	while x > -440 do
		x -= Spine.Long * scale / 2
		put(x, scale)
		x -= Spine.Long * scale / 2
		scale *= 0.955
	end
	-- What runs past all modules ties them into one body.
	local mains = Stock.Make("Mains", function(batch)
		for _, line in {
			{ 12, 0.75, "Metal" }, { 34, 0.4, "Metal" }, { 61, 0.3, "Aluminium" }, { -22, 0.95, "Metal" }, { -40, 0.4, "Aluminium" }, { 104, 0.6, "Metal" }, { -68, 0.5, "Metal" },
		} :: { { any } } do
			local out = Ring.Out(line[1])
			Kit.Piece(batch)
			Kit.Shape.Pipe(batch, line[3], { v3(12, 0, 0) + out * 10.8, v3(138, 0, 0) + out * 10.8 }, line[2], { Caps = false, Flanges = 14, Sides = 10 })
		end
	end, { Detail = 0.5, Seed = 41 })
	Stock.Put(mains, parent, origin * C(RINGS[2], 0, 0))
	Stock.Put(mains, parent, origin * C(RINGS[3], 0, 0) * CFrame.Angles(rad(25), 0, 0))
	task.wait()

	-- Tanks in clusters: metres along the station, degrees above the side that looks to +Z, metres
	-- from the axis, size. Each stands on its own saddles, close enough for those to reach the hull.
	local tank = Spine.Tank(4.2, 27)
	local big, small = 1, 0.64
	for _, place in {
		{ 99, 98, 17, big }, { 99, 65, 17, big }, { 99, 32, 17, big }, { 64, 86, 17, big }, { 64, 53, 17, big },
		{ 62, -62, 15, small }, { 28, -49, 15, small }, { -48, 55, 15, small }, { -48, 80, 15, small },
		{ -74, -62, 17, big }, { -120, 67, 15, small }, { -122, -52, 15, small }, { -200, 62, 13.6, small }, { -228, -45, 12.6, small },
		{ 150, 74, 20.6, small }, { 150, 92, 20.6, small }, { 151, 55, 20.6, small }, { 150, -57, 20, small }, { 152, -76, 20.4, small },
	} do
		local out = Ring.Out(place[2])
		local at = v3(place[1], 0, 0) + out * place[3]
		Stock.Put(tank, parent, origin * CFrame.fromMatrix(at, out:Cross(Vector3.xAxis), out, Vector3.xAxis), place[4])
	end
	local wide, tall = Spine.Wing(36, 26), Spine.Wing(26, 18)
	for _, wing in {
		{ wide, v3(-140, 36, 5), CFrame.Angles(rad(-28), rad(14), 0) },
		{ tall, v3(32, 3.4, 23), CFrame.Angles(rad(-62), 0, rad(180)) },
		{ tall, v3(-56, -29, 16), CFrame.Angles(rad(-40), rad(-6), rad(180)) },
		{ tall, v3(-262, 28, 0), CFrame.Angles(rad(-20), rad(20), 0) },
	} :: { { any } } do
		Stock.Put(wing[1], parent, origin * C(wing[2] :: Vector3) * wing[3])
	end
	local mast, aerials = Spine.Mast(46), { Spine.Aerial(17, 4), Spine.Aerial(12, 5), Spine.Aerial(9, 6) }
	Stock.Put(mast, parent, origin * C(84, 11, -5))
	Stock.Put(mast, parent, origin * C(-92, 9, -4), 0.8)
	Stock.Put(mast, parent, origin * C(-292, 6, 0), 0.6)
	for _, place in {
		{ 1, 20, 8, 0 }, { 2, 5, 8.5, -2 }, { 3, -8, 11, 5 }, { 1, 168, 20, -4 }, { 2, 176, 20, 5 }, { 3, 181, 20, -2 }, { 1, 244, 20.5, 2 }, { 2, 252, 20.5, -5 }, { 3, 239, 20.5, 6 },
		{ 2, -106, 8, 2 }, { 3, -152, 8, 3 }, { 1, -186, 7.4, 2 }, { 2, -214, 8, 1 }, { 3, -246, 7, 0 }, { 2, -330, 5, 0 },
	} do
		Stock.Put(aerials[place[1]], parent, origin * C(place[2], place[3], place[4]) * CFrame.Angles(0, place[2], 0))
	end
	-- Masts that point down to the planet.
	for _, place in { { 1, 200, -20, 6 }, { 3, 214, -20, 9 }, { 2, 232, -20, 3 }, { 2, 48, -9, 3 }, { 3, -30, -12, 4 }, { 2, -108, -9, 2 }, { 1, 100, -9, 2 } } do
		Stock.Put(aerials[place[1]], parent, origin * C(place[2], place[3], place[4]) * CFrame.Angles(math.pi, place[2], 0), 0.8)
	end
end

-- Two more of the fleet, a few kilometres off and as small as a finger's breadth.
local function fleet(parent: Instance, origin: CFrame)
	local ship = Stock.Make("FarShip", function(batch)
		local S = Kit.Shape
		local lying = CFrame.Angles(math.pi / 2, 0, 0)
		for _, z in { -34, 34 } do
			-- Forty pixels wide at the most, so four faces round are enough.
			local hoop = {}
			for _, corner in { { 48, 9, 0, 1 }, { 60, 9, 0, 1 }, { 60, 9, 1, 0 }, { 60, -9, 1, 0 }, { 60, -9, 0, -1 }, { 48, -9, 0, -1 }, { 48, -9, -1, 0 }, { 48, 9, -1, 0 } } do
				table.insert(hoop, 1, { X = corner[1], Y = corner[2], NX = corner[3], NY = corner[4], Edge = 0 })
			end
			S.Lathe(batch, "White", C(0, 0, z) * lying, hoop, 40)
			for arm = 0, 3 do
				local way = v3(math.cos(arm * math.pi / 2), math.sin(arm * math.pi / 2), 0)
				S.Pipe(batch, "White", { C(0, 0, z).Position, C(0, 0, z).Position + way * 50 }, 3, { Sides = 4, Caps = false })
			end
		end
		S.Cylinder(batch, "White", lying, 13, 260, { Sides = 12 })
		S.Cylinder(batch, "White", C(0, 0, 130) * lying, 20, 60, { Sides = 14 })
		S.Cylinder(batch, "White", C(0, 0, -150) * lying, 7, 90, { Sides = 8 })
		S.Box(batch, "White", C(0, 40, 90), v3(4, 60, 44), 1)
		for step = -5, 5 do
			S.Box(batch, "Metal", C(0, 0, step * 22), v3(30, 14, 8), 1)
		end
		-- From the breach a ring is fifteen pixels high at night. Without lit decks all along the body
		-- the rings stand there alone, as two noughts.
		for side = 0, 3 do
			local turned = CFrame.Angles(0, 0, side * math.pi / 2 + rad(45))
			S.Box(batch, "LampWhite", turned * C(13.2, 0, 6), v3(1, 3, 226), 0.2)
			S.Box(batch, "LampAmber", turned * C(20.2, 0, 130), v3(1, 4, 50), 0.2)
		end
	end, { Detail = 0.25, Seed = 90 })
	Stock.Put(ship, parent, origin * C(-2550, 900, -2250) * CFrame.Angles(0, rad(74), rad(4)))
	Stock.Put(ship, parent, origin * C(-2900, 260, -2500) * CFrame.Angles(rad(8), rad(64), 0), 0.9)
	-- The two that shot 3 sees left of the far ring, above the edge of the planet.
	Stock.Put(ship, parent, origin * C(-4905, 332, -922) * CFrame.Angles(rad(-6), rad(28), rad(5)), 0.55)
	Stock.Put(ship, parent, origin * C(-5653, -471, -1207) * CFrame.Angles(rad(4), rad(20), rad(-3)), 0.55)
end

-- The lamps of the port: what lights the tunnel, and slides over the cabin. Only the shots that
-- look into it have them on, and one alone throws shadows, a cone and not a ball: each side of
-- a light with shadows draws all that stands in the film twice.
local function lamps(parent: Instance, origin: CFrame)
	local function light(at: Vector3, colour: Color3, brightness: number, range: number, towards: Vector3?)
		local place = PORT + at
		local lamp = Kit.Lamp(parent, origin * (if towards ~= nil then CFrame.lookAt(place, PORT + towards) else C(place)), colour, brightness, range,
			{ Name = "PortLamp", Angle = if towards ~= nil then 90 else nil, Shadows = towards ~= nil })
		lamp.Enabled = false
		table.insert(portLamps, { Light = lamp, Only = if towards ~= nil then 5 else nil })
	end
	local amber, white = Color3.fromRGB(255, 160, 66), Color3.fromRGB(255, 232, 204)
	-- White on the first ribs, amber behind, and three on the wall with the door in it.
	light(v3(-4.6, 3.6, -3.2), white, 13, 13)
	light(v3(4.6, 3.6, -3.2), white, 13, 13)
	light(v3(0, 5.2, -7.5), white, 18, 14)
	light(v3(5.2, 4.6, -10), amber, 40, 30, v3(0, 0.5, 6))
	light(v3(-4.4, -2.5, -14), amber, 26, 15)
	light(v3(4.2, 3.4, -19), amber, 26, 15)
	light(v3(-3, 3.8, -26), amber, 26, 15)
	light(v3(-4, 2.6, -34.5), amber, 44, 14)
	light(v3(4, 2.6, -34.5), amber, 44, 14)
	light(v3(0, -4, -34.5), amber, 36, 14)
	light(v3(8, 11, 3), amber, 9, 10)
	light(v3(-11.5, 2, 1.5), amber, 9, 10)
end

-- What the planet throws back at the near hub, its tanks and the neck, which turn their shaded side
-- to shots 1 and 3. The gold is the kit's and knows no light of the planet, as the rest here does.
local function earthlight(parent: Instance, origin: CFrame)
	for _, at in { v3(153, 0, 42), v3(153, -46, 30) } do
		local lamp = Kit.Lamp(parent, origin * C(at), Color3.fromRGB(96, 156, 255), 130, 72, { Name = "Earthlight" })
		lamp.Enabled = false
		table.insert(earth, lamp)
	end
end

local function build(parent: Instance, origin: CFrame)
	local began = os.clock()
	home, dressed = origin, -1
	table.clear(movers)
	table.clear(portLamps)
	table.clear(earth)
	table.clear(cabins)
	gantry = nil
	Machine.Port(origin:PointToWorldSpace(PORT), 0.3)
	rings(parent, origin)
	spine(parent, origin)
	Head.Build(parent, origin, { Hull = { Material = Plating.Head() } })
	fleet(parent, origin)
	lamps(parent, origin)
	earthlight(parent, origin)
	rim = Kit.Lamp(parent, origin * C(DAWNED.Position + RIM_AT), Color3.fromRGB(255, 172, 92), 130, 7, { Name = "Rim" })
	rim.Enabled = false
	task.wait()
	local made = os.clock()
	Stock.Finish()
	task.wait()
	for _, line in tethers do
		line.Parts = Gantry.Tubes("Tether", parent, 84, line.Radius, Stock.Shade(214, 202, 178))
		if not line.Along then
			-- Its far end is a hundred metres off and would be thinner than half a pixel.
			for index, part in line.Parts do
				local thick = line.Radius * (1.4 + 1.8 * index / #line.Parts)
				part.Size = v3(thick, thick, thick)
			end
		end
	end
	print(string.format("Derelict: exterior built %d triangles in %.2f s and placed them in %.2f s, %d stand in %d parts, %d kinds",
		Stock.Triangles, made - began, os.clock() - made, Stock.Placed, Stock.Parts, Stock.Runs))
end

local function flightAt(shot: number, seconds: number): CFrame
	local flight = FLIGHTS[shot]
	return home * flight.From:Lerp(flight.To, math.clamp(seconds / 5, 0, 1))
end

-- Poses a cabin for a moment of its flight.
local function fly(shot: number, seconds: number)
	local flight = FLIGHTS[shot]
	local hips = flightAt(shot, seconds)
	-- Against the way in and not the nose, which is tilted for the picture.
	local way = PORT - home:PointToObjectSpace(hips.Position)
	Tug.Step(cabins[shot], hips, flight.Clip, seconds, flight.Pace, v3(way.X, way.Y, math.max(-way.Z + 34, 0)))
end

-- The platform of shot 3, out of sight until that shot is on.
local function platform(parent: Instance, origin: CFrame)
	local rig = Gantry.Stock()
	Stock.Finish()
	local built = Gantry.Build(parent, origin * GANTRY, rig)
	Stock.Show(built.Parts, false)
	Gantry.Step(built, 0)
	gantry = built
end

-- The two cabins of the tug, out of sight and each at the start of its flight.
local function tug(parent: Instance, _origin: CFrame)
	local goods = Tug.Stock()
	Stock.Finish()
	for shot, flight in FLIGHTS do
		task.wait()
		local cabin = Tug.Build(parent, goods, flight.Title, shot == 4)
		Tug.Show(cabin, false)
		cabins[shot] = cabin
		fly(shot, 0)
	end
end

-- Shows what a shot has for itself and hides what the others have. A cabin goes back to the
-- start of its flight while it is hidden, so it does not jump when its shot comes.
local function dress(shot: number)
	dressed = shot
	for index, cabin in cabins do
		Tug.Show(cabin, index == shot)
		if index ~= shot then
			fly(index, 0)
		end
	end
	for _, lamp in portLamps do
		lamp.Light.Enabled = shot == 5 or (shot == 4 and lamp.Only == nil)
	end
	for _, lamp in earth do
		lamp.Enabled = shot == 1 or shot == 3
	end
	if gantry ~= nil then
		Stock.Show(gantry.Parts, shot == 3)
		if shot ~= 3 then
			Gantry.Step(gantry, 0)
		end
	end
	if rim ~= nil then
		rim.Enabled = shot == 14
	end
	for index, line in tethers do
		for _, part in line.Parts do
			part.Visible = index == shot
		end
	end
	Plating.Dawn(if shot == 14 then DAWN else Vector3.zero)
	Machine.Light(if shot == 14 then NIGHT_SKY else DAY_SKY, if shot == 14 then DAWN * 0.75 else Vector3.zero, if shot == 5 then 0.2 else 0)
end

local function step(shot: number, seconds: number)
	if dressed ~= shot then
		dress(shot)
	end
	if cabins[shot] ~= nil then
		fly(shot, seconds)
	end
	if gantry ~= nil and shot == 3 then
		Gantry.Step(gantry, seconds)
	end
	local since = begins[shot] + seconds
	for _, mover in movers do
		local at = home * C(mover.Drift * since) * mover.At * CFrame.fromAxisAngle(mover.Axis, mover.Turn * since)
		for part, offset in mover.Parts do
			part.CFrame = at * offset
		end
	end
end

-- A safety line runs from the belt to where it ends. Nothing pulls on it, so it lies in wide slow
-- bows, tighter ones near the belt.
local function follow(shot: number, seconds: number, figure: Types.Figure)
	local line = tethers[shot]
	if line == nil then
		return
	end
	local belt = home:PointToObjectSpace((figure :: any):At("Tether").Position)
	local ends = if line.Along then belt + line.To else line.To
	-- In the near shots the left fist holds the line, so it goes from the belt through that.
	local from = if line.Along then home:PointToObjectSpace((figure :: any):At("Line").Position) else belt
	-- A short line lies in bows as wide for its length as here; the long one of shot 2 is nearly paid out.
	local size = (ends - from).Magnitude / (if line.Along then 90 else 220)
	local points: { Vector3 } = if line.Along then { belt } else {}
	for index = 0, 16 do
		-- Closer together near the belt, where the lens sees each bend.
		local t = (index / 16) ^ 1.5
		local slack = math.sin(t * math.pi) ^ 0.7
		table.insert(points, from:Lerp(ends, t) + v3(
			math.sin(t * 9 + seconds * 0.22) * 3.4,
			-5.5 * slack + math.sin(t * 11 + 1 + seconds * 0.3) * 2.2,
			math.cos(t * 7 + seconds * 0.18) * 3
		) * slack * size)
	end
	Gantry.Lay(line.Parts, points, home)
	if shot == 14 and rim ~= nil then
		(rim.Parent :: BasePart).CFrame = home * C(belt + RIM_AT)
	end
end

-- Two keys that hold one lens.
local function drift(eye: Vector3, eyeTo: Vector3, aim: Vector3, aimTo: Vector3, fov: number, roll: number, rollTo: number?): { Key }
	return {
		{ At = 0, Eye = eye, Aim = aim, Fov = fov, Roll = roll },
		{ At = 1, Eye = eyeTo, Aim = aimTo, Fov = fov, Roll = rollTo or roll },
	}
end

-- Keys that ride on a frame that goes from one place to another.
local function aboard(from: CFrame, to: CFrame, eye: Vector3, eyeTo: Vector3, aim: Vector3, aimTo: Vector3, fov: number, focus: number, roll: number): { Key }
	return {
		{ At = 0, Eye = from:PointToWorldSpace(eye), Aim = from:PointToWorldSpace(aim), Fov = fov, Focus = focus, Roll = roll },
		{ At = 1, Eye = to:PointToWorldSpace(eyeTo), Aim = to:PointToWorldSpace(aimTo), Fov = fov, Focus = focus, Roll = roll },
	}
end

local HIPS = C(0, 0.97, 0)
local Exterior: Types.SetModule = {
	Name = "Exterior",
	Build = build,
	Later = {
		{ Name = "Gantry", Shots = { 3 }, Build = platform },
		{ Name = "Tug", Shots = { 4, 5 }, Build = tug },
	},
	Step = step,
	Follow = follow,
	Shots = {
		{
			Id = 1, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v3(210, 24, 184), v3(202, 23, 180), v3(82, -60, 2), v3(80, -59, 2), 49, -15, -14.4),
			Cues = { { At = 0, Clip = "Scout", From = OUT, To = OUT_TO } },
		},
		{
			Id = 2, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v3(68, 26, 134), v3(61, 25, 133), v3(4, -8, 0), v3(1, -8, 0), 46, -9, -10),
			Cues = { { At = 0, Clip = "Tether", From = TETHERED, To = TETHERED_TO } },
		},
		{
			Id = 3, Seconds = 5, Look = "GantryDay",
			Keys = aboard(GANTRY, GANTRY, v3(1.4, 1.98, 1.72), v3(1.24, 2.02, 1.66), v3(-0.16, 1.5, -1.6), v3(-0.16, 1.62, -1.6), 50, 2.1, -8),
			Cues = { { At = 0, Clip = "GripRail", From = GANTRY * HIPS } },
		},
		-- From under the roof, beside the right shoulder: both hands on their sticks, the whole display
		-- and the whole name on the hull, and the helmet no more than a fifth of the width.
		{
			Id = 4, Seconds = 5, Look = "CockpitDay",
			Keys = aboard(FLIGHTS[4].From, FLIGHTS[4].To, v3(0.72, 1.3, 0.35), v3(0.69, 1.3, 0.29), v3(0.16, 0.6, -0.85), v3(0.24, 0.58, -0.85), 78, 1.6, 0),
			Cues = { { At = 0, Clip = "Fly", From = FLIGHTS[4].From, To = FLIGHTS[4].To } },
		},
		-- Through the pilot's own eyes, both gloves under the glass. The lens is inside the helmet, so
		-- the near plane lies past the visor, and short of the sleeves.
		{
			Id = 5, Seconds = 5, Look = "CockpitTunnel", Near = 0.3,
			Keys = aboard(FLIGHTS[5].From, FLIGHTS[5].To, v3(0.015, 0.75, 0.08), v3(-0.015, 0.745, 0.055), v3(-0.02, 0.5, -0.9), v3(0.02, 0.51, -0.9), 80, 1.6, 0),
			Cues = { { At = 0, Clip = "Fly", From = FLIGHTS[5].From, To = FLIGHTS[5].To } },
		},
		{
			-- From below, so that the station stands over the planet's edge. The turn of the look puts
			-- the sun on that edge in the gap between the two far rings, all through the drift. The
			-- lettering stands in the empty sky on the right, under the head and past the torn ring.
			Id = 14, Seconds = 10, Look = "Sunrise",
			Keys = drift(v3(14, -88, 345), v3(26, -86, 352), v3(76, -43, 0), v3(84, -43, 0), 47, 15),
			Cues = { { At = 0, Clip = "Signal", From = DAWNED, To = DAWNED_TO } },
		},
	},
}

-- The last shot of the film leads back to the first, so it ends where that one begins.
local clock = 0
for _, shot in Exterior.Shots do
	begins[shot.Id] = if shot.Id == 14 then -shot.Seconds else clock
	clock += shot.Seconds
end

return Exterior
