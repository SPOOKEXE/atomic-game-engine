--!native
--!strict
--!optimize 2
-- The ground under a group: heights on a grid that is asked for bit by bit and kept while the group is there. A probe of
-- the ground costs some 15 us, so animals that walk over the same grass share it.

local Land = {}

export type Land = {
	-- Of the ground at a place of the group's own plane, metres over that plane, and how it rises along x and z.
	At: (self: Land, x: number, z: number) -> (number, number, number),
	-- Whether a kind may stand there: not too steep, and dry.
	Fit: (self: Land, x: number, z: number, steepest: number) -> boolean,
	Heights: { [number]: number },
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

local function Fit(self: any, x: number, z: number, steepest: number): boolean
	local y, dx, dz = At(self, x, z)
	if dx * dx + dz * dz > steepest * steepest then
		return false
	end
	return workspace:GetWaterAt(self.Middle + self.Right * x + self.Back * z + self.Up * (y + 0.05)) == nil
end

-- `step` is metres from one probe to the next: 1.5 for an antelope, less for what is small.
function Land.New(ground: Terrain, middle: Vector3, right: Vector3, up: Vector3, back: Vector3, step: number): Land
	return {
		At = At, Fit = Fit, Heights = {}, Step = step, Ground = ground, Last = 0,
		Middle = middle, Right = right, Up = up, Back = back,
	} :: any
end

return Land
