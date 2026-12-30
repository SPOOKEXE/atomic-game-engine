--!strict
-- The fair round the stage of Particles.luau: wet ground, booths, a big wheel, a carousel, strings
-- of lamps, and two doorways to places with a weather of their own. Everything is blocks.
--
-- The demo stands without it, so its tests can load the scene alone.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local v = Vector3.new
local TAU = math.pi * 2

local DOOR, DOOR_HEIGHT = 8, 9
-- Far enough apart that neither is seen from the fair but through its doorway.
local WINTER, EMBERS = v(-700, -300, 0), v(700, -300, 0)
local WINTER_DOOR = CFrame.new(-21, 0, 21) * CFrame.Angles(0, math.rad(-158), 0)
local EMBER_DOOR = CFrame.new(21, 0, 21) * CFrame.Angles(0, math.rad(158), 0)
local WHEEL, CAROUSEL = v(-30, 19, -24), v(30, 0, -20)

local GOLD, CREAM, WINE = Color3.fromRGB(220, 170, 84), Color3.fromRGB(226, 214, 190), Color3.fromRGB(116, 28, 44)
local WARM = Color3.fromRGB(255, 190, 110)
-- Never the magenta of a missing picture, nor the orange of the foxes.
local LAMPS = { Color3.fromRGB(255, 150, 50), Color3.fromRGB(30, 150, 255), Color3.fromRGB(50, 230, 90), Color3.fromRGB(140, 80, 255) }

local function numbers(...: number): NumberSequence
	local keys = {}
	local values = { ... }
	for index, value in values do
		table.insert(keys, NumberSequenceKeypoint.new((index - 1) / (#values - 1), value))
	end
	return NumberSequence.new(keys)
end

return function(demo: LuaSourceContainer)
	local DemoSet = require((demo :: any).DemoSet)
	DemoSet.HandTour(demo, (demo :: any).DemoTour)
	local set = DemoSet.New(workspace)

	Lighting.Brightness = 0.35
	Lighting.Ambient = Color3.fromRGB(14, 16, 28)
	Lighting.OutdoorAmbient = Color3.fromRGB(20, 24, 42)
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	local sky = Lighting:FindFirstChildOfClass("SkyboxCompute")
	if sky ~= nil then
		local night = sky :: SkyboxCompute
		night.Shader = Enum.SkyboxComputeShader.Gradient
		night.ZenithColor = Color3.fromRGB(3, 5, 16)
		night.HorizonColor = Color3.fromRGB(34, 28, 62)
		night.GroundColor = Color3.fromRGB(8, 8, 16)
		night.SunSize = 0
	end
	local air = Lighting:FindFirstChild("FairAtmosphere")
	if air ~= nil then
		air:Destroy()
	end
	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.14
	bloom.Threshold = 1
	bloom.Radius = 12
	bloom.Parent = Lighting

	local WET = set:Finish("Wet", 46, 0)
	local PAINT = set:Finish("Paint", 120, 0)
	local BRASS = set:Finish("Brass", 60, 255)
	local WOOD = set:Finish("Wood", 190, 0)

	local function lamp(at: Vector3, colour: Color3, brightness: number, range: number)
		local holder = set:Block("LampPoint", Vector3.one * 0.1, CFrame.new(at), Color3.new())
		holder.Visible = false
		local light = Instance.new("PointLight")
		light.Color = colour
		light.Brightness = brightness
		light.Range = range
		light.Shadows = false
		light.Parent = holder
	end

	set:Block("WetGround", v(150, 0.1, 150), CFrame.new(0, 0, -10), Color3.fromRGB(34, 36, 46), WET)

	-- --- the stage house -----------------------------------------------------------

	for _, side in { -1, 1 } do
		set:Block("StagePillar", v(2, 15, 2), CFrame.new(side * 39, 7.5, 3), GOLD, BRASS)
		for fold = 0, 3 do
			set:Block("Curtain", v(1.4, 13, 0.7), CFrame.new(side * (37 - fold * 1.35), 7.5, -4.6 + fold % 2 * 0.5), WINE, WOOD)
		end
	end
	set:Block("StageBeam", v(80, 1.6, 2), CFrame.new(0, 15.6, 3), GOLD, BRASS)
	set:Block("Pelmet", v(76, 1.8, 0.6), CFrame.new(0, 14.2, 2.6), WINE, WOOD)
	for index = -18, 18 do
		set:Neon("StageLamp", v(0.5, 0.5, 0.3), CFrame.new(index * 2.05, 15.6, 4.1), WARM, 2)
		set:Neon("FootLamp", v(1.1, 0.14, 0.14), CFrame.new(index * 2.05, 1.08, 5.05), WARM, 1.6)
	end

	-- --- booths --------------------------------------------------------------------

	local function booth(at: CFrame, stripe: Color3, glow: Color3)
		set:Block("Counter", v(7, 1.3, 1), at * CFrame.new(0, 0.65, 2), WINE, WOOD)
		set:Block("BoothBack", v(7, 5, 0.3), at * CFrame.new(0, 2.5, -2), Color3.fromRGB(70, 50, 60), WOOD)
		for _, side in { -1, 1 } do
			set:Block("BoothPost", v(0.35, 5, 0.35), at * CFrame.new(side * 3.4, 2.5, 2.2), CREAM, PAINT)
		end
		for index = 0, 7 do
			set:Block("Awning", v(1, 0.2, 5.4), at * CFrame.new(-3.5 + index, 5.3, 0.6) * CFrame.Angles(0.22, 0, 0), if index % 2 == 0 then stripe else CREAM, PAINT)
			set:Block("Awning", v(1, 0.7, 0.12), at * CFrame.new(-3.5 + index, 4.4, 3.2), if index % 2 == 0 then stripe else CREAM, PAINT)
		end
		for shelf = 0, 1 do
			for index = 0, 5 do
				set:Neon("Prize", Vector3.one * 0.55, at * CFrame.new(-2.5 + index, 2 + shelf * 1.2, -1.5) * CFrame.Angles(0, index, 0), LAMPS[(index + shelf) % #LAMPS + 1], 0.6)
			end
		end
		set:Neon("BoothLamp", v(5.6, 0.12, 0.3), at * CFrame.new(0, 4.5, 0.4), glow, 5)
	end
	for index, x in { -44, -44, 44, 44 } do
		local z = if index % 2 == 1 then 6 else 18
		booth(CFrame.new(x, 0, z) * CFrame.Angles(0, if x < 0 then math.pi / 2 else -math.pi / 2, 0), LAMPS[index]:Lerp(WINE, 0.45), WARM)
	end

	-- --- the wheel and the carousel ---------------------------------------------------

	-- Parts that turn with the wheel, with their places in it, and the cabins that hang from it.
	local moving: { Instance } = {}
	local places: { CFrame } = {}
	local function carried(part: Part): Part
		table.insert(moving, part)
		return part
	end
	local onWheel: { CFrame } = {}
	local cabins: { number } = {}
	local cabinAt: { CFrame } = {}
	local onRound: { CFrame } = {}
	local horses: { number } = {}

	local RADIUS, SPOKES = 15, 12
	for index = 0, SPOKES - 1 do
		local turn = CFrame.Angles(0, 0, index / SPOKES * TAU)
		for _, side in { -1, 1 } do
			local spoke = turn * CFrame.new(0, RADIUS / 2, side * 1.6)
			carried(set:Block("Spoke", v(0.25, RADIUS, 0.25), spoke, CREAM, PAINT))
			table.insert(onWheel, spoke)
			for part = 0, 2 do
				local bend = CFrame.Angles(0, 0, (index + (part + 0.5) / 3) / SPOKES * TAU) * CFrame.new(0, RADIUS, side * 1.6)
				carried(set:Neon("Rim", v(TAU * RADIUS / SPOKES / 3 * 0.92, 0.3, 0.3), bend, LAMPS[index % #LAMPS + 1], 1.1))
				table.insert(onWheel, bend)
			end
		end
	end
	local cabinFrom = #moving
	for index = 0, SPOKES - 1 do
		local colour = LAMPS[index % #LAMPS + 1]
		for piece = 1, 3 do
			local part = if piece == 1
				then set:Block("Cabin", v(2.2, 1.1, 2.2), CFrame.new(), colour:Lerp(WINE, 0.4), PAINT)
				elseif piece == 2 then set:Block("CabinRoof", v(2.5, 0.3, 2.5), CFrame.new(), CREAM, PAINT)
				else set:Neon("CabinLamp", v(0.6, 0.2, 0.6), CFrame.new(), WARM, 4)
			carried(part)
			table.insert(cabins, index)
			table.insert(cabinAt, CFrame.new(0, if piece == 1 then -2 elseif piece == 2 then -0.2 else -0.5, 0))
		end
	end
	for _, side in { -1, 1 } do
		for _, lean in { -1, 1 } do
			local foot, top = WHEEL * v(1, 0, 1) + v(lean * 8, 0, side * 2.6), WHEEL + v(0, 0, side * 2.6)
			set:Block("WheelLeg", v(0.7, 0.7, (top - foot).Magnitude), CFrame.lookAt((foot + top) / 2, top), CREAM, PAINT)
		end
	end
	set:Block("Hub", v(1.6, 1.6, 6), CFrame.new(WHEEL), GOLD, BRASS)

	local roundFrom = #moving
	for index = 0, 15 do
		local turn = CFrame.Angles(0, index / 16 * TAU, 0)
		local colour = LAMPS[index % #LAMPS + 1]
		local roof = turn * CFrame.new(0, 7.4, 4.6) * CFrame.Angles(0.3, 0, 0)
		carried(set:Block("RoundRoof", v(3.4, 0.25, 9), roof, if index % 2 == 0 then WINE else CREAM, PAINT))
		table.insert(onRound, roof)
		local edge = turn * CFrame.new(0, 6, 8.9)
		carried(set:Neon("RoundLamp", v(2.6, 0.35, 0.35), edge, colour, 1.2))
		table.insert(onRound, edge)
		if index % 2 == 0 then
			local pole = turn * CFrame.new(0, 3.6, 7)
			carried(set:Block("Pole", v(0.2, 6, 0.2), pole, GOLD, BRASS))
			table.insert(onRound, pole)
			for piece = 1, 3 do
				local at = turn * (if piece == 1 then CFrame.new(0, 2.6, 7) elseif piece == 2 then CFrame.new(1.1, 3.5, 7) else CFrame.new(1.6, 3.8, 7))
				carried(set:Block("Horse", if piece == 1 then v(2.4, 0.9, 0.8) elseif piece == 2 then v(0.6, 1.5, 0.6) else v(1, 0.6, 0.6), at, if piece == 1 then CREAM else colour:Lerp(CREAM, 0.5), PAINT))
				table.insert(onRound, at)
				horses[#onRound] = index
			end
		end
	end
	set:Block("RoundFloor", v(17, 0.7, 17), CFrame.new(CAROUSEL + v(0, 0.35, 0)), WINE, WOOD)
	set:Block("RoundCore", v(3, 7.5, 3), CFrame.new(CAROUSEL + v(0, 3.75, 0)) * CFrame.Angles(0, 0.4, 0), GOLD, BRASS)
	set:Neon("RoundGlow", v(12, 0.15, 12), CFrame.new(CAROUSEL + v(0, 6.2, 0)), WARM, 1.6)

	-- --- strings of lamps ---------------------------------------------------------------

	local bulbs = 0
	local function string(from: Vector3, to: Vector3, sag: number)
		local count = math.floor((to - from).Magnitude / 1.7)
		for index = 0, count do
			local share = index / count
			bulbs += 1
			local at = from:Lerp(to, share) - v(0, sag * 4 * share * (1 - share), 0)
			set:Neon("Bulb", Vector3.one * 0.36, CFrame.new(at) * CFrame.Angles(0.6, index, 0.6), LAMPS[bulbs % #LAMPS + 1], 1.5)
		end
	end
	for _, side in { -1, 1 } do
		for _, z in { 12, 34 } do
			set:Block("Mast", v(0.4, 13, 0.4), CFrame.new(side * 36, 6.5, z), CREAM, PAINT)
		end
		string(v(side * 39, 15, 4), v(side * 36, 13, 34), 3)
	end
	string(v(-36, 13, 12), v(36, 13, 12), 3.4)
	string(v(-36, 13, 34), v(36, 13, 34), 3.4)

	-- --- the doorways and what lies behind them ---------------------------------------------

	local function doorway(name: string, foot: CFrame, place: Vector3, colour: Color3)
		for _, stand in { foot, CFrame.new(place) } do
			for _, side in { -1, 1 } do
				set:Block("DoorPost", v(0.9, DOOR_HEIGHT + 0.9, 0.9), stand * CFrame.new(side * (DOOR / 2 + 0.45), DOOR_HEIGHT / 2 + 0.45, 0), GOLD, BRASS)
				set:Neon("DoorLine", v(0.14, DOOR_HEIGHT, 0.14), stand * CFrame.new(side * (DOOR / 2 + 0.07), DOOR_HEIGHT / 2, -0.5), colour, 1.6)
			end
			set:Block("DoorTop", v(DOOR, 0.9, 0.9), stand * CFrame.new(0, DOOR_HEIGHT + 0.45, 0), GOLD, BRASS)
		end
		set:Doorway(name, foot, CFrame.new(place), DOOR, DOOR_HEIGHT)
	end
	doorway("Winter", WINTER_DOOR, WINTER, Color3.fromRGB(120, 205, 255))
	doorway("Embers", EMBER_DOOR, EMBERS, Color3.fromRGB(255, 96, 40))

	local function emitter(name: string, size: Vector3, at: Vector3, write: (ParticleEmitter) -> ())
		local host = set:Block(name, size, CFrame.new(at), Color3.new())
		host.Visible = false
		host.CanCollide = false
		local made = Instance.new("ParticleEmitter")
		made.Name = name
		write(made)
		made.Parent = host
	end

	local dice = Random.new(11)
	-- Winter: pines, a hut with a lit window, and snow that falls thick.
	set:Block("Snow", v(110, 1, 90), CFrame.new(WINTER + v(0, -0.5, -20)), Color3.fromRGB(196, 208, 226), PAINT)
	for index = 1, 34 do
		local side = if index % 2 == 0 then 1 else -1
		local at = WINTER + v(side * dice:NextNumber(7, 34), 0, -dice:NextNumber(6, 52))
		local tall = dice:NextNumber(1.2, 2.2)
		set:Block("PineTrunk", v(0.7, 2, 0.7), CFrame.new(at + v(0, 1, 0)), Color3.fromRGB(64, 46, 40), WOOD)
		for level = 0, 3 do
			local wide = (4 - level) * 1.05
			set:Block("Pine", v(wide, 1.1, wide), CFrame.new(at + v(0, 2 + level * tall, 0)) * CFrame.Angles(0, index + level * 0.4, 0), Color3.fromRGB(34, 78, 74), WOOD)
			set:Block("PineSnow", v(wide * 0.9, 0.22, wide * 0.9), CFrame.new(at + v(0, 2.65 + level * tall, 0)) * CFrame.Angles(0, index + level * 0.4, 0), Color3.fromRGB(222, 230, 242), PAINT)
		end
	end
	local hut = CFrame.new(WINTER + v(1, 0, -26)) * CFrame.Angles(0, 0.3, 0)
	set:Block("Hut", v(8, 5, 6), hut * CFrame.new(0, 2.5, 0), Color3.fromRGB(96, 64, 48), WOOD)
	for _, side in { -1, 1 } do
		set:Block("HutRoof", v(9, 0.5, 4.8), hut * CFrame.new(0, 6.1, side * 1.9) * CFrame.Angles(side * 0.6, 0, 0), Color3.fromRGB(222, 230, 242), PAINT)
		set:Neon("HutWindow", v(1.5, 1.5, 0.1), hut * CFrame.new(side * 2.3, 2.9, 3.05), WARM, 5)
	end
	set:Neon("HutDoor", v(1.7, 3.2, 0.1), hut * CFrame.new(0, 1.6, 3.05), WARM, 1.6)
	lamp((hut * CFrame.new(0, 3, 6)).Position, WARM, 60, 18)
	lamp(WINTER + v(-7, 7, -9), Color3.fromRGB(120, 170, 255), 40, 26)
	set:Neon("Moon", v(7, 7, 0.4), CFrame.new(WINTER + v(-14, 24, -60)) * CFrame.Angles(0, 0, 0.4), Color3.fromRGB(180, 210, 255), 3)
	for depth = 0, 2 do
		emitter("Snowfall", v(40, 0.5, 14), WINTER + v(0, 15, -8 - depth * 15), function(snow)
			snow.EmissionDirection = Enum.NormalId.Bottom
			snow.Rate = 260
			snow.Lifetime = NumberRange.new(6, 7)
			snow.Speed = NumberRange.new(2, 3)
			snow.SpreadAngle = Vector2.new(20, 20)
			snow.NoiseStrength = 1.2
			snow.Size = NumberSequence.new(0.17)
			snow.Color = ColorSequence.new(Color3.fromRGB(215, 230, 255))
			snow.LightEmission = 0.7
			snow.LightInfluence = 0.3
		end)
	end

	-- Embers: black rocks, cracks that glow, and a mountain that throws fire.
	set:Block("Ash", v(110, 1, 90), CFrame.new(EMBERS + v(0, -0.5, -20)), Color3.fromRGB(34, 28, 30), PAINT)
	for index = 1, 46 do
		local side = if index % 2 == 0 then 1 else -1
		local wide = dice:NextNumber(1.5, 5)
		local at = EMBERS + v(side * dice:NextNumber(6, 38), 0, -dice:NextNumber(4, 54))
		set:Block("Rock", v(wide, wide * dice:NextNumber(0.6, 2), wide), CFrame.new(at) * CFrame.Angles(dice:NextNumber(-0.3, 0.3), index, dice:NextNumber(-0.3, 0.3)), Color3.fromRGB(46, 38, 42), WOOD)
	end
	local crack = EMBERS + v(0, 0.02, -3)
	for index = 1, 26 do
		local on = v(math.sin(index * 1.3) * 2.6, 0, -1.6)
		set:Neon("Crack", v(0.9, 0.08, on.Magnitude + 0.7), CFrame.lookAt(crack + on / 2, crack + on), Color3.fromRGB(255, 90, 24), 4)
		crack += on
		if index % 5 == 0 then
			crack = v(EMBERS.X, crack.Y, crack.Z)
		end
	end
	for level = 0, 6 do
		local wide = 24 - level * 3
		set:Block("Mountain", v(wide, 2.6, wide), CFrame.new(EMBERS + v(0, 1.2 + level * 2.5, -44)) * CFrame.Angles(0, level * 0.35, 0), Color3.fromRGB(50, 40, 44), WOOD)
	end
	set:Neon("Crater", v(5, 0.4, 5), CFrame.new(EMBERS + v(0, 18.1, -44)), Color3.fromRGB(255, 110, 30), 10)
	lamp(EMBERS + v(0, 4, -10), Color3.fromRGB(255, 96, 36), 150, 24)
	lamp(EMBERS + v(0, 21, -38), Color3.fromRGB(255, 96, 36), 500, 40)
	emitter("Fire", v(3, 0.4, 3), EMBERS + v(0, 18.4, -44), function(fire)
		fire.Rate = 240
		fire.Lifetime = NumberRange.new(2.4, 3.6)
		fire.Speed = NumberRange.new(14, 22)
		fire.SpreadAngle = Vector2.new(22, 22)
		fire.Acceleration = v(0, -12, 0)
		fire.Size = numbers(1, 0.6, 0.1)
		fire.Additive = true
		fire.Brightness = 2
		fire.Color = ColorSequence.new({
			ColorSequenceKeypoint.new(0, Color3.fromRGB(255, 214, 120)),
			ColorSequenceKeypoint.new(0.4, Color3.fromRGB(255, 110, 30)),
			ColorSequenceKeypoint.new(1, Color3.fromRGB(110, 14, 6)),
		})
	end)
	emitter("Smoke", v(3, 0.4, 3), EMBERS + v(0, 20, -44), function(smoke)
		smoke.Rate = 14
		smoke.Lifetime = NumberRange.new(5, 7)
		smoke.Speed = NumberRange.new(4, 6)
		smoke.SpreadAngle = Vector2.new(14, 14)
		smoke.Size = numbers(3, 9)
		smoke.SoftParticles = true
		smoke.Transparency = numbers(1, 0.5, 1)
		smoke.Color = ColorSequence.new(Color3.fromRGB(70, 44, 42))
		smoke.LightEmission = 0.2
	end)
	emitter("Sparks", v(34, 0.4, 40), EMBERS + v(0, 0.3, -24), function(sparks)
		sparks.Rate = 160
		sparks.Lifetime = NumberRange.new(3, 5)
		sparks.Speed = NumberRange.new(1, 3)
		sparks.NoiseStrength = 3
		sparks.NoiseFrequency = 0.4
		sparks.Size = numbers(0.16, 0.16, 0)
		sparks.Additive = true
		sparks.Brightness = 3
		sparks.Color = ColorSequence.new(Color3.fromRGB(255, 130, 40))
	end)

	-- --- what turns ----------------------------------------------------------------------

	local seconds = 0
	local function turn()
		local wheel = CFrame.new(WHEEL) * CFrame.Angles(0, 0.45, 0)
		local spun = wheel * CFrame.Angles(0, 0, seconds * 0.16)
		for index, at in onWheel do
			places[index] = spun * at
		end
		for index, at in cabinAt do
			local angle = cabins[index] / SPOKES * TAU + seconds * 0.16
			places[cabinFrom + index] = wheel * CFrame.new(-math.sin(angle) * RADIUS, math.cos(angle) * RADIUS, 0) * CFrame.Angles(0, 0, 0.12 * math.sin(seconds * 1.4 + cabins[index])) * at
		end
		local round = CFrame.new(CAROUSEL) * CFrame.Angles(0, seconds * 0.5, 0)
		for index, at in onRound do
			local horse = horses[index]
			places[roundFrom + index] = round * at + v(0, if horse ~= nil then 0.6 * math.sin(seconds * 2.4 + horse) else 0, 0)
		end
		workspace:BulkMoveTo(moving, places)
	end
	turn()
	RunService.Heartbeat:Connect(function(passed: number)
		seconds += math.clamp(passed, 0, 0.1)
		turn()
	end)
end
