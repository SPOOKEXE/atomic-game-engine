--!native
--!strict
--!optimize 2
-- Lays out schools: which fish of it is where, clear of rock, sand and corals. All of it is worked out while the reef is
-- made, so nothing is asked of the sea floor later.

local Library = script.Parent.Parent
local Ground = require(Library.ReefBed.Ground)
local Grown = require(Library.ReefBed.Grown)
local Mesh = require(Library.ReefKit.Mesh)
local Schools = require(Library.ReefForms.Schools)
local Swim = require(Library.ReefForms.Swim)

local Lay = {}

local chance = Mesh.Chance

-- Three numbers from 0 to 1 that fill a box evenly as `index` grows, unlike dice, which leave clumps and holes.
local function Even(index: number, seed: number): (number, number, number)
	local start = 0.5 + seed * 0.137
	return (start + index * 0.8191725134) % 1, (start + index * 0.6710436067) % 1, (start + index * 0.5497004779) % 1
end

local function Between(range: { number }, share: number): number
	return range[1] + (range[2] - range[1]) * share
end

export type Cloud = {
	Name: string,
	Kind: string,
	Detail: string,
	Count: number,
	-- The least and the greatest length.
	Size: { number },
	At: Vector3,
	Half: Vector3,
	-- The least and the most metres to the ground.
	Near: { number },
	Dart: number,
	Every: number,
	Facing: number,
	Loose: number?,
	Wriggle: number?,
}

-- Fish that stand in the water round a place, and dart. The second school is the same one, for shots that see it
-- from afar.
function Lay.Cloud(cloud: Cloud, seed: number, parent: Instance): (Schools.School, Schools.School)
	local fish: { Schools.One } = {}
	local half, reach = cloud.Half, 0
	local try = 0
	while #fish < cloud.Count and try < cloud.Count * 30 do
		try += 1
		local x, y, z = Even(try, seed)
		local place = Vector3.new(x * 2 - 1, y * 2 - 1, z * 2 - 1)
		local out = place.Magnitude
		if out > 1 then
			continue
		end
		place *= half
		local at = cloud.At + place
		-- In bunches, with thin water between them.
		local bunch = math.noise(at.X * 0.55 + seed, at.Y * 0.7, at.Z * 0.55) * 1.6 + 0.55
		if chance(seed, try, 4) > bunch then
			continue
		end
		local clear = Ground.Distance(at)
		if clear >= cloud.Near[1] then
			clear = math.min(clear, Grown.Distance(at))
		end
		-- Fewer the further they are from cover.
		local most = cloud.Near[1] + (cloud.Near[2] - cloud.Near[1]) * (0.25 + 0.75 * chance(seed, try, 1))
		if clear < cloud.Near[1] or clear > most then
			continue
		end
		reach = math.max(reach, place.Magnitude)
		local small = chance(seed, try, 2)
		local size = Between(cloud.Size, small * small)
		table.insert(fish, {
			Place = place,
			Seed = chance(seed, try, 3),
			Size = size,
			Pace = cloud.Loose or 1,
			Mode = Swim.Hover,
			-- A dart to a corner of its room is 1.6 times as long as one along a side.
			Set = { math.min(cloud.Dart, math.max((clear - size * 0.4) / 1.6, 0.03)), cloud.Every, cloud.Facing, cloud.Wriggle or 0 },
		})
	end
	assert(#fish > 0, `{cloud.Name}: no room for fish`)
	local at = CFrame.new(cloud.At)
	reach += cloud.Dart * 2 + 1.5
	return Schools.New(cloud.Name, cloud.Kind, cloud.Detail, fish, at, reach, parent),
		Schools.New(`{cloud.Name} afar`, cloud.Kind, "Speck", fish, at, reach, parent)
end

export type Stream = {
	Name: string,
	Kind: string,
	Detail: string,
	Count: number,
	Size: { number },
	-- Four places that the school goes through.
	Way: { Vector3 },
	Pace: number,
	-- Metres from its first fish to its last, and from its middle to the outermost at the side and above.
	Long: number,
	Wide: number,
	High: number,
	-- Metres along the way that its first fish is at when the shot begins.
	Begin: number,
	Weave: number?,
	Row: number?,
	Steady: number?,
	-- Metres that must stay between a fish and the ground.
	Clear: number?,
}

export type Line = { At: CFrame, Bend: Vector3, Finish: Vector3, Lead: number, Long: number }

-- The bent line through four places, as `Swim` wants it.
function Lay.Line(way: { Vector3 }): Line
	local a, p, q, d = way[1], way[2], way[3], way[4]
	local b = (p * 18 - a * 5 - q * 9 + d * 2) / 6
	local c = (q * 18 + a * 2 - p * 9 - d * 5) / 6
	local long, last = 0, a
	for step = 1, 32 do
		local k = step / 32
		local n = 1 - k
		local here = a * (n * n * n) + b * (3 * n * n * k) + c * (3 * n * k * k) + d * (k * k * k)
		long += (here - last).Magnitude
		last = here
	end
	return { At = CFrame.lookAt(a, b), Bend = c - a, Finish = d - a, Lead = (b - a).Magnitude, Long = long }
end

-- Where a fish is when the line has been swum to `along` metres, as the shader finds it but for the weaving.
function Lay.On(line: Line, along: number, x: number, y: number): Vector3
	local s = along / line.Long
	local k = math.clamp(s, 0, 1)
	local n = 1 - k
	local b, c, d = line.At.LookVector * line.Lead, line.Bend, line.Finish
	local go = (b * (n * n) + (c - b) * (2 * n * k) + (d - c) * (k * k)) * 3
	local at = b * (3 * n * n * k) + c * (3 * n * k * k) + d * (k * k * k) + go * (s - k)
	local right = go:Cross(Vector3.yAxis).Unit
	return line.At.Position + at + right * x + right:Cross(go).Unit * y
end

-- Metres between two places on a way that are asked for corals.
local STEP = 0.25

-- Fish that go along a way through a shot of `seconds`. Those that would meet rock on it swim nearer its middle, or
-- are left out.
function Lay.Stream(stream: Stream, seconds: number, seed: number, parent: Instance): (Schools.School, Line)
	local weave = stream.Weave or 0.15
	local apart = weave * 1.4 + stream.Size[2] * 0.3
	-- The line as it lies between the corals, every quarter of a metre: middle, right and up.
	local from, whole = stream.Begin - stream.Long, stream.Pace * seconds
	local way = table.clone(stream.Way)
	local line: Line
	local middles: { Vector3 }, rights: { Vector3 }, ups: { Vector3 } = {}, {}, {}
	for try = 1, 30 do
		line = Lay.Line(way)
		local push = table.create(4, Vector3.zero)
		local met = false
		for step = 0, math.ceil((whole + stream.Long) / STEP) do
			local along = from + step * STEP
			local middle = Lay.On(line, along, 0, 0)
			middles[step + 1] = middle
			rights[step + 1] = Lay.On(line, along, 1, 0) - middle
			ups[step + 1] = Lay.On(line, along, 0, 1) - middle
			if Grown.Distance(middle) < apart + stream.High * 0.5 then
				push[math.clamp(math.round(along / line.Long * 3) + 1, 1, 4)] += Grown.Away(middle) + Vector3.yAxis * 0.3
				met = true
			end
		end
		if not met or try == 30 then
			break
		end
		-- The way bends round the corals that it meets, and rather over them.
		for index, by in push do
			if by.Magnitude > 0.1 then
				way[index] += by.Unit * 0.08
			end
		end
	end
	local clear = (stream.Clear or 0.3) + weave
	local fish: { Schools.One } = {}
	local reach = 0
	for index = 1, stream.Count do
		local u, w, l = Even(index, seed)
		local round, out = u * 2 * math.pi, math.sqrt(w)
		-- Blunt in front and thin behind.
		local back = l * stream.Long
		local full = math.min(1, 0.45 + l * 5) * (1 - 0.55 * math.max(l - 0.6, 0) / 0.4)
		local x, y = math.cos(round) * out * full * stream.Wide, math.sin(round) * out * full * stream.High
		local fits = false
		for _ = 1, 3 do
			fits = true
			for step = 0, 14 do
				local at = Lay.On(line, stream.Begin + stream.Pace * seconds * step / 14 - back, x, y)
				if at.Y > -0.5 or Ground.Distance(at) < clear then
					fits = false
					break
				end
			end
			if fits then
				local first = (stream.Long - back) // STEP + 1
				for step = first, first + math.ceil(whole / STEP) do
					if Grown.Distance(middles[step] + rights[step] * x + ups[step] * y) < apart then
						fits = false
						break
					end
				end
			end
			if fits then
				break
			end
			x *= 0.5
			y *= 0.5
		end
		if not fits then
			continue
		end
		for step = 0, 4 do
			local at = Lay.On(line, stream.Begin + stream.Pace * seconds * step / 4 - back, x, y)
			reach = math.max(reach, (at - line.At.Position).Magnitude)
		end
		table.insert(fish, {
			Place = Vector3.new(x, y, back - stream.Begin),
			Seed = chance(seed, index, 3),
			Size = Between(stream.Size, chance(seed, index, 2)),
			Pace = stream.Pace,
			Mode = Swim.Stream,
			Set = { weave, line.Long, stream.Row or 0, stream.Steady or 0.3 },
		})
	end
	if #fish < stream.Count * 0.8 then
		warn(`Reef: {stream.Name} has room for {#fish} of {stream.Count} fish`)
	end
	return Schools.New(stream.Name, stream.Kind, stream.Detail, fish, line.At, reach + weave * 2 + 2, parent), line
end

export type Mill = {
	Name: string,
	Kind: string,
	Detail: string,
	Count: number,
	Size: { number },
	At: Vector3,
	-- Of the ring: its radius, half its thickness and half its height.
	Ring: number,
	Thick: number,
	High: number,
	-- How much wider it is at the top, as a share of its radius.
	Flare: number,
	Pace: number,
}

-- Fish that go round and round in a ring as thick as a ball.
function Lay.Mill(mill: Mill, seed: number, parent: Instance): Schools.School
	local fish: { Schools.One } = {}
	for index = 1, mill.Count do
		local u, w, l = Even(index, seed)
		table.insert(fish, {
			-- Shaken a little, or the even numbers show as columns.
			Place = Vector3.new(
				u * 2 * math.pi + chance(seed, index, 5) * 0.5,
				w * 2 * math.pi + chance(seed, index, 6) * 0.4,
				l ^ 0.5 * (0.92 + 0.16 * chance(seed, index, 7))
			),
			Seed = chance(seed, index, 3),
			Size = Between(mill.Size, chance(seed, index, 2)),
			Pace = mill.Pace,
			Mode = Swim.Mill,
			Set = { mill.Ring, mill.Thick, mill.High, mill.Flare },
		})
	end
	local reach = math.max(mill.Ring * (1 + mill.Flare) + mill.Thick, mill.High) * 1.25 + 2
	return Schools.New(mill.Name, mill.Kind, mill.Detail, fish, CFrame.new(mill.At), reach, parent)
end

-- The nearest place to `at`, or nearly, that is `clear` metres from the ground and from corals.
function Lay.Free(at: Vector3, clear: number): Vector3
	for _ = 1, 40 do
		local far = Ground.Distance(at)
		if far >= clear then
			if Grown.Distance(at) >= clear then
				break
			end
			far = clear - 0.05
		end
		at += (Ground.Normal(at) + Vector3.yAxis * 0.4) * (clear - far)
	end
	return at
end

-- One fish in the water at a place of its own.
function Lay.One(place: Vector3, size: number, seed: number, dart: number, every: number, facing: number, loose: number, wriggle: number): Schools.One
	return { Place = place, Seed = seed, Size = size, Pace = loose, Mode = Swim.Hover, Set = { dart, every, facing, wriggle } }
end

return Lay
