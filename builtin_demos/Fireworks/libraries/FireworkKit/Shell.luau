--!strict
-- Turns a row of `Presets.luau` into one `VisualEffect`: a shell that climbs, dies into
-- stars and lets those die into more. Every spark is laid by an emitter whose `TrailOf` is
-- the emitter of the stars, so nothing here moves anything while it plays.
--
-- All of it glows by being brighter than white and none of it is a light.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Presets = require(script.Parent.Presets)
type Star = Presets.Star
type Spark = Presets.Spark
type Smoke = Presets.Smoke
type Stops = Presets.Stops
type Tints = Presets.Tints
type Preset = Presets.Preset

local Shell = {}

-- The smoke hangs in moonlight and nothing else, so it has one shade.
local MOONLIT = { 0.13, 0.15, 0.2 }
-- Against a sky this dark, smoke as thin as the source's cannot be seen.
local THICKER = 1.8
-- What burns is a point far brighter than white, whose light the bloom spreads. The numbers
-- of the source go from 1 to 40, and an eye tells those apart by how many times brighter one
-- is than the other, so a root of them does here.
local GLARE = 28
local function Root(light: number): number
	return math.max(light, 0) ^ 0.3
end
local function Burn(light: number): number
	return GLARE * Root(light)
end
-- The glare round a star is lit air and not fire: it stays below white.
local HALO = 0.14
-- How many more sparks than the source, each as much dimmer, so that a trail is a line of
-- light and not a row of dots.
local FINER = 2
-- No spark and no star is smaller than this, in metres, or it would be lost from where one
-- watches.
local GRAIN, COAL = 0.12, 0.34
-- How bright a spark is beside a star of the same number.
local EMBER = 0.5

-- --- curves --------------------------------------------------------------------
-- An emitter reads a curve at sixteen ages, so sixteen keys say all it can show.
local LAST = 15

local function At(stops: { { number } }?, time: number, column: number, plain: number): number
	if stops == nil then
		return plain
	end
	local before = stops[1]
	for _, stop in stops do
		if stop[1] > time then
			local share = (time - before[1]) / (stop[1] - before[1])
			return if stop == before then stop[column] else before[column] + (stop[column] - before[column]) * share
		end
		before = stop
	end
	return before[column]
end
local function Smooth(from: number, to: number, x: number): number
	local share = math.clamp((x - from) / (to - from), 0, 1)
	return share * share * (3 - 2 * share)
end
local function Curve(value: (number) -> ...number): NumberSequence
	local keys = {}
	for step = 0, LAST do
		local size, spread = value(step / LAST)
		table.insert(keys, NumberSequenceKeypoint.new(step / LAST, size, spread or 0))
	end
	return NumberSequence.new(keys)
end
local function Clear(alpha: (number) -> number): NumberSequence
	return Curve(function(age)
		return 1 - math.clamp(alpha(age), 0, 1)
	end)
end
-- `Tints` as light: brighter than white where `light` says so. `share` is how much of the
-- curve is lived through before the particle breaks up.
local function Light(tints: Tints, light: (number) -> number, share: number?): ColorSequence
	local keys = {}
	for step = 0, LAST do
		local age = step / LAST * (share or 1)
		local strength = light(age)
		table.insert(
			keys,
			ColorSequenceKeypoint.new(
				step / LAST,
				Color3.new(At(tints, age, 2, 0) * strength, At(tints, age, 3, 0) * strength, At(tints, age, 4, 0) * strength)
			)
		)
	end
	return ColorSequence.new(keys)
end

-- --- pictures ------------------------------------------------------------------

local pictures: { [string]: string } = {}
local function Picture(name: string, side: number, light: (number, number) -> number, asLight: boolean): string
	local made = pictures[name]
	if made ~= nil then
		return made
	end
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} size was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local at = (y * side + x) * 4
			local value = math.clamp(light((x + 0.5) / side * 2 - 1, (y + 0.5) / side * 2 - 1), 0, 1)
			-- Light is what the colour and the alpha make together, and half in each has far
			-- finer steps where it is faint than all of it in one.
			local shade = if asLight then math.sqrt(value) else 1
			buffer.fill(pixels, at, math.round(shade * 255), 3)
			buffer.writeu8(pixels, at + 3, math.round((if asLight then shade else value) * 255))
		end
	end
	assert(image:FromBuffer(pixels), `{name} pixels were refused`)
	pictures[name] = image.ContentId
	return image.ContentId
end
local function Fall(radius: number, a: number, b: number, c: number): number
	return At({ { 0, a }, { 0.28, b }, { 0.7, c }, { 1, 0 } }, radius, 2, 0)
end
local function SparkPicture(): string
	return Picture("FireworkSpark", 16, function(u, v)
		return Fall(math.sqrt(u * u + v * v), 1, 0.8, 0.13)
	end, true)
end
local function SmokePicture(): string
	return Picture("FireworkSmoke", 64, function(u, v)
		local lumps = 0.3 * math.noise(u * 1.9 + 7, v * 1.9, 1) + 0.16 * math.noise(u * 4.4, v * 4.4 + 3, 2)
		local radius = math.sqrt(u * u + v * v)
		return Fall(math.clamp(radius - lumps * (1 - radius), 0, 1), 0.88, 0.5, 0.12)
	end, false)
end
-- Light round a point, as an eye sees it: steep near the point and thin far out. A fall any
-- flatter looks like a disc.
local function Glare(radius: number): number
	return math.max(1 - radius, 0) ^ 2 / (1 + 30 * radius * radius)
end
-- A star's hot middle and the glare round it in one picture, and how bright that is.
local function StarPicture(star: Star): (string, number)
	if star.Glow <= 0 then
		return SparkPicture(), Burn(star.Light)
	end
	-- As much light from a wide one as from a narrow one that burns as hot.
	local core, halo = Burn(star.Light) * math.min(COAL / star.Size, 1) ^ 2, HALO * math.sqrt(star.Glow)
	local peak = core + halo
	local wide = star.GlowSize
	return Picture(`FireworkStar{star.Light}x{star.Glow}x{wide}`, if wide > 7 then 64 else 32, function(u, v)
		local radius = math.sqrt(u * u + v * v)
		return (core * Fall(radius * wide, 1, 0.8, 0.13) + halo * Glare(radius)) / peak
	end, true),
		peak
end

-- --- emitters ------------------------------------------------------------------

local function Emitter(name: string, parent: Instance, texture: string): ParticleEmitter
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = name
	emitter.Enabled = false
	emitter.Texture = texture
	emitter.Rate = 0
	emitter.LightInfluence = 0
	emitter.SpreadAngle = Vector2.new(180, 180)
	emitter.Parent = parent
	return emitter
end
local function Glows(emitter: ParticleEmitter)
	emitter.Additive = true
	emitter.LightEmission = 1
end
local function Lives(emitter: ParticleEmitter, life: Presets.Span)
	emitter.Lifetime = NumberRange.new(life[1], life[2])
end

local function Follow(emitter: ParticleEmitter, stars: ParticleEmitter, rate: number, count: number)
	emitter.TrailOf = stars
	emitter.Rate = rate
	-- Room for one burst and what it leaves, not for one after the other.
	emitter.MaxParticles = (count + 2) * (math.ceil(rate * 1.25 * math.min(stars.Lifetime.Max, emitter.Lifetime.Max)) + 3)
	emitter.Enabled = true
end

local function Sparks(parent: Instance, stars: ParticleEmitter, count: number, spark: Spark): ParticleEmitter
	local emitter = Emitter("Sparks", parent, SparkPicture())
	Glows(emitter)
	Lives(emitter, spark.Life)
	emitter.Speed = NumberRange.new(0, spark.Wander)
	emitter.Acceleration = Vector3.new(0, -spark.Gravity, 0)
	emitter.VelocityInheritance = spark.Inherit
	emitter.Flicker = spark.Flicker
	emitter.FlickerRate = 14
	local least, most = math.max(spark.Size[1], GRAIN), math.max(spark.Size[2], GRAIN * 1.5)
	local middle, spread = (least + most) / 2, (most - least) / 2
	emitter.Size = Curve(function(age)
		local share = At(spark.SizeOver, age, 2, 1) * (1 - 0.45 * age)
		return middle * share, spread * share
	end)
	emitter.Color = Light(spark.Tints, function(age)
		return Root(At(spark.LightOver, age, 2, 1))
	end)
	-- Many or wide sparks are dimmer ones, or the middle of a trail would be one white rod. A
	-- flicker takes half of its depth away over time, and that is given back.
	local thin = math.min((30 / spark.Rate) ^ 0.75, 1) * math.min(0.16 / middle, 1)
	emitter.Brightness = Burn(spark.Light) * EMBER * thin / (1 - spark.Flicker / 2)
	emitter.Transparency = Clear(function(age)
		return 0.92 * (1 - age) ^ 1.6
	end)
	Follow(emitter, stars, spark.Rate * FINER, count)
	return emitter
end

local function Haze(name: string, parent: Instance, smoke: Smoke): ParticleEmitter
	local emitter = Emitter(name, parent, SmokePicture())
	Lives(emitter, smoke.Life)
	emitter.Rotation = NumberRange.new(0, 360)
	emitter.RotSpeed = NumberRange.new(-9, 9)
	-- It is carried off by the air, which takes about a second to get hold of it.
	emitter.Drag = 1
	emitter.Speed = NumberRange.new(0, smoke.Wander * 2)
	emitter.Acceleration = Vector3.new(smoke.Drift[1], smoke.Drift[2], smoke.Drift[3])
	emitter.NoiseStrength = smoke.Wander
	emitter.NoiseFrequency = 0.12
	emitter.VelocityInheritance = smoke.Inherit
	emitter.Size = Curve(function(age)
		local size = smoke.Size * (0.52 + smoke.Growth * age)
		return size, size * 0.2
	end)
	emitter.Color = ColorSequence.new(
		Color3.new(smoke.Shade[1] * MOONLIT[1], smoke.Shade[2] * MOONLIT[2], smoke.Shade[3] * MOONLIT[3])
	)
	local life = (smoke.Life[1] + smoke.Life[2]) / 2
	emitter.Transparency = Clear(function(age)
		return THICKER * smoke.Opacity * math.min(age * life / smoke.FadeIn, 1) * (1 - age) ^ smoke.FadePower
	end)
	emitter.DepthFade = 0.6
	return emitter
end

local function Stars(name: string, parent: Instance, star: Star, share: Presets.Span?): ParticleEmitter
	local texture, bright = StarPicture(star)
	local emitter = Emitter(name, parent, texture)
	Glows(emitter)
	local lived = if share ~= nil then (share[1] + share[2]) / 2 else 1
	Lives(emitter, if share ~= nil then { star.Life[1] * lived, star.Life[2] * lived } else star.Life)
	emitter.Speed = NumberRange.new(star.Speed[1], star.Speed[2])
	emitter.SpreadAngle = Vector2.new(star.Jitter, star.Jitter)
	emitter.Acceleration = Vector3.new(0, -star.Gravity, 0)
	emitter.Drag = star.Drag
	emitter.Shape = Enum.ParticleEmitterShape.Sphere
	emitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	emitter.EvenCount = star.Count
	emitter.EvenTurned = true
	local wide = math.max(star.Size, COAL) * (if star.Glow > 0 then star.GlowSize else 1)
	emitter.Size = Curve(function(age)
		return wide * At(star.SizeOver, age * lived, 2, 1) * (1 - 0.36 * age * lived)
	end)
	emitter.Color = Light(star.Tints, function(age)
		return Root(At(star.LightOver, age, 2, 1))
	end, lived)
	emitter.Brightness = bright
	emitter.Transparency = Clear(function(age)
		return 1 - Smooth(star.FadeFrom, 1, age * lived)
	end)
	return emitter
end
local function Trails(parent: Instance, stars: ParticleEmitter, count: number, star: { read Spark: Spark?, read Smoke: Smoke? })
	if star.Smoke then
		Follow(Haze("Smoke", parent, star.Smoke), stars, star.Smoke.Rate, count)
	end
	if star.Spark then
		Sparks(parent, stars, count, star.Spark)
	end
end

-- --- events --------------------------------------------------------------------

local function Event(effect: VisualEffect, target: Instance, time: number, count: number): EffectEvent
	local event = Instance.new("EffectEvent")
	event.Name = target.Name
	event.Target = target
	event.Time = time
	event.Count = count
	event.Parent = effect
	return event
end
local function WhenOut(effect: VisualEffect, source: ParticleEmitter, target: Instance, count: number): EffectEvent
	local event = Event(effect, target, 0, count)
	event.Trigger = Enum.EffectTrigger.ParticleDied
	event.Source = source
	return event
end

-- Where a shell shot straight up from the mouth of its mortar is after `time`.
function Shell.Height(preset: Preset, time: number): number
	local launch = preset.Launch
	local travel = (1 - math.exp(-launch.Drag * time)) / launch.Drag
	return launch.Speed * travel - launch.Gravity * (time - travel) / launch.Drag
end

local function Noise(name: string, parent: Instance, id: string, db: number, range: number): Sound
	local sound = Instance.new("Sound")
	sound.Name = name
	sound.SoundId = `demoassets/Fireworks/audio/{id}.wav`
	sound.Volume = math.clamp(10 ^ (db / 20), 0.02, 3)
	-- Loud as written up to the first distance, and gone at the second.
	sound.RollOffMinDistance = range
	sound.RollOffMaxDistance = range * 16
	sound.Parent = parent
	return sound
end

-- How long the last smoke of a preset hangs after it was shot, in seconds.
function Shell.Length(preset: Preset): number
	local longest = preset.Launch.Smoke.Life[2]
	for _, star in preset.Stars do
		longest = math.max(longest, star.Life[2] + (if star.Smoke then star.Smoke.Life[2] else 0))
	end
	return preset.Launch.Time + longest + 1
end

-- Makes the effect of a preset. Its place is the mouth of the mortar and its up is where the
-- shell goes; a clone of it plays one shell.
function Shell.Build(preset: Preset): VisualEffect
	local launch = preset.Launch
	local comet = #preset.Stars == 0
	local effect = Instance.new("VisualEffect")
	effect.Name = preset.Name
	effect.Duration = Shell.Length(preset)

	-- The flash at the mouth and the puffs it blows out.
	local flash = Emitter("MouthFlash", effect, SparkPicture())
	Glows(flash)
	flash.Lifetime = NumberRange.new(0.22)
	flash.Speed = NumberRange.new(0)
	flash.Size = Curve(function(age)
		return 3.2 + 3.2 * age
	end)
	flash.Color = Light({ { 0, 1, 0.93, 0.68 }, { 1, 1, 0.57, 0.22 } }, function(age)
		return launch.Flash * 2 * (1 - age) ^ 2
	end)
	flash.DepthFade = 1
	Event(effect, flash, 0, 1)
	local puff = Haze("MouthSmoke", effect, launch.Smoke)
	Lives(puff, { launch.PuffLife * 0.8, launch.PuffLife * 1.3 })
	puff.Speed = NumberRange.new(0.6, 2.4)
	puff.SpreadAngle = Vector2.new(70, 70)
	puff.Drag = 1.6
	puff.Size = Curve(function(age)
		local size = launch.PuffSize * (0.48 + 0.97 * (1 - (1 - age) ^ 2.2))
		return size, size * 0.2
	end)
	puff.Transparency = Clear(function(age)
		return launch.PuffOpacity * 0.6 * math.min(age * launch.PuffLife / 0.1, 1) * (1 - age) ^ 1.25
	end)
	Event(effect, puff, 0, 7)

	-- The shell. A comet is nothing but one, and burns out where another would burst.
	local head = Emitter("Shell", effect, SparkPicture())
	Glows(head)
	head.Lifetime = NumberRange.new(launch.Time)
	head.Speed = NumberRange.new(launch.Speed)
	head.SpreadAngle = Vector2.zero
	head.Drag = launch.Drag
	head.Acceleration = Vector3.new(0, -launch.Gravity, 0)
	if comet then
		local star = table.clone(preset.Launch) :: any
		star.Size, star.Light, star.Glow, star.GlowSize = launch.Head, 2.4, 1, 3.2 * 1.6
		local texture, bright = StarPicture(star)
		head.Texture = texture
		head.Brightness = bright
		head.Size = NumberSequence.new(launch.Head * 3.2 * 1.6)
		head.Color = ColorSequence.new(Color3.new(1, 0.97, 0.78), Color3.new(1, 0.72, 0.36))
		head.Transparency = Clear(function(age)
			return 1 - Smooth(0.76, 1, age)
		end)
	else
		head.Size = NumberSequence.new(launch.Head)
		head.Brightness = 3
		head.Color = ColorSequence.new(Color3.new(1, 0.85, 0.5), Color3.new(1, 0.6, 0.25))
	end
	Event(effect, head, 0, 1)
	Trails(effect, head, 1, launch)

	-- The burst: all of it starts from where the shell goes out.
	local sky = Instance.new("Attachment")
	sky.Name = "Burst"
	sky.Position = Vector3.new(0, Shell.Height(preset, launch.Time), 0)
	sky.Parent = effect
	if comet then
		return effect
	end
	local blink = Emitter("BurstFlash", effect, SparkPicture())
	Glows(blink)
	blink.Lifetime = NumberRange.new(0.16)
	blink.Speed = NumberRange.new(0)
	blink.Size = Curve(function(age)
		return 5 + 7 * age
	end)
	local first = preset.Stars[1]
	blink.Color = Light({ { 0, 1, 0.95, 0.85 } }, function(age)
		return 1.6 * (1 - age) ^ 2
	end)
	WhenOut(effect, head, blink, 1)
	local whole: ParticleEmitter? = nil
	for index, star in preset.Stars do
		local split = if index == 1 then preset.Split else nil
		local stars = Stars(`Stars{index}`, effect, star, if split ~= nil then split.At else nil)
		WhenOut(effect, head, stars, star.Count)
		Trails(effect, stars, star.Count, star)
		whole = whole or stars
	end

	Event(effect, Noise("Boom", sky, "burst", preset.BoomDb, preset.Range), launch.Time, 1)
	Event(effect, Noise("Tail", sky, "tail", -12, preset.Range), launch.Time + 0.45, 1)

	local split = preset.Split
	if split ~= nil and whole ~= nil then
		local child = split.Child
		local arms = Stars("Arms", effect, child)
		arms.Shape = Enum.ParticleEmitterShape.Disc
		WhenOut(effect, whole, arms, child.Count).VelocityInheritance = split.Inherit
		Trails(effect, arms, child.Count * first.Count, child)
		-- They break up one after another, and as many of them as an ear tells apart are heard.
		local from, to = whole.Lifetime.Min, whole.Lifetime.Max
		for voice = 1, 2 do
			local pop = Event(effect, Noise(`Pop{voice}`, sky, "split-pop", split.PopDb, preset.Range), launch.Time + from + (voice - 1) * 0.09, 1)
			pop.Interval = 0.18
			pop.Repeat = math.max(1, math.floor((to - from) / pop.Interval))
		end
	end
	return effect
end

return Shell
