--!native
--!strict
--!optimize 2
-- The ground under a group: heights on a grid that is asked for bit by bit and kept while the group is there. A probe of
-- the ground costs some 15 us, so animals that walk over the same grass share it.

local Land = {}

export type Square = { KX: number, KZ: number, KA: number, KB: number, KC: number, KD: number }

export type Land = {
	-- Of the ground at a place of the group's own plane, metres over that plane, and how it rises along x and z.
	At: (self: Land, x: number, z: number) -> (number, number, number),
	-- The same for an animal, which keeps the square of the grid it stands on.
	Under: (self: Land, one: Square, x: number, z: number) -> (number, number, number),
	-- The same height, or that of the water's surface where there is water: what flies counts from it.
	Top: (self: Land, x: number, z: number) -> number,
	-- The highest ground or water about a place, `wide` metres to each side at least, without a step from one place to
	-- the next: what flies past there counts from it and clears the hills.
	Over: (self: Land, x: number, z: number, wide: number) -> number,
	-- The same as `Top` on a grid of 8 m, for what flies high from stop to stop.
	Sail: (self: Land, x: number, z: number) -> number,
	-- Whether a kind may stand there: not too steep, in no more water than it wades through, and with `Shore` no higher
	-- over the water than that and with water within some 40 m.
	Fit: (self: Land, x: number, z: number, steepest: number, wade: number) -> boolean,
	-- How far along a line it can walk before that ends, in metres. Coarse, for it asks one place in six metres.
	Along: (self: Land, x: number, z: number, toX: number, toZ: number, steepest: number, wade: number) -> number,
	-- Whether there is water within some 40 m, and whether there is dry land.
	Edge: (self: Land, x: number, z: number) -> (boolean, boolean),
	-- For a kind of the shore: the most and the least metres over the water it may live at, and how high that water
	-- stands on the plane.
	Shore: number?,
	Bank: number?,
	Level: number,
	Heights: { [number]: number },
	Depths: { [number]: number },
	Wet: { [number]: boolean },
	Edges: { [number]: number },
	Crests: { [number]: number },
	Highest: { [number]: number },
	Step: number,
	-- Where the plane is now: its middle and its three axes.
	Middle: Vector3,
	Right: Vector3,
	Up: Vector3,
	Back: Vector3,
	Ground: Terrain,
	Last: number,
}

-- Probes since the last frame, so whoever steps the herds can hold back.
Land.Probes = 0

local floor = math.floor

local function probe(self: any, x: number, z: number): number
	local flat = self.Middle + self.Right * x + self.Back * z
	local up = self.Up
	local y = self.Last
	-- The distance to a slope is less than the height over it, so it takes a few steps down.
	for _ = 1, 8 do
		Land.Probes += 1
		local far = self.Ground:GetDistance(flat + up * y) :: number?
		if far == nil then
			break
		end
		y -= far
		if math.abs(far) < 0.02 then
			self.Last = y
			return y
		end
	end
	Land.Probes += 6
	local hit = self.Ground:FindGround(flat + up * (self.Last + 150), up * -400)
	if hit ~= nil then
		y = (hit - flat):Dot(up)
		self.Last = y
	end
	return y
end

local function node(self: any, ix: number, iz: number): number
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Heights[key]
	if known == nil then
		known = probe(self, ix * self.Step, iz * self.Step)
		self.Heights[key] = known
	end
	return known
end

local function At(self: any, x: number, z: number): (number, number, number)
	local step = self.Step
	local ix, iz = floor(x / step), floor(z / step)
	local fx, fz = x / step - ix, z / step - iz
	local a, b = node(self, ix, iz), node(self, ix + 1, iz)
	local c, d = node(self, ix, iz + 1), node(self, ix + 1, iz + 1)
	local near, far = a + (b - a) * fx, c + (d - c) * fx
	return near + (far - near) * fz, ((b - a) * (1 - fz) + (d - c) * fz) / step, (far - near) / step
end

local function Under(self: any, one: Square, x: number, z: number): (number, number, number)
	local step = self.Step
	local ix, iz = floor(x / step), floor(z / step)
	if ix ~= one.KX or iz ~= one.KZ then
		one.KX, one.KZ = ix, iz
		one.KA, one.KB = node(self, ix, iz), node(self, ix + 1, iz)
		one.KC, one.KD = node(self, ix, iz + 1), node(self, ix + 1, iz + 1)
	end
	local a, b, c, d = one.KA, one.KB, one.KC, one.KD
	local fx, fz = x / step - ix, z / step - iz
	local near, far = a + (b - a) * fx, c + (d - c) * fx
	return near + (far - near) * fz, ((b - a) * (1 - fz) + (d - c) * fz) / step, (far - near) / step
end

-- The water over a node of the grid.
local function depth(self: any, ix: number, iz: number): number
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Depths[key]
	if known == nil then
		local step = self.Step
		local water = workspace:GetWaterAt(self.Middle + self.Right * (ix * step) + self.Back * (iz * step) + self.Up * (node(self, ix, iz) + 0.05))
		known = if water ~= nil then water.Depth else 0
		self.Depths[key] = known
	end
	return known
end

local function Top(self: any, x: number, z: number): number
	local step = self.Step
	local ix, iz = floor(x / step), floor(z / step)
	local fx, fz = x / step - ix, z / step - iz
	local near = depth(self, ix, iz) * (1 - fx) + depth(self, ix + 1, iz) * fx
	local far = depth(self, ix, iz + 1) * (1 - fx) + depth(self, ix + 1, iz + 1) * fx
	local y = At(self, x, z)
	return y + near + (far - near) * fz
end

-- The ground or the water at a node of the wide grid.
local function crest(self: any, ix: number, iz: number, wide: number): number
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Crests[key]
	if known == nil then
		local x, z = ix * wide, iz * wide
		local y = probe(self, x, z)
		local water = workspace:GetWaterAt(self.Middle + self.Right * x + self.Back * z + self.Up * (y + 0.05))
		known = y + (if water ~= nil then water.Depth else 0)
		self.Crests[key] = known
	end
	return known
end

local function highest(self: any, ix: number, iz: number, wide: number): number
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Highest[key]
	if known == nil then
		known = -math.huge
		for i = ix - 1, ix + 1 do
			for j = iz - 1, iz + 1 do
				known = math.max(known, crest(self, i, j, wide))
			end
		end
		self.Highest[key] = known
	end
	return known
end

local function Over(self: any, x: number, z: number, wide: number): number
	local ix, iz = floor(x / wide), floor(z / wide)
	local fx, fz = x / wide - ix, z / wide - iz
	fx, fz = fx * fx * (3 - 2 * fx), fz * fz * (3 - 2 * fz)
	local near = highest(self, ix, iz, wide) * (1 - fx) + highest(self, ix + 1, iz, wide) * fx
	local far = highest(self, ix, iz + 1, wide) * (1 - fx) + highest(self, ix + 1, iz + 1, wide) * fx
	return near + (far - near) * fz
end

-- Metres from one probe to the next for what flies from stop to stop.
local SAIL = 8

-- The ground or the water under what flies over it, without its small bumps.
local function Sail(self: any, x: number, z: number): number
	local ix, iz = floor(x / SAIL), floor(z / SAIL)
	local fx, fz = x / SAIL - ix, z / SAIL - iz
	local near = crest(self, ix, iz, SAIL) * (1 - fx) + crest(self, ix + 1, iz, SAIL) * fx
	local far = crest(self, ix, iz + 1, SAIL) * (1 - fx) + crest(self, ix + 1, iz + 1, SAIL) * fx
	return near + (far - near) * fz
end

-- Metres between two places that are asked for water, and how many of those lie within the 40 m of a shore, or within
-- the 55 m for what lives behind its edge.
local ASKED, ASKS, ASKS_BANK = 14, 3, 4

local function wet(self: any, ix: number, iz: number): boolean
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Wet[key]
	if known == nil then
		known = workspace:GetWaterAt(self.Middle + self.Right * (ix * ASKED) + self.Back * (iz * ASKED) + self.Up * 300) ~= nil
		self.Wet[key] = known
	end
	return known
end

local function Edge(self: any, x: number, z: number): (boolean, boolean)
	local ix, iz = floor(x / ASKED + 0.5), floor(z / ASKED + 0.5)
	local key = (ix + 2048) * 4096 + iz + 2048
	local known = self.Edges[key]
	if known == nil then
		local water, land = 0, 0
		local asks = if self.Bank ~= nil then ASKS_BANK else ASKS
		for i = -asks, asks do
			for j = -asks, asks do
				if i * i + j * j > asks * asks then
					continue
				elseif wet(self, ix + i, iz + j) then
					water = 1
				else
					land = 2
				end
			end
		end
		known = water + land
		self.Edges[key] = known
	end
	return known % 2 == 1, known >= 2
end

local function dry(self: any, x: number, y: number, z: number, wade: number): boolean
	local water = workspace:GetWaterAt(self.Middle + self.Right * x + self.Back * z + self.Up * (y + 0.05))
	return water == nil or water.Depth <= wade
end

local function Fit(self: any, x: number, z: number, steepest: number, wade: number): boolean
	local y, dx, dz = At(self, x, z)
	if dx * dx + dz * dz > steepest * steepest then
		return false
	end
	local water = workspace:GetWaterAt(self.Middle + self.Right * x + self.Back * z + self.Up * (y + 0.05))
	if water ~= nil then
		return water.Depth <= wade and self.Bank == nil
	end
	local high = y - self.Level
	return self.Shore == nil or high <= self.Shore and high >= (self.Bank or 0) and (Edge(self, x, z))
end

local function Along(self: any, x: number, z: number, toX: number, toZ: number, steepest: number, wade: number): number
	local dx, dz = toX - x, toZ - z
	local far = math.sqrt(dx * dx + dz * dz)
	local parts = math.ceil(far / 6)
	local step = self.Step
	local before = node(self, floor(x / step + 0.5), floor(z / step + 0.5))
	for part = 1, parts do
		local ix, iz = floor((x + dx * part / parts) / step + 0.5), floor((z + dz * part / parts) / step + 0.5)
		local y = node(self, ix, iz)
		if math.abs(y - before) > steepest * far / parts or not dry(self, ix * step, y, iz * step, wade) then
			return far * (part - 1) / parts
		end
		before = y
	end
	return far
end

-- `step` is metres from one probe to the next: 1.5 for an antelope, less for what is small.
function Land.New(ground: Terrain, middle: Vector3, right: Vector3, up: Vector3, back: Vector3, step: number): Land
	return {
		At = At, Under = Under, Top = Top, Over = Over, Sail = Sail, Fit = Fit, Along = Along, Edge = Edge, Level = 0,
		Heights = {}, Depths = {}, Wet = {}, Edges = {}, Crests = {}, Highest = {}, Step = step, Ground = ground, Last = 0,
		Middle = middle, Right = right, Up = up, Back = back,
	} :: any
end

return Land
