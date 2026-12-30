--!strict
-- What stands round the cyclone of Rings.luau: a floor with a well, the frame above it, pillars,
-- the cubes that fall for ever, and the light.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local v = Vector3.new

local FLOOR, TOP = -8, 15
local WELL = 5
local REACH = 46

return function(demo: Script)
	local DemoSet = require((demo :: any).DemoSet)
	DemoSet.HandTour(demo, (demo :: any).DemoTour)
	local set = DemoSet.New(workspace)

	Lighting.ClockTime = 19
	Lighting.Brightness = 0
	Lighting.Ambient = Color3.fromRGB(10, 12, 20)
	Lighting.OutdoorAmbient = Color3.fromRGB(14, 17, 28)
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	local sky = Instance.new("SkyboxCompute")
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(5, 7, 16)
	sky.HorizonColor = Color3.fromRGB(38, 42, 74)
	sky.Parent = Lighting
	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.14
	bloom.Threshold = 1
	bloom.Radius = 12
	bloom.Parent = Lighting

	local POLISHED = set:Finish("Polished", 36, 0)
	local SATIN = set:Finish("Satin", 150, 0)
	local BRASS = set:Finish("Brass", 60, 255)
	local STONE = Color3.fromRGB(64, 68, 82)
	local GOLD = Color3.fromRGB(226, 164, 82)

	-- The floor, open over the well.
	local long, wide = (REACH - WELL) / 2, (REACH + WELL) / 4
	for _, side in { -1, 1 } do
		set:Block("Floor", v(REACH, 1, long), CFrame.new(0, FLOOR - 0.5, side * wide), STONE, POLISHED)
		set:Block("Floor", v(long, 1, WELL), CFrame.new(side * wide, FLOOR - 0.5, 0), STONE, POLISHED)
	end

	-- A square frame of brass lying round an opening, with a glowing line along its inside.
	local function frame(height: number)
		for index = 0, 3 do
			local turn = CFrame.new(0, height, 0) * CFrame.Angles(0, index * math.pi / 2, 0)
			set:Block("Rim", v(WELL + 1.2, 0.5, 0.6), turn * CFrame.new(0, 0, WELL / 2 + 0.3), GOLD, BRASS)
			set:Neon("RimLight", v(WELL, 0.08, 0.06), turn * CFrame.new(0, 0.2, WELL / 2 - 0.02), Color3.fromRGB(255, 170, 80), 3)
		end
	end
	frame(FLOOR + 0.25)
	frame(TOP)
	for index = 0, 3 do
		local turn = CFrame.Angles(0, math.pi / 4 + index * math.pi / 2, 0)
		local from, to = turn:PointToWorldSpace(v(0, TOP, WELL * 0.75)), turn:PointToWorldSpace(v(0, TOP + 8, 17))
		set:Block("Strut", v(0.3, 0.3, (to - from).Magnitude), CFrame.lookAt((from + to) / 2, to), GOLD, BRASS)
	end

	local up, down = CFrame.Angles(math.pi / 2, 0, 0), CFrame.Angles(-math.pi / 2, 0, 0)
	-- Turned alike about the way through, so what falls keeps its bearing.
	set:Mouths("Well", CFrame.new(0, FLOOR, 0) * up, CFrame.new(0, TOP, 0) * down * CFrame.Angles(0, 0, math.pi), WELL, WELL)
	set:Film(CFrame.new(0, FLOOR, 0) * up, WELL, WELL)

	-- Pillars in two rings, each with a slit of light.
	for index = 0, 11 do
		local angle = index / 12 * math.pi * 2
		local tall = 17 + 6 * (index % 3)
		local place = CFrame.Angles(0, angle, 0) * CFrame.new(0, FLOOR + tall / 2, 20)
		set:Block("Pillar", v(2.4, tall, 2.4), place, STONE, SATIN)
		local cool = index % 2 == 0
		local colour = if cool then Color3.fromRGB(60, 150, 255) else Color3.fromRGB(255, 120, 40)
		set:Neon("Slit", v(0.24, tall - 6, 0.06), place * CFrame.new(0, 0, -1.22), colour, 2.2)
	end
	for index = 0, 23 do
		local angle = (index + 0.5) / 24 * math.pi * 2
		local tall = 2 + 2.5 * (index % 4)
		set:Block("Step", v(4.4, tall, 3), CFrame.Angles(0, angle, 0) * CFrame.new(0, FLOOR + tall / 2, 25), STONE, SATIN)
	end

	-- The cubes are bodies: the wormhole carries them, and the air holds their speed.
	local fallers: { Part } = {}
	for index = 0, 7 do
		local colour = Color3.fromHSV(index / 8, 0.75, 1)
		local cube = set:Neon("Faller", Vector3.one * 0.8, CFrame.new(-1.2 + 0.8 * (index % 4), FLOOR + 3 + index * 2.6, -0.8 + 1.6 * (index % 2)), colour, 5)
		cube.Anchored = false
		cube.LinearDamping = 1.4
		cube.AngularDamping = 0
		table.insert(fallers, cube)
		if index < 4 then
			local lamp = Instance.new("PointLight")
			lamp.Color = colour
			lamp.Range = 16
			lamp.Brightness = 26
			lamp.Parent = cube
		end
	end

	-- A cube that a corner threw out of the shaft starts again in its middle.
	RunService.Heartbeat:Connect(function()
		for _, cube in fallers do
			local at = cube.Position
			if at.Y < FLOOR - 4 or math.max(math.abs(at.X), math.abs(at.Z)) > WELL / 2 - 0.4 then
				cube.CFrame = CFrame.new(0, TOP - 1, 0)
			end
		end
	end)
end
