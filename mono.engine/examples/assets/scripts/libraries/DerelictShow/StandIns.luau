--!strict
-- Grey sets for the fourteen shots, with the framing of the film. `Space Demo.luau` uses one
-- of these for each set library that is not there, and a set library starts from the keys
-- and cues of its stand-in. Only the big masses are here: what the picture is made of.
local Lighting = game:GetService("Lighting")
local Types = require(script.Parent.Types)

type Key = Types.CameraKey
local v = Vector3.new
local PALE, STEEL, DARK = Color3.fromRGB(188, 186, 178), Color3.fromRGB(96, 98, 102), Color3.fromRGB(38, 40, 44)
local YELLOW, AMBER = Color3.fromRGB(206, 142, 24), Color3.fromRGB(255, 170, 70)
local GREEN, BLUE = Color3.fromRGB(94, 118, 98), Color3.fromRGB(120, 160, 190)

-- Two keys that hold one lens.
local function drift(eye: Vector3, eyeTo: Vector3, aim: Vector3, aimTo: Vector3, fov: number, roll: number?): { Key }
	return {
		{ At = 0, Eye = eye, Aim = aim, Fov = fov, Roll = roll },
		{ At = 1, Eye = eyeTo, Aim = aimTo, Fov = fov, Roll = roll },
	}
end

-- A person at `at` who looks towards `towards`.
local function stand(at: Vector3, towards: Vector3): CFrame
	return CFrame.lookAt(at, at + towards)
end

type Builder = {
	Box: (name: string, size: Vector3, frame: CFrame, colour: Color3) -> Part,
	Tube: (name: string, radius: number, from: Vector3, to: Vector3, colour: Color3) -> Part,
	Lamp: (name: string, at: Vector3, colour: Color3, brightness: number, range: number) -> Part,
}

-- Makes parts from places in set space.
local function builder(parent: Instance, origin: CFrame): Builder
	local function made(name: string, shape: Enum_PartType, size: Vector3, frame: CFrame, colour: Color3): Part
		local part = Instance.new("Part")
		part.Name = name
		part.Shape = shape
		part.Size = size
		part.CFrame = origin * frame
		part.Color = colour
		part.Anchored = true
		part.CanCollide = false
		part.Parent = parent
		return part
	end
	return {
		Box = function(name, size, frame, colour)
			return made(name, Enum.PartType.Block, size, frame, colour)
		end,
		Tube = function(name, radius, from, to, colour)
			local along = to - from
			local side = if math.abs(along.Unit.X) > 0.9 then Vector3.yAxis else Vector3.xAxis
			local frame = CFrame.lookAt((from + to) / 2, to, side) * CFrame.Angles(math.pi / 2, 0, 0)
			return made(name, Enum.PartType.Cylinder, v(radius * 2, along.Magnitude, radius * 2), frame, colour)
		end,
		Lamp = function(name, at, colour, brightness, range)
			local part = made(name, Enum.PartType.Ball, Vector3.one * 0.14, CFrame.new(at), colour)
			part.Material = Enum.Material.Neon
			local light = Instance.new("PointLight")
			light.Color = colour
			light.Brightness = brightness
			light.Range = range
			light.Parent = part
			return part
		end,
	}
end

-- Exterior ------------------------------------------------------------------------------

-- The station lies along X. The torn ring is the one at the near end.
local RINGS = { 130, -20, -170 }
local RING_RADIUS, RING_WIDTH = 55, 20

-- The tug's flight: where its pilot's hips are and what is ahead, for the two shots in it.
-- Both are straight lines, so the camera keys can ride along with the same two ends.
local TUNNEL = v(262, -4, 0)
local FLIGHTS: { [number]: { From: CFrame, To: CFrame } } = {
	[4] = {
		From = CFrame.lookAt(v(290, 26, 190), v(150, 4, 10)),
		To = CFrame.lookAt(v(268, 22, 160), v(150, 4, 4)),
	},
	[5] = {
		From = CFrame.lookAt(TUNNEL + v(62, 0, 0), TUNNEL),
		To = CFrame.lookAt(TUNNEL + v(30, 0, 0), TUNNEL),
	},
}

-- Keys that ride in the tug, from places by its pilot's hips.
local function aboard(flight: { From: CFrame, To: CFrame }, eye: Vector3, eyeTo: Vector3, aim: Vector3, fov: number): { Key }
	return {
		{ At = 0, Eye = flight.From:PointToWorldSpace(eye), Aim = flight.From:PointToWorldSpace(aim), Fov = fov, Focus = 1.6 },
		{ At = 1, Eye = flight.To:PointToWorldSpace(eyeTo), Aim = flight.To:PointToWorldSpace(aim), Fov = fov, Focus = 1.6 },
	}
end

local tug: { [BasePart]: CFrame } = {}
local exteriorOrigin = CFrame.identity

local function buildExterior(parent: Instance, origin: CFrame)
	exteriorOrigin = origin
	local make = builder(parent, origin)
	make.Tube("Spine", 7, v(-320, 0, 0), v(200, 0, 0), STEEL)
	make.Tube("Hull", 17, v(150, 0, 0), v(256, 0, 0), PALE)
	make.Box("NameBand", v(60, 9, 1), CFrame.new(208, 4, 17), YELLOW)
	for index, x in RINGS do
		for step = 0, 35 do
			local angle = step / 36 * math.pi * 2
			-- The torn one lacks a piece low on the side of the planet.
			if index == 1 and step >= 25 and step <= 27 then
				continue
			end
			local at = v(x, math.sin(angle) * RING_RADIUS, math.cos(angle) * RING_RADIUS)
			local facing = CFrame.new(at) * CFrame.Angles(-angle, 0, 0)
			make.Box("Ring", v(RING_WIDTH, RING_RADIUS * 2 * math.pi / 36 * 1.08, 5), facing, PALE)
		end
		for step = 0, 3 do
			local angle = (step + 0.5) / 4 * math.pi * 2
			local out = v(0, math.sin(angle), math.cos(angle))
			make.Tube("Spoke", 1.2, v(x, 0, 0) + out * 6, v(x, 0, 0) + out * (RING_RADIUS - 2), DARK)
		end
	end
	for index = 0, 5 do
		make.Tube("Tank", 5, v(20 + index * 12, 13, 6), v(29 + index * 12, 13, 6), YELLOW)
		make.Box("Panel", v(20, 0.4, 34), CFrame.new(-60 - index * 26, -14, 26), Color3.fromRGB(24, 34, 70))
	end
	-- The gantry of shot 3, off the near end of the station.
	make.Box("Gantry", v(2.4, 0.1, 8), CFrame.new(300, 38.95, 150), DARK)
	for _, z in { 146.4, 148.2, 150, 151.8 } do
		make.Tube("Post", 0.04, v(298.9, 39, z), v(298.9, 40.05, z), YELLOW)
	end
	make.Tube("Rail", 0.05, v(298.9, 40.05, 146), v(298.9, 40.05, 154), YELLOW)
	make.Tube("LowRail", 0.035, v(298.9, 39.5, 146), v(298.9, 39.5, 154), YELLOW)
	make.Lamp("GantryLamp", v(298.9, 40.35, 148.2), AMBER, 3, 8)
	-- The mouth of the docking tunnel, and the deep end of it.
	for step = 0, 15 do
		local angle = step / 16 * math.pi * 2
		local out = v(0, math.sin(angle), math.cos(angle))
		make.Box("Collar", v(3, 4.2, 2.4), CFrame.new(TUNNEL + out * 9.5) * CFrame.Angles(-angle, 0, 0), YELLOW)
		for depth = 0, 3 do
			local rib = TUNNEL + v(-6 - depth * 9, 0, 0) + out * 8.6
			make.Box("Rib", v(1.2, 3.6, 0.8), CFrame.new(rib) * CFrame.Angles(-angle, 0, 0), STEEL)
		end
		if step % 4 == 2 then
			make.Lamp("TunnelLamp", TUNNEL + v(-10, 0, 0) + out * 7.6, AMBER, 30, 26)
		end
	end
	make.Box("TunnelEnd", v(1, 17, 17), CFrame.new(TUNNEL + v(-40, 0, 0)), DARK)
	-- The tug, by its pilot's hips. `Step` moves it.
	table.clear(tug)
	local cabin = builder(parent, CFrame.identity)
	local function fit(part: Part)
		tug[part] = part.CFrame
	end
	fit(cabin.Box("Seat", v(0.5, 0.8, 0.14), CFrame.new(0, 0.1, 0.5), DARK))
	fit(cabin.Box("Dash", v(2.4, 0.5, 0.5), CFrame.new(0, 0.02, -1.15) * CFrame.Angles(math.rad(-25), 0, 0), DARK))
	local radar = cabin.Box("Radar", v(0.62, 0.36, 0.05), CFrame.new(0, 0.32, -0.95) * CFrame.Angles(math.rad(-15), 0, 0), Color3.fromRGB(40, 220, 130))
	radar.Material = Enum.Material.Neon
	fit(radar)
	for _, side in { -1, 1 } do
		fit(cabin.Tube("Pillar", 0.05, v(1.15 * side, 0.1, -1.4), v(0.62 * side, 1.35, -0.9), DARK))
		fit(cabin.Tube("Stick", 0.03, v(0.42 * side, -0.1, -0.6), v(0.42 * side, 0.2, -0.56), DARK))
		fit(cabin.Box("Side", v(0.1, 0.7, 2.6), CFrame.new(1.2 * side, -0.1, -0.2), STEEL))
	end
	fit(cabin.Box("Brow", v(1.4, 0.12, 0.2), CFrame.new(0, 1.38, -0.88), DARK))
	fit(cabin.Box("Floor", v(2.4, 0.1, 2.8), CFrame.new(0, -0.55, -0.2), DARK))
end

local function stepExterior(shot: number, seconds: number)
	local flight = FLIGHTS[shot]
	if flight == nil then
		-- Parked beside the station, where the shots from outside may see it.
		flight = { From = CFrame.new(280, -60, 60), To = CFrame.new(280, -60, 60) }
	end
	local at = exteriorOrigin * flight.From:Lerp(flight.To, math.clamp(seconds / 5, 0, 1))
	for part, frame in tug do
		part.CFrame = at * frame
	end
end

local EXTERIOR: Types.SetModule = {
	Name = "Exterior",
	Build = buildExterior,
	Step = stepExterior,
	Shots = {
		{
			Id = 1, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v(300, 74, 196), v(290, 66, 182), v(26, -26, 0), v(34, -24, 0), 34, 5),
		},
		{
			Id = 2, Seconds = 5, Look = "OrbitDay",
			Keys = drift(v(92, 34, 118), v(66, 28, 112), v(-6, 0, 0), v(-14, 1, 0), 44, 3),
			Cues = { { At = 0, Clip = "Tether", From = stand(v(64, 19, 74), v(-0.7, 0, -0.7)), To = stand(v(60, 18, 72), v(-0.7, 0, -0.7)) } },
		},
		{
			Id = 3, Seconds = 5, Look = "GantryDay",
			Keys = drift(v(301.9, 40.7, 153.2), v(301.5, 40.8, 152.6), v(296, 40.1, 146), v(295.4, 40.3, 145.6), 46),
			Cues = { { At = 0, Clip = "GripRail", From = stand(v(299.5, 40, 149.4), v(-0.8, 0, -0.6)) } },
		},
		{
			Id = 4, Seconds = 5, Look = "CockpitDay",
			Keys = aboard(FLIGHTS[4], v(0.78, 1.08, 0.98), v(0.7, 1.06, 0.88), v(-0.16, 0.62, -1.6), 60),
			Cues = { { At = 0, Clip = "Fly", From = FLIGHTS[4].From, To = FLIGHTS[4].To } },
		},
		{
			Id = 5, Seconds = 5, Look = "CockpitTunnel",
			Keys = aboard(FLIGHTS[5], v(-0.78, 1.08, 0.98), v(-0.68, 1.06, 0.86), v(0.3, 0.84, -1.6), 60),
			Cues = { { At = 0, Clip = "FlyLean", From = FLIGHTS[5].From, To = FLIGHTS[5].To } },
		},
		{
			Id = 14, Seconds = 10, Look = "Sunrise",
			Keys = drift(v(282, 34, 214), v(292, 38, 226), v(10, -22, 0), v(6, -20, 0), 38, 4),
		},
	},
}

-- Passage -------------------------------------------------------------------------------

-- A corridor along -Z, its floor at 0 and 2.7 metres wide, the window on the right.
local function buildPassage(parent: Instance, origin: CFrame)
	local make = builder(parent, origin)
	make.Box("Floor", v(2.7, 0.2, 40), CFrame.new(0, -0.1, -15), STEEL)
	make.Box("Ceiling", v(2.7, 0.2, 40), CFrame.new(0, 2.7, -15), DARK)
	make.Box("Left", v(0.2, 2.7, 40), CFrame.new(-1.45, 1.3, -15), PALE)
	for _, piece in { { -4.6, 7.2 }, { 3.6, 2.8 } } do
		make.Box("Right", v(0.2, 2.7, piece[2]), CFrame.new(1.45, 1.3, piece[1]), PALE)
	end
	make.Box("RightFar", v(0.2, 2.7, 26.8), CFrame.new(1.45, 1.3, -21.6), PALE)
	-- The window is what the long pieces leave open, closed above and below.
	make.Box("Sill", v(0.2, 1.35, 3.2), CFrame.new(1.45, 0.62, 0.6), PALE)
	make.Box("Lintel", v(0.2, 0.75, 3.2), CFrame.new(1.45, 2.3, 0.6), PALE)
	for z = 4, -32, -4 do
		for _, side in { -1, 1 } do
			make.Box("Frame", v(0.22, 2.7, 0.35), CFrame.new(1.28 * side, 1.3, z), DARK)
		end
		make.Box("Header", v(2.7, 0.22, 0.35), CFrame.new(0, 2.5, z), DARK)
		make.Lamp("Strip", v(0, 2.45, z - 2), Color3.fromRGB(255, 226, 190), 1.2, 5)
	end
	for index = 0, 9 do
		make.Box("Locker", v(0.45, 2.05, 0.72), CFrame.new(-1.13, 1.1, -5.3 - index * 0.76), GREEN)
	end
	make.Lamp("RedLamp", v(-1.05, 2.3, -7.2), Color3.fromRGB(255, 40, 24), 0.7, 1.6)
	make.Box("End", v(2.7, 2.7, 0.2), CFrame.new(0, 1.3, -34), PALE)
	make.Tube("Bag", 0.17, v(-0.95, 1.15, -0.5), v(-0.4, 1.02, -0.7), Color3.fromRGB(150, 20, 26))
end

local PASSAGE: Types.SetModule = {
	Name = "Passage",
	Build = buildPassage,
	Shots = {
		{
			Id = 6, Seconds = 5, Look = "PassageSun",
			Keys = drift(v(-0.75, 1.72, 2.5), v(-0.68, 1.66, 2.0), v(0.3, 1.2, -1.6), v(0.3, 1.24, -1.8), 50),
			Cues = { { At = 0, Clip = "CatchPhoto", From = stand(v(0.62, 0.98, 0.5), v(-0.75, 0, -0.65)), To = stand(v(0.4, 1.02, -0.4), v(-0.8, 0, -0.6)) } },
		},
		{
			Id = 7, Seconds = 3.3, Look = "PassageSun",
			Keys = drift(v(0.72, 1.35, -3.6), v(0.62, 1.4, -6.2), v(-0.55, 1.25, -7.4), v(-0.25, 1.3, -11.6), 52, -4),
			Cues = {
				{ At = 0, Clip = "PushOff", From = stand(v(-0.3, 1.05, -5.6), v(0.15, 0, -1)) },
				{ At = 0.6, Clip = "PushOff", From = stand(v(-0.3, 1.05, -5.6), v(0.15, 0, -1)), To = stand(v(0, 1.15, -9.8), v(0.05, 0, -1)) },
			},
		},
	},
}

-- Bays ----------------------------------------------------------------------------------

-- The avionics wall faces -X at x = 1.2, over a hall that goes down on the left. The cryo
-- room is a piece of its own, forty metres along X.
local CRYO = 40
local drones: { Part } = {}
local baysOrigin = CFrame.identity

local function buildBays(parent: Instance, origin: CFrame)
	baysOrigin = origin
	local make = builder(parent, origin)
	make.Box("Wall", v(0.4, 6, 12), CFrame.new(1.4, 1.5, -3), PALE)
	make.Box("NamePlate", v(0.06, 0.34, 1.5), CFrame.new(1.17, 2.3, -1.6), YELLOW)
	make.Box("Module", v(0.5, 0.42, 0.7), CFrame.new(1.0, 1.42, -1.6), STEEL)
	make.Tube("Handle", 0.025, v(0.68, 1.42, -1.85), v(0.68, 1.42, -1.35), YELLOW)
	make.Box("Grating", v(1.7, 0.08, 12), CFrame.new(0.35, -0.04, -3), DARK)
	make.Tube("HallRail", 0.03, v(-0.5, 1.05, 3), v(-0.5, 1.05, -9), YELLOW)
	for level = 0, 5 do
		for z = -4, -40, -9 do
			make.Tube("Beam", 0.12, v(-5, 5 - level * 4, z), v(-24, 5 - level * 4, z), YELLOW)
			make.Tube("Column", 0.2, v(-6 - (level % 3) * 7, 7, z), v(-6 - (level % 3) * 7, -18, z), STEEL)
		end
		make.Lamp("HallLamp", v(-9 - level * 2, 4 - level * 3.4, -8 - level * 5), if level % 2 == 0 then BLUE else AMBER, 22, 18)
	end
	make.Box("HallEnd", v(40, 34, 1), CFrame.new(-16, -5, -48), DARK)
	make.Box("HallSide", v(1, 34, 60), CFrame.new(-27, -5, -20), STEEL)
	make.Lamp("Work", v(0.4, 2.7, -0.4), Color3.fromRGB(255, 232, 205), 5, 6)
	table.clear(drones)
	for index = 1, 2 do
		local drone = make.Box("Drone", v(0.46, 0.24, 0.3), CFrame.new(-2, 2, -4), PALE)
		table.insert(drones, drone)
	end
	-- Cryo: seven pods a side, leaning back, and the door.
	make.Box("CryoFloor", v(4.4, 0.2, 18), CFrame.new(CRYO, -0.1, -6), DARK)
	make.Box("CryoCeiling", v(4.4, 0.2, 18), CFrame.new(CRYO, 2.9, -6), DARK)
	for _, side in { -1, 1 } do
		make.Box("CryoWall", v(0.2, 3, 18), CFrame.new(CRYO + 2.25 * side, 1.4, -6), DARK)
		for index = 0, 6 do
			local frame = CFrame.new(CRYO + 1.75 * side, 1.15, 0.6 - index * 1.55) * CFrame.Angles(0, 0, math.rad(-14 * side))
			make.Box("Pod", v(0.5, 2.1, 1.1), frame, BLUE)
			if index % 2 == 0 then
				make.Lamp("PodLamp", v(CRYO + 1.35 * side, 0.35, 0.6 - index * 1.55), Color3.fromRGB(120, 190, 255), 1.6, 3.5)
			end
		end
	end
	make.Box("DoorWall", v(4.4, 3, 0.2), CFrame.new(CRYO, 1.4, -12.3), DARK)
	make.Box("Door", v(1.3, 2.2, 0.12), CFrame.new(CRYO, 1.1, -12.15), Color3.fromRGB(170, 110, 60))
	make.Lamp("DoorLamp", v(CRYO, 2.45, -11.5), AMBER, 7, 7)
end

local function stepBays(_shot: number, seconds: number)
	for index, drone in drones do
		local at = v(-2.1 - index * 0.8, 2.6 - index * 0.75 + math.sin(seconds * 0.9 + index) * 0.05, -4.2 - index * 1.4 + seconds * 0.06)
		drone.CFrame = baysOrigin * CFrame.lookAt(at, v(0.6, 1.4, -1.4))
	end
end

local BAYS: Types.SetModule = {
	Name = "Bays",
	Build = buildBays,
	Step = stepBays,
	Shots = {
		{
			Id = 8, Seconds = 6.7, Look = "Machinery",
			Keys = drift(v(-0.35, 1.95, 1.5), v(-0.42, 1.85, 1.1), v(0.12, 1.2, -2.4), v(0.05, 1.2, -2.4), 56),
			Cues = { { At = 0, Clip = "PullModule", From = stand(v(0.18, 0.97, -1.5), v(1, 0, -0.1)) } },
		},
		{
			Id = 9, Seconds = 6.7, Look = "Cryo",
			Keys = drift(v(CRYO + 0.75, 1.6, 2.1), v(CRYO + 0.6, 1.55, -0.6), v(CRYO - 0.2, 1.1, -5), v(CRYO - 0.05, 1.15, -9), 54),
			Cues = { { At = 0, Clip = "TorchWalk", From = stand(v(CRYO - 0.3, 0.97, -1), v(0, 0, -1)), To = stand(v(CRYO - 0.1, 0.97, -4.6), v(0.1, 0, -1)) } },
		},
	},
}

-- Breach --------------------------------------------------------------------------------

-- A hull along -Z that is open to +X, over the planet. The workshop is a room of its own,
-- sixty metres along X, with its bench against the wall at z = -1.
local SHOP = 60
local crate: Part? = nil
local breachOrigin = CFrame.identity

local function buildBreach(parent: Instance, origin: CFrame)
	breachOrigin = origin
	local make = builder(parent, origin)
	make.Box("Deck", v(5, 0.2, 34), CFrame.new(-0.8, -0.1, -12), DARK)
	make.Box("HullWall", v(0.4, 5, 34), CFrame.new(-3.5, 2.3, -12), PALE)
	for index = 0, 8 do
		local z = 3 - index * 3.6
		make.Tube("Rib", 0.14, v(-3.2, 0, z), v(-2.2, 5, z), STEEL)
		make.Tube("RibOver", 0.14, v(-2.2, 5, z), v(1.4 - (index % 3) * 0.7, 6, z), STEEL)
		make.Lamp("WalkLamp", v(-3.1, 1.2, z - 1.8), AMBER, 4, 5)
	end
	make.Tube("OuterRail", 0.04, v(1.5, 1.05, 4), v(1.5, 1.05, -28), YELLOW)
	for z = 4, -28, -2 do
		make.Tube("OuterPost", 0.03, v(1.5, 0, z), v(1.5, 1.05, z), YELLOW)
	end
	for index = 0, 5 do
		local frame = CFrame.new(1.9 + index * 0.5, 0.2 + (index % 2) * 0.5, -5 - index * 2.7) * CFrame.Angles(index, index * 0.7, index * 1.3)
		make.Box("Wreck", v(1.8, 0.08, 1.2), frame, PALE)
	end
	make.Tube("FarHull", 3, v(3, 3.5, -34), v(5, 4, -46), STEEL)
	make.Lamp("FarLamp", v(3.6, 4, -33.4), Color3.fromRGB(220, 235, 255), 8, 9)
	crate = make.Box("Crate", v(1, 0.75, 0.75), CFrame.new(3.4, 1.2, -4), YELLOW)
	-- The workshop.
	make.Box("ShopWall", v(3.4, 1.3, 0.2), CFrame.new(SHOP + 0.9, 0.55, -1.1), PALE)
	make.Box("ShopWallUp", v(2.5, 1.8, 0.2), CFrame.new(SHOP + 1.05, 2.1, -1.1), PALE)
	make.Box("ShopWallLeft", v(1.2, 3, 0.2), CFrame.new(SHOP - 1.7, 1.4, -1.1), PALE)
	make.Box("ShopLintel", v(1, 0.8, 0.2), CFrame.new(SHOP - 0.68, 2.5, -1.1), PALE)
	make.Box("ShopSill", v(1, 1.25, 0.2), CFrame.new(SHOP - 0.68, 0.55, -1.1), PALE)
	make.Box("Bench", v(3.2, 0.08, 0.95), CFrame.new(SHOP + 0.3, 0.92, -0.5), GREEN)
	make.Box("ShopFloor", v(5, 0.1, 4), CFrame.new(SHOP, -0.05, 0.9), DARK)
	make.Box("ShopSide", v(0.2, 3, 4), CFrame.new(SHOP - 2.3, 1.4, 0.8), STEEL)
	make.Box("ShopRoof", v(5, 0.1, 4), CFrame.new(SHOP, 2.95, 0.9), DARK)
	make.Box("Robot", v(0.46, 0.2, 0.3), CFrame.new(SHOP + 0.25, 1.09, -0.45) * CFrame.Angles(0, math.rad(20), 0), PALE)
	for _, side in { -1, 1 } do
		make.Lamp("RobotEye", v(SHOP + 0.3 + 0.11 * side, 1.09, -0.27 - 0.04 * side), Color3.fromRGB(235, 245, 255), 0.6, 1)
	end
	make.Box("Case", v(0.5, 0.24, 0.3), CFrame.new(SHOP + 1.05, 1.08, -0.7), YELLOW)
	make.Lamp("CagedLamp", v(SHOP + 0.6, 1.85, -0.85), Color3.fromRGB(255, 205, 140), 4, 4.5)
	make.Tube("ToolRail", 0.02, v(SHOP + 0.95, 1.9, -0.95), v(SHOP + 1.9, 1.9, -0.95), STEEL)
end

local function stepBreach(shot: number, seconds: number)
	local load = crate
	if load == nil then
		return
	end
	local at = if shot == 11
		then v(0.6, 1.5, -13) + v(0, math.sin(seconds * 0.8) * 0.04, -seconds * 0.12)
		else v(2.2, 1.35, -4.6) + v(seconds * 0.22, math.sin(seconds * 0.9) * 0.05, -seconds * 0.16)
	load.CFrame = breachOrigin * CFrame.new(at) * CFrame.Angles(0, 0.3 + seconds * 0.03, math.sin(seconds * 0.7) * 0.03)
end

local BREACH: Types.SetModule = {
	Name = "Breach",
	Build = buildBreach,
	Step = stepBreach,
	Shots = {
		{
			Id = 10, Seconds = 5, Look = "BreachNight",
			Keys = drift(v(-0.5, 2.0, 1.5), v(-0.3, 1.95, 1.15), v(1.3, 1.0, -6), v(1.6, 1.0, -6), 52, 4),
			Cues = { { At = 0, Clip = "GuideCrate", From = stand(v(0.85, 0.97, -2.6), v(0.6, 0, -0.8)) } },
		},
		{
			Id = 11, Seconds = 5, Look = "BreachNight",
			Keys = drift(v(-1.6, 1.75, 0.4), v(-1.45, 1.7, -2.4), v(0.5, 1.0, -9), v(0.8, 1.0, -12), 52),
			Cues = { { At = 0, Clip = "RailWalk", From = stand(v(0.85, 0.97, -3), v(0, 0, -1)), To = stand(v(0.85, 0.97, -6.6), v(0, 0, -1)) } },
		},
		{
			Id = 12, Seconds = 6.6, Look = "Workbench",
			Keys = drift(v(SHOP + 1.8, 1.56, 0.4), v(SHOP + 1.62, 1.5, 0.3), v(SHOP + 0.05, 1.24, -0.3), v(SHOP + 0.08, 1.22, -0.32), 42),
			Cues = { { At = 0, Clip = "FitChip", From = stand(v(SHOP - 0.05, 0.97, 0.18), v(0.35, 0, -1)) } },
		},
		{
			Id = 13, Seconds = 5, Look = "Workbench",
			Keys = drift(v(SHOP + 0.62, 1.74, 0.92), v(SHOP + 0.54, 1.72, 0.8), v(SHOP - 0.14, 1.42, -0.16), v(SHOP - 0.14, 1.42, -0.16), 46),
			Cues = { { At = 0, Clip = "ReadWrist", From = stand(v(SHOP - 0.4, 0.97, 0.2), v(0.5, 0, -0.85)) } },
		},
	},
}

-- Space ---------------------------------------------------------------------------------

-- The hour and the latitude that put the sun where a look wants it, and its light.
local SKIES: { [string]: { Clock: number, Latitude: number, Sun: number, Ambient: Color3 } } = {
	Day = { Clock = 14, Latitude = 44, Sun = 3.2, Ambient = Color3.fromRGB(18, 26, 40) },
	Night = { Clock = 0.5, Latitude = 20, Sun = 0, Ambient = Color3.fromRGB(5, 7, 12) },
	Sunrise = { Clock = 3.9, Latitude = 73.4, Sun = 1.2, Ambient = Color3.fromRGB(5, 7, 12) },
}

local planet: Part? = nil

local SPACE: Types.SpaceModule = {
	Build = function(parent: Instance)
		local sky = Instance.new("SkyboxCompute")
		sky.ZenithColor, sky.HorizonColor, sky.GroundColor = Color3.new(), Color3.new(), Color3.new()
		sky.SunSize = 0.012
		sky.Parent = Lighting
		-- So wide that its edge is as far below eye level as a planet's is from low orbit.
		local ball = Instance.new("Part")
		ball.Name = "StandInPlanet"
		ball.Shape = Enum.PartType.Ball
		ball.Size = Vector3.one * 40000
		ball.Position = v(0, -20400, 0)
		ball.Anchored = true
		ball.CanCollide = false
		ball.CastShadow = false
		ball.Parent = parent
		planet = ball
	end,
	Set = function(look: string, options: { Turn: number?, Sun: Vector3?, Ahead: number? }?)
		local wanted = SKIES[look] or SKIES.Day
		Lighting.ClockTime = wanted.Clock
		Lighting.GeographicLatitude = wanted.Latitude
		local from = if options ~= nil then options.Sun else nil
		if from ~= nil then
			local sun = from.Unit
			Lighting.ClockTime = 12 + math.deg(math.asin(math.clamp(sun.X, -1, 1))) / 15
			Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z, math.max(sun.Y, 1e-3)))
		end
		Lighting.Brightness = wanted.Sun
		Lighting.Ambient = wanted.Ambient
		Lighting.OutdoorAmbient = wanted.Ambient
		if planet ~= nil then
			planet.Color = if look == "Day" then Color3.fromRGB(40, 86, 140) else Color3.fromRGB(14, 26, 44)
		end
	end,
}

return {
	Sets = { Exterior = EXTERIOR, Passage = PASSAGE, Bays = BAYS, Breach = BREACH } :: { [string]: Types.SetModule },
	Space = SPACE,
}
