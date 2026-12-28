--!strict
-- Where everything in the village stands, and how high the land is there. The land, the props, Tuft's feet
-- and the cameras all ask here, so they cannot disagree. Set space: metres, the creek's water at height 0.

local Layout = {}

-- The middle of the creek, X at a Z. It runs from the fall in the north, under the bridge, past the eye.
local CREEK: { Vector2 } = {
	Vector2.new(-1.6, -48),
	Vector2.new(0.4, -34),
	Vector2.new(1.2, -23),
	Vector2.new(0, -14),
	Vector2.new(-1.8, -6),
	Vector2.new(-3, 2),
	Vector2.new(-3.8, 11),
	Vector2.new(-5, 22),
}
Layout.Creek = CREEK
Layout.CREEK_HALF = 1.5

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Layout.Smooth = Smooth

function Layout.CreekX(z: number): number
	local count = #CREEK
	if z <= CREEK[1].Y then
		return CREEK[1].X
	elseif z >= CREEK[count].Y then
		return CREEK[count].X
	end
	local index = 1
	while CREEK[index + 1].Y < z do
		index += 1
	end
	local a, b = CREEK[index], CREEK[index + 1]
	local span = b.Y - a.Y
	local function slope(at: number): number
		local before, after = CREEK[math.max(at - 1, 1)], CREEK[math.min(at + 1, count)]
		return (after.X - before.X) / (after.Y - before.Y)
	end
	local t = (z - a.Y) / span
	local t2, t3 = t * t, t * t * t
	return a.X * (2 * t3 - 3 * t2 + 1)
		+ slope(index) * span * (t3 - 2 * t2 + t)
		+ b.X * (3 * t2 - 2 * t3)
		+ slope(index + 1) * span * (t3 - t2)
end

-- The land: a wood floor a step above the water, a hill in the east for the boulders, one in the south-west
-- that the rope bridge leaves from, and a rise all round that closes the view.
function Layout.Height(x: number, z: number): number
	local floor = 0.62 + 0.22 * math.noise(x * 0.11, 2.5, z * 0.11) + 0.07 * math.noise(x * 0.55, 7.5, z * 0.55)
	floor += 4.2 * Smooth(10, 18, x) * Smooth(-15, -3, z)
	floor += 5.6 * Smooth(-12.5, -17, x) * Smooth(-5.5, -1.5, z)
	local out = math.sqrt((x * 0.95) ^ 2 + (z + 16) ^ 2)
	floor += 7 * Smooth(30, 58, out)
	local away = math.abs(x - Layout.CreekX(z)) + 0.35 * math.noise(x * 0.5, 4.5, z * 0.5)
	local bank = Smooth(Layout.CREEK_HALF * 0.75, Layout.CREEK_HALF + 0.75, away)
	return -0.55 + (floor + 0.55) * bank
end

-- A place on the land, looking along -Z, `up` metres over it.
function Layout.On(x: number, z: number, up: number?): CFrame
	return CFrame.new(x, Layout.Height(x, z) + (up or 0), z)
end

export type Nest = {
	At: Vector2,
	Radius: number,
	-- Metres from the ground to where the roof is tied.
	Tall: number,
	-- Which way its door and window look, in degrees: 0 is -Z, 90 is +X, 180 towards the first camera.
	Face: number,
	-- 1 for those seen from a few metres, 2 for those in the haze.
	Detail: number,
	-- Which of the three nests it is a copy of.
	Kind: number,
	Up: number?,
}

Layout.Nests = {
	{ At = Vector2.new(-8.8, -2.2), Radius = 3.4, Tall = 8, Face = 118, Detail = 1, Kind = 3 },
	{ At = Vector2.new(5.9, -4), Radius = 2.6, Tall = 6.8, Face = 262, Detail = 1, Kind = 3 },
	{ At = Vector2.new(-7.4, -14.8), Radius = 3.4, Tall = 7.4, Face = 124, Detail = 1, Kind = 1 },
	{ At = Vector2.new(-3.4, -28), Radius = 2.5, Tall = 6.8, Face = 172, Detail = 2, Kind = 2 },
	{ At = Vector2.new(5, -30), Radius = 2.3, Tall = 6.6, Face = 192, Detail = 2, Kind = 2 },
	{ At = Vector2.new(11.8, -14.6), Radius = 2.5, Tall = 6.6, Face = 200, Detail = 1, Kind = 3 },
	{ At = Vector2.new(-13.6, -26), Radius = 2.4, Tall = 6.2, Face = 140, Detail = 2, Kind = 2 },
	{ At = Vector2.new(17.6, -19.5), Radius = 2.7, Tall = 7, Face = 215, Detail = 2, Kind = 1 },
	-- In the tree at the end of the rope bridge.
	{ At = Vector2.new(-21, -20.6), Radius = 1.75, Tall = 4.6, Face = 150, Detail = 1, Kind = 2, Up = 7.05 },
} :: { Nest }

-- The stall, its counter towards the creek.
Layout.Stall = CFrame.new(5.3, 0, -9.3) * CFrame.Angles(0, math.rad(68), 0)

-- The plank bridge over the creek runs along X; this is the height of its deck.
Layout.Bridge = { Z = -14, Low = -3.1, High = 3.1, Half = 0.95 }
function Layout.BridgeTop(x: number): number
	local bridge = Layout.Bridge
	local t = math.clamp((x - bridge.Low) / (bridge.High - bridge.Low), 0, 1)
	return 0.86 + 0.42 * math.sin(t * math.pi)
end

-- The two boulders of the acorn, each by the middle of its foot, and how high Tuft stands on it.
Layout.BoulderNear = { At = Vector2.new(16.6, 1.6), Size = 2.3, Top = 1.15 }
Layout.BoulderFar = { At = Vector2.new(15.6, -1.6), Size = 3, Top = 1.9 }

-- The trunk with the caps: their middles from the trunk's foot, and how wide they are.
Layout.CapTrunk = Vector2.new(27, -24)
Layout.Caps = {
	{ At = Vector3.new(-2.3, 3.2, 2), Radius = 0.85, Red = false },
	{ At = Vector3.new(-2.7, 4.3, 0.1), Radius = 1.1, Red = true },
	{ At = Vector3.new(-1.75, 5.3, -1.45), Radius = 0.82, Red = false },
	{ At = Vector3.new(0.3, 6.3, -2.5), Radius = 0.8, Red = true },
}

-- The rope bridge hangs from one place to the other.
Layout.RopeFrom = Vector3.new(-17.4, 6.75, -4.2)
Layout.RopeTo = Vector3.new(-19.4, 7.05, -17.6)
Layout.ROPE_SAG = 0.75
function Layout.RopeAt(t: number): Vector3
	return Layout.RopeFrom:Lerp(Layout.RopeTo, t) - Vector3.yAxis * Layout.ROPE_SAG * 4 * t * (1 - t)
end
-- The part of it that Tuft runs in shot 6, and how far a plank goes down under Tuft.
Layout.RopeRun = { From = 0.13, To = 0.77, Seconds = 3, Give = 0.07 }

-- The trunk that carries the tree house.
Layout.NestTrunk = Vector2.new(-20.6, -24)

-- Where a person or a plant must not stand: the bodies of houses and trunks.
Layout.Trunks = {
	{ At = Vector2.new(6.9, -0.2), Radius = 0.85, Height = 40 },
	{ At = Vector2.new(-24, -13), Radius = 1.3, Height = 46 },
	{ At = Layout.NestTrunk, Radius = 1.2, Height = 48 },
	{ At = Vector2.new(9.6, -23), Radius = 0.9, Height = 44 },
	{ At = Vector2.new(-9.5, -33), Radius = 1.1, Height = 48 },
	{ At = Vector2.new(13, -34), Radius = 1.2, Height = 50 },
	{ At = Vector2.new(22, -11.5), Radius = 1.15, Height = 48 },
	{ At = Vector2.new(24.5, -3), Radius = 1.2, Height = 48 },
	{ At = Vector2.new(5.4, -39), Radius = 0.9, Height = 46 },
}
-- `Turn`, in degrees, keeps the branches of the first two out of the camera's way over the creek in shot 2, and one of
-- them over the lantern that hangs there.
Layout.Oaks = {
	{ At = Vector2.new(-5.9, -8.4), Seed = 1, Height = 7.6, Turn = 180 },
	{ At = Vector2.new(4, -11.7), Seed = 5, Height = 7.2, Turn = 12 },
	{ At = Vector2.new(9.8, -19), Seed = 3, Height = 6.4, Turn = 0 },
	{ At = Vector2.new(-11.5, -20.5), Seed = 7, Height = 6.2, Turn = 0 },
}

-- Round places where nothing grows: X, Z and the square of how wide they are. In plain numbers, because every plant
-- asks here and that is a hundred thousand questions while the film loads.
local taken: { number } = {}
local function take(at: Vector2, wide: number)
	table.insert(taken, at.X)
	table.insert(taken, at.Y)
	table.insert(taken, wide * wide)
end
for _, nest in Layout.Nests do
	if nest.Up == nil then
		take(nest.At, nest.Radius * 0.98)
	end
end
for _, trunk in Layout.Trunks do
	take(trunk.At, trunk.Radius * 1.5)
end
for _, stone in { Layout.BoulderNear, Layout.BoulderFar } do
	take(stone.At, stone.Size * 0.42)
end
take(Vector2.new(Layout.Stall.X, Layout.Stall.Z), 1.7)

-- How free a place is for plants, 0 or 1.
function Layout.Free(x: number, z: number): number
	for index = 1, #taken, 3 do
		local dx, dz = x - taken[index], z - taken[index + 1]
		if dx * dx + dz * dz < taken[index + 2] then
			return 0
		end
	end
	return if math.abs(z - Layout.Bridge.Z) < 1.1 and math.abs(x) < 3.6 then 0 else 1
end

return Layout
