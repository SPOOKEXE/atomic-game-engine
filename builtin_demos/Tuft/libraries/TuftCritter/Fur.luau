--!strict
--!native
--!optimize 2
-- Tuft's coat: every hair is a bent ribbon of real triangles, skinned like the hide it grows on.
--
-- Hairs grow in locks. A lock has one root, one way to lie and one tip its hairs lean together
-- to, which is what makes a long coat look brushed and its outline shaggy. Real triangles write
-- their own depth, so motion, shadow and every rendering profile see the outline that is drawn.

local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Shape = require(script.Parent.Shape)
local Skin = require(script.Parent.Skin)

local Fur = {}

type Weights = Shape.Weights
type Coats = { [string]: Shape.Patch }

-- What one lock is like at a root, filled by the comb.
type Lock = {
	Length: number,
	Width: number,
	-- 0 lies along the skin and 1 stands straight up.
	Lift: number,
	Spread: number,
	-- How far the hairs of a lock lean to one tip.
	Gather: number,
	Hairs: number,
	-- Locks for each square metre, over the coat's own.
	Many: number,
	Dark: number,
	Droop: number,
	-- How far a lock joins the broad lock around it, a few centimetres wide.
	Broad: number,
	-- 1 where the coat is short and lies smooth, as on the face.
	Calm: number,
	X: number,
	Y: number,
	Z: number,
}

local Smooth = Shape.Smooth

-- A horn as a leaning rod where it leaves the head: its middle at a height, and the room hairs leave it.
local HORN = { Foot = Vector3.new(0.098, 0.76, -0.02), LeanX = 0.25, LeanZ = -0.036, Room = 0.034 }
local function FromHorn(x: number, y: number, z: number): (number, number)
	local rise = y - HORN.Foot.Y
	return math.abs(x) - HORN.Foot.X - HORN.LeanX * rise, z - HORN.Foot.Z - HORN.LeanZ * rise
end
local lock: Lock = {
	Length = 0, Width = 0, Lift = 0, Spread = 0, Gather = 0, Hairs = 0, Many = 0, Dark = 0, Droop = 0, Broad = 0, Calm = 0, X = 0, Y = 0, Z = 0,
}

-- The coat at a root: its length and the way it is brushed. Long and down the back and sides,
-- short around the eyes and muzzle, where it runs away from the nose. False where nothing grows.
local function Comb(name: string, x: number, y: number, z: number, along: number): boolean
	local side = if x < 0 then -1 else 1
	lock.Droop = 0.55
	lock.Gather = 0.66
	lock.Broad = 1
	lock.Calm = 0
	lock.Lift = 0.32
	lock.Dark = 0
	lock.Many = 1
	lock.Hairs = 9
	lock.Spread = 0.011
	lock.X, lock.Y, lock.Z = 0, -1, 0
	if name == "Body" then
		-- Long down the back, a medium bib on the chest, shorter under the belly so the feet show.
		local back = Smooth(-0.09, 0.09, z)
		lock.Length = (0.056 + 0.042 * back) * (0.55 + 0.45 * Smooth(0.12, 0.2, y))
		lock.Width = 0.0033
		-- Cheeks: tufts that stand out to the sides behind the face.
		local cheek = math.exp(-(((math.abs(x) - 0.2) / 0.05) ^ 2 + ((y - 0.585) / 0.05) ^ 2)) * (1 - 0.6 * back)
		lock.Length += 0.022 * cheek
		lock.X += side * 0.8 * cheek
		lock.Lift += 0.1 * cheek
		local crown = Smooth(0.7, 0.8, y)
		if crown > 0 then
			-- Away from the crown, and up.
			local reach = math.max(math.sqrt(x * x + z * z), 1e-3)
			lock.X, lock.Z = crown * x / reach, crown * z / reach
			lock.Y = -1 + crown * 1.2
			lock.Lift = 0.32 + 0.24 * crown
			-- A ring round each horn is bare, and the hairs behind it are short and lean away from it.
			local hx, hz = FromHorn(x, y, z)
			local far = math.sqrt(hx * hx + hz * hz)
			if far < HORN.Room then
				return false
			end
			local near = 1 - Smooth(HORN.Room, 0.075, far)
			lock.Length *= 1 - 0.6 * near
			lock.X += 2 * near * side * hx / far
			lock.Z += 2 * near * hz / far
			lock.Broad *= 1 - near
		end
		-- The brow tuft: a loose lock over the forehead.
		local tuft = math.exp(-((x / 0.052) ^ 2 + ((z + 0.055) / 0.055) ^ 2)) * Smooth(0.755, 0.79, y)
		if tuft > 0.05 then
			lock.Length += 0.055 * tuft
			lock.Lift += 0.2 * tuft
			lock.Z -= 1.6 * tuft
			lock.X += side * 0.25 * tuft
			lock.Droop += 0.5 * tuft
		end
		if z < 0 then
			local eyeX, eyeY = (x - side * Shape.Eye.X), y - Shape.Eye.Y
			local eye = math.sqrt(eyeX * eyeX + eyeY * eyeY)
			-- Nothing grows on the rim nor so near that its lock would reach over it.
			if eye < Shape.Eye.Radius * 0.9 or Shape.BesideEye(Vector3.new(x, y, z)) < 0.007 then
				return false
			end
			local dx, dy = x, y - Shape.Nose.Y
			-- How much of the face this is: 1 at the nose, 0 where the long coat starts. The chin is face.
			local low = if dy < 0 then dy * 0.8 else dy * 1.05
			local face = math.max(
				1 - Smooth(0.066, 0.135, math.sqrt((x * 0.84) ^ 2 + low * low)),
				1 - Smooth(0.066, 0.112, eye)
			)
			if face > 0 then
				local reach = math.max(math.sqrt(dx * dx + dy * dy), 1e-3)
				lock.X = lock.X * (1 - face) + face * dx / reach
				lock.Y = lock.Y * (1 - face) + face * (dy / reach - 0.15)
				lock.Z = lock.Z * (1 - face) + face * 0.4
				-- Around an eye the hairs run away from it, so they frame it and never hang in it.
				local frame = 1 - Smooth(0.052, 0.084, eye)
				lock.X += 2.2 * frame * eyeX / eye
				lock.Y += 2.2 * frame * eyeY / eye
				-- And they are short and lie flat, or they stand across the far eye of a turned head.
				local short = (0.0085 + 0.008 * Smooth(0.03, 0.09, reach)) * (1 - 0.45 * frame)
				local mouth = math.sqrt(math.max(math.abs(x) - Shape.MouthWide + 0.006, 0) ^ 2 + (y - Shape.MouthHeight(x)) ^ 2)
				if mouth < 0.0058 + 0.003 * Smooth(0.025, 0.045, math.abs(x)) then
					return false
				end
				short *= 0.45 + 0.55 * Smooth(0.004, 0.022, mouth)
				lock.Length = lock.Length * (1 - face) + short * face
				lock.Width = lock.Width * (1 - face) + 0.0017 * face
				lock.Spread = lock.Spread * (1 - face) + 0.006 * face
				lock.Lift = lock.Lift * (1 - face) + (0.24 - 0.16 * frame) * face
				lock.Gather *= 1 - 0.75 * face
				lock.Broad *= 1 - face
				lock.Calm = face
				lock.Many = 1 + 8 * face
				lock.Droop *= 1 - face
			end
		end
	elseif name == "Tail" then
		lock.Length = 0.05 + 0.02 * along
		lock.Width = 0.0034
		lock.X, lock.Y, lock.Z = 0, 0.35 + along, 0.9 - 0.6 * along
		-- Below zero is the tail's own dark, a brown with pale ends: black on a white back is a hole.
		lock.Dark = -Smooth(0.46, 0.66, along)
		lock.Droop = 0
		lock.Many = 1.5
	elseif string.sub(name, 1, 3) == "Ear" then
		lock.Length = 0.03 + 0.032 * Smooth(0.35, 1, along)
		lock.Width = 0.0026
		lock.X, lock.Y = side * (1 - 0.7 * along), 0.1 - 1.2 * along
		lock.Spread = 0.008
		lock.Many = 1.8
		lock.Lift = 0.3
	elseif string.sub(name, 1, 3) == "Arm" then
		lock.Length = 0.055 - 0.012 * Smooth(0.6, 1, along)
		lock.Width = 0.0031
		lock.X, lock.Y = side * 0.55, -1
		lock.Many = 1.3
		-- The coat turns black before the mitt and not at it.
		lock.Dark = Smooth(0.72, 0.96, along)
	else
		lock.Length = 0.042 - 0.012 * Smooth(0.5, 1, along)
		lock.Width = 0.0031
		lock.Many = 1.2
		lock.Dark = Smooth(0.62, 0.9, along)
	end
	return true
end

-- Which broad lock a root belongs to: the way to its middle in the last three of `broad`, and a
-- number of its own from 0 to 1. The middles are the points of a jittered grid.
local BROAD = 0.042
local broad = { 0, 0, 0 }
local function BroadLock(x: number, y: number, z: number): (number, number)
	local cx, cy, cz = math.floor(x / BROAD), math.floor(y / BROAD), math.floor(z / BROAD)
	local nearest, own = math.huge, 0
	for ix = cx - 1, cx + 1 do
		for iy = cy - 1, cy + 1 do
			for iz = cz - 1, cz + 1 do
				local seed = ix * 127.1 + iy * 311.7 + iz * 74.7
				local a, b, c = math.sin(seed) * 43758.5453, math.sin(seed + 19.19) * 24634.6345, math.sin(seed + 47.77) * 35412.137
				local dx = (ix + a - math.floor(a)) * BROAD - x
				local dy = (iy + b - math.floor(b)) * BROAD - y
				local dz = (iz + c - math.floor(c)) * BROAD - z
				local far = dx * dx + dy * dy + dz * dz
				if far < nearest then
					nearest = far
					own = a * 7 - math.floor(a * 7)
					broad[1], broad[2], broad[3] = dx, dy, dz
				end
			end
		end
	end
	return math.min(math.sqrt(nearest) / BROAD, 1), own
end

-- How much of the coat lies under the backpack or its straps.
local STRAP_POINTS = 48
local strap: { Vector3 } = {}
for index = 0, STRAP_POINTS do
	strap[index + 1] = Shape.StrapAt(index / STRAP_POINTS, 1)
end
local function PressedAt(x: number, y: number, z: number): number
	local pack = Smooth(0.13, 0.09, math.abs(x)) * Smooth(0.24, 0.28, y) * Smooth(0.52, 0.48, y) * Smooth(0.04, 0.1, z)
	if y < 0.22 or y > 0.625 then
		return pack
	end
	local nearest, ends = math.huge, math.huge
	local across = math.abs(x)
	for index, point in strap do
		local dx, dy, dz = point.X - across, point.Y - y, point.Z - z
		-- Hair hangs, so what grows above the strap would fall over it.
		if dy < 0 then
			dy *= 0.3
		end
		local far = dx * dx + dy * dy + dz * dz
		nearest = math.min(nearest, far)
		if index <= STRAP_POINTS * 0.16 or index > STRAP_POINTS * 0.8 then
			ends = math.min(ends, far)
		end
	end
	-- The head's own fur is left to fall over the straps, which come out from under it. Where they run to the pack
	-- the coat is at its longest and would cut them into pieces, so there more of it gives way, the head's too.
	return math.max(
		pack,
		Smooth(0.042, 0.024, math.sqrt(nearest)) * Smooth(0.515, 0.485, y),
		Smooth(0.085, 0.055, math.sqrt(ends)) * Smooth(-0.04, 0.04, z) * Smooth(0.625, 0.57, y)
	)
end

-- A hull this far under the skin, drawn before the hairs. It hides the coat of the far side, whose
-- hairs would all be lit and then drawn over.
local SUNK = 0.007
-- Corners of a hair in the order buffer, and those of them that are its tip.
local CORNERS, TIP = 18, 6

-- A triangle of the hide where hair grows: its three points, its middle, square metres times the locks
-- wanted there, and what moves it, found when the first lock grows.
type Place = { A: number, B: number, C: number, Middle: Vector3, Rise: number, Area: number, Many: number, Weights: Weights? }
-- What every coat stands on: the places of each part of the body, and the hull with its corners.
type Ground = { Names: { string }, Coats: Coats, Places: { [string]: { Place } }, Hull: buffer, HullOrder: { number } }

local function GroundOf(coats: Coats): Ground
	local STRIDE = Skin.STRIDE
	local names: { string } = {}
	local room = 0
	for coat, patch in coats do
		table.insert(names, coat)
		room += #patch.Positions
	end
	table.sort(names)

	local places: { [string]: { Place } } = {}
	local hull, order, vertices = buffer.create(room * STRIDE), {}, 0
	for _, coat in names do
		local patch = coats[coat]
		local positions, triangles, along = patch.Positions, patch.Triangles, patch.Along
		local grown: { Place } = {}
		for corner = 1, #triangles, 3 do
			local ia, ib, ic = triangles[corner], triangles[corner + 1], triangles[corner + 2]
			local pa, pb, pc = positions[ia], positions[ib], positions[ic]
			local middle = (pa + pb + pc) / 3
			local rise = (along[ia] + along[ib] + along[ic]) / 3
			if Comb(coat, middle.X, middle.Y, middle.Z, rise) then
				local area = (pb - pa):Cross(pc - pa).Magnitude / 2
				table.insert(grown, { A = ia, B = ib, C = ic, Middle = middle, Rise = rise, Area = area, Many = lock.Many })
			end
		end
		places[coat] = grown
		if coat == "Tail" or string.sub(coat, 1, 3) == "Ear" then
			-- Too thin to have anything so far inside.
			continue
		end
		local first = vertices
		local kept: { boolean } = {}
		for index, position in positions do
			local normal, rise = patch.Normals[index], along[index]
			-- Not behind the face, or it would stand in the open mouth.
			kept[index] = Comb(coat, position.X, position.Y, position.Z, rise) and lock.Calm < 0.02
			local at = vertices * STRIDE
			local sunk = position - normal * SUNK
			buffer.writef32(hull, at, sunk.X)
			buffer.writef32(hull, at + 4, sunk.Y)
			buffer.writef32(hull, at + 8, sunk.Z)
			buffer.writef32(hull, at + 12, normal.X)
			buffer.writef32(hull, at + 16, normal.Y)
			buffer.writef32(hull, at + 20, normal.Z)
			Skin.WriteWeights(hull, at + 32, patch.Skin(position, rise))
			vertices += 1
		end
		for corner = 1, #triangles, 3 do
			local ia, ib, ic = triangles[corner], triangles[corner + 1], triangles[corner + 2]
			if kept[ia] and kept[ib] and kept[ic] then
				table.insert(order, first + ia - 1)
				table.insert(order, first + ib - 1)
				table.insert(order, first + ic - 1)
			end
		end
	end
	local used = buffer.create(vertices * STRIDE)
	buffer.copy(used, 0, hull, 0, vertices * STRIDE)
	return { Names = names, Coats = coats, Places = places, Hull = used, HullOrder = order }
end

-- One coat of hairs, packed. `share` of them are drawn, each that much wider.
local function Coat(ground: Ground, density: number, share: number): Skin.Raw
	-- More room than any coat needs, cut to size at the end.
	local STRIDE = Skin.STRIDE
	local capacity = math.ceil(1024 * 1024 * math.min(share * 1.2 + 0.03, 1))
	local bytes = buffer.create(capacity * STRIDE)
	-- The five points of a hair with all that the hairs of one lock share.
	local HAIR = 5 * STRIDE
	local shared = buffer.create(HAIR)
	local vertices = 0
	-- Not quite as much wider as there are fewer, since the hide under them is white too.
	-- A thinner coat has fewer locks and fewer hairs in each, so it covers as evenly.
	local thin = math.sqrt(share)
	local widen = share ^ -0.7

	-- From 0 to 1, by plain arithmetic: a coat draws a million of them, and a call into the engine for
	-- each took longer than all the rest.
	local state = 41
	local function Next(): number
		state = (state * 1103515245 + 12345) % 2147483648
		return state / 2147483648
	end

	for _, coat in ground.Names do
		local patch = ground.Coats[coat]
		local positions, normals = patch.Positions, patch.Normals
		for _, place in ground.Places[coat] do
			local count = math.floor(place.Area * density * thin * place.Many + Next())
			if count == 0 then
				continue
			end
			local ia, ib, ic, rise = place.A, place.B, place.C, place.Rise
			local pa, pb, pc = positions[ia], positions[ib], positions[ic]
			local weights = place.Weights or patch.Skin(place.Middle, rise)
			place.Weights = weights
			local before = vertices
			for _ = 1, count do
				local u, v = Next(), Next()
				if u + v > 1 then
					u, v = 1 - u, 1 - v
				end
				local w = 1 - u - v
				local root = pa * w + pb * u + pc * v
				local normal = (normals[ia] * w + normals[ib] * u + normals[ic] * v).Unit
				if not Comb(coat, root.X, root.Y, root.Z, rise) then
					continue
				end
				local nx, ny, nz = normal.X, normal.Y, normal.Z
				-- The brushed way, laid along the skin and then lifted off it.
				local cx, cy, cz = lock.X, lock.Y, lock.Z
				local off = cx * nx + cy * ny + cz * nz
				cx, cy, cz = cx - nx * off, cy - ny * off, cz - nz * off
				local reach = math.max(math.sqrt(cx * cx + cy * cy + cz * cz), 1e-4)
				cx, cy, cz = cx / reach, cy / reach, cz / reach
				local lift = lock.Lift * (0.75 + 0.5 * Next())
				-- The way across the lock, for how its hairs spread.
				local sx, sy, sz = ny * cz - nz * cy, nz * cx - nx * cz, nx * cy - ny * cx
				local stray = (Next() - 0.5) * 0.45
				local dx = cx * (1 - lift) + nx * lift + sx * stray * (1 - lift)
				local dy = cy * (1 - lift) + ny * lift + sy * stray * (1 - lift)
				local dz = cz * (1 - lift) + nz * lift + sz * stray * (1 - lift)
				local size = math.sqrt(dx * dx + dy * dy + dz * dz)
				dx, dy, dz = dx / size, dy / size, dz / size
				local off_, own = BroadLock(root.X, root.Y, root.Z)
				-- The middle of a broad lock is longest and its edges tuck in, so locks overlap.
				local length = lock.Length * (0.74 + 0.4 * Next()) * (1 + lock.Broad * (0.2 - 0.42 * off_ + 0.18 * (own - 0.5)))
				local droop = lock.Droop
				local toward = 0.75 * lock.Broad
				local aim = (own - 0.5) * 0.5 * lock.Broad * length
				local tipX = dx * length + (cx * 0.6) * droop * length * 0.6 + broad[1] * toward + sx * aim
				local tipY = dy * length + (cy * 0.6 - 0.5) * droop * length * 0.6 + broad[2] * toward + sy * aim
				local tipZ = dz * length + (cz * 0.6) * droop * length * 0.6 + broad[3] * toward + sz * aim
				local shade = 0.5 * Next() + 0.5 * (1 - off_)
				local shelter = Shape.ShelterAt(coat, root, normal, rise)
				local scatter = 0.2 * (1 - 0.7 * lock.Calm)
				local pressed = if coat == "Body" then PressedAt(root.X, root.Y, root.Z) else 0
				local hairs = math.max(math.floor(lock.Hairs * thin + 0.5), 1)
				local spread, gather, width = lock.Spread, lock.Gather, lock.Width * widen
				Skin.WriteWeights(shared, 32, weights)
				buffer.writef32(shared, 56, lock.Dark)
				buffer.writef32(shared, 68, pressed)
				buffer.writef32(shared, 76, length)
				buffer.writef32(shared, 80, shelter)
				buffer.writef32(shared, 84, lock.Calm)
				for point = 1, 4 do
					buffer.copy(shared, point * STRIDE, shared, 0, STRIDE)
				end
				-- A lock sways as one, and its tips come after its middle.
				local phase = root.X * 5 + root.Y * 3 + root.Z * 4 + shade * 2
				-- What gives way to a strap is not blown over it either.
				local bent = length / 0.07 * (1 - 0.7 * pressed)
				Skin.WriteSwaying(shared, 2 * STRIDE + 32, weights, phase - 0.7, bent * 0.27)
				buffer.copy(shared, 3 * STRIDE + 32, shared, 2 * STRIDE + 32, 24)
				Skin.WriteSwaying(shared, 4 * STRIDE + 32, weights, phase - 1.3, bent)
				for _ = 1, hairs do
					local turn, far = Next() * 6.2831853, math.sqrt(Next()) * spread
					local ox, oy = math.cos(turn) * far, math.sin(turn) * far
					local hx, hy, hz = cx * ox + sx * oy, cy * ox + sy * oy, cz * ox + sz * oy
					local long = 0.78 + 0.44 * Next()
					-- Tips lean together, and a few go their own way.
					local lean = 1 - gather * (0.6 + 0.4 * Next())
					-- One in twenty-five is a loose hair, longer than its lock.
					local loose = Next() < 0.04
					local wild = length * (if loose then 0.34 else 0.12)
					if loose then
						long *= 1.12
						lean = 1
					end
					local ex = hx * lean + tipX * long + (Next() - 0.5) * wild
					local ey = hy * lean + tipY * long + (Next() - 0.5) * wild
					local ez = hz * lean + tipZ * long + (Next() - 0.5) * wild
					local mx = hx * (0.45 + 0.55 * lean) + (dx * length * 0.75 + tipX * 0.25) * long * 0.52
					local my = hy * (0.45 + 0.55 * lean) + (dy * length * 0.75 + tipY * 0.25) * long * 0.52
					local mz = hz * (0.45 + 0.55 * lean) + (dz * length * 0.75 + tipZ * 0.25) * long * 0.52
					-- No hair runs through a horn: what would is moved to its side.
					if root.Y > 0.72 and coat == "Body" then
						local fx, fz = FromHorn(root.X + ex, root.Y + ey, root.Z + ez)
						local far = math.max(math.sqrt(fx * fx + fz * fz), 1e-4)
						if far < HORN.Room then
							local out = (HORN.Room - far) / far
							ex += (if root.X < 0 then -1 else 1) * fx * out
							ez += fz * out
						end
						fx, fz = FromHorn(root.X + mx, root.Y + my, root.Z + mz)
						far = math.max(math.sqrt(fx * fx + fz * fz), 1e-4)
						if far < HORN.Room then
							local out = (HORN.Room - far) / far
							mx += (if root.X < 0 then -1 else 1) * fx * out
							mz += fz * out
						end
					end
					-- A ribbon turned any way about its hair, so some are seen flat from every side.
					local roll = Next() * 3.1415927
					local c, s = math.cos(roll), math.sin(roll)
					local ax, ay, az = sx * c + nx * s, sy * c + ny * s, sz * c + nz * s
					local wx, wy, wz = dy * az - dz * ay, dz * ax - dx * az, dx * ay - dy * ax
					local across = width * (if loose then 0.85 else 0.8 + 0.6 * Next()) * 0.5 / math.max(math.sqrt(wx * wx + wy * wy + wz * wz), 1e-3)
					wx, wy, wz = wx * across, wy * across, wz * across
					local tone = math.clamp(shade * 0.6 + Next() * 0.4, 0, 1)
					tone += (0.75 - tone) * 0.8 * lock.Calm
					local rx, ry, rz = root.X + hx - nx * 0.003, root.Y + hy - ny * 0.003, root.Z + hz - nz * 0.003
					local start = vertices * STRIDE
					buffer.copy(bytes, start, shared, 0, HAIR)
					for point = 0, 4 do
						buffer.writef32(bytes, start + point * STRIDE + 64, tone)
					end
					local aside = (tone - 0.5) * scatter
					for ring = 0, 2 do
						local px, py, pz, t, sign = rx, ry, rz, 0, 1
						if ring == 1 then
							-- Wide until near the tip, or the outline breaks into single pixels.
							px, py, pz, t, sign = root.X + mx, root.Y + my, root.Z + mz, 0.52, 0.92
						elseif ring == 2 then
							px, py, pz, t, sign = root.X + ex, root.Y + ey, root.Z + ez, 1, 0
						end
						-- Lit as the body is, turned a little towards where the hair points.
						local bend = 0.22 * t
						local gx, gy, gz = nx + dx * bend + aside * sx, ny + dy * bend + aside * sy, nz + dz * bend + aside * sz
						local long_ = math.sqrt(gx * gx + gy * gy + gz * gz)
						gx, gy, gz = gx / long_, gy / long_, gz / long_
						for edge = if ring == 2 then 1 else -1, 1, 2 do
							local at = start + (ring * 2 + (if ring == 2 or edge < 0 then 0 else 1)) * STRIDE
							local x, y, z = px + wx * sign * edge, py + wy * sign * edge, pz + wz * sign * edge
							buffer.writef32(bytes, at, x)
							buffer.writef32(bytes, at + 4, y)
							buffer.writef32(bytes, at + 8, z)
							buffer.writef32(bytes, at + 12, gx)
							buffer.writef32(bytes, at + 16, gy)
							buffer.writef32(bytes, at + 20, gz)
							buffer.writef32(bytes, at + 60, t)
							buffer.writef32(bytes, at + 72, (x - root.X) * nx + (y - root.Y) * ny + (z - root.Z) * nz)
						end
					end
					vertices += 5
				end
			end
			-- Between two places, for the comb is shared. A hair is about as dear as a point of any other mesh.
			Pace.Work((vertices - before) // 5)
		end
	end

	local hairsGrown = vertices // 5
	buffer.copy(bytes, vertices * STRIDE, ground.Hull)
	local hull, hullAt = ground.HullOrder, vertices
	vertices += buffer.len(ground.Hull) // STRIDE

	Skin.WriteCorners(bytes, vertices)
	local used = buffer.create((vertices + 2) * STRIDE)
	buffer.copy(used, 0, bytes, 0, (vertices + 2) * STRIDE)
	-- The hull first, then every tip, then every root: most roots lie under tips, and a card does not
	-- light what it finds covered. In the order they grow, 27 hairs are lit for each one seen.
	local usedOrder = buffer.create((#hull + hairsGrown * CORNERS) * 4)
	for index, corner in hull do
		buffer.writeu32(usedOrder, index * 4 - 4, hullAt + corner)
	end
	-- Both faces of the ribbon: the tip is one triangle, the rest of the hair two.
	local tip, rest = #hull * 4, (#hull + hairsGrown * TIP) * 4
	for a = 0, hairsGrown * 5 - 1, 5 do
		buffer.writeu32(usedOrder, tip, a + 2)
		buffer.writeu32(usedOrder, tip + 4, a + 3)
		buffer.writeu32(usedOrder, tip + 8, a + 4)
		buffer.writeu32(usedOrder, tip + 12, a + 4)
		buffer.writeu32(usedOrder, tip + 16, a + 3)
		buffer.writeu32(usedOrder, tip + 20, a + 2)
		tip += TIP * 4
		buffer.writeu32(usedOrder, rest, a)
		buffer.writeu32(usedOrder, rest + 4, a + 1)
		buffer.writeu32(usedOrder, rest + 8, a + 2)
		buffer.writeu32(usedOrder, rest + 12, a + 2)
		buffer.writeu32(usedOrder, rest + 16, a + 1)
		buffer.writeu32(usedOrder, rest + 20, a)
		buffer.writeu32(usedOrder, rest + 24, a + 2)
		buffer.writeu32(usedOrder, rest + 28, a + 1)
		buffer.writeu32(usedOrder, rest + 32, a + 3)
		buffer.writeu32(usedOrder, rest + 36, a + 3)
		buffer.writeu32(usedOrder, rest + 40, a + 1)
		buffer.writeu32(usedOrder, rest + 44, a + 2)
		rest += (CORNERS - TIP) * 4
	end
	return { Vertices = vertices + 2, Bytes = used, Order = usedOrder }
end

-- All the hairs, packed, once for each of `shares`: that part of them, each so much wider, for a coat
-- seen from further away. `give` gets each coat as soon as it is grown.
function Fur.Grow(coats: Coats, density: number, shares: { number }, give: (Skin.Raw) -> ())
	local ground = GroundOf(coats)
	for _, share in shares do
		give(Coat(ground, density, share))
	end
end

return Fur
