--!strict
-- The right glove, in the hand's frame: one padded skin over five fingers and a palm.
--
-- The shape is a distance field (rounded bones melted into a palm) and the skin is drawn round it
-- with surface nets, so the webs between the fingers and the heel of the thumb are one cloth
-- without a seam to tear. The left glove is its mirror.

local Rig = require(script.Parent.Rig)
local Sheet = require(script.Parent.Sheet)
local Surfaces = require(script.Parent.Suit).Surfaces

local Glove = {}

-- The net's spacing in metres, and the box it looks in. The box must hold the open hand.
local CELL = 0.0054
local LOW = Vector3.new(-0.118, -0.052, -0.232)
local HIGH = Vector3.new(0.066, 0.044, 0.03)
-- Cells of a block that is skipped when its middle is too far from the skin.
local BLOCK = 6

type Bone = { X: number, Y: number, Z: number, DX: number, DY: number, DZ: number, Length: number, From: number, To: number }

-- The bones of each finger, open as built, with radii at both ends.
local fingers: { { Bone } } = {}
for number, finger in Rig.FINGERS do
	local bones = {}
	local frame = finger.Base
	for bone, length in finger.Lengths do
		local way = frame.LookVector
		table.insert(bones, {
			X = frame.X,
			Y = frame.Y,
			Z = frame.Z,
			DX = way.X,
			DY = way.Y,
			DZ = way.Z,
			-- The last bone stops short, because its round end adds the fingertip.
			Length = if bone == 3 then length - finger.Radii[4] * 0.55 else length,
			From = finger.Radii[bone],
			To = finger.Radii[bone + 1],
		})
		frame *= CFrame.new(0, 0, -length)
	end
	fingers[number] = bones
end

local sqrt, max, min, abs, exp = math.sqrt, math.max, math.min, math.abs, math.exp

local function Melt(a: number, b: number, width: number): number
	local h = max(width - abs(a - b), 0) / width
	return min(a, b) - h * h * width * 0.25
end

-- A straight bone with a round end, thinner at one end.
local function Capsule(x: number, y: number, z: number, ax: number, ay: number, az: number, bx: number, by: number, bz: number, radius: number): number
	local dx, dy, dz = bx - ax, by - ay, bz - az
	local px, py, pz = x - ax, y - ay, z - az
	local t = max(0, min(1, (px * dx + py * dy + pz * dz) / (dx * dx + dy * dy + dz * dz)))
	px, py, pz = px - dx * t, py - dy * t, pz - dz * t
	return sqrt(px * px + py * py + pz * pz) - radius
end

-- Distance to one finger: puffed between the joints and pinched at them, as padded cloth is.
local function FingerAt(number: number, x: number, y: number, z: number): number
	local best = math.huge
	for _, bone in fingers[number] do
		local px, py, pz = x - bone.X, y - bone.Y, z - bone.Z
		local along = px * bone.DX + py * bone.DY + pz * bone.DZ
		local t = max(0, min(1, along / bone.Length))
		local reach = t * bone.Length
		px, py, pz = px - bone.DX * reach, py - bone.DY * reach, pz - bone.DZ * reach
		local puff = t * (1 - t) * 4
		local radius = bone.From + (bone.To - bone.From) * t
		local distance = sqrt(px * px + py * py + pz * pz) - radius * (0.9 + 0.13 * puff)
		best = Melt(best, distance, 0.004)
	end
	return best
end

local function PalmAt(x: number, y: number, z: number): number
	-- The flat of the hand, a box with very round edges and a hollow on the palm's side.
	local qx, qy, qz = abs(x + 0.0005) - 0.031, abs(y + 0.001) - 0.0055, abs(z + 0.056) - 0.034
	local ox, oy, oz = max(qx, 0), max(qy, 0), max(qz, 0)
	local palm = sqrt(ox * ox + oy * oy + oz * oz) + min(max(qx, qy, qz), 0) - 0.0165
	palm = Melt(palm, Capsule(x, y, z, -0.012, -0.01, -0.012, -0.034, -0.017, -0.05, 0.0205), 0.02)
	palm = Melt(palm, Capsule(x, y, z, 0.022, -0.009, -0.014, 0.028, -0.008, -0.068, 0.0165), 0.016)
	-- The hem, wider than it is thick. The ribs end inside it.
	local cx, cy = x / 1.1, (y + 0.001) / 0.96
	local cuff = sqrt(cx * cx + cy * cy) - 0.0355
	local cz = abs(z + 0.006) - 0.012
	cuff = min(max(cuff, cz), 0) + sqrt(max(cuff, 0) ^ 2 + max(cz, 0) ^ 2) - 0.004
	return Melt(palm, cuff, 0.03)
end

-- Creases of worn cloth, as a height in metres: across the wrist, the palm and the backs of joints.
local function Crease(x: number, y: number, z: number): number
	local across = math.noise(x * 26 + 3.1, y * 30, z * 74 + 9.7)
	local coarse = math.noise(x * 19 + 7.3, y * 21 + 2.2, z * 24)
	local wrist = exp(-((z + 0.012) / 0.02) ^ 2)
	return across * (0.0007 + 0.0024 * wrist) + coarse * 0.0007
end

-- Distance to the glove, then to the nearest and the second nearest finger, and which is nearest.
local function At(x: number, y: number, z: number, near: number): (number, number, number, number)
	local palm = PalmAt(x, y, z)
	local first, second, which = math.huge, math.huge, 0
	for number = 1, 5 do
		-- A finger whose first joint is far off cannot matter: skip its bones.
		local distance = FingerAt(number, x, y, z)
		if distance < first then
			first, second, which = distance, first, number
		elseif distance < second then
			second = distance
		end
	end
	local whole = Melt(first, palm, if which == 1 then 0.022 else 0.015)
	whole = Melt(whole, second, 0.0035)
	if abs(whole) < near then
		whole -= Crease(x, y, z)
	end
	return whole, first, second, which
end

local function Smooth(value: number): number
	local t = max(0, min(1, value))
	return t * t * (3 - 2 * t)
end

-- Which joints carry a point of the skin.
local function SkinAt(at: Vector3, number: number): Sheet.Skin
	local hand = Rig.Index.RightHand
	local bones = fingers[number]
	-- How far along the finger the point is, from its first joint.
	local walked, closest, place = 0, math.huge, 0
	for which, bone in bones do
		local way = Vector3.new(bone.DX, bone.DY, bone.DZ)
		local from = at - Vector3.new(bone.X, bone.Y, bone.Z)
		local along = from:Dot(way)
		local held = math.clamp(along, if which == 1 then -0.05 else 0, bone.Length)
		local distance = (from - way * held).Magnitude
		if distance < closest - 1e-6 then
			closest = distance
			place = walked + (if which == 3 then along else held)
		end
		walked += Rig.FINGERS[number].Lengths[which]
	end
	local lengths = Rig.FINGERS[number].Lengths
	local name = "Right" .. Rig.FINGERS[number].Name
	local soft = if number == 1 then 0.017 else 0.011
	local whole = Smooth((place + soft) / (2 * soft))
	if whole <= 0 then
		return { hand, 1 }
	end
	local JOINT = 0.0085
	local second = Smooth((place - lengths[1] + JOINT) / (2 * JOINT))
	local third = Smooth((place - lengths[1] - lengths[2] + JOINT) / (2 * JOINT))
	return {
		hand, 1 - whole,
		Rig.Index[name .. 1], whole * (1 - second),
		Rig.Index[name .. 2], whole * second * (1 - third),
		Rig.Index[name .. 3], whole * second * third,
	}
end

-- Draws the skin into `sheet` with the hand at `frame`.
function Glove.Add(sheet: Sheet.Sheet, frame: CFrame)
	local nx = math.ceil((HIGH.X - LOW.X) / CELL / BLOCK) * BLOCK
	local ny = math.ceil((HIGH.Y - LOW.Y) / CELL / BLOCK) * BLOCK
	local nz = math.ceil((HIGH.Z - LOW.Z) / CELL / BLOCK) * BLOCK
	local sx, sy = nx + 1, ny + 1
	local layer = sx * sy
	local field = table.create(layer * (nz + 1), 1)
	local near = CELL * BLOCK * 0.9 + 0.004
	local live: { { number } } = {}
	for bz = 0, nz - BLOCK, BLOCK do
		for by = 0, ny - BLOCK, BLOCK do
			for bx = 0, nx - BLOCK, BLOCK do
				local half = BLOCK / 2
				local x, y, z = LOW.X + (bx + half) * CELL, LOW.Y + (by + half) * CELL, LOW.Z + (bz + half) * CELL
				if abs((At(x, y, z, 0))) < near then
					table.insert(live, { bx, by, bz })
					for k = bz, bz + BLOCK do
						for j = by, by + BLOCK do
							for i = bx, bx + BLOCK do
								local at = k * layer + j * sx + i + 1
								if field[at] == 1 then
									field[at] = (At(LOW.X + i * CELL, LOW.Y + j * CELL, LOW.Z + k * CELL, 0.012))
								end
							end
						end
					end
				end
			end
		end
	end

	-- One vertex in every cell the skin crosses, at the middle of its crossings.
	local vertexOf: { [number]: number } = {}
	local cells: { { number } } = {}
	for _, block in live do
		for k = block[3], block[3] + BLOCK - 1 do
			for j = block[2], block[2] + BLOCK - 1 do
				for i = block[1], block[1] + BLOCK - 1 do
					local at = k * layer + j * sx + i + 1
					local a, b, c, d = field[at], field[at + 1], field[at + sx], field[at + sx + 1]
					local e, f, g, h = field[at + layer], field[at + layer + 1], field[at + layer + sx], field[at + layer + sx + 1]
					local lowest = min(a, b, c, d, e, f, g, h)
					local highest = max(a, b, c, d, e, f, g, h)
					if lowest < 0 and highest >= 0 then
						local px, py, pz, count = 0, 0, 0, 0
						local function Cross(from: number, to: number, x: number, y: number, z: number, axis: number)
							if (from < 0) ~= (to < 0) then
								local t = from / (from - to)
								px += x + (if axis == 1 then t else 0)
								py += y + (if axis == 2 then t else 0)
								pz += z + (if axis == 3 then t else 0)
								count += 1
							end
						end
						Cross(a, b, 0, 0, 0, 1)
						Cross(c, d, 0, 1, 0, 1)
						Cross(e, f, 0, 0, 1, 1)
						Cross(g, h, 0, 1, 1, 1)
						Cross(a, c, 0, 0, 0, 2)
						Cross(b, d, 1, 0, 0, 2)
						Cross(e, g, 0, 0, 1, 2)
						Cross(f, h, 1, 0, 1, 2)
						Cross(a, e, 0, 0, 0, 3)
						Cross(b, f, 1, 0, 0, 3)
						Cross(c, g, 0, 1, 0, 3)
						Cross(d, h, 1, 1, 0, 3)
						local place = LOW + Vector3.new(i + px / count, j + py / count, k + pz / count) * CELL
						-- The wrist's ribs end inside the hem and close it: nobody sees its bottom.
						if place.Z > 0.012 and place.X * place.X + place.Y * place.Y < 0.031 * 0.031 then
							continue
						end
						local out = Vector3.new(b + d + f + h - a - c - e - g, c + d + g + h - a - b - e - f, e + f + g + h - a - b - c - d)
						local _, first, second, which = At(place.X, place.Y, place.Z, 0)
						-- Little light gets between two fingers.
						local gap = 0.35 + 0.65 * Smooth((second - first) / 0.012)
						local crease = Crease(place.X, place.Y, place.Z)
						local tip = Smooth((-place.Z - 0.1) / 0.1)
						local palmSide = Smooth((-out.Unit.Y - 0.1) * 1.5)
						vertexOf[at] = Sheet.Add(
							sheet,
							frame:PointToWorldSpace(place),
							frame:VectorToWorldSpace(out.Unit),
							Surfaces.Glove,
							SkinAt(place, which),
							place,
							math.clamp(crease / 0.0026, -1, 1),
							gap,
							0.25 + 0.35 * palmSide + 0.3 * tip
						)
						table.insert(cells, { i, j, k, at })
					end
				end
			end
		end
	end

	-- A square between the four cells round every crossed edge.
	local indices = sheet.Indices
	local function Square(a: number?, b: number?, c: number?, d: number?, flip: boolean)
		if a and b and c and d then
			if flip then
				b, d = d, b
			end
			table.insert(indices, a)
			table.insert(indices, b :: number)
			table.insert(indices, c)
			table.insert(indices, a)
			table.insert(indices, c)
			table.insert(indices, d :: number)
		end
	end
	for _, cell in cells do
		local at = cell[4]
		local inside = field[at] < 0
		local outside = not inside
		if inside ~= (field[at + 1] < 0) then
			Square(vertexOf[at], vertexOf[at - sx], vertexOf[at - sx - layer], vertexOf[at - layer], outside)
		end
		if inside ~= (field[at + sx] < 0) then
			Square(vertexOf[at], vertexOf[at - layer], vertexOf[at - layer - 1], vertexOf[at - 1], outside)
		end
		if inside ~= (field[at + layer] < 0) then
			Square(vertexOf[at], vertexOf[at - 1], vertexOf[at - 1 - sx], vertexOf[at - sx], outside)
		end
	end
end

return Glove
