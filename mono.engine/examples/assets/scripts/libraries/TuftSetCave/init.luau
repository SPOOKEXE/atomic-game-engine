--!strict
-- The cave: shot 9 out of its mouth into the sun, and shot 16 deep inside, from rock to rock between glowing
-- mushrooms, then a cut within the shot to Tuft from the front, with the waterfall that closes the way out.
--
-- The cut is a shot of its own, number 16.5: the film sorts shots by number and cuts between them.
--
-- Three places stand side by side, and each has its own `Air`:
--   DEEP   slabs over black water, a shaft of light from a hole in the roof
--   FRONT  a tunnel that ends in the waterfall
--   MOUTH  the way out, against the sun

local Actor = require(script.Parent.TuftShow.Actor)
local Director = require(script.Parent.TuftShow.Director)
local Types = require(script.Parent.TuftShow.Types)
local Nature = require(script.Parent.TuftNature)
local Shapes = require(script.Parent.TuftNature.Shapes)

local Air = require(script.Air)
local Evening = require(script.Evening)
local Firs = require(script.Firs)
local Glowcaps = require(script.Glowcaps)
local Murk = require(script.Murk)
local Rockwork = require(script.Rockwork)

local Chance = Shapes.Chance

local FRONT = Vector3.new(80, 0, 0)
local MOUTH = Vector3.new(-80, 0, 0)

local CYAN = Vector3.new(0.05, 0.62, 0.78)

local origin = CFrame.identity
local airs: { [number]: Murk.Air } = {}

-- ---- Where Tuft goes. The places are filled in when the rock stands, for only then are its heights known. -----------

local run, ready, leap, cross, gather, spring = {}, {}, {}, {}, {}, {}
local towards: { CFrame } = {}
-- Out of the mouth: the run, the stop before the sun, and the hop into it.
local out: { CFrame }, dazzled: { CFrame }, crouch: { CFrame }, hop: { CFrame } = {}, {}, {}, {}
-- Where the evening sun stands before the mouth: it comes out from behind the rock at the right as the camera walks in.
local EVENING_SUN = MOUTH + Vector3.new(0.307, 0.122, -0.944) * 200

local shots: { Types.Shot } = {
	{
		Id = 9, Seconds = 3, Look = "CaveOut", Follow = 0.75, Wear = { "Backpack" }, Handheld = 1,
		Keys = {
			{ At = 0, Eye = MOUTH + Vector3.new(-0.5, 1.3, 3.8), Aim = MOUTH + Vector3.new(0.35, 1.75, -6.5), Fov = 48, Focus = 4.3 },
			{ At = 1, Eye = MOUTH + Vector3.new(-0.1, 1.45, 2.7), Aim = MOUTH + Vector3.new(0.6, 1.3, -6.5), Fov = 42, Focus = 4.6 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = 1.5, Path = out, EaseOut = 0.45 },
			-- The gaze goes past the sun to the right, or the head would hide the paw from the camera behind.
			{ At = 1.5, Clip = "ShadeEyes", Seconds = 0.85, Path = dazzled, LookAt = MOUTH + Vector3.new(18.5, 5, -28.5) },
			-- The clip crouches for 0.2 s before the feet leave: that is a cue of its own, on the stone.
			{ At = 2.35, Clip = "Jump", Seconds = 0.2, Speed = 1, Path = crouch },
			{ At = 2.55, Clip = "Jump", Seconds = 0.45, Speed = 1, Path = hop },
		},
	},
	{
		Id = 16, Seconds = 3, Look = "CaveDeep", Follow = 0.8, Wear = { "Backpack" }, Handheld = 0.8,
		Keys = {
			{ At = 0, Eye = Vector3.new(1.5, 3.5, 5.3), Aim = Vector3.new(1, 2.75, -2), Fov = 50, Focus = 4.6 },
			{ At = 0.55, Eye = Vector3.new(0.3, 3.7, 5.2), Aim = Vector3.new(1.3, 2.75, -2), Fov = 50, Focus = 4.7 },
			{ At = 1, Eye = Vector3.new(-1, 3.5, 5), Aim = Vector3.new(1.3, 2.9, -2), Fov = 49, Focus = 4.8 },
		},
		Cues = {
			-- The clip crouches for 0.2 s before the feet leave: that is a cue of its own, on the stone.
			{ At = 0, Clip = "Run", Seconds = 0.85, Path = run },
			{ At = 0.85, Clip = "Jump", Seconds = 0.2, Speed = 1, Path = ready },
			{ At = 1.05, Clip = "Jump", Seconds = 0.62, Speed = 1, Path = leap },
			{ At = 1.67, Clip = "Run", Seconds = 0.48, Path = cross },
			{ At = 2.15, Clip = "Jump", Seconds = 0.2, Speed = 1, Path = gather },
			{ At = 2.35, Clip = "Jump", Seconds = 0.65, Speed = 1, Path = spring },
		},
	},
	{
		Id = 16.5, Seconds = 2, Look = "CaveFront", Wear = { "Backpack" }, Handheld = 0.9,
		Keys = {
			{ At = 0, Eye = FRONT + Vector3.new(0.4, 1.05, 3.1), Aim = FRONT + Vector3.new(0.1, 1.4, -6), Fov = 43, Focus = 7.4 },
			{ At = 1, Eye = FRONT + Vector3.new(0.15, 0.95, 3.7), Aim = FRONT + Vector3.new(0, 1.15, -6), Fov = 41, Focus = 3.2 },
		},
		Cues = {
			{ At = 0, Clip = "Run", Seconds = 2, Path = towards, Face = "Joy", FaceAmount = 0.9, LookAt = "Camera" },
		},
	},
}

-- ---- Building --------------------------------------------------------------------------------------------------

local function wet(change: { [string]: any }?): Material
	local look: { [string]: any } = { Wet = 0.4, Moss = 0.1, Patches = 0.8, Relief = 1.3 }
	for key, value in change or {} do
		look[key] = value
	end
	return Nature.Material("CaveRock", look)
end

-- Broken blocks that stick out of a shell's walls, `low` to `high` metres large, from `near` to `far` along Z. They give
-- the wall the edges its own mesh is too coarse for.
local function stud(shell: Rockwork.Shell, seed: number, count: number, near: number, far: number, tall: number, low: number, high: number, at: CFrame, parent: Instance, material: Material): { MeshPart }
	local parts = {}
	for index = 1, count do
		local side = if index % 2 == 0 then 1 else -1
		local z = near + (far - near) * (index - Chance(seed, index, 1)) / count
		local place = shell.Wall(side, tall * Chance(seed, index, 2) ^ 1.3, z)
		local size = low + (high - low) * Chance(seed, index, 3) ^ 1.6
		local block = Nature.Rock("Cave", seed + index, size, at * CFrame.new(place), parent)
		block.Size = Vector3.new(size, size * (0.7 + 0.9 * Chance(seed, index, 4)), size)
		block.CFrame = at * CFrame.new(place + Vector3.new(side * size * 0.12, 0, 0))
			* CFrame.Angles((Chance(seed, index, 5) - 0.5) * 0.7, Chance(seed, index, 6) * 6.28, (Chance(seed, index, 7) - 0.5) * 0.7)
		block.MaterialInstance = material
		parts[index] = block
	end
	return parts
end

-- Clusters at places on a slab or the ground, and where their light comes from.
type Seat = { At: Vector3, Size: number, Tilt: CFrame? }
local function plantGlow(seats: { Seat }, seed: number, parent: Instance): { Vector3 }
	local lights = {}
	for index, seat in seats do
		local frame = CFrame.new(seat.At) * (seat.Tilt or CFrame.identity)
		Glowcaps.Cluster(seed + index, origin * frame, seat.Size, parent)
		lights[index] = frame:PointToWorldSpace(Vector3.new(0, 0.2 * seat.Size, 0))
	end
	return lights
end

local function buildDeep(parent: Instance)
	local shell = Rockwork.Shell("DeepShell", 3, {
		{ At = Vector3.new(0, -1, 12), Half = 7, High = 12 },
		{ At = Vector3.new(0.5, -1, 2), Half = 7.5, High = 13 },
		{ At = Vector3.new(1.5, -1, -8), Half = 8, High = 12 },
		{ At = Vector3.new(2.5, -1, -17), Half = 9.5, High = 15 },
		{ At = Vector3.new(3.5, -1, -26), Half = 9, High = 15 },
		{ At = Vector3.new(4, -1, -33), Half = 5, High = 8 },
		{ At = Vector3.new(4, -1, -35), Half = 0.2, High = 0.4 },
	}, 124, 1.5, origin, parent, wet({ Metres = 3 }))
	shell.Part.CastShadow = false

	for _, block in stud(shell, 100, 44, 3, -30, 11, 1.2, 4, origin, parent, wet({ Metres = 3 })) do
		block.CastShadow = false
	end

	local slabRock = wet({ Moss = 0.06, Wet = 0.5, Metres = 1.8, Relief = 1.3, Patches = 0.7 })
	local function slab(name: string, seed: number, at: Vector3, wide: number, deep: number): Rockwork.Slab
		return Rockwork.Slab(name, seed, at, wide, deep, 3.4, origin, parent, slabRock)
	end
	local first = slab("SlabFirst", 1, Vector3.new(0, 2, 0), 3.5, 3.3)
	local second = slab("SlabSecond", 2, Vector3.new(3, 2.1, -6.6), 2.3, 1.9)
	local third = slab("SlabThird", 3, Vector3.new(1.2, 2, -12.4), 3, 2.4)
	slab("SlabNear", 4, Vector3.new(4.4, 1.6, 4.4), 2.6, 1.9)
	slab("SlabLeft", 5, Vector3.new(-5.2, 1.5, -9), 2.4, 3)
	local lit = slab("SlabLit", 6, Vector3.new(4.6, 1.9, -21), 5.5, 3.4)
	slab("SlabRight", 7, Vector3.new(8.4, 2.5, -9.5), 2.4, 3.4)

	-- Tall blocks that stand out from the walls, one behind the other.
	for index, one in {
		{ Vector3.new(-6.4, -1, -3.5), 3.4, 15 }, { Vector3.new(8, -1, -1.5), 3, 15 }, { Vector3.new(-7, -1, -14), 4, 16 },
		{ Vector3.new(9.3, -1, -14.5), 3.6, 16 }, { Vector3.new(-5.4, -1, -23), 4, 17 }, { Vector3.new(11, -1, -24), 4, 17 },
	} do
		local at, across, tall = one[1] :: Vector3, one[2] :: number, one[3] :: number
		local block = Nature.Rock("Cave", index * 3 + 1, 1, origin * CFrame.new(at), parent)
		block.Size = Vector3.new(across, tall, across)
		block.CFrame = origin * CFrame.new(at + Vector3.yAxis * tall * 0.4) * CFrame.Angles(0, index * 1.1, 0)
		block.MaterialInstance = wet({ Metres = 3 })
		block.CastShadow = false
	end

	-- The shaft stands in a hall of its own, behind an arch of rock: a dark edge before the lit air, where the wall was
	-- one flat blue. What it falls on is broken stone, which has faces to catch it.
	Rockwork.Gate("DeepArch", 23, Vector3.new(4.7, -1, -16.6), 3.7, 9.2, 3, origin, parent, wet({ Metres = 3 })).CastShadow = false
	for index, one in {
		{ 3.3, -20.2, 0.9 }, { 4.7, -19.4, 0.55 }, { 5.5, -20.9, 1.25 }, { 4.2, -21.6, 1.5 }, { 6.6, -20, 0.8 }, { 2.4, -21.2, 0.7 }, { 5.1, -20, 0.4 },
	} do
		local x, z, size = one[1], one[2], one[3]
		local block = Nature.Rock("Cave", index * 5 + 160, size, origin * CFrame.new(x, lit.Top(x, z) + size * 0.12, z), parent)
		block.MaterialInstance = slabRock
	end
	-- Broken rock leans on the arch, or its wall is a smooth sheet.
	for index = 1, 26 do
		local round = math.pi * (1.06 - 1.12 * (index - 0.5) / 26)
		local away = 0.5 + 4.2 * Chance(index, 1, 31)
		local size = 1 + 0.45 * away * (0.5 + 0.8 * Chance(index, 2, 31))
		local at = Vector3.new(4.7 + math.cos(round) * (3.7 + away + size * 0.35), -1 + math.sin(round) * (9.2 + away * 0.6 + size * 0.3), -15.9 + 0.25 * away)
		local block = Nature.Rock("Cave", index + 220, size, origin * CFrame.new(at), parent)
		block.Size = Vector3.new(size, size * (1 + 1.1 * Chance(index, 3, 31)), size)
		block.CFrame = origin * CFrame.new(at) * CFrame.Angles(0.5 * (Chance(index, 4, 31) - 0.5), index * 2.1, 0.5 * (Chance(index, 5, 31) - 0.5))
		block.MaterialInstance = wet({ Metres = 3 })
		block.CastShadow = false
	end
	-- And broken rock stands into the opening on both sides, or its sides are straight upright lines.
	for side = -1, 1, 2 do
		for index = 1, 8 do
			local key = index + 20 * (side + 1)
			local size = 1.1 + 1.1 * Chance(key, 1, 33)
			local at = Vector3.new(4.7 + side * (3.75 - 0.35 * Chance(key, 2, 33)), -0.6 + 0.95 * index, -16.6 - 0.8 * Chance(key, 3, 33))
			local block = Nature.Rock("Cave", key + 260, size, origin * CFrame.new(at), parent)
			block.Size = Vector3.new(size, size * (0.7 + 0.8 * Chance(key, 4, 33)), size)
			block.CFrame = origin * CFrame.new(at) * CFrame.Angles(0.7 * (Chance(key, 5, 33) - 0.5), key * 1.9, 0.7 * (Chance(key, 6, 33) - 0.5))
			block.MaterialInstance = wet({ Metres = 3 })
			block.CastShadow = false
		end
	end
	-- Pillars and hanging rock between the eye and the far wall, each further off than the last.
	for index, one in {
		{ Vector3.new(-3.6, -1, -18.5), 2.2, 15 }, { Vector3.new(-1.2, -1, -27), 2.8, 17 }, { Vector3.new(9.6, -1, -19.5), 2.4, 16 },
		{ Vector3.new(0.4, 9.6, -13.5), 2.6, 5 }, { Vector3.new(7.6, 9.4, -11.5), 2.4, 5.5 },
	} do
		local at, across, tall = one[1] :: Vector3, one[2] :: number, one[3] :: number
		local block = Nature.Rock("Cave", index * 7 + 180, 1, origin * CFrame.new(at), parent)
		block.Size = Vector3.new(across, tall, across * 1.2)
		block.CFrame = origin * CFrame.new(at + Vector3.yAxis * tall * 0.4) * CFrame.Angles(0, index * 1.7, 0)
		block.MaterialInstance = wet({ Metres = 3 })
		block.CastShadow = false
	end

	local water = Instance.new("Part")
	water.Name = "BlackWater"
	water.Anchored = true
	water.CanCollide = false
	water.Size = Vector3.new(40, 0.1, 60)
	water.CFrame = origin * CFrame.new(2, -0.35, -10)
	water.MaterialInstance = Nature.Material("CaveRock", { Tint = Color3.new(0.12, 0.16, 0.2), Wet = 1, Relief = 0.1 })
	water.Parent = parent

	-- Along the slabs, hop by hop.
	local function on(slab_: Rockwork.Slab, x: number, z: number): CFrame
		return CFrame.new(x, slab_.Top(x, z) + 0.01, z)
	end
	local function fill(path: { CFrame }, places: { CFrame })
		for index, place in places do
			path[index] = place
		end
	end
	local function arc(from: CFrame, to: CFrame, high: number): { CFrame }
		local places = {}
		for step = 0, 6 do
			local t = step / 6
			places[step + 1] = CFrame.new(from.Position:Lerp(to.Position, t) + Vector3.yAxis * high * 4 * t * (1 - t))
		end
		return places
	end
	fill(run, { on(first, 0.1, 1.1), on(first, 0.35, 0), on(first, 0.95, -1.3), on(first, 1.37, -2.05) })
	fill(ready, { run[4], on(first, 1.5, -2.3) })
	fill(leap, arc(ready[2], on(second, 2.7, -5.4), 0.75))
	fill(cross, { leap[7], on(second, 2.85, -6.4), on(second, 2.63, -7.43) })
	fill(gather, { cross[3], on(second, 2.55, -7.7) })
	fill(spring, arc(gather[2], on(third, 1.75, -10.9), 0.8))

	-- Mushrooms: on the slabs' edges, and in rows on the walls.
	local seats: { Seat } = {}
	local function seat(slab_: Rockwork.Slab, x: number, z: number, size: number)
		table.insert(seats, { At = Vector3.new(x, slab_.Top(x, z), z), Size = size })
	end
	seat(first, 2.5, 0.9, 1.1)
	seat(first, -2.3, -1.3, 0.9)
	seat(first, -1.2, -2.5, 0.8)
	seat(first, 2.2, -1.5, 0.7)
	seat(second, 4.6, -6.3, 1.2)
	seat(second, 1.4, -7.3, 0.8)
	seat(third, 3.4, -12, 1)
	seat(third, -0.9, -11.6, 1.1)
	seat(lit, 1.3, -20, 1.2)
	seat(lit, 8, -19.2, 1.3)
	for index, one in {
		Vector3.new(-1, 3.2, -4), Vector3.new(-1, 3.9, -6), Vector3.new(-1, 2.9, -9.5), Vector3.new(-1, 4.6, -11.5), Vector3.new(-1, 3.2, -16),
		Vector3.new(-1, 5.3, -18), Vector3.new(1, 3.6, -5), Vector3.new(1, 4.2, -11), Vector3.new(1, 3.4, -15.5), Vector3.new(1, 5.4, -18.5),
	} do
		local place, normal = shell.Wall(one.X, one.Y, one.Z)
		normal = if normal.X * one.X > 0 then -normal else normal
		-- They grow out from the wall and up.
		local up = (normal * 0.45 + Vector3.yAxis).Unit
		local right = up:Cross(Vector3.zAxis).Unit
		table.insert(seats, { At = place - normal * 0.03, Size = 1.4 + 0.6 * Chance(index, 1, 4), Tilt = CFrame.fromMatrix(Vector3.zero, right, up, right:Cross(up)) })
	end
	local glows = plantGlow(seats, 1, parent)

	local roots = {}
	for index = 1, 26 do
		local round, away = index * 2.4, 0.6 + 2.2 * Chance(index, 2, 4)
		roots[index] = {
			From = Vector3.new(6 + math.cos(round) * away, 14 - away * 0.3, -19.5 + math.sin(round) * away * 0.7),
			Long = 1.5 + 4.5 * Chance(index, 3, 4) ^ 2, Thick = 0.03 + 0.05 * Chance(index, 4, 4),
		}
	end
	-- More of them over the edge of the arch, longest at its corners.
	for index = 1, 22 do
		local across = 2 * Chance(index, 1, 34) - 1
		table.insert(roots, {
			From = Vector3.new(4.7 + 3.9 * across, 8.7 - 1.3 * across ^ 4, -16.2 - 0.7 * Chance(index, 2, 34)),
			Long = 0.7 + 1.1 * Chance(index, 3, 34) + 2.6 * across ^ 4, Thick = 0.025 + 0.04 * Chance(index, 4, 34),
		})
	end
	Rockwork.Roots("DeepRoots", 4, roots, origin, parent)

	airs[16] = Air.new("Cave", {
		Name = "CaveDeep",
		Low = Vector3.new(0.026, 0.092, 0.135), High = Vector3.new(0.021, 0.072, 0.112),
		MistAt = 0.35, MistHigh = 0.42, Mist = Vector3.new(0.06, 0.155, 0.19),
		ShaftFrom = Vector3.new(6.4, 17, -19.4), ShaftTo = Vector3.new(4.4, 1.9, -20.8), ShaftWide = 2.4, Shaft = Vector3.new(0.45, 0.85, 1), Beams = true, Pool = 1.5,
		Mouth = Vector3.new(5.4, 6, -20), MouthWide = 1.5, MouthLight = Vector3.new(0.1, 0.22, 0.32), MouthHaze = 0.7, Ends = -23.5, MouthShine = 0, Glint = 0.3, Rim = 0,
		Glows = glows, Glow = CYAN, Open = false,
	})
end

local function buildFront(parent: Instance)
	local here = CFrame.new(FRONT)
	-- A hump down the middle, a pool on one side.
	local function height(x: number, z: number): number
		return 0.26 * math.exp(-((x - 0.2) / 2.4) ^ 2) - 0.12 + 0.22 * math.noise(x * 0.4, 6.5, z * 0.4) + 0.12 * math.noise(x * 1.3, 2.5, z * 1.3)
			+ 0.05 * math.max(math.abs(x) - 3, 0) ^ 2 - 0.4 * math.exp(-((x - 2.8) ^ 2 + (z + 8) ^ 2) / 7)
	end
	local ground = Nature.Ground({
		Name = "FrontFloor", Size = Vector2.new(16, 28), Height = height, Cell = 0.2,
		Paint = { "Moss", "Cave", "Stones", "Cave" }, Relief = 1.0, Wet = 0.42,
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			local moss = math.clamp((math.noise(x * 0.5, 3.5, z * 0.5) + 0.4 * math.noise(x * 1.7, 5.5, z * 1.7) - 0.12) * 5, 0, 1) * (1 - slope)
			return moss, 1 - moss, 0
		end,
	} :: any, origin * here * CFrame.new(0, 0, -8), parent)
	local function floor(x: number, z: number): Vector3
		return FRONT + Vector3.new(x, (ground.At(x, z + 8)), z)
	end
	local shell = Rockwork.Shell("FrontShell", 12, {
		{ At = Vector3.new(0, -0.6, 7), Half = 6.8, High = 7.6 },
		{ At = Vector3.new(0, -0.6, 0), Half = 6.4, High = 7.6 },
		{ At = Vector3.new(0, -0.6, -6), Half = 6, High = 7 },
		{ At = Vector3.new(0, -0.6, -11), Half = 5.6, High = 6.6 },
		{ At = Vector3.new(0.1, -0.6, -16), Half = 5.4, High = 6.4 },
	}, 96, 1.1, origin * here, parent, wet({ Metres = 2.4, Wet = 0.5 }))
	shell.Part.CastShadow = false
	for _, block in stud(shell, 200, 40, 3, -15.5, 6, 0.6, 2.4, origin * here, parent, wet({ Metres = 2.4, Wet = 0.5 })) do
		block.CastShadow = false
	end
	Rockwork.Gate("FrontGate", 17, FRONT + Vector3.new(0.2, -0.3, -14.4), 1.75, 4, 2.4, origin, parent, wet({ Metres = 2.4, Wet = 0.5 })).CastShadow = false
	-- Broken rock leans on the wall all round the way out, larger further from it.
	for index = 1, 22 do
		local round = math.pi * (index - 0.5) / 22
		local away = 0.75 + 2.5 * Chance(index, 1, 21)
		local size = 0.8 + 0.55 * away * (0.6 + 0.6 * Chance(index, 2, 21))
		local x, y = math.cos(round), math.sin(round)
		local place = FRONT + Vector3.new(0.2 + x * (1.75 + away + size * 0.35), -0.2 + y * (4 + away * 0.8 + size * 0.35), -14 + 0.3 * away)
		local block = Nature.Rock("Cave", index + 90, size, origin * CFrame.new(place), parent)
		block.Size = Vector3.new(size, size * (0.8 + 0.9 * Chance(index, 3, 21)), size)
		block.CFrame = origin * CFrame.new(place) * CFrame.Angles(0.5 * (Chance(index, 4, 21) - 0.5), index * 2.1, 0.6 * (Chance(index, 5, 21) - 0.5))
		block.MaterialInstance = wet({ Metres = 2.4, Wet = 0.5 })
		block.CastShadow = false
	end
	-- Two rocks hang in the top of the way out, whose rim has a tooth in the middle there.
	for index, one in {
		{ Vector3.new(-0.5, 4.75, -14.7), Vector3.new(2.6, 1.9, 1.9), 0.16 }, { Vector3.new(1.15, 4.45, -14.6), Vector3.new(2.4, 2.1, 1.9), -0.12 },
	} do
		local at, size, tilt = one[1] :: Vector3, one[2] :: Vector3, one[3] :: number
		local block = Nature.Rock("Cave", index * 3 + 115, 1, origin * here * CFrame.new(at), parent)
		block.Size = size
		block.CFrame = origin * here * CFrame.new(at) * CFrame.Angles(0.1, index * 0.9, tilt)
		block.MaterialInstance = wet({ Metres = 2.4, Wet = 0.5 })
		block.CastShadow = false
	end
	local ahead = origin * here
	-- Three falls that overlap, each a little behind the last: wider than the way out and from far above it, so that rock cuts
	-- the water on every side, and no even pattern stands in it.
	for index, one in { { -2.3, 11, -19.8, 5.2 }, { 2.5, 11.6, -20.4, 5.8 }, { 0.3, 12.3, -21, 6.6 } } do
		local x, top, z, wide = one[1], one[2], one[3], one[4]
		local sheet = Nature.Waterfall(ahead:PointToWorldSpace(Vector3.new(x, top, z)), ahead:PointToWorldSpace(Vector3.new(x, -0.35, z + 0.9)), wide, parent, {
			Way = ahead:VectorToWorldSpace(Vector3.zAxis), Before = 0, After = 0, Ledges = 0, Mist = 1.6, Stone = false,
		})
		sheet.Name = `CaveFall{index}`
	end
	Evening.New(ahead * CFrame.new(0.2, -2, -22.5), 10, 14, parent)

	for index, one in {
		{ -3.7, -12.6, 2.2 }, { 3.9, -12.9, 2.4 }, { -4.6, -7.5, 1.8 }, { 4.9, -5.2, 2 }, { -4.4, -2.2, 1.5 }, { 3.6, -1.2, 1 }, { 2.6, -10.8, 0.9 }, { -2.7, -10, 0.8 },
	} do
		Nature.Rock("Cave", index + 30, one[3], origin * CFrame.new(floor(one[1], one[2])), parent)
	end
	for index, place in { floor(0.3, -4.7), floor(0.15, -2.9), floor(-0.05, -1.1), floor(0.05, 0.6) } do
		towards[index] = CFrame.new(place + Vector3.yAxis * 0.01)
	end

	local seats: { Seat } = {}
	for index, one in {
		Vector3.new(-1.9, 1.1, 0.1), Vector3.new(1.55, 0.9, 0.55), Vector3.new(-2.7, 1.5, -2.9), Vector3.new(2.4, 1.3, -3.4), Vector3.new(3.3, 1.5, -5.6),
		Vector3.new(-3.3, 1.5, -5.6), Vector3.new(-2.3, 1.1, -7.6), Vector3.new(-3.6, 1.4, -9.4), Vector3.new(1.9, 1.2, -7.6), Vector3.new(3.3, 1.5, -9.2),
		Vector3.new(2.3, 1.2, -12), Vector3.new(-2.2, 1.1, -12.3), Vector3.new(-1.35, 0.8, -10.4), Vector3.new(4.3, 1.4, -2.7), Vector3.new(-4.3, 1.5, -0.9),
	} do
		seats[index] = { At = floor(one.X, one.Z), Size = one.Y }
	end
	local glows = plantGlow(seats, 40, parent)

	local plants = Nature.Bed(parent, origin, "FrontFerns")
	for index = 1, 26 do
		local side = if index % 2 == 0 then 1 else -1
		local x, z = side * (2 + 2.6 * Chance(index, 1, 14)), 0.5 - 13 * Chance(index, 2, 14)
		Nature.Put(plants, "Fern", index, CFrame.new(floor(x, z)) * CFrame.Angles(0, index * 1.7, 0), 0.42 + 0.3 * Chance(index, 3, 14))
	end
	Nature.Flush(plants)

	airs[16.5] = Air.new("Cave", {
		Name = "CaveFront",
		Low = Vector3.new(0.024, 0.080, 0.120), High = Vector3.new(0.015, 0.050, 0.080),
		MistAt = 0.1, MistHigh = 0.35, Mist = Vector3.new(0.06, 0.13, 0.18),
		ShaftFrom = FRONT + Vector3.new(0, 60, 0), ShaftTo = FRONT + Vector3.new(0, 59, 0), ShaftWide = 0.5, Shaft = Vector3.zero,
		Mouth = FRONT + Vector3.new(0.2, 2.2, -15.5), MouthWide = 3.2, MouthLight = Vector3.new(0.78, 0.94, 1.08), MouthHaze = 0.3, MouthShine = 2.2, Glint = 0.3, Rim = 0.9, Behind = -17.5,
		Glows = glows, Glow = CYAN, Open = false,
	})
end

local function buildMouth(parent: Instance)
	local here = CFrame.new(MOUTH)
	-- Up to the sill at the mouth, then away down the hill.
	local function height(x: number, z: number): number
		local inside = 0.055 * math.max(5 - z, 0) + 0.28 * math.noise(x * 0.45, 1.5, z * 0.45) + 0.12 * math.noise(x * 1.4, 7.5, z * 1.4)
		local beyond = math.max(-z - 6.5, 0)
		return inside + 0.09 * math.max(math.abs(x) - 1.6, 0) ^ 1.6 - 0.04 * beyond ^ 1.7
	end
	local ground = Nature.Ground({
		Name = "MouthFloor", Size = Vector2.new(20, 34), Height = height, Cell = 0.2,
		Paint = { "Moss", "Cave", "Stones", "Cave" }, Relief = 0.8, Wet = 0,
		Weights = function(x: number, z: number, slope: number): (number, number, number)
			local moss = math.clamp((math.noise(x * 0.5, 3.5, z * 0.5) + (if z < -5 then 1 else -0.05)) * 5, 0, 1) * (1 - slope)
			return moss, 1 - moss, 0
		end,
	} :: any, origin * here * CFrame.new(0, 0, -7), parent)
	local function floor(x: number, z: number): Vector3
		return MOUTH + Vector3.new(x, (ground.At(x, z + 7)), z)
	end
	local shell = Rockwork.Shell("MouthShell", 21, {
		{ At = Vector3.new(0, -0.5, 12), Half = 4.6, High = 5.2 },
		{ At = Vector3.new(0, -0.5, 6), Half = 4.4, High = 5.4 },
		{ At = Vector3.new(0.2, -0.3, 0), Half = 4.2, High = 5.4 },
		{ At = Vector3.new(0.4, 0, -4), Half = 3.7, High = 5 },
		{ At = Vector3.new(0.6, 0.2, -7), Half = 3.4, High = 4.6 },
	}, 84, 1.05, origin * here, parent, wet({ Metres = 2.2, Wet = 0.08, Relief = 0.9 }))

	stud(shell, 300, 34, 4, -6.8, 4.6, 0.5, 1.9, origin * here, parent, wet({ Metres = 2.2, Wet = 0.08, Relief = 0.9 }))

	-- Flat ledges, one lying on the other, on both sides; a leaning block at the right of the frame, a lintel, and the
	-- corner of rock that the sun stands behind.
	local ledge = wet({ Moss = 0.12, Wet = 0.12, Relief = 0.9 })
	local function shelf(name: string, seed: number, x: number, y: number, z: number, wide: number, deep: number, tall: number): Rockwork.Slab
		return Rockwork.Slab(name, seed, MOUTH + Vector3.new(x, y, z), wide, deep, tall, origin, parent, ledge, 0.05)
	end
	type Shelf = { Slab: Rockwork.Slab, X: number, Z: number, Wide: number, Deep: number }
	local shelves: { Shelf } = {
		{ Slab = shelf("LedgeLow", 31, -3.7, 0.95, -1.9, 2.1, 2.7, 1.2), X = -2.7, Z = -1.9, Wide = 0.25, Deep = 2 },
		{ Slab = shelf("LedgeMiddle", 32, -4.1, 1.42, -2.7, 2.1, 2.6, 0.4), X = -3.2, Z = -2.8, Wide = 0.35, Deep = 1.9 },
		{ Slab = shelf("LedgeHigh", 33, -4.5, 1.86, -3.5, 2, 2.3, 0.38), X = -3.6, Z = -3.7, Wide = 0.5, Deep = 1.7 },
		{ Slab = shelf("LedgeRight", 34, 3.9, 0.95, -3.9, 2, 2.2, 1.1), X = 3.05, Z = -3.9, Wide = 0.5, Deep = 1.7 },
	}
	for index, one in {
		{ Vector3.new(3.7, 0.2, 1.6), Vector3.new(2.2, 5.5, 2.6) }, { Vector3.new(4.4, 0.6, -6.2), Vector3.new(2.4, 4.6, 2.4) },
		{ Vector3.new(1.5, 4.1, -6.4), Vector3.new(5, 1.7, 2.4) }, { Vector3.new(-3.9, 0.4, -6.8), Vector3.new(2.4, 5.6, 2.2) },
		{ Vector3.new(3.3, 3.2, -6.6), Vector3.new(3, 2.2, 2.4) }, { Vector3.new(-0.1, 4.3, -6.4), Vector3.new(1.6, 1.2, 1.6) },
	} do
		local block = Nature.Rock("Cave", index * 2 + 60, 1, origin * here * CFrame.new(one[1]), parent)
		block.Size = one[2]
		block.CFrame = origin * here * CFrame.new(one[1] + Vector3.yAxis * one[2].Y * 0.3) * CFrame.Angles(0.06 * index, index * 0.7, 0.08)
	end

	-- Broad flat stones up the way, like steps.
	type Stair = { Slab: Rockwork.Slab, X: number, Z: number, Wide: number, Deep: number }
	local stairs: { Stair } = {}
	for index = 1, 8 do
		local x, z = 0.25 + 0.7 * (Chance(index, 1, 16) - 0.5), 4.2 - 1.32 * index
		local wide, deep = 1.35 + 0.6 * Chance(index, 2, 16), 0.62 + 0.14 * Chance(index, 3, 16)
		local at = floor(x, z) + Vector3.yAxis * (0.09 + 0.05 * Chance(index, 4, 16))
		stairs[index] = {
			Slab = Rockwork.Slab(`Stair{index}`, 40 + index, at, wide, deep, 0.6, origin, parent, wet({ Moss = 0, Wet = 0.15, Relief = 1.1, Metres = 1.6 }), 0.05),
			X = x, Z = z, Wide = wide, Deep = deep,
		}
	end
	local function tread(x: number, z: number): Vector3
		local place = floor(x, z)
		for _, stair in stairs do
			if ((x - stair.X) / stair.Wide) ^ 2 + ((z - stair.Z) / stair.Deep) ^ 2 < 0.85 then
				place = Vector3.new(place.X, math.max(place.Y, stair.Slab.Top(place.X, z)), z)
			end
		end
		return place + Vector3.yAxis * 0.01
	end
	-- As far as the last stone but one, where the sun meets Tuft.
	local last = stairs[7]
	for index = 1, 12 do
		local t = (index - 1) / 11
		out[index] = CFrame.new(tread(0.2 + (last.X - 0.2) * t * t, -0.6 + (last.Z + 0.6) * t))
	end
	-- Tuft turns towards the sun on the spot, and back to the way before the hop.
	local stop = out[12].Position
	local function turned(degrees: number, ahead: number): CFrame
		return CFrame.new(stop - Vector3.zAxis * ahead) * CFrame.Angles(0, -math.rad(degrees), 0)
	end
	for index, turn in { 8, 40, 48, 48 } do
		dazzled[index] = turned(turn, 0.02 * (index - 1))
	end
	crouch[1], crouch[2], crouch[3] = turned(38, 0.06), turned(16, 0.08), turned(4, 0.1)
	-- The shot ends in the air, a little past the highest point.
	local from = crouch[3].Position
	for index = 1, 8 do
		local t = (index - 1) / 7 * 0.72
		hop[index] = CFrame.new(from + Vector3.new(0.1 * t, 0.62 * 4 * t * (1 - t), -2.5 * t))
	end

	local plants = Nature.Bed(parent, origin, "MouthFerns")
	local function fern(at: Vector3, index: number, scale: number)
		Nature.Put(plants, "Fern", index, CFrame.new(at - Vector3.yAxis * 0.02) * CFrame.Angles(0, index * 1.7, 0), scale)
	end
	-- Along the way, smaller where Tuft passes close.
	for index = 1, 20 do
		local side = if index % 5 < 3 then -1 else 1
		local x, z = 0.25 + side * (1.7 + 1.4 * Chance(index, 1, 15)), 4.4 - 9 * Chance(index, 2, 15)
		fern(floor(x, z), index, 0.55 + 0.3 * math.abs(x) * Chance(index, 3, 15))
	end
	-- At the edge of the mouth, where they stand against the sky.
	for index = 1, 26 do
		local side = if index % 2 == 0 then 1 else -1
		local x, z = 0.5 + side * (1.5 + 1.7 * Chance(index, 11, 15)), -4.6 - 3 * Chance(index, 12, 15)
		fern(floor(x, z), index + 100, 0.95 + 0.6 * Chance(index, 13, 15))
	end
	-- On the ledges, back from the rim, so that the stone below them is seen.
	for index = 1, 22 do
		local on = shelves[index % #shelves + 1]
		local x, z = on.X + on.Wide * (Chance(index, 4, 15) - 0.5) * 2, on.Z + on.Deep * (Chance(index, 5, 15) - 0.5) * 2
		fern(Vector3.new(MOUTH.X + x, on.Slab.Top(MOUTH.X + x, z), z), index + 60, 0.75 + 0.5 * Chance(index, 6, 15))
	end
	-- Outside: grass down the hill and a few trees that rise from below it. No bush: against the sky its twigs are too
	-- thin to be seen, and its leaves hang in the air.
	for index = 1, 900 do
		local x, z = 18 * (Chance(index, 1, 17) - 0.5), -5.8 - 9 * Chance(index, 2, 17) ^ 1.4
		Nature.Put(plants, "Grass", index, CFrame.new(floor(x, z)) * CFrame.Angles(0, index * 1.7, 0), 0.7 + 0.6 * Chance(index, 3, 17))
	end
	-- A tall one and its young at the left, and two far down the hill, whose tops alone are seen before the sea.
	Firs.Plant("MouthFirs", 40, {
		{ Top = MOUTH + Vector3.new(-5.6, 5.6, -18), Tall = 9.5 }, { Top = MOUTH + Vector3.new(-4.1, 3.3, -20.5), Tall = 7.5 },
		{ Top = MOUTH + Vector3.new(-6.9, 4.1, -21), Tall = 8 }, { Top = MOUTH + Vector3.new(2.3, 2.1, -23), Tall = 7 },
		{ Top = MOUTH + Vector3.new(3.4, 2.9, -25), Tall = 8 },
	}, origin, parent)
	local roots = {}
	for index = 1, 60 do
		local x = -2.8 + 5.4 * Chance(index, 7, 15)
		local z = -6.9 + 4.6 * Chance(index, 8, 15) ^ 1.6
		roots[index] = { From = MOUTH + Vector3.new(x, 4.75 - 0.05 * x * x, z), Long = 0.6 + 1.5 * Chance(index, 9, 15) ^ 2, Thick = 0.006 + 0.014 * Chance(index, 10, 15) ^ 2 }
		if index % 3 ~= 0 then
			Nature.Put(plants, "Ivy", index, CFrame.new(roots[index].From) * CFrame.Angles(0, index * 1.3, 0), 0.75 + 0.5 * Chance(index, 11, 16))
		end
	end
	-- Thick clumps over the upper edge, so that rock and sky do not meet in one clean line.
	for clump, x in { -2.2, -1.3, -0.2, 0.9, 2 } do
		for strand = 1, 4 do
			local from = MOUTH + Vector3.new(x + 0.36 * (Chance(strand, clump, 18) - 0.5), 4.2, -6.9 + 0.4 * (Chance(strand, clump, 19) - 0.5))
			table.insert(roots, { From = from, Long = 0.8 + 0.9 * Chance(strand, clump, 20), Thick = 0.012 })
			Nature.Put(plants, "Ivy", clump * 7 + strand, CFrame.new(from) * CFrame.Angles(0, strand * 1.9 + clump, 0), 1 + 0.8 * Chance(clump, 3, 21) * Chance(strand, clump, 22))
		end
	end
	Rockwork.Roots("MouthRoots", 5, roots, origin, parent, Color3.new(0.2, 0.17, 0.13))
	Nature.Flush(plants)

	airs[9] = Air.new("Cave", {
		Name = "CaveMouth",
		Low = Vector3.new(0.030, 0.040, 0.050), High = Vector3.new(0.024, 0.034, 0.046),
		MistAt = 0.2, MistHigh = 0.5, Mist = Vector3.new(0.05, 0.05, 0.035),
		ShaftFrom = MOUTH + Vector3.new(5.2, 5.4, -11), ShaftTo = MOUTH + Vector3.new(-0.6, 0.6, 2), ShaftWide = 2.4, Shaft = Vector3.new(1, 0.8, 0.45),
		Mouth = MOUTH + Vector3.new(2.8, 2.4, -7.2), MouthWide = 3, MouthLight = Vector3.new(1, 0.79, 0.42), MouthHaze = 0.9, MouthShine = 0, Glint = 0.22, Rim = 3.2, Leaf = 6.5,
		Sun = EVENING_SUN, Blinds = 1, Stripes = 26, Ends = MOUTH.Z - 30,
		Glows = { MOUTH + Vector3.new(0, -50, 0) }, Glow = Vector3.zero, Open = true,
	})
end

local module: Types.SetModule

local function build(parent: Instance, at: CFrame)
	origin = at
	buildDeep(parent)
	buildFront(parent)
	buildMouth(parent)
end

-- ---- Each moment -----------------------------------------------------------------------------------------------

local scenes: { [number]: Director.Scene } = {}

local function sceneOf(shot: number): Director.Scene
	local found = scenes[shot]
	if found then
		return found
	end
	for _, one in shots do
		if one.Id == shot then
			local scene: Director.Scene = { Set = module, Shot = one, Origin = origin, Score = Actor.Read(one, origin) }
			scenes[shot] = scene
			return scene
		end
	end
	error(`the cave has no shot {shot}`)
end

-- Haze, shaft, mist and mouth of each shot, and Tuft's own lamp: where it is from the feet, and how strong.
type Mood = { Haze: number, Shaft: number, Mist: number, Mouth: number, Lamp: Vector3, Power: number }
local MOODS: { [number]: Mood } = {
	[9] = { Haze = 0.05, Shaft = 0.4, Mist = 0, Mouth = 0.9, Lamp = Vector3.new(-0.4, 1.5, 1.6), Power = 1.1 },
	[16] = { Haze = 0.042, Shaft = 3, Mist = 1.3, Mouth = 0.5, Lamp = Vector3.new(0.7, 2.1, 1.5), Power = 1 },
	[16.5] = { Haze = 0.045, Shaft = 0, Mist = 0.25, Mouth = 1, Lamp = Vector3.new(-0.6, 1.5, 1.8), Power = 2.3 },
}

local function step(shot: number, seconds: number)
	for id, air in airs do
		if id ~= shot then
			air.Hide()
		end
	end
	local scene, mood = sceneOf(shot), MOODS[shot]
	local eye = origin:ToObjectSpace((Director.Eye(scene, seconds)))
	local feet = Actor.Feet(scene.Score, seconds) :: CFrame
	local lamp = feet.Position + mood.Lamp
	local haze = mood.Haze
	if shot == 9 then
		-- The haze thins as Tuft comes out, and what was gold air is light.
		local out_ = math.clamp((seconds - 1.3) / 1, 0, 1)
		haze *= 1 - 0.55 * out_ * out_ * (3 - 2 * out_)
	end
	airs[shot].Step(eye, seconds + 40, Rect.new(haze, mood.Shaft, mood.Mist, mood.Mouth), Rect.new(lamp.X, lamp.Y, lamp.Z, mood.Power))
end

module = { Name = "Cave", Build = build, Shots = shots, Step = step } :: Types.SetModule
return module
