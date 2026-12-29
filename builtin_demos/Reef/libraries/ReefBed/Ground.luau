--!native
--!strict
--!optimize 2
-- The shape of the sea floor as numbers: how far any place is from rock, and how high the sand lies. The meshes,
-- the corals, the light in the corners and the tests of the cameras all ask it, so they agree.
--
-- Metres, with the still water at 0. A lane of sand winds along Z between heads of rock. A wall with a shelf on top
-- is on the left (-X), the floor falls away into deep water on the right, and an arch spans the lane at Z -30.

local Ground = {}

-- The part of the world that has a floor.
Ground.LOW = Vector3.new(-46, -30, -66)
Ground.HIGH = Vector3.new(70, 0, 50)

-- Middle of the lane of sand.
function Ground.Lane(z: number): number
	return 5 * math.sin(z / 15) + 1.6 * math.sin(z / 6.3 + 1)
end

type Head = { At: Vector3, Size: Vector3, Reach: number }

-- Heads of rock: middle, half size.
local heads: { Head } = {}
local function head(x: number, y: number, z: number, wide: number, high: number, deep: number)
	local size = Vector3.new(wide, high, deep)
	table.insert(heads, { At = Vector3.new(x, y, z), Size = size, Reach = math.max(wide, high, deep) + 3 })
end
-- The big ones that shots are built on.
head(11, -11.5, 9, 4.2, 4.2, 3.6)
head(13.5, -9.5, 11.5, 2.6, 3.4, 2.4)
head(-11.5, -11.8, 5, 3.8, 3.6, 4.4)
head(-12.5, -9.6, 3, 2.2, 3, 2.4)
head(9.5, -12, -9, 3.4, 3.6, 4.2)
head(15, -11, -13, 4.6, 6, 4)
head(16.5, -7.5, -14.5, 2.4, 3.8, 2.4)
head(-8, -12.6, -15, 3, 2.8, 3.6)
head(29, -13, -3, 5, 10, 5)
head(27.5, -7, -1.5, 2.6, 4.4, 2.8)
head(31, -14, 24, 5.5, 5, 6)
head(21, -13, 30, 4.6, 4.4, 5)
head(26, -14, -33, 6, 7, 5)
head(4, -13.4, 34, 3.4, 2.4, 3)
head(-9, -12.4, 27, 4.6, 4, 5)
-- The feet of the arch.
head(-9.6, -11, -30, 3.4, 6.4, 3.6)
head(4.8, -11, -31, 3.2, 6, 3.4)
-- Small ones on the sand.
head(5.8, -12.7, 1.2, 1.6, 1.7, 1.8)
head(-4.6, -13.1, 15, 1.6, 1.4, 1.4)
head(1.6, -13, 22.5, 1.3, 1.2, 1.5)
head(-2.6, -13.1, -3.2, 1.3, 1.25, 1.1)
head(19, -13.6, 1.5, 2, 1.9, 2.2)
head(22, -14, 13, 2.8, 2.6, 2.4)
head(-1.2, -13, -45, 2.4, 2, 2.2)
head(13, -13, -47, 4, 4.4, 3.6)

-- For the shade that rocks throw in the water.
Ground.Heads = heads

local noise = math.noise

-- Outcrops strewn round the big heads and at the foot of the wall, so that no rock stands alone. They leave the
-- lane free.
do
	local random = Random.new(29)
	local big = #heads
	local made = 0
	while made < 110 do
		local x: number, z: number = 0, 0
		if made % 3 == 0 then
			x = random:NextNumber(-23, -16)
			z = random:NextNumber(-60, 46)
		else
			local beside = heads[random:NextInteger(1, big)]
			local turn, far = random:NextNumber(0, 2 * math.pi), random:NextNumber(0.85, 1.7)
			x = beside.At.X + math.cos(turn) * beside.Size.X * far
			z = beside.At.Z + math.sin(turn) * beside.Size.Z * far
		end
		local wide = random:NextNumber(0.5, 1) * random:NextNumber(0.8, 2.6)
		if math.abs(x - Ground.Lane(z)) > 3.6 + wide and x < 36 then
			head(x, -13 + wide * random:NextNumber(0.1, 0.5), z, wide, wide * random:NextNumber(0.7, 1.3), wide * random:NextNumber(0.8, 1.3))
			made += 1
		end
	end
end
-- Where the sand falls away, in front of the eye as it goes out over the drop.
head(39.6, -14, -3.4, 2.6, 2.7, 2.8)
head(37.6, -13.6, 1.4, 1.2, 1.3, 1.1)

-- The heads that reach into a square of the floor, so that a place asks only those. Past `FAR` metres nobody needs
-- to know how far a rock is.
local SQUARE, FAR = 6, 4
local squares: { [number]: { Head } } = {}
for _, one in heads do
	local reach = one.Reach + FAR
	for i = (one.At.X - reach) // SQUARE, (one.At.X + reach) // SQUARE do
		for k = (one.At.Z - reach) // SQUARE, (one.At.Z + reach) // SQUARE do
			local key = i * 1024 + k
			local found = squares[key]
			if found then
				table.insert(found, one)
			else
				squares[key] = { one }
			end
		end
	end
end
local NONE: { Head } = {}

-- Round knobs packed side by side, 0 between them to 1 on top: old coral that new coral grew over.
local JITTER = {}
do
	local random = Random.new(5)
	for index = 0, 255 do
		JITTER[index + 1] = Vector3.new(random:NextNumber(0.2, 0.8), random:NextNumber(0.2, 0.8), random:NextNumber(0.2, 0.8))
	end
end
local function Knobs(x: number, y: number, z: number): number
	local bx, by, bz = math.floor(x - 0.5), math.floor(y - 0.5), math.floor(z - 0.5)
	local here = Vector3.new(x, y, z)
	local near = 1
	for corner = 0, 7 do
		local cx, cy, cz = bx + corner % 2, by + corner // 2 % 2, bz + corner // 4
		local way = Vector3.new(cx, cy, cz) + JITTER[bit32.band(cx * 73 + cy * 157 + cz * 211, 255) + 1] - here
		near = math.min(near, way:Dot(way))
	end
	return 1 - near
end

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Ground.Smooth = Smooth

-- The lower of two distances, with a fillet `wide` metres wide between them.
local function Join(a: number, b: number, wide: number): number
	local h = math.max(wide - math.abs(a - b), 0) / wide
	return math.min(a, b) - h * h * wide * 0.25
end

-- Height of the sand, without the drift against rock.
function Ground.Sand(x: number, z: number): number
	local high = -12.6 + 0.45 * noise(x * 0.09, z * 0.09, 3.1) + 0.12 * noise(x * 0.33, z * 0.33, 8.2)
	-- Banked a little beside the lane, and the drop into the blue.
	high += 0.5 * Smooth(3, 11, math.abs(x - Ground.Lane(z)))
	local edge = x - 36 - 5 * noise(z * 0.05, 2.7)
	if edge > 0 then
		high -= edge * 0.32 + edge * edge * 0.018
	end
	return high
end

-- Metres to the nearest rock, below zero inside it. Without the fine relief that `Rock` puts on.
local function Mass(x: number, y: number, z: number): number
	local d = FAR
	-- The wall: a face that leans out over its foot, and a shelf on top.
	local face = x + 25 + 3.4 * noise(z * 0.07, 5.5) + 1.6 * noise(z * 0.21, y * 0.12, 1.5) + 1.5 * math.sin(y * 0.55 + z * 0.05)
	local shelf = y + 4.2 + 1.3 * noise(x * 0.12, z * 0.12, 9.3)
	-- Three gullies cut into it.
	for _, at in { 17, -8, -41 } do
		face += 5 * math.exp(-((z - at) / 2.4) ^ 2) * Smooth(-13.5, -8, y)
	end
	if face < FAR and shelf < FAR then
		d = -Join(-face, -shelf, 1.4)
	end
	local here = Vector3.new(x, y, z)
	for _, one in squares[x // SQUARE * 1024 + z // SQUARE] or NONE do
		local way = here - one.At
		if way.Magnitude < one.Reach + FAR then
			-- An ellipsoid, near enough.
			local inside = (way / one.Size).Magnitude
			local slope = (way / (one.Size * one.Size)).Magnitude
			if slope > 1e-6 then
				d = Join(d, inside * (inside - 1) / slope, 1.8)
			end
		end
	end
	-- The arch: half a ring over the lane.
	local ax, ay, az = x + 2.4, y + 12.2, z + 30.5 + 0.8 * math.sin(x * 0.4)
	if ay > -2 then
		local ring = math.sqrt(ax * ax * 0.82 + ay * ay) - 6.6
		local thick = 1.75 + 0.5 * noise(x * 0.4, y * 0.4, 4.4)
		d = Join(d, math.sqrt(ring * ring + az * az * 0.62) - thick, 1.4)
	end
	return d
end

-- Metres to the nearest rock, 4 at most.
function Ground.Rock(x: number, y: number, z: number): number
	local d = Mass(x, y, z)
	if d > 2.2 or d < -2.2 then
		return d
	end
	-- Lumps, holes and ledges, as old reef has.
	d -= 0.85 * noise(x * 0.31, y * 0.36, z * 0.31)
	d -= 0.42 * noise(x * 0.83 + 5, y * 0.95, z * 0.83)
	local lumpy = Smooth(-0.35, 0.3, noise(x * 0.17, y * 0.2 + 7, z * 0.17))
	d -= lumpy * (0.62 * Knobs(x * 0.62, y * 0.7, z * 0.62) + 0.24 * Knobs(x * 1.5 + 9, y * 1.6, z * 1.5) - 0.35)
	d -= 0.16 * noise(x * 1.9, y * 2.2 + 3, z * 1.9)
	d += 0.2 * math.sin(y * 2.6 + 2.2 * noise(x * 0.2, z * 0.2, 6.6)) * Smooth(-13, -10, y)
	return d
end

-- Height of the sand with what drifted up against rock.
function Ground.Floor(x: number, z: number): number
	local sand = Ground.Sand(x, z)
	return sand + 0.3 * Smooth(1.2, 0, Ground.Rock(x, sand, z))
end

-- Metres to rock or sand.
function Ground.Distance(at: Vector3): number
	return math.min(Ground.Rock(at.X, at.Y, at.Z), at.Y - Ground.Sand(at.X, at.Z))
end

-- The way out of the rock at a place near it.
function Ground.Normal(at: Vector3): Vector3
	local e = 0.12
	local x, y, z = at.X, at.Y, at.Z
	return Vector3.new(
		Ground.Rock(x + e, y, z) - Ground.Rock(x - e, y, z),
		Ground.Rock(x, y + e, z) - Ground.Rock(x, y - e, z),
		Ground.Rock(x, y, z + e) - Ground.Rock(x, y, z - e)
	).Unit
end

-- How open a place is to the water round it, 0 in a crack to 1 on a ledge.
function Ground.Open(at: Vector3, normal: Vector3): number
	local shut, weight = 0, 0.55
	for _, step in { 0.35, 0.8, 1.7, 3.4 } do
		local to = at + normal * step
		shut += weight * math.clamp((step - math.min(Ground.Rock(to.X, to.Y, to.Z), to.Y - Ground.Sand(to.X, to.Z))) / step, 0, 1)
		weight *= 0.62
	end
	return math.clamp(1 - shut, 0, 1)
end

-- The top of what is solid at a place, from above.
function Ground.Top(x: number, z: number): number
	local sand = Ground.Sand(x, z)
	local y = 0
	while y > sand do
		local d = Ground.Rock(x, y, z)
		if d < 0.04 then
			return y
		end
		y -= math.max(d * 0.7, 0.05)
	end
	return sand
end

return Ground
