--!strict
-- The observatory: a round floor on a summit above the clouds, broken pillars and dome ribs round it, and before the mage
-- the great orrery, whose rings still turn. It is night; the moon stands behind her left shoulder.

local Shapes = require((script.Parent :: any).OrreryKit.Shapes)
type Placed = { { Part: MeshPart, Middle: CFrame, Size: Vector3 } }
local Lighting = game:GetService("Lighting")

local RING = 22 -- the pillars
local ORRERY = Vector3.new(0, -2.4, 39)
local MOON = Vector3.new(-0.62, 0.42, -0.66).Unit

export type Air = { Ambient: Color3, Outdoor: Color3, Sun: Color3, Bright: number, Haze: Color3, Bloom: number }

local Set = {}
Set.__index = Set

export type Set = typeof(setmetatable(
	{} :: {
		Folder: Folder,
		Floor: MeshPart,
		Dial: Material,
		Clouds: { { Part: BasePart, Material: Material } },
		Stars: StarsEffect,
		Aurora: AuroraEffect,
		Sky: SkyboxCompute,
		Haze: FogEffect,
		Bloom: BloomEffect,
		Rays: GodRaysEffect,
		Moon: BasePart,
		MoonLook: Material,
		_hoops: { { Placed: Placed, Axis: Vector3, Pace: number, Lean: CFrame } },
		_worlds: { { Placed: Placed, Far: number, Pace: number, Lean: CFrame, Size: number, Phase: number } },
		_clock: number,
		_warm: boolean,
		_sun: RemoteEvent,
		Pace: number, -- how fast the great orrery turns; 1 at ease
	},
	Set
))

local function Night(): (SkyboxCompute, StarsEffect, AuroraEffect, FogEffect, BloomEffect)
	local sky = Instance.new("SkyboxCompute")
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	-- The moon is a ball of its own.
	sky.SunSize = 0
	sky.Parent = Lighting
	local stars = Instance.new("StarsEffect")
	stars.Density = 0.45
	stars.Size = 1.1
	stars.Brightness = 1.6
	stars.ColorVariation = 0.5
	stars.Twinkle = 0.5
	stars.HorizonFade = 0.1
	stars.Parent = Lighting
	local aurora = Instance.new("AuroraEffect")
	aurora.Cover = 0.55
	aurora.Speed = 1.4
	aurora.Color = Color3.new(0.10, 0.85, 0.62)
	aurora.CrownColor = Color3.new(0.30, 0.25, 0.95)
	aurora.Parent = Lighting
	local haze = Instance.new("FogEffect")
	haze.Start = 30
	haze.HazeDistance = 1500
	haze.Parent = Lighting
	local bloom = Instance.new("BloomEffect")
	bloom.Threshold = 1
	bloom.Radius = 1
	bloom.Parent = Lighting
	return sky, stars, aurora, haze, bloom
end

function Set.new(parent: Instance): Set
	local folder = Instance.new("Folder")
	folder.Name = "Observatory"
	local sky, stars, aurora, haze, bloom = Night()

	local rays = Instance.new("GodRaysEffect")
	rays.Threshold = 1.1
	rays.Radius = 260
	rays.Parent = Lighting

	local floor = Shapes.Mesh("floor", CFrame.identity, folder, 1, nil, true)[1].Part
	Shapes.Mesh("steps", CFrame.identity, folder)
	Shapes.Mesh("summit", CFrame.identity, folder)
	Shapes.Mesh("peaks", CFrame.identity, folder)

	-- Eighteen pillars once stood in the ring. The gap is before the great orrery.
	local STAND = { "", "stump2", "pillar", "pillar", "pillar", "stump3", "stump1", "pillar", "pillar", "stump3", "pillar", "pillar", "stump1", "stump2", "pillar", "pillar", "stump3", "" }
	local around = 360 / #STAND
	for index, name in STAND do
		local angle = math.rad((index - 0.5) * around)
		if name ~= "" then
			Shapes.Mesh(name, CFrame.Angles(0, angle, 0) * CFrame.new(0, 0, RING) * CFrame.Angles(0, index * 1.3, 0), folder)
		end
		local after = STAND[index % #STAND + 1]
		if name == "pillar" and after == "pillar" then
			Shapes.Mesh("beam1", CFrame.Angles(0, angle + math.rad(around / 2), 0), folder)
		elseif name == "pillar" and index % 2 == 0 then
			Shapes.Mesh("beam2", CFrame.Angles(0, angle + math.rad(around / 2), 0), folder)
		end
	end
	-- What is left of the dome.
	for index, name in { [3] = "rib3", [4] = "rib2", [5] = "rib1", [8] = "rib3", [9] = "rib2", [11] = "rib2", [12] = "rib1", [15] = "rib2", [16] = "rib3" } :: { [number]: string } do
		Shapes.Mesh(name, CFrame.Angles(0, math.rad((index - 0.5) * around), 0), folder)
	end
	-- Fallen pieces and boulders.
	local random = Random.new(11)
	for index, at in { Vector3.new(17.5, 0.46, 12), Vector3.new(-19.5, 0.46, 5.5), Vector3.new(-14, 0.46, -17), Vector3.new(19, 0.46, -11), Vector3.new(10, 0.46, 21.5) } do
		Shapes.Mesh(if index % 2 == 0 then "drum4" else "drum5", CFrame.new(at) * CFrame.Angles(0, index * 1.9, 0) * CFrame.Angles(index, 0, 0), folder)
	end
	for index = 1, 64 do
		local angle = random:NextNumber(0, 2 * math.pi)
		local inside = index > 40
		local far = if inside then random:NextNumber(17.5, 25) else random:NextNumber(30, 40)
		local size = if inside then random:NextNumber(0.12, 0.42) else random:NextNumber(0.5, 2.2)
		local down = if inside then 0 else -1.9 - (far - 30) * 0.06
		if inside or math.abs(((angle + math.pi) % (2 * math.pi)) - math.pi) > 0.35 then
			Shapes.Mesh(
				`rock{index % 3 + 1}`,
				CFrame.new(math.sin(angle) * far, down + size * 0.3, math.cos(angle) * far) * CFrame.Angles(random:NextNumber(0, 6), random:NextNumber(0, 6), 0),
				folder,
				size,
				if inside then "Marble" else nil
			)
		end
	end

	-- The great orrery: its rings turn in each other, and six worlds go round a lamp in the middle.
	local base = CFrame.new(ORRERY)
	Shapes.Mesh("stand", base, folder)
	Shapes.Mesh("pole", base, folder)
	local heart = base * CFrame.new(0, 12, 0)
	local hoops = {}
	for index, axis in { Vector3.xAxis, Vector3.zAxis, Vector3.yAxis, Vector3.new(1, 0.4, 0.3).Unit } do
		local lean = heart * CFrame.Angles(math.rad(({ 90, 23, 62, 12 })[index]), index * 0.7, math.rad(({ 0, 90, 15, 40 })[index]))
		table.insert(hoops, { Placed = Shapes.Mesh(`hoop{index}`, lean, folder), Axis = axis, Pace = ({ 0.045, -0.07, 0.11, -0.17 })[index], Lean = lean })
	end
	local worlds = {}
	for index = 1, 6 do
		local size = ({ 0.16, 0.24, 0.27, 0.20, 0.42, 0.34 })[index]
		table.insert(worlds, {
			Placed = Shapes.Mesh("orb", heart, folder, size, if index % 2 == 0 then "Brass" else nil),
			Far = 0.95 + index * 0.42,
			Pace = 0.9 / index,
			Lean = heart * CFrame.Angles(math.rad(23 + index * 3), 0, math.rad(index * 4)),
			Size = size,
			Phase = index * 2.1,
		})
	end
	local lamp = Shapes.Part("Ball", Vector3.one * 1.1, heart, "Lamp", folder)
	local glow = Instance.new("PointLight")
	glow.Color = Color3.new(1, 0.72, 0.38)
	glow.Brightness = 26
	glow.Range = 26
	glow.Parent = lamp

	local clouds = {}
	for index, height in { -30, -38, -47 } do
		local part = Shapes.Part("Block", Vector3.new(5200, 0.1, 5200), CFrame.new(0, height, 0), "CloudSea", folder, true)
		local material = part.MaterialInstance :: Material
		material:SetMaterialParameter("cover", 0.52 - index * 0.07)
		material:SetMaterialParameter("drift", 1.4 - index * 0.3)
		table.insert(clouds, { Part = part, Material = material })
	end
	local moon = Shapes.Part("Ball", Vector3.one * 400, CFrame.lookAt(MOON * 3000, Vector3.zero) * CFrame.Angles(0, math.pi, 0), "Moon", folder, true)
	local moonLook = moon.MaterialInstance :: Material
	moonLook:SetMaterialParameter("size", 200)
	folder.Parent = parent

	local self = setmetatable({
		Folder = folder,
		Floor = floor,
		Dial = floor.MaterialInstance :: Material,
		Clouds = clouds,
		Stars = stars,
		Aurora = aurora,
		Sky = sky,
		Haze = haze,
		Bloom = bloom,
		Rays = rays,
		Moon = moon,
		MoonLook = moonLook,
		_hoops = hoops,
		_worlds = worlds,
		_clock = 0,
		_warm = false,
		_sun = game:GetService("ReplicatedStorage"):WaitForChild("OrrerySun", 60) :: RemoteEvent,
		Pace = 1,
	}, Set) :: Set
	self:Light(1, Color3.new(1, 1, 1), 0)
	self:Step(0)
	return self
end

-- The light of the place. `share` of the night that is left (1 is all of it), `tint` colours the air, and `dawn` goes from
-- night at 0 to the first sun at 1.
function Set.Light(self: Set, share: number, tint: Color3, dawn: number)
	local function Mix(night: Color3, day: Color3): Color3
		local c = night:Lerp(day, dawn)
		return Color3.new(c.R * tint.R * share, c.G * tint.G * share, c.B * tint.B * share)
	end
	-- The one light that has shadows is the moon, and at dawn the sun.
	local way = if dawn < 0.5 then MOON else Set.DAWN
	Set.Sun(way, if dawn < 0.5 then 0.55 * share * (1 - 2 * dawn) else 1.6 * (2 * dawn - 1))
	-- Only the server may colour the sun.
	local warm = dawn >= 0.5
	if warm ~= self._warm then
		self._warm = warm
		self._sun:FireServer(warm)
	end
	Lighting.Ambient = Mix(Color3.new(0.030, 0.038, 0.066), Color3.new(0.20, 0.15, 0.17))
	Lighting.OutdoorAmbient = Mix(Color3.new(0.050, 0.075, 0.130), Color3.new(0.42, 0.32, 0.34))
	self.Sky.ZenithColor = Mix(Color3.new(0.0022, 0.0038, 0.013), Color3.new(0.07, 0.15, 0.36))
	self.Sky.HorizonColor = Mix(Color3.new(0.016, 0.034, 0.070), Color3.new(0.95, 0.46, 0.24))
	self.Sky.GroundColor = Mix(Color3.new(0.008, 0.014, 0.030), Color3.new(0.40, 0.24, 0.20))
	self.Haze.Color = Mix(Color3.new(0.016, 0.034, 0.070), Color3.new(0.36, 0.25, 0.32))
	self.Stars.Brightness = 1.6 * (1 - dawn) * math.min(share * 1.2, 1)
	self.Aurora.Brightness = 1.5 * math.max(1 - 2 * dawn, 0) * math.min(share, 1)
	for _, cloud in self.Clouds do
		cloud.Material:SetMaterialParameter("glow", Vector3.new(0.26, 0.11, 0.06) * dawn)
	end
	self.Rays.Intensity = 0.7 * math.max(2 * dawn - 1, 0)
	self.Bloom.Intensity = 0.42
	self.MoonLook:SetMaterialParameter("bright", 0.72 * share * (1 - dawn * 0.8))
end

Set.DAWN = Vector3.new(0, 0.275, 1).Unit
Set.MOON = MOON

-- Puts the engine's sun where `way` points, as bright as asked for. The engine takes light from a low sun; this gives it back.
function Set.Sun(way: Vector3, bright: number)
	Lighting.ClockTime = 12 + math.deg(math.asin(way.X)) / 15
	Lighting.GeographicLatitude = math.deg(math.atan2(way.Z, way.Y))
	Lighting.Brightness = bright / math.max(way.Y, 0.05)
end

function Set.Step(self: Set, seconds: number)
	self._clock += seconds * self.Pace
	for _, hoop in self._hoops do
		Shapes.Move(hoop.Placed, hoop.Lean * CFrame.fromAxisAngle(hoop.Axis, self._clock * hoop.Pace))
	end
	for _, world in self._worlds do
		Shapes.Move(world.Placed, world.Lean * CFrame.Angles(0, self._clock * world.Pace + world.Phase, 0) * CFrame.new(0, 0, world.Far))
	end
end

return Set
