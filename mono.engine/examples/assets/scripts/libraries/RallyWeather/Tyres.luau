--!strict
-- What four tyres do to a wet road: water that breaks into drops of all sizes at each tyre and falls again, a flat sheet
-- out of each puddle, mud, clods and torn grass off the asphalt, and dark tracks where rubber has
-- pushed the water away.

local Lighting = game:GetService("Lighting")
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Types = require(script.Parent.Parent.RallyShared.Types)

type CarState = Types.CarState
type Wheel = Types.Wheel

-- Thrown water is grey: at speed as light as the haze over the road and never as the road's glare.
local HAZE = Color3.fromRGB(110, 115, 116)
local SHEET = Color3.fromRGB(104, 109, 112)
-- Metres a second under which a tyre throws nothing (30 km/h), and at which it throws all it can.
local THROWS, THROWS_ALL = 8.4, 29
-- Metres from a rear wheel's middle back to where its water comes out from under the bumper. Started at the tread it
-- would lie over the tail as a pasted white patch.
local OVERHANG = 0.95
-- How much of the finest water, too small to see as drops, lies between them, 0 to 1. More than a breath of it is smoke.
local BREATH = 0.08
-- What flies at speed is mist first, 0 to 1 of the picture, and the drops lie in it as faint streaks: how much each may cover, how
-- long they are in parts of the picture (the way of an open shutter), and the half widths of the three sizes, in 1/160 of it.
local MISTY, GRAIN, STREAK = 0.5, 0.68, NumberRange.new(6, 18)
local SIZES = { { Share = 0.74, Wide = 0.55 }, { Share = 0.95, Wide = 0.95 }, { Share = 1, Wide = 1.7 } }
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
	Wall: Valve,
	Body: Valve,
	Beads: Valve,
	Tail: Part, -- the wall's nozzle
	Stern: Part, -- the body's nozzle
	Full: number, -- how whole the body was last told to be, 0 to 1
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
local CLIMB, FAN_UP, FAN_SIDE, SHOVE = 0.5, 4, 14, 3.5

-- A plume's puff over its life: how much it covers at most, and how wide it is in metres at full speed. Densest at the tyre,
-- nothing some 3 m behind it, so that the road and its lines show through nearly all of it.
local REAR_THICK = { Vector2.new(0, 0), Vector2.new(0.1, 0.09), Vector2.new(0.3, 0.2), Vector2.new(0.55, 0.15), Vector2.new(0.8, 0.07), Vector2.new(1, 0) }
local FRONT_THICK = { Vector2.new(0, 0.05), Vector2.new(0.12, 0.12), Vector2.new(0.5, 0.06), Vector2.new(1, 0) }
local REAR_WIDE = { Vector2.new(0, 0.2), Vector2.new(0.12, 0.4), Vector2.new(0.4, 0.62), Vector2.new(0.7, 0.8), Vector2.new(1, 0.95) }
local FRONT_WIDE = { Vector2.new(0, 0.14), Vector2.new(0.15, 0.3), Vector2.new(0.5, 0.5), Vector2.new(1, 0.7) }

-- What a tyre pushes before it when the car goes sideways: a wide thin sheet of mist from the whole contact to the outside
-- of the slide. Metres a second sideways at which it begins and at which it is whole, how much of the car's own speed the
-- water keeps, how much of the sideways one, and the share of a front tyre.
local VEIL_FROM, VEIL_WHOLE, VEIL_KEEPS, VEIL_PUSHED, VEIL_FRONT = 1.5, 7, 0.62, 0.35, 0.6

-- What a wheel that spins under gas throws backwards from its contact: a short low dense fan. Metres a second of tread over
-- road at which it begins and at which it is whole, and the share of the spin that the water flies away with.
local SPINS_FROM, SPINS_WHOLE, SPIN_KEEPS = 1.5, 8, 0.5
-- Metres a second of the car from which these loose drops become fewer, for the wind tears them to mist, and at which none is left.
local LOOSE_TO, LOOSE_GONE = 9, 17
-- How light this water is at the tyre and where it falls, and metres a second it rises: at rest, and more for each of the spin.
local LOOSE_NEAR, LOOSE_FAR, LOOSE_RISES = Color3.fromRGB(78, 82, 83), Color3.fromRGB(96, 101, 102), Vector2.new(0.45, 0.075)
-- The mist that joins both wheels' water under the tail: its share of the wall at speed, how near to the car's middle each wheel's
-- begins, and metres behind the tail.
local JOINS, JOIN_MEETS, JOIN_BACK = 0.39, 0.75, -0.25
-- The tyre throws the water off the patch it stands on: metres of spin that take most of it, metres of new road that bring it
-- back, and what the rain alone keeps there. So the first moment is the strongest and a car that stands builds no cloud.
local PATCH_THROWN, PATCH_NEW, PATCH_RAIN = 2.2, 0.7, 0.03

-- What hangs behind the whole car at speed in the rain: a high thin mist that takes the road's far lines and never the car,
-- for it begins behind the tail and rises only as it falls back to the camera. Metres a second at which it begins and at
-- which it is whole, how much one puff covers, metres behind the tail at which it starts, metres a second it climbs, and
-- the share of the car's speed it keeps.
local WALL_FROM, WALL_WHOLE, WALL_THICK, WALL_BACK, WALL_CLIMBS, WALL_KEEPS = 14, 27, 0.17, 1.15, 2.6, 0.65
-- It comes in gusts and not as an even tube: gusts a second, and how much a weak one lacks, 0 for none. And the two rear tyres'
-- walls meet behind the car: the share of the way to its middle that each is moved.
local GUSTS, GUSTY, WALL_MEETS = 5, 0.8, 0.45
-- Half the car's length and width, for where its tail ends however it stands to its way.
local HALF_LONG, HALF_WIDE = 2.0, 0.85
-- The body of water that a wet road at speed hangs behind the car: torn clouds of drops, grey, and lighter above than below.
-- Metres a second at which it begins and at which it is whole, how much one cloud covers, metres behind the tail at which it
-- starts, metres a second it climbs and goes to its own side when it is whole, and the share of the car's speed it keeps.
local BODY_FROM, BODY_WHOLE, BODY_THICK, BODY_BACK, BODY_CLIMBS, BODY_ASIDE, BODY_KEEPS = 9, 28, 0.46, 0.3, 2.9, 0.45, 0.68
-- Its clouds are this wide in metres when they start, half way, and at the end, and it comes in swells: swells a second, and
-- how much a weak one lacks, 0 for none. In a weak one the plate and the bumper are seen.
local BODY_WIDE, SWELLS, SWELLING = { 0.5, 1.35, 2.3 }, 2.6, 0.45
-- How dark the shaded water is against the lit one, 0 to 1.
local BODY_SHADE = 0.6
-- Its own grey is darker than the mist's: it covers much, and a light one would be a white veil.
local BODY_GREY = Color3.fromRGB(95, 100, 101)
-- The share of the lamps' red that the water shows: all of it would dye the whole cloud.
local GLOWS = 0.16
-- How many of the single drops fly in it on a merely wet road, against a pool.
local DROPS = 0.7
-- The large drops that fly before the soft water, seen one by one as short light strokes.
local BEAD = Color3.fromRGB(176, 184, 186)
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
	local shader = Instance.new("ShaderScript")
	shader.Name = "RallySprayShader"
	shader.Source = HOOK
	shader.Parent = Lighting
	return shader.Name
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

-- Water broken into drops, sixteen pictures of it: hundreds of fine ones, some large, in loose clumps with holes between them, so
-- that many puffs one behind the other stay grain and never add up to a cloud. Each is drawn out a little upwards, the way it
-- flies. White, its shape in the alpha.
local function Spatter(parent: Instance): string
	local side, grid = 160, 4
	local size = side * grid
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, grid * grid - 1 do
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

-- Water torn to mist by the wheels' speed, four pictures of it: a soft body, thick low down and thin above, with short streaks of
-- drops in it. The way it flies is up in the picture. White, its shape in the alpha.
local function Mist(parent: Instance): string
	local side, grid = 160, 2
	local size = side * grid
	local pixels = buffer.create(size * size * 4)
	buffer.fill(pixels, 0, 0xFF)
	for cell = 0, grid * grid - 1 do
		local random = Random.new(1301 + cell)
		local seed = cell * 9.7 + 0.3
		local alpha = table.create(side * side, 0)
		-- No edge shows, neither at its rim nor between a thick place and a thin one.
		local function Body(x: number, y: number): number
			local round = math.clamp(1 - x * x - y * y, 0, 1)
			local uneven = 0.75 + 0.8 * math.noise(x * 1.6, y * 0.9, seed) + 0.45 * math.noise(x * 3.7, y * 1.5, seed + 4.9)
			return round * round * math.clamp(uneven, 0, 1) * (0.7 + 0.3 * y)
		end
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				alpha[row * side + column + 1] = MISTY * Body((column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1)
			end
		end
		for _ = 1, 1900 do
			local x, y = random:NextNumber(-1, 1), random:NextNumber(-1, 1)
			if random:NextNumber() > 1.6 * Body(x, y) then
				continue
			end
			local pick, wide = random:NextNumber(), SIZES[#SIZES].Wide
			for _, size in SIZES do
				if pick <= size.Share then
					wide = size.Wide
					break
				end
			end
			local long, strength = random:NextNumber(STREAK.Min, STREAK.Max) / 2, GRAIN * random:NextNumber(0.25, 1)
			local atX, atY = (x + 1) * side / 2, (y + 1) * side / 2
			for r = math.max(math.floor(atY - long), 0), math.min(math.ceil(atY + long), side - 1) do
				local along = math.clamp(1 - ((r + 0.5 - atY) / long) ^ 2, 0, 1)
				for c = math.max(math.floor(atX - 2 * wide - 1), 0), math.min(math.ceil(atX + 2 * wide + 1), side - 1) do
					local across = math.clamp(1 - math.abs(c + 0.5 - atX) / (2 * wide), 0, 1)
					local at = r * side + c + 1
					alpha[at] += (1 - alpha[at]) * strength * along * across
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
	image.Name = "RallyMist"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the mist's picture was refused")
	image.Parent = parent
	return image.ContentId
end

-- A cloud of thrown water, four pictures of it: thick folds drawn out the way they fly, which tear at their rim into strands and
-- drops. The way it flies is up in the picture. Its shape in the alpha, and in the colour its own shade: each fold is light
-- where the sky meets it and dark under the next one.
local function Cloud(parent: Instance): string
	local side, grid = 256, 2
	local size = side * grid
	local pixels = buffer.create(size * size * 4)
	for cell = 0, grid * grid - 1 do
		local random = Random.new(2203 + cell)
		local seed = cell * 13.1 + 0.6
		local alpha, light = table.create(side * side, 0), table.create(side * side, 0)
		local folds = table.create(side * side, 0)
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
				local bent = x + 0.3 * math.noise(x * 1.5, y * 1.2, seed + 7.7)
				folds[row * side + column + 1] = 0.62 * math.noise(bent * 2.2, y * 0.9, seed) + 0.36 * math.noise(bent * 5.2, y * 1.35, seed + 2.2) + 0.16 * math.noise(bent * 12.5, y * 2.4, seed + 5.4)
			end
		end
		for row = 0, side - 1 do
			for column = 0, side - 1 do
				local x, y = (column + 0.5) / side * 2 - 1, (row + 0.5) / side * 2 - 1
				local at = row * side + column + 1
				local fold = folds[at]
				-- Thin at the rim before it is torn there, so that no edge of the picture shows.
				local round = math.clamp(1 - x * x - y * y, 0, 1)
				-- It frays out upwards: above, only the strands are left, and then drops.
				local left = math.clamp(1.2 * round - 0.2 + 1.4 * fold - 0.75 * math.clamp(-y - 0.05, 0, 1), 0, 1)
				alpha[at] = 0.9 * left * left * (3 - 2 * left) * round
				light[at] = math.clamp(0.5 + 1.3 * (fold - folds[math.max(row - side // 14, 0) * side + column + 1]) + 0.7 * fold - 0.3 * y, 0, 1)
			end
		end
		for drop = 1, 9000 do
			local x, y = random:NextNumber(-1, 1), random:NextNumber(-1, 1)
			local atX, atY = (x + 1) * side / 2, (y + 1) * side / 2
			-- Drops fly where the cloud tears, in strands and not all round it: the same folds that tear it lead them on. One in a
			-- few is large enough to be seen alone.
			local at = math.floor(atY) * side + math.floor(atX) + 1
			local thick, strand = alpha[at], math.clamp(0.25 + 2.6 * folds[at], 0, 1)
			local large = drop % 5 == 0
			if random:NextNumber() > strand * (0.12 + 3 * thick * (1 - thick) + 0.25 * math.clamp(-y, 0, 1)) or x * x + y * y > 0.92 then
				continue
			end
			local wide = if large then random:NextNumber(0.75, 1.35) else random:NextNumber(0.4, 0.65)
			local long = random:NextNumber(3, 11) * (0.6 + 0.7 * wide)
			local strength = (if large then random:NextNumber(0.4, 0.95) else random:NextNumber(0.12, 0.5)) * math.clamp(3 * (1 - x * x - y * y), 0, 1)
			local shine = if large then random:NextNumber(0.7, 1) else random:NextNumber(0.25, 1)
			for r = math.max(math.floor(atY - long), 0), math.min(math.ceil(atY + long), side - 1) do
				local along = math.clamp(1 - ((r + 0.5 - atY) / long) ^ 2, 0, 1)
				for c = math.max(math.floor(atX - 2 * wide), 0), math.min(math.ceil(atX + 2 * wide), side - 1) do
					local covers = strength * along * math.clamp(1 - math.abs(c + 0.5 - atX) / (2 * wide), 0, 1)
					local at = r * side + c + 1
					alpha[at] += (1 - alpha[at]) * covers
					light[at] += (shine - light[at]) * covers
				end
			end
		end
		local fromX, fromY = cell % grid * side, cell // grid * side
		for at, value in alpha do
			local row, column = (at - 1) // side, (at - 1) % side
			local grey = math.round(255 * (1 - BODY_SHADE * (1 - light[at])))
			buffer.writeu32(pixels, ((fromY + row) * size + fromX + column) * 4, grey * 0x10101 + math.round(255 * value) * 0x1000000)
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = "RallyCloud"
	image:Resize(size, size)
	assert(image:FromBuffer(pixels), "the picture of the thrown cloud was refused")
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

-- Thickest right behind the tyres, and the road's lines show through before the camera. The slower the car, the thinner and smaller its body of water, and never in fewer clouds: they would be single tufts. A write
-- goes to all clouds in the air, so it is done in steps.
local function Fill(rear: Rear, whole: number)
	local full = math.ceil(whole * 8) / 8
	if rear.Full == full then
		return
	end
	rear.Full = full
	local thick, wide = BODY_THICK * full ^ 1.25, 0.6 + 0.4 * full
	local emitter = rear.Body.Emitter
	emitter.Transparency = Fade(0, 1, 0.07, 1 - 0.75 * thick, 0.2, 1 - thick, 0.45, 1 - 0.5 * thick, 0.7, 1 - 0.2 * thick, 1, 1)
	emitter.Size = Fade(0, BODY_WIDE[1] * wide, 0.4, BODY_WIDE[2] * wide, 1, BODY_WIDE[3] * wide)
end

function Tyres.new(holder: Instance): Tyres
	local spatter = Spatter(holder)
	local puff, mist, cloud, torn, hook = Puff(holder), Mist(holder), Cloud(holder), Torn(holder), Hook()

	local loose = ColorSequence.new(LOOSE_NEAR, LOOSE_FAR)
	local water = ColorSequence.new(HAZE)
	-- `SpreadAngle` holds degrees up and down first, then to the sides.
	local function Thrown(parent: Instance, name: string): ParticleEmitter
		local made = Emitter(parent, name)
		made.Texture = mist
		made.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2
		made.FlipbookMode = Enum.ParticleFlipbookMode.Random
		made.ContentShader = hook
		made.Color = water
		made.Rotation = NumberRange.new(0, 360)
		made.SoftParticles = true
		Soften(made, 0.1)
		return made
	end

	-- Water that flies in a sheet and falls like a stone. It is seen before the dark ground, where the paler grey
	-- of the mist would be white.
	local dark = ColorSequence.new(SHEET, HAZE)
	local function Sheet(parent: Instance, name: string): ParticleEmitter
		local made = Thrown(parent, name)
		made.Color = dark
		made.Orientation = Enum.ParticleOrientation.VelocityParallel
		made.Rotation = NumberRange.new(0)
		made.Squash = Fade(0, 1.2, 1, 0.8)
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
		plume.Orientation = Enum.ParticleOrientation.VelocityParallel
		plume.Rotation = NumberRange.new(0)
		plume.Squash = Fade(0, 1.6, 1, 0.8)
		plume.Lifetime = if rear then NumberRange.new(0.38, 0.62) else NumberRange.new(0.16, 0.28)
		-- Flat: it must neither hide the car nor hang before the wood as a cloud without one.
		plume.SpreadAngle = Vector2.new(FAN_UP, FAN_SIDE)
		plume.Drag = 0.5
		plume.Acceleration = Vector3.new(0.4, -7, 0.2)
		plume.MaxParticles = if rear then 100 else 38

		local drops = Thrown(above, "Drops")
		-- Single drops, each a soft dot drawn out along its way.
		drops.Texture = puff
		drops.FlipbookLayout = Enum.ParticleFlipbookLayout.None
		drops.Orientation = Enum.ParticleOrientation.VelocityParallel
		drops.Rotation = NumberRange.new(0)
		drops.Size = if rear then Fade(0, 0.016, 0.3, 0.034, 1, 0.022) else Fade(0, 0.014, 0.3, 0.026, 1, 0.018)
		drops.Squash = Fade(0, 3, 1, 3)
		drops.Color = ColorSequence.new(HAZE)
		drops.Transparency = if rear then Fade(0, 1, 0.12, 0.45, 0.6, 0.55, 1, 1) else Fade(0, 1, 0.12, 0.6, 0.6, 0.72, 1, 1)
		drops.Lifetime = if rear then NumberRange.new(0.2, 0.55) else NumberRange.new(0.12, 0.34)
		drops.SpreadAngle = Vector2.new(9, 14)
		drops.Acceleration = Vector3.new(0, -9.8, 0)
		drops.MaxParticles = if rear then 95 else 60

		local splash = Sheet(beside, "Splash")
		splash.Size = Fade(0, 0.16, 0.3, 0.45, 1, 0.75)
		splash.Transparency = Fade(0, 0.97, 0.15, 0.88, 0.5, 0.93, 1, 1)
		splash.Lifetime = NumberRange.new(0.14, 0.36)
		splash.SpreadAngle = Vector2.new(5, 14)
		splash.MaxParticles = 22

		local edge = Nozzle(holder, `RallyEdge{index}`)
		edge.Size = Vector3.new(0.5, 0.06, 0.2)
		local veil = Thrown(edge, "Veil")
		veil.Orientation = Enum.ParticleOrientation.VelocityParallel
		veil.Rotation = NumberRange.new(0)
		veil.Size = Fade(0, 0.2, 0.25, 0.6, 0.6, 1.1, 1, 1.4)
		veil.Squash = Fade(0, 1.6, 0.3, 0.7, 1, 0.3)
		-- Thin at the tyre and longest there, so that it draws out as streaks.
		veil.Transparency = Fade(0, 1, 0.2, 0.92, 0.45, 0.9, 0.7, 0.94, 1, 1)
		veil.Lifetime = NumberRange.new(0.32, 0.58)
		veil.SpreadAngle = Vector2.new(4, 20)
		veil.Drag = 0.8
		veil.Acceleration = Vector3.new(0, -5, 0)
		veil.MaxParticles = 125

		local kick = Nozzle(holder, `RallyKick{index}`)
		local fan = Thrown(kick, "Fan")
		fan.Texture = spatter
		fan.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
		fan.Color = loose
		fan.Orientation = Enum.ParticleOrientation.VelocityParallel
		fan.Rotation = NumberRange.new(0)
		fan.Size = Fade(0, 0.14, 0.3, 0.45, 1, 0.8)
		fan.Squash = Fade(0, 0.6, 1, 0.1)
		fan.Transparency = Fade(0, 0.88, 0.2, 0.72, 0.6, 0.74, 1, 1)
		fan.Lifetime = NumberRange.new(0.14, 0.46)
		fan.SpreadAngle = Vector2.new(14, 36)
		fan.Drag = 2
		fan.Acceleration = Vector3.new(0, -9.8, 0)
		fan.MaxParticles = 90
		-- Loose water in it: short strokes that fall.
		local flung = Thrown(kick, "Flung")
		flung.Texture = puff
		flung.FlipbookLayout = Enum.ParticleFlipbookLayout.None
		flung.Orientation = Enum.ParticleOrientation.VelocityParallel
		flung.Rotation = NumberRange.new(0)
		flung.Size = Fade(0, 0.018, 0.3, 0.036, 1, 0.022)
		flung.Squash = Fade(0, 2.4, 1, 1.6)
		flung.Color = loose
		flung.Transparency = Fade(0, 0.4, 0.5, 0.6, 1, 1)
		flung.Lifetime = NumberRange.new(0.2, 0.5)
		flung.SpreadAngle = Vector2.new(16, 34)
		flung.Acceleration = Vector3.new(0, -9.8, 0)
		flung.MaxParticles = 80

		local only: Rear? = nil
		if rear then
			-- What the tread flings up: sheets that rise behind the tyre, tear and fall.
			local jets = Sheet(above, "Jets")
			jets.Size = Fade(0, 0.12, 0.3, 0.34, 1, 0.6)
			jets.Transparency = Fade(0, 0.95, 0.15, 0.82, 0.5, 0.9, 1, 1)
			jets.Lifetime = NumberRange.new(0.16, 0.36)
			-- No higher than the plume, or they fly before the wood as loose shreds.
			jets.SpreadAngle = Vector2.new(5, 6)
			jets.MaxParticles = 26

			-- The thick of it, on the road right behind the tread. It stays under the bumper until the car has left it behind.
			local core = Thrown(wake, "Core")
			core.Orientation = Enum.ParticleOrientation.VelocityParallel
			core.Rotation = NumberRange.new(0)
			core.Squash = Fade(0, 1.7, 1, 1.1)
			core.Size = Fade(0, 0.2, 0.3, 0.42, 1, 0.75)
			core.Transparency = Fade(0, 1, 0.3, 0.84, 0.6, 0.88, 1, 1)
			core.Lifetime = NumberRange.new(0.16, 0.3)
			core.SpreadAngle = Vector2.new(2.5, 4)
			core.Acceleration = Vector3.new(0, -9.8, 0)
			core.MaxParticles = 56

			local tail = Nozzle(holder, `RallyTail{index}`)
			tail.Size = Vector3.new(1.1, 0.12, 0.6)
			local wall = Thrown(tail, "Wall")
			wall.Orientation = Enum.ParticleOrientation.VelocityParallel
			wall.Rotation = NumberRange.new(0)
			wall.Size = Fade(0, 0.4, 0.25, 0.85, 0.6, 1.3, 1, 1.6)
			wall.Squash = Fade(0, 1.1, 1, 0.6)
			wall.Transparency = Fade(0, 1, 0.2, 1 - WALL_THICK, 0.6, 1 - 0.8 * WALL_THICK, 1, 1)
			wall.Lifetime = NumberRange.new(0.32, 0.8)
			wall.Rotation = NumberRange.new(-14, 14)
			wall.SpreadAngle = Vector2.new(6, 15)
			wall.Drag = 0.6
			wall.Acceleration = Vector3.new(0.4, -6, 0.2)
			wall.MaxParticles = 75

			local stern = Nozzle(holder, `RallyStern{index}`)
			stern.Size = Vector3.new(0.9, 0.2, 0.6)
			local body = Thrown(stern, "Body")
			body.Texture = cloud
			body.Color = ColorSequence.new(BODY_GREY)
			body.Orientation = Enum.ParticleOrientation.VelocityParallel
			body.Rotation = NumberRange.new(-18, 18)
			body.Squash = Fade(0, 0.95, 1, 0.35)
			body.Lifetime = NumberRange.new(0.4, 0.85)
			body.SpreadAngle = Vector2.new(6, 5)
			body.Drag = 0.7
			body.Acceleration = Vector3.new(0.5, -4.5, 0.2)
			body.MaxParticles = 100
			local beads = Thrown(stern, "Beads")
			beads.Texture = puff
			beads.FlipbookLayout = Enum.ParticleFlipbookLayout.None
			beads.Orientation = Enum.ParticleOrientation.VelocityParallel
			beads.Rotation = NumberRange.new(0)
			beads.Color = ColorSequence.new(BEAD)
			beads.Size = Fade(0, 0.014, 0.3, 0.038, 1, 0.024)
			beads.Squash = Fade(0, 3.5, 1, 3.5)
			beads.Transparency = Fade(0, 1, 0.1, 0.35, 0.6, 0.5, 1, 1)
			beads.Lifetime = NumberRange.new(0.18, 0.6)
			beads.SpreadAngle = Vector2.new(10, 17)
			beads.Acceleration = Vector3.new(0, -9.8, 0)
			beads.MaxParticles = 150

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
				Wall = Valve(wall, 125),
				Tail = tail,
				Body = Valve(body, 115),
				Beads = Valve(beads, 380),
				Stern = stern,
				Full = -1,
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
			Veil = Valve(veil, 160),
			Edge = edge,
			Kick = kick,
			Fan = Valve(fan, 200),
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
		Rate(trail.Drops, trail.Drops.Most * thrown * held * (if only then math.max(much, DROPS) else much))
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
		-- Each tyre has its own gusts, a slow one with a quick one on it.
		local beat = state.Seconds * GUSTS
		local gust = math.clamp(0.5 + 0.9 * math.noise(beat, index * 7.7, 0.3) + 0.6 * math.noise(beat * 2.7, index * 3.1, 5.9), 0, 1)
		local kicked = if hard then spins * trail.Patch * (0.55 + 0.45 * wet) * math.clamp((LOOSE_GONE - pace) / (LOOSE_GONE - LOOSE_TO), 0, 1) else 0
		-- Too little to see is nothing: a few single puffs would read as smoke.
		kicked = if kicked < 0.04 then 0 else kicked
		Rate(trail.Fan, if kicked > 0.12 then trail.Fan.Most * kicked * (0.35 + 0.8 * math.round(5 * gust) / 5) else 0)
		Rate(trail.Flung, trail.Flung.Most * kicked)
		if kicked > 0 then
			local flies = velocity * 0.75 + back * (SPIN_KEEPS * math.min(spun, 16)) + Vector3.new(0, LOOSE_RISES.X + LOOSE_RISES.Y * math.min(spun, 16), 0)
			local heel = wheel.Contact + back * 0.3 + Vector3.new(0, 0.06, 0)
			trail.Kick.CFrame = CFrame.lookAt(heel, heel + flies)
			trail.Fan.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.35, flies.Magnitude * 1.1)
			trail.Flung.Emitter.Speed = NumberRange.new(flies.Magnitude * 0.5, flies.Magnitude * 1.6)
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
			trail.Plume.Emitter.Speed = NumberRange.new(up.Magnitude * 0.82, up.Magnitude * 1.1)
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
			-- At a start it hangs under the tail and drifts back with the thrown water, at speed it stands behind the car.
			local starts = math.clamp(1 - walled * 4, 0, 1)
			walled = math.max(walled, JOINS * kicked * starts)
			Rate(only.Wall, only.Wall.Most * walled * (0.6 + 0.4 * wet) * math.round((1 - GUSTY + 2 * GUSTY * gust) * 5) / 5)
			if walled > 0 then
				local nose = state.Frame.LookVector
				local long = HALF_LONG * math.abs(nose:Dot(ahead)) + HALF_WIDE * math.abs(state.Frame.RightVector:Dot(ahead))
				local off = wheel.Contact - state.Frame.Position
				local along = off:Dot(ahead)
				local place = wheel.Contact - ahead * (along + long + WALL_BACK + (JOIN_BACK - WALL_BACK) * starts) - (off - ahead * along) * Vector3.new(1, 0, 1) * (WALL_MEETS + (JOIN_MEETS - WALL_MEETS) * starts) + Vector3.new(0, 0.12, 0)
				local goes = velocity * WALL_KEEPS + back * (0.2 * math.min(spun, 16) * starts) + Vector3.new(0, WALL_CLIMBS * (0.6 + 0.8 * gust) * (1 - 0.8 * starts), 0)
				only.Tail.CFrame = CFrame.lookAt(place, place + goes)
				only.Wall.Emitter.Speed = NumberRange.new(goes.Magnitude * 0.88, goes.Magnitude * 1.08)
			end
			local swell = math.clamp(0.5 + 1.1 * math.noise(state.Seconds * SWELLS, index * 4.3, 8.8), 0, 1)
			local whole = if hard and grounded then math.clamp((pace - BODY_FROM) / (BODY_WHOLE - BODY_FROM), 0, 1) else 0
			Rate(only.Body, only.Body.Most * (if whole > 0 then 1 else 0) * (0.7 + 0.3 * wet) * math.round((1 - SWELLING + SWELLING * swell) * 6) / 6)
			Rate(only.Beads, only.Beads.Most * whole * (0.5 + 0.5 * swell))
			if whole > 0 then
				Fill(only, whole)
				local nose = state.Frame.LookVector
				local long = HALF_LONG * math.abs(nose:Dot(ahead)) + HALF_WIDE * math.abs(state.Frame.RightVector:Dot(ahead))
				local off = wheel.Contact - state.Frame.Position
				local along = off:Dot(ahead)
				local place = wheel.Contact - ahead * (along + long + BODY_BACK + 0.5 * sliding) + Vector3.new(0, 0.25, 0)
				local goes = velocity * BODY_KEEPS + out * (BODY_ASIDE * whole) + Vector3.new(0, BODY_CLIMBS * (0.25 + 0.75 * whole) * (0.75 + 0.35 * swell), 0)
				only.Stern.CFrame = CFrame.lookAt(place, place + goes)
				only.Body.Emitter.Speed = NumberRange.new(goes.Magnitude * 0.9, goes.Magnitude * 1.08)
				only.Beads.Emitter.Speed = NumberRange.new(goes.Magnitude * 0.82, goes.Magnitude * 1.2)
			end
			Rate(only.Core, if hard then only.Core.Most * thrown * much else 0)
			Rate(only.Jets, if hard then only.Jets.Most * thrown * math.max(much - DAMP, 0) else 0)
			Rate(only.Mud, if hard then 0 elseif grass then only.Mud.Most * dug else 60 * dug)
			Rate(only.Clods, if grass then only.Clods.Most * dug else 0)
			Rate(only.Blades, if grass then only.Blades.Most * dug else 0)
			Rate(only.Stones, if surface == "Gravel" then only.Stones.Most * dug else 0)
			if hard then
				only.Jets.Emitter.Speed = NumberRange.new(rise * 0.78, rise * 1.12)
				local flow = trail.Plume.Emitter.Speed
				only.Core.Emitter.Speed = NumberRange.new(flow.Min * 0.94, flow.Max * 0.98)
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
