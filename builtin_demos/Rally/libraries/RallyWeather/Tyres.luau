--!strict
--!optimize 2
-- What four tyres do to a wet road: how much water each tears to mist, which `Wake` draws, the single drops that fly in it, the
-- loose water of a wheel that spins, mud, clods and torn grass off the asphalt, and dark tracks where rubber has pushed the
-- water away.

local Lighting = game:GetService("Lighting")
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Ask = require(script.Parent.Parent.RallyShared.Ask)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

type CarState = Types.CarState
type Wheel = Types.Wheel

-- Thrown water is grey: at speed as light as the haze over the road and never as the road's glare.
local HAZE = Color3.fromRGB(110, 115, 116)
-- Metres a second under which a tyre throws nothing (30 km/h), and at which it throws all it can.
local THROWS, THROWS_ALL = 8.4, 29
-- Metres from a rear wheel's middle back to where its water comes out from under the bumper. Started at the tread it
-- would lie over the tail as a pasted white patch.
local OVERHANG = 0.95
-- How much of the finest water, too small to see as drops, lies between them, 0 to 1. More than a breath of it is smoke.
local BREATH = 0.08
-- How the mist grows with speed: below 1 there is much of it early.
local MIST_GROWS = 0.75
-- How many drops a merely wet road gives against a pool, and how much more a full slide wrings out of it.
local DAMP, WRUNG = 0.2, 0.15
local TRACK_SPACE = 0.42 -- metres between two marks of one track
local TRACK_LENGTH = 0.8
local MOST_TRACKS = 440 -- both rear wheels together
local TRACK_SECONDS = 30

-- An emitter and the highest rate it is ever asked for.
type Valve = { Emitter: ParticleEmitter, Most: number }

-- What only the rear tyres throw: the front ones' lies hidden behind the car.
type Rear = {
	Beads: Valve,
	Stern: Part, -- the beads' nozzle
	Mud: Valve,
	Clods: Valve,
	Blades: Valve,
	Stones: Valve,
}

type Trail = {
	-- Nozzles at the contact, each with its -Z where it throws: low along the road, and up in a fan.
	Behind: Part,
	Above: Part,
	Drops: Valve,
	Kick: Part, -- the nozzle of the two that a spinning wheel throws
	Fan: Valve,
	Flung: Valve,
	Patch: number, -- how much of its water the road under the tyre still has, 0 to 1
	Rear: Rear?,
	Last: Vector3?,
	Wet: number, -- how much water the tyre throws, 0 to 1, for the road it met just now
	Mist: number, -- how much of it is torn to mist, 0 to 1: `Wake` draws that
	Pool: number, -- how deep the pool under it is for the plume, 0 to 1, and how far it slides: both come and go over a few ticks
	Slides: number,
	Full: number, -- how much of the whole plume its water makes, 0 to 1. Drawn only
}

-- What a tyre throws from the thinnest film, and from a road nobody has described.
local FILM, EVEN = 0.25, 0.35

-- A merely wet road gives a tyre a low narrow plume, a pool more, and a slide or a fast car the whole one. From which to which depth a
-- pool counts and what share of the plume it gives; from which to which sine of the car's slant a slide counts; metres a second from
-- which and by which the car has the whole plume, 90 and 100 km/h; and how fast pool and slide come and go, shares a second.
local POOL_FROM, POOL_WHOLE, POOL_GIVES = 0.30, 0.95, 0.30
local SLANT_FROM, SLANT_WHOLE = 0.10, 0.30
local FAST_FROM, FAST_WHOLE = 25, 27.8
local FULL_COMES, FULL_GOES = 9, 4

-- Metres a second at full speed that a front and a rear tyre throw to their own side. The two plumes then pass left and
-- right of the tail, which stays clear between them.
local FRONT_ASIDE, REAR_ASIDE = 1.6, 2.4
-- What a wheel that spins under gas throws backwards from its contact: a short low dense fan. Metres a second of tread over
-- road at which it begins and at which it is whole, and the share of the spin that the water flies away with.
local SPINS_FROM, SPINS_WHOLE, SPIN_KEEPS = 1.5, 8, 0.5
-- Metres a second of the car from which these loose drops become fewer, for the wind tears them to mist, and at which none is left.
local LOOSE_TO, LOOSE_GONE = 9, 17
-- How light this water is at the tyre and where it falls, and metres a second it rises: at rest, and more for each of the spin.
local LOOSE_NEAR, LOOSE_FAR, LOOSE_RISES = Color3.fromRGB(78, 82, 83), Color3.fromRGB(96, 101, 102), Vector2.new(0.45, 0.075)
-- The tyre throws the water off the patch it stands on: metres of spin that take most of it, metres of new road that bring it
-- back, and what the rain alone keeps there. So the first moment is the strongest and a car that stands builds no cloud.
local PATCH_THROWN, PATCH_NEW, PATCH_RAIN = 2.2, 0.7, 0.03

-- The loose water of a spinning wheel comes in gusts and not as an even tube: gusts a second.
local GUSTS = 5
-- Half the car's length and width, for where its tail ends however it stands to its way.
local HALF_LONG, HALF_WIDE = 2.0, 0.85
-- The large drops that fly before the mist, seen one by one as short light strokes close behind the tail. Metres a second at which
-- they begin and at which there are most of them, metres behind the tail at which they start, metres a second they climb and go to
-- their own side, the share of the car's speed they keep, and swells a second in which they come.
local BEADS_FROM, BEADS_WHOLE, BEADS_BACK, BEADS_CLIMB, BEADS_ASIDE, BEADS_KEEP, SWELLS = 9, 28, 0.05, 2.7, 0.5, 0.76, 2.6
-- The share of the lamps' red that the water shows: all of it would dye every drop.
local GLOWS = 0.16
-- How many of the single drops fly in it on a merely wet road, against a pool.
local DROPS = 0.7
local BEAD = Color3.fromRGB(150, 157, 159)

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
local HOOK = `const float GLOWS = {GLOWS};` .. [[

vec4 Content(ContentInput i) {
	vec4 colour = i.Colour;
#if defined(MEDIUM_SHADOW_SAMPLER) && MEDIUM_UNIFORM_SET == 3
	colour.a *= smoothstep(1.9, 5.6, 1.0 / gl_FragCoord.w);
	vec2 x = dFdx(i.UV), y = dFdy(i.UV);
	float riseX = dFdx(i.WorldPosition.y), riseY = dFdy(i.WorldPosition.y);
	vec2 rise = vec2(riseX * y.y - riseY * x.y, riseY * x.x - riseX * y.x);
	float high = dot(rise, i.UV - 0.5) * sign(x.x * y.y - x.y * y.x) / max(0.5 * (abs(rise.x) + abs(rise.y)), 1e-12);
	colour.a *= smoothstep(-1.0, -0.45, high);
#endif
	float plain = max(colour.g, colour.b);
	colour.r = min(colour.r, mix(plain * 0.975, colour.r, GLOWS));
	return colour;
}
]]

local function Hook(): string
	local name = "RallySprayShader"
	if Lighting:FindFirstChild(name) ~= nil then
		return name
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = HOOK
	shader.Parent = Lighting
	return name
end

-- Puts the spray's shader in the world ahead of `new`, asked for under `parent`.
function Tyres.Warm(parent: Instance)
	Ask(parent, Hook())
end

-- Microseconds that the painting of the flung sheet and of one of the sixteen pictures of drops takes, for `Pace`.
local TORN_COST, SPATTER_COST = 6000, 9500

-- Earth and water flung from a tread as a sheet, in four pictures: whole, then holed, then in shreds, then loose drops. Its grain is
-- drawn out upwards, the way it flies, as an open shutter would. White, its shape in the alpha.
local function Torn(parent: Instance): string
	Pace.Spend(TORN_COST)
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

-- A single drop as an open shutter sees it: a stroke along the picture's height, thickest in its middle and soft on all sides.
-- White, its shape in the alpha.
local function Stroke(parent: Instance): string
	local wide, long = 32, 64
	local pixels = buffer.create(wide * long * 4)
	for row = 0, long - 1 do
		for column = 0, wide - 1 do
			local x, y = (column + 0.5) / wide * 2 - 1, (row + 0.5) / long * 2 - 1
			local alpha = math.exp(-(x / 0.42) ^ 2) * math.clamp((1 - math.abs(x)) * 4, 0, 1) * (1 - y * y) ^ 1.5
			local at = (row * wide + column) * 4
			buffer.writeu32(pixels, at, 0xFFFFFF)
			buffer.writeu8(pixels, at + 3, math.round(alpha * 255))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyStroke"
	image:Resize(wide, long)
	assert(image:FromBuffer(pixels), "the drop's picture was refused")
	image.Parent = parent
	return image.ContentId
end

-- Water broken into drops, sixteen pictures of it: hundreds of fine ones, some large, in loose clumps with holes between them, so
-- that many puffs one behind the other stay grain and never add up to a cloud. Each is drawn out a little upwards, the way it
-- flies. White, its shape in the alpha.
local function Spatter(parent: Instance): string
	local side, grid = 160, 4
	local size = side * grid
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, grid * grid - 1 do
		Pace.Spend(SPATTER_COST)
		local random = Random.new(907 + cell)
		local seed = cell * 11.3 + 0.7
		local alpha = table.create(side * side, 0)
		-- How much water there is at a place, 0 to 1: ragged, more low down than high up, and none at the picture's rim.
		local function Water(x: number, y: number): number
			local lumps = 0.5 + 1.25 * math.noise(x * 1.9, y * 1.3, seed) + 0.8 * math.noise(x * 4.6, y * 2.9, seed + 4.4)
			return math.clamp(lumps, 0, 1) * math.clamp((1 - math.sqrt(x * x + y * y)) * 1.9, 0, 1) * (0.75 + 0.25 * y)
		end
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
				alpha[row * side + column + 1] = BREATH * Water(x, y)
			end
		end
		local left = 1100
		for _ = 1, 9000 do
			if left == 0 then
				break
			end
			local x, y = random:NextNumber(-1, 1), random:NextNumber(-1, 1)
			if random:NextNumber() > Water(x, y) ^ 1.4 then
				continue
			end
			left -= 1
			-- Few large among many small, as water breaks.
			local wide = 0.4 + 1.05 * random:NextNumber() ^ 9
			local long = wide * random:NextNumber(1.6, 5)
			local strength = random:NextNumber(0.2, 1)
			local atX, atY = (x + 1) * side / 2, (y + 1) * side / 2
			for r = math.max(math.floor(atY - long - 1), 0), math.min(math.ceil(atY + long + 1), side - 1) do
				for c = math.max(math.floor(atX - wide - 1), 0), math.min(math.ceil(atX + wide + 1), side - 1) do
					local away = math.sqrt(((c + 0.5 - atX) / wide) ^ 2 + ((r + 0.5 - atY) / long) ^ 2)
					local at = r * side + c + 1
					alpha[at] = math.max(alpha[at], strength * math.clamp((1.7 - away) * 0.9, 0, 1))
				end
			end
		end
		local fromX, fromY = cell % grid * side, cell // grid * side
		for at, value in alpha do
			local row, column = (at - 1) // side, (at - 1) % side
			buffer.writeu8(pixels, ((fromY + row) * size + fromX + column) * 4 + 3, math.round(255 * value))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallySpatter"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the picture of the broken water was refused")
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
	local spatter = Spatter(holder)
	local stroke, torn, hook = Stroke(holder), Torn(holder), Hook()

	local loose = ColorSequence.new(LOOSE_NEAR, LOOSE_FAR)
	local water = ColorSequence.new(HAZE)
	-- `SpreadAngle` holds degrees up and down first, then to the sides.
	local function Thrown(parent: Instance, name: string, texture: string): ParticleEmitter
		local made = Emitter(parent, name)
		made.Texture = texture
		made.ContentShader = hook
		made.Color = water
		-- Drawn out along its way, as an open shutter sees it.
		made.Orientation = Enum.ParticleOrientation.VelocityParallel
		made.Rotation = NumberRange.new(0)
		made.SoftParticles = true
		Soften(made, 0.1)
		return made
	end

	local trails: { Trail } = {}
	for index = 1, 4 do
		local rear = index > 2
		local behind = Nozzle(holder, `RallyTyre{index}`)
		local above = Nozzle(holder, `RallyFan{index}`)
		local drops = Thrown(above, "Drops", stroke)
		-- Single drops. A stroke thinner than a pixel is drawn only where it happens to meet a pixel's middle and falls apart into a
		-- chain of dots, so each is some three pixels wide where the chase camera sees it, and so much the fainter.
		drops.Size = if rear then Fade(0, 0.040, 0.3, 0.062, 1, 0.054) else Fade(0, 0.036, 0.3, 0.054, 1, 0.048)
		drops.Squash = Fade(0, 1.4, 1, 1.4)
		drops.Color = ColorSequence.new(HAZE)
		drops.Transparency = if rear then Fade(0, 1, 0.2, 0.74, 0.6, 0.8, 1, 1) else Fade(0, 1, 0.2, 0.84, 0.6, 0.88, 1, 1)
		drops.Lifetime = if rear then NumberRange.new(0.2, 0.55) else NumberRange.new(0.12, 0.34)
		drops.SpreadAngle = Vector2.new(9, 14)
		drops.Acceleration = Vector3.new(0, -9.8, 0)
		drops.MaxParticles = if rear then 95 else 60

		local kick = Nozzle(holder, `RallyKick{index}`)
		local fan = Thrown(kick, "Fan", spatter)
		fan.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
		fan.FlipbookMode = Enum.ParticleFlipbookMode.Random
		fan.Color = loose
		fan.Size = Fade(0, 0.14, 0.3, 0.45, 1, 0.8)
		fan.Squash = Fade(0, 0.6, 1, 0.1)
		fan.Transparency = Fade(0, 0.88, 0.2, 0.72, 0.6, 0.74, 1, 1)
		fan.Lifetime = NumberRange.new(0.14, 0.46)
		fan.SpreadAngle = Vector2.new(14, 36)
		fan.Drag = 2
		fan.Acceleration = Vector3.new(0, -9.8, 0)
		fan.MaxParticles = 40
		-- Loose water in it: short strokes that fall.
		local flung = Thrown(kick, "Flung", stroke)
		flung.Size = Fade(0, 0.036, 0.3, 0.060, 1, 0.050)
		flung.Squash = Fade(0, 1.3, 1, 0.9)
		flung.Color = loose
		flung.Transparency = Fade(0, 0.66, 0.5, 0.76, 1, 1)
		flung.Lifetime = NumberRange.new(0.2, 0.5)
		flung.SpreadAngle = Vector2.new(16, 34)
		flung.Acceleration = Vector3.new(0, -9.8, 0)
		flung.MaxParticles = 80

		local only: Rear? = nil
		if rear then
			local stern = Nozzle(holder, `RallyStern{index}`)
			stern.Size = Vector3.new(0.9, 0.2, 0.6)
			local beads = Thrown(stern, "Beads", stroke)
			beads.Color = ColorSequence.new(BEAD)
			beads.Size = Fade(0, 0.040, 0.3, 0.064, 1, 0.056)
			beads.Squash = Fade(0, 1.6, 1, 1.6)
			beads.Transparency = Fade(0, 1, 0.2, 0.76, 0.6, 0.84, 1, 1)
			beads.Lifetime = NumberRange.new(0.12, 0.36)
			beads.SpreadAngle = Vector2.new(10, 17)
			beads.Acceleration = Vector3.new(0, -9.8, 0)
			beads.MaxParticles = 150

			local mud = Thrown(behind, "Mud", torn)
			mud.Color = ColorSequence.new(Color3.fromRGB(21, 15, 10))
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
				Beads = Valve(beads, 200),
				Stern = stern,
				Mud = Valve(mud, 280),
				Clods = Valve(Solids(behind, "Clods", Color3.fromRGB(16, 11, 7), 0.024, -0.3), 150),
				Blades = Valve(Solids(behind, "Blades", Color3.fromRGB(22, 27, 9), 0.013, 2.2), 90),
				Stones = Valve(Solids(behind, "Stones", Color3.fromRGB(34, 32, 29), 0.010, -0.45), 85),
			}
		end
		table.insert(trails, {
			Behind = behind,
			Above = above,
			Drops = Valve(drops, if rear then 120 else 75),
			Kick = kick,
			Fan = Valve(fan, 80),
			Flung = Valve(flung, 280),
			Patch = 1,
			Rear = only,
			Last = nil,
			Wet = EVEN,
			Mist = 0,
			Pool = 0,
			Slides = 0,
			Full = 0,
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
		trail.Mist = 0
		trail.Pool, trail.Slides, trail.Full = 0, 0, 0
		trail.Patch = 1
	end
end

local function Smooth(low: number, high: number, value: number): number
	local share = math.clamp((value - low) / (high - low), 0, 1)
	return share * share * (3 - 2 * share)
end

local function Ease(from: number, to: number, dt: number): number
	return from + (to - from) * (1 - math.exp(-dt * (if to > from then FULL_COMES else FULL_GOES)))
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
	local fast = Smooth(FAST_FROM, FAST_WHOLE, pace)
	local slanted = if pace > 2 then Smooth(SLANT_FROM, SLANT_WHOLE, math.abs(state.Frame.RightVector:Dot(ahead))) else 0
	for index, trail in self.Trails do
		local wheel = state.Wheels[index]
		if wheel == nil then
			continue
		end
		-- How fast the tread runs over the road, along the wheel. It spins when it is faster than the road under it, and else it
		-- is braked. The sideways part of the way it rubs is the slide: `Slip` holds both.
		local look = wheel.Frame.LookVector
		local tread, rolled = wheel.SpinSpeed * Vehicle.WheelRadius, velocity:Dot(look)
		local over = tread - rolled
		local spun = if math.abs(tread) > math.abs(rolled) or tread * rolled < 0 then math.abs(over) else 0
		local side = velocity - look * rolled
		local rubs = if pace > 2 or spun > 3 then math.clamp(wheel.Slip, 0, 1) else 0
		local sliding = rubs * side.Magnitude / (side.Magnitude + math.abs(over) + 0.1)
		local grounded, surface = wheel.Grounded, wheel.Surface
		local hard, grass = surface == "Asphalt", surface == "Grass"
		local only = trail.Rear

		-- Earth and turf drink the water: there is nearly no mist over them, and nothing smokes.
		local held = if hard then 1 elseif grass then 0 else 0.25
		local thrown = if grounded then math.clamp((pace - THROWS) / (THROWS_ALL - THROWS), 0, 1) else 0
		local wet = if hard and grounded then Wet(self, trail, wheel, road, state, dt) else trail.Wet * 0.5
		local much = math.min(DAMP + (1 - DAMP) * wet * wet + WRUNG * sliding, 1)
		Rate(trail.Drops, trail.Drops.Most * thrown * held * (if only then math.max(much, DROPS) else much))

		local spins = if grounded then math.clamp((spun - SPINS_FROM) / (SPINS_WHOLE - SPINS_FROM), 0, 1) else 0
		local back = if over < 0 then look else -look
		local fresh, taken = pace / PATCH_NEW, (if spins > 0 then spun else 0) / PATCH_THROWN
		local rest = (fresh + PATCH_RAIN * taken + 0.3) / (fresh + taken + 0.3)
		trail.Patch += (rest - trail.Patch) * (1 - math.exp(-dt * (fresh + taken + 0.3)))
		-- Each tyre has its own gusts, a slow one with a quick one on it.
		local beat = state.Seconds * GUSTS
		local gust = math.clamp(0.5 + 0.9 * math.noise(beat, index * 7.7, 0.3) + 0.6 * math.noise(beat * 2.7, index * 3.1, 5.9), 0, 1)
		local kicked = if hard then spins * trail.Patch * (0.55 + 0.45 * wet) * math.clamp((LOOSE_GONE - pace) / (LOOSE_GONE - LOOSE_TO), 0, 1) else 0
		-- Too little to see is nothing: a few single puffs would read as smoke.
		kicked = if kicked < 0.04 then 0 else kicked
		local torn = if hard then math.max(thrown ^ MIST_GROWS * (0.62 + 0.68 * wet + 0.2 * sliding), 0.55 * spins * trail.Patch) else 0
		trail.Pool = Ease(trail.Pool, Smooth(POOL_FROM, POOL_WHOLE, (trail.Wet - FILM) / (1 - FILM)), dt)
		trail.Slides = Ease(trail.Slides, slanted, dt)
		trail.Full = math.lerp(math.max(POOL_GIVES * trail.Pool, trail.Slides), 1, fast)
		trail.Mist += (torn - trail.Mist) * (1 - math.exp(-dt * (if torn > trail.Mist then 9 else 3.5)))
		Rate(trail.Fan, if kicked > 0.12 then trail.Fan.Most * kicked * (0.35 + 0.8 * math.round(5 * gust) / 5) else 0)
		Rate(trail.Flung, trail.Flung.Most * kicked)
		if kicked > 0 then
			local flies = velocity * 0.75 + back * (SPIN_KEEPS * math.min(spun, 16)) + Vector3.new(0, LOOSE_RISES.X + LOOSE_RISES.Y * math.min(spun, 16), 0)
			local heel = wheel.Contact + back * 0.3 + Vector3.new(0, 0.06, 0)
			trail.Kick.CFrame = CFrame.lookAt(heel, heel + flies)
			trail.Fan.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.35, flies.Magnitude * 1.1)
			trail.Flung.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.5, flies.Magnitude * 1.6)
		end

		local out = state.Frame.RightVector * (if index % 2 == 1 then -1 else 1)
		-- Water keeps most of the car's speed, or it would be behind the chase camera at once.
		local along = ahead * (0.7 * pace) + back * (0.35 * math.min(spun, 14))
		local share = 0.4 + 0.6 * math.min(pace / 25, 1)
		-- The front tyres' water shows at the tread, the rear ones' from under the bumper on.
		local from = if only
			then wheel.Contact - state.Frame.LookVector * (0.3 + (OVERHANG - 0.3) * math.min(pace / 8, 1)) + Vector3.new(0, 0.14, 0)
			else wheel.Contact - ahead * 0.24 + Vector3.new(0, 0.1, 0)
		local low = along + out * ((if only then REAR_ASIDE else FRONT_ASIDE) * share) + Vector3.new(0, 0.6 + 0.065 * pace, 0)
		local fan = along + out * ((if only then REAR_ASIDE else FRONT_ASIDE) * share) + Vector3.new(0, 0.8 + 0.07 * pace, 0)
		trail.Behind.CFrame = CFrame.lookAt(from, from + low)
		trail.Above.CFrame = CFrame.lookAt(from, from + fan)
		local speed, rise = low.Magnitude, fan.Magnitude
		trail.Drops.Emitter.Speed = NumberRange.new(rise * 0.7, rise * 1.3)

		if only then
			local digging = math.clamp(math.max(sliding * 1.3, spins * 0.4) + thrown * 0.5, 0, 1) * math.clamp(math.max(pace, spun) / 9, 0, 1)
			local dug = if grounded then digging else 0
			local swell = math.clamp(0.5 + 1.1 * math.noise(state.Seconds * SWELLS, index * 4.3, 8.8), 0, 1)
			local whole = if hard and grounded then math.clamp((pace - BEADS_FROM) / (BEADS_WHOLE - BEADS_FROM), 0, 1) else 0
			Rate(only.Beads, only.Beads.Most * whole * (0.5 + 0.5 * swell))
			if whole > 0 then
				local nose = state.Frame.LookVector
				local long = HALF_LONG * math.abs(nose:Dot(ahead)) + HALF_WIDE * math.abs(state.Frame.RightVector:Dot(ahead))
				local off = wheel.Contact - state.Frame.Position
				local along = off:Dot(ahead)
				local place = wheel.Contact - ahead * (along + long + BEADS_BACK + 0.5 * sliding) + Vector3.new(0, 0.25, 0)
				local goes = velocity * BEADS_KEEP + out * (BEADS_ASIDE * whole) + Vector3.new(0, BEADS_CLIMB * (0.25 + 0.75 * whole) * (0.75 + 0.35 * swell), 0)
				only.Stern.CFrame = CFrame.lookAt(place, place + goes)
				only.Beads.Emitter.Speed = NumberRange.new(goes.Magnitude * 0.82, goes.Magnitude * 1.2)
			end
			Rate(only.Mud, if hard then 0 elseif grass then only.Mud.Most * dug else 60 * dug)
			Rate(only.Clods, if grass then only.Clods.Most * dug else 0)
			Rate(only.Blades, if grass then only.Blades.Most * dug else 0)
			Rate(only.Stones, if surface == "Gravel" then only.Stones.Most * dug else 0)
			if dug > 0 and not hard then
				only.Mud.Emitter.Speed = NumberRange.new(speed * 0.9, speed * 1.08)
				local flung = NumberRange.new(speed * 0.84, speed * 1.06)
				only.Clods.Emitter.Speed, only.Blades.Emitter.Speed, only.Stones.Emitter.Speed = flung, flung, flung
			end
			Mark(self, trail, wheel, rubs)
		end
	end
end

return Tyres
