--!native
--!strict
--!optimize 2
-- Makes the body of a fish from its outline. It is one metre long, looks along -Z and its middle is at zero.
--
-- What a point belongs to is in the coordinates. U is the kind of part and how far along that part it is:
-- 0 the body, 1.0 to 1.9 the fin on the back, 2 the one on the belly, 3 the tail, 4 the sides, 5 the pair below.
-- V is how far out on a fin, 0 at its foot to 1 at its edge, and on the body 1 on the back to -1 on the belly.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Species = require(script.Parent.Species)

local Body = {}

-- `Plain` leaves out the fins at the sides and below, which nobody sees from afar.
export type Detail = { Rings: number, Sides: number, Fin: number, Rows: number, Plain: boolean? }

-- About 60, 150, 320 and 1260 triangles.
Body.Speck = { Rings = 5, Sides = 4, Fin = 2, Rows = 1, Plain = true } :: Detail
Body.Far = { Rings = 7, Sides = 6, Fin = 3, Rows = 1 } :: Detail
Body.Near = { Rings = 12, Sides = 8, Fin = 6, Rows = 1 } :: Detail
Body.Hero = { Rings = 24, Sides = 16, Fin = 14, Rows = 2 } :: Detail

-- A smooth line through pairs of place and value that never swings past them.
local function Read(curve: { { number } }, at: number): number
	local last = #curve
	if at <= curve[1][1] then
		return curve[1][2]
	elseif at >= curve[last][1] then
		return curve[last][2]
	end
	local index = 1
	while curve[index + 1][1] < at do
		index += 1
	end
	local a, b = curve[index], curve[index + 1]
	local wide = b[1] - a[1]
	local rise = (b[2] - a[2]) / wide
	local function slope(k: number): number
		if k <= 1 or k >= last then
			return rise
		end
		local before = (curve[k][2] - curve[k - 1][2]) / (curve[k][1] - curve[k - 1][1])
		local after = (curve[k + 1][2] - curve[k][2]) / (curve[k + 1][1] - curve[k][1])
		return if before * after <= 0 then 0 else 2 * before * after / (before + after)
	end
	local t = (at - a[1]) / wide
	local t2, t3 = t * t, t * t * t
	return a[2] * (2 * t3 - 3 * t2 + 1)
		+ b[2] * (3 * t2 - 2 * t3)
		+ slope(index) * wide * (t3 - 2 * t2 + t)
		+ slope(index + 1) * wide * (t3 - t2)
end

-- An outline of the body: as `Read`, but the first stretch is round, for a snout is no spike.
local function Outline(curve: { { number } }, t: number): number
	local a, b = curve[1], curve[2]
	if t < b[1] then
		return a[2] + (b[2] - a[2]) * math.sqrt(math.max(t, 0) / b[1])
	end
	return Read(curve, t)
end

-- A place on the skin, `round` from the back over the right side.
local function Skin(kind: Species.Kind, t: number, round: number): Vector3
	local across, up = math.sin(round), math.cos(round)
	local high = if up > 0 then Outline(kind.Top, t) else Outline(kind.Bottom, t)
	-- Back and belly run to an edge, as those of most fish do.
	local wide = Outline(kind.Wide, t) * math.sign(across) * math.abs(across) ^ 1.25
	return Vector3.new(wide, up * high, t - 0.5)
end

local function Trunk(b: Mesh.Builder, kind: Species.Kind, detail: Detail)
	local rings, sides = detail.Rings, detail.Sides
	local first = b.Count
	for ring = 0, rings do
		-- Closer together at the head, where the outline turns most.
		local t = 0.002 + (kind.Root + 0.01) * (ring / rings) ^ 1.35
		for side = 0, sides - 1 do
			local round = side / sides * 2 * math.pi
			local along = Skin(kind, math.min(t + 0.012, kind.Root + 0.012), round) - Skin(kind, math.max(t - 0.012, 0), round)
			local over = Skin(kind, t, round + 0.2) - Skin(kind, t, round - 0.2)
			Mesh.Point(b, Skin(kind, t, round), along:Cross(over).Unit, 0, math.cos(round))
		end
	end
	for ring = 0, rings - 1 do
		for side = 0, sides - 1 do
			local a, c = first + ring * sides + side, first + ring * sides + (side + 1) % sides
			Mesh.Triangle(b, a, a + sides, c)
			Mesh.Triangle(b, c, a + sides, c + sides)
		end
	end
end

-- A thin skin between a foot and an edge, given at places from 0 to 1 along it, with both of its faces.
local function Fin(b: Mesh.Builder, detail: Detail, part: number, steps: number, line: (s: number) -> (Vector3, Vector3))
	local rows = detail.Rows
	for face = 1, -1, -2 do
		local first = b.Count
		for step = 0, steps do
			local s = step / steps
			local foot, edge = line(s)
			local footNext, edgeNext = line(math.min(s + 0.05, 1))
			local footLast, edgeLast = line(math.max(s - 0.05, 0))
			local normal = (edge - foot):Cross(footNext + edgeNext - footLast - edgeLast)
			normal = if normal.Magnitude > 1e-9 then normal.Unit * face else Vector3.xAxis * face
			for row = 0, rows do
				Mesh.Point(b, foot:Lerp(edge, row / rows), normal, part + s * 0.9, row / rows)
			end
		end
		for step = 0, steps - 1 do
			for row = 0, rows - 1 do
				local a = first + step * (rows + 1) + row
				local c = a + rows + 1
				if face > 0 then
					Mesh.Triangle(b, a, a + 1, c)
					Mesh.Triangle(b, a + 1, c + 1, c)
				else
					Mesh.Triangle(b, a, c, a + 1)
					Mesh.Triangle(b, a + 1, c, c + 1)
				end
			end
		end
	end
end

-- One fish of a kind, at one of the details.
function Body.Make(kind: Species.Kind, detail: Detail): Mesh.Builder
	local b = Mesh.New(400)
	Trunk(b, kind, detail)
	local steps = detail.Fin
	for part = 1, 2 do
		local fin = if part == 1 then kind.Back else kind.Belly
		local up = if part == 1 then 1 else -1
		local outline = if part == 1 then kind.Top else kind.Bottom
		-- A flag needs points where it is, not evenly.
		local count = steps + (if kind.Name == "Banner" and part == 1 then 5 else 0)
		Fin(b, detail, part, count, function(s: number): (Vector3, Vector3)
			local along = if count > steps then s ^ 1.6 else s
			local t = fin.From + (fin.To - fin.From) * along
			local high = Read(outline, t)
			local sweep = fin.Sweep[1] + (fin.Sweep[2] - fin.Sweep[1]) * along
			local tall = Read(fin.High, along)
			return Vector3.new(0, up * high * 0.86, t - 0.5),
				Vector3.new(0, up * (high + tall), t + sweep * math.min(tall * 14, 1) + math.max(tall - 0.16, 0) * 0.75 - 0.5)
		end)
	end
	local tail = kind.Tail
	local half = Read(kind.Top, kind.Root)
	Fin(b, detail, 3, if detail.Plain then 2 else math.max(steps, 4) // 2 * 2, function(s: number): (Vector3, Vector3)
		local y = 1 - 2 * s
		local out = math.abs(y)
		-- A fork lies between its tips, and a round tail bulges past them.
		local back = if tail.Fork >= 0 then 1 - tail.Fork * (1 - out ^ tail.Tip) else 1 + tail.Fork * out ^ tail.Tip
		return Vector3.new(0, y * half * 0.9, kind.Root - 0.505),
			Vector3.new(0, y * tail.Half * (if tail.Fork > 0.06 then 0.72 + 0.28 * out else 1), back - 0.5)
	end)
	if detail.Plain then
		return b
	end
	for side = 1, -1, -2 do
		local fin = kind.Side
		local wide = Read(kind.Wide, fin.At)
		Fin(b, detail, 4, math.max(steps // 2, 2), function(s: number): (Vector3, Vector3)
			-- Turned by `round` from pointing back to pointing down.
			local round = fin.Droop + (s - 0.35) * 1.1
			local long = fin.Long * math.sin(math.clamp(s * 0.8 + 0.2, 0, 1) * math.pi) ^ 0.5
			local foot = Vector3.new(side * wide * 0.92, fin.High - (s - 0.5) * fin.Broad * 0.75, fin.At - 0.5 + 0.01 * math.sin(s * math.pi))
			local way = Vector3.new(side * 0.5, -math.sin(round) * (0.4 + fin.Broad * 6), math.cos(round)).Unit
			return foot, foot + way * long
		end)
		local under = kind.Under
		local deep = Read(kind.Bottom, under.At)
		Fin(b, detail, 5, math.max(steps // 4, 1), function(s: number): (Vector3, Vector3)
			local foot = Vector3.new(side * 0.012, -deep * 0.93, under.At + s * 0.05 - 0.5)
			return foot, foot + Vector3.new(side * 0.25, -0.75 + s * 0.25, 0.75).Unit * under.Long * (1 - 0.55 * s)
		end)
	end
	return b
end

return Body
