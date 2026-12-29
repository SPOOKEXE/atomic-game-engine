--!strict
-- One tornado: its wind, which a `WeatherVortex` works out, and everything one sees of it. The funnel,
-- the skirt of dust, the rain and the rubbish in the air all read that one vortex, so what is seen and
-- what pushes are the same storm.
--
-- It comes and goes as a real one does. First the cloud sinks and turns, and the grass below begins to
-- whirl with nothing over it. Then a tip grows down out of the cloud, for the air condenses only as far
-- down as the falling pressure takes it, and small whirls run round under it before it has reached the
-- ground. An old one gets thin, leans and snakes, and at last the tip goes back up.
local Air = require(script.Parent.Air)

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

-- What it looks like, whatever its strength.
export type Shape = {
	Name: string,
	-- Shares of the core radius and of the pressure drop of its size.
	Wide: number,
	Drop: number,
	-- 1 for a trumpet and 0 for a pipe.
	Flare: number,
	-- Metres it snakes to the sides, and how far it leans as a share of the usual.
	Sway: number,
	Lean: number,
	-- Metres that dust goes up round it, and how thick the dust is as a share of that of its size.
	Shroud: number,
	Dust: number,
	-- Small whirls round its foot, and how much of them is left once it is grown up, 0 to 1.
	Whirls: number,
	Keeps: number,
}

-- The enhanced Fujita scale, with its winds, and one that no scale has.
Twister.Sizes = {
	{ Name = "EF0", Wind = 34, Core = 16, Reach = 190, Top = 330, Energy = 0.5, Inflow = 12, Updraft = 22, Debris = 0.2, Tightness = 1.5, Pace = 6 },
	{ Name = "EF1", Wind = 45, Core = 20, Reach = 220, Top = 350, Energy = 0.6, Inflow = 17, Updraft = 32, Debris = 0.3, Tightness = 1.7, Pace = 7 },
	{ Name = "EF2", Wind = 56, Core = 25, Reach = 260, Top = 380, Energy = 0.7, Inflow = 23, Updraft = 44, Debris = 0.45, Tightness = 1.95, Pace = 8 },
	{ Name = "EF3", Wind = 68, Core = 32, Reach = 310, Top = 420, Energy = 0.8, Inflow = 30, Updraft = 56, Debris = 0.62, Tightness = 2.2, Pace = 9 },
	{ Name = "EF4", Wind = 82, Core = 42, Reach = 380, Top = 460, Energy = 0.9, Inflow = 38, Updraft = 70, Debris = 0.8, Tightness = 2.5, Pace = 10 },
	{ Name = "EF5", Wind = 100, Core = 58, Reach = 520, Top = 520, Energy = 1, Inflow = 48, Updraft = 86, Debris = 0.95, Tightness = 2.8, Pace = 11 },
	{ Name = "Monster", Wind = 134, Core = 100, Reach = 800, Top = 620, Energy = 1, Inflow = 64, Updraft = 112, Debris = 1, Tightness = 3, Pace = 12 },
} :: { Size }

Twister.Shapes = {
	{ Name = "Cone", Wide = 1, Drop = 1, Flare = 1, Sway = 4, Lean = 1, Shroud = 26, Dust = 1, Whirls = 3, Keeps = 0.1 },
	{ Name = "Stovepipe", Wide = 0.85, Drop = 1.25, Flare = 0.1, Sway = 5, Lean = 0.7, Shroud = 34, Dust = 1.1, Whirls = 0, Keeps = 0 },
	{ Name = "Wedge", Wide = 1.9, Drop = 1.1, Flare = 0.75, Sway = 0, Lean = 0.4, Shroud = 60, Dust = 1.5, Whirls = 4, Keeps = 0.4 },
	{ Name = "Rope", Wide = 0.24, Drop = 1.2, Flare = 0.35, Sway = 16, Lean = 1, Shroud = 14, Dust = 0.6, Whirls = 0, Keeps = 0 },
	{ Name = "Snake", Wide = 0.42, Drop = 1.2, Flare = 0.5, Sway = 62, Lean = 2.2, Shroud = 24, Dust = 1, Whirls = 0, Keeps = 0 },
	{ Name = "Many whirls", Wide = 1.35, Drop = 0.62, Flare = 1, Sway = 4, Lean = 0.6, Shroud = 40, Dust = 1.3, Whirls = 5, Keeps = 1 },
} :: { Shape }

export type Storm = {
	Vortex: WeatherVortex,
	Size: Size,
	Shape: Shape,
	Funnel: FogVolume,
	Dust: FogVolume,
	-- The cloud that sinks and turns round the top of the funnel.
	Wall: FogVolume,
	Specks: GpuParticleField,
	Rubbish: PhysicalParticleField,
	-- How strong it is, 0 to 1 of its size, and how old: at 1 it is a thin rope.
	Life: number,
	Age: number,
	-- Where the top stands from over the foot.
	Lean: Vector3,
}

-- The height of the cloud that every tornado comes down from.
local BASE = Air.BASE
-- How far under that the wide `Wall` reaches, with the top of the funnel in it. Nothing is drawn over
-- `BASE`: the storm cloud is there.
local SUNK = 126
-- The pressure, in hectopascals, that takes a funnel all the way down from `BASE`, and the most metres that
-- the core of any is wide. One that is wider has the whole town in its dust and nobody sees it.
local TOUCHES, WIDEST = 58, 125

function Twister.SizeNamed(name: string): Size?
	for _, size in Twister.Sizes do
		if size.Name == name then
			return size
		end
	end
	return nil
end

function Twister.ShapeNamed(name: string): Shape?
	for _, shape in Twister.Shapes do
		if shape.Name == name then
			return shape
		end
	end
	return nil
end

local function mix(a: number, b: number, share: number): number
	return a + (b - a) * share
end

local function smooth(low: number, high: number, value: number): number
	local t = math.clamp((value - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Gives the vortex the numbers of its size and shape. They stay while it grows and only `Energy` moves, so the
-- wind, which goes by its root, is there before the pressure has fallen far enough to show a funnel.
local function build(storm: Storm)
	local size, shape, vortex = storm.Size, storm.Shape, storm.Vortex
	vortex.InfluenceRadiusMetres = size.Reach
	vortex.TopHeightMetres = BASE * 1.2
	vortex.CloudBaseMetres = BASE
	vortex.TangentialMetresPerSecond = size.Wind
	vortex.InflowMetresPerSecond = size.Inflow
	vortex.UpdraftMetresPerSecond = size.Updraft
	vortex.DowndraftMetresPerSecond = size.Updraft * 0.5
	vortex.OutflowMetresPerSecond = size.Inflow * 0.8
	vortex.TurbulenceMetresPerSecond = size.Wind * 0.15
	-- Even the weakest gets its funnel down to the ground, once it is grown.
	vortex.PressureDropHectopascals = math.max(size.Wind * 1.15, TOUCHES / size.Energy) * shape.Drop
	vortex.FunnelFlare = shape.Flare
	vortex.DebrisHeightMetres = shape.Shroud
	vortex.DebrisDensity = math.min(size.Debris * shape.Dust, 1)
	vortex.Tightness = size.Tightness
	vortex.SuctionVortices = shape.Whirls
end

-- Sets everything that goes by how strong and how old it is.
local function spin(storm: Storm)
	local size, shape, life, age, vortex = storm.Size, storm.Shape, storm.Life, storm.Age, storm.Vortex
	local wide = math.max(4, math.min(size.Core * shape.Wide, WIDEST) * (0.5 + 0.5 * life) * (1 - (1 - math.min(0.3 / shape.Wide, 1)) * age))
	vortex.CoreRadiusMetres = wide
	vortex.Energy = size.Energy * life
	vortex.SwayMetres = mix(shape.Sway, math.max(shape.Sway, 50), age)
	vortex.LeanMetres = storm.Lean * mix(shape.Lean, math.max(shape.Lean, 2.6), age)
	-- The whirls are strongest while the funnel is still on its way down.
	vortex.SuctionStrength = smooth(0.12, 0.4, life) * mix(1, shape.Keeps, smooth(0.65, 1, life)) * (1 - age)

	local lean, reach = vortex.LeanMetres, wide * 3 + vortex.SwayMetres
	local long, broad = (BASE - SUNK) / 2, size.Reach * 0.95
	storm.Funnel.Position = Vector3.new(lean.X / 2, long, lean.Z / 2)
	storm.Funnel.Bounds = Vector3.new(reach + math.abs(lean.X) / 2, long, reach + math.abs(lean.Z) / 2)
	storm.Wall.Position = Vector3.new(lean.X, BASE - SUNK / 2, lean.Z)
	storm.Wall.Bounds = Vector3.new(broad, SUNK / 2, broad)
	-- The dust leans with the funnel, and the box has to hold it as high as it goes. It fades to the sides
	-- of the box, so the box goes on under the ground, where nobody sees that. Dust round a wide funnel is
	-- as much thinner, or one would look through a mile of it and see no funnel.
	local dusty, thick = math.min(shape.Shroud * 3.4 + 10, BASE * 0.8), wide * 2.4 + 45
	storm.Dust.Position = Vector3.new(lean.X / 3, 0, lean.Z / 3)
	storm.Dust.Bounds = Vector3.new(thick + math.abs(lean.X) / 3, dusty, thick + math.abs(lean.Z) / 3)
	storm.Dust.Density = 0.2 * math.min(1, 30 / wide)
	storm.Specks.Enabled = life > 0.3
	storm.Specks.Bounds = Vector3.new(size.Reach, size.Top, size.Reach)
	-- Rubbish is torn up where the wind is fastest. In the very middle the air is still.
	storm.Rubbish.Position = Vector3.new(wide, 3, 0)
	storm.Rubbish.Bounds = Vector3.new(wide * 0.9, 2, wide * 1.5)
	storm.Rubbish.Rate = 170 * vortex.DebrisDensity * smooth(0.15, 0.8, life)
end

-- Lets a tornado down out of `weather` over `at`.
function Twister.New(weather: WeatherCompute, size: Size, shape: Shape, at: Vector3): Storm
	local vortex = Instance.new("WeatherVortex")
	vortex.Name = "Tornado"
	vortex.Humidity = 0.9
	vortex.GroundFriction = 0.26
	vortex.UpperWindMetresPerSecond = Vector3.new(12, 0, -4)
	vortex.OriginMetres = at
	vortex.TranslationMetresPerSecond = Vector3.zero
	vortex.Parent = weather

	local funnel = Instance.new("FogVolume")
	funnel.Name = "Funnel"
	funnel.Source = vortex
	funnel.SourceChannel = Enum.VolumeChannel.Condensate
	funnel.Color = Color3.fromRGB(84, 92, 89)
	funnel.Density = 0.18
	funnel.Extinction = 1
	funnel.NoiseScale = 0.05
	funnel.NoiseStrength = 0.35
	funnel.Steps = 64
	funnel.ShadowSteps = 6
	funnel.Seed = 401
	funnel.Parent = workspace

	local wall = funnel:Clone() :: FogVolume
	wall.Name = "Wall cloud"
	wall.Steps = 48
	wall.ShadowSteps = 4
	wall.Parent = workspace

	local dust = Instance.new("FogVolume")
	dust.Name = "Dust skirt"
	dust.Source = vortex
	dust.SourceChannel = Enum.VolumeChannel.Debris
	dust.Color = Color3.fromRGB(92, 88, 78)
	dust.Falloff = 0.45
	dust.Extinction = 1
	dust.NoiseScale = 0.07
	dust.NoiseStrength = 0.8
	dust.Steps = 32
	dust.ShadowSteps = 4
	dust.Seed = 173
	dust.Parent = workspace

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

	local storm: Storm = { Vortex = vortex, Size = size, Shape = shape, Funnel = funnel, Dust = dust, Wall = wall, Specks = specks, Rubbish = rubbish, Life = 0, Age = 0, Lean = Vector3.zero }
	build(storm)
	spin(storm)
	return storm
end

-- Makes it another size and shape where it is.
function Twister.Remake(storm: Storm, size: Size, shape: Shape)
	storm.Size, storm.Shape = size, shape
	build(storm)
	spin(storm)
end

-- How strong it is and how far on its way to a rope, both 0 to 1.
function Twister.SetLife(storm: Storm, life: number, age: number)
	storm.Life, storm.Age = math.clamp(life, 0, 1), math.clamp(age, 0, 1)
	spin(storm)
end

-- The strongest wind it has now, in metres a second.
function Twister.Force(storm: Storm): number
	return storm.Size.Wind * math.sqrt(storm.Life)
end

-- Where its foot is, or nil before the weather has ticked.
function Twister.Foot(storm: Storm): Vector3?
	local now = storm.Vortex:SampleVortex(Vector3.zero)
	return if now ~= nil then Vector3.new(now.CentreMetres.X, 0, now.CentreMetres.Z) else nil
end

-- Has the top go ahead of the foot, the way it travels.
function Twister.Bend(storm: Storm, delta: number)
	local ahead = storm.Vortex.TranslationMetresPerSecond
	local way = if ahead.Magnitude > 0.1 then ahead.Unit * 0.14 * BASE else Vector3.zero
	storm.Lean = storm.Lean:Lerp(way, 1 - math.exp(-delta * 0.35))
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
