--!strict
-- Turns a row of `Presets.luau` into one `VisualEffect` with more of them inside it: a shell
-- that climbs, a burst that plays where its head goes out, and one more that plays at each
-- star of that. Every spark is laid by an emitter whose `TrailOf` is the emitter of the
-- stars, so nothing here moves anything while it plays.
--
-- What burns glows by being brighter than white. A few lamps stand where shells burst and
-- ride on some of the stars, to light the ground and the smoke, and `Shell.Lights` turns
-- them off.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Presets = require(script.Parent.Presets)
type Star = Presets.Star
type Spark = Presets.Spark
type Smoke = Presets.Smoke
type Stops = Presets.Stops
type Tints = Presets.Tints
type Preset = Presets.Preset
type Burst = Presets.Burst
type Pop = Presets.Pop

local Shell = {}

-- The shade of smoke in moonlight, and how much of the light of the lamps it takes on top.
-- They are so bright close by that all of it would be too much.
local MOONLIT, SHONE = { 0.13, 0.15, 0.2 }, 0.15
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
local GRAIN, COAL = 0.14, 0.42
-- How many times as large as its numbers say a shell opens, so that it fills the sky of who
-- stands before it.
local GRAND = 1.35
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
	emitter.LightInfluence = SHONE
	return emitter
end

-- Burns as a star of this size and brightness does, with its halo round it.
local function Shine(emitter: ParticleEmitter, light: number, size: number, glow: number, glowSize: number)
	-- As much light from a wide one as from a narrow one that burns as hot.
	local core = Burn(light) * (if glow > 0 then math.min(COAL / size, 1) ^ 2 else 1)
	emitter.Brightness = core
	if glow > 0 then
		emitter.HaloSize = glowSize
		emitter.HaloStrength = HALO * math.sqrt(glow) / core
	end
end

local function Stars(name: string, parent: Instance, star: Star): ParticleEmitter
	local place = parent
	if star.Lean ~= nil then
		local plane = Instance.new("Attachment")
		plane.Name = `{name}Plane`
		plane.CFrame = CFrame.Angles(0, 0, math.rad(star.Lean))
		plane.Parent = parent
		place = plane
	end
	local emitter = Emitter(name, place, SparkPicture())
	Glows(emitter)
	Shine(emitter, star.Light, star.Size, star.Glow, star.GlowSize)
	local cut = star.Cut
	local lived = if cut ~= nil then (cut[1] + cut[2]) / 2 else 1
	Lives(emitter, { star.Life[1] * lived, star.Life[2] * lived })
	emitter.Speed = NumberRange.new(star.Speed[1], star.Speed[2])
	emitter.Acceleration = Vector3.new(0, -star.Gravity, 0)
	emitter.Drag = star.Drag
	if star.Cone ~= nil then
		emitter.SpreadAngle = Vector2.new(star.Cone, star.Cone)
	else
		emitter.SpreadAngle = Vector2.new(star.Jitter, star.Jitter)
		emitter.Shape = if star.Ring then Enum.ParticleEmitterShape.Disc else Enum.ParticleEmitterShape.Sphere
		emitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
		emitter.EvenCount = star.Count
		emitter.EvenTurned = star.Lean == nil
	end
	if star.Strobe ~= nil then
		emitter.Flicker, emitter.FlickerRate = star.Strobe[1], star.Strobe[2]
	end
	local wide = math.max(star.Size, COAL)
	emitter.Size = Curve(function(age)
		return wide * At(star.SizeOver, age * lived, 2, 1) * (1 - 0.36 * age * lived)
	end)
	emitter.Color = Light(star.Tints, function(age)
		return Root(At(star.LightOver, age, 2, 1))
	end, lived)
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
-- Happens at the particles of `source`: when they are born, at a share of their life or when
-- they are gone.
local function AtEach(effect: VisualEffect, source: ParticleEmitter, target: Instance, trigger: Enum_EffectTrigger): EffectEvent
	local event = Event(effect, target, 0, 1)
	event.Trigger = trigger
	event.Source = source
	return event
end

-- The furthest a light may reach by itself. The event that lights it takes it further.
local REACH = 60
local function Lamp(parent: Instance, lamp: Presets.Lamp): (PointLight, number)
	local light = Instance.new("PointLight")
	light.Name = "Lamp"
	light.Enabled = false
	light.Shadows = false
	light.Color = Color3.new(lamp.Tint[1], lamp.Tint[2], lamp.Tint[3])
	local scale = lamp.Reach / REACH
	light.Range = REACH
	-- A lamp is brighter by the square of its event's scale.
	light.Brightness = 1.2 * lamp.Light / scale ^ 2
	light.Parent = parent
	return light, scale
end
local function Lasts(event: EffectEvent, lamp: Presets.Lamp, scale: number)
	event.Duration = lamp.Hold
	event.FadeTime = lamp.Fade
	event.Scale = scale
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

-- How long after it starts the last smoke of a burst is gone, in seconds.
local function Lingers(burst: Burst): number
	local longest = 0
	for _, star in burst.Stars do
		local lived = star.Life[2] * (if star.Cut ~= nil then star.Cut[2] else 1)
		if star.Again ~= nil then
			lived += star.Again[1] * star.Again[2]
		end
		longest = math.max(longest, lived, lived + (if star.Smoke then star.Smoke.Life[2] else 0))
		longest = math.max(longest, lived + (if star.Spark then star.Spark.Life[2] else 0))
		for _, pop in star.Pops or {} do
			longest = math.max(longest, lived * (if pop.At ~= nil then pop.At[2] else 1) + Lingers(pop.Burst))
		end
	end
	return longest
end
-- The same for a shell, from when it was shot.
function Shell.Length(preset: Preset): number
	local launch = preset.Launch
	local longest = math.max(launch.Time + launch.Smoke.Life[2], launch.PuffLife * 1.3)
	for _, pop in preset.Pops do
		longest = math.max(longest, launch.Time * (if pop.At ~= nil then pop.At[2] else 1) + Lingers(pop.Burst))
	end
	return math.max(longest, if preset.Mine ~= nil then Lingers(preset.Mine) else 0) + 1
end

-- How long after it starts the last star of a burst is out, whatever its smoke does.
local function Shines(burst: Burst): number
	local longest = 0
	for _, star in burst.Stars do
		local lived = star.Life[2] * (if star.Cut ~= nil then star.Cut[2] else 1)
		local begun = if star.Again ~= nil then star.Again[1] * star.Again[2] else 0
		longest = math.max(longest, begun + lived)
		for _, pop in star.Pops or {} do
			longest = math.max(longest, begun + lived * (if pop.At ~= nil then pop.At[2] else 1) + Shines(pop.Burst))
		end
	end
	return longest
end
-- Seconds from the fuse to the first burst, and from there until the last star is out. A comet
-- has no burst, so all of it burns.
function Shell.Times(preset: Preset): (number, number)
	local time = preset.Launch.Time
	if preset.Mine ~= nil then
		return 0, Shines(preset.Mine)
	elseif #preset.Pops == 0 then
		return 0, time
	end
	local first, last = math.huge, 0
	for _, pop in preset.Pops do
		first = math.min(first, time * (if pop.At ~= nil then pop.At[1] else 1))
		last = math.max(last, time * (if pop.At ~= nil then pop.At[2] else 1) + Shines(pop.Burst))
	end
	return first, last - first
end

-- How many times each burst plays in one shell, at most.
local function Plays(times: { [Burst]: number }, burst: Burst, count: number)
	times[burst] = (times[burst] or 0) + count
	for _, star in burst.Stars do
		local stars = count * star.Count * (if star.Again ~= nil then star.Again[1] + 1 else 1)
		for _, pop in star.Pops or {} do
			Plays(times, pop.Burst, math.ceil(stars / (pop.Every or 1)))
		end
	end
end

-- How far a thing that the air slows gets in `time`.
local function Travel(speed: number, drag: number, time: number): number
	return speed * (1 - math.exp(-drag * time)) / drag
end
-- How high it is then if it was thrown straight up and `gravity` pulls at it.
local function Climb(speed: number, drag: number, gravity: number, time: number): number
	local slowed = Travel(1, drag, time)
	return speed * slowed - gravity * (time - slowed) / drag
end
-- How high a shell shot straight up goes, and how far apart the outer stars of all that comes
-- of a burst end, in metres. How far stars fall is not counted in how wide.
function Shell.Size(preset: Preset): (number, number)
	local launch = preset.Launch
	local function Out(burst: Burst): number
		local most = 0
		for _, star in burst.Stars do
			local cut = if star.Cut ~= nil then star.Cut[2] else 1
			local way = Travel(star.Speed[2], star.Drag, star.Life[2] * cut)
			for _, pop in star.Pops or {} do
				most = math.max(most, way + (pop.Scale or 1) * Out(pop.Burst))
			end
			most = math.max(most, way)
		end
		return most
	end
	if preset.Mine ~= nil then
		local high, wide = 0, 0
		for _, star in preset.Mine.Stars do
			for step = 1, 20 do
				high = math.max(high, GRAND * Climb(star.Speed[2], star.Drag, star.Gravity, star.Life[2] * step / 20))
			end
			local opens = 0
			for _, pop in star.Pops or {} do
				opens = math.max(opens, (pop.Scale or 1) * Out(pop.Burst))
			end
			wide = math.max(wide, 2 * GRAND * (Travel(star.Speed[2], star.Drag, star.Life[2]) * math.sin(math.rad(star.Cone or 0)) + opens))
		end
		return high, wide
	end
	local wide = 0
	for _, pop in preset.Pops do
		wide = math.max(wide, 2 * GRAND * (pop.Scale or 1) * Out(pop.Burst))
	end
	return Climb(launch.Speed, launch.Drag, launch.Gravity, launch.Time), wide
end

-- Makes the effect of a preset. Its place is the mouth of the mortar and its up is where the
-- shell goes; a clone of it plays one shell.
function Shell.Build(preset: Preset): VisualEffect
	local launch = preset.Launch
	local effect = Instance.new("VisualEffect")
	effect.Name = preset.Name
	effect.Duration = Shell.Length(preset)

	local times: { [Burst]: number } = {}
	for _, pop in preset.Pops do
		Plays(times, pop.Burst, 1)
	end
	-- A burst is one effect however many stars start it.
	local made: { [Burst]: VisualEffect } = {}
	local Made: (burst: Burst) -> VisualEffect
	local function Pops(from: VisualEffect, source: ParticleEmitter, pops: { Pop }?)
		for _, pop in pops or {} do
			local at = pop.At
			local event = AtEach(from, source, Made(pop.Burst), if at ~= nil then Enum.EffectTrigger.ParticleLived else Enum.EffectTrigger.ParticleDied)
			if at ~= nil then
				event.LifeShare = NumberRange.new(at[1], at[2])
			end
			event.Every, event.Skip = pop.Every or 1, pop.Skip or 0
			event.Chance = pop.Chance or 1
			event.Scale = (pop.Scale or 1) * (if from == effect then GRAND else 1)
		end
	end
	Made = function(burst: Burst): VisualEffect
		if made[burst] ~= nil then
			return made[burst]
		end
		local part = Instance.new("VisualEffect")
		part.Name = burst.Name
		part.Parent = effect
		made[burst] = part
		if burst.Blink ~= nil then
			local wide = burst.Blink
			local blink = Emitter("BurstFlash", part, SparkPicture())
			Glows(blink)
			blink.Lifetime = NumberRange.new(0.16)
			blink.Speed = NumberRange.new(0)
			blink.Size = Curve(function(age)
				return wide * (1 + 1.4 * age)
			end)
			blink.Color = Light({ { 0, 1, 0.95, 0.85 } }, function(age)
				return 1.6 * (1 - age) ^ 2
			end)
			Event(part, blink, 0, 1)
		end
		for index, star in burst.Stars do
			local stars = Stars(`Stars{index}`, part, star)
			local event = Event(part, stars, 0, star.Count)
			event.VelocityInheritance = star.Inherit or 0
			local rounds = 1
			if star.Again ~= nil then
				rounds += star.Again[1]
				event.Repeat, event.Interval = rounds, star.Again[2]
			end
			-- In a stream most rounds are out before the last ones start.
			local together = if star.Again ~= nil then math.min(rounds, math.ceil((star.Life[2] + 0.5) / star.Again[2]) + 1) else 1
			Trails(part, stars, times[burst] * together * star.Count, star)
			Pops(part, stars, star.Pops)
			local lamps = star.Lamps
			if lamps ~= nil then
				local light, scale = Lamp(part, lamps.Lamp)
				local rides = AtEach(part, stars, light, Enum.EffectTrigger.ParticleBorn)
				rides.Every, rides.FollowParticle = lamps.Every, true
				Lasts(rides, lamps.Lamp, scale)
			end
		end
		for _, noise in burst.Noises or {} do
			Event(part, Noise("Noise", part, noise.Id, noise.Db, noise.Range), noise.After or 0, 1).Chance = noise.Chance or 1
		end
		if burst.Lamp ~= nil then
			local light, scale = Lamp(part, burst.Lamp)
			Lasts(Event(part, light, 0, 1), burst.Lamp, scale)
		end
		return part
	end

	-- The flash at the mouth, the puffs it blows out and the thump.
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
	if not launch.Hush then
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
		Event(effect, Noise("Thump", effect, "thump", -4, 26), 0, 1)
	end
	if preset.Mine ~= nil then
		Plays(times, preset.Mine, 1)
		Event(effect, Made(preset.Mine), 0, 1).Scale = GRAND
		return effect
	end

	-- The shell. A comet is nothing but one, and burns out where another would burst.
	local head = Emitter("Shell", effect, SparkPicture())
	Glows(head)
	head.Lifetime = NumberRange.new(launch.Time)
	head.Speed = NumberRange.new(launch.Speed)
	head.SpreadAngle = Vector2.zero
	head.Drag = launch.Drag
	head.Acceleration = Vector3.new(0, -launch.Gravity, 0)
	head.Size = NumberSequence.new(launch.Head)
	if #preset.Pops == 0 then
		Shine(head, 2.4, launch.Head, 1, 3.2 * 1.6)
		local tint = launch.Tint
		head.Color = if tint ~= nil
			then ColorSequence.new(Color3.new(tint[1], tint[2], tint[3]):Lerp(Color3.new(1, 1, 1), 0.25), Color3.new(tint[1], tint[2], tint[3]))
			else ColorSequence.new(Color3.new(1, 0.97, 0.78), Color3.new(1, 0.72, 0.36))
		head.Transparency = Clear(function(age)
			return 1 - Smooth(0.76, 1, age)
		end)
	else
		head.Brightness = 3
		head.Color = ColorSequence.new(Color3.new(1, 0.85, 0.5), Color3.new(1, 0.6, 0.25))
	end
	Event(effect, head, 0, 1)
	Trails(effect, head, 1, launch)
	-- Its fire lights the grass while it is near.
	local tail: Presets.Lamp = { Tint = launch.Tint or { 1, 0.6, 0.25 }, Light = 26, Reach = 40, Hold = launch.Time * 0.7, Fade = launch.Time * 0.3 }
	local light, scale = Lamp(effect, tail)
	local rides = AtEach(effect, head, light, Enum.EffectTrigger.ParticleBorn)
	rides.FollowParticle = true
	Lasts(rides, tail, scale)
	Pops(effect, head, preset.Pops)
	return effect
end

-- Whether what bursts in this shell lights what is round it, or only shines.
function Shell.Lights(shell: VisualEffect, on: boolean)
	for _, piece in shell:GetDescendants() do
		if piece:IsA("EffectEvent") and piece.Name == "Lamp" then
			(piece :: EffectEvent).Enabled = on
		end
	end
end

return Shell
