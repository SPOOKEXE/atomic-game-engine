--!strict
-- Fire Hazard, ported from the Godot FireHazardLabV2 project: a night field
-- where shells climb from a mortar rack and burst into analytic stars. Each
-- star lays spark and smoke trails along its path, sampled stars carry real
-- lights that light the smoke, and crossette stars split into children in a
-- plane. The six Godot presets (plus the comet) drive the same code.
--
-- Stars are script-moved parts on purpose: their places are the closed-form
-- drag-plus-gravity curves of the source, evaluated from shot age, so
-- trails, lights and splits agree with the star at any frame rate. GPU
-- particles cannot report where they went, so an emitter cannot lay a trail
-- along one yet. See docs/system-plans/fireworks-demo.md for that gap, the
-- rest of the particle assessment, and where Image Composer fits (sprites
-- only, never the motion).
--
-- Run it:
--
--     client --script Fireworks.luau
--
-- Space launches the selected preset, 1 to 6 select it, the arrow keys move
-- the rack, C clears every shot. The client companion flies the camera. With
-- nobody touching anything the field puts on an automatic show, one shell
-- every few seconds, cycling the presets.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

-- --- preset data, translated from the Godot .tres files ----------------------
--
-- A layer is one star group. Fields left at their BurstPreset.gd defaults in
-- the source are defaults here too, so a preset table reads like its .tres.

type CurveStops = { { number } } -- {time, value}
type ColourStops = { { number } } -- {time, red, green, blue}

type SparkCfg = {
	Rate: number,
	LifeMin: number,
	LifeMax: number,
	Size: number,
	SizeJitter: number,
	Colour: Color3,
	ColourStops: ColourStops?,
	Brightness: number,
	InheritMotion: number,
	Wander: number,
	HSpread: number,
	VSpread: number,
	Gravity: number,
}

type SmokeCfg = {
	Rate: number,
	Life: number,
	Size: number,
	Growth: number,
	Opacity: number,
	Colour: Color3,
	ColourStops: ColourStops?,
	FadeIn: number,
	FadePower: number,
	Drift: Vector3,
	Wander: number,
	InheritMotion: number,
}

type Layer = {
	Count: number,
	SpeedMin: number,
	SpeedMax: number,
	LifeMin: number,
	LifeMax: number,
	VerticalSpread: number,
	Gravity: number,
	Drag: number,
	Size: number,
	Colour: Color3,
	ColourStops: ColourStops?,
	FadeStart: number,
	OppositePairs: boolean,
	AngleJitter: number,
	Brightness: number,
	BrightnessStops: CurveStops?,
	SizeStops: CurveStops?,
	Glow: number,
	GlowSize: number,
	Spark: SparkCfg,
	Smoke: SmokeCfg,
	Crossette: any,
}

local function Colour(r: number, g: number, b: number): Color3
	return Color3.new(r, g, b)
end

local function Spark(over: { [string]: any }?): SparkCfg
	local cfg: SparkCfg = {
		Rate = 31,
		LifeMin = 0.56 * 0.72,
		LifeMax = 0.56 * 1.28,
		Size = 0.09,
		SizeJitter = 0.25,
		Colour = Colour(1, 0.43, 0.10),
		Brightness = 1,
		InheritMotion = 0.085,
		Wander = 0.78,
		HSpread = 1,
		VSpread = 1,
		Gravity = 3.2,
	}
	for key, value in over or {} do
		(cfg :: any)[key] = value
	end
	return cfg
end

local function Smoke(over: { [string]: any }?): SmokeCfg
	local cfg: SmokeCfg = {
		Rate = 6.5,
		Life = 3.1,
		Size = 0.58,
		Growth = 1.45,
		Opacity = 0.095,
		Colour = Colour(0.45, 0.48, 0.55),
		FadeIn = 0.14,
		FadePower = 1.35,
		Drift = Vector3.new(0.24, 0.25, 0),
		Wander = 0.24,
		InheritMotion = 0,
	}
	for key, value in over or {} do
		(cfg :: any)[key] = value
	end
	return cfg
end

local function Layer(over: { [string]: any }?): Layer
	local layer: Layer = {
		Count = 72,
		SpeedMin = 15.5 * (1 - 0.16),
		SpeedMax = 15.5 * (1 + 0.16),
		LifeMin = 1.66 * (1 - 0.20),
		LifeMax = 1.66 * (1 + 0.20),
		VerticalSpread = 0.96,
		Gravity = 4,
		Drag = 0.7,
		Size = 0.21,
		Colour = Colour(1, 0.72, 0.36),
		FadeStart = 0.57,
		OppositePairs = false,
		AngleJitter = 0.11,
		Brightness = 1,
		Glow = 0,
		GlowSize = 3,
		Spark = Spark(),
		Smoke = Smoke(),
		Crossette = nil,
	}
	for key, value in over or {} do
		(layer :: any)[key] = value
	end
	return layer
end

type LaunchCfg = {
	Speed: number,
	Tilt: number,
	Heading: number,
	Gravity: number,
	Drag: number,
	TimeToBurst: number,
	ShellSize: number,
	Wobble: number,
	Flash: number,
	PuffLife: number,
	PuffSize: number,
	PuffOpacity: number,
	AscentSparks: boolean,
	AscentSparkRate: number,
	AscentSparkLifeMin: number,
	AscentSparkLifeMax: number,
	AscentSparkSize: number,
	AscentSmoke: boolean,
	AscentSmokeRate: number,
	AscentSmokeLife: number,
	AscentSmokeSize: number,
	AscentSmokeOpacity: number,
}

local function Launch(over: { [string]: any }?): LaunchCfg
	-- ShellLaunchLook.gd defaults, NightLaunchLook.tres. Godot's flight path
	-- multiplies speed and gravity by VISUAL_SCALE 4; the port keeps that.
	local cfg: LaunchCfg = {
		Speed = 14,
		Tilt = 3,
		Heading = 120,
		Gravity = 3.5,
		Drag = 0.2,
		TimeToBurst = 1.45,
		ShellSize = 0.19,
		Wobble = 0,
		Flash = 1.15,
		PuffLife = 2.05,
		PuffSize = 3.6,
		PuffOpacity = 0.5,
		AscentSparks = false,
		AscentSparkRate = 14,
		AscentSparkLifeMin = 0.48,
		AscentSparkLifeMax = 0.48,
		AscentSparkSize = 0.24,
		AscentSmoke = false,
		AscentSmokeRate = 7,
		AscentSmokeLife = 1.7,
		AscentSmokeSize = 1.05,
		AscentSmokeOpacity = 0.42,
	}
	for key, value in over or {} do
		(cfg :: any)[key] = value
	end
	return cfg
end

type Crossette = {
	Arms: number,
	ChildLifeMin: number,
	ChildLifeMax: number,
	SplitTime: number,
	TimingVar: number,
	ChildSpeedMin: number,
	ChildSpeedMax: number,
	InheritMotion: number,
	ChildSize: number,
	Gravity: number?,
	Drag: number?,
	Colour: Color3,
	InheritColour: boolean,
	Brightness: number?,
	Glow: number?,
	GlowSize: number?,
	FadeStart: number?,
	SparkRate: number,
	SmokeRate: number,
	RandomPlanes: boolean?,
}

type Preset = {
	Name: string,
	Comet: boolean,
	RandomOrientation: boolean,
	Layer: Layer,
	Extras: { Layer },
	Launch: LaunchCfg,
	LightEnergy: number,
	LightRange: number,
	LightFalloff: number,
	BoomDb: number,
	TailDb: number,
	TailDelay: number,
	Pitch: number,
	AudioRange: number,
	SplitPop: boolean,
	SplitDb: number,
}

local function Preset(name: string, layer: Layer, over: { [string]: any }?): Preset
	local preset: Preset = {
		Name = name,
		Comet = false,
		RandomOrientation = false,
		Layer = layer,
		Extras = {},
		Launch = Launch(),
		LightEnergy = 6,
		LightRange = 24,
		LightFalloff = 1,
		BoomDb = -5,
		TailDb = -12,
		TailDelay = 0.45,
		Pitch = 1,
		AudioRange = 28,
		SplitPop = false,
		SplitDb = -12,
	}
	for key, value in over or {} do
		(preset :: any)[key] = value
	end
	return preset
end

-- GoldChrysanthemum.tres is BurstPreset.gd defaults verbatim.

local GOLD = Preset("Gold Chrysanthemum", Layer())

local SILVER = Preset(
	"Silver Chrysanthemum",
	Layer({
		Count = 34,
		SpeedMin = 29.4 * 0.97,
		SpeedMax = 29.4 * 1.03,
		VerticalSpread = 1,
		Gravity = 0.9,
		Drag = 2.45,
		LifeMin = 1.25 * 0.8,
		LifeMax = 1.25 * 1.2,
		Size = 0.475,
		Colour = Colour(0.004, 0.41, 1),
		Brightness = 2.8,
		Glow = 0.59,
		GlowSize = 5.9,
		Spark = Spark({
			Rate = 48,
			LifeMin = 0.69 * 0.72,
			LifeMax = 0.69 * 1.28,
			Size = 0.05,
			Colour = Colour(0.759, 0.487, 0.216),
			Brightness = 4,
			InheritMotion = 0.12,
			Gravity = 0.7,
			HSpread = 0.75,
		}),
		Smoke = Smoke({ Rate = 32, Life = 12, Size = 0.66, Growth = 2.27, Opacity = 0.05, Colour = Colour(0.45, 0.45, 0.452), Wander = 0.14 }),
	}),
	{ LightEnergy = 24, LightRange = 64 }
)

local RUBY_CENTRE = Layer({
	Count = 38,
	SpeedMin = 7.5,
	SpeedMax = 10,
	LifeMin = 1.7,
	LifeMax = 2.1,
	Gravity = 2,
	Drag = 0.5,
	Size = 0.32,
	VerticalSpread = 1,
	AngleJitter = 0,
	ColourStops = { { 0, 1, 0.008, 0.023 }, { 1, 1, 0.015, 0.004 } },
	Brightness = 2,
	Glow = 1.1,
	GlowSize = 6.5,
	Spark = Spark({ Rate = 0 }),
	Smoke = Smoke({ Rate = 0 }),
})

local GOLD_RED = Preset(
	"Gold Outer Red Inner",
	Layer({
		Count = 74,
		SpeedMin = 22,
		SpeedMax = 25,
		LifeMin = 1.95,
		LifeMax = 2.35,
		Gravity = 2.9,
		Drag = 0.47,
		Size = 0.36,
		VerticalSpread = 1,
		Brightness = 1.65,
		Glow = 0.82,
		GlowSize = 5.5,
		ColourStops = { { 0, 1, 0.68, 0.18 }, { 1, 1, 0.83, 0.34 } },
		Spark = Spark({
			Rate = 65,
			LifeMin = 0.8,
			LifeMax = 1.15,
			Size = 0.2,
			Wander = 0.38,
			Brightness = 2.1,
			ColourStops = { { 0, 1, 0.68, 0.18 }, { 1, 1, 0.27, 0.01 } },
		}),
		Smoke = Smoke({ Rate = 1.5 }),
	}),
	{ Extras = { RUBY_CENTRE } }
)

local CROSSETTE: Crossette = {
	Arms = 3,
	ChildLifeMin = 1.47,
	ChildLifeMax = 1.47,
	SplitTime = 0.52,
	TimingVar = 0.04,
	ChildSpeedMin = 15.25 * 0.95,
	ChildSpeedMax = 15.25 * 1.05,
	InheritMotion = 0.30,
	ChildSize = 0.76,
	Gravity = 4,
	Drag = 0.91,
	Colour = Colour(1, 0.361, 0.888),
	InheritColour = false,
	SparkRate = 36.6,
	SmokeRate = 11.3,
	RandomPlanes = true,
}

local CROSSETTE_PRESET = Preset(
	"Crossette Sample",
	Layer({
		Count = 40,
		SpeedMin = 46.1,
		SpeedMax = 46.1,
		VerticalSpread = 1,
		Drag = 1.34,
		LifeMin = 3.05 * 0.7,
		LifeMax = 3.05 * 1.3,
		Size = 0.6,
		Colour = Colour(1, 1, 1),
		Crossette = CROSSETTE,
		Brightness = 3.755,
		Glow = 2,
		GlowSize = 4.2,
		BrightnessStops = { { 0, 3.33 }, { 0.143, 3.89 }, { 0.478, 3.33 }, { 0.783, 3.38 }, { 1, 0.23 } },
		ColourStops = { { 0, 0, 0.236, 1 }, { 0.75, 1, 1, 1 } },
		OppositePairs = true,
		Spark = Spark({
			Rate = 144,
			LifeMin = 0.72 * 0.72,
			LifeMax = 0.72 * 1.28,
			Size = 0.133,
			Colour = Colour(1, 0.64, 0.23),
			Brightness = 12,
			Wander = 0.91,
			ColourStops = { { 0, 1, 1, 1 }, { 0.159, 1, 0.955, 0.854 }, { 1, 1, 0.722, 0.538 } },
			BrightnessCurve = { { 0, 0.024 }, { 1, 1 } },
		}),
		Smoke = Smoke({
			Rate = 45.6,
			Life = 9.15,
			Size = 0.98,
			Growth = 1.98,
			FadePower = 2,
			Wander = 0.41,
		}),
	}),
	{
		RandomOrientation = true,
		LightEnergy = 4.5,
		LightRange = 160,
		LightFalloff = 0.9,
		BoomDb = 4,
		AudioRange = 64,
		SplitPop = true,
		SplitDb = -10,
	}
)

local LIFETIME = Preset(
	"Star Lifetime Demo",
	Layer({
		Count = 18,
		SpeedMin = 13.5,
		SpeedMax = 13.5,
		LifeMin = 2.25 * 0.93,
		LifeMax = 2.25 * 1.07,
		Size = 0.5,
		Drag = 0.7,
		Brightness = 1.65,
		Glow = 0.37,
		GlowSize = 3.6,
		FadeStart = 0.78,
		BrightnessStops = { { 0, 0.4 }, { 0.27, 1.75 }, { 0.55, 1.05 }, { 0.84, 0.62 }, { 1, 0.23 } },
		SizeStops = { { 0, 0.55 }, { 0.29, 1.72 }, { 0.61, 1.12 }, { 0.85, 0.63 }, { 1, 0.23 } },
		ColourStops = {
			{ 0, 0.08, 0.84, 1 },
			{ 0.3, 0, 0.65, 0.18 },
			{ 0.62, 1, 0.18, 0.57 },
			{ 1, 0.66, 0.14, 1 },
		},
		Crossette = {
			Arms = 4,
			ChildLifeMin = 1.05,
			ChildLifeMax = 1.05,
			SplitTime = 0.67,
			TimingVar = 0.025,
			ChildSpeedMin = 6.8,
			ChildSpeedMax = 6.8,
			InheritMotion = 0.30,
			ChildSize = 0.60,
			Colour = Colour(1, 0.72, 0.36),
			InheritColour = true,
			SparkRate = 5,
			SmokeRate = 1.8,
			RandomPlanes = true,
		},
		Spark = Spark({
			Rate = 8,
			LifeMin = 0.82 * 0.72,
			LifeMax = 0.82 * 1.28,
			Size = 0.073,
			Brightness = 1,
			Glow = 0.15,
			ColourStops = { { 0, 1, 0.87, 0.58 }, { 0.47, 1, 0.42, 0.2 }, { 1, 0.64, 0.09, 0.19 } },
		}),
		Smoke = Smoke({ Rate = 3.5 }),
	}),
	{
		RandomOrientation = false,
		LightEnergy = 5.5,
		LightRange = 105,
		LightFalloff = 1.35,
		SplitPop = true,
	}
)

local COMET = Preset("Comet Sample", Layer(), {
	Comet = true,
	Launch = Launch({
		Speed = 12,
		Tilt = 8,
		Heading = 94,
		Gravity = 3.15,
		Drag = 0.12,
		TimeToBurst = 1.48,
		ShellSize = 0.64,
		AscentSparks = true,
		AscentSparkRate = 105,
		AscentSparkLifeMin = 0.46,
		AscentSparkLifeMax = 1.05,
		AscentSparkSize = 0.45,
		AscentSmoke = true,
		AscentSmokeRate = 19,
		AscentSmokeLife = 1.4,
		AscentSmokeSize = 1.8,
		AscentSmokeOpacity = 0.24,
		Flash = 0.65,
		PuffLife = 0.8,
	}),
})

local PRESETS: { Preset } = { GOLD, SILVER, GOLD_RED, CROSSETTE_PRESET, LIFETIME, COMET }
local ORDER_FOR_SHOW: { number } = { 1, 2, 4, 3, 5, 6 }

-- --- curves --------------------------------------------------------------------

local function SampleCurve(stops: CurveStops?, fallback: number, t: number): number
	if stops == nil or #stops == 0 then
		return fallback
	end
	if t <= stops[1][1] then
		return stops[1][2]
	end
	for index = 1, #stops - 1 do
		local a, b = stops[index], stops[index + 1]
		if t <= b[1] then
			local span = math.max(b[1] - a[1], 1e-6)
			return a[2] + (b[2] - a[2]) * ((t - a[1]) / span)
		end
	end
	return stops[#stops][2]
end

local function SampleColour(stops: ColourStops?, fallback: Color3, t: number): Color3
	if stops == nil or #stops == 0 then
		return fallback
	end
	local function at(stop: { number }): Color3
		return Colour(stop[2], stop[3], stop[4])
	end
	if t <= stops[1][1] then
		return at(stops[1])
	end
	for index = 1, #stops - 1 do
		local a, b = stops[index], stops[index + 1]
		if t <= b[1] then
			local span = math.max(b[1] - a[1], 1e-6)
			local f = (t - a[1]) / span
			return at(a):Lerp(at(b), f)
		end
	end
	return at(stops[#stops])
end

local function smoothstep(edge0: number, edge1: number, x: number): number
	local t = math.clamp((x - edge0) / math.max(edge1 - edge0, 1e-6), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Star colour before a gradient: white-hot core cooling to the preset colour.
local function StarColourAt(layer: Layer, fraction: number, child: Crossette?): Color3
	if child ~= nil and not child.InheritColour then
		return child.Colour
	end
	if layer.ColourStops ~= nil then
		return SampleColour(layer.ColourStops, layer.Colour, fraction)
	end
	if child ~= nil and not child.InheritColour then
		return child.Colour
	end
	local hot = Colour(1, 0.96, 0.78)
	return hot:Lerp(layer.Colour, smoothstep(0, 0.36, fraction))
end

-- --- night field -----------------------------------------------------------------

Lighting.ClockTime = 21.5
Lighting.GeographicLatitude = 30
Lighting.Brightness = 1.1
Lighting.Ambient = Colour(0.10, 0.12, 0.18)
Lighting.OutdoorAmbient = Colour(0.16, 0.20, 0.30)

local sky = Instance.new("SkyboxCompute")
sky.Name = "NightSky"
sky.Seed = 23
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Colour(0.015, 0.02, 0.045)
sky.HorizonColor = Colour(0.06, 0.085, 0.14)
sky.GroundColor = Colour(0.01, 0.015, 0.025)
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "NightHaze"
atmosphere.Density = 0.15
atmosphere.Haze = 0.5
atmosphere.Parent = Lighting

local function Block(name: string, size: Vector3, at: CFrame, colour: Color3, mesh: string?): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh or "engine.Cube"
	part.Anchored = true
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.CastShadow = false
	part.Parent = workspace
	return part
end

-- The grass of NightGround.gdshader, as flat patches of two dark greens.
Block("Ground", Vector3.new(700, 1, 700), CFrame.new(0, -0.5, 0), Colour(0.045, 0.07, 0.045))
local PATCHES = Random.new(7)
for index = 1, 26 do
	local patch = Block(
		"GroundPatch",
		Vector3.new(PATCHES:NextNumber(18, 55), 0.04, PATCHES:NextNumber(18, 55)),
		CFrame.new(PATCHES:NextNumber(-260, 260), 0.02, PATCHES:NextNumber(-260, 260)) * CFrame.Angles(0, PATCHES:NextNumber(0, 3), 0),
		if index % 3 == 0 then Colour(0.065, 0.06, 0.045) else Colour(0.055, 0.08, 0.05)
	)
	patch.CanCollide = false
end

-- Low dark ridges at the horizon, standing in the shader sky's silhouettes.
for index = 1, 9 do
	local angle = (index - 1) / 9 * math.pi * 2 + 0.4
	local hill = Block(
		"Ridge",
		Vector3.new(280, PATCHES:NextNumber(10, 20), 60),
		CFrame.new(math.cos(angle) * 340, -6, math.sin(angle) * 340) * CFrame.Angles(0, -angle, 0),
		Colour(0.045, 0.06, 0.09),
		"engine.Sphere"
	)
	hill.CanCollide = false
end

-- The mortar rack: one invisible host the arrows move, three tubes on it.
local rack = Instance.new("Part")
rack.Name = "Rack"
rack.Anchored = true
rack.CanCollide = false
rack.CanQuery = false
rack.CastShadow = false
rack.Transparency = 1
rack.Size = Vector3.new(1, 1, 1)
rack.CFrame = CFrame.new(0, 0, 0)
rack.Parent = workspace

local TUBE_OFFSETS = { -9, 0, 9 }
for index, offset in TUBE_OFFSETS do
	local tube = Instance.new("MeshPart")
	tube.Name = "Mortar" .. index
	tube.MeshId = "engine.Cylinder"
	tube.Anchored = true
	tube.Size = Vector3.new(1.4, 2.2, 1.4)
	tube.CFrame = CFrame.new(offset, 1.1, 0)
	tube.Color = Colour(0.16, 0.17, 0.19)
	tube.Parent = rack
	local lip = Instance.new("MeshPart")
	lip.Name = "MortarLip"
	lip.MeshId = "engine.Cylinder"
	lip.Anchored = true
	lip.Size = Vector3.new(1.7, 0.3, 0.3)
	lip.CFrame = CFrame.new(offset, 2.3, 0)
	lip.Color = Colour(0.3, 0.24, 0.16)
	lip.Parent = rack
end

-- --- sprites ---------------------------------------------------------------------
--
-- Soft core and lumpy smoke, drawn into EditableImages once (the Effects
-- puff pattern). Baked Image Composer versions are plan step 2.

local function Puff(name: string, side: number, texel: (number, number) -> number): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} size was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local at = (y * side + x) * 4
			buffer.fill(pixels, at, 255, 3)
			local alpha = texel((x + 0.5) / side * 2 - 1, (y + 0.5) / side * 2 - 1)
			buffer.writeu8(pixels, at + 3, math.floor(math.clamp(alpha, 0, 1) * 255))
		end
	end
	assert(image:FromBuffer(pixels), `{name} pixels were refused`)
	return image.ContentId
end

local GLOW_TEX = Puff("FireworkGlow", 48, function(u, v)
	local r = math.sqrt(u * u + v * v)
	local core = math.clamp(1 - r / 0.28, 0, 1)
	local fall = math.clamp(1 - r, 0, 1)
	return math.max(core, fall ^ 2.6 * 0.85)
end)
local SMOKE_TEX = Puff("FireworkSmoke", 64, function(u, v)
	local lumps = 0.16 * math.noise(u * 2.3 + 7, v * 2.3, 1) + 0.1 * math.noise(u * 5, v * 5 + 3, 2)
	return math.clamp(1 - math.sqrt(u * u + v * v) * 1.08 + lumps, 0, 1) ^ 1.3 * 0.8
end)

-- --- pools -------------------------------------------------------------------------

local poolFolder = Instance.new("Folder")
poolFolder.Name = "FireworksPool"
poolFolder.Parent = workspace

type Rec = {
	Part: MeshPart,
	Sparks: ParticleEmitter?,
	Smoke: ParticleEmitter?,
}

local freeRecs: { Rec } = {}

local function NewRec(): Rec
	local part = Instance.new("MeshPart")
	part.Name = "Star"
	part.MeshId = "engine.Cube"
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CastShadow = false
	part.CFrame = CFrame.new(0, -500, 0)
	part.Size = Vector3.new(0.3, 0.3, 0.9)
	part.Visible = false
	part.Parent = poolFolder
	return { Part = part }
end

local function TakeRec(): Rec
	local rec = table.remove(freeRecs) or NewRec()
	rec.Part.Visible = true
	return rec
end


local function ReleaseRec(rec: Rec)
	if rec.Sparks ~= nil then
		rec.Sparks.Enabled = false
	end
	if rec.Smoke ~= nil then
		rec.Smoke.Enabled = false
	end
	rec.Part.Visible = false
	rec.Part.CFrame = CFrame.new(0, -500, 0)
	table.insert(freeRecs, rec)
end

local function Keys(stops: { { number } }): NumberSequence
	local points = {}
	for _, stop in stops do
		table.insert(points, NumberSequenceKeypoint.new(stop[1], stop[2]))
	end
	return NumberSequence.new(points)
end

local function SampledKeys(sample: (number) -> number, count: number): NumberSequence
	local points = {}
	for index = 0, count do
		local t = index / count
		table.insert(points, NumberSequenceKeypoint.new(t, sample(t)))
	end
	return NumberSequence.new(points)
end

local function ColourKeys(stops: ColourStops?, colour: Color3): ColorSequence
	if stops == nil then
		return ColorSequence.new(colour)
	end
	local points = {}
	for _, stop in stops do
		table.insert(points, ColorSequenceKeypoint.new(stop[1], Colour(stop[2], stop[3], stop[4])))
	end
	return ColorSequence.new(points)
end

-- Trails for one star record. Sparks are additive streaks of light; smoke is
-- lit cards with depth fade, growing and thinning over life, following the
-- source formulas.
local function ConfigureTrails(rec: Rec, spark: SparkCfg, smoke: SmokeCfg, smokeLight: number)
	if rec.Sparks == nil then
		local emitter = Instance.new("ParticleEmitter")
		emitter.Name = "Sparks"
		emitter.Texture = GLOW_TEX
		emitter.Orientation = Enum.ParticleOrientation.VelocityParallel
		emitter.Parent = rec.Part
		rec.Sparks = emitter
	end
	local sparks = rec.Sparks :: ParticleEmitter
	sparks.Rate = spark.Rate
	sparks.Enabled = spark.Rate > 0
	sparks.Lifetime = NumberRange.new(spark.LifeMin, spark.LifeMax)
	sparks.Speed = NumberRange.new(0, math.max(spark.Wander, 0.01))
	sparks.SpreadAngle = Vector2.new(180, 180)
	sparks.Acceleration = Vector3.new(0, -spark.Gravity, 0)
	sparks.Drag = 0
	sparks.VelocityInheritance = spark.InheritMotion
	sparks.Shape = Enum.ParticleEmitterShape.Sphere
	sparks.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	sparks.ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward
	-- Shrink over life, with the envelope as the per-particle size jitter.
	local sparkSize = spark.Size * 1.4
	sparks.Size = NumberSequence.new({
		NumberSequenceKeypoint.new(0, sparkSize, sparkSize * spark.SizeJitter),
		NumberSequenceKeypoint.new(1, sparkSize * 0.55, sparkSize * spark.SizeJitter * 0.55),
	})
	sparks.Transparency = SampledKeys(function(f)
		return 1 - 0.92 * (1 - f) ^ 1.6
	end, 6)
	sparks.Color = ColourKeys(spark.ColourStops, spark.Colour)
	sparks.Additive = true
	sparks.LightEmission = 1
	sparks.Brightness = math.clamp(math.max(spark.Brightness, 1.4), 0.05, 12)
	sparks.SoftParticles = true

	if rec.Smoke == nil then
		local emitter = Instance.new("ParticleEmitter")
		emitter.Name = "Smoke"
		emitter.Texture = SMOKE_TEX
		emitter.Parent = rec.Part
		rec.Smoke = emitter
	end
	local smokeEmitter = rec.Smoke :: ParticleEmitter
	smokeEmitter.Rate = smoke.Rate
	smokeEmitter.Enabled = smoke.Rate > 0 and smoke.Opacity > 0
	smokeEmitter.Lifetime = NumberRange.new(smoke.Life, smoke.Life)
	local driftSpeed = smoke.Drift.Magnitude + smoke.Wander
	smokeEmitter.Speed = NumberRange.new(0.05, math.max(driftSpeed, 0.06))
	smokeEmitter.SpreadAngle = Vector2.new(180, 180)
	smokeEmitter.Shape = Enum.ParticleEmitterShape.Sphere
	smokeEmitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	smokeEmitter.ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward
	-- A steady drift is a velocity, not an acceleration; early drag-free
	-- flight plus a light pull lands puffs near the source paths.
	smokeEmitter.Acceleration = smoke.Drift * 0.6 + Vector3.new(0, 0.1, 0)
	smokeEmitter.Drag = 0.4
	smokeEmitter.VelocityInheritance = smoke.InheritMotion
	smokeEmitter.Size = SampledKeys(function(f)
		return math.min(smoke.Size * 1.5 * (0.52 + smoke.Growth * f), 3.2)
	end, 6)
	smokeEmitter.Transparency = SampledKeys(function(f)
		-- Fade-in is in seconds in the source; convert through life fraction.
		local ageSeconds = f * smoke.Life
		local secondsFade = if smoke.FadeIn > 0 then smoothstep(0, smoke.FadeIn, ageSeconds) else 1
		return 1 - math.max(smoke.Opacity, 0.18) * secondsFade * (1 - f) ^ smoke.FadePower
	end, 8)
	smokeEmitter.Color = ColourKeys(smoke.ColourStops, smoke.Colour)
	smokeEmitter.Additive = false
	smokeEmitter.LightEmission = 0
	smokeEmitter.Brightness = 1
	smokeEmitter.LightInfluence = math.clamp(smokeLight, 0, 1)
	smokeEmitter.DepthFade = 1.5
	smokeEmitter.Rotation = NumberRange.new(0, 360)
	smokeEmitter.RotSpeed = NumberRange.new(-20, 20)
end

-- Shells: the climbing body, with its ascent trails when the preset asks.
local shellPool: { { Part: MeshPart, Sparks: ParticleEmitter, Smoke: ParticleEmitter } } = {}

local function NewShell(): { Part: MeshPart, Sparks: ParticleEmitter, Smoke: ParticleEmitter }
	local part = Instance.new("MeshPart")
	part.Name = "Shell"
	part.MeshId = "engine.Sphere"
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CastShadow = false
	part.Visible = false
	part.CFrame = CFrame.new(0, -500, 0)
	part.Parent = poolFolder
	local sparks = Instance.new("ParticleEmitter")
	sparks.Name = "AscentSparks"
	sparks.Texture = GLOW_TEX
	sparks.Additive = true
	sparks.LightEmission = 1
	sparks.Enabled = false
	sparks.Parent = part
	local smoke = Instance.new("ParticleEmitter")
	smoke.Name = "AscentSmoke"
	smoke.Texture = SMOKE_TEX
	smoke.Enabled = false
	smoke.DepthFade = 1.5
	smoke.Parent = part
	part.EmissiveTint = Colour(0.42, 0.33, 0.25)
	return { Part = part, Sparks = sparks, Smoke = smoke }
end

local function TakeShell(): { Part: MeshPart, Sparks: ParticleEmitter, Smoke: ParticleEmitter }
	local shell = table.remove(shellPool) or NewShell()
	shell.Part.Visible = true
	return shell
end


local function ReleaseShell(shell: { Part: MeshPart, Sparks: ParticleEmitter, Smoke: ParticleEmitter })
	shell.Sparks.Enabled = false
	shell.Smoke.Enabled = false
	shell.Part.Visible = false
	shell.Part.CFrame = CFrame.new(0, -500, 0)
	table.insert(shellPool, shell)
end

-- Burst lights: eight pooled PointLights handed to sampled stars.
local lightPool: { PointLight } = {}
for _ = 1, 8 do
	local light = Instance.new("PointLight")
	light.Name = "StarLight"
	light.Enabled = false
	light.Parent = poolFolder
	table.insert(lightPool, light)
end

local function TakeLight(): PointLight
	local light = table.remove(lightPool)
	assert(light ~= nil, "fireworks: star light pool empty")
	return light :: PointLight
end

local function ReleaseLight(light: PointLight)
	light.Enabled = false
	light.Parent = poolFolder
	table.insert(lightPool, light)
end

-- Sound hosts: boom and tail share a part at the burst; pops carry their own.
local function SoundHost(name: string): (Part, Sound)
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CastShadow = false
	part.Transparency = 1
	part.Size = Vector3.new(0.2, 0.2, 0.2)
	part.CFrame = CFrame.new(0, -500, 0)
	part.Parent = poolFolder
	local sound = Instance.new("Sound")
	sound.Name = name .. "Sound"
	sound.Looped = false
	sound.Parent = part
	return part, sound
end

local boomPart, boomSound = SoundHost("Boom")
local tailPart, tailSound = SoundHost("Tail")
local popParts: { Part } = {}
local popSounds: { Sound } = {}
for _ = 1, 2 do
	local part, sound = SoundHost("SplitPop")
	table.insert(popParts, part)
	table.insert(popSounds, sound)
end
local popIndex = 1
local lastPopAt = -1

local function DbToVolume(db: number): number
	return math.clamp(10 ^ (db / 20), 0.02, 3)
end

local function PlayAt(sound: Sound, host: Part, at: Vector3, id: string, db: number, pitch: number, range: number)
	host.CFrame = CFrame.new(at)
	sound.SoundId = id
	sound.Volume = DbToVolume(db)
	sound.PlaybackSpeed = pitch
	-- Godot's AudioRange is its unit size; demo distances are longer, so the
	-- inaudible-at-the-camera range is scaled up to hear the field at all.
	sound.RollOffMaxDistance = math.max(range * 4, 40)
	sound:Stop()
	sound:Play()
end

-- Ground flash and puffs, pooled and decayed by the Heartbeat.
type Flash = { Host: Part, Light: PointLight, Puffs: { MeshPart }, Age: number, Life: number, Strength: number, PuffLife: number, Opacity: number, PuffSize: number }
local flashes: { Flash } = {}
local flashPool: { { Host: Part, Light: PointLight, Puffs: { MeshPart } } } = {}

local function NewFlash(): { Host: Part, Light: PointLight, Puffs: { MeshPart } }
	local host = Instance.new("Part")
	host.Name = "GroundFlashHost"
	host.Anchored = true
	host.CanCollide = false
	host.CanQuery = false
	host.CastShadow = false
	host.Transparency = 1
	host.Size = Vector3.new(0.2, 0.2, 0.2)
	host.CFrame = CFrame.new(0, -500, 0)
	host.Parent = poolFolder
	local light = Instance.new("PointLight")
	light.Name = "GroundFlash"
	light.Color = Colour(1, 0.69, 0.31)
	light.Range = 14
	light.Enabled = false
	light.Parent = host
	local puffs: { MeshPart } = {}
	for _ = 1, 3 do
		local puff = Instance.new("MeshPart")
		puff.Name = "GroundPuff"
		puff.MeshId = "engine.Sphere"
		puff.Anchored = true
		puff.CanCollide = false
		puff.CanQuery = false
		puff.CastShadow = false
		puff.Color = Colour(0.34, 0.32, 0.30)
		puff.Transparency = 1
		puff.Visible = false
		puff.Parent = poolFolder
		table.insert(puffs, puff)
	end
	return { Host = host, Light = light, Puffs = puffs }
end

local function TakeFlash(): { Host: Part, Light: PointLight, Puffs: { MeshPart } }
	return table.remove(flashPool) or NewFlash()
end


local PUFF_OFFSETS = { Vector3.new(-0.87, 0, 0.22), Vector3.new(0.64, 0, -0.54), Vector3.new(0.24, 0, 0.72) }

local function StartFlash(at: Vector3, cfg: LaunchCfg)
	if cfg.Flash <= 0 and (cfg.PuffLife <= 0 or cfg.PuffOpacity <= 0) then
		return
	end
	local flash = TakeFlash()
	flash.Host.CFrame = CFrame.new(at + Vector3.new(0, 0.8, 0))
	flash.Light.Enabled = cfg.Flash > 0
	flash.Light.Range = 14
	flash.Light.Brightness = cfg.Flash * 30
	for index, puff in flash.Puffs do
		puff.Visible = cfg.PuffLife > 0 and cfg.PuffOpacity > 0
		puff.CFrame = CFrame.new(at + PUFF_OFFSETS[index] + Vector3.new(0, 0.4, 0))
		puff.Transparency = 1
	end
	table.insert(flashes, {
		Host = flash.Host,
		Light = flash.Light,
		Puffs = flash.Puffs,
		Age = 0,
		Life = 0.22,
		Strength = cfg.Flash,
		PuffLife = cfg.PuffLife,
		Opacity = cfg.PuffOpacity,
		PuffSize = cfg.PuffSize,
	})
end

-- --- ballistics, the source formulas ------------------------------------------

local EPSILON = 1e-5

local function PositionAt(velocity: Vector3, t: number, gravity: number, drag: number): Vector3
	local g = Vector3.new(0, -gravity, 0)
	if drag < EPSILON then
		return velocity * t + g * (0.5 * t * t)
	end
	local k = (1 - math.exp(-drag * t)) / drag
	return velocity * k + g * ((t - k) / drag)
end

local function VelocityAt(velocity: Vector3, t: number, gravity: number, drag: number): Vector3
	local g = Vector3.new(0, -gravity, 0)
	if drag < EPSILON then
		return velocity + g * t
	end
	local decay = math.exp(-drag * t)
	return velocity * decay + g * ((1 - decay) / drag)
end

-- --- shots --------------------------------------------------------------------------

type Star = {
	Rec: Rec,
	Origin: Vector3,
	Vel: Vector3,
	Age: number,
	Life: number,
	Gravity: number,
	Drag: number,
	Size: number,
	FadeStart: number,
	Brightness: number,
	Glow: number,
	ChildOf: Crossette?,
	Layer: Layer,
	SplitAt: number?,
	ChildVels: { Vector3 }?,
	ChildLife: number,
	ChildSize: number,
	Light: PointLight?,
	LightEnergy: number?,
	Alive: boolean,
}

type Shot = {
	Preset: Preset,
	Origin: Vector3,
	Age: number,
	BurstAt: number,
	Bursted: boolean,
	Shell: { Part: MeshPart, Sparks: ParticleEmitter, Smoke: ParticleEmitter },
	Vel: Vector3,
	Accel: Vector3,
	Drag: number,
	MovingUntil: number,
	WobblePhase: number,
	WobbleStrength: number,
	Stars: { Star },
	TailAt: number?,
	Tailed: boolean,
	ShellDone: boolean,
	Rng: Random,
}

local shots: { Shot } = {}
local shotCounter = 0
local burstCount = 0
local selectedPreset = 1
local tubeIndex = 1
local clock = 0
local nextAutoAt = 0.45
local showIndex = 0
local rackOffset = Vector3.zero

local GOLDEN_ANGLE = 2.39996322972865

local function RandomOrientation(rng: Random): CFrame
	local axis = Vector3.new(rng:NextNumber(-1, 1), rng:NextNumber(-1, 1), rng:NextNumber(-1, 1))
	if axis.Magnitude < 0.01 then
		axis = Vector3.new(1, 0, 0)
	end
	return CFrame.fromAxisAngle(axis.Unit, rng:NextNumber(0, math.pi * 2))
end

local function SmokeForChild(layer: Layer, cross: Crossette): SmokeCfg
	return {
		Rate = cross.SmokeRate,
		Life = 2.2,
		Size = 0.58,
		Growth = 1.45,
		Opacity = 0.18,
		Colour = Colour(0.45, 0.48, 0.55),
		FadeIn = 0.14,
		FadePower = 1.35,
		Drift = Vector3.new(0.24, 0.25, 0),
		Wander = 0.24,
		InheritMotion = 0,
	}
end

local function SparkForChild(layer: Layer, cross: Crossette): SparkCfg
	return {
		Rate = cross.SparkRate,
		LifeMin = 0.3 * 0.8,
		LifeMax = 0.3 * 1.2,
		Size = 0.08,
		SizeJitter = 0.2,
		Colour = Colour(1, 0.72, 0.42),
		Brightness = 1,
		InheritMotion = 0.1,
		Wander = 0.65,
		HSpread = 1,
		VSpread = 1,
		Gravity = 3.2,
	}
end

local function SpawnLayer(shot: Shot, layer: Layer, origin: Vector3, orientation: CFrame)
	local rng = shot.Rng
	local count = math.max(layer.Count, 1)
	if layer.OppositePairs and count % 2 == 1 then
		count += 1
	end
	local cross = layer.Crossette :: Crossette?
	local pairedVel = Vector3.zero
	local pairedLife = 0
	for index = 1, count do
		local vel: Vector3
		local life: number
		if layer.OppositePairs and index % 2 == 0 then
			vel = -pairedVel
			life = pairedLife
		else
			local y = 1 - (index - 0.5) * 2 / count
			local ring = math.sqrt(math.max(0, 1 - y * y))
			local angle = (index - 1) * GOLDEN_ANGLE + rng:NextNumber(-layer.AngleJitter, layer.AngleJitter)
			local direction: Vector3
			if layer.OppositePairs then
				local k = math.floor((index - 1) * 0.5)
				local yy = (k + 0.5) / (count * 0.5)
				local rr = math.sqrt(math.max(0, 1 - yy * yy))
				local aa = k * GOLDEN_ANGLE
				direction = Vector3.new(math.cos(aa) * rr, yy * layer.VerticalSpread, math.sin(aa) * rr)
			else
				direction = Vector3.new(math.cos(angle) * ring, y * layer.VerticalSpread, math.sin(angle) * ring)
			end
			local speed = rng:NextNumber(layer.SpeedMin, layer.SpeedMax)
			vel = direction * speed
			life = rng:NextNumber(layer.LifeMin, layer.LifeMax)
			pairedVel = vel
			pairedLife = life
		end
		if shot.Preset.RandomOrientation then
			vel = orientation:VectorToWorldSpace(vel)
		end
		local rec = TakeRec()
		ConfigureTrails(rec, layer.Spark, layer.Smoke, 1)
		local star: Star = {
			Rec = rec,
			Origin = origin,
			Vel = vel,
			Age = 0,
			Life = life,
			Gravity = layer.Gravity,
			Drag = layer.Drag,
			Size = layer.Size,
			FadeStart = layer.FadeStart,
			Brightness = layer.Brightness,
			Glow = layer.Glow,
			Layer = layer,
			ChildLife = 0,
			ChildSize = 0,
			Alive = true,
		}
		if cross ~= nil then
			local splitOffset = rng:NextNumber(-cross.TimingVar, cross.TimingVar)
			local fraction = math.clamp(cross.SplitTime + splitOffset, 0.1, 0.95)
			local splitAt = life * fraction
			star.SplitAt = splitAt
			star.ChildLife = rng:NextNumber(cross.ChildLifeMin, cross.ChildLifeMax)
			star.ChildSize = layer.Size * (1 - 0.36 * fraction) * cross.ChildSize
			-- Arms in the plane across the initial flight, drifted by a share
			-- of the velocity at the split, as _add_crossette does.
			local forward = vel.Unit
			local reference = if math.abs(forward.Y) > 0.98 then Vector3.new(1, 0, 0) else Vector3.new(0, 1, 0)
			local sideways = forward:Cross(reference).Unit
			local crossAxis = forward:Cross(sideways).Unit
			if cross.RandomPlanes then
				local rot = RandomOrientation(rng)
				sideways = rot:VectorToWorldSpace(sideways)
				crossAxis = rot:VectorToWorldSpace(crossAxis)
			end
			local drift = VelocityAt(vel, splitAt, layer.Gravity, layer.Drag) * cross.InheritMotion
			local base = cross.ChildSpeedMin
			local speedSpan = math.max(cross.ChildSpeedMax - cross.ChildSpeedMin, 0)
			local vels: { Vector3 } = {}
			for arm = 1, cross.Arms do
				local speedNow = if speedSpan > 0 then base + rng:NextNumber(0, speedSpan) else base
				local scale = if base > EPSILON then speedNow / base else 1
				local armVel: Vector3
				if cross.Arms == 4 then
					local axes = { sideways, crossAxis, -sideways, -crossAxis }
					armVel = axes[arm] * cross.ChildSpeedMin
				else
					local a = (arm - 1) / cross.Arms * math.pi * 2
					armVel = sideways * (math.cos(a) * cross.ChildSpeedMin) + crossAxis * (math.sin(a) * cross.ChildSpeedMin)
				end
				table.insert(vels, drift + armVel * scale)
			end
			star.ChildVels = vels
		end
		table.insert(shot.Stars, star)
	end
end

local function Burst(shot: Shot)
	shot.Bursted = true
	local preset = shot.Preset
	if preset.Comet then
		ReleaseShell(shot.Shell)
		shot.ShellDone = true
		return
	end
	local origin = shot.Shell.Part.Position
	ReleaseShell(shot.Shell)
	shot.ShellDone = true
	local rng = shot.Rng
	local orientation = if preset.RandomOrientation then RandomOrientation(rng) else CFrame.new()
	SpawnLayer(shot, preset.Layer, origin, orientation)
	for _, extra in preset.Extras do
		SpawnLayer(shot, extra, origin, orientation)
	end
	-- Eight sampled stars carry the burst light.
	local total = #shot.Stars
	if preset.LightEnergy > 0 and total > 0 then
		local step = math.max(math.floor((total + 7) / 8), 1)
		local perLight = preset.LightEnergy / math.min(8, math.ceil(total / step))
		local lightNumber = 1
		for index = 1, total, step do
			if lightNumber > 8 then
				break
			end
			local star = shot.Stars[index]
			local light = TakeLight()
			light.Parent = star.Rec.Part
			light.Range = preset.LightRange
			light.Enabled = true
			star.Light = light
			star.LightEnergy = perLight
			lightNumber += 1
		end
	end
	burstCount += 1
	print(`fireworks: burst {preset.Name} stars={total}`)
	PlayAt(boomSound, boomPart, origin, "demoassets/Fireworks/audio/burst.wav", preset.BoomDb, preset.Pitch, preset.AudioRange)
	shot.TailAt = shot.Age + preset.TailDelay
end

local function LaunchShell(presetIndex: number)
	if #shots >= 4 then
		return
	end
	local preset = PRESETS[presetIndex]
	local cfg = preset.Launch
	shotCounter += 1
	local rng = Random.new(719 + shotCounter * 7919)
	local tube = TUBE_OFFSETS[tubeIndex]
	tubeIndex = tubeIndex % #TUBE_OFFSETS + 1
	local origin = rackOffset + Vector3.new(tube, 2.4, 0)
	local shell = TakeShell()
	shell.Part.Size = Vector3.new(cfg.ShellSize, cfg.ShellSize, cfg.ShellSize) * if preset.Comet then 2.2 else 1.6
	shell.Part.EmissiveStrength = if preset.Comet then 6 else 0.4
	shell.Part.EmissiveTint = if preset.Comet then Colour(1, 0.8, 0.45) else Colour(0.42, 0.33, 0.25)
	-- Ascent trails.
	local sparks = shell.Sparks
	sparks.Rate = if cfg.AscentSparks then cfg.AscentSparkRate else 0
	sparks.Enabled = cfg.AscentSparks
	sparks.Lifetime = NumberRange.new(cfg.AscentSparkLifeMin, cfg.AscentSparkLifeMax)
	sparks.Speed = NumberRange.new(0.2, 0.9)
	sparks.SpreadAngle = Vector2.new(180, 180)
	sparks.Shape = Enum.ParticleEmitterShape.Sphere
	sparks.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	sparks.ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward
	sparks.Acceleration = Vector3.new(0, -0.6, 0)
	sparks.Size = Keys({ { 0, cfg.AscentSparkSize }, { 1, cfg.AscentSparkSize * 0.52 } })
	sparks.Transparency = SampledKeys(function(f)
		return 1 - (1 - f) ^ 1.45
	end, 6)
	sparks.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Colour(1, 0.81, 0.38)),
		ColorSequenceKeypoint.new(1, Colour(1, 0.28, 0.08)),
	})
	sparks.Brightness = 4
	local smoke = shell.Smoke
	smoke.Rate = if cfg.AscentSmoke then cfg.AscentSmokeRate else 0
	smoke.Enabled = cfg.AscentSmoke
	smoke.Lifetime = NumberRange.new(cfg.AscentSmokeLife, cfg.AscentSmokeLife)
	smoke.Speed = NumberRange.new(0.1, 0.6)
	smoke.SpreadAngle = Vector2.new(180, 180)
	smoke.Shape = Enum.ParticleEmitterShape.Sphere
	smoke.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	smoke.ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward
	smoke.Acceleration = Vector3.new(0.1, 0.2, 0)
	smoke.Size = Keys({ { 0, cfg.AscentSmokeSize * 0.6 }, { 1, cfg.AscentSmokeSize * 1.7 } })
	smoke.Transparency = SampledKeys(function(f)
		return 1 - cfg.AscentSmokeOpacity * smoothstep(0, 0.15, f) * (1 - f) ^ 1.45
	end, 6)
	smoke.Color = ColorSequence.new(Colour(0.48, 0.46, 0.43))
	smoke.LightInfluence = 1
	-- Flight path (ShellFlightPath): direction from tilt and heading,
	-- speed and gravity scaled by VISUAL_SCALE 4.
	local tilt = math.rad(cfg.Tilt)
	local heading = math.rad(cfg.Heading)
	local horizontal = Vector3.new(math.sin(heading), 0, -math.cos(heading))
	local direction = Vector3.new(0, 1, 0) * math.cos(tilt) + horizontal * math.sin(tilt)
	local speed = cfg.Speed * (1 + rng:NextNumber(-1, 1) * 0)
	local vel = direction * speed * 4
	local accel = Vector3.new(0, -cfg.Gravity * 4, 0)
	local function motionAt(t: number): Vector3
		if cfg.Drag < 0.001 then
			return vel * t + accel * (0.5 * t * t)
		end
		local travel = (1 - math.exp(-cfg.Drag * t)) / cfg.Drag
		return vel * travel + accel * ((t - travel) / cfg.Drag)
	end
	local movingUntil = cfg.TimeToBurst
	if motionAt(cfg.TimeToBurst).Y < 0 then
		local above, below = 0.0, cfg.TimeToBurst
		for _ = 1, 24 do
			local mid = (above + below) * 0.5
			if motionAt(mid).Y >= 0 then
				above = mid
			else
				below = mid
			end
		end
		movingUntil = above
	end
	StartFlash(origin + Vector3.new(0, -1.8, 0), cfg)
	local shot: Shot = {
		Preset = preset,
		Origin = origin,
		Age = 0,
		BurstAt = cfg.TimeToBurst,
		Bursted = false,
		Shell = shell,
		Vel = vel,
		Accel = accel,
		Drag = cfg.Drag,
		MovingUntil = movingUntil,
		WobblePhase = rng:NextNumber(-math.pi, math.pi) * 0.45,
		WobbleStrength = cfg.Wobble * (1 + rng:NextNumber(-0.45, 0.45) * 0.45),
		Stars = {},
		Tailed = false,
		ShellDone = false,
		Rng = rng,
	}
	table.insert(shots, shot)
	print(`fireworks: launch {preset.Name}`)
	workspace:SetAttribute("FireworksPreset", preset.Name)
end

local function FlightPoint(shot: Shot, t: number): Vector3
	local clamped = math.clamp(t, 0, shot.MovingUntil)
	local point: Vector3
	if shot.Drag < 0.001 then
		point = shot.Vel * clamped + shot.Accel * (0.5 * clamped * clamped)
	else
		local travel = (1 - math.exp(-shot.Drag * clamped)) / shot.Drag
		point = shot.Vel * travel + shot.Accel * ((clamped - travel) / shot.Drag)
	end
	if shot.WobbleStrength > 0 then
		local fraction = math.clamp(t / math.max(shot.BurstAt, 0.01), 0, 1)
		local angle = fraction * math.pi * 2 * 1.4 + shot.WobblePhase
		local amplitude = shot.WobbleStrength * smoothstep(0, 0.32, fraction)
		point += Vector3.new(math.sin(angle), 0, 0.64 * math.cos(angle)) * amplitude
	end
	return shot.Origin + point
end

local function KillStar(star: Star)
	star.Alive = false
	if star.Light ~= nil then
		ReleaseLight(star.Light)
		star.Light = nil
	end
	ReleaseRec(star.Rec)
end

local function SplitStar(shot: Shot, star: Star, at: Vector3)
	local cross = star.Layer.Crossette :: Crossette
	if shot.Preset.SplitPop and shot.Age - lastPopAt >= 0.085 then
		lastPopAt = shot.Age
		popIndex = popIndex % #popParts + 1
		local sound = popSounds[popIndex]
		sound.SoundId = "demoassets/Fireworks/audio/split-pop.wav"
		sound.Volume = DbToVolume(shot.Preset.SplitDb)
			sound.RollOffMaxDistance = math.max(shot.Preset.AudioRange * 4, 40)
		popParts[popIndex].CFrame = CFrame.new(at)
		sound:Stop()
		sound:Play()
	end
	local sparkCfg = SparkForChild(star.Layer, cross)
	local smokeCfg = SmokeForChild(star.Layer, cross)
	sparkCfg.Colour = if cross.InheritColour then star.Layer.Spark.Colour else cross.Colour
	for _, vel in star.ChildVels or {} do
		local rec = TakeRec()
		ConfigureTrails(rec, sparkCfg, smokeCfg, 1)
		local child: Star = {
			Rec = rec,
			Origin = at,
			Vel = vel,
			Age = 0,
			Life = star.ChildLife,
			Gravity = if cross.Gravity ~= nil then cross.Gravity :: number else star.Gravity,
			Drag = if cross.Drag ~= nil then cross.Drag :: number else star.Drag,
			Size = star.ChildSize,
			FadeStart = if cross.FadeStart ~= nil then cross.FadeStart :: number else star.FadeStart,
			Brightness = if cross.Brightness ~= nil then cross.Brightness :: number else star.Brightness,
			Glow = if cross.Glow ~= nil then cross.Glow :: number else star.Glow,
			Layer = star.Layer,
			ChildOf = cross,
			ChildLife = 0,
			ChildSize = 0,
			Alive = true,
		}
		table.insert(shot.Stars, child)
	end
end

local function UpdateStar(shot: Shot, star: Star, delta: number): boolean
	star.Age += delta
	local fraction = math.clamp(star.Age / math.max(star.Life, 0.01), 0, 1)
	local splitNow = star.SplitAt ~= nil and star.Age >= (star.SplitAt :: number)
	if star.Age >= star.Life or splitNow then
		if splitNow and star.ChildOf == nil then
			local at = star.Origin + PositionAt(star.Vel, star.Age, star.Gravity, star.Drag)
			local light = star.Light
			local rec = star.Rec
			-- Split first (children borrow the pool), then retire the parent.
			star.Light = nil
			SplitStar(shot, star, at)
			if light ~= nil then
				ReleaseLight(light)
			end
			ReleaseRec(rec)
			star.Alive = false
			return true
		end
		KillStar(star)
		return true
	end
	local pos = star.Origin + PositionAt(star.Vel, star.Age, star.Gravity, star.Drag)
	local velNow = VelocityAt(star.Vel, star.Age, star.Gravity, star.Drag)
	local fade = 1 - smoothstep(star.FadeStart, 1, fraction)
	local brightStops = if star.ChildOf ~= nil then nil else star.Layer.BrightnessStops
	local sizeStops = if star.ChildOf ~= nil then nil else star.Layer.SizeStops
	local brightCurve = SampleCurve(brightStops, 1, fraction)
	local sizeCurve = SampleCurve(sizeStops, 1, fraction)
	-- Star diameters are doubled from the preset: at field distances the
	-- authored sizes are subpixel, and a streak must still read as a star.
	local diameter = star.Size * 2.1 * (1 - 0.36 * fraction) * math.clamp(sizeCurve, 0, 4)
	local colour = StarColourAt(star.Layer, fraction, star.ChildOf)
	local part = star.Rec.Part
	part.Transparency = 1 - fade
	part.EmissiveTint = colour
	part.EmissiveStrength = math.clamp(star.Brightness * brightCurve * (0.35 + 0.65 * fade) * (if star.Glow > 0 then 1 + star.Glow * 0.2 else 1), 0, 4.5)
	part.Color = colour
	local speedNow = velNow.Magnitude
	local frame: CFrame
	if speedNow > 0.05 then
		frame = CFrame.lookAt(pos, pos + velNow)
	else
		frame = CFrame.new(pos)
	end
	local thick = math.clamp(diameter, 0.05, 0.3)
	local length = math.clamp(math.max(diameter * (3 + math.min(speedNow * 0.02, 1.6)), thick * 3), thick, 3.2)
	part.Size = Vector3.new(thick, thick, length)
	part.CFrame = frame
	if star.Light ~= nil then
		star.Light.Color = colour
		star.Light.Brightness = math.max((star.LightEnergy or 1) * fade * brightCurve * 6, 0)
	end
	return false
end

local function EndShot(index: number)
	local shot = shots[index]
	if not shot.ShellDone then
		ReleaseShell(shot.Shell)
	end
	for _, star in shot.Stars do
		if star.Alive then
			KillStar(star)
		end
	end
	table.remove(shots, index)
end

-- --- control remote -------------------------------------------------------------------

local remote = ReplicatedStorage:FindFirstChild("FireworksControl") :: RemoteEvent?
if remote == nil then
	remote = Instance.new("RemoteEvent")
	remote.Name = "FireworksControl"
	remote.Parent = ReplicatedStorage
end

local function ClearAll()
	for index = #shots, 1, -1 do
		EndShot(index)
	end
	boomSound:Stop()
	tailSound:Stop()
	for _, sound in popSounds do
		sound:Stop()
	end
	lastPopAt = -1
	workspace:SetAttribute("FireworksShots", 0)
end

(remote :: RemoteEvent).OnServerEvent:Connect(function(_sender: Player?, payload: any)
	if typeof(payload) ~= "string" then
		return
	end
	local text = payload :: string
	if text == "Launch" then
		LaunchShell(selectedPreset)
	elseif text == "Clear" then
		ClearAll()
	elseif string.sub(text, 1, 6) == "Preset" then
		local number = tonumber(string.sub(text, 7))
		if number ~= nil and PRESETS[number] ~= nil then
			selectedPreset = math.floor(number)
			workspace:SetAttribute("FireworksPreset", PRESETS[selectedPreset].Name)
		end
	elseif string.sub(text, 1, 5) == "Move=" then
		local xText, zText = string.match(string.sub(text, 6), "^(-?[%d.]+),(-?[%d.]+)$")
		local dx, dz = tonumber(xText or ""), tonumber(zText or "")
		if dx ~= nil and dz ~= nil then
			rackOffset = Vector3.new(
				math.clamp(rackOffset.X + (dx :: number), -70, 70),
				0,
				math.clamp(rackOffset.Z + (dz :: number), -70, 70)
			)
			rack.CFrame = CFrame.new(rackOffset)
		end
	end
end)

-- --- camera anchor for server-only runs ----------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local demoCamera = if starterPlayerScripts ~= nil then starterPlayerScripts:FindFirstChild("DemoCamera") else nil
if demoCamera ~= nil then
	demoCamera:SetAttribute("Name", "NightFieldCamera")
	demoCamera:SetAttribute("FieldOfView", 55)
	demoCamera:SetAttribute("FarPlaneZ", 2000)
	demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(24, 10, 72), Vector3.new(0, 36, 0)))
end

-- --- the show ---------------------------------------------------------------------------

local lastPublishedStars = -1
local lastPublishedShots = -1
local lastPublishedBursts = -1

RunService.Heartbeat:Connect(function(rawDelta: number)
	local delta = math.min(rawDelta, 0.1)
	clock += delta

	if clock >= nextAutoAt then
		nextAutoAt = clock + 7
		if #shots < 2 then
			showIndex = showIndex % #ORDER_FOR_SHOW + 1
			LaunchShell(ORDER_FOR_SHOW[showIndex])
		end
	end

	for index = #flashes, 1, -1 do
		local flash = flashes[index]
		flash.Age += delta
		local flashAge = flash.Age / math.max(flash.Life, 0.01)
		if flashAge >= 1 and flash.Age >= math.max(flash.PuffLife, flash.Life) then
			flash.Light.Enabled = false
			flash.Host.CFrame = CFrame.new(0, -500, 0)
			for _, puff in flash.Puffs do
				puff.Visible = false
			end
			table.insert(flashPool, { Host = flash.Host, Light = flash.Light, Puffs = flash.Puffs })
			table.remove(flashes, index)
		else
			if flashAge < 1 then
				flash.Light.Brightness = flash.Strength * 30 * (1 - flashAge) ^ 2
			else
				flash.Light.Brightness = 0
			end
			local puffAge = flash.Age / math.max(flash.PuffLife, 0.01)
			if puffAge < 1 then
				local expansion = 1 - (1 - puffAge) ^ 2.2
				local opacity = flash.Opacity * smoothstep(0, 0.1, flash.Age) * (1 - puffAge) ^ 1.25
				for puffIndex, puff in flash.Puffs do
					local size = flash.PuffSize * (0.48 + 0.97 * expansion + (puffIndex - 1) * 0.1 * expansion)
					puff.Size = Vector3.new(size, size * 0.7, size)
					puff.Transparency = 1 - math.clamp(opacity, 0, 1)
				end
			end
		end
	end

	for shotIndex = #shots, 1, -1 do
		local shot = shots[shotIndex]
		shot.Age += delta
		if not shot.Bursted then
			local pos = FlightPoint(shot, shot.Age)
			shot.Shell.Part.CFrame = CFrame.new(pos)
			if shot.Age >= shot.BurstAt then
				Burst(shot)
			end
		else
			local anyAlive = false
			for starIndex = #shot.Stars, 1, -1 do
				local star = shot.Stars[starIndex]
				if star.Alive then
					UpdateStar(shot, star, delta)
				end
				if star.Alive then
					anyAlive = true
				end
			end
			if shot.TailAt ~= nil and not shot.Tailed and shot.Age >= (shot.TailAt :: number) then
				shot.Tailed = true
				local origin = shot.Stars[1] ~= nil and shot.Stars[1].Origin or Vector3.zero
				PlayAt(tailSound, tailPart, origin, "demoassets/Fireworks/audio/tail.wav", shot.Preset.TailDb, shot.Preset.Pitch, shot.Preset.AudioRange)
			end
			if not anyAlive then
				EndShot(shotIndex)
			end
		end
	end

	local aliveStars = 0
	for _, shot in shots do
		for _, star in shot.Stars do
			if star.Alive then
				aliveStars += 1
			end
		end
	end
	if aliveStars ~= lastPublishedStars then
		lastPublishedStars = aliveStars
		workspace:SetAttribute("FireworksStars", aliveStars)
	end
	if #shots ~= lastPublishedShots then
		lastPublishedShots = #shots
		workspace:SetAttribute("FireworksShots", #shots)
	end
	if burstCount ~= lastPublishedBursts then
		lastPublishedBursts = burstCount
		workspace:SetAttribute("FireworksBursts", burstCount)
	end
end)

workspace:SetAttribute("FireworksPreset", PRESETS[selectedPreset].Name)
workspace:SetAttribute("FireworksShots", 0)
workspace:SetAttribute("FireworksStars", 0)
workspace:SetAttribute("FireworksBursts", 0)
print("fireworks: night field ready")
