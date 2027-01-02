--!strict
-- What stands round and inside the tunnels of Tunnels.luau: night, a garden of blocks, a scale that
-- shows how long each building is outside, and ribs of light that show how long it is inside.
--
-- The middle of each tunnel stays open to walk through: nothing here is nearer to it than 2.8 metres
-- under a height of 7.
local Lighting = game:GetService("Lighting")

local v = Vector3.new

local LONG_X, SHORT_X, HALF_LONG, HALF_SHORT = -20, 20, 16, 2
local INSIDE = CFrame.new(0, -40, 0)
local EMBER, TIDE = Color3.fromRGB(255, 116, 36), Color3.fromRGB(40, 190, 255)

local function hashed(index: number, salt: number): number
	local value = bit32.bxor(index * 0x9E3779B1, salt * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

return function(demo: LuaSourceContainer)
	local DemoSet = require((demo :: any).DemoSet)
	DemoSet.HandTour(demo, (demo :: any).DemoTour)
	local set = DemoSet.New(workspace)

	Lighting.ClockTime = 20
	Lighting.Brightness = 0.35
	Lighting.Ambient = Color3.fromRGB(14, 16, 26)
	Lighting.OutdoorAmbient = Color3.fromRGB(20, 24, 40)
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	local sky = Instance.new("SkyboxCompute")
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(8, 11, 30)
	sky.HorizonColor = Color3.fromRGB(94, 62, 96)
	sky.GroundColor = Color3.fromRGB(12, 12, 20)
	sky.SunSize = 0
	sky.Parent = Lighting
	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.12
	bloom.Threshold = 1
	bloom.Radius = 12
	bloom.Parent = Lighting

	local WET = set:Finish("Wet", 58, 0)
	local STONE = set:Finish("Stone", 170, 0)
	local CHROME = set:Finish("Chrome", 34, 255)
	for _, name in { "Ground", "LongFloor", "ShortFloor", "ShortInteriorFloor" } do
		local floor = workspace:FindFirstChild(name) :: Part?
		if floor ~= nil then
			floor.MaterialInstance = WET
		end
	end
	for _, tunnel in { "Long", "Short", "ShortInterior" } do
		for _, side in { "Ceiling", "WestWall", "EastWall" } do
			local wall = workspace:FindFirstChild(tunnel .. side) :: Part?
			if wall ~= nil then
				wall.MaterialInstance = STONE
			end
		end
	end

	-- A rib inside a tunnel: two lines of light up the walls and one along the ceiling.
	local function rib(at: CFrame, colour: Color3, strength: number)
		for _, side in { -1, 1 } do
			set:Neon("Rib", v(0.08, 7, 0.22), at * CFrame.new(side * 2.95, 3.9, 0), colour, strength)
		end
		set:Neon("Rib", v(5.9, 0.08, 0.22), at * CFrame.new(0, 7.95, 0), colour, strength)
	end
	for _, side in { -1, 1 } do
		rib(CFrame.new(LONG_X, 0, side * 15.4), EMBER, 1.8)
		rib(CFrame.new(SHORT_X, 0, side * 1.6), TIDE, 1.8)
	end
	for index = 0, 8 do
		rib(INSIDE * CFrame.new(0, 0, -12 + index * 3), TIDE:Lerp(Color3.fromRGB(170, 70, 255), math.abs(index - 4) / 4), 1.5)
	end
	-- Mirrors between the ribs, which make the long inside a wide one.
	for index = 0, 7 do
		for _, side in { -1, 1 } do
			set:Block("Mirror", v(0.06, 4.4, 1.9), INSIDE * CFrame.new(side * 2.96, 3.6, -10.5 + index * 3), Color3.fromRGB(214, 224, 236), CHROME)
		end
	end

	-- The frames of the mouths, and a scale along each outside: one mark for two metres.
	local function outside(x: number, half: number, colour: Color3)
		for _, side in { -1, 1 } do
			for _, edge in { -1, 1 } do
				set:Neon("MouthLight", v(0.16, 8.4, 0.16), CFrame.new(x + edge * 4.08, 4.2, side * half), colour, 1.8)
			end
			set:Neon("MouthLight", v(8.3, 0.16, 0.16), CFrame.new(x, 9.1, side * half), colour, 1.8)
			for mark = 0, half do
				local z = mark * 2 - half
				local tall = if mark % 2 == 0 then 1.6 else 0.9
				set:Neon("Mark", v(0.06, tall, 0.12), CFrame.new(x + side * 4.05, 1.4 + tall / 2, z), colour, 1.4)
			end
		end
	end
	outside(LONG_X, HALF_LONG, EMBER)
	outside(SHORT_X, HALF_SHORT, TIDE)

	-- Buttresses along the long building, so its length is seen from afar.
	for index = 0, 7 do
		for _, side in { -1, 1 } do
			set:Block("Buttress", v(1.2, 7, 1.2), CFrame.new(LONG_X + side * 4.7, 3.5, -14 + index * 4), Color3.fromRGB(58, 60, 74), STONE)
			set:Block("Buttress", v(0.9, 2.4, 0.9), CFrame.new(LONG_X + side * 4.5, 8.2, -14 + index * 4), Color3.fromRGB(74, 76, 92), STONE)
		end
	end

	-- Paths of slabs to the four mouths.
	for _, x in { LONG_X, SHORT_X } do
		local half = if x < 0 then HALF_LONG else HALF_SHORT
		for index = 1, 9 do
			for _, side in { -1, 1 } do
				local z = side * (half + index * 2.4)
				if math.abs(z) < 43 then
					local slab = set:Block("Slab", v(5, 0.1, 2.1), CFrame.new(x, 0.04, z), Color3.fromRGB(40, 42, 54), WET)
					slab.CanCollide = false
				end
			end
		end
	end

	-- A garden of blocks round the plain: stacks that rise to its edge, and trees between.
	for index = 0, 87 do
		local angle = index / 88 * math.pi * 2
		local out = 38 + 9 * hashed(index, 3)
		local at = v(math.cos(angle) * out, 0, math.sin(angle) * out)
		-- What would stand in the way out of a tunnel moves back to the end of its path.
		if math.abs(at.X - LONG_X) < 5 or math.abs(at.X - SHORT_X) < 5 then
			at = v(at.X, 0, math.sign(at.Z) * (43 + hashed(index, 3)))
		end
		if index % 3 == 0 then
			local tall = 3 + 3 * hashed(index, 5)
			local leaf = Color3.fromRGB(40, 92, 84):Lerp(Color3.fromRGB(120, 74, 128), hashed(index, 7))
			set:Block("Trunk", v(0.6, tall, 0.6), CFrame.new(at + v(0, tall / 2, 0)), Color3.fromRGB(70, 52, 48), STONE)
			set:Block("Crown", v(3, 2.2, 3), CFrame.new(at + v(0, tall + 0.9, 0)) * CFrame.Angles(0, index, 0), leaf, STONE)
			set:Block("Crown", v(1.9, 1.5, 1.9), CFrame.new(at + v(0, tall + 2.6, 0)) * CFrame.Angles(0, index + 0.5, 0), leaf:Lerp(Color3.new(1, 1, 1), 0.12), STONE)
		else
			local wide, tall = 2.4 + 2.4 * hashed(index, 11), 2 + 9 * hashed(index, 13) ^ 2
			set:Block("Stack", v(wide, tall, wide), CFrame.new(at + v(0, tall / 2, 0)) * CFrame.Angles(0, index * 0.7, 0), Color3.fromRGB(44, 46, 62):Lerp(Color3.fromRGB(80, 66, 92), hashed(index, 17)), STONE)
			if index % 4 == 1 then
				local colour = if at.X < 0 then EMBER else TIDE
				set:Neon("StackLight", v(wide * 0.6, 0.12, wide * 0.6), CFrame.new(at + v(0, tall + 0.06, 0)) * CFrame.Angles(0, index * 0.7, 0), colour, 1.6)
			end
		end
	end

	-- A pool between the two buildings that is only a dark mirror.
	set:Block("Pool", v(14, 0.06, 22), CFrame.new(0, 0.045, 0), Color3.fromRGB(16, 20, 30), set:Finish("Still", 8, 0)).CanCollide = false
	for index = 0, 5 do
		local lit = set:Neon("PoolLight", Vector3.one * 0.7, CFrame.new((index % 2 * 2 - 1) * 5.6, 0.5, -8 + math.floor(index / 2) * 8), if index % 2 == 0 then EMBER else TIDE, 1.8)
		lit.Shape = Enum.PartType.Ball
	end
end
