--!native
--!strict
-- Where every big animal is at a second of the film: smooth ways that it swims along at an even speed.

local Ground = require(script.Parent.Parent.ReefBed.Ground)
local Shots = require(script.Parent.Parent.ReefShow.Shots)

local Paths = {}

export type Way = {
	Name: string,
	-- "Reef" for a reef shark, "Far" for one that stays far off, "Blacktip", "Hammer", "Turtle", "Manta" or "Ray".
	Kind: string,
	Shot: string,
	-- Metres from nose to tail, or from wing to wing.
	Size: number,
	-- Metres a second, and the second of the shot it is at the first point.
	Speed: number,
	From: number,
	-- Seconds it lies still at the first point before it sets off, once the shot has begun.
	Rest: number?,
	-- How far it leans into a turn.
	Lean: number,
	Points: { Vector3 },
}

local v = Vector3.new
Paths.Ways = {
	-- Down the lane from the arch and past the eye.
	{
		Name = "Shark1", Kind = "Reef", Shot = "Shark", Size = 2.1, Speed = 1.7, From = -0.4, Lean = 1.2,
		Points = { v(-3.2, -9.9, -21.5), v(-3.7, -10.5, -16.5), v(-2.2, -10.9, -11.5), v(-0.1, -11, -7.8), v(0.4, -10.9, -4), v(1.9, -10.2, 2), v(3.3, -9, 10) },
	},
	-- Behind it, and away again over the sand.
	{
		Name = "Shark2", Kind = "Blacktip", Shot = "Shark", Size = 1.6, Speed = 1.55, From = -0.9, Lean = 1.4,
		Points = { v(-1.6, -9, -28), v(-1.2, -9.4, -22), v(-0.6, -10, -16), v(0.8, -10.5, -11), v(3.2, -10.3, -9.6), v(5, -9.6, -12.4), v(5.6, -8.8, -18), v(6, -8, -25) },
	},
	-- Far off in the haze while the eye goes down.
	{
		Name = "Far", Kind = "Far", Shot = "Down", Size = 2, Speed = 1.4, From = 0, Lean = 1,
		Points = { v(13, -6.6, 7), v(7.5, -7, 3.4), v(1, -7.4, 2.4), v(-5.4, -7.2, 4.6), v(-10, -6.6, 10) },
	},
	{
		Name = "Shark3", Kind = "Far", Shot = "Shark", Size = 1.9, Speed = 1.3, From = -2, Lean = 1,
		Points = { v(-14, -6, -24), v(-6, -5.4, -25), v(2, -5.4, -24), v(10, -6, -22), v(18, -6, -22) },
	},
	{
		Name = "Turtle", Kind = "Turtle", Shot = "Turtle", Size = 1.05, Speed = 1.15, From = -1, Lean = 1,
		Points = { v(-22.4, -3.0, 13.2), v(-22.3, -2.7, 9.5), v(-21.9, -2.4, 5.5), v(-21.7, -2.3, 1.5), v(-21.2, -1.9, -2.5), v(-19.6, -1.5, -6), v(-17, -1.2, -9) },
	},
	{
		Name = "Hammer", Kind = "Hammer", Shot = "Blue", Size = 3.2, Speed = 1.7, From = 0, Lean = 1,
		Points = { v(56, -9.6, -16), v(51.4, -10, -10.5), v(47, -10, -5.6), v(43.8, -9.8, -0.4), v(43, -9.4, 5), v(44.6, -9, 11) },
	},
	{
		Name = "Manta", Kind = "Manta", Shot = "Manta", Size = 4, Speed = 2.2, From = 0, Lean = 1.5,
		Points = { v(4.4, -5.6, 8), v(5.2, -5.4, 13), v(3.6, -5.3, 17), v(-0.5, -5.3, 18.7), v(-4.4, -5.4, 17.2), v(-6.2, -5.6, 13), v(-6.2, -5.8, 7), v(-4.6, -6, 0), v(-2, -6, -7) },
	},
	-- On the sand before the eye, until the sharks come.
	{
		Name = "Ray", Kind = "Ray", Shot = "Shark", Size = 0.62, Speed = 0.95, From = 0, Rest = 3.6, Lean = 0.8,
		Points = { v(-0.55, 0.02, -7.3), v(0.6, 0.22, -8.3), v(2.4, 0.34, -9.4), v(3.8, 0.4, -11.6), v(4.2, 0.5, -14.5), v(3.6, 0.6, -18) },
	},
} :: { Way }

-- A ray's heights are over the sand.
for _, way in Paths.Ways do
	if way.Kind == "Ray" then
		for index, point in way.Points do
			way.Points[index] = v(point.X, Ground.Sand(point.X, point.Z) + point.Y, point.Z)
		end
	end
end

-- Sharks that go round the ball of jacks: how far out, how high, metres a second and where they begin.
local BALL = v(52, -8.5, -6)
type Round = { Name: string, Out: number, High: number, Speed: number, Begin: number, Size: number, Squeeze: number }
local ROUNDS: { Round } = {
	{ Name = "Grey1", Out = 8.8, High = -1.2, Speed = 1.7, Begin = 2.1, Size = 2.2, Squeeze = 0.9 },
	{ Name = "Grey2", Out = 7.4, High = 1.4, Speed = 1.6, Begin = 0.8, Size = 1.9, Squeeze = 1.1 },
	{ Name = "Grey3", Out = 5.8, High = -2.2, Speed = 1.5, Begin = 4.2, Size = 1.8, Squeeze = 1 },
}
for _, round in ROUNDS do
	local points: { Vector3 } = {}
	for step = 0, 16 do
		local turn = round.Begin + step * math.pi / 8
		points[step + 1] = BALL
			+ v(math.cos(turn) * round.Out, round.High + 0.5 * math.sin(turn * 2 + round.Begin), math.sin(turn) * round.Out * round.Squeeze)
	end
	table.insert(Paths.Ways, {
		Name = round.Name, Kind = "Far", Shot = "Blue", Size = round.Size, Speed = round.Speed, From = 0, Lean = 1, Points = points,
	})
end

local function Curve(points: { Vector3 }, at: number): Vector3
	local index = math.clamp(math.floor(at), 0, #points - 2)
	local f = at - index
	local b, c = points[index + 1], points[index + 2]
	local a, d = points[index] or b * 2 - c, points[index + 3] or c * 2 - b
	return (b * 2 + (c - a) * f + (a * 2 - b * 5 + c * 4 - d) * (f * f) + (b * 3 - a - c * 3 + d) * (f * f * f)) * 0.5
end

-- Metres swum at every so many steps along a way, so that the speed stays even between points that do not.
local FINE = 16
type Ruler = { Way: Way, Metres: { number }, Start: number, Finish: number }
local rulers: { [string]: Ruler } = {}
for _, way in Paths.Ways do
	local metres, sum = { 0 }, 0
	local last = way.Points[1]
	for step = 1, (#way.Points - 1) * FINE do
		local here = Curve(way.Points, step / FINE)
		sum += (here - last).Magnitude
		metres[step + 1] = sum
		last = here
	end
	local start, seconds = Shots.Named(way.Shot)
	rulers[way.Name] = { Way = way, Metres = metres, Start = start, Finish = start + seconds }
end

-- The place `metres` along a way, which goes straight on before its beginning and after its end.
local function Along(ruler: Ruler, metres: number): Vector3
	local list, points = ruler.Metres, ruler.Way.Points
	local whole = list[#list]
	if metres <= 0 then
		return points[1] + (Curve(points, 0.05) - points[1]).Unit * metres
	elseif metres >= whole then
		local last = points[#points]
		return last + (last - Curve(points, #points - 1.05)).Unit * (metres - whole)
	end
	local low, high = 1, #list
	while high - low > 1 do
		local middle = (low + high) // 2
		if list[middle] <= metres then
			low = middle
		else
			high = middle
		end
	end
	return Curve(points, (low - 1 + (metres - list[low]) / (list[high] - list[low])) / FINE)
end

-- Metres swum at a second of the film.
function Paths.Metres(name: string, clock: number): number
	local ruler = rulers[name]
	local way = ruler.Way
	local seconds = clock - ruler.Start - way.From
	if way.Rest then
		-- It gathers speed within a second.
		local since = math.max(seconds - way.Rest, 0)
		seconds = since - 0.9 * (1 - math.exp(-since / 0.9))
	end
	return seconds * way.Speed
end

-- Where an animal is, looking along -Z, and how sharply its way turns: radians a metre, to the right and up.
-- Nil in every other shot.
function Paths.Place(name: string, clock: number): (CFrame?, number, number)
	local ruler = rulers[name]
	if ruler == nil or clock < ruler.Start or clock >= ruler.Finish then
		return nil, 0, 0
	end
	local way = ruler.Way
	local at = Paths.Metres(name, clock)
	local reach = way.Size * 0.45
	local here, ahead, behind = Along(ruler, at), Along(ruler, at + reach), Along(ruler, at - reach)
	local frame = CFrame.lookAt(here, here + (ahead - behind))
	local to, from = (ahead - here).Unit, (here - behind).Unit
	local change = frame:VectorToObjectSpace(to - from) / reach
	-- Speed squared times the turn is what pulls it outward, and it leans against that.
	local lean = math.clamp(change.X * way.Lean * way.Speed, -0.9, 0.9)
	return frame * CFrame.Angles(0, 0, -lean), change.X, change.Y
end

return Paths
