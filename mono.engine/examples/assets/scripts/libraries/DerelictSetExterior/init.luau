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
local TEAR_HIGH, TEAR_LOW = -31.5, -78

-- Flights of the tug: the frame of its pilot's hips at both ends. A shot has a cabin of its
-- own, as one that jumped at the cut would be seen half way for a tick.
local PORT = Head.Port
-- The nose hangs a little, so the port lies over the desk and not behind the radar.
local NOSE = CFrame.Angles(rad(-7), 0, 0)
local FLIGHTS: { [number]: { From: CFrame, To: CFrame, Clip: string, Title: string, Pace: number } } = {
	[4] = {
		From = CFrame.lookAt(PORT + v3(7, 15, 140), PORT + v3(-3, 4, 0)) * NOSE,
		To = CFrame.lookAt(PORT + v3(4, 10, 108), PORT + v3(-1, 2, 0)) * NOSE,
		Clip = "Fly", Title = "KR-209 / MOTH 6", Pace = 6.6,
	},
	[5] = {
		From = C(PORT + v3(0.6, 0.4, 48)) * CFrame.Angles(0, rad(0.6), 0) * NOSE,
		To = C(PORT + v3(0.1, -0.9, 2)) * NOSE,
		Clip = "Fly", Title = "CORRIDOR LIMIT 10.0", Pace = 9.2,
	},
}
-- The platform of shot 3, and its camera in the platform's own space.
local GANTRY = C(168.6, -6, 159) * CFrame.Angles(0, rad(16), 0)

-- Shot 2: where the astronaut hangs, and where the line is tied to the ring.
local TETHERED = CFrame.lookAt(v3(58.9, 27.3, 104.4), v3(0, 34, 60)) * CFrame.Angles(0, 0, rad(-14))
local ANCHOR = v3(-7, 20, 62.4)

type Mover = { Parts: { [BasePart]: CFrame }, At: CFrame, Axis: Vector3, Turn: number, Drift: Vector3 }
local movers: { Mover } = {}
local cabins: { [number]: Tug.Cabin } = {}
local gantry: Gantry.Built? = nil
-- The shot whose own things are to be seen.
local dressed = -1
local tether: { BasePart } = {}
-- `Only` is the one shot a lamp burns in; the others burn in both shots that see the port.
local portLamps: { { Light: PointLight | SpotLight, Only: number? } } = {}
local home = CFrame.identity

local function rings(parent: Instance, origin: CFrame)
	local wear = { Hull = { Material = Plating.Ring(TEAR_HIGH, TEAR_LOW, 4) } }
	local sectors = Ring.Sectors(wear)
	local hub = Spine.Hub()
	task.wait()
	-- Which sector stands where, so that no two alike meet and no ring repeats another.
	local order = { "152634153624", "341526251436", "613254361425" }
	for index, x in RINGS do
		local middle = origin * C(x, 0, 0) * Ring.Stand
		Stock.Put(hub, parent, middle)
		for place = 0, 11 do
			local from = place * 30
			-- 210 to 270 degrees of the kit hold the tear.
			if index == 1 and (from == 210 or from == 240) then
				continue
			end
			local kind = tonumber(string.sub(order[index], place + 1, place + 1)) :: number
			Stock.Put(sectors[kind], parent, middle * CFrame.Angles(0, 0, rad(from)))
		end
	end
	-- The kit counts its angles the other way round and from the back.
	local high, low = 180 - TEAR_HIGH, 180 - TEAR_LOW
	local middle = origin * C(RINGS[1], 0, 0) * Ring.Stand
	Stock.Put(Ring.Broken("TornHigh", 11, 210, high - 210, 1, wear), parent, middle)
	task.wait()
	Stock.Put(Ring.Broken("TornLow", 12, low, 270 - low, -1, wear), parent, middle)
	Stock.Put(Ring.Strands("Strands", high, low), parent, middle)
	task.wait()

	-- A slab of the ring hangs out of the upper end, turned half about, and swings by a hair.
	local slab = C(RINGS[1] - 9, 0, 0) * Ring.Stand * CFrame.Angles(0, 0, rad(180 + 46)) * C(67.5, 0, 3) * CFrame.Angles(rad(24), rad(-38), rad(17))
	table.insert(movers, { Parts = Stock.Put(Ring.Slab(wear), parent, origin * slab), At = slab, Axis = Vector3.xAxis, Turn = 0.008, Drift = v3(-0.03, -0.05, 0.02) })

	-- Scrap that drifts in and round the gap.
	local random = Random.new(8)
	local function way(): Vector3
		return v3(random:NextNumber(-1, 1), random:NextNumber(-1, 1), random:NextNumber(0.1, 1)).Unit
	end
	for kind = 1, 3 do
		local scrap = Ring.Scrap("Scrap" .. kind, 20 + kind, 1.4 + kind * 1.1, wear)
		for _ = 1, 5 do
			local angle = random:NextNumber(TEAR_LOW - 4, TEAR_HIGH + 6)
			local at = Ring.Out(angle) * random:NextNumber(58, 76) + v3(RINGS[1] + random:NextNumber(-20, 18), 0, 0)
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
			{ 12, 0.75, "White" }, { 34, 0.4, "Metal" }, { 61, 0.3, "Aluminium" }, { -22, 0.95, "Metal" }, { -40, 0.4, "White" }, { 104, 0.6, "Metal" }, { -68, 0.5, "Metal" },
		} :: { { any } } do
			local out = Ring.Out(line[1])
			Kit.Piece(batch)
			Kit.Shape.Pipe(batch, line[3], { v3(12, 0, 0) + out * 10.8, v3(138, 0, 0) + out * 10.8 }, line[2], { Caps = false, Flanges = 14, Sides = 10 })
		end
	end, { Detail = 0.5, Seed = 41 })
	Stock.Put(mains, parent, origin * C(RINGS[2], 0, 0))
	Stock.Put(mains, parent, origin * C(RINGS[3], 0, 0) * CFrame.Angles(rad(25), 0, 0))
	task.wait()

	local tank = Spine.Tank(4.2, 27)
	local big, small = 1, 0.64
	local along = Ring.Stand
	for _, place in {
		{ big, v3(98, 17, 7) }, { big, v3(98, 17.5, -2.4) }, { big, v3(74, 9.5, 14.5) }, { big, v3(62, 21, 1) },
		{ small, v3(62, -17, 9) }, { small, v3(28, -14, 12) }, { small, v3(-48, 13, 9) }, { small, v3(-48, 15.5, 2.5) },
		{ big, v3(-74, -15, 8) }, { small, v3(-120, 14, 6) }, { small, v3(-122, -13, 10) }, { small, v3(-200, 13, 7) }, { small, v3(-228, -9, 9) },
		{ small, v3(150, 20.5, 6) }, { small, v3(150, 22, -0.5) }, { small, v3(151, 17, 12) }, { small, v3(150, -17, 11) }, { small, v3(152, -20, 5) },
	} :: { { any } } do
		Stock.Put(tank, parent, origin * C(place[2] :: Vector3) * along, place[1])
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
		{ 1, 20, 12, 0 }, { 2, 5, 13, -2 }, { 3, -8, 12, 5 }, { 1, 168, 20, -4 }, { 2, 176, 20, 5 }, { 3, 181, 20, -2 }, { 1, 244, 20.5, 2 }, { 2, 252, 20.5, -5 }, { 3, 239, 20.5, 6 },
		{ 2, -106, 10, 2 }, { 3, -152, 10, 3 }, { 1, -186, 9, 2 }, { 2, -214, 8, 1 }, { 3, -246, 7, 0 }, { 2, -330, 5, 0 },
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
			S.Ring(batch, "White", C(0, 0, z), 60, 18, 12, {})
			for arm = 0, 3 do
				local way = v3(math.cos(arm * math.pi / 2), math.sin(arm * math.pi / 2), 0)
				S.Pipe(batch, "Metal", { C(0, 0, z).Position, C(0, 0, z).Position + way * 50 }, 2, { Sides = 4, Caps = false })
			end
		end
		S.Cylinder(batch, "White", C(0, 0, 0) * lying, 9, 260, { Sides = 12 })
		S.Cylinder(batch, "White", C(0, 0, 130) * lying, 17, 60, { Sides = 14 })
		S.Cylinder(batch, "Metal", C(0, 0, -150) * lying, 5, 90, { Sides = 8 })
		S.Box(batch, "White", C(0, 40, 90), v3(4, 60, 44), 1)
		for step = -5, 5 do
			S.Box(batch, "Metal", C(0, 0, step * 22), v3(26, 14, 8), 1)
		end
	end, { Detail = 0.25, Seed = 90 })
	Stock.Put(ship, parent, origin * C(-2550, 900, -2250) * CFrame.Angles(0, rad(74), rad(4)))
	Stock.Put(ship, parent, origin * C(-2900, 260, -2500) * CFrame.Angles(rad(8), rad(64), 0), 0.9)
end

-- The lamps of the port: what lights the tunnel, and slides over the cabin. Only the shots that
-- look into it have them on, and one alone throws shadows, a cone and not a ball: each side of
-- a light with shadows draws all that stands in the film twice.
local function lamps(parent: Instance, origin: CFrame)
	local function light(at: Vector3, colour: Color3, brightness: number, range: number, towards: Vector3?)
		local bulb = Instance.new("Part")
		bulb.Name = "PortLamp"
		bulb.Anchored, bulb.CanCollide, bulb.CanQuery, bulb.CanTouch = true, false, false, false
		bulb.CastShadow, bulb.Visible = false, false
		bulb.Size = Vector3.one * 0.1
		bulb.CFrame = origin * C(PORT + at)
		if towards ~= nil then
			bulb.CFrame = origin * CFrame.lookAt(PORT + at, PORT + towards)
			local spot = Instance.new("SpotLight")
			spot.Face = Enum.NormalId.Front
			spot.Color, spot.Brightness, spot.Range, spot.Angle, spot.Shadows, spot.Enabled = colour, brightness, range, 90, true, false
			spot.Parent = bulb
			table.insert(portLamps, { Light = spot, Only = 5 })
		else
			local ball = Instance.new("PointLight")
			ball.Color, ball.Brightness, ball.Range, ball.Shadows, ball.Enabled = colour, brightness, range, false, false
			ball.Parent = bulb
			table.insert(portLamps, { Light = ball })
		end
		bulb.Parent = parent
	end
	local amber, white = Color3.fromRGB(255, 160, 66), Color3.fromRGB(255, 232, 204)
	light(v3(-4.8, 4.6, -4), white, 9, 16)
	light(v3(5.2, 4.6, -10), amber, 22, 30, v3(0, 0.5, 6))
	light(v3(-5, -3.5, -17), amber, 10, 17)
	light(v3(4.4, 4.4, -24), white, 8, 16)
	light(v3(0, 0.6, -34), amber, 12, 18)
	light(v3(8, 11, 3), amber, 5, 9)
	light(v3(-11.5, 2, 1.5), amber, 5, 9)
end

local function build(parent: Instance, origin: CFrame)
	local began = os.clock()
	home, dressed = origin, -1
	table.clear(movers)
	table.clear(portLamps)
	rings(parent, origin)
	spine(parent, origin)
	Head.Build(parent, origin, { Hull = { Material = Plating.Head() } })
	fleet(parent, origin)
	lamps(parent, origin)
	task.wait()
	local rig, stock = Gantry.Stock(), Tug.Stock()
	local made = os.clock()
	Stock.Finish()
	gantry = Gantry.Build(parent, origin * GANTRY, rig)
	tether = Gantry.Tubes("Tether", parent, 60, 0.02, Color3.fromRGB(210, 196, 168))
	for shot in FLIGHTS do
		cabins[shot] = Tug.Build(parent, stock)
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
	local way = (hips * NOSE:Inverse()):PointToObjectSpace((home * C(PORT)).Position)
	Tug.Step(cabins[shot], hips, flight.Clip, seconds, flight.Title, flight.Pace, v3(way.X, way.Y, math.max(-way.Z + 34, 0)))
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
	if gantry ~= nil then
		Stock.Show(gantry.Parts, shot == 3)
	end
	for _, part in tether do
		part.Visible = shot == 2
	end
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
	for _, mover in movers do
		local at = home * C(mover.Drift * seconds) * mover.At * CFrame.fromAxisAngle(mover.Axis, mover.Turn * seconds)
		for part, offset in mover.Parts do
			part.CFrame = at * offset
		end
	end
end

-- The line of shot 2 runs from the belt to a rail of the ring and hangs in slow bows.
local function follow(shot: number, seconds: number, figure: Types.Figure)
	if shot ~= 2 then
		return
	end
	local belt = home:PointToObjectSpace((figure :: any):At("Tether").Position)
	local points: { Vector3 } = {}
	for index = 0, 8 do
		local t = index / 8
		local slack = math.sin(t * math.pi)
		table.insert(points, belt:Lerp(ANCHOR, t) + v3(
			math.sin(t * 7 + seconds * 0.4) * 0.8,
			-1.9 + math.sin(t * 5 + 1 + seconds * 0.5) * 0.7,
			math.cos(t * 6 + seconds * 0.3) * 0.9
		) * slack)
	end
	Gantry.Lay(tether, points, home)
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
-- The flights are seen by the pilot: both sleeves on the sticks, the radar between them. True eyes
-- would see little but knees, so the lens sits in the back of the figure and the near plane cuts
-- the body away up to the wrists' side of the chest.
local PILOT, AHEAD, CUT = v3(0, 0.5, 0.1), v3(0, -0.23, -1), 0.4
local Exterior: Types.SetModule = {
	Name = "Exterior",
	Build = build,
	Step = step,
	Follow = follow,
	Shots = {
		{
			Id = 1, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v3(210, 24, 184), v3(202, 23, 180), v3(82, -60, 2), v3(80, -59, 2), 49, -15, -14.4),
		},
		{
			Id = 2, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v3(68, 26, 134), v3(61, 25, 133), v3(4, -8, 0), v3(1, -8, 0), 46, -9, -10),
			Cues = { { At = 0, Clip = "Tether", From = TETHERED, To = TETHERED * C(0.5, 0.2, -1.2) } },
		},
		{
			Id = 3, Seconds = 5, Look = "OrbitDay",
			Keys = aboard(GANTRY, GANTRY, v3(1.4, 1.98, 1.72), v3(1.24, 2.02, 1.66), v3(-0.16, 1.5, -1.6), v3(-0.16, 1.62, -1.6), 50, 2.1, -8),
			Cues = { { At = 0, Clip = "GripRail", From = GANTRY * HIPS } },
		},
		{
			Id = 4, Seconds = 5, Look = "CockpitDay",
			Keys = aboard(FLIGHTS[4].From, FLIGHTS[4].To, PILOT, PILOT, PILOT + AHEAD, PILOT + AHEAD, 72, 1, 0),
			Near = CUT,
			Cues = { { At = 0, Clip = "Fly", From = FLIGHTS[4].From, To = FLIGHTS[4].To } },
		},
		{
			Id = 5, Seconds = 5, Look = "CockpitTunnel",
			Keys = aboard(FLIGHTS[5].From, FLIGHTS[5].To, PILOT, PILOT, PILOT + AHEAD, PILOT + AHEAD, 72, 1, 0),
			Near = CUT,
			Cues = { { At = 0, Clip = "Fly", From = FLIGHTS[5].From, To = FLIGHTS[5].To } },
		},
		{
			-- From below, so that the station stands over the planet's edge. The turn of the look puts
			-- the sun on that edge in the gap between the two far rings, clear of the title.
			Id = 14, Seconds = 10, Look = "Sunrise",
			Keys = drift(v3(14, -88, 345), v3(26, -86, 352), v3(-12, -24, 0), v3(-6, -24, 0), 47, 14),
		},
	},
}
return Exterior
