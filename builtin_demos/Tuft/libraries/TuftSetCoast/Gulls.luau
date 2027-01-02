--!strict
-- White gulls that ride the wind along the cliffs. They are what tells how large the cliffs are.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Gulls = {}

-- A gull goes round `Middle` at `Far` metres, once in `Round` seconds, from the part `Start` of its way.
export type Flight = { Middle: Vector3, Far: number, Round: number, Start: number }
type Gull = { Flight: Flight, Body: BasePart, Wings: { BasePart }, Rest: { CFrame } }

local gulls: { [number]: { Gull } } = {}

local WHITE, GREY, BLACK = Vector3.new(1, 1, 1), Vector3.new(0.5, 0.53, 0.58), Vector3.new(0.05, 0.05, 0.06)

local function bodyShape(): Shapes.Shape
	local b = Shapes.New(128)
	Shapes.Tube(b, {
		{ At = Vector3.new(0, 0.02, -0.27), Radius = 0.008 },
		{ At = Vector3.new(0, 0.02, -0.21), Radius = 0.04 },
		{ At = Vector3.new(0, 0, -0.1), Radius = 0.07 },
		{ At = Vector3.new(0, 0, 0.06), Radius = 0.065 },
		{ At = Vector3.new(0, 0.01, 0.2), Radius = 0.03 },
		{ At = Vector3.new(0, 0.01, 0.33), Radius = 0.012 },
	}, { Sides = 8, Close = true, Colour = WHITE, Paint = function(): (number, number)
		return -2, 0
	end })
	return Shapes.Finish(b, "GullBody", true)
end

-- A wing from the shoulder out to the right (+X), swept back and black at the tip, seen from both sides.
local function wingShape(side: number): Shapes.Shape
	local b = Shapes.New(32)
	local rows = {
		{ 0.04, -0.09, 0.09, 0, WHITE },
		{ 0.3, -0.14, 0.05, 0.03, GREY },
		{ 0.52, -0.09, 0.07, 0.02, GREY },
		{ 0.72, 0.06, 0.13, -0.02, BLACK },
	}
	for face = 0, 1 do
		local first = b.Count
		for _, row in rows :: { any } do
			for edge = 2, 3 do
				Shapes.Point(b, Vector3.new(row[1] * side, row[4] - face * 0.006, row[edge]), Vector3.yAxis * (1 - 2 * face), 0, 0, row[5])
				Shapes.Row(b, 0, -2, 0, 0, 0)
			end
		end
		for index = 0, #rows - 2 do
			local a = first + index * 2
			if (face == 0) == (side > 0) then
				Shapes.Triangle(b, a, a + 1, a + 2)
				Shapes.Triangle(b, a + 1, a + 3, a + 2)
			else
				Shapes.Triangle(b, a, a + 2, a + 1)
				Shapes.Triangle(b, a + 1, a + 2, a + 3)
			end
		end
	end
	return Shapes.Finish(b, `GullWing{side}`)
end

-- Gulls that fly in one shot, in the space of `at`.
function Gulls.Build(shot: number, flights: { Flight }, at: CFrame, parent: Instance)
	local material = Skins.Make({ Skin = "Canvas", Metres = 4, Tint = Color3.new(1.45, 1.8, 2.7), Relief = 0, Patches = 0, Points = true })
	local body, right, left = bodyShape(), wingShape(1), wingShape(-1)
	local flock = {}
	for _, flight in flights do
		local gull: Gull = { Flight = { Middle = at:PointToWorldSpace(flight.Middle), Far = flight.Far, Round = flight.Round, Start = flight.Start }, Body = nil :: any, Wings = {}, Rest = {} }
		for index, shape in { body, right, left } do
			-- A part's own middle is not the shape's zero.
			local part = Shapes.Part("Gull", shape, material, CFrame.identity, parent, Vector3.one * 1.6)
			gull.Rest[index] = part.CFrame
			-- A dark speck that slides over the sea is no gull to the eye.
			part.CastShadow = false
			-- It jumps to the beginning of its round when the shot begins.
			part:SetAttribute("OnCut", true)
			if index == 1 then
				gull.Body = part
			else
				gull.Wings[index - 1] = part
			end
		end
		table.insert(flock, gull)
	end
	gulls[shot] = flock
end

function Gulls.Step(shot: number, seconds: number)
	for index, gull in gulls[shot] or {} do
		local flight = gull.Flight
		local turn = (seconds / flight.Round + flight.Start) * 2 * math.pi
		local at = flight.Middle + Vector3.new(math.cos(turn) * flight.Far, math.sin(turn * 2 + index) * 0.8, math.sin(turn) * flight.Far)
		local ahead = Vector3.new(-math.sin(turn), 0.05 * math.cos(turn * 2 + index), math.cos(turn)) * math.sign(flight.Round)
		-- Banked into the turn; three strokes, then a glide.
		local frame = CFrame.lookAlong(at, ahead) * CFrame.Angles(0, 0, -0.35 * math.sign(flight.Round))
		local beat = seconds * 2.6 + index * 0.7
		local work = math.clamp(math.sin(beat * 0.9 + index) * 3, 0, 1)
		local lift = 0.16 + 0.55 * work * math.sin(beat * 2 * math.pi)
		gull.Body.CFrame = frame * gull.Rest[1]
		gull.Wings[1].CFrame = frame * CFrame.Angles(0, 0, lift) * gull.Rest[2]
		gull.Wings[2].CFrame = frame * CFrame.Angles(0, 0, -lift) * gull.Rest[3]
	end
end

return Gulls
