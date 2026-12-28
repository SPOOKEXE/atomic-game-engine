--!strict
-- Where the road of the Rally demo runs and how high the ground is: numbers only, the same on every machine, so the
-- road mesh, the plants, the minimap and the car agree without asking each other.
--
-- The road is one long loop round the origin. Its distance from there is a sum of waves over the angle, so it can
-- not cross itself, and the finest wave comes and goes to leave fast stretches between the tight ones.

local Path = {}

Path.LanesEachWay = 2
Path.LaneWidth = 3.3
Path.HalfWidth = Path.LanesEachWay * Path.LaneWidth + 0.45 -- to the edge of the asphalt, past the edge line
Path.Shoulder = 1.6 -- gravel beside the asphalt
Path.Spacing = 2 -- metres between two samples, nearly: the loop is cut into whole steps

local TURN = 2 * math.pi
local RIM = Path.HalfWidth + Path.Shoulder
-- Metres past the shoulder over which the ground goes from the road's own height to the land's.
local EMBANKMENT = 26
local CAMBER = 0.02
local MOST_BANK = 0.055

local function Radius(angle: number): number
	local tight = (0.5 + 0.5 * math.sin(2 * angle + 0.6)) ^ 2
	return 1040
		+ 150 * math.sin(2 * angle + 0.9)
		+ 95 * math.sin(3 * angle + 2.1)
		+ 52 * math.sin(7 * angle + 0.3)
		+ 30 * math.sin(13 * angle + 1.7)
		+ 31 * tight * math.sin(24 * angle)
end

-- The land before a road was cut through it.
local function Land(x: number, z: number): number
	return 34 * math.noise(x / 780, 3.5, z / 780) + 9 * math.noise(x / 260, 8.5, z / 260)
end

-- Bumps too short for a road, which only the ground beside it has.
local function Relief(x: number, z: number): number
	return 7 * math.noise(x / 74, 1.5, z / 74) + 1.6 * math.noise(x / 19, 5.5, z / 19) + 0.35 * math.noise(x / 5, 2.5, z / 5)
end

local xs: { number } = {}
local zs: { number } = {}
local ys: { number } = {}
local rights: { Vector3 } = {}
local banks: { number } = {}
local curves: { number } = {}
local count = 0

-- Even steps along the loop: walk it finely, then read places off the walked length.
do
	local FINE = 24000
	local walked = table.create(FINE + 1, 0)
	local lastX, lastZ = Radius(0), 0
	for step = 1, FINE do
		local angle = TURN * step / FINE
		local x, z = Radius(angle) * math.cos(angle), Radius(angle) * math.sin(angle)
		walked[step + 1] = walked[step] + math.sqrt((x - lastX) ^ 2 + (z - lastZ) ^ 2)
		lastX, lastZ = x, z
	end
	local total = walked[FINE + 1]
	count = math.round(total / Path.Spacing)
	Path.Spacing = total / count
	local at = 1
	for index = 1, count do
		local want = (index - 1) * Path.Spacing
		while walked[at + 1] < want do
			at += 1
		end
		local angle = TURN * (at - 1 + (want - walked[at]) / (walked[at + 1] - walked[at])) / FINE
		xs[index], zs[index] = Radius(angle) * math.cos(angle), Radius(angle) * math.sin(angle)
	end
end
Path.Count = count
Path.Length = count * Path.Spacing

local function Wrap(index: number): number
	return (index - 1) % count + 1
end

-- The mean of a ring of numbers over `reach` samples to both sides, done twice so that slopes are smooth as well.
local function Even(values: { number }, reach: number): { number }
	for _ = 1, 2 do
		local sum = 0
		for offset = -reach, reach do
			sum += values[Wrap(1 + offset)]
		end
		local out = table.create(count, 0)
		for index = 1, count do
			out[index] = sum / (2 * reach + 1)
			sum += values[Wrap(index + reach + 1)] - values[Wrap(index - reach)]
		end
		values = out
	end
	return values
end

do
	local land = table.create(count, 0)
	for index = 1, count do
		land[index] = Land(xs[index], zs[index])
	end
	ys = Even(land, 22)
	for index = 1, count do
		local before, after = Wrap(index - 1), Wrap(index + 1)
		local aheadX, aheadZ = xs[after] - xs[before], zs[after] - zs[before]
		local length = math.sqrt(aheadX * aheadX + aheadZ * aheadZ)
		rights[index] = Vector3.new(-aheadZ / length, 0, aheadX / length)
		local bendX = xs[after] - 2 * xs[index] + xs[before]
		local bendZ = zs[after] - 2 * zs[index] + zs[before]
		curves[index] = (bendX * rights[index].X + bendZ * rights[index].Z) / Path.Spacing ^ 2
	end
	curves = Even(curves, 6)
	for index = 1, count do
		banks[index] = math.clamp(-curves[index] * 5, -MOST_BANK, MOST_BANK)
	end
end

-- Any distance along the road as a whole sample and the share of the way to the next.
local function Place(along: number): (number, number, number)
	local steps = (along % Path.Length) / Path.Spacing
	local whole = math.floor(steps)
	return Wrap(whole + 1), Wrap(whole + 2), steps - whole
end

local function Mix(values: { number }, a: number, b: number, share: number): number
	return values[a] + (values[b] - values[a]) * share
end

-- How much higher the road is `aside` metres right of its middle: it sheds water to both sides, and leans into bends.
local function Crossfall(aside: number, bank: number): number
	local lean = math.clamp(math.abs(bank) / CAMBER, 0, 1)
	return aside * bank - math.abs(aside) * CAMBER * (1 - lean)
end

-- Sharpness of the bend, one over its radius in metres. Positive bends to the right.
function Path.Curve(along: number): number
	local a, b, share = Place(along)
	return Mix(curves, a, b, share)
end

-- A point on the road's surface, `aside` metres right of the middle.
function Path.Point(along: number, aside: number): Vector3
	local a, b, share = Place(along)
	local right = rights[a]:Lerp(rights[b], share)
	return Vector3.new(
		Mix(xs, a, b, share) + right.X * aside,
		Mix(ys, a, b, share) + Crossfall(aside, Mix(banks, a, b, share)),
		Mix(zs, a, b, share) + right.Z * aside
	)
end

-- The road's frame there: -Z runs along it, +X to its right, Y stands on its surface.
function Path.Frame(along: number, aside: number?): CFrame
	local off = aside or 0
	local at = Path.Point(along, off)
	local ahead = Path.Point(along + 1, off) - Path.Point(along - 1, off)
	local right = Path.Point(along, off + 0.5) - Path.Point(along, off - 0.5)
	return CFrame.lookAt(at, at + ahead, right:Cross(ahead))
end

-- The nearest place of the road: metres along it and metres right of its middle. Right within some 300 m of the road;
-- further off it still answers, with a place that may not be the very nearest.
function Path.Nearest(x: number, z: number): (number, number)
	-- The loop goes round the origin once, so the angle is a good first guess. Bends put it off by some samples.
	local best, bestSquare = 1, math.huge
	local guess = Path.IndexAt(math.atan2(z, x)) - 1
	for offset = -160, 160, 10 do
		local index = (guess + offset) % count + 1
		local offX, offZ = xs[index] - x, zs[index] - z
		local square = offX * offX + offZ * offZ
		if square < bestSquare then
			best, bestSquare = index, square
		end
	end
	local coarse = best - 1
	for offset = -9, 9, 3 do
		local index = (coarse + offset) % count + 1
		local offX, offZ = xs[index] - x, zs[index] - z
		local square = offX * offX + offZ * offZ
		if square < bestSquare then
			best, bestSquare = index, square
		end
	end
	coarse = best - 1
	for offset = -2, 2 do
		local index = (coarse + offset) % count + 1
		local offX, offZ = xs[index] - x, zs[index] - z
		local square = offX * offX + offZ * offZ
		if square < bestSquare then
			best, bestSquare = index, square
		end
	end
	local right = rights[best]
	local offX, offZ = x - xs[best], z - zs[best]
	-- Right of the road is (-aheadZ, aheadX), so ahead is (right.Z, -right.X).
	local further = math.clamp(offX * right.Z - offZ * right.X, -Path.Spacing, Path.Spacing)
	local along = ((best - 1) * Path.Spacing + further) % Path.Length
	local a, b, share = Place(along)
	local across = rights[a]:Lerp(rights[b], share)
	return along, (x - Mix(xs, a, b, share)) * across.X + (z - Mix(zs, a, b, share)) * across.Z
end

-- Samples by angle round the origin, one entry for each half degree.
local byAngle: { number } = {}
do
	local at = 1
	for entry = 0, 719 do
		local angle = TURN * entry / 720
		while at < count and math.atan2(zs[at], xs[at]) % TURN < angle do
			at += 1
		end
		byAngle[entry + 1] = at
	end
end

function Path.IndexAt(angle: number): number
	return byAngle[math.floor((angle % TURN) / TURN * 720) % 720 + 1]
end

-- How high the ground is, road included.
function Path.Height(x: number, z: number): number
	local along, aside = Path.Nearest(x, z)
	local off = math.abs(aside)
	if off <= RIM then
		return Path.Point(along, aside).Y
	end
	local rim = Path.Point(along, if aside > 0 then RIM else -RIM).Y
	local share = math.clamp((off - RIM) / EMBANKMENT, 0, 1)
	local blend = share * share * (3 - 2 * share)
	-- A shallow ditch runs along the foot of the shoulder.
	local ditch = 0.45 * math.exp(-((off - RIM - 1.8) / 1.1) ^ 2)
	return rim - ditch + (Land(x, z) + Relief(x, z) - rim) * blend
end

-- Metres along the road to where a car starts: on a straight.
Path.StartAlong = 0
do
	local best = math.huge
	for start = 0, Path.Length - 1, 20 do
		local bend = 0
		for ahead = -20, 260, 10 do
			bend = math.max(bend, math.abs(Path.Curve(start + ahead)))
		end
		if bend < best then
			best, Path.StartAlong = bend, start
		end
	end
end

return Path
