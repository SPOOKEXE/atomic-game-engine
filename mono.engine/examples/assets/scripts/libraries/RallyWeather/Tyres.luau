--!strict
-- What four tyres do to a wet road: torn sheets of water that leave the tread and the side of each tyre and fray into
-- streaks, mist where they have broken up, a low trail over the wheel tracks, smoke when they slide, mud, clods and torn grass off the asphalt, and dark tracks where rubber has
-- pushed the water away.

local Lighting = game:GetService("Lighting")
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)

type CarState = Types.CarState
type Wheel = Types.Wheel

-- Thrown water is grey: road dirt at the tread, paler where it has spread. It must stay darker than the sky behind it.
local CORE, MIST = Color3.fromRGB(118, 123, 126), Color3.fromRGB(158, 164, 168)
local SHEET = Color3.fromRGB(104, 109, 112)
-- Metres a second under which a tyre throws nothing (30 km/h), and at which it throws all it can.
local THROWS, THROWS_ALL = 8.4, 29
-- Metres from a rear wheel's middle back to where its water comes out from under the bumper. Started at the tread it
-- would lie over the tail as a pasted white patch.
local OVERHANG = 0.95
local TRACK_SPACE = 0.42 -- metres between two marks of one track
local TRACK_LENGTH = 0.8
local MOST_TRACKS = 440 -- both rear wheels together
local TRACK_SECONDS = 30

-- An emitter and the highest rate it is ever asked for.
type Valve = { Emitter: ParticleEmitter, Most: number }

-- What only the rear tyres throw. The front ones have no plume thick enough to hold a sheet: each would stand free on the
-- road beside the car as a white feather.
type Rear = {
	Core: Valve,
	Jets: Valve,
	Low: Valve,
	Splash: Valve,
	Smoke: Valve,
	Mud: Valve,
	Clods: Valve,
	Blades: Valve,
	Stones: Valve,
}

type Trail = {
	-- Nozzles at the contact, each with its -Z where it throws: low along the road, up in a fan, flat aside, and up into
	-- the wake.
	Behind: Part,
	Above: Part,
	Beside: Part,
	Wake: Part,
	Plume: Valve,
	Drops: Valve,
	Rear: Rear?,
	Last: Vector3?,
	Lean: { [ParticleEmitter]: number }, -- degrees each emitter's pictures were last turned by, see `Aim`
	Dense: number, -- what the plume was last told, see `Swell`
	Large: number,
	Wet: number, -- how much water the tyre throws, 0 to 1, for the road it met just now
}

-- What a tyre throws from the thinnest film, and from a road nobody has described.
local FILM, EVEN = 0.25, 0.35

-- Metres a second at full speed that a front and a rear tyre throw to their own side. The two plumes then pass left and
-- right of the chase camera, and the tail between them stays clear.
local FRONT_ASIDE, REAR_ASIDE = 1.2, 1.7

-- A plume's puff over its life: how much it covers at most, and how wide it is in metres at full speed.
-- The rear one gathers only behind the bumper: thick beside it, it would dissolve the car's corner.
local REAR_THICK = { Vector2.new(0, 0.05), Vector2.new(0.12, 0.18), Vector2.new(0.24, 0.42), Vector2.new(0.4, 0.4), Vector2.new(0.65, 0.17), Vector2.new(1, 0) }
local FRONT_THICK = { Vector2.new(0, 0.1), Vector2.new(0.12, 0.26), Vector2.new(0.5, 0.15), Vector2.new(1, 0) }
local REAR_WIDE = { Vector2.new(0, 0.26), Vector2.new(0.12, 0.6), Vector2.new(0.4, 1.1), Vector2.new(0.7, 1.45), Vector2.new(1, 1.7) }
local FRONT_WIDE = { Vector2.new(0, 0.18), Vector2.new(0.15, 0.4), Vector2.new(0.5, 0.75), Vector2.new(1, 1.2) }

local Tyres = {}
Tyres.__index = Tyres

export type Tyres = typeof(setmetatable(
	{} :: {
		Trails: { Trail },
		Track: ProjectedDecal,
		-- How deep the water stands at a place of the road, 0 to 1. Nil takes an even film.
		Puddle: ((along: number, aside: number) -> number)?,
	},
	Tyres
))

-- What every puff's picture passes through. A puff faces the camera, so all of it lies at one depth, and it is gone before
-- that depth is 1 m: a puff that crosses the lens would else fog the whole picture and leave it in a single frame. It starts
-- to thin beside the car's tail, or a plume the car has steered away from would hang before the trees as a cloud of its own.
-- `gl_FragCoord` is the draw's own; the hook is built into the engine's cloud programs too, where nothing is near.
-- The road cuts a flat picture in a hard level line, so each one also thins out downwards, however it is turned: the
-- derivatives say how high above its own middle a pixel lies, -1 to 1.
-- The brake lamps stand a hand's breadth from the spray and would dye all of it.
-- Sheets that start on the road keep their foot: BOTTOM is where that thinning begins and ends.
local HOOK = [[
vec4 Content(ContentInput i) {
	vec4 colour = i.Colour;
#if defined(MEDIUM_SHADOW_SAMPLER) && MEDIUM_UNIFORM_SET == 3
	colour.a *= smoothstep(1.0, 3.5, 1.0 / gl_FragCoord.w);
	vec2 x = dFdx(i.UV), y = dFdy(i.UV);
	float riseX = dFdx(i.WorldPosition.y), riseY = dFdy(i.WorldPosition.y);
	vec2 rise = vec2(riseX * y.y - riseY * x.y, riseY * x.x - riseX * y.x);
	float high = dot(rise, i.UV - 0.5) * sign(x.x * y.y - x.y * y.x) / max(0.5 * (abs(rise.x) + abs(rise.y)), 1e-12);
	colour.a *= smoothstep(BOTTOM, high);
#endif
	float plain = max(colour.g, colour.b);
	colour.r = min(colour.r, mix(plain * 1.04, colour.r, 0.12));
	return colour;
}
]]

local function Hook(name: string, bottom: string): string
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = string.gsub(HOOK, "BOTTOM", bottom)
	shader.Parent = Lighting
	return shader.Name
end

-- A sheet of water as an open shutter sees it, four pictures of it. It leaves the tyre at the picture's foot, whole and half
-- clear, widens, tears into streaks along its flight and is gone at the top. White, its shape in the alpha.
local function Sheets(parent: Instance): string
	local side = 128
	local size = side * 2
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, 3 do
		local seed = cell * 13.7
		for row = 0, side - 1 do
			local y = (row + 0.5) / side
			-- It bends a little, and no two bend alike.
			local bend = 0.24 * math.noise(y * 1.3, seed + 1.1, 0.4) * y
			for column = 0, side - 1 do
				local x = ((column + 0.5) / side * 2 - 1 - bend) / (0.3 + 0.45 * math.sqrt(y))
				local alpha = 0
				if math.abs(x) < 1 then
					local streak = 0.8 * math.noise(x * 3.4, y * 1.1, seed + 2.3) + 0.6 * math.noise(x * 9.5, y * 1.6, seed + 5.9)
					local hole = math.noise(x * 2.6, y * 3.4, seed + 8.8)
					local fine = math.noise(x * 23, y * 3.1, seed + 3.7)
					-- The further from the tyre, the more of it are streaks.
					local water = 0.74 + (0.6 + 0.5 * y) * streak + (0.4 + 0.4 * y) * hole + 0.4 * y * fine - 0.42 * y - 0.45 * x * x
					local ends = math.clamp(y * 14, 0, 1) * math.min((1 - y) * 1.5, 1) ^ 2 * math.clamp((1 - math.abs(x)) * 2.2, 0, 1)
					-- Soft at every tear: cut off hard it would be a rag of cloth.
					water = math.clamp(water, 0, 1)
					alpha = water * water * ends
				end
				buffer.writeu8(pixels, ((cell // 2 * side + row) * size + cell % 2 * side + column) * 4 + 3, math.round(255 * alpha))
			end
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallySheets"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the picture of the water's sheets was refused")
	image.Parent = parent
	return image.ContentId
end

-- Earth and water flung from a tread as a sheet, in four pictures: whole, then holed, then in shreds, then loose drops. Its grain is
-- drawn out upwards, the way it flies, as an open shutter would. White, its shape in the alpha.
local function Torn(parent: Instance): string
	local side = 96
	local size = side * 2
	local pixels = buffer.create(size * size * 4)
	for row = 0, side - 1 do
		for column = 0, side - 1 do
			local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
			local bentX, bentY = x + math.noise(x * 1.7, y * 1.7, 5.2) * 0.7, y + math.noise(x * 1.7, y * 1.7, 14.9) * 0.7
			local away = math.sqrt(bentX * bentX + bentY * bentY)
			-- Threads of water are the ridges of a noise, drops the tops of a fine one.
			local ridge = 1 - math.abs(math.noise(x * 5.2 + y * 0.5, y * 1.3, 21.4)) * 4
			local lumps = math.noise(x * 4.3, y * 1.9, 7.7) * 0.9 + math.noise(x * 11, y * 2.6, 3.1) * 0.55
			local fine = math.noise(x * 17, y * 4.2, 9.8)
			local rim = math.clamp((1 - math.sqrt(x * x + y * y)) * 5, 0, 1)
			for age = 0, 3 do
				local water = 0.66 + lumps + 0.35 * ridge - (1.15 - 0.1 * age) * away - 0.24 * age
				local drops = (fine - 0.22 - 0.03 * age) * 4 * math.clamp(1.5 - 1.4 * away, 0, 1)
				local alpha = math.max(math.clamp(water * 1.5, 0, 1) * (0.55 + 0.45 * math.clamp(water, 0, 1)), math.clamp(drops, 0, 1) * 0.55) * rim
				local at = ((age // 2 * side + row) * size + age % 2 * side + column) * 4
				buffer.writeu32(pixels, at, 0xFFFFFF)
				buffer.writeu8(pixels, at + 3, math.round(255 * alpha))
			end
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyTorn"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the torn water's picture was refused")
	image.Parent = parent
	return image.ContentId
end

-- A soft ragged puff: white, its shape in the alpha.
local function Puff(parent: Instance): string
	local size = 96
	local pixels = buffer.create(size * size * 4)
	for row = 0, size - 1 do
		for column = 0, size - 1 do
			local x, y = (column + 0.5) / size * 2 - 1, (row + 0.5) / size * 2 - 1
			local reach = math.sqrt(x * x + y * y)
			local ragged = math.noise(x * 2.1, y * 2.1, 4.4) * 0.5 + math.noise(x * 4.7, y * 4.7, 8.1) * 0.3 + math.noise(x * 10, y * 10, 2.2) * 0.16
			local body = math.clamp(1.02 - reach * (1.05 - 0.45 * ragged), 0, 1)
			local fade = math.clamp((1 - reach) * 4, 0, 1)
			local alpha = body * body * (3 - 2 * body) * fade * math.clamp(0.72 + ragged, 0.2, 1)
			local at = (row * size + column) * 4
			buffer.writeu32(pixels, at, 0xFFFFFF)
			buffer.writeu8(pixels, at + 3, math.round(alpha * 255))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyPuff"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the puff's picture was refused")
	image.Parent = parent
	return image.ContentId
end

-- Water torn to mist, four pictures of it: a soft lumpy body with a faint grain that is drawn out the way it flies. Many of
-- them one behind the other make one plume; a strong grain would add up to white noise. White, its shape in the alpha.
local function Dust(parent: Instance): string
	local side = 160
	local size = side * 2
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, 3 do
		local seed = cell * 9.7
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
				local round = x * x + y * y
				local alpha = 0
				if round < 1 then
					local lumps = math.noise(x * 2.4, y * 1.0, seed + 0.3) * 0.9 + math.noise(x * 6.5, y * 1.8, seed + 4.9) * 0.7
					local body = math.clamp((1 - round) * (0.95 + lumps), 0, 1)
					local grain = math.clamp(0.5 + math.noise(x * 31, y * 4.5, seed + 7.1) * 0.8 + math.noise(x * 15, y * 3, seed + 2.2) * 0.8, 0, 1)
					alpha = body * (0.35 + 0.65 * body) * (0.6 + 0.6 * grain) * math.clamp((1 - round) * 3, 0, 1)
				end
				buffer.writeu8(pixels, ((cell // 2 * side + row) * size + cell % 2 * side + column) * 4 + 3, math.round(255 * math.clamp(alpha, 0, 1)))
			end
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyDust"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the dust's picture was refused")
	image.Parent = parent
	return image.ContentId
end

-- One stretch of track: two ribs of tread, soft at the ends so that stretches run into each other.
local function Tread(parent: Instance): string
	local wide, long = 32, 64
	local pixels = buffer.create(wide * long * 4)
	for row = 0, long - 1 do
		for column = 0, wide - 1 do
			local x, y = math.abs((column + 0.5) / wide * 2 - 1), math.abs((row + 0.5) / long * 2 - 1)
			local across = math.clamp((0.96 - x) * 7, 0, 1) * (0.72 + 0.28 * math.clamp((x - 0.25) * 4, 0, 1))
			local ends = math.clamp((1 - y) * 2.1, 0, 1)
			local worn = 0.8 + 0.4 * math.noise(column * 0.55, row * 0.09, 6.2)
			local at = (row * wide + column) * 4
			buffer.writeu32(pixels, at, 0xFFFFFF)
			buffer.writeu8(pixels, at + 3, math.clamp(math.round(across * ends * worn * 255), 0, 255))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyTread"
	image:Resize(wide, long)
	assert(image:FromBuffer(pixels), "the tread's picture was refused")
	image.Parent = parent
	return image.ContentId
end

local function Fade(...: number): NumberSequence
	local keys = {}
	local values = { ... }
	for index = 1, #values, 2 do
		table.insert(keys, NumberSequenceKeypoint.new(values[index], values[index + 1]))
	end
	return NumberSequence.new(keys)
end

local function Emitter(parent: Instance, name: string): ParticleEmitter
	local made = Instance.new("ParticleEmitter")
	made.Name = name
	made.EmissionDirection = Enum.NormalId.Front
	made.Rate = 0
	made.LightInfluence = 1
	made.LightEmission = 0
	made.Parent = parent
	return made
end

-- Lets a picture fade over some metres in front of the road and the car. An engine from before that property draws the
-- cut that `HOOK` already softens.
local function Soften(emitter: ParticleEmitter, metres: number)
	pcall(function()
		(emitter :: any).DepthFade = metres
	end)
end

local function Valve(emitter: ParticleEmitter, most: number): Valve
	return { Emitter = emitter, Most = most }
end

-- Lumps that fall again before the chase camera, some 4 m behind the wheel, runs into them. `squash` below nothing makes
-- a flat clod, above it a blade. The spread is narrow upwards (its first number), so they stay below the car's boot
-- and no dark square stands against the sky.
local function Solids(parent: Instance, name: string, color: Color3, size: number, squash: number): ParticleEmitter
	local made = Emitter(parent, name)
	made.Mesh = "engine.Cube"
	made.MeshCastShadow = false
	made.MeshMaxDistance = 60
	made.MeshRoughness = 0.7
	made.Color = ColorSequence.new(color)
	made.Size = Fade(0, size, 0.85, size, 1, 0)
	made.Squash = Fade(0, squash, 1, squash)
	made.Lifetime = NumberRange.new(0.18, 0.34)
	made.Acceleration = Vector3.new(0, -9.8, 0)
	made.RotSpeed = NumberRange.new(-700, 700)
	made.SpreadAngle = Vector2.new(7, 14)
	made.MaxParticles = 60
	return made
end

local function Nozzle(parent: Instance, name: string): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Anchored = true
	made.CanCollide = false
	made.CanQuery = false
	made.CanTouch = false
	made.CastShadow = false
	made.Transparency = 1
	made.Size = Vector3.new(0.2, 0.08, 0.16)
	made.Parent = parent
	return made
end

function Tyres.new(holder: Instance): Tyres
	local puff, dust, torn, sheets, hook = Puff(holder), Dust(holder), Torn(holder), Sheets(holder), Hook("RallySprayShader", "-0.85, 0.15")
	local standing = Hook("RallySheetShader", "-1.0, -0.7")

	local water = ColorSequence.new({
		ColorSequenceKeypoint.new(0, CORE),
		ColorSequenceKeypoint.new(0.3, CORE:Lerp(MIST, 0.5)),
		ColorSequenceKeypoint.new(1, MIST),
	})
	-- `SpreadAngle` holds degrees up and down first, then to the sides.
	local function Thrown(parent: Instance, name: string): ParticleEmitter
		local made = Emitter(parent, name)
		made.Texture = dust
		made.ContentShader = hook
		made.Color = water
		made.Rotation = NumberRange.new(0, 360)
		made.SoftParticles = true
		Soften(made, 0.25)
		return made
	end

	-- Water that is still whole. It is seen before the dark ground, where the paler grey of the mist would be white.
	local dark = ColorSequence.new(SHEET:Lerp(MIST, 0.35), MIST)
	local function Sheet(parent: Instance, name: string): ParticleEmitter
		local made = Thrown(parent, name)
		made.Color = dark
		made.Texture = sheets
		made.ContentShader = standing
		made.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		made.FlipbookMode = Enum.ParticleFlipbookMode.Random
		made.Squash = Fade(0, 0.35, 1, 0.6)
		made.Acceleration = Vector3.new(0, -9.8, 0)
		Soften(made, 0.08)
		return made
	end

	local trails: { Trail } = {}
	for index = 1, 4 do
		local rear = index > 2
		local behind = Nozzle(holder, `RallyTyre{index}`)
		local above = Nozzle(holder, `RallyFan{index}`)
		local beside = Nozzle(holder, `RallySheet{index}`)
		local wake = Nozzle(holder, `RallyWake{index}`)

		-- The body of the water: one plume that hangs on the tyre, narrow there, as high as the roof a car's length behind, and
		-- falling again. Its puffs keep close together, so that none is seen alone.
		local plume = Thrown(wake, "Plume")
		plume.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		plume.FlipbookMode = Enum.ParticleFlipbookMode.Random
		plume.Squash = Fade(0, 0.2, 1, 0.45)
		plume.Lifetime = if rear then NumberRange.new(0.5, 0.8) else NumberRange.new(0.3, 0.5)
		-- Spread from the road up to the roof and no higher. Before the pale road mist hardly shows, before the dark wood it
		-- does: a puff that rises over the horizon would hang there as a cloud without a car.
		plume.SpreadAngle = if rear then Vector2.new(4.5, 3.5) else Vector2.new(4, 3)
		plume.Drag = 0.5
		plume.Acceleration = Vector3.new(0.4, -7, 0.2)
		plume.MaxParticles = if rear then 90 else 34
		Soften(plume, 0.4)

		local drops = Thrown(above, "Drops")
		-- Single drops, each a soft faint line along its way: a white dot is what no shutter shows.
		drops.Texture = puff
		drops.Size = Fade(0, 0.04, 0.3, 0.075, 1, 0.06)
		drops.Squash = Fade(0, 2.6, 1, 2.2)
		drops.Color = ColorSequence.new(CORE:Lerp(MIST, 0.4))
		drops.Transparency = Fade(0, 0.75, 0.6, 0.8, 1, 1)
		drops.Lifetime = NumberRange.new(0.2, 0.6)
		drops.SpreadAngle = Vector2.new(8, 11)
		drops.Acceleration = Vector3.new(0, -9.8, 0)
		drops.MaxParticles = 60

		local only: Rear? = nil
		if rear then
			-- What the tread flings up: sheets that rise behind the tyre, tear and fall.
			local jets = Sheet(above, "Jets")
			jets.Size = Fade(0, 0.2, 0.3, 0.5, 1, 1.05)
			jets.Transparency = Fade(0, 0.65, 0.1, 0.36, 0.45, 0.6, 1, 1)
			jets.Lifetime = NumberRange.new(0.16, 0.4)
			-- No higher than the plume, or they fly before the wood as loose shreds.
			jets.SpreadAngle = Vector2.new(6, 7)
			jets.MaxParticles = 40

			-- What the side of the tyre pushes away, low and faint. It is gone before it leaves the plume.
			local splash = Sheet(beside, "Splash")
			splash.Size = Fade(0, 0.24, 0.3, 0.55, 1, 1.05)
			splash.Transparency = Fade(0, 0.85, 0.15, 0.68, 0.5, 0.8, 1, 1)
			splash.Lifetime = NumberRange.new(0.12, 0.26)
			splash.SpreadAngle = Vector2.new(4, 12)
			splash.MaxParticles = 26

			-- The thick of it, on the road right behind the tread. It stays under the bumper until the car has left it behind.
			local core = Thrown(wake, "Core")
			core.Color = ColorSequence.new(CORE:Lerp(MIST, 0.25), CORE:Lerp(MIST, 0.6))
			core.Size = Fade(0, 0.2, 0.3, 0.42, 1, 0.95)
			core.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			core.FlipbookMode = Enum.ParticleFlipbookMode.Random
			core.Squash = Fade(0, 0.3, 1, 0.5)
			core.Transparency = Fade(0, 0.65, 0.15, 0.45, 0.5, 0.62, 1, 1)
			core.Lifetime = NumberRange.new(0.16, 0.3)
			core.SpreadAngle = Vector2.new(2.5, 4)
			core.Acceleration = Vector3.new(0, -9.8, 0)
			core.MaxParticles = 26

			-- What stays over the wheel track, close to the road and drawn out along it.
			local low = Thrown(behind, "Low")
			low.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			low.FlipbookMode = Enum.ParticleFlipbookMode.Random
			low.Orientation = Enum.ParticleOrientation.VelocityParallel
			low.Rotation = NumberRange.new(0)
			low.Squash = Fade(0, 0.8, 1, 0.5)
			low.Size = Fade(0, 0.4, 0.3, 0.8, 1, 1.25)
			low.Transparency = Fade(0, 0.92, 0.2, 0.8, 0.6, 0.86, 1, 1)
			low.Lifetime = NumberRange.new(0.18, 0.36)
			low.SpreadAngle = Vector2.new(3, 7)
			low.MaxParticles = 26

			-- A tyre that slides on a wet road boils off little: a thin breath, no cloud.
			local smoke = Emitter(behind, "Smoke")
			smoke.Texture = puff
			smoke.ContentShader = hook
			smoke.Color = ColorSequence.new(MIST)
			smoke.Size = Fade(0, 0.3, 0.2, 0.6, 0.6, 1.1, 1, 1.4)
			smoke.Transparency = Fade(0, 0.92, 0.1, 0.82, 0.35, 0.88, 0.7, 0.96, 1, 1)
			smoke.Lifetime = NumberRange.new(0.45, 0.8)
			smoke.SpreadAngle = Vector2.new(9, 18)
			smoke.Rotation = NumberRange.new(0, 360)
			smoke.RotSpeed = NumberRange.new(-35, 35)
			smoke.Drag = 1
			smoke.Acceleration = Vector3.new(0.5, 0.3, 0.3)
			smoke.SoftParticles = true
			smoke.MaxParticles = 30

			local mud = Thrown(behind, "Mud")
			mud.Color = ColorSequence.new(Color3.fromRGB(21, 15, 10))
			mud.Texture = torn
			mud.Orientation = Enum.ParticleOrientation.VelocityParallel
			mud.Rotation = NumberRange.new(0)
			mud.Squash = Fade(0, 0.7, 1, 0.3)
			mud.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			mud.FlipbookMode = Enum.ParticleFlipbookMode.OneShot
			mud.Size = Fade(0, 0.18, 0.4, 0.56, 1, 0.8)
			mud.Transparency = Fade(0, 0.1, 0.5, 0.15, 1, 1)
			mud.Lifetime = NumberRange.new(0.2, 0.44)
			-- Low as the clods: brown over the roof is a stain on the sky.
			mud.SpreadAngle = Vector2.new(6, 16)
			mud.Acceleration = Vector3.new(0, -9.8, 0)
			mud.MaxParticles = 130

			only = {
				Core = Valve(core, 75),
				Low = Valve(low, 80),
				Splash = Valve(splash, 100),
				Jets = Valve(jets, 125),
				Smoke = Valve(smoke, 20),
				Mud = Valve(mud, 280),
				Clods = Valve(Solids(behind, "Clods", Color3.fromRGB(16, 11, 7), 0.024, -0.3), 150),
				Blades = Valve(Solids(behind, "Blades", Color3.fromRGB(22, 27, 9), 0.013, 2.2), 90),
				Stones = Valve(Solids(behind, "Stones", Color3.fromRGB(38, 35, 31), 0.010, -0.45), 85),
			}
		end
		table.insert(trails, {
			Behind = behind,
			Above = above,
			Beside = beside,
			Wake = wake,
			Plume = Valve(plume, if rear then 100 else 60),
			Drops = Valve(drops, 110),
			Rear = only,
			Last = nil,
			Lean = {},
			Dense = -1,
			Large = -1,
			Wet = EVEN,
		})
	end

	local track = Instance.new("ProjectedDecal")
	track.Name = "RallyTrack"
	track.ColorMap = Tread(holder)
	track.Color = Color3.fromRGB(19, 20, 21)
	track.ColorWeight = 0.9
	track.Transparency = 0.12
	-- Rubber on a wet road stops the mirror: that is what one sees of it.
	track.Roughness = 0.8
	track.SurfaceWeight = 0.95
	track.Size = Vector3.new(0.2, TRACK_LENGTH, 0.24)
	track.MaxStamps = MOST_TRACKS
	track.Lifetime = TRACK_SECONDS
	-- Seconds in which a mark comes in. At once, a hard grey strip would cut through the car's own mirror in the wet road.
	track.FadeInTime = 0.3
	track.FadeOutTime = 12
	track.FadeDistance = 120
	track.IgnoreTag = "RallyCar"
	track.Enabled = false
	track.Parent = holder

	return setmetatable({ Trails = trails, Track = track, Puddle = nil } :: any, Tyres)
end

-- Forgets the last drive: no marks, no line from the old place to the new.
function Tyres.Reset(self: Tyres)
	self.Track:Clear()
	for _, trail in self.Trails do
		trail.Last = nil
		trail.Wet = EVEN
	end
end

-- Each tyre meets its own water: one may run through a pool while the other stays on the crown. A pool is thrown up
-- at once, and the arch drips on for a moment after it.
local function Wet(self: Tyres, trail: Trail, wheel: Wheel, road: CFrame?, state: CarState, dt: number): number
	local wanted = EVEN
	if road ~= nil and self.Puddle ~= nil then
		local off = road:PointToObjectSpace(wheel.Contact)
		wanted = FILM + (1 - FILM) * self.Puddle(state.Along - off.Z, state.Aside + off.X)
	end
	local speed = if wanted > trail.Wet then 30 else 4
	trail.Wet += (wanted - trail.Wet) * (1 - math.exp(-dt * speed))
	return trail.Wet
end

local function Rate(valve: Valve, rate: number)
	local emitter = valve.Emitter
	local whole = math.round(rate)
	-- A write reaches the renderer, so a wheel that does nothing new writes nothing.
	if emitter.Rate ~= whole then
		emitter.Rate = whole
	end
end

-- How dense a plume is and how large, both 0 to 1. The number of its puffs stays, for with fewer of them it would come apart
-- into single tufts. A write goes to all puffs in the air, so it is done in small steps and only when one is taken.
local function Swell(trail: Trail, strength: number, large: number)
	local shown, big = math.ceil(strength * 20) / 20, math.round(large * 12) / 12
	if trail.Dense == shown and trail.Large == big then
		return
	end
	trail.Dense, trail.Large = shown, big
	local emitter = trail.Plume.Emitter
	local thick, wide = if trail.Rear then REAR_THICK else FRONT_THICK, if trail.Rear then REAR_WIDE else FRONT_WIDE
	local clear: { NumberSequenceKeypoint }, size: { NumberSequenceKeypoint } = {}, {}
	for index, key in thick do
		clear[index] = NumberSequenceKeypoint.new(key.X, 1 - key.Y * shown)
	end
	for index, key in wide do
		size[index] = NumberSequenceKeypoint.new(key.X, key.Y * big)
	end
	emitter.Transparency, emitter.Size = NumberSequence.new(clear), NumberSequence.new(size)
end

-- Turns an emitter's next pictures along the way its water takes over the screen. The camera goes with the car, so an open
-- shutter draws the water along `flow`, its way as the car sees it, and not along its way over the road.
local function Aim(trail: Trail, emitter: ParticleEmitter, at: Vector3, flow: Vector3, spread: number)
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil then
		return
	end
	-- A little on from where it starts, for there most of it is seen.
	local from = camera.CFrame:PointToObjectSpace(at + flow * 0.06)
	local to = camera.CFrame:PointToObjectSpace(at + flow * 0.16)
	if from.Z > -0.5 or to.Z > -0.5 then
		return
	end
	local right, up = to.X / -to.Z - from.X / -from.Z, to.Y / -to.Z - from.Y / -from.Z
	-- `Rotation` turns a picture that faces the camera clockwise.
	local lean = math.deg(math.atan2(right, up))
	local last = trail.Lean[emitter]
	if last == nil or math.abs((lean - last + 180) % 360 - 180) > 4 then
		trail.Lean[emitter] = lean
		emitter.Rotation = NumberRange.new(lean - spread, lean + spread)
	end
end

local function Mark(self: Tyres, trail: Trail, wheel: Wheel, sliding: number)
	local at = wheel.Contact
	if not wheel.Grounded or wheel.Surface ~= "Asphalt" or sliding < 0.28 then
		trail.Last = nil
		return
	end
	local last = trail.Last
	if last == nil then
		trail.Last = at
		return
	end
	local moved = at - last
	local length = moved.Magnitude
	if length < TRACK_SPACE then
		return
	end
	trail.Last = at
	-- A frame that hung, or a car put elsewhere.
	if length > 6 then
		return
	end
	local ahead = moved / length
	local across = ahead:Cross(Vector3.yAxis).Unit
	local up = across:Cross(ahead)
	local steps = math.max(math.round(length / TRACK_SPACE), 1)
	for step = 1, steps do
		local place = last + moved * (step / steps)
		self.Track:Stamp(CFrame.lookAt(place, place + up, ahead))
	end
end

function Tyres.Step(self: Tyres, state: CarState, dt: number)
	local velocity = state.Velocity
	local pace = velocity.Magnitude
	local ahead = if pace > 0.5 then velocity / pace else state.Frame.LookVector
	local road = if self.Puddle ~= nil then Path.Frame(state.Along, state.Aside) else nil
	for index, trail in self.Trails do
		local wheel = state.Wheels[index]
		if wheel == nil then
			continue
		end
		-- The tread's speed over the ground is what throws the water.
		local tread = math.abs(wheel.SpinSpeed) * Vehicle.WheelRadius
		local spun = math.abs(tread - pace)
		local sliding = if pace > 2 or spun > 3 then math.clamp(wheel.Slip, 0, 1) else 0
		local grounded, surface = wheel.Grounded, wheel.Surface
		local hard, grass = surface == "Asphalt", surface == "Grass"
		local only = trail.Rear

		-- Earth and turf drink the water: there is nearly no mist over them, and nothing smokes.
		local held = if hard then 1 elseif grass then 0 else 0.25
		local thrown = if grounded then math.clamp((pace - THROWS) / (THROWS_ALL - THROWS), 0, 1) else 0
		local wet = if hard and grounded then Wet(self, trail, wheel, road, state, dt) else trail.Wet * 0.5
		Rate(trail.Plume, trail.Plume.Most * (if thrown > 0 and held > 0 then 1 else 0))
		Swell(trail, math.sqrt(thrown) * held * (0.42 + 0.58 * wet), 0.5 + 0.5 * thrown)
		Rate(trail.Drops, trail.Drops.Most * thrown * held * (0.3 + 0.7 * wet))
		local pool = if hard then math.clamp((wet - 0.5) / 0.35, 0, 1) else 0
		-- A rear tyre that slides shoves a sheet of water before its side wall. Only the one on the outside of the slide has
		-- the road free before it: the other one's goes under the car.
		local out = state.Frame.RightVector * (if index % 2 == 1 then -1 else 1)
		local side = velocity - wheel.Frame.LookVector * velocity:Dot(wheel.Frame.LookVector)
		local free = side.Magnitude > 1 and side:Dot(out) > 0
		local shoved = if only and hard and free then math.clamp((sliding - 0.15) / 0.45, 0, 1) else 0
		-- Even a thin film leaves the side of the tyre as a low sheet.
		local sheet = if hard and thrown > 0 then math.max(pool, shoved, 0.25 + 0.35 * wet) else 0
		if only then
			Rate(only.Splash, only.Splash.Most * thrown * sheet)
		end

		-- Water keeps most of the car's speed, or it would be behind the chase camera at once.
		local along = ahead * (0.7 * pace) - wheel.Frame.LookVector * (0.35 * math.min(spun, 14))
		local share = 0.4 + 0.6 * math.min(pace / 25, 1)
		-- The front tyres' water shows at the tread, the rear ones' from under the bumper on.
		local from = if only
			then wheel.Contact - state.Frame.LookVector * OVERHANG + Vector3.new(0, 0.14, 0)
			else wheel.Contact - ahead * 0.24 + Vector3.new(0, 0.1, 0)
		local low = along + out * ((if only then REAR_ASIDE else FRONT_ASIDE) * share) + Vector3.new(0, 0.6 + 0.065 * pace, 0)
		local fan = along + out * ((if only then REAR_ASIDE + 0.9 else FRONT_ASIDE) * share) + Vector3.new(0, 0.9 + 0.07 * pace, 0)
		trail.Behind.CFrame = CFrame.lookAt(from, from + low)
		local root = if only and hard then wheel.Contact - ahead * 0.16 + Vector3.new(0, 0.08, 0) + out * 0.08 else from
		trail.Above.CFrame = CFrame.lookAt(root, root + fan)
		local speed, rise = low.Magnitude, fan.Magnitude
		trail.Drops.Emitter.Speed = NumberRange.new(rise * 0.7, rise * 1.3)
		if thrown > 0 then
			-- It rises from the back of the tyre itself, under the bumper, and as high as the roof.
			local up = along * 1.08 + out * ((if only then 1.5 else 1.9) * share) + Vector3.new(0, if only then 0.9 + 0.06 * pace else 0.6 + 0.035 * pace, 0)
			local start = wheel.Contact - ahead * 0.3 + out * 0.12 + Vector3.new(0, 0.14, 0)
			trail.Wake.CFrame = CFrame.lookAt(start, start + up)
			trail.Plume.Emitter.Speed = NumberRange.new(up.Magnitude * 0.9, up.Magnitude * 1.06)
			Aim(trail, trail.Plume.Emitter, start, up - velocity, 16)
			Aim(trail, trail.Drops.Emitter, from, fan - velocity, 14)
			if only and hard then
				Aim(trail, only.Core.Emitter, start, up - velocity, 14)
			end
		end
		if only and sheet > 0 then
			local way = if shoved > pool then side.Unit * 1.5 else out
			local flat = along + way * (2 + 0.1 * pace) + Vector3.new(0, 0.8 + 0.035 * pace + 1.4 * shoved, 0)
			-- It leaves the side of the tyre where that meets the road.
			local foot = wheel.Contact + way * 0.13 + Vector3.new(0, 0.07, 0)
			trail.Beside.CFrame = CFrame.lookAt(foot, foot + flat)
			only.Splash.Emitter.Speed = NumberRange.new(flat.Magnitude * 0.9, flat.Magnitude * 1.08)
			Aim(trail, only.Splash.Emitter, foot, flat - velocity, 10)
		end

		if only then
			local digging = math.clamp(sliding * 1.3 + thrown * 0.5, 0, 1) * math.clamp(math.max(pace, spun) / 9, 0, 1)
			local dug = if grounded then digging else 0
			Rate(only.Low, if hard then only.Low.Most * thrown * (0.4 + 0.6 * wet) else 0)
			Rate(only.Core, if hard then only.Core.Most * thrown * (0.35 + 0.65 * wet) else 0)
			Rate(only.Jets, if hard then only.Jets.Most * thrown * (0.3 + 0.5 * wet + 0.2 * sliding) else 0)
			Rate(only.Smoke, if grounded and hard then only.Smoke.Most * math.clamp((sliding - 0.2) / 0.5, 0, 1) else 0)
			Rate(only.Mud, if hard then 0 elseif grass then only.Mud.Most * dug else 60 * dug)
			Rate(only.Clods, if grass then only.Clods.Most * dug else 0)
			Rate(only.Blades, if grass then only.Blades.Most * dug else 0)
			Rate(only.Stones, if surface == "Gravel" then only.Stones.Most * dug else 0)
			if hard then
				only.Jets.Emitter.Speed = NumberRange.new(rise * 0.86, rise * 1.08)
				Aim(trail, only.Jets.Emitter, root, fan - velocity, 18)
				only.Low.Emitter.Speed = NumberRange.new(speed * 0.45, speed * 0.75)
				local flow = trail.Plume.Emitter.Speed
				only.Core.Emitter.Speed = NumberRange.new(flow.Min * 0.94, flow.Max * 0.98)
				if sliding > 0.1 then
					only.Smoke.Emitter.Speed = NumberRange.new(speed * 0.5, speed * 0.9)
				end
			elseif dug > 0 then
				only.Mud.Emitter.Speed = NumberRange.new(speed * 0.9, speed * 1.08)
				local flung = NumberRange.new(speed * 0.84, speed * 1.06)
				only.Clods.Emitter.Speed, only.Blades.Emitter.Speed, only.Stones.Emitter.Speed = flung, flung, flung
			end
			Mark(self, trail, wheel, sliding)
		end
	end
end

return Tyres
