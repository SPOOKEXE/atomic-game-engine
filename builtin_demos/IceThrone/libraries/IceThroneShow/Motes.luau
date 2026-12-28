--!strict
-- The small things in the air, all drawn by the graphics card: snow and dust in both rooms, mist and glints on the
-- threshold, the light that streams into her hands and what the burst scatters. And the two lamps of the magic.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Beat = require(script.Parent.Beat)

local Motes = {}
Motes.__index = Motes

local v = Vector3.new
local rgb = Color3.fromRGB

type Burst = { Emitter: ParticleEmitter, At: number, Count: number }
export type Motes = typeof(setmetatable(
	{} :: {
		_scale: number,
		_bursts: { Burst },
		_streams: { ParticleEmitter },
		_hands: { Part },
		_heart: Part,
		_wind: { ParticleEmitter },
		_falling: { ParticleEmitter },
		_hand: PointLight,
		_floor: PointLight,
		_handAt: Part,
		_behind: Vector3,
		Emitters: number,
	},
	Motes
))

-- The engine keeps a mote's colour at 1 or less. Light has to be more than that to bloom: its thick middle goes to white,
-- its thin edge keeps the hue.
local LIGHT = "IceThroneMoteLight"
local LIGHT_SOURCE = [[
vec4 Content(ContentInput i) {
	float core = i.Colour.a * i.Colour.a;
	i.Colour.rgb = mix(i.Colour.rgb, vec3(0.72, 0.92, 1.0), 0.6 * core) * (1.2 + 3.4 * core);
	return i.Colour;
}
]]

-- Mist thins out before it meets its floor and again above. The numbers are the scale, the floor and the top; the cards
-- it is made of are then never seen cut. `SoftParticles` does not do that: it only rounds a mote that has no picture.
local MIST = "IceThroneMist"
local MIST_SOURCE = [[
vec4 Content(ContentInput i) {
	float height = i.WorldPosition.y / %.4f - %.4f;
	i.Colour.a *= smoothstep(0.08, 0.75, height) * (1.0 - smoothstep(0.8, %.4f, height));
	return i.Colour;
}
]]

local function image(name: string): string
	return `demoassets/IceThrone/image/ice/fx-{name}.atex`
end

local WHITE = ColorSequence.new(rgb(236, 247, 255))
-- What glows is colder than what is lit: the strongest light bleaches it.
local GLINT = ColorSequence.new(rgb(168, 220, 255))
local COLD = ColorSequence.new(rgb(196, 232, 255), rgb(96, 176, 255))
local MIST_BLUE = ColorSequence.new(rgb(92, 168, 255), rgb(36, 98, 214))
local VIOLET = ColorSequence.new({
	ColorSequenceKeypoint.new(0, rgb(190, 160, 255)),
	ColorSequenceKeypoint.new(0.6, rgb(130, 190, 255)),
	ColorSequenceKeypoint.new(1, rgb(225, 246, 255)),
})

-- Comes and goes softly and is `clear` see-through between.
local function veil(clear: number, comes: number?): NumberSequence
	return NumberSequence.new({
		NumberSequenceKeypoint.new(0, 1),
		NumberSequenceKeypoint.new(comes or 0.15, clear),
		NumberSequenceKeypoint.new(0.75, clear + (1 - clear) * 0.15),
		NumberSequenceKeypoint.new(1, 1),
	})
end
local FADES = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0), NumberSequenceKeypoint.new(0.5, 0.2), NumberSequenceKeypoint.new(1, 1) })
local TWINKLES = NumberSequence.new({
	NumberSequenceKeypoint.new(0, 1),
	NumberSequenceKeypoint.new(0.18, 0.1),
	NumberSequenceKeypoint.new(0.34, 0.75),
	NumberSequenceKeypoint.new(0.5, 0.05),
	NumberSequenceKeypoint.new(0.72, 0.7),
	NumberSequenceKeypoint.new(0.85, 0.3),
	NumberSequenceKeypoint.new(1, 1),
})

-- `seat` is the floor under the throne, `stands` the place she casts from, both in metres.
function Motes.new(parent: Instance, seat: Vector3, stands: Vector3, scale: number): Motes
	local function shader(name: string, source: string): string
		if ReplicatedStorage:FindFirstChild(name) == nil then
			local made = Instance.new("ShaderScript")
			made.Name = name
			made.Source = source
			made.Parent = ReplicatedStorage
		end
		return name
	end
	shader(LIGHT, LIGHT_SOURCE)
	local count = 0
	local function host(name: string, at: Vector3, size: Vector3): Part
		local part = Instance.new("Part")
		part.Name = name
		part.Size = size * scale
		part.Position = at * scale
		part.Anchored, part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow, part.Visible = true, false, false, false, false, false
		part.Parent = parent
		return part
	end
	-- Lengths are given in metres: the size, the speed and the push of a mote grow with the room.
	local function motes(on: Part, name: string, set: { [string]: any }, size: number?): ParticleEmitter
		local emitter = Instance.new("ParticleEmitter")
		emitter.Name = name
		emitter.LightInfluence = 0
		emitter.SpreadAngle = Vector2.new(0, 0)
		for key, value in set do
			(emitter :: any)[key] = value
		end
		if emitter.Additive then
			emitter.ContentShader = LIGHT
		end
		emitter.Speed = NumberRange.new(emitter.Speed.Min * scale, emitter.Speed.Max * scale)
		emitter.Acceleration *= scale
		emitter.NoiseStrength *= scale
		emitter.NoiseFrequency /= scale
		local sizes: { NumberSequenceKeypoint } = {}
		for _, key in emitter.Size.Keypoints do
			table.insert(sizes, NumberSequenceKeypoint.new(key.Time, key.Value * scale * (size or 1)))
		end
		emitter.Size = NumberSequence.new(sizes)
		emitter.Parent = on
		count += 1
		return emitter
	end
	local function snowy(on: Part, name: string, picture: string, rate: number, size: number, fall: number, life: number): ParticleEmitter
		return motes(on, name, {
			Texture = image(picture),
			Rate = rate,
			Lifetime = NumberRange.new(life * 0.8, life * 1.2),
			Speed = NumberRange.new(fall * 0.7, fall * 1.3),
			EmissionDirection = Enum.NormalId.Bottom,
			SpreadAngle = Vector2.new(24, 24),
			Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, size), NumberSequenceKeypoint.new(1, size) }),
			Rotation = NumberRange.new(0, 360),
			RotSpeed = NumberRange.new(-28, 28),
			Transparency = veil(0.12),
			Color = WHITE,
			LightInfluence = 0.65,
			LightEmission = 0.4,
			NoiseStrength = 0.1,
			NoiseFrequency = 0.35,
			NoiseScrollSpeed = 0.1,
		})
	end

	-- Snow is born all through the air it falls in, so the rooms are full of it from the first moment.
	for _, tier in { { 1, 0.03 }, { 0.35, 0.06 } } do
		snowy(host("SnowThrone", v(0, 5.5, -1), v(27, 10, 33)), "Snow", "snow", 30 * tier[1], tier[2], 0.3, 12)
		snowy(host("SnowHall", v(0, 2.6, 57), v(25, 10.5, 66)), "Snow", "snow", 44 * tier[1], tier[2], 0.3, 12)
	end
	-- Under the crystals of the roof it is thicker, and some of it is whole flakes.
	for _, tier in { { 1, 0.07 }, { 0.4, 0.11 } } do
		snowy(host("CrownThrone", v(0, 7, 0), v(8, 10, 28)), "Flakes", "flake-2", 8 * tier[1], tier[2], 0.42, 11)
		snowy(host("CrownHall", v(0, 5, 55), v(7, 10, 62)), "Flakes", "flake-3", 10 * tier[1], tier[2], 0.42, 11)
	end

	local court = host("Court", seat + v(0, 2.4, 0.2), v(9, 5, 7))
	motes(court, "Dust", {
		Texture = image("mote"),
		Rate = 22,
		Lifetime = NumberRange.new(4, 7),
		Speed = NumberRange.new(0.03, 0.14),
		SpreadAngle = Vector2.new(180, 180),
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.045), NumberSequenceKeypoint.new(1, 0.03) }),
		Transparency = TWINKLES,
		Color = COLD,
		Additive = true,
		NoiseStrength = 0.12,
	})
	-- Stars are born beside her and over her, never before her or on her train.
	local beside = {
		host("StarsLeft", stands + v(-3.6, 2.9, -0.4), v(3.0, 4.0, 2.4)),
		host("StarsRight", stands + v(3.7, 3.1, -0.4), v(2.8, 3.6, 2.4)),
		host("StarsOver", stands + v(0, 4.9, -0.6), v(4.4, 1.6, 1.6)),
	}
	for _, place in beside do
		motes(place, "Glints", {
			Texture = image("glint"),
			Rate = 0.5,
			Lifetime = NumberRange.new(0.6, 1.1),
			Speed = NumberRange.new(0, 0),
			Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0), NumberSequenceKeypoint.new(0.4, 0.4), NumberSequenceKeypoint.new(1, 0) }),
			RotSpeed = NumberRange.new(-20, 20),
			Color = GLINT,
			Additive = true,
		})
	end

	-- The breath of the throne room, over the threshold into the hall.
	local door = host("Threshold", v(0, 0.6, 18.6), v(5.4, 0.5, 1.8))
	local breath = motes(door, "Mist", {
		Texture = image("mist"),
		Rate = 5,
		ContentShader = shader(`{MIST}Door`, string.format(MIST_SOURCE, scale, 0, 1.9)),
		Lifetime = NumberRange.new(4, 6),
		Speed = NumberRange.new(0.35, 0.7),
		EmissionDirection = Enum.NormalId.Back,
		SpreadAngle = Vector2.new(6, 28),
		Drag = 0.12,
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.9), NumberSequenceKeypoint.new(1, 2.6) }),
		Rotation = NumberRange.new(0, 360),
		RotSpeed = NumberRange.new(-9, 9),
		Transparency = veil(0.88, 0.3),
		Color = MIST_BLUE,
		Brightness = 1,
		LightEmission = 0.3,
	})
	local arch = host("Arch", v(0, 4.4, 19.4), v(6.4, 8.4, 1.8))
	local sparks = motes(arch, "Glints", {
		Texture = image("glint"),
		Rate = 7,
		Lifetime = NumberRange.new(0.5, 1),
		Speed = NumberRange.new(0, 0),
		ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface,
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0), NumberSequenceKeypoint.new(0.35, 0.34), NumberSequenceKeypoint.new(1, 0) }),
		Color = GLINT,
		Additive = true,
	})

	-- Light streams in from all round and is with her hand when it ends, wherever the hand has gone.
	local hands: { Part }, streams: { ParticleEmitter } = {}, {}
	for _, side in { "Left", "Right" } do
		local ball = host(`{side}Hand`, stands + v(0, 1.4, 0.3), v(5.2, 5.2, 5.2))
		table.insert(hands, ball)
		table.insert(streams, motes(ball, "Stream", {
			Texture = image("mote"),
			Rate = 170,
			MaxParticles = 170,
			Lifetime = NumberRange.new(0.62, 0.78),
			Shape = Enum.ParticleEmitterShape.Sphere,
			ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface,
			ShapeInOut = Enum.ParticleEmitterShapeInOut.Inward,
			Speed = NumberRange.new(3.3, 3.5),
			LockedToPart = true,
			Orientation = Enum.ParticleOrientation.VelocityParallel,
			Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.03), NumberSequenceKeypoint.new(1, 0.085) }),
			Squash = NumberSequence.new(0.6, 2.6),
			Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1), NumberSequenceKeypoint.new(0.35, 0.35), NumberSequenceKeypoint.new(1, 0) }),
			Color = VIOLET,
			Additive = true,
		}))
	end
	local heart = host("Heart", stands + v(0, 1.4, 0.3), v(0.3, 0.3, 0.3))
	table.insert(streams, motes(heart, "Star", {
		Texture = image("glint"),
		Rate = 16,
		Lifetime = NumberRange.new(0.14, 0.26),
		Speed = NumberRange.new(0, 0),
		LockedToPart = true,
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.5), NumberSequenceKeypoint.new(0.5, 1.15), NumberSequenceKeypoint.new(1, 0.4) }),
		Rotation = NumberRange.new(-12, 12),
		Color = VIOLET,
		Additive = true,
		ZOffset = 0.4 * scale,
	}))

	local function lamp(name: string, color: Color3, range: number): (Part, PointLight)
		local holder = host(name, stands + v(0, 1.6, 0.8), v(0.1, 0.1, 0.1))
		local light = Instance.new("PointLight")
		light.Color = color
		light.Range = range * scale
		light.Brightness = 0
		light.Shadows = false
		light.Enabled = false
		light.Parent = holder
		return holder, light
	end
	-- From the burst on this lamp stands behind her, before the plate of the throne, and the flash and its powder come from
	-- there: her head and her raised hand stay dark against them.
	local handAt, hand = lamp("HandLamp", rgb(150, 110, 255), 15)
	local floorAt, floor = lamp("CircleLamp", rgb(90, 195, 255), 11)
	floorAt.Position = v(0, 1.1, 0) * scale

	local bursts: { Burst } = {}
	-- The engine gives every mote of an emitter the same size, so what should be mixed is made of a few emitters: `share`
	-- is how many of a size and how large against the curve.
	local function burst(name: string, tiers: { { number } }, set: { [string]: any }, from: Part?)
		for index, tier in tiers do
			set.Enabled = false
			set.Shape = Enum.ParticleEmitterShape.Sphere
			local emitter = motes(from or heart, `{name}{index}`, set, tier[2])
			table.insert(bursts, { Emitter = emitter, At = Beat.BURST, Count = tier[1] })
		end
	end
	burst("Flash", { { 1, 1 } }, {
		Texture = image("glint"),
		Lifetime = NumberRange.new(0.2, 0.2),
		Speed = NumberRange.new(0, 0),
		Size = NumberSequence.new(2.2, 0.3),
		Transparency = FADES,
		Color = GLINT,
		Additive = true,
	}, handAt)
	-- They fly on outwards from where they are born: { how many at each place, how large }.
	for index, side in { Enum.NormalId.Left, Enum.NormalId.Right, Enum.NormalId.Top } do
		for _, tier in { { 8, 0.5 }, { 4, 1 }, { 1, 1.8 } } do
			local stars = motes(beside[index], "Stars", {
				Enabled = false,
				Texture = image("glint"),
				Lifetime = NumberRange.new(0.7, 2.4),
				Speed = NumberRange.new(0.5, 5),
				EmissionDirection = side,
				SpreadAngle = Vector2.new(35, 35),
				Drag = 2.6,
				Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.1), NumberSequenceKeypoint.new(0.2, 0.38), NumberSequenceKeypoint.new(1, 0) }),
				RotSpeed = NumberRange.new(-40, 40),
				Color = GLINT,
				Additive = true,
			}, tier[2])
			table.insert(bursts, { Emitter = stars, At = Beat.BURST + 0.06, Count = tier[1] })
		end
	end
	burst("Dust", { { 260, 0.6 }, { 120, 1.2 }, { 30, 1.7 } }, {
		Texture = image("mote"),
		Lifetime = NumberRange.new(1.5, 5.2),
		Speed = NumberRange.new(2, 17),
		Drag = 2.1,
		Acceleration = v(0, -0.12, 0),
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.1), NumberSequenceKeypoint.new(1, 0.035) }),
		Transparency = TWINKLES,
		Color = COLD,
		Additive = true,
		NoiseStrength = 0.2,
	})
	burst("Powder", { { 9, 1 } }, {
		Texture = image("mist"),
		ContentShader = shader(`{MIST}Dais`, string.format(MIST_SOURCE, scale, seat.Y, 6)),
		Lifetime = NumberRange.new(1.1, 1.9),
		Speed = NumberRange.new(2.5, 6),
		Drag = 2.4,
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.9), NumberSequenceKeypoint.new(1, 3.4) }),
		Rotation = NumberRange.new(0, 360),
		RotSpeed = NumberRange.new(-20, 20),
		Transparency = NumberSequence.new(0.9, 1),
		Color = MIST_BLUE,
		Brightness = 1.3,
		LightEmission = 0.5,
	}, handAt)
	-- Chips of the same cut stone as the large shards. They stay small and dim: a large one tears to a white scrap in the picture.
	for _, kind in { "a", "c" } do
		burst(`Chips-{kind}`, { { 30, 0.6 } }, {
			Mesh = `demoassets/IceThrone/mesh/ice/shard-{kind}__GemPale.amesh`,
			MeshCastShadow = false,
			MeshRoughness = 0.08,
			Lifetime = NumberRange.new(1.4, 3.6),
			Speed = NumberRange.new(4, 16),
			Drag = 1.9,
			Acceleration = v(0, -1.1, 0),
			RotSpeed = NumberRange.new(-420, 420),
			Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.2), NumberSequenceKeypoint.new(0.75, 0.2), NumberSequenceKeypoint.new(1, 0) }),
			Color = ColorSequence.new(rgb(150, 220, 255)),
			LightEmission = 0.4,
		})
	end
	-- Sparks that keep to the edge of the ring of light: a thing slowed by `Drag` runs by the same law as it does.
	local skirt = host("Skirt", stands + v(0, 0.12, 0), v(0.6, 0.1, 0.6))
	local ring = motes(skirt, "Edge", {
		Texture = image("mote"),
		Enabled = false,
		Shape = Enum.ParticleEmitterShape.Disc,
		ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface,
		Lifetime = NumberRange.new(0.7, 2.6),
		Speed = NumberRange.new(26, 29),
		Drag = 1.5,
		Acceleration = v(0, -1.7, 0),
		Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.12), NumberSequenceKeypoint.new(1, 0.05) }),
		Transparency = FADES,
		Color = COLD,
		Additive = true,
	})
	table.insert(bursts, { Emitter = ring, At = Beat.BURST, Count = 210 })

	-- Then large flakes come down slowly over the dais and the medallion.
	local sky = host("After", v(0, 6.2, -7), v(15, 5, 24))
	local falling: { ParticleEmitter } = {}
	for index, picture in { "flake-1", "flake-4" } do
		local flakes = snowy(sky, `Large{index}`, picture, 26 / index, 0.09 + 0.05 * index, 0.8, 5)
		flakes.Enabled = false
		flakes.MaxParticles = 90
		table.insert(falling, flakes)
	end

	return setmetatable({
		_scale = scale,
		_bursts = bursts,
		_streams = streams,
		_hands = hands,
		_heart = heart,
		_wind = { breath, sparks },
		_falling = falling,
		_hand = hand,
		_floor = floor,
		_handAt = handAt,
		_behind = (stands + v(0, 2.35, -0.65)) * scale,
		Emitters = count,
	}, Motes)
end

local function switch(list: { ParticleEmitter }, on: boolean)
	for _, emitter in list do
		if emitter.Enabled ~= on then
			emitter.Enabled = on
		end
	end
end

local function shine(light: PointLight, power: number, scale: number)
	local on = power > 0.02
	if light.Enabled ~= on then
		light.Enabled = on
	end
	if on then
		light.Brightness = power * scale * scale
	end
end

-- Everything that a cast throws at once, between the last moment and this one.
function Motes.Burst(self: Motes, before: number, at: number)
	if before < Beat.BURST and Beat.BURST <= at then
		self._handAt.Position = self._behind
	end
	for _, one in self._bursts do
		if before < one.At and one.At <= at then
			one.Emitter:Emit(one.Count)
		end
	end
end

function Motes.Step(self: Motes, at: number, risen: number, awake: boolean, left: Vector3, right: Vector3, heart: Vector3)
	local scale = self._scale
	local gathers = at > 0.05 and at < Beat.HOLD - 0.25
	switch(self._streams, gathers)
	switch(self._wind, awake)
	switch(self._falling, at > Beat.BURST + 0.5 and at < Beat.SETTLE + 1)
	if at > 0 and at <= Beat.BURST + 0.5 then
		self._hands[1].Position = left * scale
		self._hands[2].Position = right * scale
		self._heart.Position = heart * scale
	end
	local flash = Beat.Flash(at)
	local charge = Beat.Charge(at)
	shine(self._hand, 4 * charge + 15 * flash, scale)
	-- Behind and over her, so it rims her and lights the ice, not her gown.
	if charge > 0 or flash > 0.02 then
		self._handAt.Position = if at < Beat.BURST then (heart + v(0, 0.9, -0.9)) * scale else self._behind
		self._hand.Color = rgb(150, 110, 255):Lerp(rgb(170, 226, 255), math.clamp(flash * 4, 0, 1))
	end
	shine(self._floor, 3.5 * Beat.Circle(at, risen), scale)
end

return Motes
