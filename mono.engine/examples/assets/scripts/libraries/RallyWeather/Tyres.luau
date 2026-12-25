--!strict
-- What four tyres do to a wet road: a thick soft core of water at each tyre, mist round it and a few drops, a flat sheet
-- out of each puddle, smoke when they slide, mud, clods and torn grass off the asphalt, and dark tracks where rubber has
-- pushed the water away.

local Lighting = game:GetService("Lighting")
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)

type CarState = Types.CarState
type Wheel = Types.Wheel

-- Thrown water is grey: road dirt at the tread, paler where it has spread. It must stay darker than the sky behind it.
local CORE, MIST = Color3.fromRGB(122, 125, 125), Color3.fromRGB(148, 152, 152)
local SHEET = Color3.fromRGB(104, 109, 112)
-- Metres a second under which a tyre throws nothing (30 km/h), and at which it throws all it can.
local THROWS, THROWS_ALL = 8.4, 29
-- Metres from a rear wheel's middle back to where its water comes out from under the bumper. Started at the tread it
-- would lie over the tail as a pasted white patch.
local OVERHANG = 0.95
-- How uneven the mist is, 0 for even. It is faint bands along its flight, never tufts: many puffs lie one behind the other,
-- and any hard edge in them adds up to cotton wool.
local BANDS = 0.25
-- How much mist a merely wet road gives against a pool, and how much more a full slide wrings out of it.
local DAMP, WRUNG = 0.2, 0.15
local TRACK_SPACE = 0.42 -- metres between two marks of one track
local TRACK_LENGTH = 0.8
local MOST_TRACKS = 440 -- both rear wheels together
local TRACK_SECONDS = 30

-- An emitter and the highest rate it is ever asked for.
type Valve = { Emitter: ParticleEmitter, Most: number }

-- What only the rear tyres throw: the front ones' lies hidden behind the car.
type Rear = {
	Core: Valve,
	Jets: Valve,
	Smoke: Valve,
	Wall: Valve,
	Tail: Part, -- the wall's nozzle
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
	Splash: Valve,
	Veil: Valve,
	Edge: Part, -- the veil's nozzle, as long as the contact
	Kick: Part, -- the nozzle of the two that a spinning wheel throws
	Fan: Valve,
	Flung: Valve,
	Patch: number, -- how much of its water the road under the tyre still has, 0 to 1
	Rear: Rear?,
	Last: Vector3?,
	Dense: number, -- what the plume was last told, see `Swell`
	Large: number,
	Wet: number, -- how much water the tyre throws, 0 to 1, for the road it met just now
}

-- What a tyre throws from the thinnest film, and from a road nobody has described.
local FILM, EVEN = 0.25, 0.35

-- Metres a second at full speed that a front and a rear tyre throw to their own side. The two plumes then pass left and
-- right of the tail, which stays clear between them.
local FRONT_ASIDE, REAR_ASIDE = 1.6, 2.4
-- The outside camera looks over the roof, so the water has to lie low on the road: how much of its former climb the mist keeps, how much wider than high
-- its fan is (degrees up and to the side), and metres a second at which a full slide shoves it on along the slide.
local CLIMB, FAN_UP, FAN_SIDE, SHOVE = 0.5, 2, 9, 3.5

-- A plume's puff over its life: how much it covers at most, and how wide it is in metres at full speed. Densest at the tyre,
-- nothing some 3 m behind it, so that the road and its lines show through nearly all of it.
local REAR_THICK = { Vector2.new(0, 0), Vector2.new(0.1, 0.05), Vector2.new(0.3, 0.16), Vector2.new(0.55, 0.11), Vector2.new(0.8, 0.045), Vector2.new(1, 0) }
local FRONT_THICK = { Vector2.new(0, 0.08), Vector2.new(0.12, 0.14), Vector2.new(0.5, 0.06), Vector2.new(1, 0) }
local REAR_WIDE = { Vector2.new(0, 0.22), Vector2.new(0.12, 0.5), Vector2.new(0.4, 0.95), Vector2.new(0.7, 1.25), Vector2.new(1, 1.5) }
local FRONT_WIDE = { Vector2.new(0, 0.14), Vector2.new(0.15, 0.3), Vector2.new(0.5, 0.5), Vector2.new(1, 0.7) }

-- What a tyre pushes before it when the car goes sideways: a wide thin sheet of mist from the whole contact to the outside
-- of the slide. Metres a second sideways at which it begins and at which it is whole, how much of the car's own speed the
-- water keeps, how much of the sideways one, and the share of a front tyre.
local VEIL_FROM, VEIL_WHOLE, VEIL_KEEPS, VEIL_PUSHED, VEIL_FRONT = 1.5, 7, 0.62, 0.35, 0.6

-- What a wheel that spins under gas throws backwards from its contact: a short low dense fan. Metres a second of tread over
-- road at which it begins and at which it is whole, and the share of the spin that the water flies away with.
local SPINS_FROM, SPINS_WHOLE, SPIN_KEEPS = 1.5, 8, 0.75
-- The tyre throws the water off the patch it stands on: metres of spin that take most of it, metres of new road that bring it
-- back, and what the rain alone keeps there. So the first moment is the strongest and a car that stands builds no cloud.
local PATCH_THROWN, PATCH_NEW, PATCH_RAIN = 2.2, 0.7, 0.03

-- What hangs behind the whole car at speed in the rain: a high thin mist that takes the road's far lines and never the car,
-- for it begins behind the tail and rises only as it falls back to the camera. Metres a second at which it begins and at
-- which it is whole, how much one puff covers, metres behind the tail at which it starts, metres a second it climbs, and
-- the share of the car's speed it keeps.
local WALL_FROM, WALL_WHOLE, WALL_THICK, WALL_BACK, WALL_CLIMBS, WALL_KEEPS = 14, 27, 0.1, 1.15, 3.0, 0.65
-- It comes in gusts and not as an even tube: gusts a second, and how much a weak one lacks, 0 for none. And the two rear tyres'
-- walls meet behind the car: the share of the way to its middle that each is moved.
local GUSTS, GUSTY, WALL_MEETS = 5, 0.8, 0.45
-- Half the car's length and width, for where its tail ends however it stands to its way.
local HALF_LONG, HALF_WIDE = 2.0, 0.85
-- Metres behind the contact at which the mist of a slide begins, as the car sees it: water that is thrown ahead but slower
-- than the car is driven through again. The tyre must be seen to stand on the road.
local FOOT_FREE = 0.55
-- The same for the body of the water. The camera looks down on the tyre: mist half a metre behind it hides its foot once it is
-- a hand high, so it starts further back and comes in only on its way.
local WAKE_FREE = 0.6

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
local HOOK = [[
vec4 Content(ContentInput i) {
	vec4 colour = i.Colour;
#if defined(MEDIUM_SHADOW_SAMPLER) && MEDIUM_UNIFORM_SET == 3
	colour.a *= smoothstep(1.0, 3.5, 1.0 / gl_FragCoord.w);
	vec2 x = dFdx(i.UV), y = dFdy(i.UV);
	float riseX = dFdx(i.WorldPosition.y), riseY = dFdy(i.WorldPosition.y);
	vec2 rise = vec2(riseX * y.y - riseY * x.y, riseY * x.x - riseX * y.x);
	float high = dot(rise, i.UV - 0.5) * sign(x.x * y.y - x.y * y.x) / max(0.5 * (abs(rise.x) + abs(rise.y)), 1e-12);
	colour.a *= smoothstep(-0.85, 0.15, high);
#endif
	float plain = max(colour.g, colour.b);
	colour.r = min(colour.r, mix(plain * 0.975, colour.r, 0.03));
	return colour;
}
]]

local function Hook(): string
	local shader = Instance.new("ShaderScript")
	shader.Name = "RallySprayShader"
	shader.Source = HOOK
	shader.Parent = Lighting
	return shader.Name
end

-- Water flung from a tread, sixteen pictures of it, and each particle keeps one: with a single picture many side by side
-- show the same strokes and read as bristles. In each a few long bent threads that break up lie among many small drops, in
-- some there is a rag of thin skin as well. It flies upwards in the picture. White, its shape in the alpha.
local function Threads(parent: Instance): string
	local side, grid = 96, 4
	local size = side * grid
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, grid * grid - 1 do
		local random = Random.new(311 + cell)
		local alpha = table.create(side * side, 0)
		-- A soft oval; where two meet the stronger one shows.
		local function Dab(x: number, y: number, wide: number, long: number, strength: number)
			for row = math.max(math.floor(y - long - 1), 0), math.min(math.ceil(y + long + 1), side - 1) do
				for column = math.max(math.floor(x - wide - 1), 0), math.min(math.ceil(x + wide + 1), side - 1) do
					local away = math.sqrt(((column + 0.5 - x) / wide) ^ 2 + ((row + 0.5 - y) / long) ^ 2)
					local at = row * side + column + 1
					alpha[at] = math.max(alpha[at], strength * math.clamp((1.25 - away) * 1.6, 0, 1))
				end
			end
		end
		local reach = side * random:NextNumber(0.26, 0.44)
		if cell % 3 == 0 then
			local seed = cell * 7.3 + 0.4
			for row = 0, side - 1 do
				for column = 0, side - 1 do
					local x, y = (column + 0.5 - side / 2) / reach, (row + 0.5 - side / 2) / reach
					local away = math.sqrt(x * x * 1.7 + y * y)
					if away < 1.1 then
						local holes = math.noise(x * 2.3, y * 1.1, seed) * 1.5 + math.noise(x * 6.1, y * 2.7, seed + 3) * 0.9
						alpha[row * side + column + 1] = 0.5 * math.clamp(0.5 + holes - 0.5 * away, 0, 1) * math.clamp((1.1 - away) * 2.5, 0, 1)
					end
				end
			end
		end
		for thread = 1, random:NextInteger(2, 5) do
			local long = reach * 2 * random:NextNumber(0.25, 1)
			local x = side / 2 + reach * random:NextNumber(-0.75, 0.75)
			local top = side / 2 - long / 2 + (reach - long / 2) * random:NextNumber(-0.8, 0.8)
			local lean, bend = random:NextNumber(-0.22, 0.22), random:NextNumber(2, 9)
			local wide, strength = random:NextNumber(0.6, 2.1), random:NextNumber(0.4, 1)
			local seed = cell * 5.7 + thread * 2.9
			for step = 0, long do
				local along = step / long
				local held = math.noise(step * 0.11, seed, 0.7) + 0.32 - 0.25 * along
				if held > 0 then
					local swell = (0.5 + 1.1 * math.clamp(held, 0, 1)) * math.min(along * 5, (1 - along) * 3, 1)
					Dab(x + lean * step + bend * math.noise(step * 0.035, seed, 4.1), top + step, math.max(wide * swell, 0.35), 0.9, strength * math.clamp(held * 2.6, 0, 1))
				end
			end
		end
		for _ = 1, random:NextInteger(16, 44) do
			local turn, out = random:NextNumber() * 2 * math.pi, reach * 1.05 * random:NextNumber() ^ 0.7
			local small = 0.45 + 1.25 * random:NextNumber() ^ 4
			Dab(side / 2 + out * math.cos(turn), side / 2 + out * math.sin(turn), small, small * random:NextNumber(1, 2.4), random:NextNumber(0.25, 1))
		end
		local left, top = cell % grid * side, cell // grid * side
		-- Each thread was drawn from its thick end on and thins out ahead, so the last row goes to the picture's top.
		for at, value in alpha do
			local row, column = (side * side - at) // side, (side * side - at) % side
			buffer.writeu8(pixels, ((top + row) * size + left + column) * 4 + 3, math.round(255 * value))
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyThreads"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the picture of the water's threads was refused")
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

-- Water torn to mist, four pictures of it: a soft body with faint bands drawn out the way it flies, and no grain. White, its
-- shape in the alpha.
local function Dust(parent: Instance): string
	local side = 96
	local size = side * 2
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, 3 do
		local seed = cell * 9.7
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
				-- Flat at its rim as well as in its middle, so that no edge shows.
				local body = math.clamp(1 - x * x - y * y, 0, 1) ^ 2
				local bent = x + 0.2 * math.noise(x * 1.1, y * 0.9, seed + 11.3)
				local bands = math.noise(bent * 1.8, y * 0.7, seed + 0.3) * 1.2 + math.noise(bent * 4.5, y * 0.9, seed + 4.9) * 0.8
				local alpha = body * math.clamp(0.85 + BANDS * bands, 0, 1)
				buffer.writeu8(pixels, ((cell // 2 * side + row) * size + cell % 2 * side + column) * 4 + 3, math.round(255 * alpha))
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

-- Spray that tears, four pictures of it: a soft foot, and a top that ends at another height at each place and runs out into
-- strands. The way it flies is up in the picture. White, its shape in the alpha.
local function Spume(parent: Instance): string
	local side = 96
	local size = side * 2
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, 3 do
		local seed = cell * 13.1 + 2.7
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, up = (column + 0.5) / side * 2 - 1, 1 - (row + 0.5) / side
				local bent = x + 0.14 * math.noise(up * 2.1, x * 1.3, seed + 6.1)
				local top = 0.52 + 0.34 * math.noise(bent * 2.3, seed, 0.5) + 0.2 * math.noise(bent * 5.2, seed, 3.5)
				local strand = math.clamp(0.55 + 1.1 * math.noise(bent * 4.4, up * 1.5, seed + 1.9), 0, 1)
				-- Over the ragged edge only the strands go on, and they thin out.
				local over = math.clamp((up - top) / 0.46, 0, 1)
				local water = (1 - over) * (1 - over) * (1 - math.min(over * 3, 1) * (1 - strand))
				local foot = math.clamp(up / 0.4, 0, 1)
				local flank = math.clamp(1 - x * x, 0, 1)
				local holes = math.clamp(0.8 + 0.9 * math.noise(bent * 2.7, up * 1.9, seed + 8.2) + 0.2 * (strand - 0.5), 0, 1)
				local rim = math.clamp((1 - up) * 8, 0, 1)
				local alpha = water * foot * foot * (3 - 2 * foot) * flank * flank * holes * rim
				buffer.writeu8(pixels, ((cell // 2 * side + row) * size + cell % 2 * side + column) * 4 + 3, math.round(255 * alpha))
			end
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallySpume"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the spume's picture was refused")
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
	local puff, dust, torn, threads, hook = Puff(holder), Dust(holder), Torn(holder), Threads(holder), Hook()
	local spume = Spume(holder)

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

	-- Water that flies in threads and drops and falls like a stone. It is seen before the dark ground, where the paler grey
	-- of the mist would be white.
	local dark = ColorSequence.new(SHEET, SHEET:Lerp(MIST, 0.3))
	local function Sheet(parent: Instance, name: string): ParticleEmitter
		local made = Thrown(parent, name)
		made.Color = dark
		made.Texture = threads
		made.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
		made.FlipbookMode = Enum.ParticleFlipbookMode.Random
		made.Orientation = Enum.ParticleOrientation.VelocityParallel
		made.Rotation = NumberRange.new(0)
		made.Squash = Fade(0, 0.35, 1, 0.75)
		made.Acceleration = Vector3.new(0, -9.8, 0)
		return made
	end

	local trails: { Trail } = {}
	for index = 1, 4 do
		local rear = index > 2
		local behind = Nozzle(holder, `RallyTyre{index}`)
		local above = Nozzle(holder, `RallyFan{index}`)
		local beside = Nozzle(holder, `RallySheet{index}`)
		local wake = Nozzle(holder, `RallyWake{index}`)

		-- The body of the water: one low fan that hangs on the tyre, narrow there and wide behind. Its puffs keep close together,
		-- so that none is seen alone.
		local plume = Thrown(wake, "Plume")
		plume.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		plume.FlipbookMode = Enum.ParticleFlipbookMode.Random
		plume.Orientation = Enum.ParticleOrientation.VelocityParallel
		plume.Rotation = NumberRange.new(0)
		plume.Squash = Fade(0, 0.8, 1, 1.6)
		plume.Lifetime = if rear then NumberRange.new(0.38, 0.62) else NumberRange.new(0.16, 0.28)
		-- Flat: it must neither hide the car nor hang before the wood as a cloud without one.
		plume.SpreadAngle = Vector2.new(FAN_UP, FAN_SIDE)
		plume.Drag = 0.5
		plume.Acceleration = Vector3.new(0.4, -7, 0.2)
		plume.MaxParticles = if rear then 100 else 38
		Soften(plume, 0.4)

		local drops = Thrown(above, "Drops")
		-- Single drops, each a soft dot drawn out along its way.
		drops.Texture = puff
		drops.Orientation = Enum.ParticleOrientation.VelocityParallel
		drops.Rotation = NumberRange.new(0)
		drops.Size = if rear then Fade(0, 0.016, 0.3, 0.034, 1, 0.022) else Fade(0, 0.014, 0.3, 0.026, 1, 0.018)
		drops.Squash = Fade(0, 2.6, 1, 1.8)
		drops.Color = ColorSequence.new(CORE:Lerp(MIST, 0.4))
		drops.Transparency = Fade(0, 1, 0.12, 0.35, 0.6, 0.55, 1, 1)
		drops.Lifetime = if rear then NumberRange.new(0.2, 0.55) else NumberRange.new(0.12, 0.34)
		drops.SpreadAngle = Vector2.new(9, 14)
		drops.Acceleration = Vector3.new(0, -9.8, 0)
		drops.MaxParticles = if rear then 95 else 60

		local splash = Sheet(beside, "Splash")
		splash.Size = Fade(0, 0.16, 0.3, 0.45, 1, 0.75)
		splash.Transparency = Fade(0, 0.97, 0.15, 0.9, 0.5, 0.94, 1, 1)
		splash.Lifetime = NumberRange.new(0.14, 0.36)
		splash.SpreadAngle = Vector2.new(5, 14)
		splash.MaxParticles = 22

		local edge = Nozzle(holder, `RallyEdge{index}`)
		edge.Size = Vector3.new(0.5, 0.06, 0.2)
		local veil = Thrown(edge, "Veil")
		veil.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		veil.FlipbookMode = Enum.ParticleFlipbookMode.Random
		veil.Orientation = Enum.ParticleOrientation.VelocityParallel
		veil.Rotation = NumberRange.new(0)
		veil.Size = Fade(0, 0.2, 0.25, 0.75, 0.6, 1.4, 1, 1.8)
		veil.Squash = Fade(0, 1.6, 0.3, 0.7, 1, 0.3)
		-- Thin at the tyre and longest there, so that it draws out as streaks.
		veil.Transparency = Fade(0, 1, 0.2, 0.94, 0.45, 0.93, 0.7, 0.965, 1, 1)
		veil.Lifetime = NumberRange.new(0.32, 0.58)
		veil.SpreadAngle = Vector2.new(1.5, 16)
		veil.Drag = 0.8
		veil.Acceleration = Vector3.new(0, -5, 0)
		veil.MaxParticles = 125
		Soften(veil, 0.4)

		local kick = Nozzle(holder, `RallyKick{index}`)
		local fan = Thrown(kick, "Fan")
		fan.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		fan.FlipbookMode = Enum.ParticleFlipbookMode.Random
		fan.Orientation = Enum.ParticleOrientation.VelocityParallel
		fan.Rotation = NumberRange.new(0)
		fan.Size = Fade(0, 0.12, 0.3, 0.4, 1, 0.9)
		fan.Squash = Fade(0, 2.2, 0.5, 1.6, 1, 0.8)
		fan.Transparency = Fade(0, 0.89, 0.12, 0.855, 0.45, 0.92, 1, 1)
		fan.Lifetime = NumberRange.new(0.16, 0.4)
		fan.SpreadAngle = Vector2.new(3, 20)
		fan.Drag = 1.4
		fan.Acceleration = Vector3.new(0, -9.8, 0)
		fan.MaxParticles = 90
		-- Loose water in it: short strokes that fall.
		local flung = Thrown(kick, "Flung")
		flung.Texture = puff
		flung.Orientation = Enum.ParticleOrientation.VelocityParallel
		flung.Rotation = NumberRange.new(0)
		flung.Size = Fade(0, 0.018, 0.3, 0.036, 1, 0.022)
		flung.Squash = Fade(0, 2.4, 1, 1.6)
		flung.Color = ColorSequence.new(CORE:Lerp(MIST, 0.4))
		flung.Transparency = Fade(0, 0.4, 0.5, 0.6, 1, 1)
		flung.Lifetime = NumberRange.new(0.15, 0.4)
		flung.SpreadAngle = Vector2.new(7, 24)
		flung.Acceleration = Vector3.new(0, -9.8, 0)
		flung.MaxParticles = 80

		local only: Rear? = nil
		if rear then
			-- What the tread flings up: sheets that rise behind the tyre, tear and fall.
			local jets = Sheet(above, "Jets")
			jets.Size = Fade(0, 0.12, 0.3, 0.34, 1, 0.6)
			jets.Transparency = Fade(0, 0.96, 0.15, 0.89, 0.5, 0.94, 1, 1)
			jets.Lifetime = NumberRange.new(0.16, 0.36)
			-- No higher than the plume, or they fly before the wood as loose shreds.
			jets.SpreadAngle = Vector2.new(5, 6)
			jets.MaxParticles = 26

			-- The thick of it, on the road right behind the tread. It stays under the bumper until the car has left it behind.
			local core = Thrown(wake, "Core")
			core.Orientation = Enum.ParticleOrientation.VelocityParallel
			core.Rotation = NumberRange.new(0)
			core.Squash = Fade(0, 0.5, 1, 1.2)
			core.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			core.FlipbookMode = Enum.ParticleFlipbookMode.Random
			core.Color = ColorSequence.new(CORE:Lerp(MIST, 0.25), CORE:Lerp(MIST, 0.6))
			core.Size = Fade(0, 0.2, 0.3, 0.42, 1, 0.75)
			core.Transparency = Fade(0, 1, 0.3, 0.92, 0.6, 0.94, 1, 1)
			core.Lifetime = NumberRange.new(0.16, 0.3)
			core.SpreadAngle = Vector2.new(2.5, 4)
			core.Acceleration = Vector3.new(0, -9.8, 0)
			core.MaxParticles = 56

			-- A tyre that slides on a wet road boils off little: a thin breath, no cloud.
			local smoke = Emitter(behind, "Smoke")
			smoke.Texture = dust
			smoke.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			smoke.FlipbookMode = Enum.ParticleFlipbookMode.Random
			smoke.ContentShader = hook
			smoke.Color = ColorSequence.new(MIST)
			smoke.Size = Fade(0, 0.3, 0.2, 0.6, 0.6, 1.1, 1, 1.4)
			smoke.Transparency = Fade(0, 1, 0.2, 0.94, 0.4, 0.95, 0.7, 0.98, 1, 1)
			smoke.Lifetime = NumberRange.new(0.45, 0.8)
			smoke.SpreadAngle = Vector2.new(9, 18)
			smoke.Rotation = NumberRange.new(0, 360)
			smoke.RotSpeed = NumberRange.new(-35, 35)
			smoke.Drag = 1
			smoke.Acceleration = Vector3.new(0.5, 0.3, 0.3)
			smoke.SoftParticles = true
			smoke.MaxParticles = 30

			local tail = Nozzle(holder, `RallyTail{index}`)
			tail.Size = Vector3.new(1.1, 0.12, 0.6)
			local wall = Thrown(tail, "Wall")
			wall.Texture = spume
			wall.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
			wall.FlipbookMode = Enum.ParticleFlipbookMode.Random
			wall.Orientation = Enum.ParticleOrientation.VelocityParallel
			wall.Rotation = NumberRange.new(0)
			wall.Color = ColorSequence.new(MIST)
			wall.Size = Fade(0, 0.4, 0.25, 1, 0.6, 1.7, 1, 2.3)
			wall.Squash = Fade(0, 0.7, 1, 0.25)
			wall.Transparency = Fade(0, 1, 0.2, 1 - WALL_THICK, 0.6, 1 - 0.8 * WALL_THICK, 1, 1)
			wall.Lifetime = NumberRange.new(0.32, 0.8)
			wall.Rotation = NumberRange.new(-14, 14)
			wall.SpreadAngle = Vector2.new(5, 9)
			wall.Drag = 0.6
			wall.Acceleration = Vector3.new(0.4, -1.5, 0.2)
			wall.MaxParticles = 48
			Soften(wall, 0.6)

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
				Core = Valve(core, 170),
				Jets = Valve(jets, 70),
				Smoke = Valve(smoke, 20),
				Wall = Valve(wall, 80),
				Tail = tail,
				Mud = Valve(mud, 280),
				Clods = Valve(Solids(behind, "Clods", Color3.fromRGB(16, 11, 7), 0.024, -0.3), 150),
				Blades = Valve(Solids(behind, "Blades", Color3.fromRGB(22, 27, 9), 0.013, 2.2), 90),
				Stones = Valve(Solids(behind, "Stones", Color3.fromRGB(34, 32, 29), 0.010, -0.45), 85),
			}
		end
		table.insert(trails, {
			Behind = behind,
			Above = above,
			Beside = beside,
			Wake = wake,
			Plume = Valve(plume, if rear then 150 else 90),
			Drops = Valve(drops, 170),
			Splash = Valve(splash, 48),
			Veil = Valve(veil, 210),
			Edge = edge,
			Kick = kick,
			Fan = Valve(fan, 320),
			Flung = Valve(flung, 280),
			Patch = 1,
			Rear = only,
			Last = nil,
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
		trail.Patch = 1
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
		Rate(trail.Plume, trail.Plume.Most * (if thrown > 0 and held > 0 then 1 else 0))
		local much = math.min(DAMP + (1 - DAMP) * wet * wet + WRUNG * sliding, 1)
		Swell(trail, thrown ^ 0.7 * held * much, 0.5 + 0.5 * thrown)
		Rate(trail.Drops, trail.Drops.Most * thrown * held * much)
		local pool = if hard then math.clamp((wet - 0.5) / 0.35, 0, 1) else 0
		-- A rear tyre that slides shoves a sheet of water before its side wall. Only the one on the outside of the slide has
		-- the road free before it: the other one's goes under the car.
		local out = state.Frame.RightVector * (if index % 2 == 1 then -1 else 1)
		local free = side.Magnitude > 1 and side:Dot(out) > 0
		local shoved = if only and hard and free then math.clamp((sliding - 0.15) / 0.45, 0, 1) else 0
		local sheet = math.max(pool, 0.4 * shoved)
		Rate(trail.Splash, trail.Splash.Most * thrown * sheet)

		-- The front tyres point down the road in a slide, so it is the car that says how far it goes sideways.
		local across = velocity - state.Frame.LookVector * velocity:Dot(state.Frame.LookVector)
		local aside = across.Magnitude
		local veiled = if hard and grounded and (only or across:Dot(out) > 0)
			then math.clamp((aside - VEIL_FROM) / (VEIL_WHOLE - VEIL_FROM), 0, 1) * (if only then 1 else VEIL_FRONT)
			else 0
		Rate(trail.Veil, if veiled > 0 then trail.Veil.Most * veiled * (0.45 + 0.55 * wet) else 0)
		if veiled > 0 then
			local pushed = velocity * VEIL_KEEPS + across * (VEIL_PUSHED + 1.5 / aside) + Vector3.new(0, 0.5 + 0.03 * pace, 0)
			local rim = wheel.Contact + across * (0.12 / aside) + (pushed - velocity).Unit * FOOT_FREE + Vector3.new(0, 0.06, 0)
			trail.Edge.CFrame = CFrame.lookAt(rim, rim + pushed)
			trail.Veil.Emitter.Speed = NumberRange.new(pushed.Magnitude * 0.85, pushed.Magnitude * 1.08)
		end

		local spins = if grounded then math.clamp((spun - SPINS_FROM) / (SPINS_WHOLE - SPINS_FROM), 0, 1) else 0
		local back = if over < 0 then look else -look
		local fresh, taken = pace / PATCH_NEW, (if spins > 0 then spun else 0) / PATCH_THROWN
		local rest = (fresh + PATCH_RAIN * taken + 0.3) / (fresh + taken + 0.3)
		trail.Patch += (rest - trail.Patch) * (1 - math.exp(-dt * (fresh + taken + 0.3)))
		local kicked = if hard then spins * trail.Patch * (0.55 + 0.45 * wet) else 0
		-- Too little to see is nothing: a few single puffs would read as smoke.
		kicked = if kicked < 0.04 then 0 else kicked
		Rate(trail.Fan, if kicked > 0.12 then trail.Fan.Most * kicked else 0)
		Rate(trail.Flung, trail.Flung.Most * kicked)
		if kicked > 0 then
			local flies = velocity * 0.75 + back * (SPIN_KEEPS * math.min(spun, 16)) + Vector3.new(0, 0.5 + 0.09 * math.min(spun, 16), 0)
			local heel = wheel.Contact + back * 0.3 + Vector3.new(0, 0.06, 0)
			trail.Kick.CFrame = CFrame.lookAt(heel, heel + flies)
			trail.Fan.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.7, flies.Magnitude * 1.05)
			trail.Flung.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.8, flies.Magnitude * 1.35)
		end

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
		if thrown > 0 then
			-- It leaves the back of the tyre itself, under the bumper, and stays low.
			local up = along * 1.08 + out * ((if only then 1.5 else 1.9) * share) + side * (SHOVE / math.max(side.Magnitude, 1) * sliding) + Vector3.new(0, CLIMB * (if only then 0.9 + 0.06 * pace else 0.6 + 0.035 * pace), 0)
			local start = wheel.Contact - ahead * (if only then WAKE_FREE else 0.3) + out * 0.12 + Vector3.new(0, if only then 0.08 else 0.14, 0)
			trail.Wake.CFrame = CFrame.lookAt(start, start + up)
			trail.Plume.Emitter.Speed = NumberRange.new(up.Magnitude * 0.9, up.Magnitude * 1.06)
		end
		if sheet > 0 then
			local way = if shoved > pool then side.Unit * 1.5 else out
			local flat = along + way * (2.5 + 0.13 * pace) + Vector3.new(0, 0.7 + 0.03 * pace + 1.4 * shoved, 0)
			-- It leaves the side of the tyre where that meets the road.
			local foot = wheel.Contact + way * 0.13 + (flat - velocity).Unit * FOOT_FREE + Vector3.new(0, 0.07, 0)
			trail.Beside.CFrame = CFrame.lookAt(foot, foot + flat)
			trail.Splash.Emitter.Speed = NumberRange.new(flat.Magnitude * 0.85, flat.Magnitude * 1.15)
		end

		if only then
			local digging = math.clamp(math.max(sliding * 1.3, spins * 0.4) + thrown * 0.5, 0, 1) * math.clamp(math.max(pace, spun) / 9, 0, 1)
			local dug = if grounded then digging else 0
			local walled = if hard and grounded then math.clamp((pace - WALL_FROM) / (WALL_WHOLE - WALL_FROM), 0, 1) else 0
			-- Each tyre has its own gusts, a slow one with a quick one on it.
			local beat = state.Seconds * GUSTS
			local gust = math.clamp(0.5 + 0.9 * math.noise(beat, index * 7.7, 0.3) + 0.6 * math.noise(beat * 2.7, index * 3.1, 5.9), 0, 1)
			Rate(only.Wall, only.Wall.Most * walled * (0.6 + 0.4 * wet) * math.round((1 - GUSTY + 2 * GUSTY * gust) * 5) / 5)
			if walled > 0 then
				local nose = state.Frame.LookVector
				local long = HALF_LONG * math.abs(nose:Dot(ahead)) + HALF_WIDE * math.abs(state.Frame.RightVector:Dot(ahead))
				local off = wheel.Contact - state.Frame.Position
				local along = off:Dot(ahead)
				local place = wheel.Contact - ahead * (along + long + WALL_BACK) - (off - ahead * along) * Vector3.new(WALL_MEETS, 0, WALL_MEETS) + Vector3.new(0, 0.12, 0)
				local goes = velocity * WALL_KEEPS + Vector3.new(0, WALL_CLIMBS * (0.6 + 0.8 * gust), 0)
				only.Tail.CFrame = CFrame.lookAt(place, place + goes)
				only.Wall.Emitter.Speed = NumberRange.new(goes.Magnitude * 0.88, goes.Magnitude * 1.08)
			end
			Rate(only.Core, if hard then only.Core.Most * thrown * much else 0)
			Rate(only.Jets, if hard then only.Jets.Most * thrown * math.max(much - DAMP, 0) else 0)
			Rate(only.Smoke, if grounded and hard then only.Smoke.Most * math.clamp((sliding - 0.2) / 0.5, 0, 1) * math.min(pace / 8, 1) else 0)
			Rate(only.Mud, if hard then 0 elseif grass then only.Mud.Most * dug else 60 * dug)
			Rate(only.Clods, if grass then only.Clods.Most * dug else 0)
			Rate(only.Blades, if grass then only.Blades.Most * dug else 0)
			Rate(only.Stones, if surface == "Gravel" then only.Stones.Most * dug else 0)
			if hard then
				only.Jets.Emitter.Speed = NumberRange.new(rise * 0.78, rise * 1.12)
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
			Mark(self, trail, wheel, rubs)
		end
	end
end

return Tyres
