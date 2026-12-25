--!strict
-- What Tuft can wear: a leather backpack with a rolled mat, and a glider, a crescent of canvas over a
-- woven basket. Both are skinned meshes: the pack to Tuft's own joints, the glider to four of its own.

local Shape = require(script.Parent.Shape)

local Wear = {}

type Weights = Shape.Weights

-- What `TuftGear` paints. The numbers are read there.
local Kind = { Leather = 0, Strap = 1, Brass = 2, Mat = 3, Rope = 4, Canvas = 5, Wood = 6, Wicker = 7, Cloth = 8 }

local function Mix(a: number, b: number, t: number): number
	return a + (b - a) * t
end

local function Only(joint: string): (at: Vector3, along: number) -> Weights
	return function()
		return { [joint] = 1 }
	end
end

-- A box with round edges: `square` is 2 for a ball and more for a box.
local function Pillow(kind: number, centre: Vector3, half: Vector3, square: number, skin: (Vector3, number) -> Weights): Shape.Patch
	local function Bent(x: number): number
		return math.sign(x) * math.abs(x) ^ (2 / square)
	end
	return Shape.Lathe("Pillow", 32, 18, kind, skin, function(turn, rise)
		local angle, tilt = turn * 2 * math.pi, (rise - 0.5) * math.pi
		return centre
			+ half
				* Vector3.new(
					Bent(math.cos(tilt)) * Bent(math.cos(angle)),
					Bent(math.sin(tilt)),
					Bent(math.cos(tilt)) * Bent(math.sin(angle))
				)
	end)
end

-- A band `wide` across that lies on a line of points, each with its way out.
local function Band(kind: number, rows: number, wide: number, thick: number, line: (along: number) -> (Vector3, Vector3), skin: (Vector3, number) -> Weights): Shape.Patch
	-- A whole ring shares its place on the line, and the line can be dear to ask.
	local asked, at, out, side = -1, Vector3.zero, Vector3.zero, Vector3.zero
	return Shape.Lathe("Band", 12, rows, kind, skin, function(turn, rise)
		if rise ~= asked then
			asked = rise
			at, out = line(rise)
			local ahead = (line(math.min(rise + 0.01, 1)) - (line(math.max(rise - 0.01, 0)))).Unit
			side = ahead:Cross(out).Unit
		end
		local angle = turn * 2 * math.pi
		local across, up = math.cos(angle), math.sin(angle)
		-- Flat, with round edges.
		return at + side * math.sign(across) * math.abs(across) ^ 0.35 * wide / 2 + out * math.sign(up) * math.abs(up) ^ 0.6 * thick / 2
	end)
end

local function Rod(kind: number, from: Vector3, to: Vector3, radius: number, round: number, rows: number, skin: (Vector3, number) -> Weights): Shape.Patch
	local ahead = (to - from).Unit
	local flat = if math.abs(ahead.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis
	local side = ahead:Cross(flat).Unit
	local up = side:Cross(ahead).Unit
	return Shape.Lathe("Rod", round, rows, kind, skin, function(turn, rise)
		-- The first and last ring close the ends.
		local inner = math.clamp((rise * rows - 1) / math.max(rows - 2, 1), 0, 1)
		local wide = if rise <= 0 or rise >= 1 then 0 else radius
		local angle = turn * 2 * math.pi
		return from:Lerp(to, inner) + side * math.cos(angle) * wide + up * math.sin(angle) * wide
	end)
end

-- --- the backpack --------------------------------------------------------------

function Wear.Backpack(): { Shape.Patch }
	local made: { Shape.Patch } = {}
	local function Add(patch: Shape.Patch, stitches: number?): Shape.Patch
		patch.Stitches = stitches
		table.insert(made, patch)
		return patch
	end
	local chest = Only("Chest")
	local middle = Vector3.new(0, 0.385, 0.247)
	Add(Pillow(Kind.Leather, middle, Vector3.new(0.106, 0.112, 0.062), 5, chest))
	-- The flap: over the top and two thirds down the back. A centimetre lies between it and what is under it, or the
	-- bag cuts through far from the middle of the world, where places are not that fine.
	Add(Pillow(Kind.Strap, middle + Vector3.new(0, 0.052, 0.004), Vector3.new(0.118, 0.071, 0.067), 5, chest))
	for _, side in { -1, 1 } do
		Add(Pillow(Kind.Leather, middle + Vector3.new(0.118 * side, -0.045, 0), Vector3.new(0.026, 0.05, 0.043), 4, chest))
		Add(Pillow(Kind.Strap, middle + Vector3.new(0.12 * side, -0.005, 0), Vector3.new(0.034, 0.016, 0.051), 4, chest))
		-- Two belts that hold the flap, each with a buckle.
		local x = 0.052 * side
		Add(
			Band(Kind.Leather, 20, 0.017, 0.005, function(along)
				local drop = math.clamp(along * 1.25 - 0.25, 0, 1)
				local back = 0.07 + 0.003 * math.sin(math.pi * drop)
				if along < 0.2 then
					local over = along / 0.2
					return middle + Vector3.new(x, 0.122, 0.02 + 0.03 * over), Vector3.yAxis
				end
				local bend = math.clamp((along - 0.2) / 0.12, 0, 1)
				return middle + Vector3.new(x, 0.122 - 0.012 * bend - 0.155 * drop, 0.05 + (back - 0.047) * bend), Vector3.new(0, 1 - bend, bend + 0.001).Unit
			end, chest),
			14
		)
		for _, bar in {
			{ Vector3.new(-0.013, 0.01, 0), Vector3.new(0.013, 0.01, 0) },
			{ Vector3.new(-0.013, -0.01, 0), Vector3.new(0.013, -0.01, 0) },
			{ Vector3.new(-0.012, 0.011, 0), Vector3.new(-0.012, -0.011, 0) },
			{ Vector3.new(0.012, 0.011, 0), Vector3.new(0.012, -0.011, 0) },
		} do
			local buckle = middle + Vector3.new(x, -0.024, 0.0785)
			Add(Rod(Kind.Brass, buckle + bar[1], buckle + bar[2], 0.0026, 8, 4, chest))
		end
		-- The strap: over the shoulder, down the chest and back under the arm.
		Add(
			Band(Kind.Strap, 56, 0.034, 0.009, function(along)
				local at, out = Shape.StrapAt(along, side)
				-- Clear of the coat, which is longer behind. Tuft has no neck to lead it round: it goes in under
				-- the chin and comes out behind the shoulder.
				local under = math.min(math.clamp((along - 0.1) / 0.07, 0, 1), math.clamp((0.46 - along) / 0.05, 0, 1))
				local behind = 0.014 * math.clamp(math.abs(along - 0.5) / 0.15 - 2, 0, 1)
				behind += 0.008 * math.sqrt(math.clamp(math.max(1 - along / 0.16, (along - 0.72) / 0.14), 0, 1))
				local far = Mix(0.026 + behind, -0.08, under * under * (3 - 2 * under))
				-- Both ends go into the pack.
				local inside = math.max(1 - along / 0.12, (along - 0.88) / 0.12, 0)
				return at + out * far + Vector3.new(-0.05 * side * inside, 0, 0.02 * inside), out
			end, function(at)
				-- It hangs on the chest, and does not follow the head where it goes under the chin.
				return Shape.BodySkin(Vector3.new(at.X, math.min(at.Y, 0.46), at.Z))
			end),
			40
		)
		local brace, out = Shape.StrapAt(0.53, side)
		Add(Pillow(Kind.Brass, brace + out * 0.032, Vector3.new(0.021, 0.014, 0.007), 4, function(at)
			return Shape.BodySkin(at)
		end))
	end
	-- The mat rides on top, tied down twice.
	local roll = middle + Vector3.new(0, 0.158, 0.012)
	Add(Rod(Kind.Mat, roll - Vector3.new(0.135, 0, 0), roll + Vector3.new(0.135, 0, 0), 0.04, 22, 14, chest))
	for _, side in { -1, 1 } do
		Add(Shape.Lathe("Tie", 20, 8, Kind.Strap, chest, function(turn, rise)
			local round, across = turn * 2 * math.pi, rise * 2 * math.pi
			local far = 0.0415 + math.cos(across) * 0.0035
			return roll + Vector3.new(0.052 * side + math.sin(across) * 0.008, math.sin(round) * far, math.cos(round) * far)
		end))
	end
	-- An acorn on a cord, for luck.
	local cord = middle + Vector3.new(0.1, -0.02, 0.058)
	Add(Rod(Kind.Rope, cord, cord - Vector3.new(0, 0.045, -0.006), 0.0022, 6, 5, chest), 8)
	Add(Shape.Ball("Acorn", Kind.Brass, cord - Vector3.new(0, 0.062, -0.007), Vector3.new(0.0115, 0.0165, 0.0115), "Chest", 14, 10))
	Add(Shape.Ball("AcornCap", Kind.Wood, cord - Vector3.new(0, 0.053, -0.007), Vector3.new(0.0135, 0.0085, 0.0135), "Chest", 14, 8))
	return made
end

-- --- the glider -----------------------------------------------------------------

-- Its joints, all in the space of the ground between Tuft's feet.
Wear.GliderJoints = {
	{ Name = "Basket", At = Vector3.new(0, 0.2, 0) },
	{ Name = "Wing", At = Vector3.new(0, 1.55, 0) },
	{ Name = "TipL", At = Vector3.new(-1.15, 1.75, 0) },
	{ Name = "TipR", At = Vector3.new(1.15, 1.75, 0) },
}
Wear.GliderSlots = {} :: { [string]: number }
for index, joint in Wear.GliderJoints do
	Wear.GliderSlots[joint.Name] = index - 1
end
-- The glider is wider than Tuft and needs a larger box.
Wear.GLIDER_HALF = 2.9

-- Where the glider's joints are at a moment: the wing leads and the basket swings under it.
function Wear.PoseGlider(seconds: number): { CFrame }
	local slow = 2 * math.pi * seconds / 3
	local lift = 0.02 * math.sin(slow * 2)
	local roll = math.rad(2.6 * math.sin(slow))
	local pitch = math.rad(1.8 * math.sin(slow + 1.1))
	local hang, tip = Wear.GliderJoints[2].At, Wear.GliderJoints[4].At
	local wing = CFrame.new(0.025 * math.sin(slow), hang.Y + lift, 0) * CFrame.Angles(pitch, 0, roll)
	local frames = { CFrame.new(0, 0.2, 0) * CFrame.Angles(math.rad(1.2 * math.sin(slow + 0.5)), 0, 0), wing }
	for _, side in { -1, 1 } do
		-- The tips bend up when the wing drops and shake a little on the wind.
		local bend = math.rad(side * (3.5 * math.sin(slow * 2 - 2.2) + 0.9 * math.sin(seconds * 9 + side)))
		table.insert(frames, wing * CFrame.new(tip.X * side, tip.Y - hang.Y, 0) * CFrame.Angles(0, 0, bend))
	end
	return frames
end

-- Half the wing, tip to middle, and how deep the cloth is in the middle.
local SPAN, DEEP = 2.45, 1.45
-- The cloth leans: its back edge hangs lower than its front, so whoever flies behind looks onto it.
local LEAN = math.rad(22)
local BACK, OUT = Vector3.new(0, -math.sin(LEAN), math.cos(LEAN)), Vector3.new(0, math.cos(LEAN), math.sin(LEAN))
-- Bays of cloth, with a batten between each two. The shader draws its seams by the same number.
local BAYS = 10

-- The front edge at `side` from -1 to 1, and how deep the cloth is there: broad in the middle, a point at
-- each tip, and the tips swept up and back.
local function EdgeAt(side: number): (Vector3, number)
	local far = math.abs(side)
	return Vector3.new(side * SPAN, 1.77 + 0.4 * far ^ 2.1, -0.6 + 0.5 * far * far), DEEP * math.max(1 - far ^ 1.55, 0) ^ 0.9 + 0.015
end

-- The wing: `along` from the left tip to the right one, `chord` from the front edge to the back. The wind
-- fills it, and each bay of cloth a little more between its battens.
local function WingAt(along: number, chord: number): Vector3
	local front, deep = EdgeAt(along * 2 - 1)
	local slack = math.abs(math.sin(along * BAYS * math.pi))
	local belly = 0.2 * math.sin(math.pi * math.clamp(chord, 0, 1) ^ 0.8) * deep / DEEP + 0.022 * slack * math.min(chord * 3, 1) * math.min(deep, 1)
	return front + BACK * (deep * chord * (1 - 0.022 * slack * chord)) + OUT * belly
end

local function WingSkin(at: Vector3): Weights
	local tip = Shape.Smooth(0.5, 2.1, math.abs(at.X))
	return { Wing = 1 - tip, [if at.X < 0 then "TipL" else "TipR"] = tip }
end

function Wear.Glider(): { Shape.Patch }
	local made: { Shape.Patch } = {}
	local function Add(patch: Shape.Patch, stitches: number?)
		patch.Stitches = stitches
		table.insert(made, patch)
	end
	local function Wing(at: Vector3): Weights
		return WingSkin(at)
	end
	-- One sheet goes over the front edge and back under, so both faces are there.
	local canvas = Shape.Lathe("Canvas", 32, BAYS * 10, Kind.Canvas, Wing, function(turn: number, rise: number): Vector3
		local over = if turn < 0.5 then turn * 2 else 2 - turn * 2
		return WingAt(rise, over) + OUT * ((if turn < 0.5 then 0.0035 else -0.0035) * math.min(math.min(over, 1 - over) * 12, 1))
	end)
	-- How free the cloth is to flutter: not at the front, most at the back edge, and little near the tips.
	canvas.Loose = function(at: Vector3): number
		local front, deep = EdgeAt(at.X / SPAN)
		return Shape.Smooth(0.45, 1, (at.Z - front.Z) / (deep * BACK.Z)) * math.min(deep, 1)
	end
	Add(canvas)
	-- The battens show on both faces and end in a knot at each edge. The one in the middle is the keel.
	for index = 1, BAYS - 1 do
		local along = index / BAYS
		local keel = index * 2 == BAYS
		local thick = if keel then 0.034 else 0.021
		Add(Band(Kind.Wood, 18, thick, thick, function(t: number): (Vector3, Vector3)
			return WingAt(along, -0.01 + (if keel then 1.05 else 1.02) * t), OUT
		end, Wing))
		for _, chord in { 0, 1 } do
			local at, wide = WingAt(along, chord), if keel then 0.027 else 0.02
			Add(Shape.Lathe("Knot", 8, 6, Kind.Rope, Wing, function(turn: number, rise: number): Vector3
				local angle, tilt = turn * 2 * math.pi, (rise - 0.5) * math.pi
				return at + Vector3.new(math.cos(tilt) * math.cos(angle), math.sin(tilt), math.cos(tilt) * math.sin(angle)) * wide
			end), 9)
		end
	end
	-- A cord over the cloth, from tip to tip.
	Add(Band(Kind.Rope, BAYS * 6, 0.017, 0.017, function(t)
		return WingAt(0.03 + 0.94 * t, 0.45) + OUT * 0.01, OUT
	end, Wing), 160)
	-- A spar along the front.
	Add(Band(Kind.Wood, 90, 0.03, 0.03, function(t)
		return WingAt(0.002 + 0.996 * t, 0), OUT
	end, Wing))

	-- The basket: a woven wall, a floor, two thick rims and a red blanket over the back rim.
	local basket = Only("Basket")
	local function Wall(y: number): number
		return 0.24 + 0.075 * Shape.Smooth(-0.04, 0.24, y)
	end
	Add(Shape.Lathe("Basket", 48, 22, Kind.Wicker, basket, function(turn, rise)
		local angle = turn * 2 * math.pi
		-- Up the outside and down the inside, with the bottom closed.
		local y, wide
		if rise < 0.5 then
			y = -0.045 + 0.285 * math.clamp(rise * 2 * 1.12 - 0.12, 0, 1)
			wide = if rise <= 0 then 0 else Wall(y)
		else
			y = -0.03 + 0.27 * math.clamp((1 - rise) * 2 * 1.12 - 0.12, 0, 1)
			wide = if rise >= 1 then 0 else Wall(y) - 0.016
		end
		return Vector3.new(math.cos(angle) * wide, y, math.sin(angle) * wide * 0.94)
	end))
	local rims: { { number } } = { { 0.24, 0.015 }, { -0.035, 0.012 } }
	for _, rim in rims do
		Add(Shape.Lathe("BasketRim", 56, 10, Kind.Rope, basket, function(turn, rise)
			local round, across = turn * 2 * math.pi, rise * 2 * math.pi
			local far = Wall(rim[1]) - 0.006 + math.cos(across) * rim[2]
			return Vector3.new(math.cos(round) * far, rim[1] + math.sin(across) * rim[2], math.sin(round) * far * 0.94)
		end), 0)
	end
	Add(Shape.Lathe("Blanket", 14, 26, Kind.Cloth, basket, function(turn, rise)
		local round, across = math.rad(28 + 124 * rise), turn * 2 * math.pi
		local far = Wall(0.24) - 0.006 + math.cos(across) * (0.03 + 0.004 * math.sin(rise * 30))
		local hang = if math.sin(across) < 0 then 0.075 + 0.012 * math.sin(rise * 21) else 0.024
		return Vector3.new(math.cos(round) * far, 0.24 + math.sin(across) * hang, math.sin(round) * far * 0.94)
	end))

	-- Six ropes. Their upper ends go with the wing and their lower ends with the basket.
	for _, side in { -1, 1 } do
		for _, rope in { { 1, 0.03, -0.5 }, { 2, 0.5, 0.0 }, { 1, 0.97, 0.5 } } do
			-- Each is tied to a batten, so many from the middle.
			local top = WingAt(0.5 + side * rope[1] / BAYS, rope[2])
			local round = rope[3] * 1.3
			local foot = Vector3.new(side * math.cos(round) * 0.312, 0.235, math.sin(round) * 0.293)
			Add(Rod(Kind.Rope, foot, top, 0.0105, 7, 14, function(at, along)
				local up = Shape.Smooth(0, 1, along)
				local weights = WingSkin(top)
				for name, weight in weights do
					weights[name] = weight * up
				end
				weights.Basket = 1 - up
				return weights
			end), 60)
		end
	end
	return made
end

return Wear
