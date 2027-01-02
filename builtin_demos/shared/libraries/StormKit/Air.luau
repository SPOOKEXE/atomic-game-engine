--!strict
-- The air of the storm demos: clouds, wind, rain, snow, hail, fog and light. One `WeatherCompute` works
-- all of it out, and what one sees, hears and is pushed by reads that. A weather is a row of numbers, and
-- the air goes over to a new one smoothly, so a storm arrives and does not switch on.
local Lighting = game:GetService("Lighting")
local Country = require(script.Parent.Country)
local Skin = require(script.Parent.Skin)

local Air = {}

-- What one weather is made of. Every number may be blended with that of another.
export type Look = {
	-- Share of the sky under cloud, how thick the cloud is, and how dark, 0 to 1.
	Cover: number,
	Thick: number,
	Dark: number,
	-- Millimetres of water an hour, the share of it that is snow, and how much hail there is.
	Rain: number,
	Snow: number,
	Hail: number,
	-- Bolts a minute that strike the ground near by, and how much the cloud flickers, 0 to 1.
	Strikes: number,
	Flicker: number,
	-- Metres a second, and how much of it comes and goes.
	Wind: number,
	Gust: number,
	-- Metres one can see, before rain and snow take their part.
	Sight: number,
	-- Dust in the air, 0 to 1.
	Dust: number,
	Degrees: number,
	-- A green cast, as under a cloud full of hail.
	Green: number,
	-- How far out the cloud goes, in metres, and how much of the open sky shines in under its edge.
	Reach: number,
	Rim: number,
}

local FAIR: Look = {
	Cover = 0.3, Thick = 0.2, Dark = 0, Rain = 0, Snow = 0, Hail = 0, Strikes = 0, Flicker = 0,
	Wind = 4, Gust = 0.3, Sight = 9000, Dust = 0, Degrees = 21, Green = 0, Reach = 12288, Rim = 0,
}

local function look(change: { [string]: number }): Look
	local made: { [string]: number } = table.clone(FAIR :: any)
	for key, value in change do
		assert(made[key] ~= nil, `a weather has no {key}`)
		made[key] = value
	end
	return made :: any
end

Air.Looks = {
	Clear = look({ Cover = 0.04, Thick = 0.05, Wind = 2 }),
	["Fair cumulus"] = look({ Cover = 0.42, Thick = 0.3 }),
	["Broken cloud"] = look({ Cover = 0.62, Thick = 0.5, Dark = 0.12, Wind = 6, Degrees = 18 }),
	Overcast = look({ Cover = 0.9, Thick = 0.6, Dark = 0.35, Wind = 6, Sight = 4200, Degrees = 13 }),
	Fog = look({ Cover = 0.8, Thick = 0.4, Dark = 0.2, Wind = 0.8, Gust = 0.1, Sight = 85, Degrees = 8 }),

	Drizzle = look({ Cover = 0.92, Thick = 0.6, Dark = 0.4, Rain = 3, Wind = 4, Sight = 1500, Degrees = 12 }),
	Rain = look({ Cover = 0.95, Thick = 0.75, Dark = 0.55, Rain = 18, Wind = 8, Sight = 1700, Degrees = 12 }),
	Downpour = look({ Cover = 1, Thick = 0.95, Dark = 0.75, Rain = 90, Wind = 11, Gust = 0.4, Sight = 700, Degrees = 14 }),

	Breeze = look({ Cover = 0.35, Thick = 0.25, Wind = 11, Gust = 0.4, Degrees = 18 }),
	Gale = look({ Cover = 0.72, Thick = 0.5, Dark = 0.3, Wind = 25, Gust = 0.45, Sight = 5000, Degrees = 12 }),
	Hurricane = look({ Cover = 1, Thick = 0.95, Dark = 0.72, Rain = 70, Wind = 47, Gust = 0.4, Sight = 420, Degrees = 24 }),
	["Dust storm"] = look({ Cover = 0.3, Thick = 0.3, Dark = 0.2, Wind = 24, Gust = 0.35, Sight = 95, Dust = 1, Degrees = 33 }),

	Snow = look({ Cover = 0.95, Thick = 0.6, Dark = 0.15, Rain = 9, Snow = 1, Wind = 3, Sight = 700, Degrees = -3 }),
	Blizzard = look({ Cover = 1, Thick = 0.8, Dark = 0.35, Rain = 34, Snow = 1, Wind = 21, Gust = 0.45, Sight = 110, Degrees = -11 }),

	Thunderstorm = look({
		Cover = 0.97, Thick = 0.95, Dark = 0.85, Rain = 42, Strikes = 11, Flicker = 0.7, Wind = 13, Gust = 0.6,
		Sight = 1900, Degrees = 19, Green = 0.15,
	}),
	["Dry lightning"] = look({ Cover = 0.85, Thick = 0.8, Dark = 0.75, Strikes = 16, Flicker = 0.8, Wind = 9, Gust = 0.6, Sight = 6000, Degrees = 27 }),
	["Hail storm"] = look({
		Cover = 0.98, Thick = 1, Dark = 0.8, Rain = 30, Hail = 1, Strikes = 5, Flicker = 0.6, Wind = 12, Gust = 0.6,
		Sight = 1500, Degrees = 13, Green = 0.7,
	}),
	["Shelf cloud"] = look({ Cover = 0.9, Thick = 1, Dark = 0.95, Strikes = 3, Flicker = 0.7, Wind = 7, Gust = 0.3, Sight = 5200, Degrees = 25, Green = 0.35 }),
	["Squall line"] = look({
		Cover = 1, Thick = 1, Dark = 0.85, Rain = 110, Strikes = 9, Flicker = 0.8, Wind = 31, Gust = 0.45,
		Sight = 420, Degrees = 16,
	}),
	Supercell = look({
		Cover = 0.9, Thick = 1, Dark = 0.72, Rain = 9, Hail = 0.12, Strikes = 7, Flicker = 0.9, Wind = 12, Gust = 0.4,
		Sight = 5200, Degrees = 22, Green = 0.45, Reach = 1700, Rim = 0.9,
	}),
} :: { [string]: Look }

-- The base of the storm cloud. A tornado has to reach it, so no weather moves it.
Air.BASE = 340

-- Seconds between two settings of the engine's own weather. It blends between them.
local TICK = 0.125
-- Seconds between two paintings of the sky, each of which makes a new picture of it.
local PAINT = 0.4

local now: Look = table.clone(FAIR)
local from: Look = table.clone(FAIR)
local to: Look = table.clone(FAIR)
local since, span = 1, 1
local hour, heading = 14.5, math.rad(18)
local clock, ticked, painted = 0, 0, 0
-- How wet the ground is and how deep it lies in snow, 0 to 1.
local wet, snow = 0, 0

local weather: WeatherCompute
local clouds: CloudCompute
local sky: SkyboxCompute
local haze: FogEffect
local drops: GpuParticleField
local hail: PhysicalParticleField

Air.Now = now
-- The wind over the town at this moment, with its gusts.
Air.Wind = Vector3.zero
Air.OnSnow = nil :: ((lies: boolean) -> ())?
local buried = false

local function mix(a: number, b: number, share: number): number
	return a + (b - a) * share
end

local function smooth(low: number, high: number, value: number): number
	local t = math.clamp((value - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Makes the sky and its weather. `start` is the weather it begins with.
function Air.Make(start: Look, clockTime: number): WeatherCompute
	now, from, to = table.clone(start), table.clone(start), table.clone(start)
	Air.Now = now
	hour = clockTime

	weather = Instance.new("WeatherCompute")
	weather.Name = "Weather"
	weather.LayerName = "storm"
	weather.Seed = 957
	weather.Domain = Enum.WeatherDomain.Horizon
	weather.HorizonDistanceMetres = start.Reach
	weather.CellSizeMetres = 64
	weather.BaseHeightMetres = Air.BASE
	weather.ThicknessMetres = 1024
	weather.ExtentMetres = Vector3.new(4096, 2048, 4096)
	weather.FeatureCells = 24
	weather.TemperatureVariationCelsius = 5
	weather.FrontContrast = 0.4
	weather.Parent = Lighting

	clouds = Instance.new("CloudCompute")
	clouds.Name = "Clouds"
	clouds.Source = weather
	clouds.Shader = Enum.CloudComputeShader.Storm
	clouds.Steps = 32
	clouds.ShadowStrength = 0.75
	clouds.ShadowDistanceMetres = 3000
	clouds.ShadowCascades = 2
	clouds.Parent = Lighting

	sky = Instance.new("SkyboxCompute")
	sky.Name = "Sky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.SunSize = 0.002
	sky.Parent = Lighting

	haze = Instance.new("FogEffect")
	haze.Name = "Haze"
	haze.Start = 0
	haze.Enabled = true
	haze.Parent = Lighting

	drops = Instance.new("GpuParticleField")
	drops.Name = "Rain and snow"
	drops.Source = weather
	drops:SetLayer(0, Color3.new(0.66, 0.74, 0.84), 0.45, 0.028, Vector3.zero)
	drops:SetLayer(1, Color3.new(1, 1, 1), 0.85, 0.1, Vector3.zero)
	drops:SetLayer(2, Color3.new(0.92, 0.96, 1), 0.9, 0.06, Vector3.zero)
	drops.Parent = workspace
	-- What is under a roof has to be known as far out as flakes fall, and those drift far aside.
	workspace.RainExposureExtent = 128

	-- Stones that bounce off what they hit and lie on the ground for a while.
	hail = Instance.new("PhysicalParticleField")
	hail.Name = "Hail"
	hail.Bounds = Vector3.new(60, 6, 60)
	hail.Velocity = Vector3.new(0, -26, 0)
	hail.Color = Color3.fromRGB(226, 236, 246)
	hail.Radius = 0.075
	hail.Restitution = 0.34
	hail.Lifetime = 9
	hail.MaxParticles = 4096
	hail.Response = Enum.ParticleResponse.Bounce
	hail.Enabled = false
	hail.Parent = workspace
	return weather
end

-- Goes over to another weather in `seconds`.
function Air.Turn(next: Look, seconds: number)
	from, to = table.clone(now), table.clone(next)
	since, span = 0, math.max(seconds, 0.01)
end

-- Changes one number of the weather at once, as a slider does.
function Air.Set(key: string, value: number)
	(now :: any)[key] = value;
	(from :: any)[key] = value;
	(to :: any)[key] = value
end

function Air.SetHour(value: number)
	hour = value % 24
end

function Air.Hour(): number
	return hour
end

-- The way the wind blows, in degrees from +X towards +Z.
function Air.SetHeading(degrees: number)
	heading = math.rad(degrees)
end

-- Dries the ground and takes the snow away at once.
function Air.Dry()
	wet, snow = 0, 0
end

-- How light the day is, 0 to 1.
function Air.Daylight(): number
	return smooth(-0.14, 0.32, -math.cos(hour / 12 * math.pi))
end

local function blend(a: Color3, b: Color3, share: number): Color3
	return a:Lerp(b, math.clamp(share, 0, 1))
end

-- The sky takes light and not colour as a screen has it. This is the light that shows as `colour`.
local function shown(colour: Color3): Color3
	return Color3.new(0.72 * colour.R ^ 2.2, 0.72 * colour.G ^ 2.2, 0.72 * colour.B ^ 2.2)
end

local NIGHT = { Zenith = Color3.fromRGB(8, 12, 26), Horizon = Color3.fromRGB(20, 28, 48) }
local DAY = { Zenith = Color3.fromRGB(92, 136, 190), Horizon = Color3.fromRGB(186, 206, 222) }
local DUSK = { Zenith = Color3.fromRGB(98, 104, 146), Horizon = Color3.fromRGB(232, 170, 118) }

-- Sky, clouds, light and haze for the weather and the hour.
local function paint()
	local day = Air.Daylight()
	local height = -math.cos(hour / 12 * math.pi)
	local dusk = math.exp(-((height - 0.02) / 0.16) ^ 2)
	local closed = smooth(0.55, 0.95, now.Cover)
	local gloom = closed * now.Dark
	local grey = blend(Color3.fromRGB(150, 158, 166), Color3.fromRGB(52, 58, 62), now.Dark)
	grey = blend(grey, blend(Color3.fromRGB(112, 138, 116), Color3.fromRGB(56, 74, 60), now.Dark), now.Green * 0.7)
	grey = blend(grey, Color3.fromRGB(178, 184, 192), now.Snow * 0.6)
	local zenith = blend(blend(NIGHT.Zenith, DAY.Zenith, day), DUSK.Zenith, dusk * 0.7)
	local horizon = blend(blend(NIGHT.Horizon, DAY.Horizon, day), DUSK.Horizon, dusk * 0.85)
	local dim = 0.05 + 0.95 * day
	local lid = Color3.new(grey.R * dim, grey.G * dim, grey.B * dim)
	local open = horizon
	-- Under a closed sky a strip of light is left at its rim, lower when the sun is.
	zenith = blend(zenith, lid, closed)
	horizon = blend(horizon, blend(lid, horizon, 0.18 + 0.34 * now.Flicker), closed)
	local dust = blend(Color3.fromRGB(16, 11, 7), Color3.fromRGB(172, 140, 100), day)
	zenith, horizon = blend(zenith, dust, now.Dust * 0.75), blend(horizon, dust, now.Dust)
	-- In fog, dust or a snowstorm there is no sky to see.
	local falling = 1 / math.max(now.Sight, 10) + now.Rain * (0.000004 + 0.00006 * now.Snow)
	local veil = smooth(1 / 700, 1 / 160, falling)
	local murk = blend(lid, horizon, 0.3 + 0.7 * now.Dust)
	zenith, horizon = blend(zenith, murk, veil), blend(horizon, murk, math.max(veil, closed * 0.8 * (1 - now.Flicker)))
	horizon = blend(horizon, open, now.Rim * (1 - veil) * (1 - now.Dust))
	sky.ZenithColor = shown(zenith)
	sky.HorizonColor = shown(horizon)
	sky.GroundColor = shown(Color3.new(horizon.R * 0.6, horizon.G * 0.6, horizon.B * 0.58))

	local white = blend(Color3.new(1, 1, 1), Color3.fromRGB(94, 100, 104), now.Dark)
	white = blend(white, Color3.fromRGB(88, 108, 90), now.Green * 0.55)
	clouds.Color = blend(blend(white, dust, now.Dust * 0.7), Color3.new(1, 1, 1), veil * 0.4)
	clouds.Cover = math.clamp(now.Cover * (1 - veil), 0.02, 0.98)
	clouds.Density = math.clamp(0.45 + now.Thick * 0.55, 0, 1)

	haze.Color = horizon
	haze.HazeDistance = 1 / falling

	Lighting.ClockTime = hour
	Lighting.Brightness = mix(0.35, 1.45, day) * mix(1, 0.3, closed) * mix(1, 0.55, gloom) * mix(1, 0.4, now.Dust)
	local soft = mix(0.14, 0.44, day) * mix(1, 0.8, gloom)
	local tint = blend(blend(horizon, zenith, 0.35), Color3.new(1, 1, 1), 0.35)
	local most = math.max(tint.R, tint.G, tint.B, 0.05)
	Lighting.OutdoorAmbient = Color3.new(tint.R / most * soft, tint.G / most * soft, tint.B / most * soft)
	Lighting.Ambient = Color3.new(tint.R / most * soft * 0.5, tint.G / most * soft * 0.5, tint.B / most * soft * 0.5)
end

local LAYERS = { Grass = Color3.new(0.6, 0.64, 0.5), Gravel = Color3.new(0.55, 0.52, 0.47), Soil = Color3.new(0.62, 0.55, 0.45), ["Far wood"] = Color3.new(0.34, 0.4, 0.28) }
local shownWet, shownSnow = -1, -1

-- The ground takes in rain and dries again, and snow lies on it until it melts.
local function soak(delta: number)
	local rain, flakes = now.Rain * (1 - now.Snow), now.Rain * now.Snow
	wet += delta * (if rain > 0.3 then 0.012 * math.sqrt(rain) else -0.012 * (1 + Air.Wind.Magnitude * 0.08))
	-- One minute of a snowfall stands for a night of it.
	snow += delta * (if flakes > 0.3 then 0.006 * math.sqrt(flakes) else -0.004 * math.max(now.Degrees, 0) - rain * 0.004)
	wet, snow = math.clamp(wet, 0, 1), math.clamp(snow, 0, 1)
	Skin.SetWeather(wet, snow, math.clamp(rain / 30, 0, 1), 1 - Air.Lit())
	if math.abs(wet - shownWet) + math.abs(snow - shownSnow) > 0.02 then
		shownWet, shownSnow = wet, snow
		for name, dry in LAYERS do
			local damp = 1 - 0.42 * wet
			Country.Layers[name].Color = blend(Color3.new(dry.R * damp, dry.G * damp, dry.B * damp), Color3.new(2.6, 2.75, 3), smooth(0.05, 0.75, snow))
		end
		-- The snow line comes down over the hills until it is far below the town.
		Country.Layers.Snow.MinimumHeight = if snow < 0.04 then Country.NO_SNOW else mix(110, -110, smooth(0.04, 0.7, snow))
	end
	local lies = if buried then snow > 0.3 else snow > 0.45
	if lies ~= buried then
		buried = lies
		if Air.OnSnow ~= nil then
			Air.OnSnow(lies)
		end
	end
end

-- How much light there is under the cloud, 0 to 1. Lamps come on when it is low.
function Air.Lit(): number
	return smooth(0.2, 0.42, Air.Daylight() * (1 - 0.62 * now.Dark * smooth(0.55, 0.95, now.Cover)) * (1 - 0.4 * now.Dust))
end

-- One step of the air. `near` is where hail falls: over whoever is there to be hit.
function Air.Step(delta: number, near: Vector3?)
	clock += delta
	if since < span then
		since += delta
		local share = smooth(0, 1, since / span)
		for key, value in from :: any do
			(now :: any)[key] = mix(value, (to :: any)[key], share)
		end
	end
	-- Gusts: slow swells with short bursts on them.
	local swell = math.noise(clock * 0.11, 3.7, 1.3) + 0.6 * math.noise(clock * 0.43, 9.1, 4.4)
	local veer = heading + 0.35 * math.noise(clock * 0.05, 5.5, 2.2)
	local speed = math.max(0, now.Wind * (1 + now.Gust * 1.3 * swell))
	Air.Wind = Vector3.new(math.cos(veer), 0, math.sin(veer)) * speed

	if clock - ticked >= TICK then
		local step = clock - ticked
		ticked = clock
		weather.WindMetresPerSecond = Air.Wind
		weather.TurbulenceMetresPerSecond = 0.5 + speed * 0.16
		weather.ShearMetresPerSecond = 1 + now.Thick * 9
		weather.LiftMetresPerSecond = 0.3 + now.Thick * 4.5
		weather.Coverage = math.clamp(now.Cover ^ 0.6, 0.01, 1)
		weather.CondensateScale = mix(0.0015, 0.006, now.Thick)
		weather.VapourMixingRatio = mix(0.013, 0.021, now.Cover)
		weather.BaseTemperatureCelsius = now.Degrees
		weather.PrecipitationRate = now.Rain * 1.1
		weather.IceFraction = now.Snow
		weather.HailIntensity = now.Hail
		weather.StormIntensity = now.Flicker
		weather.LightningRate = now.Flicker * 1.2
		-- Another reach lays the cloud out anew, so it goes there in steps.
		if math.abs(now.Reach / weather.HorizonDistanceMetres - 1) > 0.12 or now.Reach == to.Reach then
			weather.HorizonDistanceMetres = now.Reach
		end
		soak(step)
		hail.Enabled = now.Hail > 0.03
		if hail.Enabled then
			local over = near or Vector3.zero
			hail.Position = Vector3.new(over.X, over.Y + 42, over.Z) - Air.Wind * 1.2
			hail.Velocity = Vector3.new(Air.Wind.X * 0.7, -26, Air.Wind.Z * 0.7)
			hail.Rate = 420 * now.Hail
		end
	end
	if clock - painted >= PAINT or painted == 0 then
		painted = clock
		paint()
	end
end

return Air
