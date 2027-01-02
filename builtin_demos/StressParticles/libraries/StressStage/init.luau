--!strict
-- What makes a night of the load scene StressParticles.luau: the grid of hosts becomes hills of
-- pillars whose plumes run through every colour, a ring of hosts turns over them, and two pairs of
-- doorways look over the field from places you do not stand at.
--
-- It makes no emitter and takes none away, so the load stays what the demo says it is.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local v = Vector3.new

-- The hosts nearer to the feature bays than this leave the field for the ring.
local AISLE_FROM, AISLE_TO, AISLE_SIDE = -64, -8, 78
local RING_AT, RING_RADIUS = v(0, 46, -74), 44
local GATE, GATE_HEIGHT = 12, 12

local function plume(hue: number): ColorSequence
	return ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.fromHSV(hue % 1, 0.8, 0.9)),
		ColorSequenceKeypoint.new(0.35, Color3.fromHSV((hue + 0.05) % 1, 0.95, 0.7)),
		ColorSequenceKeypoint.new(1, Color3.fromHSV((hue + 0.16) % 1, 1, 0.2)),
	})
end

local function night()
	Lighting.ClockTime = 21
	Lighting.Brightness = 0.12
	Lighting.Ambient = Color3.fromRGB(10, 12, 22)
	Lighting.OutdoorAmbient = Color3.fromRGB(16, 18, 34)
	local sky = Instance.new("SkyboxCompute")
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(2, 3, 9)
	sky.HorizonColor = Color3.fromRGB(20, 12, 36)
	sky.GroundColor = Color3.fromRGB(6, 6, 12)
	sky.SunSize = 0
	sky.Parent = Lighting
	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.16
	bloom.Threshold = 1
	bloom.Radius = 14
	bloom.Parent = Lighting
end

-- @param hosts Every part of the grid, each with its emitters.
-- @param bays  The pedestals of the feature bays, in their order.
return function(demo: LuaSourceContainer, hosts: { Part }, bays: { Part })
	local DemoSet = require((demo :: any).DemoSet)
	DemoSet.HandTour(demo, (demo :: any).DemoTour)
	local set = DemoSet.New(workspace)
	night()

	local STONE = set:Finish("Basalt", 90, 0)
	local BRASS = set:Finish("Brass", 60, 255)

	-- --- the hills and the ring ---------------------------------------------------

	local ring: { Part } = {}
	for _, host in hosts do
		local at = host.Position
		local hue
		if at.Z > AISLE_FROM and at.Z < AISLE_TO and math.abs(at.X) < AISLE_SIDE then
			table.insert(ring, host)
			hue = #ring / 60
		else
			local far = math.sqrt(at.X * at.X + (at.Z + 34) * (at.Z + 34))
			local tall = 1.5 + 5 * (0.5 + 0.5 * math.sin(far * 0.16)) + math.max(0, far - 70) * 0.16
			host.Size = v(2, tall, 2)
			host.CFrame = CFrame.new(at.X, tall / 2, at.Z)
			-- One turn of the colours on the way round, and one on the way out.
			hue = math.atan2(at.X, at.Z + 34) / (math.pi * 2) + far / 110
		end
		host.Color = Color3.fromHSV(hue % 1, 0.35, 0.16)
		host.MaterialInstance = STONE
		local colours = plume(hue)
		for _, emitter in host:GetChildren() do
			if emitter:IsA("ParticleEmitter") then
				local spray = emitter :: ParticleEmitter
				spray.Color = colours
				spray.LightEmission = 1
				spray.LightInfluence = 0
				spray.Brightness = if spray.Additive then 1.3 else 0.8
			end
		end
	end

	-- Two bands that lean against each other, so the ring reads as a round thing.
	local frames: { CFrame } = {}
	for index in ring do
		local band = index % 2 * 2 - 1
		local angle = index / #ring * math.pi * 2
		local lean = CFrame.Angles(0.42 * band, 0, 0.2)
		frames[index] = lean * CFrame.Angles(0, angle, 0) * CFrame.new(0, 0, RING_RADIUS + band * 5) * CFrame.Angles(angle * 3, 0, 0)
	end
	local parts: { Instance } = ring :: any
	local places: { CFrame } = {}
	local function turn(seconds: number)
		local whole = CFrame.new(RING_AT) * CFrame.Angles(0, seconds * 0.12, 0)
		for index, frame in frames do
			places[index] = whole * frame
		end
		workspace:BulkMoveTo(parts, places)
	end
	turn(0)

	-- --- the bays -------------------------------------------------------------------

	-- A line of light at the foot of each pedestal, and a lamp of its colour that lights the aisle.
	for index, pedestal in bays do
		local colour = Color3.fromHSV((index - 1) / #bays, 0.7, 1)
		local foot = pedestal.Position * v(1, 0, 1)
		set:Neon("BayLine", v(5, 0.12, 0.2), CFrame.new(foot + v(0, 0.08, 3)), colour, 0.9)
		if index % 2 == 1 then
			local lamp = Instance.new("PointLight")
			lamp.Color = colour
			lamp.Brightness = 60
			lamp.Range = 16
			lamp.Shadows = false
			local holder = set:Block("BayLamp", v(0.1, 0.1, 0.1), CFrame.new(foot + v(0, 5, 5)), Color3.new())
			holder.Visible = false
			lamp.Parent = holder
		end
	end

	-- --- the doorways ----------------------------------------------------------------

	-- What each shows: the field from over its far corner, and the ring from inside it.
	local function gate(name: string, foot: CFrame, far: CFrame, colour: Color3)
		for _, stand in { foot, far } do
			for _, side in { -1, 1 } do
				set:Block("GatePost", v(1, GATE_HEIGHT + 1, 1), stand * CFrame.new(side * (GATE / 2 + 0.5), GATE_HEIGHT / 2 + 0.5, 0), Color3.fromRGB(206, 160, 96), BRASS)
				set:Neon("GateLight", v(0.16, GATE_HEIGHT, 0.16), stand * CFrame.new(side * (GATE / 2 + 0.08), GATE_HEIGHT / 2, -0.6), colour, 1.2)
			end
			set:Block("GateTop", v(GATE, 1, 1), stand * CFrame.new(0, GATE_HEIGHT + 0.5, 0), Color3.fromRGB(206, 160, 96), BRASS)
		end
		set:Doorway(name, foot, far, GATE, GATE_HEIGHT)
	end
	gate("Corner", CFrame.new(-24, 0, -58) * CFrame.Angles(0, math.rad(166), 0), CFrame.lookAt(v(-100, 34, -100), v(-20, 4, -30)), Color3.fromRGB(90, 200, 255))
	gate("Ring", CFrame.new(24, 0, -58) * CFrame.Angles(0, math.rad(-166), 0), CFrame.lookAt(RING_AT + v(0, 0, 20), RING_AT + v(10, 4, -40)), Color3.fromRGB(255, 130, 70))

	-- Stars, as blocks so far off that they are points.
	local dice = Random.new(7)
	for index = 0, 259 do
		local up, round = math.asin(dice:NextNumber(0.03, 0.98)), dice:NextNumber(0, math.pi * 2)
		local way = v(math.cos(up) * math.cos(round), math.sin(up), math.cos(up) * math.sin(round))
		local tint = Color3.fromRGB(170, 200, 255):Lerp(Color3.fromRGB(255, 214, 170), (index * 0.37) % 1)
		set:Neon("Star", Vector3.one * (1.4 + 1.6 * ((index * 0.73) % 1)), CFrame.new(way * 900), tint, 1.5 + 4 * ((index * 0.29) % 1))
	end

	local seconds = 0
	RunService.Heartbeat:Connect(function(passed: number)
		seconds += math.clamp(passed, 0, 0.1)
		turn(seconds)
	end)
end
