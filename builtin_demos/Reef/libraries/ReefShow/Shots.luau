--!strict
-- The shots of the film: where the eye goes, what it looks at and for how long.

local Shots = {}

export type View = {
	Frame: CFrame,
	Fov: number,
	-- Metres to what has to be sharp, or 0 for all of it.
	Focus: number,
}

type Shot = {
	Name: string,
	Seconds: number,
	-- Places the eye goes through, evenly in time, and what it looks at meanwhile.
	Eye: { Vector3 },
	Look: { Vector3 },
	Fov: { number },
	Focus: number,
}

local v = Vector3.new
local SHOTS: { Shot } = {
	-- From under the waves down to the lane, through a stream of fusiliers.
	{
		Name = "Down",
		Seconds = 12,
		Eye = { v(3, -1.6, 46), v(2, -3.6, 37), v(0.5, -6.6, 28), v(2, -8.8, 19) },
		Look = { v(0, -4, 20), v(0, -7, 14), v(2, -9.6, 4), v(6, -10.6, 0) },
		Fov = { 68, 62 },
		Focus = 0,
	},
	-- Low over the corals on the big head at the right, with anthias over them.
	{
		Name = "Garden",
		Seconds = 11,
		Eye = { v(5.4, -9.6, 16.5), v(6, -8.6, 12), v(6.4, -7.7, 8.2), v(5.9, -7.3, 5.2) },
		Look = { v(12, -8, 9), v(12, -7.6, 8), v(12, -8.2, 6), v(11.6, -8.5, 7) },
		Fov = { 56, 52 },
		Focus = 5.5,
	},
	-- An anemone and its clownfish on the small head at (5.8, 1.2).
	{
		Name = "Anemone",
		Seconds = 8,
		Eye = { v(4.4, -11.15, 3), v(4.75, -11.05, 2.85), v(5.2, -10.95, 2.75) },
		Look = { v(5.8, -11.55, 1.3), v(5.85, -11.5, 1.25) },
		Fov = { 44, 40 },
		Focus = 1.9,
	},
	-- Down in the lane: sharks come out of the haze, one close by the eye.
	{
		Name = "Shark",
		Seconds = 12,
		Eye = { v(-1.6, -11.45, -4.2), v(-1.75, -11.4, -5.2), v(-1.7, -11.3, -5.8) },
		Look = { v(-2, -11, -16), v(-2.2, -10.9, -16), v(-1.6, -10.8, -13), v(1.5, -10.8, -7.6), v(4, -10.3, -10.4) },
		Fov = { 50, 60 },
		Focus = 0,
	},
	-- Through the arch, past fans and a cloud of sweepers.
	{
		Name = "Arch",
		Seconds = 11,
		Eye = { v(-4.6, -10.4, -17), v(-3.6, -9.8, -24), v(-2.6, -9.2, -30.5), v(-3.6, -10.9, -40.4) },
		Look = { v(-2.2, -8.4, -31), v(-2.2, -8, -33), v(-0.8, -9.6, -43), v(0.4, -11.4, -46.5) },
		Fov = { 64, 68 },
		Focus = 0,
	},
	-- Beside a turtle over the shelf of the wall.
	{
		Name = "Turtle",
		Seconds = 11,
		Eye = { v(-20.1, -2.85, 10.9), v(-20.1, -2.45, 7.4), v(-19.8, -1.75, 4.1), v(-19.7, -2.1, 1.5) },
		Look = { v(-22.4, -2.9, 11.8), v(-22.2, -2.6, 7.7), v(-21.8, -2.4, 3.4), v(-21.5, -2.0, -1.2) },
		Fov = { 48, 52 },
		Focus = 5,
	},
	-- The drop into the blue: a ball of jacks, and sharks round it.
	{
		Name = "Blue",
		Seconds = 14,
		Eye = { v(35, -9.5, 9), v(37, -9, 5), v(38.5, -8.4, 0), v(39, -7.6, -5) },
		Look = { v(52, -8.6, -5), v(52, -8.4, -6), v(52, -8, -7), v(52, -7.6, -8) },
		Fov = { 64, 60 },
		Focus = 0,
	},
	-- A manta overhead against the sun, then down to the whole reef.
	{
		Name = "Manta",
		Seconds = 13,
		Eye = { v(-0.5, -9.6, 23.5), v(-0.5, -9.5, 23), v(-0.2, -9.1, 22), v(0, -8.6, 20.5) },
		Look = { v(3.6, -6.4, 10), v(3.2, -5.6, 13.5), v(-0.4, -5, 17.2), v(-3.4, -5.8, 13.6), v(-3.6, -7.4, 6), v(-2, -8.4, 0) },
		Fov = { 74, 66 },
		Focus = 0,
	},
}

Shots.Count = #SHOTS
Shots.Length = 0
local starts: { number } = {}
for index, shot in SHOTS do
	starts[index] = Shots.Length
	Shots.Length += shot.Seconds
end

-- The second of the film a shot begins at.
function Shots.Start(index: number): number
	return starts[math.clamp(index, 1, #SHOTS)]
end

-- The second of the film the shot of this name begins at, and how long it is.
function Shots.Named(name: string): (number, number)
	for index, shot in SHOTS do
		if shot.Name == name then
			return starts[index], shot.Seconds
		end
	end
	error(`no shot is called {name}`)
end

function Shots.At(clock: number): number
	for index = #SHOTS, 1, -1 do
		if clock >= starts[index] then
			return index
		end
	end
	return 1
end

local function Curve(points: { Vector3 }, t: number): Vector3
	local at = math.clamp(t, 0, 1) * (#points - 1)
	local index = math.min(math.floor(at), #points - 2)
	local f = at - index
	local b, c = points[index + 1], points[index + 2]
	local a, d = points[index] or b * 2 - c, points[index + 3] or c * 2 - b
	return (b * 2 + (c - a) * f + (a * 2 - b * 5 + c * 4 - d) * (f * f) + (b * 3 - a - c * 3 + d) * (f * f * f)) * 0.5
end

function Shots.View(clock: number): View
	local index = Shots.At(clock)
	local shot = SHOTS[index]
	local t = (clock - starts[index]) / shot.Seconds
	-- The camera is held by a diver: it breathes.
	local sway = Vector3.new(math.noise(clock * 0.31, 1.7), math.noise(clock * 0.37, 5.2), math.noise(clock * 0.29, 9.1))
	local eye = Curve(shot.Eye, t) + sway * 0.12
	local look = Curve(shot.Look, t) + sway:Cross(Vector3.yAxis) * 0.1
	return {
		Frame = CFrame.lookAt(eye, look) * CFrame.Angles(0, 0, math.noise(clock * 0.23, 3.3) * 0.035),
		Fov = shot.Fov[1] + (shot.Fov[#shot.Fov] - shot.Fov[1]) * t,
		Focus = shot.Focus,
	}
end

-- How dark the picture is, 0 to 1.
function Shots.Dark(clock: number): number
	return math.max(1 - clock / 1.2, 1 - (Shots.Length - clock) / 1.2, 0)
end

return Shots
