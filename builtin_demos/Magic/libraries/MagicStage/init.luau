--!strict
-- The night over the arena of Magic.luau: a low red sky, standing stones, a stone and a crystal for
-- each caster, floating rocks, and a gate that shows the arena from the air.
--
-- It stands where no spell is aimed, and gives the ground no part, so what the spells do to the
-- terrain is what it was.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local v = Vector3.new
local TAU = math.pi * 2
local GATE, GATE_HEIGHT = 13, 13

local VIOLET, EMBER = Color3.fromRGB(150, 90, 255), Color3.fromRGB(255, 120, 50)
-- One for each lane, in the order of the lanes.
local CASTERS = {
	Color3.fromRGB(110, 190, 255),
	Color3.fromRGB(120, 255, 240),
	Color3.fromRGB(130, 255, 130),
	Color3.fromRGB(255, 130, 60),
	Color3.fromRGB(210, 90, 255),
}

-- @param centre   Where the lanes aim, on the ground.
-- @param groundAt How high the ground is at a place.
-- @param posts    The post of each lane.
return function(demo: LuaSourceContainer, centre: Vector3, groundAt: (number, number) -> number, posts: { Part })
	local DemoSet = require((demo :: any).DemoSet)
	DemoSet.HandTour(demo, (demo :: any).DemoTour)
	local set = DemoSet.New(workspace)
	local dice = Random.new(42)

	Lighting.Brightness = 0.32
	Lighting.Ambient = Color3.fromRGB(16, 14, 30)
	Lighting.OutdoorAmbient = Color3.fromRGB(30, 26, 54)
	local sky = Lighting:FindFirstChild("HighlandSky") :: SkyboxCompute
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(8, 7, 30)
	sky.HorizonColor = Color3.fromRGB(84, 28, 46)
	sky.GroundColor = Color3.fromRGB(16, 10, 24)
	sky.SunSize = 0
	for _, name in { "HighlandAir", "HighlandClouds" } do
		local old = Lighting:FindFirstChild(name)
		if old ~= nil then
			old:Destroy()
		end
	end
	local haze = Lighting:FindFirstChild("HighlandHaze") :: FogEffect
	haze.Color = Color3.fromRGB(56, 24, 46)
	haze.Start = 90
	haze.End = 420

	local STONE = set:Finish("Menhir", 180, 0)
	local BASALT = set:Finish("Obsidian", 40, 0)
	local DARK, PALE = Color3.fromRGB(44, 40, 58), Color3.fromRGB(96, 90, 112)

	local function glow(at: Vector3, colour: Color3, brightness: number, range: number)
		local holder = set:Block("Glow", Vector3.one * 0.1, CFrame.new(at), Color3.new())
		holder.Visible = false
		holder.CanCollide = false
		local light = Instance.new("PointLight")
		light.Color = colour
		light.Brightness = brightness
		light.Range = range
		light.Shadows = false
		light.Parent = holder
	end
	local function ground(x: number, z: number): Vector3
		return v(x, groundAt(x, z), z)
	end

	-- --- the casters ------------------------------------------------------------------

	-- What floats: the part, where it rests, and how it moves.
	local floating: { Instance } = {}
	local rests: { CFrame } = {}
	local speeds: { number } = {}
	local places: { CFrame } = {}
	local function floats(part: Part, speed: number)
		table.insert(floating, part)
		table.insert(rests, part.CFrame)
		table.insert(speeds, speed)
	end

	for index, post in posts do
		local colour = CASTERS[(index - 1) % #CASTERS + 1]
		local top = post.Position + v(0, post.Size.Y / 2, 0)
		local foot = top - v(0, 7, 0)
		local out = (v(top.X, 0, top.Z) - v(centre.X, 0, centre.Z)).Unit
		post.Color = DARK
		post.MaterialInstance = BASALT
		for step = 0, 2 do
			local wide = 9 - step * 2.2
			set:Block("Dais", v(wide, 2.6, wide), CFrame.new(foot + v(0, -1.6 + step * 0.7, 0)) * CFrame.Angles(0, step * 0.4, 0), if step == 1 then PALE else DARK, STONE)
		end
		-- Five stones lean round it, open to the side it fires at.
		for stone = -2, 2 do
			local way = CFrame.lookAt(foot, foot + out) * CFrame.Angles(0, stone * 0.62, 0)
			local tall = 9 - math.abs(stone) * 1.5
			local at = way * CFrame.new(0, tall / 2 - 1.5, -7) * CFrame.Angles(0.14, 0, stone * 0.05)
			set:Block("Menhir", v(2, tall, 1.3), at, DARK:Lerp(PALE, dice:NextNumber()), STONE)
			set:Neon("Rune", v(0.35, tall * 0.55, 0.08), at * CFrame.new(0, 0.3, 0.68), colour, 2.2)
		end
		local crystal = set:Neon("Crystal", v(1.5, 2.8, 1.5), CFrame.new(top + out * 3 + v(0, 5, 0)) * CFrame.Angles(0.5, index, 0.5), colour, 3)
		floats(crystal, 0.9)
		glow(top + out * 2 + v(0, 4, 0), colour, 380, 30)
	end

	-- --- the ring of stones ---------------------------------------------------------------

	for index = 0, 21 do
		local angle = index / 22 * TAU + 0.12
		-- Nothing stands before the gate.
		if math.abs(angle - TAU / 8) < 0.3 then
			continue
		end
		local at = ground(centre.X + math.cos(angle) * 104, centre.Z + math.sin(angle) * 104)
		local facing = CFrame.lookAt(at, v(centre.X, at.Y, centre.Z))
		local tall = dice:NextNumber(11, 17)
		for _, side in { -1, 1 } do
			set:Block("Trilith", v(3, tall + 4, 2.6), facing * CFrame.new(side * 4, tall / 2 - 2, 0) * CFrame.Angles(0, 0, dice:NextNumber(-0.04, 0.04)), DARK:Lerp(PALE, dice:NextNumber(0, 0.7)), STONE)
		end
		if index % 3 ~= 1 then
			set:Block("Lintel", v(12.5, 2.4, 3), facing * CFrame.new(0, tall + 1.1, 0) * CFrame.Angles(0, 0, dice:NextNumber(-0.05, 0.05)), PALE, STONE)
			set:Neon("LintelRune", v(6, 0.3, 0.1), facing * CFrame.new(0, tall + 1.1, -1.56), if index % 2 == 0 then VIOLET else EMBER, 2)
		end
	end

	-- --- rocks that float --------------------------------------------------------------------

	for index = 1, 26 do
		local angle, out = index * 2.39996, dice:NextNumber(64, 128)
		local wide = dice:NextNumber(3, 9)
		local at = CFrame.new(centre + v(math.cos(angle) * out, dice:NextNumber(58, 84), math.sin(angle) * out)) * CFrame.Angles(0, index, dice:NextNumber(-0.2, 0.2))
		local speed = dice:NextNumber(0.2, 0.5)
		floats(set:Block("Rock", v(wide, wide * 0.5, wide), at, DARK, STONE), speed)
		floats(set:Block("Rock", v(wide * 0.6, wide * 0.7, wide * 0.6), at * CFrame.new(0, -wide * 0.55, 0) * CFrame.Angles(0, 0.6, 0), DARK, STONE), speed)
		floats(set:Block("Moss", v(wide * 0.96, 0.4, wide * 0.96), at * CFrame.new(0, wide * 0.27, 0), Color3.fromRGB(58, 84, 78), STONE), speed)
		if index % 3 == 0 then
			floats(set:Neon("RockCrystal", v(0.9, 2.6, 0.9), at * CFrame.new(wide * 0.2, wide * 0.27 + 1, 0) * CFrame.Angles(0.2, 0, 0.3), if index % 2 == 0 then VIOLET else CASTERS[2], 3), speed)
		end
	end

	-- --- the gates ------------------------------------------------------------------------------

	local function frame(foot: CFrame, colour: Color3)
		for _, side in { -1, 1 } do
			set:Block("GatePost", v(2, GATE_HEIGHT + 6, 2), foot * CFrame.new(side * (GATE / 2 + 1), GATE_HEIGHT / 2 - 1, 0), PALE, STONE)
			set:Neon("GateLine", v(0.25, GATE_HEIGHT, 0.25), foot * CFrame.new(side * (GATE / 2 + 0.12), GATE_HEIGHT / 2, -1), colour, 2.2)
		end
		set:Block("GateTop", v(GATE + 5, 2.4, 2.6), foot * CFrame.new(0, GATE_HEIGHT + 1.2, 0), PALE, STONE)
		set:Neon("GateLine", v(GATE, 0.25, 0.25), foot * CFrame.new(0, GATE_HEIGHT + 0.1, -1), colour, 2.2)
	end
	-- One stands on the ground beside the arena, its partner hangs over it and looks down.
	local at = ground(centre.X + 66, centre.Z + 66)
	local near = CFrame.lookAt(at, at + v(1, 0, 1))
	local over = centre + v(-54, 62, -54)
	local far = CFrame.lookAt(over, centre + v(8, 0, 8))
	frame(near, VIOLET)
	frame(far, EMBER)
	set:Doorway("Overlook", near, far, GATE, GATE_HEIGHT)
	glow(at + v(5, 7, 5), VIOLET, 110, 30)

	local seconds = 0
	RunService.Heartbeat:Connect(function(passed: number)
		seconds += math.clamp(passed, 0, 0.1)
		for index, rest in rests do
			local speed = speeds[index]
			places[index] = rest * CFrame.Angles(0, if speed > 0.6 then seconds * speed else 0, 0) + v(0, math.sin(seconds * speed + rest.X) * 1.1, 0)
		end
		workspace:BulkMoveTo(floating, places)
	end)
end
