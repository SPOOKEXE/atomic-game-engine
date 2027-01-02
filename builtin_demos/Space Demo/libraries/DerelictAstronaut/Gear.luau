--!strict
-- The hard parts of the suit: rings, ribs, pads, helmet, packs, boots, wrist unit and torch.

local Cloth = require(script.Parent.Cloth)
local Rig = require(script.Parent.Rig)
local Screen = require(script.Parent.Screen)
local Sheet = require(script.Parent.Sheet)
local Suit = require(script.Parent.Suit)
local Surfaces = Suit.Surfaces

local Gear = {}

-- The blue ring, the ribbed cuff and the knuckle pads of one hand.
function Gear.Wrist(sheet: Sheet.Sheet, side: Rig.Side)
	local index = Rig.Index
	local shoulder = Rig.Built[index[side .. "ShoulderMid"]]
	local length = Rig.UPPER_ARM + Rig.FOREARM
	-- Up along this frame is down the arm.
	local ring = shoulder * CFrame.new(0, 0, -(Cloth.SLEEVE_END - 0.009)) * CFrame.Angles(-math.pi / 2, 0, 0)
	local ending = { index[side .. "ForearmEnd"], 1 }
	Sheet.Lathe(sheet, ring, {
		{ 0.044, -0.004 }, { 0.0505, -0.004 }, { 0.0525, -0.002 }, { 0.0525, 0.002 }, { 0.0525, 0.002 }, { 0.0505, 0.003 },
	}, 32, Surfaces.Steel, ending, { Dirt = 0.4 })
	Sheet.Lathe(sheet, ring, {
		{ 0.0505, 0.003 }, { 0.0535, 0.0034 }, { 0.0545, 0.0045 }, { 0.0545, 0.0045 }, { 0.0545, 0.0165 }, { 0.0545, 0.0165 }, { 0.0535, 0.0178 },
		{ 0.0505, 0.0182 },
	}, 32, Surfaces.Blue, ending, { Dirt = 0.25 })
	Sheet.Lathe(sheet, ring, {
		{ 0.0505, 0.0182 }, { 0.0518, 0.0184 }, { 0.0518, 0.021 }, { 0.0518, 0.021 }, { 0.044, 0.0214 },
	}, 32, Surfaces.Steel, ending, { Dirt = 0.4 })
	-- A latch and four bolts, so the turn of the ring can be seen.
	for turn = 0, 3 do
		local at = ring * CFrame.Angles(0, math.rad(20 + 90 * turn), 0) * CFrame.new(0.0545, 0.0105, 0)
		if turn == 1 then
			Sheet.Box(sheet, at, Vector3.new(0.007, 0.0125, 0.022), 0.0016, Surfaces.Blue, ending, { Dirt = 0.6 })
			Sheet.Box(sheet, at * CFrame.new(0.0035, 0, 0), Vector3.new(0.003, 0.006, 0.014), 0.001, Surfaces.Steel, ending)
		else
			Sheet.Box(sheet, at, Vector3.new(0.003, 0.008, 0.009), 0.001, Surfaces.Steel, ending)
		end
	end

	-- Ribs that take the bend of the wrist.
	local from, to = Cloth.SLEEVE_END + 0.01, length + 0.002
	local ribs: Sheet.Profile = {}
	local RIBS, STEPS = 6, 4
	for step = 0, RIBS * STEPS do
		local share = step / (RIBS * STEPS)
		-- The last rib goes in under the glove's hem.
		local wide = 0.0465 - 0.002 * share - 0.009 * math.clamp((share - 0.8) / 0.2, 0, 1)
		table.insert(ribs, { wide - 0.0042 * math.abs(math.cos(share * RIBS * math.pi)) ^ 1.6, from + (to - from) * share })
	end
	table.insert(ribs, { 0.028, to + 0.001 })
	local cuff = shoulder * CFrame.Angles(-math.pi / 2, 0, 0)
	Sheet.Lathe(sheet, cuff, ribs, 22, Surfaces.Rubber, function(along)
		return Cloth.Carried({
			{ from + 0.005, side .. "ForearmEnd" },
			{ length - 0.014, side .. "WristMid" },
			{ length + 0.006, side .. "Hand" },
		}, along)
	end, { Dirt = 0.7, Squash = 0.95 })

	-- Rubber pads over the knuckles, sunk in the glove. The shader sews a welt round each.
	-- The thumb has a longer one down its first bone, where a hand on a stick turns it to the eyes.
	for number = 1, 5 do
		local finger = Rig.FINGERS[number]
		local base = Rig.Built[index[side .. finger.Name .. "1"]]
		local wide = finger.Radii[1] * Suit.PAD_WIDTH
		local on = { index[side .. "Hand"], 1 }
		local pad = base * CFrame.new(0, 0.0197 - finger.Base.Y * 0.7, 0.016) * CFrame.Angles(math.rad(-3), 0, 0)
		local long = 0.0235
		if number == 1 then
			on = { index[side .. "Thumb1"], 1 }
			pad = base * CFrame.new(0, finger.Radii[1] + 0.0046, -Suit.THUMB_PAD) * CFrame.Angles(math.rad(-12), 0, 0)
			long = 0.028
		end
		Sheet.Box(sheet, pad, Vector3.new(wide, 0.0085, long), 0.004, Surfaces.Rubber, on, { Dirt = 1, Taper = 0.9, Sunk = true })
	end
end

local TAU = 2 * math.pi

-- A round knob or fitting: `radius`, `height`, a small round at the rim. Its axis is Y of `frame`.
local function Knob(sheet: Sheet.Sheet, frame: CFrame, radius: number, height: number, surface: number, skin: Sheet.Skin, sides: number?, dirt: number?)
	local round = math.min(radius, height) * 0.22
	Sheet.Lathe(sheet, frame, {
		{ radius, 0 },
		{ radius, height - round },
		{ radius - round, height },
		{ radius - round, height },
		{ 0.0001, height },
	}, sides or 12, surface, skin, { Dirt = dirt or 0.2 })
end

-- A wheel with teeth to turn it by: `teeth` round the rim, `deep` metres each. Its axis is Y.
local function Cog(sheet: Sheet.Sheet, frame: CFrame, radius: number, height: number, teeth: number, deep: number, surface: number, skin: Sheet.Skin)
	local columns = teeth * 2
	local first = sheet.Count
	for row = 0, 2 do
		local up = if row == 0 then 0 else height
		for column = 0, columns - 1 do
			local angle = column / columns * TAU
			local reach = if row == 2 then 0.0001 elseif column % 2 == 0 then radius else radius - deep
			local at = Vector3.new(math.cos(angle) * reach, up, -math.sin(angle) * reach)
			local out = Vector3.new(math.cos(angle), if row == 1 then 0.6 else 0, -math.sin(angle)).Unit
			Sheet.Add(sheet, frame:PointToWorldSpace(at), frame:VectorToWorldSpace(if row == 2 then Vector3.yAxis else out), surface, skin, at, 0, if column % 2 == 0 then 1 else 0.45, 0.4)
		end
	end
	Sheet.Join(sheet, first, 3, columns, true)
end

-- A flat piece of the wrist picture. The print's right is -Z of `frame`, its top is -X, it faces +Y.
-- `over` is the third number of its place: 1 for red under the ink.
local function Decal(sheet: Sheet.Sheet, frame: CFrame, wide: number, tall: number, from: Vector2, to: Vector2, surface: number, skin: Sheet.Skin, over: number?)
	local first = sheet.Count
	for row = 0, 1 do
		for column = 0, 1 do
			local at = frame * CFrame.new((row - 0.5) * tall, 0, (0.5 - column) * wide)
			local place = Vector3.new(if column == 0 then from.X else to.X, if row == 0 then from.Y else to.Y, over or 0)
			Sheet.Add(sheet, at.Position, frame.UpVector, surface, skin, place)
		end
	end
	Sheet.Join(sheet, first, 2, 2, false, true)
end

-- A ring with a round section, as a hose clamp or a metal eye. Its axis is Y of `frame`.
local function Eye(sheet: Sheet.Sheet, frame: CFrame, radius: number, thick: number, surface: number, skin: Sheet.Skin)
	local profile: Sheet.Profile = {}
	for step = 0, 5 do
		local angle = step / 5 * TAU
		table.insert(profile, { radius + math.cos(angle) * thick, math.sin(angle) * thick })
	end
	Sheet.Lathe(sheet, frame, profile, 16, surface, skin, { Dirt = 0.3 })
end

-- A frame whose Y looks along `way`.
local function Facing(at: Vector3, way: Vector3): CFrame
	return CFrame.lookAt(at, at + way) * CFrame.Angles(-math.pi / 2, 0, 0)
end

-- The helmet: a painted shell drawn in rings round the way it looks, so the edge of the visor is
-- one clean line, with the gold visor set in it. Turns on the neck ring with the joint `Head`.
function Gear.Helmet(sheet: Sheet.Sheet)
	local head = { Rig.Index.Head, 1 }
	local chest = { Rig.Index.Chest, 1 }
	local middle = Rig.Built[Rig.Index.Head].Position + Vector3.new(0, 0.018, 0)
	-- How far from straight ahead the visor reaches, for a turn round that line.
	local function EdgeOf(turn: number): number
		local across, up = math.abs(math.cos(turn)), math.sin(turn)
		local tall = if up > 0 then math.rad(47) else math.rad(41)
		local wide = math.rad(76)
		local power = 2.7
		return ((across / wide) ^ power + (math.abs(up) / tall) ^ power) ^ (-1 / power)
	end
	local function Way(turn: number, off: number): Vector3
		local s = math.sin(off)
		return Vector3.new(s * math.cos(turn), s * math.sin(turn), -math.cos(off))
	end
	local SCALE = Vector3.new(0.91, 0.965, 0.98)
	local AROUND = 50
	local function Rings(rows: { { number } }, surface: number, dirt: number)
		local first = sheet.Count
		for _, row in rows do
			for column = 0, AROUND - 1 do
				local turn = column / AROUND * TAU
				local edge = EdgeOf(turn)
				-- A row is a share of the way from the edge to straight back (or ahead, below zero).
				local off = if row[1] >= 0 then edge + (math.pi - edge) * row[1] else edge * (1 + row[1])
				off += row[3] or 0
				local at = Way(turn, off) * row[2] * SCALE
				-- The fourth number of a row is dirt of its own. The shell is two halves that meet
				-- behind the hinges, and the shader draws that seam.
				Sheet.Add(sheet, middle + at, at.Unit, surface, head, at, 0, 1, row[4] or dirt, if surface == Surfaces.Shell then at.Z - 0.05 else nil)
			end
		end
		Sheet.Join(sheet, first, #rows, AROUND, true)
		Sheet.GridNormals(sheet, first, #rows, AROUND, true)
	end
	local visor = {}
	for step = 0, 9 do
		table.insert(visor, { -0.9999 + step / 9 * 0.9999, 0.1535, 0.012 * step / 9 })
	end
	Rings(visor, Surfaces.Visor, 0.05)
	-- The dark seal, then the lip of the shell, then the shell.
	Rings({ { 0, 0.151, -0.01 }, { 0, 0.1585, -0.008 }, { 0, 0.1605, 0.004 }, { 0, 0.159, 0.022 } }, Surfaces.Rubber, 0.4)
	Rings({ { 0, 0.156, 0.016, 1 }, { 0, 0.1655, 0.018, 0.75 }, { 0, 0.1675, 0.026 }, { 0, 0.1675, 0.07 }, { 0, 0.1662, 0.082, 0.6 }, { 0, 0.162, 0.086, 1 } }, Surfaces.Shell, 0.35)
	local shell = { { 0, 0.159, 0.08, 1 } }
	for step = 0, 12 do
		table.insert(shell, { (step / 12) ^ 1.1 * 0.9995, 0.162, 0.088 * (1 - step / 12), if step == 0 then 0.95 else 0.3 })
	end
	Rings(shell, Surfaces.Shell, 0.3)

	-- Hinges of the visor, lamps on both temples, a ridge over the crown.
	for _, sign in { -1, 1 } do
		local hinge = Facing(middle + Vector3.new(sign * 0.144, 0.008, 0.012), Vector3.new(sign, 0.02, 0))
		Knob(sheet, hinge, 0.03, 0.014, Surfaces.Shell, head, 24, 0.5)
		Knob(sheet, hinge * CFrame.new(0, 0.012, 0), 0.017, 0.007, Surfaces.Steel, head, 16, 0.4)
		Sheet.Box(sheet, hinge * CFrame.new(0, 0.02, 0), Vector3.new(0.022, 0.004, 0.005), 0.001, Surfaces.Plastic, head)
		local lamp = CFrame.new(middle + Vector3.new(sign * 0.127, 0.094, -0.026)) * CFrame.Angles(math.rad(-4), sign * math.rad(-5), sign * math.rad(-38))
		Sheet.Box(sheet, lamp, Vector3.new(0.046, 0.04, 0.078), 0.006, Surfaces.Plastic, head, { Dirt = 0.4 })
		Sheet.Box(sheet, lamp * CFrame.new(0, 0.021, 0.004), Vector3.new(0.03, 0.006, 0.05), 0.002, Surfaces.Shell, head, { Dirt = 0.4 })
		for _, off in { -0.011, 0.011 } do
			local eye = lamp * CFrame.new(off, 0, -0.036) * CFrame.Angles(-math.pi / 2, 0, 0)
			Knob(sheet, eye, 0.0098, 0.006, Surfaces.Steel, head, 14)
			Knob(sheet, eye * CFrame.new(0, 0.002, 0), 0.0078, 0.005, Surfaces.Lamp, head, 12, 0)
		end
	end
	local ridge = {}
	for step = 0, 12 do
		local angle = math.rad(62 + step / 12 * 100)
		table.insert(ridge, middle + Vector3.new(0, math.sin(angle), -math.cos(angle)) * 0.1645 * SCALE)
	end
	Sheet.Ribbon(sheet, ridge, function(point)
		return (point - middle).Unit
	end, 0.036, 0.008, Surfaces.Orange, head, 0.3)

	-- Dirt along both edges of the ridge.
	for _, sign in { -1, 1 } do
		local band = sheet.Count
		for step = 0, 12 do
			local angle = math.rad(62 + step / 12 * 100)
			for column = 0, 1 do
				-- From under the ridge out over the paint, counted the way that faces out.
				local aside = if (column == 0) == (sign < 0) then 0.018 else 0.036
				local way = Vector3.new(sign * aside / 0.163, math.sin(angle), -math.cos(angle)).Unit
				local at = way * 0.1633 * SCALE
				Sheet.Add(sheet, middle + at, way, Surfaces.Shell, head, at, 0, 1, if aside < 0.02 then 1 else 0.3, at.Z - 0.05)
			end
		end
		Sheet.Join(sheet, band, 13, 2, false)
	end

	-- The neck ring stays with the chest: steel, blue, steel, with latches.
	local neck = CFrame.new(0, 1.522, -0.006)
	Sheet.Lathe(sheet, neck, {
		{ 0.118, -0.022 }, { 0.14, -0.018 }, { 0.147, -0.012 }, { 0.147, -0.002 }, { 0.147, -0.002 }, { 0.1425, 0 },
	}, 44, Surfaces.Steel, chest, { Dirt = 0.4 })
	Sheet.Lathe(sheet, neck, {
		{ 0.1425, 0 }, { 0.1495, 0.001 }, { 0.151, 0.003 }, { 0.151, 0.003 }, { 0.151, 0.016 }, { 0.151, 0.016 }, { 0.1495, 0.018 }, { 0.143, 0.019 },
	}, 44, Surfaces.Blue, chest, { Dirt = 0.3 })
	Sheet.Lathe(sheet, neck, {
		{ 0.143, 0.019 }, { 0.1455, 0.02 }, { 0.1455, 0.027 }, { 0.1455, 0.027 }, { 0.14, 0.031 }, { 0.122, 0.031 },
	}, 44, Surfaces.Steel, chest, { Dirt = 0.4 })
	-- The soft seal between ring and helmet. It ends inside the shell, so no turn of the head opens it.
	Sheet.Lathe(sheet, neck, {
		{ 0.123, 0.0295 }, { 0.118, 0.0375 }, { 0.108, 0.039 }, { 0.084, 0.024 },
	}, 44, Surfaces.Rubber, chest, { Dirt = 0.5 })
	for turn = 0, 5 do
		local at = neck * CFrame.Angles(0, math.rad(30 + 60 * turn), 0) * CFrame.new(0.151, 0.0095, 0)
		Sheet.Box(sheet, at, Vector3.new(0.008, 0.015, 0.03), 0.002, if turn % 3 == 1 then Surfaces.Orange else Surfaces.Steel, chest)
	end
end

-- The chest pack, its hoses, the straps that hold it, and the pouches on the belt.
function Gear.Chest(sheet: Sheet.Sheet)
	local chest = { Rig.Index.Chest, 1 }
	local pack = CFrame.new(0, 1.292, -0.192) * CFrame.Angles(math.rad(4), 0, 0)
	local function On(x: number, y: number, z: number): CFrame
		return pack * CFrame.new(x, y, z)
	end
	-- The front of the pack looks along -Z; `front` turns a knob's axis that way.
	local front = CFrame.Angles(-math.pi / 2, 0, 0)
	Sheet.Box(sheet, pack, Vector3.new(0.262, 0.168, 0.09), 0.013, Surfaces.Shell, chest, { Dirt = 0.4 })
	Sheet.Box(sheet, On(0, 0.008, -0.044), Vector3.new(0.232, 0.118, 0.01), 0.004, Surfaces.Plastic, chest, { Dirt = 0.3 })
	-- A small display, a row of switches with guards, two dials and a gauge.
	Sheet.Box(sheet, On(0.052, 0.036, -0.05), Vector3.new(0.096, 0.044, 0.008), 0.003, Surfaces.Steel, chest, { Dirt = 0.4 })
	local first = sheet.Count
	for row = 0, 1 do
		for column = 0, 1 do
			local place = On(0.094 - column * 0.084, 0.02 + row * 0.032, -0.0545)
			Sheet.Add(sheet, place.Position, -pack.ZVector, Surfaces.Screen, chest, Vector3.new(0.5 + column * 0.46, 2.94 - row * 0.32, 0))
		end
	end
	Sheet.Join(sheet, first, 2, 2, false)
	for step = 0, 4 do
		local x = 0.092 - step * 0.022
		Sheet.Box(sheet, On(x, -0.012, -0.051), Vector3.new(0.014, 0.018, 0.006), 0.0015, Surfaces.Steel, chest, { Dirt = 0.3 })
		Sheet.Box(sheet, On(x, -0.008, -0.058) * CFrame.Angles(math.rad(24), 0, 0), Vector3.new(0.0055, 0.0055, 0.013), 0.0015, Surfaces.Shell, chest)
	end
	Knob(sheet, On(-0.072, 0.03, -0.049) * front, 0.026, 0.009, Surfaces.Steel, chest, 28, 0.4)
	Knob(sheet, On(-0.072, 0.03, -0.056) * front, 0.0185, 0.016, Surfaces.Rubber, chest, 12, 0.4)
	Sheet.Box(sheet, On(-0.072, 0.038, -0.0725), Vector3.new(0.003, 0.014, 0.002), 0.0008, Surfaces.Shell, chest)
	Knob(sheet, On(-0.044, -0.024, -0.049) * front, 0.0135, 0.018, Surfaces.Orange, chest, 14, 0.4)
	Knob(sheet, On(-0.09, -0.024, -0.049) * front, 0.0135, 0.014, Surfaces.Rubber, chest, 14, 0.4)
	for _, x in { -0.118, 0.118 } do
		for _, y in { -0.07, 0.07 } do
			Knob(sheet, On(x, y, -0.0435) * front, 0.005, 0.004, Surfaces.Steel, chest, 10, 0.3)
		end
	end
	Sheet.Box(sheet, On(0, -0.067, -0.044), Vector3.new(0.2, 0.012, 0.006), 0.002, Surfaces.Orange, chest, { Dirt = 0.3 })

	-- Hoses: from fittings under the pack, round the ribs to the backpack.
	local function HoseBetween(knots: { Vector3 }, radius: number, surface: number, ring: number)
		local points = Sheet.Curve(knots, 0.012)
		local function Rib(walked: number): number
			return radius * (1 + 0.07 * math.cos(walked / 0.024 * TAU))
		end
		Sheet.Hose(sheet, points, Rib, 10, surface, chest, 0.45)
		for _, pair in { { points[1], points[2] - points[1] }, { points[#points], points[#points - 1] - points[#points] } } do
			local base = Facing(pair[1], pair[2].Unit)
			Knob(sheet, base * CFrame.new(0, -0.004, 0), radius * 1.55, 0.016, ring, chest, 14, 0.3)
			Knob(sheet, base * CFrame.new(0, 0.01, 0), radius * 1.28, 0.014, Surfaces.Steel, chest, 14, 0.3)
		end
	end
	for _, sign in { -1, 1 } do
		HoseBetween({
			Vector3.new(sign * 0.082, 1.212, -0.198),
			Vector3.new(sign * 0.09, 1.165, -0.205),
			Vector3.new(sign * 0.152, 1.138, -0.172),
			Vector3.new(sign * 0.213, 1.155, -0.075),
			Vector3.new(sign * 0.222, 1.185, 0.035),
			Vector3.new(sign * 0.185, 1.21, 0.135),
		}, 0.0148, Surfaces.Rubber, if sign > 0 then Surfaces.Blue else Surfaces.Orange)
		-- The straps: up from the pack, over the shoulder, down to the backpack.
		local strap = Sheet.Curve({
			Vector3.new(sign * 0.098, 1.345, -0.196),
			Vector3.new(sign * 0.106, 1.41, -0.172),
			Vector3.new(sign * 0.118, 1.472, -0.115),
			Vector3.new(sign * 0.124, 1.507, -0.03),
			Vector3.new(sign * 0.122, 1.502, 0.05),
			Vector3.new(sign * 0.116, 1.462, 0.122),
		}, 0.018)
		Sheet.Ribbon(sheet, strap, function(point)
			return (point - Vector3.new(point.X * 0.6, 1.33, 0)).Unit
		end, 0.042, 0.007, Surfaces.Strap, chest, 0.35)
		local buckle = CFrame.lookAt(Vector3.new(sign * 0.111, 1.438, -0.155), Vector3.new(sign * 0.111, 1.47, -0.225))
		Sheet.Box(sheet, buckle, Vector3.new(0.056, 0.03, 0.01), 0.003, Surfaces.Steel, chest, { Dirt = 0.4 })
		Sheet.Box(sheet, buckle * CFrame.new(0, 0, -0.005), Vector3.new(0.032, 0.014, 0.006), 0.002, Surfaces.Plastic, chest)
	end
	-- One thin hose to the neck ring.
	HoseBetween({
		Vector3.new(-0.062, 1.384, -0.19),
		Vector3.new(-0.064, 1.43, -0.184),
		Vector3.new(-0.072, 1.474, -0.162),
		Vector3.new(-0.084, 1.506, -0.13),
	}, 0.0085, Surfaces.Rubber, Surfaces.Steel)

	-- On the belt: a buckle, two pouches, and an eye with a hook for the tether.
	local hips = { Rig.Index.Hips, 0.4, Rig.Index.Spine, 0.6 }
	Sheet.Box(sheet, CFrame.new(0, 1.063, -0.148), Vector3.new(0.07, 0.05, 0.012), 0.004, Surfaces.Steel, hips, { Dirt = 0.4 })
	Sheet.Box(sheet, CFrame.new(0, 1.063, -0.155), Vector3.new(0.038, 0.026, 0.008), 0.003, Surfaces.Plastic, hips)
	for _, sign in { -1, 1 } do
		local pouch = CFrame.new(sign * 0.142, 1.045, -0.105) * CFrame.Angles(0, sign * math.rad(-48), 0)
		Sheet.Box(sheet, pouch, Vector3.new(0.084, 0.094, 0.05), 0.012, Surfaces.Cloth, hips, { Dirt = 0.45 })
		Sheet.Box(sheet, pouch * CFrame.new(0, 0.024, -0.004), Vector3.new(0.09, 0.05, 0.054), 0.01, Surfaces.Strap, hips, { Dirt = 0.4 })
		Knob(sheet, pouch * CFrame.new(0, 0.008, -0.03) * CFrame.Angles(-math.pi / 2, 0, 0), 0.007, 0.005, Surfaces.Steel, hips, 12)
	end
	Eye(sheet, CFrame.new(0.066, 1.036, -0.158) * CFrame.Angles(math.rad(80), 0, 0), 0.017, 0.003, Surfaces.Steel, hips)
end

-- Where a tether is tied, in the frame of the hips' joint.
Gear.TETHER = Vector3.new(0.066, 0.02, -0.16)

-- The life support pack on the back.
function Gear.Backpack(sheet: Sheet.Sheet)
	local chest = { Rig.Index.Chest, 1 }
	local pack = CFrame.new(0, 1.27, 0.232)
	local function On(x: number, y: number, z: number): CFrame
		return pack * CFrame.new(x, y, z)
	end
	local out = CFrame.Angles(math.pi / 2, 0, 0)
	local function Box(x: number, y: number, z: number, size: Vector3, round: number, surface: number, dirt: number?)
		Sheet.Box(sheet, On(x, y, z), size, round, surface, chest, { Dirt = dirt or 0.35 })
	end
	local body = On(0, 0.02, 0)
	Sheet.Box(sheet, body, Vector3.new(0.36, 0.5, 0.15), 0.024, Surfaces.Shell, chest, { Dirt = 0.4, Taper = 0.94 })
	Box(0, 0.02, -0.072, Vector3.new(0.3, 0.46, 0.05), 0.012, Surfaces.Rubber, 0.4)
	-- The upper cover with its seam, a lower unit, and side tanks in clamps.
	Sheet.Box(sheet, On(0, 0.13, 0.066), Vector3.new(0.3, 0.23, 0.05), 0.014, Surfaces.Shell, chest, { Dirt = 0.3, Taper = 0.94 })
	Box(0, -0.105, 0.07, Vector3.new(0.31, 0.17, 0.045), 0.01, Surfaces.Shell, 0.5)
	Box(0, 0.006, 0.074, Vector3.new(0.3, 0.02, 0.024), 0.004, Surfaces.Orange, 0.3)
	Box(0, 0.262, 0.01, Vector3.new(0.17, 0.05, 0.1), 0.012, Surfaces.Plastic, 0.4)
	-- Dirt in the joins: round both covers and between them, round the plates and the filler cap.
	-- `flat` is how far the face goes before its edge turns away: no dirt hangs in the air there.
	local function Joined(frame: CFrame, from: Vector2, to: Vector2, reach: number, flat: Vector2, faceAt: (number) -> number)
		local function Loop(out: number): { Vector3 }
			local left, right = math.max(from.X - out, -flat.X), math.min(to.X + out, flat.X)
			local low, high = math.max(from.Y - out, -flat.Y), math.min(to.Y + out, flat.Y)
			return {
				Vector3.new(left, low, faceAt(low)),
				Vector3.new(right, low, faceAt(low)),
				Vector3.new(right, high, faceAt(high)),
				Vector3.new(left, high, faceAt(high)),
			}
		end
		Sheet.Grime(sheet, frame, Loop(-0.007), Loop(reach), Vector3.new(0, faceAt(0) - faceAt(1), 1).Unit, Surfaces.Shell, chest, 0.4)
	end
	-- The back of the body leans in with its taper.
	local function Back(y: number): number
		return 0.075 * (1 - 0.06 * (y / 0.5 + 0.5))
	end
	local face = Vector2.new(0.149, 0.224)
	Joined(body, Vector2.new(-0.144, 0), Vector2.new(0.144, 0.224), 0.018, face, Back)
	Joined(body, Vector2.new(-0.149, -0.21), Vector2.new(0.149, -0.04), 0.018, face, Back)
	local lower = On(0, -0.105, 0.07)
	local function Flat(): number
		return 0.0225
	end
	local plate = Vector2.new(0.144, 0.074)
	Joined(lower, Vector2.new(-0.13, -0.05), Vector2.new(-0.01, 0.05), 0.011, plate, Flat)
	Joined(lower, Vector2.new(0.025, -0.0475), Vector2.new(0.125, -0.0025), 0.011, plate, Flat)
	local cap: { { Vector3 } } = { {}, {} }
	for step = 0, 15 do
		for row, radius in { 0.032, 0.05 } do
			local angle = step / 16 * TAU
			table.insert(cap[row], Vector3.new(-0.078 + math.cos(angle) * radius, -0.018 + math.sin(angle) * radius, 0.0247))
		end
	end
	Sheet.Grime(sheet, On(0, 0.13, 0.066), cap[1], cap[2], Vector3.new(0, 0.0065, 1).Unit, Surfaces.Shell, chest, 0.3)
	for _, sign in { -1, 1 } do
		local tank = On(sign * 0.198, -0.045, 0.012)
		Sheet.Lathe(sheet, tank, {
			{ 0.0001, -0.168 }, { 0.022, -0.165 }, { 0.038, -0.152 }, { 0.045, -0.13 }, { 0.045, 0.13 }, { 0.038, 0.152 }, { 0.022, 0.165 }, { 0.018, 0.168 },
			{ 0.018, 0.168 }, { 0.018, 0.186 }, { 0.018, 0.186 }, { 0.0001, 0.186 },
		}, 24, if sign > 0 then Surfaces.Shell else Surfaces.Copper, chest, { Dirt = 0.4 })
		for _, y in { -0.09, 0.09 } do
			Sheet.Lathe(sheet, tank * CFrame.new(0, y, 0), {
				{ 0.0455, -0.009 }, { 0.0485, -0.009 }, { 0.0485, -0.009 }, { 0.0485, 0.009 }, { 0.0485, 0.009 }, { 0.0455, 0.009 },
			}, 24, Surfaces.Steel, chest, { Dirt = 0.4 })
			Box(sign * 0.165, y - 0.045, 0.03, Vector3.new(0.05, 0.016, 0.03), 0.003, Surfaces.Steel)
		end
		-- A pipe from the tank's neck into the pack.
		Sheet.Hose(sheet, Sheet.Curve({
			On(sign * 0.198, 0.14, 0.012).Position,
			On(sign * 0.198, 0.185, 0.016).Position,
			On(sign * 0.165, 0.208, 0.03).Position,
			On(sign * 0.12, 0.205, 0.05).Position,
		}, 0.02), function()
			return 0.0075
		end, 8, Surfaces.Steel, chest, 0.4)
		-- A tail lamp and a cleat at each upper corner.
		Box(sign * 0.132, 0.222, 0.082, Vector3.new(0.034, 0.02, 0.018), 0.004, Surfaces.Plastic)
		Box(sign * 0.132, 0.222, 0.0905, Vector3.new(0.024, 0.011, 0.006), 0.002, Surfaces.Lamp, 0)
	end
	-- Cooling slots, hatch screws, a filler cap, a grab handle and the aerial.
	for step = 0, 6 do
		Box(0.062, 0.062 + step * 0.0165, 0.0915, Vector3.new(0.11, 0.0075, 0.006), 0.0018, Surfaces.Plastic)
	end
	Knob(sheet, On(-0.078, 0.112, 0.09) * out, 0.036, 0.011, Surfaces.Steel, chest, 28, 0.4)
	Knob(sheet, On(-0.078, 0.112, 0.099) * out, 0.026, 0.009, Surfaces.Blue, chest, 6, 0.4)
	for _, x in { -0.135, 0.135 } do
		for _, y in { -0.17, -0.04 } do
			Knob(sheet, On(x, y, 0.091) * out, 0.0055, 0.004, Surfaces.Steel, chest, 10)
		end
	end
	Box(-0.07, -0.105, 0.0935, Vector3.new(0.12, 0.1, 0.007), 0.003, Surfaces.Plastic, 0.4)
	Box(0.075, -0.13, 0.0935, Vector3.new(0.1, 0.045, 0.006), 0.002, Surfaces.Steel, 0.5)
	for step = 0, 2 do
		Knob(sheet, On(0.04 + step * 0.035, -0.078, 0.091) * out, 0.012, 0.015, if step == 1 then Surfaces.Orange else Surfaces.Blue, chest, 16, 0.4)
	end
	Sheet.Hose(sheet, Sheet.Curve({
		On(-0.06, 0.28, 0.01).Position,
		On(-0.055, 0.315, 0.015).Position,
		On(0, 0.325, 0.017).Position,
		On(0.055, 0.315, 0.015).Position,
		On(0.06, 0.28, 0.01).Position,
	}, 0.02), function()
		return 0.0075
	end, 8, Surfaces.Orange, chest, 0.5)
	Knob(sheet, On(0.13, 0.255, -0.02), 0.011, 0.02, Surfaces.Rubber, chest, 14)
	Knob(sheet, On(0.13, 0.27, -0.02), 0.0028, 0.17, Surfaces.Plastic, chest, 8)
	Knob(sheet, On(0.13, 0.436, -0.02), 0.005, 0.009, Surfaces.Orange, chest, 10)
end

-- One boot: a cloth shaft that takes the bend of the ankle, a hard shoe and a sole with cut lugs.
function Gear.Boot(sheet: Sheet.Sheet, side: Rig.Side)
	local index = Rig.Index
	local ankle = Rig.Built[index[side .. "Foot"]].Position
	local base = CFrame.new(ankle.X, 0, 0)
	local shin, foot = { index[side .. "Shin"], 1 }, { index[side .. "Foot"], 1 }
	Cloth.Shaft(sheet, side)
	-- The cuff at the top, with an orange pull and two buckled straps lower down.
	Sheet.Lathe(sheet, base * CFrame.new(0, 0.248, 0.004), {
		{ 0.075, -0.016 }, { 0.081, -0.013 }, { 0.0825, 0 }, { 0.081, 0.015 }, { 0.075, 0.018 }, { 0.066, 0.014 },
	}, 36, Surfaces.Strap, shin, { Dirt = 0.6, Squash = 1.09 })
	Sheet.Box(sheet, base * CFrame.new(0, 0.254, 0.098), Vector3.new(0.024, 0.05, 0.008), 0.003, Surfaces.Orange, shin, { Dirt = 0.4 })

	-- The shoe, in slices from heel to toe: middle height, half width, half height.
	local function Slice(z: number): (number, number)
		local t = (0.098 - z) / 0.325
		local wide = 0.0535 + 0.009 * math.sin(math.clamp((t - 0.3) / 0.62, 0, 1) * math.pi)
		-- Up over the ankle at the back, an instep that slopes off, and a full toe cap.
		local slope = math.clamp((t - 0.42) / 0.36, 0, 1)
		local tall: number = 0.1 - 0.042 * slope * slope * (3 - 2 * slope) + 0.006 * math.sin(math.clamp((t - 0.72) / 0.28, 0, 1) * math.pi)
		-- Both ends are round.
		local ends = math.min(t / 0.1, (1 - t) / 0.17)
		local round: number = if ends < 1 then math.sqrt(math.max(1 - (1 - ends) ^ 2, 0)) else 1
		return wide * (0.3 + 0.7 * round) * round ^ 0.45, tall * (0.5 + 0.5 * round)
	end
	local function OnFoot(z: number): Sheet.Skin
		local bend = math.clamp((-z - 0.105) / 0.055, 0, 1)
		return { index[side .. "Foot"], 1 - bend, index[side .. "Toe"], bend }
	end
	local inward = if side == "Right" then -1 else 1
	local function Curve(z: number): number
		-- A foot turns in a little toward the toes.
		return inward * 0.012 * math.clamp((-z - 0.02) / 0.2, 0, 1) ^ 2
	end
	-- The sole hides the shoe's underside, so its columns go only from one side over the top to the other.
	local ROWS, COLUMNS = 24, 13
	local first = sheet.Count
	for row = 0, ROWS - 1 do
		local z = 0.098 - 0.325 * (0.5 - 0.5 * math.cos(row / (ROWS - 1) * math.pi))
		local wide, tall = Slice(z)
		for column = 0, COLUMNS - 1 do
			local angle = -0.12 + column / (COLUMNS - 1) * (math.pi + 0.24)
			local c, s = math.cos(angle), math.sin(angle)
			-- Full at the sides, round above.
			local x = wide * math.sign(c) * math.abs(c) ^ 0.62
			local y = if s < 0 then 0.03 + 0.008 * s else 0.03 + tall * s ^ 0.72
			local place = base * CFrame.new(x + Curve(z), y, z)
			Sheet.Add(sheet, place.Position, Vector3.yAxis, Surfaces.Shell, OnFoot(z), place.Position, 0, 1, 0.55 + 0.3 * math.max(0, 1 - y / 0.06))
		end
	end
	Sheet.Join(sheet, first, ROWS, COLUMNS, false, true)
	Sheet.GridNormals(sheet, first, ROWS, COLUMNS, false, true)
	-- Heel and toe close to a line, which has no slope of its own to measure.
	for column = 1, COLUMNS do
		sheet.Normal[first + column] = Vector3.zAxis
		sheet.Normal[first + (ROWS - 1) * COLUMNS + column] = -Vector3.zAxis
	end
	-- A padded collar where the shaft goes in, low at the sides.
	local collar = {}
	for step = 0, 20 do
		local angle = step / 20 * TAU
		local up = 0.093 + 0.034 * math.abs(math.sin(angle)) ^ 1.5
		table.insert(collar, (base * CFrame.new(math.cos(angle) * 0.0535, up, 0.012 + math.sin(angle) * 0.064)).Position)
	end
	Sheet.Hose(sheet, collar, function()
		return 0.0085
	end, 8, Surfaces.Strap, foot, 0.6)
	-- The sole: the same outline, wider, from its rim down to the floor of the tread.
	local function Edge(z: number): number
		return (Slice(math.clamp(z * 0.965 - 0.0005, -0.226, 0.0973))) + 0.0065
	end
	local outline: { { number } } = {}
	for row = 0, ROWS - 1 do
		local z = 0.1035 - 0.336 * (0.5 - 0.5 * math.cos(row / (ROWS - 1) * math.pi))
		table.insert(outline, { z, Edge(z) })
	end
	local FLOOR = 0.0105
	first = sheet.Count
	local levels = { { 0.88, 0.037 }, { 0.98, 0.04 }, { 1, 0.036 }, { 1, 0.036 }, { 1, 0.026 }, { 0.975, 0.024 }, { 0.975, 0.024 }, { 0.975, 0.019 }, { 1, 0.017 }, { 1, FLOOR }, { 1, FLOOR }, { 0, FLOOR } }
	local around = ROWS * 2 - 2
	local strip, start = 0, first
	for number, level in levels do
		for side_ = 0, around - 1 do
			local right = side_ < ROWS
			local row = if right then side_ + 1 else around - side_ + 1
			local z, wide = outline[row][1], outline[row][2]
			local shrink = level[1]
			local middle = -0.0635
			local place = base * CFrame.new(((if right then 1 else -1) * wide + Curve(z)) * shrink + Curve(middle) * (1 - shrink), level[2], z * shrink + middle * (1 - shrink))
			Sheet.Add(sheet, place.Position, -Vector3.yAxis, Surfaces.Rubber, OnFoot(z), place.Position, 0, 1, 0.8)
		end
		strip += 1
		local following = levels[number + 1]
		if not following or (following[1] == level[1] and following[2] == level[2]) then
			if strip > 1 then
				Sheet.Join(sheet, start, strip, around, true, true)
				-- The flat underside keeps the normals it was given: its middle is too small to measure.
				if level[1] > 0.1 then
					Sheet.GridNormals(sheet, start, strip, around, true, true)
				end
			end
			start, strip = sheet.Count, 0
		end
	end
	-- The lugs: a pair of slanted blocks for each cut across the foot, none under the arch. A block is an
	-- outline seen from below, with its walls and a small slope between wall and tread.
	local function Lug(sign: number, back: number, front: number, slant: number, pieces: number)
		local SLOPE = 0.0016
		local loop: { Vector3 } = { Vector3.new(sign * 0.0024, 0, back + slant) }
		for piece = 0, pieces do
			local z = back + (front - back) * piece / pieces
			table.insert(loop, Vector3.new(sign * (Edge(z) - 0.0006), 0, z))
		end
		table.insert(loop, Vector3.new(sign * 0.0024, 0, front + slant))
		local middle = Vector3.zero
		for _, corner in loop do
			middle += corner / #loop
		end
		local function Put(at: Vector3, normal: Vector3): number
			local place = base * CFrame.new(at.X + Curve(at.Z), at.Y, at.Z)
			return Sheet.Add(sheet, place.Position, normal, Surfaces.Rubber, OnFoot(at.Z), place.Position, 0, if at.Y > 0.005 then 0.45 else 1, 0.6)
		end
		-- Faces turn the way their normal says, for blocks of both sides.
		local function Face(a: number, b: number, c: number, way: Vector3)
			local from = sheet.Position[a + 1]
			if (sheet.Position[b + 1] - from):Cross(sheet.Position[c + 1] - from):Dot(way) < 0 then
				b, c = c, b
			end
			table.insert(sheet.Indices, a)
			table.insert(sheet.Indices, b)
			table.insert(sheet.Indices, c)
		end
		local tread: { number } = {}
		for _, corner in loop do
			local inward_ = middle - corner
			table.insert(tread, Put(corner + inward_.Unit * SLOPE * 1.3, -Vector3.yAxis))
		end
		for corner = 2, #loop - 1 do
			Face(tread[1], tread[corner], tread[corner + 1], -Vector3.yAxis)
		end
		for corner, at in loop do
			local after = corner % #loop + 1
			local along = loop[after] - at
			local out = Vector3.new(along.Z, 0, -along.X).Unit
			if out:Dot(at - middle) < 0 then
				out = -out
			end
			local low, lowAfter = Put(at + Vector3.yAxis * SLOPE, out), Put(loop[after] + Vector3.yAxis * SLOPE, out)
			local high, highAfter = Put(at + Vector3.yAxis * FLOOR, out), Put(loop[after] + Vector3.yAxis * FLOOR, out)
			Face(tread[corner], tread[after], low, out - Vector3.yAxis)
			Face(tread[after], lowAfter, low, out - Vector3.yAxis)
			Face(low, lowAfter, high, out)
			Face(lowAfter, highAfter, high, out)
		end
	end
	for _, sign in { -1, 1 } do
		Lug(sign, 0.102, 0.0785, 0, 2)
		Lug(sign, 0.0715, 0.049, 0, 1)
		Lug(sign, 0.042, 0.0195, 0, 1)
		for step = 0, 5 do
			local back = -0.0375 - step * 0.027
			Lug(sign, back, back - 0.0205, 0.0055, 1)
		end
		Lug(sign, -0.1995, -0.2285, 0.0055, 2)
	end
	-- Two straps over the instep.
	for number, spot in { { -0.052, 0.1255 }, { -0.104, 0.1 } } do
		local z = spot[1]
		local wide = Slice(z)
		local points = {}
		for step = 0, 12 do
			local angle = step / 12 * math.pi
			table.insert(points, (base * CFrame.new((wide + 0.0025) * math.sign(math.cos(angle)) * math.abs(math.cos(angle)) ^ 0.62 + Curve(z), 0.032 + math.sin(angle) ^ 0.72 * (spot[2] - 0.032), z - math.sin(angle) * 0.004)).Position)
		end
		local centre = (base * CFrame.new(0, 0.035, z)).Position
		Sheet.Ribbon(sheet, points, function(point)
			return (point - centre).Unit
		end, 0.024, 0.006, Surfaces.Strap, foot, 0.6)
		local outer = if side == "Right" then 1 else -1
		Sheet.Box(
			sheet,
			base * CFrame.new(outer * (wide * 0.82), 0.032 + (spot[2] - 0.032) * 0.72, z) * CFrame.Angles(0, 0, outer * math.rad(-48)),
			Vector3.new(0.024, 0.008, 0.03),
			0.002,
			Surfaces.Steel,
			foot,
			{ Dirt = 0.5 }
		)
	end
end

-- The pad over a knee and the pocket on the outside of a thigh.
function Gear.Leg(sheet: Sheet.Sheet, side: Rig.Side)
	local index = Rig.Index
	local sign = if side == "Right" then 1 else -1
	local knee = Rig.Built[index[side .. "KneeMid"]]
	local on = { index[side .. "KneeMid"], 1 }
	local ROWS, COLUMNS = 9, 11
	for layer = 0, 1 do
		local first = sheet.Count
		local small = if layer == 0 then 1 else 0.62
		for row = 0, ROWS - 1 do
			for column = 0, COLUMNS - 1 do
				local u, v = column / (COLUMNS - 1) * 2 - 1, row / (ROWS - 1) * 2 - 1
				-- A rounded square laid on the knee, its rim tucked under.
				local far = math.max(math.abs(u), math.abs(v))
				local pull = far / math.max((math.abs(u) ^ 4 + math.abs(v) ^ 4) ^ 0.25, 1e-6)
				u, v = u * pull, v * pull
				local rim = math.clamp((1 - far) / 0.22, 0, 1)
				local turn = u * 0.78 * small
				local radius = 0.082 + 0.019 * math.sqrt(1 - (1 - rim) ^ 2) + layer * 0.0085 - 0.012 * v * v * small
				local place = knee * CFrame.new(math.sin(turn) * radius, v * 0.085 * small - 0.004, -math.cos(turn) * radius * 1.03)
				Sheet.Add(sheet, place.Position, Vector3.zAxis, if layer == 0 then Surfaces.Strap else Surfaces.Rubber, on, place.Position - knee.Position, 0, 1, 0.7)
			end
		end
		Sheet.Join(sheet, first, ROWS, COLUMNS, false, true)
		Sheet.GridNormals(sheet, first, ROWS, COLUMNS, false, true)
	end
	local thigh = { index[side .. "Thigh"], 1 }
	local pocket = Rig.Built[index[side .. "Thigh"]] * CFrame.new(sign * 0.083, -0.155, -0.012) * CFrame.Angles(0, 0, sign * math.rad(3))
	Sheet.Box(sheet, pocket, Vector3.new(0.036, 0.135, 0.108), 0.013, Surfaces.Cloth, thigh, { Dirt = 0.4 })
	Sheet.Box(sheet, pocket * CFrame.new(sign * 0.004, 0.044, 0), Vector3.new(0.036, 0.05, 0.114), 0.009, Surfaces.Strap, thigh, { Dirt = 0.4 })
	Sheet.Box(sheet, pocket * CFrame.new(sign * 0.0215, 0.026, 0), Vector3.new(0.005, 0.014, 0.022), 0.0015, Surfaces.Steel, thigh)
end

-- The instrument on the left forearm. Its screen looks out of the back of the arm.
Gear.UNIT = CFrame.new(0, 0.079, -0.118)
-- The middle of its glass, in the same frame as the joint `ForearmB`.
Gear.GLASS = Gear.UNIT * CFrame.new(-0.003, 0.0155, 0)
-- The top of its red key, in the same frame.
Gear.TX = Gear.UNIT * CFrame.new(0.0355, 0.0188, -0.039)
function Gear.WristUnit(sheet: Sheet.Sheet)
	local index = Rig.Index
	local on = { index.LeftForearmB, 1 }
	local unit = Rig.Built[index.LeftForearm] * Gear.UNIT
	local function On(x: number, y: number, z: number): CFrame
		return unit * CFrame.new(x, y, z)
	end
	-- Along the arm is Z here. Read with the forearm across the chest, the top of the screen is -X and
	-- its right, toward the hand, is -Z.
	Sheet.Box(sheet, unit, Vector3.new(0.084, 0.024, 0.126), 0.004, Surfaces.Steel, on, { Dirt = 0.45 })
	Sheet.Box(sheet, On(0, -0.014, 0), Vector3.new(0.07, 0.02, 0.11), 0.005, Surfaces.Plastic, on, { Dirt = 0.4 })
	Sheet.Box(sheet, On(0, 0.0115, 0), Vector3.new(0.078, 0.004, 0.108), 0, Surfaces.Plastic, on, { Dirt = 0.3 })
	Decal(sheet, On(-0.003, 0.0154, 0), 0.1, 0.052, Vector2.zero, Vector2.one, Surfaces.Screen, on)
	-- The glass lies in a frame, darker where the frame shades it.
	for _, sign in { -1, 1 } do
		Sheet.Box(sheet, On(-0.003 + sign * 0.0275, 0.0145, 0), Vector3.new(0.003, 0.0065, 0.106), 0.001, Surfaces.Plastic, on, { Dirt = 0.6 })
		Sheet.Box(sheet, On(-0.003, 0.0145, sign * 0.0515), Vector3.new(0.052, 0.0065, 0.003), 0.001, Surfaces.Plastic, on, { Dirt = 0.6 })
		-- A block at each corner, with a sunk washer and its screw.
		for _, over in { -1, 1 } do
			Sheet.Box(sheet, On(over * 0.0365, 0.002, sign * 0.0575), Vector3.new(0.019, 0.034, 0.019), 0.0042, Surfaces.Steel, on, { Dirt = 0.5 })
			Knob(sheet, On(over * 0.0365, 0.0188, sign * 0.0575), 0.0062, 0.0008, Surfaces.Plastic, on, 12)
			Knob(sheet, On(over * 0.0365, 0.0192, sign * 0.0575), 0.0038, 0.0013, Surfaces.Steel, on, 8, 0.5)
			Sheet.Box(sheet, On(over * 0.0365, 0.0204, sign * 0.0575) * CFrame.Angles(0, over + sign * 0.6, 0), Vector3.new(0.0062, 0.0006, 0.0011), 0, Surfaces.Plastic, on)
		end
	end
	-- Over the glass: a printed plate, and three lamps with their names.
	local prints = Screen.Prints
	local function Printed(print: Screen.Print, x: number, y: number, z: number, wide: number, tall: number, over: number?)
		local from, to = Screen.Place(print)
		Decal(sheet, On(x, y, z), wide, tall, from, to, Surfaces.Label, on, over)
	end
	Sheet.Box(sheet, On(-0.0365, 0.013, 0.0245), Vector3.new(0.0095, 0.004, 0.041), 0.001, Surfaces.Plastic, on, { Dirt = 0.5 })
	Printed(prints.Plate, -0.0365, 0.0151, 0.0245, 0.04, 0.0074)
	for step, print in { prints.Power, prints.Hear, prints.Tx } do
		local z = 0.004 - step * 0.0158
		local wide = 0.0085 * print.Wide / 112
		Printed(print, -0.0365, 0.0137, z + 0.0032 + wide / 2, wide, 0.0036)
		Knob(sheet, On(-0.0365, 0.0125, z), 0.0025, 0.0032, Surfaces.Steel, on, 10)
		-- The first page's side of the shader is asked for by a height over 2.
		local from, to = Screen.Place(if step < 3 then prints.Lit else prints.Dark)
		local lamp = Vector2.new((from.X + to.X), 2 + (from.Y + to.Y) / 2 / Suit.PAGES)
		Decal(sheet, On(-0.0365, 0.01585, z), 0.003, 0.003, lamp, lamp, Surfaces.Screen, on)
	end
	-- Under it five keys, the last one red.
	for step, print in { prints.Aux, prints.Down, prints.Up, prints.Ack, prints.Tx } do
		local key = On(0.0355, 0.0145, 0.0585 - step * 0.0195)
		local red = step == 5
		Sheet.Box(sheet, key, Vector3.new(0.0105, 0.0085, 0.0165), 0.0026, if red then Surfaces.Red else Surfaces.Plastic, on, { Dirt = 0.3 })
		local wide = 0.0128 * print.Wide / 112
		Printed(print, 0.0355, 0.0189, 0.0585 - step * 0.0195, wide, 0.0128 * 48 / 112, if red then 1 else 0)
	end
	-- Soft buttons on both ends, a grooved slider between those toward the hand, and screws.
	for _, sign in { -1, 1 } do
		for _, x in { -0.0205, 0.0205 } do
			Sheet.Box(sheet, On(x, 0.004, sign * 0.0655), Vector3.new(0.0115, 0.013, 0.008), 0.003, Surfaces.Rubber, on, { Dirt = 0.5 })
		end
		Knob(sheet, On(-0.0105, 0.0118, sign * 0.0578), 0.0022, 0.0014, Surfaces.Steel, on, 8, 0.6)
		Knob(sheet, On(0.0105, 0.0118, sign * 0.0578), 0.0022, 0.0014, Surfaces.Steel, on, 8, 0.6)
	end
	for step = 0, 5 do
		Sheet.Box(sheet, On(-0.0075 + step * 0.003, 0.013, -0.0578), Vector3.new(0.0017, 0.005, 0.0075), 0, Surfaces.Rubber, on, { Dirt = 0.5 })
	end
	-- The big knob toward the elbow, and an aerial over the corner beside it.
	Cog(sheet, On(0.008, 0.001, 0.063) * CFrame.Angles(math.pi / 2, 0, 0), 0.0125, 0.017, 20, 0.0012, Surfaces.Rubber, on)
	Knob(sheet, On(0.008, 0.001, 0.08) * CFrame.Angles(math.pi / 2, 0, 0), 0.0098, 0.0012, Surfaces.Plastic, on, 16)
	local mast = On(-0.041, 0.001, 0.041) * CFrame.Angles(0, 0, math.pi / 2)
	Cog(sheet, mast, 0.0058, 0.0085, 12, 0.0008, Surfaces.Steel, on)
	Knob(sheet, mast * CFrame.new(0, 0.0085, 0), 0.0042, 0.026, Surfaces.Rubber, on, 10)
	Knob(sheet, mast * CFrame.new(0, 0.03, 0), 0.0045, 0.0022, Surfaces.Red, on, 10)
	Knob(sheet, mast * CFrame.new(0, 0.0345, 0), 0.0011, 0.012, Surfaces.Steel, on, 6)
	-- Two straps round the sleeve.
	local arm = Rig.Built[index.LeftForearm]
	for _, along in { 0.082, 0.166 } do
		local points = {}
		for step = 0, 24 do
			local angle = step / 24 * TAU
			local radius = if along < 0.12 then 0.072 else 0.0645
			table.insert(points, (arm * CFrame.new(math.cos(angle) * radius, math.sin(angle) * radius, -along)).Position)
		end
		local centre = (arm * CFrame.new(0, 0, -along)).Position
		Sheet.Ribbon(sheet, points, function(point)
			return (point - centre).Unit
		end, 0.02, 0.005, Surfaces.Strap, on, 0.4)
	end
end

-- The hand torch, a mesh of its own. It lies along -Z, with the glass at the far end and the grip's
-- middle at the origin.
function Gear.Torch(sheet: Sheet.Sheet)
	local one = { 1, 1 }
	local along = CFrame.Angles(-math.pi / 2, 0, 0)
	Sheet.Lathe(sheet, along, {
		{ 0.0001, -0.082 }, { 0.013, -0.082 }, { 0.0165, -0.079 }, { 0.0165, -0.079 }, { 0.0165, -0.066 }, { 0.0165, -0.066 }, { 0.0185, -0.064 },
		{ 0.0185, 0.062 }, { 0.0185, 0.062 }, { 0.0215, 0.066 }, { 0.029, 0.088 }, { 0.029, 0.088 }, { 0.031, 0.09 }, { 0.031, 0.118 }, { 0.029, 0.12 }, { 0.0262, 0.12 },
		{ 0.0262, 0.12 }, { 0.0255, 0.113 },
	}, 24, Surfaces.Plastic, one, { Dirt = 0.35 })
	for step = 0, 9 do
		Eye(sheet, along * CFrame.new(0, -0.052 + step * 0.0115, 0), 0.0185, 0.0016, Surfaces.Rubber, one)
	end
	Eye(sheet, along * CFrame.new(0, 0.104, 0), 0.031, 0.0022, Surfaces.Orange, one)
	Sheet.Lathe(sheet, along, { { 0.0256, 0.114 }, { 0.0001, 0.1155 } }, 28, Surfaces.Lamp, one)
	Eye(sheet, along * CFrame.new(0, -0.09, 0) * CFrame.Angles(0, 0, math.pi / 2), 0.009, 0.0016, Surfaces.Steel, one)
end

return Gear
