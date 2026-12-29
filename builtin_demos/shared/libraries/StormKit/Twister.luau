--!strict
-- One tornado: its wind, which a `WeatherVortex` works out, and everything one sees of it. The funnel,
-- the skirt of dust, the rain and the rubbish in the air all read that one vortex, so what is seen and
-- what pushes are the same storm.
local Twister = {}

export type Size = {
	Name: string,
	-- The strongest wind in it, in metres a second.
	Wind: number,
	Core: number,
	Reach: number,
	Top: number,
	Energy: number,
	Inflow: number,
	Updraft: number,
	Debris: number,
	Tightness: number,
	-- Metres a second it travels at.
	Pace: number,
}

-- The enhanced Fujita scale, with its winds, and two that no scale has.
Twister.Sizes = {
	{ Name = "EF0", Wind = 34, Core = 16, Reach = 190, Top = 330, Energy = 0.5, Inflow = 12, Updraft = 22, Debris = 0.2, Tightness = 1.5, Pace = 6 },
	{ Name = "EF1", Wind = 45, Core = 20, Reach = 220, Top = 350, Energy = 0.6, Inflow = 17, Updraft = 32, Debris = 0.3, Tightness = 1.7, Pace = 7 },
	{ Name = "EF2", Wind = 56, Core = 25, Reach = 260, Top = 380, Energy = 0.7, Inflow = 23, Updraft = 44, Debris = 0.45, Tightness = 1.95, Pace = 8 },
	{ Name = "EF3", Wind = 68, Core = 32, Reach = 310, Top = 420, Energy = 0.8, Inflow = 30, Updraft = 56, Debris = 0.62, Tightness = 2.2, Pace = 9 },
	{ Name = "EF4", Wind = 82, Core = 42, Reach = 380, Top = 460, Energy = 0.9, Inflow = 38, Updraft = 70, Debris = 0.8, Tightness = 2.5, Pace = 10 },
	{ Name = "EF5", Wind = 100, Core = 58, Reach = 520, Top = 520, Energy = 1, Inflow = 48, Updraft = 86, Debris = 0.95, Tightness = 2.8, Pace = 11 },
	{ Name = "Monster", Wind = 134, Core = 100, Reach = 800, Top = 620, Energy = 1, Inflow = 64, Updraft = 112, Debris = 1, Tightness = 3, Pace = 12 },
	{ Name = "Rope", Wind = 62, Core = 7, Reach = 150, Top = 420, Energy = 0.75, Inflow = 18, Updraft = 48, Debris = 0.35, Tightness = 2.6, Pace = 9 },
} :: { Size }

export type Storm = {
	Vortex: WeatherVortex,
	Size: Size,
	Funnel: Volume,
	Dust: Volume,
	-- The cloud that hangs down over it.
	Wall: Volume,
	Specks: GpuParticleField,
	Rubbish: PhysicalParticleField,
	-- How much of itself it shows and blows with, 0 to 1.
	Life: number,
}

function Twister.SizeNamed(name: string): Size?
	for _, size in Twister.Sizes do
		if size.Name == name then
			return size
		end
	end
	return nil
end

local function spin(storm: Storm)
	local size, life = storm.Size, storm.Life
	local vortex = storm.Vortex
	-- A growing storm reaches the ground late and a dying one is thin.
	local wide = math.max(3, size.Core * (0.35 + 0.65 * life))
	vortex.CoreRadiusMetres = wide
	vortex.InfluenceRadiusMetres = size.Reach
	vortex.TopHeightMetres = size.Top
	vortex.Energy = size.Energy * life
	vortex.TangentialMetresPerSecond = size.Wind * (0.4 + 0.6 * life)
	vortex.InflowMetresPerSecond = size.Inflow * life
	vortex.UpdraftMetresPerSecond = size.Updraft * life
	vortex.DowndraftMetresPerSecond = size.Updraft * 0.5 * life
	vortex.OutflowMetresPerSecond = size.Inflow * 0.8 * life
	vortex.TurbulenceMetresPerSecond = size.Wind * 0.18 * life
	vortex.PressureDropHectopascals = size.Wind * 1.1 * life
	vortex.DebrisDensity = size.Debris * life
	vortex.Tightness = size.Tightness
	storm.Funnel.Position = Vector3.new(0, size.Top * 0.55, 0)
	storm.Funnel.Bounds = Vector3.new(wide * 5, size.Top * 0.6, wide * 5)
	storm.Dust.Position = Vector3.new(0, size.Top * 0.1, 0)
	storm.Dust.Bounds = Vector3.new(wide * 7, size.Top * 0.14, wide * 7)
	storm.Wall.Bounds = Vector3.new(90 + wide * 3.2, 46, 90 + wide * 3.2)
	storm.Wall.Density = 0.05 * math.min(1, life * 2)
	storm.Specks.Enabled = life > 0.45
	storm.Specks.Bounds = Vector3.new(size.Reach, size.Top, size.Reach)
	-- Rubbish is torn up where the wind is fastest. In the very middle the air is still.
	storm.Rubbish.Position = Vector3.new(wide, 3, 0)
	storm.Rubbish.Bounds = Vector3.new(wide * 0.9, 2, wide * 1.5)
	storm.Rubbish.Rate = 170 * size.Debris * life
end

-- Lets a tornado down out of `weather` over `at`.
function Twister.New(weather: WeatherCompute, size: Size, at: Vector3): Storm
	local vortex = Instance.new("WeatherVortex")
	vortex.Name = "Tornado"
	vortex.Humidity = 0.9
	vortex.GroundFriction = 0.26
	vortex.UpperWindMetresPerSecond = Vector3.new(12, 0, -4)
	vortex.OriginMetres = at
	vortex.TranslationMetresPerSecond = Vector3.zero
	vortex.Parent = weather

	local funnel = Instance.new("Volume")
	funnel.Name = "Funnel"
	funnel.Source = vortex
	funnel.SourceChannel = Enum.VolumeChannel.Condensate
	funnel.Color = Color3.fromRGB(26, 28, 29)
	funnel.Density = 0.2
	funnel.Extinction = 1
	funnel.NoiseScale = 0.05
	funnel.NoiseStrength = 0.6
	funnel.Steps = 56
	funnel.ShadowSteps = 6
	funnel.Seed = 401
	funnel.Parent = workspace

	local dust = Instance.new("Volume")
	dust.Name = "Dust skirt"
	dust.Source = vortex
	dust.SourceChannel = Enum.VolumeChannel.Debris
	dust.Color = Color3.fromRGB(112, 90, 66)
	dust.Density = 0.13
	dust.Extinction = 1
	dust.NoiseScale = 0.07
	dust.NoiseStrength = 0.8
	dust.Steps = 32
	dust.ShadowSteps = 4
	dust.Seed = 173
	dust.Parent = workspace

	local wall = Instance.new("Volume")
	wall.Name = "Wall cloud"
	wall.Shape = Enum.VolumeShape.Ellipsoid
	wall.Color = Color3.fromRGB(34, 37, 38)
	wall.Density = 0.05
	wall.Extinction = 1
	wall.Falloff = 0.7
	wall.NoiseScale = 0.012
	wall.NoiseStrength = 0.8
	wall.Steps = 32
	wall.ShadowSteps = 4
	wall.Seed = 88
	wall.Parent = workspace

	local specks = Instance.new("GpuParticleField")
	specks.Name = "Specks"
	specks.Source = vortex
	specks.Layers = 7
	specks.RequestedCount = 262144
	specks:SetLayer(0, Color3.new(0.42, 0.45, 0.46), 0.16, 0.014, Vector3.zero)
	specks:SetLayer(1, Color3.new(0.1, 0.09, 0.08), 0.4, 0.035, Vector3.zero)
	specks:SetLayer(2, Color3.new(0.12, 0.09, 0.06), 0.85, 0.09, Vector3.zero)
	specks.VelocityResponse = 1
	specks.Seed = 1234
	specks.Parent = workspace

	local rubbish = Instance.new("PhysicalParticleField")
	rubbish.Name = "Rubbish"
	rubbish.Source = vortex
	rubbish.SourceChannel = Enum.ParticleChannel.Debris
	rubbish.WindResponse = 1.2
	rubbish.Color = Color3.fromRGB(66, 48, 31)
	rubbish.Velocity = Vector3.new(0, 9, 0)
	rubbish.Jitter = 6
	rubbish.Lifetime = 9
	rubbish.Radius = 0.13
	rubbish.Restitution = 0.3
	rubbish.MaxParticles = 1024
	rubbish.MaxEventsPerStep = 0
	rubbish.Seed = 7717
	rubbish.Parent = workspace

	local storm: Storm = { Vortex = vortex, Size = size, Funnel = funnel, Dust = dust, Wall = wall, Specks = specks, Rubbish = rubbish, Life = 1 }
	spin(storm)
	return storm
end

-- Makes it another size where it is.
function Twister.Resize(storm: Storm, size: Size)
	storm.Size = size
	spin(storm)
end

-- How far it has grown, 0 to 1.
function Twister.SetLife(storm: Storm, life: number)
	storm.Life = math.clamp(life, 0, 1)
	spin(storm)
end

-- Where its foot is, or nil before the weather has ticked.
function Twister.Foot(storm: Storm): Vector3?
	local now = storm.Vortex:SampleVortex(Vector3.zero)
	return if now ~= nil then Vector3.new(now.CentreMetres.X, 0, now.CentreMetres.Z) else nil
end

-- Keeps the cloud over the foot. It hangs at `base` metres.
function Twister.Follow(storm: Storm, foot: Vector3, base: number)
	storm.Wall.Position = Vector3.new(foot.X, base + 14, foot.Z)
end

-- Travels on from where it is, at `velocity`. Its foot is a function of the weather's clock since
-- `OriginSeconds`, which is its birth too, so the origin moves and the birth stays.
function Twister.Steer(storm: Storm, velocity: Vector3)
	local vortex = storm.Vortex
	local now = vortex:SampleVortex(Vector3.zero)
	if now ~= nil then
		vortex.OriginMetres = now.CentreMetres - velocity * (now.ElapsedSeconds - vortex.OriginSeconds)
	end
	vortex.TranslationMetresPerSecond = velocity
end

function Twister.Remove(storm: Storm)
	for _, piece in { storm.Vortex, storm.Funnel, storm.Dust, storm.Wall, storm.Specks, storm.Rubbish } :: { Instance } do
		piece:Destroy()
	end
end

return Twister
