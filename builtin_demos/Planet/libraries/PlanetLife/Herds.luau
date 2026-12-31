--!native
--!strict
--!optimize 2
-- Where each animal of a group is at a second of the shared clock, and how it shies from the eye.
--
-- What an animal does by itself follows from the group's seed and the clock alone, so whoever comes back finds it where it
-- would have gone. Only one that ran from the eye goes its own way, and walks back to where it belongs after.
--
-- All places are on the group's own plane: x and z metres from its home, y over it.

local Chance = require(script.Parent.Chance)
local Cells = require(script.Parent.Cells)
local Kinds = require(script.Parent.Kinds)
local Land = require(script.Parent.Land)
local Rig = require(script.Parent.Rig)

local Herds = {}

local sin, cos, sqrt, floor, abs, atan2 = math.sin, math.cos, math.sqrt, math.floor, math.abs, math.atan2
local min, max, clamp = math.min, math.max, math.clamp
local TAU = 2 * math.pi
-- An animal eases after its place, that many seconds behind it, so its feet do not slide where the way bends. So it is
-- told the place it should have by then. In the air there are no feet, and it is faster.
local LAG, LAG_ALOFT = 1 / 6, 1 / 25
-- A bird's feet leave the ground no earlier than its wings are open: where on the line of `Rig` that is, and where they
-- beat while the legs still hang, to push off or to land. Before a move through the air they open that many seconds early.
local OPEN, HANGS, EARLY = 0.7, 0.725, 0.55

export type Member = {
	Index: number,
	Slot: number,
	Variant: number,
	Size: number,
	Tint: number,
	-- Where it is, the way it looks (0 along -Z, more to the left), how fast it goes, and what its body does.
	X: number, Z: number,
	Heading: number, Speed: number, Gait: number, Turn: number, Pitch: number, Bank: number,
	-- Between two of its places: which one it is at, both of them, and the ways it looks there.
	Leg: number,
	AX: number, AZ: number, BX: number, BZ: number, CX: number, CZ: number, DX: number, DZ: number,
	Length: number, Starts: number, Lasts: number, Flies: boolean,
	-- The ways it looks at both ends as lines, and at the far one as an angle.
	UX: number, UZ: number, WX: number, WZ: number, Ends: number,
	-- What chance gave it for good: seconds between two moves, the part of them it is late by, how near it lets the eye
	-- come, and by how much it changes its mind later than the others. Then what it does since when it stands.
	Beat: number, Late: number, Shy: number, Rests: number, Mood: number, MoodAt: number,
	-- The square of the shared grid it was on last, and the heights at its corners.
	KX: number, KZ: number, KA: number, KB: number, KC: number, KD: number,
	-- Its own way, after it was frightened: until when it runs and until when it stays away.
	Free: boolean, Runs: number, Away: number, High: number,
	Placed: boolean,
	-- What is drawn: the place, round the trunks and on the ground, and how the ground rises there along x and z.
	PX: number, PY: number, PZ: number, SX: number, SZ: number,
	Level: number,
	-- How much its own place is higher than the shared grid says, how much that should be, and when it was last asked for.
	Off: number, Wants: number, Asked: number, AskedX: number, AskedZ: number,
}

export type Herd = {
	Home: Cells.Home,
	Species: Kinds.Species,
	Land: Land.Land,
	Members: { Member },
	-- The places it goes to, by their number.
	Stops: { [number]: Vector3 },
	-- Whether it can go straight to that stop from the one before. Else it goes over its home.
	Straight: { [number]: boolean },
	-- The steepest rise and the deepest water it walks through.
	Steepest: number,
	Wade: number,
	-- Seconds from one stop to the next.
	Every: number,
	-- What the animals keep round: trunks near by, as x, z and radius.
	Trunks: { number },
	-- The ring that a group swims on. Its plane is the water's surface.
	Ring: number,
	-- Until when all of it is on its guard, metres to the eye, and when its trunks were last asked for.
	Wake: number,
	Far: number,
	Checked: number,
	-- How many of it are drawn, and the seconds since it last moved.
	Shown: number,
	Owed: number,
	-- How fast the fastest of it went when it was moved last.
	Quick: number,
	-- Where its animals were then: metres from the eye to the nearest, and the middle and the radius of a ball about them.
	Near: number, MX: number, MY: number, MZ: number, Wide: number,
	-- Its middle at a second and the number of its stop, for all that ask in the same frame, and whether it lies at that stop.
	MidAt: number, MidX: number, MidZ: number, MidStop: number, Lies: boolean, LiesAt: number,
	-- Where the plane's middle is in the frame of the points, and how it is turned there.
	OX: number, OY: number, OZ: number, Cos: number, Sin: number,
}

local function near(from: number, to: number): number
	local off = (to - from) % TAU
	return if off > math.pi then off - TAU else off
end

-- Whether a group may stay at a place. What only flies may anywhere, or anywhere along its shore.
local function stays(herd: Herd, x: number, z: number): boolean
	local land = herd.Land
	if herd.Species.Way == "Circle" then
		local water, ground = land:Edge(x, z)
		return land.Shore == nil or water and ground
	end
	return land:Fit(x, z, herd.Steepest, herd.Wade)
end

-- How far from home that way it can go and stay.
local function reach(herd: Herd, x: number, z: number, far: number): number
	local species, land = herd.Species, herd.Land
	if species.Way ~= "Flock" and species.Way ~= "Circle" then
		far = land:Along(0, 0, x * far, z * far, herd.Steepest, herd.Wade)
		if land.Shore == nil then
			return far
		end
	elseif species.Way == "Circle" and land.Shore == nil then
		return far
	end
	-- What flies may cross water, only not land in it.
	while far > 0.5 and not stays(herd, x * far, z * far) do
		far = if far > species.Roam * 0.2 then far * 0.7 else 0
	end
	return far
end

-- Where the group goes next: from home that way until there is sea, a cliff or a lake.
local function stop(herd: Herd, number: number): Vector3
	local known = herd.Stops[number]
	if known ~= nil then
		return known
	end
	local species, seed = herd.Species, herd.Home.Seed
	local turn = number * 2.39996 + Chance(seed, number, 31) * 1.4
	local wanted = species.Roam * sqrt(0.12 + 0.88 * Chance(seed, number, 32))
	local x, z = cos(turn), sin(turn)
	local far = if wanted > 0.5 then reach(herd, x, z, wanted) else wanted
	if herd.Land.Shore ~= nil then
		-- Most ways lead off a shore, and one or two along it.
		for try = 1, 7 do
			if far >= wanted * 0.6 then
				break
			end
			local cx, cz = cos(turn + try * 0.785), sin(turn + try * 0.785)
			local there = reach(herd, cx, cz, wanted)
			if there > far then
				far, x, z = there, cx, cz
			end
		end
	end
	local place = Vector3.new(x * far, 0, z * far)
	herd.Stops[number] = place
	-- Only the last ones are asked for again.
	herd.Stops[number - 6], herd.Straight[number - 6] = nil, nil
	return place
end

local function straight(herd: Herd, number: number, from: Vector3, to: Vector3): boolean
	local known = herd.Straight[number]
	if known == nil then
		local far = (to - from).Magnitude
		known = herd.Land:Along(from.X, from.Z, to.X, to.Z, herd.Steepest, herd.Wade) >= far - 0.01
		herd.Straight[number] = known
	end
	return known
end

-- The middle of the group at a second: it waits at one stop and then walks to the next.
local function middle(herd: Herd, clock: number): (number, number, number)
	local cycle = clock / herd.Every
	local number = floor(cycle)
	local from = stop(herd, number)
	local way = herd.Species.Way
	local past = (cycle - number) * herd.Every - (herd.Species.Stay or 70)
	if past <= 0 then
		return from.X, from.Z, number
	end
	local to = stop(herd, number + 1)
	if way == "Flock" then
		-- What flies is at the one stop or at the other.
		return to.X, to.Z, number
	end
	local gone = past * herd.Species.Speed[1] * 0.8
	if way ~= "Circle" and not straight(herd, number + 1, from, to) then
		local home = from.Magnitude
		if gone < home then
			local left = 1 - gone / home
			return from.X * left, from.Z * left, number
		end
		local part = min((gone - home) / max(to.Magnitude, 0.01), 1)
		return to.X * part, to.Z * part, number
	end
	local part = min(gone / max((to - from).Magnitude, 0.01), 1)
	return from.X + (to.X - from.X) * part, from.Z + (to.Z - from.Z) * part, number
end

local function lying(herd: Herd, number: number): boolean
	return Chance(herd.Home.Seed, number, 41) < (herd.Species.Lying or 0)
end

-- The same for all animals of the group in one frame.
local function middleNow(herd: Herd, clock: number): (number, number, number)
	if herd.MidAt ~= clock then
		herd.MidX, herd.MidZ, herd.MidStop = middle(herd, clock)
		herd.MidAt = clock
	end
	return herd.MidX, herd.MidZ, herd.MidStop
end

-- Seconds between two moves of an animal. In a file all move together, or they would run into each other.
local function beat(herd: Herd, index: number): number
	if herd.Species.File then
		return 16
	end
	return 13 + 9 * Chance(herd.Home.Seed, index, 51)
end

-- What part of a beat an animal is late by.
local function late(herd: Herd, index: number): number
	return Chance(herd.Home.Seed, if herd.Species.File then 0 else index, 52)
end

-- Where an animal stands after its move of that number.
local function place(herd: Herd, index: number, leg: number): (number, number)
	local species, seed = herd.Species, herd.Home.Seed
	local clock, loose = (leg + late(herd, index)) * beat(herd, index), 1
	if species.File then
		-- Each is where the first one was a little earlier.
		clock -= (index - 1) * species.Length * 1.7 / (species.Speed[1] * 0.8)
	end
	local x, z, number = middle(herd, clock)
	if species.File then
		local from, to = stop(herd, number), stop(herd, number + 1)
		local off = min((x - from.X) ^ 2 + (z - from.Z) ^ 2, (x - to.X) ^ 2 + (z - to.Z) ^ 2)
		loose = max(1 - sqrt(off) / (species.Spread * 1.5 + 1), 0)
	end
	-- Spread evenly like the seeds of a sunflower, and never quite.
	local count = herd.Home.Count
	if count > 1 then
		local out = species.Spread * sqrt((index - 0.5 + 0.5 * Chance(seed, index, 53)) / count) * loose
		local turn = index * 2.39996 + (Chance(seed, index, 54) - 0.5) * 0.9 + number * 0.35
		x += cos(turn) * out
		z += sin(turn) * out
	end
	if not lying(herd, number) and species.Way ~= "Burrow" then
		-- It feeds on in a loop round its place, and leaves its neighbours theirs.
		local loop = loose * min(species.Length * 3, if count > 1 then species.Spread * 0.6 / sqrt(count) else species.Length * 3)
		local turn = leg * 0.85 + seed % 6
		x += cos(turn) * loop
		z += sin(turn) * loop
	end
	-- Where that is in the water it stays nearer to the middle, whose way is known to be good.
	if not herd.Land:Fit(x, z, herd.Steepest * 1.4, herd.Wade) then
		local cx, cz = middle(herd, clock)
		if herd.Land.Shore ~= nil then
			-- A shore is narrow: elsewhere round the middle there is room before all crowd into it.
			for try = 1, 5 do
				local c, s = cos(try * TAU / 6), sin(try * TAU / 6)
				local nx, nz = cx + (x - cx) * c - (z - cz) * s, cz + (x - cx) * s + (z - cz) * c
				if herd.Land:Fit(nx, nz, herd.Steepest * 1.4, herd.Wade) then
					return nx, nz
				end
			end
		end
		for part = 0.6, 0, -0.3 do
			local nx, nz = cx + (x - cx) * part, cz + (z - cz) * part
			if part < 0.1 or herd.Land:Fit(nx, nz, herd.Steepest * 1.4, herd.Wade) then
				return nx, nz
			end
		end
	end
	return x, z
end

-- How far two stops lie apart when what flies goes from one to the other through the air.
local function afar(species: Kinds.Species): number
	return max(species.Length * 8, 6)
end

-- The move an animal is in at a second, as a bend that begins and ends the way it looks there.
local function startLeg(herd: Herd, one: Member, leg: number)
	local index = one.Index
	local ax, az, bx, bz, cx, cz, dx, dz
	if one.Placed and leg == one.Leg + 1 then
		ax, az, bx, bz, cx, cz = one.BX, one.BZ, one.CX, one.CZ, one.DX, one.DZ
	else
		ax, az = place(herd, index, leg - 1)
		bx, bz = place(herd, index, leg)
		cx, cz = place(herd, index, leg + 1)
	end
	dx, dz = place(herd, index, leg + 2)
	one.AX, one.AZ, one.BX, one.BZ, one.CX, one.CZ, one.DX, one.DZ = ax, az, bx, bz, cx, cz, dx, dz
	one.Leg = leg
	local ux, uz, wx, wz = cx - ax, cz - az, dx - bx, dz - bz
	local ul, wl = sqrt(ux * ux + uz * uz), sqrt(wx * wx + wz * wz)
	if ul > 1e-3 then
		ux, uz = ux / ul, uz / ul
	else
		ux, uz = 0, -1
	end
	if wl > 1e-3 then
		wx, wz = wx / wl, wz / wl
	else
		wx, wz = ux, uz
	end
	one.UX, one.UZ, one.WX, one.WZ, one.Ends = ux, uz, wx, wz, atan2(-wx, -wz)
	local far = sqrt((cx - bx) ^ 2 + (cz - bz) ^ 2)
	local seconds = one.Beat
	one.Length = far
	one.Starts = (leg + one.Late) * seconds
	local speed = herd.Species.Speed[1] * one.Size
	one.Flies = herd.Species.Way == "Flock" and far > afar(herd.Species)
	if one.Flies then
		speed = (herd.Species.Air :: any).Speed
	end
	one.Lasts = min(max(far * 1.12, 0.01) / (speed * (0.85 + 0.15 * Chance(herd.Home.Seed, index, 55))) + 0.7, seconds)
end

-- Where an animal of the ground is by itself: its place, the way it looks, and how much of its move lies behind it.
local function own(herd: Herd, one: Member, clock: number): (number, number, number, number)
	local leg = floor(clock / one.Beat - one.Late)
	if leg ~= one.Leg or not one.Placed then
		startLeg(herd, one, leg)
	end
	local bx, bz, cx, cz, length = one.BX, one.BZ, one.CX, one.CZ, one.Length
	if length < 0.05 then
		return bx, bz, atan2(-one.UX, -one.UZ), 1
	end
	local t, lasts = clock - one.Starts, one.Lasts
	if t >= lasts then
		return cx, cz, one.Ends, 1
	end
	local ux, uz, wx, wz = one.UX, one.UZ, one.WX, one.WZ
	local soft = min(0.7, lasts * 0.3)
	local s
	if t < soft then
		s = t * t / (2 * soft)
	elseif t > lasts - soft then
		s = lasts - soft - (lasts - t) ^ 2 / (2 * soft)
	else
		s = t - soft / 2
	end
	s /= lasts - soft
	local pull = length * 1.05
	local n = 1 - s
	-- A cubic bend through both places along both ways.
	local h0, h1, h2, h3 = n * n * (1 + 2 * s), s * n * n * pull, s * s * (3 - 2 * s), -s * s * n * pull
	local x, z = bx * h0 + ux * h1 + cx * h2 + wx * h3, bz * h0 + uz * h1 + cz * h2 + wz * h3
	local g0, g1, g3 = 6 * s * n, n * (1 - 3 * s) * pull, s * (3 * s - 2) * pull
	local vx, vz = (cx - bx) * g0 + ux * g1 + wx * g3, (cz - bz) * g0 + uz * g1 + wz * g3
	return x, z, atan2(-vx, -vz), s
end

-- Metres between two places of a loop that are asked how high the ground is.
local LOOP = 35

-- Birds in the air that need no ground under them: rings and wedges.
local function aloft(herd: Herd, one: Member, clock: number): (number, number, number, number, number, number)
	local species, seed, index = herd.Species, herd.Home.Seed, one.Index
	local air = species.Air :: any
	local low, high = air.Height[1], air.Height[2]
	if species.Way == "Circle" then
		-- Rings that drift with the group, each bird on one of its own.
		local mx, mz = middleNow(herd, clock)
		local wide = species.Spread * (0.45 + 0.55 * Chance(seed, index, 61))
		local pace = air.Speed / wide * (if Chance(seed, 0, 62) < 0.5 then -1 else 1)
		local turn = clock * pace + Chance(seed, index, 63) * TAU
		local y = low + (high - low) * (0.5 + 0.5 * sin(clock * 0.05 * (0.7 + 0.6 * Chance(seed, index, 64)) + index * 2.1))
		local vx, vz = -sin(turn) * pace, cos(turn) * pace
		-- The whole ring is level, over the highest ground about its middle.
		y += herd.Land:Over(mx, mz, max(species.Spread, 12))
		return mx + cos(turn) * wide, y, mz + sin(turn) * wide, atan2(-vx, -vz), atan2(air.Speed ^ 2, wide * 9.81) * (if pace > 0 then -1 else 1), air.Speed
	end
	-- One great loop, the leader ahead and the others behind it to both sides.
	local wide = max(species.Roam, 60)
	local pace = air.Speed / wide
	local back, side
	if air.Wedge ~= false then
		local rank = floor(index / 2)
		back, side = rank * species.Length * 2.4, (if index % 2 == 0 then 1 else -1) * rank * species.Length * 2.2
	else
		back = species.Spread * (Chance(seed, index, 65) * 2 - 1)
		side = species.Spread * (Chance(seed, index, 66) * 2 - 1) * 0.6
	end
	back += species.Length * 0.6 * sin(clock * 0.31 + index * 2.7)
	side += species.Length * 0.6 * sin(clock * 0.23 + index * 1.9)
	local turn = clock * pace + Chance(seed, 0, 67) * TAU - back / wide
	local out = wide * (1 + 0.16 * sin(turn * 2 + seed % 7)) + side
	local y = low + (high - low) * (0.5 + 0.35 * sin(turn * 3 + seed % 11) + 0.15 * sin(clock * 0.4 + index))
	local ahead = turn + 0.02
	local then_ = wide * (1 + 0.16 * sin(ahead * 2 + seed % 7)) + side
	local x, z = cos(turn) * out, sin(turn) * out
	local vx, vz = cos(ahead) * then_ - x, sin(ahead) * then_ - z
	y += herd.Land:Over(x, z, LOOP)
	return x, y, z, atan2(-vx, -vz), -atan2(air.Speed ^ 2, wide * 9.81), air.Speed
end

-- What swims goes round its ring, spread out, and up for a breath.
local function afloat(herd: Herd, one: Member, clock: number): (number, number, number, number, number)
	local species, seed, index = herd.Species, herd.Home.Seed, one.Index
	local water = species.Water :: any
	local wide = max(herd.Ring, 0.5)
	local speed = species.Speed[1]
	local pace = speed / wide
	local spread = min(species.Spread, wide * 0.6)
	local back = spread * (Chance(seed, index, 71) * 2 - 1) + species.Length * 0.4 * sin(clock * 0.27 + index * 2.3)
	local side = spread * (Chance(seed, index, 72) * 2 - 1) * 0.6 + species.Length * 0.3 * sin(clock * 0.19 + index * 1.3)
	local turn = clock * pace + Chance(seed, 0, 73) * TAU - back / wide
	local out = max(wide + side, 0.3)
	local deep = water.Depth[1] + (water.Depth[2] - water.Depth[1]) * (0.5 + 0.5 * sin(clock * 0.07 + Chance(seed, index, 74) * TAU))
	if water.Breath ~= nil then
		-- Up, along the surface, and down again.
		local part = (clock / water.Breath + Chance(seed, index, 75)) % 1
		local up = clamp(part * water.Breath / 7, 0, 1) * clamp((24 - part * water.Breath) / 7, 0, 1)
		deep *= 1 - up * up * (3 - 2 * up)
	end
	return cos(turn) * out, -deep, sin(turn) * out, atan2(sin(turn), -cos(turn)), speed
end

-- Runs or walks an animal towards a place, always the way it looks. Returns how far it still has to go.
local function steer(herd: Herd, one: Member, tx: number, tz: number, speed: number, delta: number): number
	local dx, dz = tx - one.X, tz - one.Z
	local far = sqrt(dx * dx + dz * dz)
	local off = near(one.Heading, atan2(-dx, -dz))
	-- A horse needs longer to turn than a hare.
	local most = clamp(3.6 / sqrt(herd.Species.Length), 1.2, 5) * delta
	one.Heading += clamp(off, -most, most)
	-- Slower while it turns, or it would slide sideways.
	local wanted = speed * max(cos(clamp(off, -1.5, 1.5)), 0.12)
	-- What grazes or lies has its head up and its legs under it before it is off.
	local quick = max(herd.Species.Speed[3] * 0.9, 2) * (if one.Gait < Rig.Stands then 0.15 else 1)
	one.Speed += clamp(wanted - one.Speed, -quick * delta, quick * delta)
	local step = one.Speed * delta
	one.X -= sin(one.Heading) * step
	one.Z -= cos(one.Heading) * step
	return far
end

-- A value that goes to another one, no faster than `most`. An animal that was just laid out is there at once, so whoever
-- comes later sees what the others see.
local function ease(one: Member, from: number, to: number, most: number): number
	return if one.Placed then from + clamp(to - from, -most, most) else to
end

-- Moves an animal on by one frame. `ex`, `ey` and `ez` are the eye on the group's plane.
function Herds.Move(herd: Herd, one: Member, clock: number, delta: number, ex: number, ey: number, ez: number)
	local species = herd.Species
	local way = species.Way
	if way == "Circle" or way == "Wing" then
		local x, y, z, heading, bank, speed = aloft(herd, one, clock)
		if one.Placed and delta > 0 then
			one.Pitch += (clamp(atan2(y - one.PY, speed * delta), -0.5, 0.5) - one.Pitch) * min(3 * delta, 1)
		else
			one.Pitch = 0
		end
		one.PX, one.PY, one.PZ, one.Heading, one.Bank, one.Speed = x, y, z, heading, bank * 0.8, speed
		local air = species.Air :: any
		-- What soars beats its wings now and then, what flies on glides now and then.
		local seed = Chance(herd.Home.Seed, one.Index, 68) * 40
		local glides = if way == "Circle" then sin(clock * 0.21 + seed) < 0.86 else sin(clock * 0.5 + seed) > 0.72
		one.Gait = ease(one, one.Gait, if glides then 1 else 0.8, 0.35 * delta)
		one.Turn = (one.Turn + air.Beat * delta) % 1
		one.Placed = true
		return
	elseif way == "Hover" then
		local air = species.Air :: any
		if not one.Placed then
			-- A swarm stays where it is, so its home is asked for once.
			one.AX, one.AZ = place(herd, one.Index, 0)
			one.Placed = true
		end
		local x, z = one.AX, one.AZ
		local y = herd.Land:Top(x, z)
		one.PX, one.PZ = x + sin(clock * 0.11 + one.Index) * 1.2, z + cos(clock * 0.09 + one.Index * 2) * 1.2
		one.PY = y + air.Height[1] + (air.Height[2] - air.Height[1]) * (0.5 + 0.5 * sin(clock * 0.23 + one.Index * 3))
		return
	elseif way == "Swim" then
		local x, y, z, heading, speed = afloat(herd, one, clock)
		local quick = 0
		if species.Shy > 0 then
			-- Out of the eye's way, softly: far from it nothing moves.
			local dx, dy, dz = x - ex + 0.01, y - ey, z - ez
			local far = sqrt(dx * dx + dy * dy + dz * dz)
			local wide = species.Shy * 0.8
			local out = (far ^ 3 + wide ^ 3) ^ (1 / 3) / max(far, 0.01)
			x, z = ex + dx * out, ez + dz * out
			quick = clamp(2 - far / wide, 0, 1)
		end
		if one.Placed and delta > 0 then
			-- It looks where it goes, pushed or not.
			local vx, vy, vz = x - one.PX, y - one.PY, z - one.PZ
			local went = sqrt(vx * vx + vz * vz)
			if went > 0.02 * delta then
				local most = 2.5 * delta
				one.Heading += clamp(near(one.Heading, atan2(-vx, -vz)), -most, most)
				one.Pitch += clamp(clamp(atan2(vy, went), -0.7, 0.7) - one.Pitch, -0.6 * delta, 0.6 * delta)
			end
			speed = max(speed, min(went / delta, species.Speed[3]))
		else
			one.Heading = heading
		end
		one.PX, one.PY, one.PZ, one.Speed = x, y, z, speed
		one.Gait = ease(one, one.Gait, max(Rig.Gait(species.Speed, speed), 0.6 + 0.4 * quick), 0.8 * delta)
		one.Placed = true
		one.Turn = (one.Turn + speed * delta / (Rig.Stride(species.Stride, one.Gait) * one.Size)) % 1
		return
	end

	local lag = if one.Flies then LAG_ALOFT else LAG
	local x, z, heading, part = own(herd, one, if one.Placed and delta > 0 then clock + lag else clock)
	local height, want = 0, Rig.Stands
	-- Whether it is about to take off, and the metres a second it may rise and sink.
	local lifts, rise, sink = false, 8, 6
	if one.Flies and part < 1 then
		-- From one stop to the next through the air, higher the further it is.
		local air = species.Air :: any
		height = min(air.Height[1] + (air.Height[2] - air.Height[1]) * Chance(herd.Home.Seed, one.Index, 87), one.Length * 0.22) * (4 * part * (1 - part)) ^ 0.7
		lifts = part < 0.5 or height > 0.6
	elseif way == "Flock" and (one.Leg + 1 + one.Late) * one.Beat - clock < EARLY then
		lifts = sqrt((one.DX - one.CX) ^ 2 + (one.DZ - one.CZ) ^ 2) > afar(species)
	end
	local dx, dz = one.X - ex, one.Z - ez
	local far = sqrt(dx * dx + dz * dz)
	local shy = one.Shy
	if not one.Placed then
		one.X, one.Z, one.Heading, one.High = x, z, heading, height
		one.Gait = Rig.Stands
		one.Free = false
	elseif shy > 0 and (far < shy or herd.Wake > clock and far < shy * 1.8) then
		if far < shy then
			-- The others look up and run as well, one after another.
			herd.Wake = clock + 2.5
		end
		if clock > one.Runs then
			one.Runs = clock + 1.6 + 1.4 * Chance(herd.Home.Seed, one.Index, 82)
		end
		one.Away = clock + 9 + 8 * Chance(herd.Home.Seed, one.Index, 83)
	end

	if way == "Burrow" then
		-- Down when somebody is near, and now and then by itself.
		local slot = clock / 11 + Chance(herd.Home.Seed, one.Index, 84) * 9
		local down = clock < one.Away or Chance(herd.Home.Seed, one.Index, floor(slot) % 65536 + 1000) < 0.3
		local to = if down then -species.Length * one.Size * 1.3 else 0
		one.High = ease(one, one.High, to, (if to < one.High then 3.5 else 0.7) * species.Length * delta)
		if one.High < to + 0.01 and down then
			one.Heading = Chance(herd.Home.Seed, one.Index, floor(slot) % 65536 + 2000) * TAU
		end
		one.X, one.Z, one.PX, one.PZ = x, z, x, z
		one.PY = herd.Land:At(x, z) + one.High
		local feeds = Chance(herd.Home.Seed, one.Index, floor(slot * 2) % 65536 + 3000) < (species.Feeding or 0.4)
		one.Gait = ease(one, one.Gait, if feeds then Rig.Feeds else Rig.Stands, 0.4 * delta)
		one.Speed = 0
		one.Placed = true
		return
	end

	local before, bz = one.X, one.Z
	local runs = clock < one.Runs and one.Placed
	if runs or one.Free then
		one.Free = true
		local pace = species.Speed[3]
		if runs then
			-- Away from the eye, each on a line a little of its own, and round what it can not climb.
			local turn = atan2(dz, dx) + (Chance(herd.Home.Seed, one.Index, 85) - 0.5) * 0.9
			local tx, tz = one.X + cos(turn) * 9, one.Z + sin(turn) * 9
			for try = 1, 4 do
				if species.Air ~= nil or herd.Land:Fit(tx, tz, herd.Steepest * 1.5, herd.Wade) then
					break
				end
				local aside = turn + (if try % 2 == 0 then 0.9 else -0.9) * math.ceil(try / 2)
				tx, tz = one.X + cos(aside) * 9, one.Z + sin(aside) * 9
				if try == 4 then
					pace = 0
				end
			end
			steer(herd, one, tx, tz, pace, delta)
		elseif clock < one.Away then
			-- It stands off and watches.
			steer(herd, one, one.X - sin(one.Heading), one.Z - cos(one.Heading), 0, delta)
		else
			local left = steer(herd, one, x, z, max(species.Speed[1] * 1.25, min(sqrt((x - one.X) ^ 2 + (z - one.Z) ^ 2) * 0.3, species.Speed[2])), delta)
			if left < species.Length * 0.35 then
				one.Free = false
			end
		end
		if species.Air ~= nil then
			-- A bird takes to the air to get away, and comes down again where it belongs. The last step it walks.
			local air = species.Air :: any
			local left = sqrt((x - one.X) ^ 2 + (z - one.Z) ^ 2)
			height = if runs then air.Height[1] else min(left * 0.35, air.Height[1])
			lifts = runs or clock >= one.Away and height > 0.6
			rise, sink = 3, 2.2
			if one.High > 0 then
				local flies = air.Speed * 0.6
				if not runs and clock >= one.Away then
					flies = min(flies, left * 1.2)
				end
				one.Speed += clamp(flies - one.Speed, 0, 12 * delta)
			end
		end
	else
		local share = 1 - math.exp(-delta / lag)
		one.X += (x - one.X) * share
		one.Z += (z - one.Z) * share
		local went = if delta > 0 then sqrt((one.X - before) ^ 2 + (one.Z - bz) ^ 2) / delta else 0
		one.Speed = went
		local most = (if went > 0.1 then 4 else 1.2) * delta
		one.Heading += clamp(near(one.Heading, heading), -most, most)
	end

	if one.Placed and species.Air ~= nil then
		if one.High <= 0 and not (lifts and one.Gait >= OPEN) then
			height = 0
		end
		-- It pushes off softly.
		one.High += clamp(height - one.High, -sink * delta, min(rise, 1 + 5 * one.High) * delta)
	end
	local flying = one.High > 0

	-- Round the trunks: far from one nothing moves.
	local px, pz = one.X, one.Z
	local trunks = herd.Trunks
	for at = 1, #trunks, 3 do
		local tx, tz, wide = px - trunks[at], pz - trunks[at + 1], trunks[at + 2]
		local square = tx * tx + tz * tz
		if square < wide * wide * 9 and square > 1e-6 then
			local apart = sqrt(square)
			local out = (apart ^ 3 + wide ^ 3) ^ (1 / 3) / apart
			px, pz = trunks[at] + tx * out, trunks[at + 1] + tz * out
		end
	end

	-- What the body does.
	local speed = one.Speed
	if flying or lifts then
		local air = species.Air :: any
		want = if one.High < (if height < one.High then max(1.2 * species.Length, 0.6) else 0.15 * species.Length) then HANGS else Rig.Flaps
		-- Steps until the wings open, and beats from then on.
		local open = flying or one.Gait > 0.62
		one.Turn = (one.Turn + (if open then air.Beat else speed / (Rig.Stride(species.Stride, one.Gait) * one.Size)) * delta) % 1
		-- Up from the ground at once, the wings within an eighth of a second, and then the legs back or down again.
		local quick = if one.Gait >= OPEN then 0.3 elseif open then 0.65 elseif runs or one.Gait >= Rig.Stands then 3 else 1.5
		one.Gait += clamp(want - one.Gait, -0.3 * delta, quick * delta)
	elseif speed > 0.04 then
		want = Rig.Gait(species.Speed, speed / one.Size)
		if species.Air ~= nil then
			-- Faster on foot it takes quicker steps: past a walk its wings would open.
			want = min(want, Rig.Walks)
		end
		if one.Gait < Rig.Stands then
			one.Gait = min(one.Gait + delta, want)
		else
			one.Gait += clamp(want - one.Gait, -1.1 * delta, 1.1 * delta)
		end
		one.Turn = (one.Turn + speed * delta / (Rig.Stride(species.Stride, one.Gait) * one.Size)) % 1
	else
		local slot = floor(clock / 6.5 + one.Rests)
		if slot ~= one.MoodAt then
			one.MoodAt = slot
			one.Mood = if Chance(herd.Home.Seed, one.Index, slot % 1000000 + 4000) < (species.Feeding or 0.7) then Rig.Feeds else Rig.Stands
		end
		local _, _, number = middleNow(herd, clock)
		if number ~= herd.LiesAt then
			herd.LiesAt, herd.Lies = number, lying(herd, number)
		end
		want = if one.Free or clock < herd.Wake then Rig.Stands elseif herd.Lies then Rig.Lies else one.Mood
		one.Gait += clamp(want - one.Gait, -0.32 * delta, 0.32 * delta)
	end
	if not one.Placed then
		one.Gait = want
	end

	-- High up it goes by a wide grid, or each beat of its wings would ask for ground that nobody asked for yet.
	local above, sails = min(one.High / 0.4, 1), clamp((one.High - 1) / 2, 0, 1)
	local y, sx, sz = 0, 0, 0
	if sails < 1 then
		y, sx, sz = herd.Land:Under(one, px, pz)
		if above > 0 then
			y += (herd.Land:Top(px, pz) - y) * above
		end
	end
	if sails > 0 then
		y += (herd.Land:Sail(px, pz) - y) * sails
	end
	y += one.High
	if one.Placed and delta > 0 and above > 0 then
		local climbs = clamp(atan2(y - one.PY, max(speed, 1) * delta), -0.5, 0.6) * above
		one.Pitch += (climbs - one.Pitch) * min(4 * delta, 1)
	else
		one.Pitch = 0
	end
	one.PX, one.PY, one.PZ = px, y, pz
	one.SX, one.SZ = sx * (1 - above), sz * (1 - above)
	one.Placed = true
end

-- The plane of a group is level, with its middle at the ground of its home or on the water there. False where the kind can not live there.
function Herds.New(home: Cells.Home, land: Land.Land): Herd?
	local species = home.Species
	local herd: Herd = {
		Home = home, Species = species, Land = land, Members = {}, Stops = {}, Straight = {}, Trunks = {},
		Steepest = math.tan(math.rad(species.Slope or 22)), Wade = species.Wade or 0,
		Every = (species.Stay or 70) + (if species.Way == "Flock" then 25 else species.Roam * 2 / (species.Speed[1] * 0.8)),
		Ring = species.Roam, Wake = 0, Far = 0, Checked = 0, Shown = 0, Owed = 0, Quick = 0,
		Near = 0, MX = 0, MY = 0, MZ = 0, Wide = 0,
		MidAt = -1, MidX = 0, MidZ = 0, MidStop = 0, Lies = false, LiesAt = math.huge,
		OX = 0, OY = 0, OZ = 0, Cos = 1, Sin = 0,
	}
	if species.Way == "Swim" then
		local water = species.Water :: any
		local least = water.Depth[2] + water.Under
		local here = workspace:GetWaterAt(land.Middle + land.Up * 0.05)
		if here == nil or here.Depth < least then
			return nil
		end
		-- The widest ring on which it is deep enough everywhere.
		while herd.Ring > 1 do
			local deep = true
			for step = 0, 7 do
				local turn = step * TAU / 8
				local place = land.Middle + land.Right * (cos(turn) * herd.Ring) + land.Back * (sin(turn) * herd.Ring)
				local there = workspace:GetWaterAt(place)
				if there == nil or there.Depth < least then
					deep = false
					break
				end
			end
			if deep then
				break
			end
			herd.Ring *= 0.6
		end
	elseif species.Way ~= "Circle" and species.Way ~= "Wing" and not land:Fit(0, 0, herd.Steepest, herd.Wade) then
		return nil
	end
	local variants = species.Variants
	for index = 1, home.Count do
		local variant = 1
		if variants ~= nil then
			-- By turns and not by chance: a group of ten has its one male. Those that are `Alike` throw once for all.
			local part = if species.Alike then Chance(home.Seed, 0, 94) else (index - 0.5) / home.Count
			while variant < #variants and part > variants[variant].Share do
				part -= variants[variant].Share
				variant += 1
			end
		end
		local size = species.Size[1] + (species.Size[2] - species.Size[1]) * Chance(home.Seed, index, 91)
		herd.Members[index] = {
			Index = index, Slot = -1, Variant = variant,
			Size = size * (if variants ~= nil then variants[variant].Size or 1 else 1),
			Tint = 0.8 + 0.2 * Chance(home.Seed, index, 92),
			X = 0, Z = 0, Heading = 0, Speed = 0, Gait = 0.4, Turn = Chance(home.Seed, index, 93), Pitch = 0, Bank = 0,
			Leg = 0, AX = 0, AZ = 0, BX = 0, BZ = 0, CX = 0, CZ = 0, DX = 0, DZ = 0,
			Length = 0, Starts = 0, Lasts = 0, Flies = false, UX = 0, UZ = -1, WX = 0, WZ = -1, Ends = 0,
			Beat = beat(herd, index), Late = late(herd, index), Shy = species.Shy * (0.75 + 0.5 * Chance(home.Seed, index, 81)),
			Rests = Chance(home.Seed, index, 86) * 5, Mood = Rig.Stands, MoodAt = math.huge,
			KX = math.huge, KZ = 0, KA = 0, KB = 0, KC = 0, KD = 0,
			Free = false, Runs = 0, Away = 0, High = 0, Placed = false,
			PX = 0, PY = 0, PZ = 0, SX = 0, SZ = 0, Level = 0, Off = 0, Wants = 0, Asked = 0, AskedX = 0, AskedZ = 0,
		}
	end
	return herd
end

-- Where the middle of the group is, on its plane.
function Herds.Middle(herd: Herd, clock: number): (number, number)
	local x, z = middle(herd, clock)
	return x, z
end

-- Asks which trunks stand about the group. Plants stand only near the eye, so it is asked now and then.
function Herds.Shun(herd: Herd, plants: Instance?, clock: number)
	local species, land = herd.Species, herd.Land
	local x, z = middle(herd, clock)
	local found: { number } = {}
	local list = game:GetService("VegetationService")
		:GetPlantsNear(land.Middle + land.Right * x + land.Back * z, min(species.Spread + 25, 60), plants, { Ground = false, Standing = true, MaxPlants = 300 })
	for _, plant in list do
		if plant.Height > 3 and #found < 240 then
			local off = plant.Position - land.Middle
			table.insert(found, off:Dot(land.Right))
			table.insert(found, off:Dot(land.Back))
			table.insert(found, 0.25 + plant.Height * 0.02 + species.Length * 0.5)
		end
	end
	herd.Trunks = found
end

return Herds
