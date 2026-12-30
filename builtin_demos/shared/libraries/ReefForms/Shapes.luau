--!native
--!strict
--!optimize 2
-- What corals are put together from: branches, lumps, leaves and ribbons.
--
-- Free row 0 of a point: how open it is to the light, how near a growing tip or rim, a number of the branch's own,
-- and one that each look reads its own way. Row 1: how many metres the current moves it, when in the swell, how much
-- it trembles by itself, and how much light comes through.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Shapes = {}

local TAU = math.pi * 2

export type Limb = {
	-- Where the middle goes and how thick it is there. All lists are as long as `At`.
	At: { Vector3 },
	Radius: { number },
	Sides: number,
	-- Light at the foot and at the end, and the same for how much of a tip it is.
	Open: { number },
	Tip: { number },
	Own: number,
	Extra: number?,
	-- Metres the current moves the foot and the end.
	Sway: { number }?,
	Phase: number?,
	Tremble: number?,
	Thin: number?,
	-- Width over thickness of a flattened one, and which way it is wide.
	Flat: number?,
	Wide: Vector3?,
	-- Ends in a dome, or else in a point. `Hollow` leaves the end open.
	Dome: boolean?,
	Hollow: boolean?,
	-- Turns the normals this much towards up, for a lawn of short things that the sun lights as one.
	Lift: number?,
}

-- Any unit vector that stands on `way`.
function Shapes.Across(way: Vector3): Vector3
	local other = if math.abs(way.Y) < 0.9 then Vector3.yAxis else Vector3.xAxis
	return way:Cross(other).Unit
end

-- A round or flat branch along a line of points.
function Shapes.Limb(b: Mesh.Builder, limb: Limb)
	local at, radius, sides = limb.At, limb.Radius, limb.Sides
	local count = #at
	local own, extra = limb.Own, limb.Extra or 0
	local phase, tremble, thin = limb.Phase or 0, limb.Tremble or 0, limb.Thin or 0
	local flat = limb.Flat or 1
	local open0, open1, tip0, tip1 = limb.Open[1], limb.Open[2], limb.Tip[1], limb.Tip[2]
	local lift = Vector3.yAxis * (limb.Lift or 0)
	local sway = limb.Sway
	local sway0, sway1 = if sway then sway[1] else 0, if sway then sway[2] else 0
	local side: Vector3? = limb.Wide
	local first = b.Count
	local gone = 0
	local rings = 0
	local forward = (at[2] - at[1]).Unit
	local function ring(middle: Vector3, wide: number, t: number, lean: number, right: Vector3, up: Vector3, way: Vector3)
		local open, tip, moved = open0 + (open1 - open0) * t, tip0 + (tip1 - tip0) * t, sway0 + (sway1 - sway0) * t * t
		for index = 0, sides do
			local turn = index % sides / sides * TAU
			local c, s = math.cos(turn), math.sin(turn)
			local out = (right * (c / flat) + up * s + way * lean + lift).Unit
			Mesh.Point(b, middle + right * (c * wide * flat) + up * (s * wide), out, index / sides, gone)
			Mesh.Row(b, 0, open, tip, own, extra)
			Mesh.Row(b, 1, moved, phase, tremble * t, thin)
		end
		rings += 1
	end
	for index = 1, count do
		local here = at[index]
		local way = if index < count then at[index + 1] - here else here - at[index - 1]
		local length = way.Magnitude
		way = if length > 1e-6 then way / length else forward
		local bent = (way + forward)
		bent = if bent.Magnitude > 1e-3 then bent.Unit else way
		local held = side or Shapes.Across(bent)
		held -= bent * held:Dot(bent)
		held = if held.Magnitude > 1e-3 then held.Unit else Shapes.Across(bent)
		side = held
		if index > 1 then
			gone += (here - at[index - 1]).Magnitude
		end
		local before, after = math.max(index - 1, 1), math.min(index + 1, count)
		local run = math.max((at[after] - at[before]).Magnitude, 1e-6)
		local lean = (radius[before] - radius[after]) / run
		ring(here, radius[index], (index - 1) / (count - 1), lean, held, bent:Cross(held), bent)
		forward = way
	end
	local last = at[count]
	local wide = radius[count]
	local held = side :: Vector3
	if limb.Dome then
		gone += wide * 0.6
		ring(last + forward * wide * 0.62, wide * 0.7, 1, 1, held, forward:Cross(held), forward)
	end
	Mesh.Grid(b, first, sides + 1, rings)
	if limb.Hollow then
		return
	end
	local point = Mesh.Point(b, last + forward * (if limb.Dome then wide else wide * 0.5), forward, 0.5, gone + wide * 0.4)
	Mesh.Row(b, 0, open1, tip1, own, extra)
	Mesh.Row(b, 1, sway1, phase, tremble, thin)
	local rim = first + (rings - 1) * (sides + 1)
	for index = 0, sides - 1 do
		Mesh.Triangle(b, rim + index, rim + index + 1, point)
	end
end

-- A closed lump: `far(direction)` tells how far its skin is from the middle, and gives how open it is there. It
-- goes from the top to `down` radians below it.
function Shapes.Lump(
	b: Mesh.Builder,
	middle: Vector3,
	round: number,
	rows: number,
	down: number,
	own: number,
	far: (way: Vector3) -> (number, number, number)
)
	local first = b.Count
	for row = 0, rows do
		local fall = down * row / rows
		local y, wide = math.cos(fall), math.sin(fall)
		for index = 0, round do
			local turn = index % round / round * TAU
			local way = Vector3.new(math.cos(turn) * wide, y, -math.sin(turn) * wide)
			local reach, open, extra = far(way)
			local point = Mesh.Point(b, middle + way * reach, way, index / round, row / rows)
			Mesh.Row(b, 0, open, math.clamp(y, 0, 1), own, extra)
			if row == 0 then
				Mesh.Weld(b, point, first)
			elseif index == round then
				Mesh.Weld(b, point, point - round)
			end
		end
	end
	Mesh.Grid(b, first, round + 1, rows + 1, true)
end

-- A sheet with a front and a back: `place(u, v)` gives a point, and `paint(u, v)` its free rows. The normals are
-- those of the sheet. `thick` parts the faces.
function Shapes.Sheet(
	b: Mesh.Builder,
	across: number,
	along: number,
	thick: number,
	place: (u: number, v: number) -> Vector3,
	paint: (u: number, v: number, back: boolean) -> (number, number, number, number, number, number, number, number)
)
	local e = 0.004
	for face = 0, 1 do
		local back = face == 1
		local first = b.Count
		for row = 0, along do
			for index = 0, across do
				local u, v = index / across, row / along
				local at = place(u, v)
				local du = place(math.min(u + e, 1), v) - place(math.max(u - e, 0), v)
				local dv = place(u, math.min(v + e, 1)) - place(u, math.max(v - e, 0))
				local normal = du:Cross(dv)
				normal = if normal.Magnitude > 1e-12 then normal.Unit else Vector3.yAxis
				if back then
					normal = -normal
				end
				Mesh.Point(b, at + normal * thick * 0.5, normal, u, v)
				local open, tip, own, extra, sway, phase, tremble, thin = paint(u, v, back)
				Mesh.Row(b, 0, open, tip, own, extra)
				Mesh.Row(b, 1, sway, phase, tremble, thin)
			end
		end
		Mesh.Grid(b, first, across + 1, along + 1, back)
	end
end

-- A flat blade along a line of points that is seen from both sides. `wide` is a list as long as `at`.
function Shapes.Blade(
	b: Mesh.Builder,
	at: { Vector3 },
	wide: { number },
	side: Vector3,
	own: number,
	sway: number,
	phase: number,
	tremble: number,
	thin: number,
	open: { number },
	tip: { number }
)
	local count = #at
	for face = 0, 1 do
		local first = b.Count
		for index = 1, count do
			local way = at[math.min(index + 1, count)] - at[math.max(index - 1, 1)]
			local normal = side:Cross(way)
			normal = if normal.Magnitude > 1e-9 then normal.Unit else Vector3.yAxis
			local t = (index - 1) / (count - 1)
			for edge = -1, 1, 2 do
				Mesh.Point(b, at[index] + side * (edge * wide[index] * 0.5), if face == 0 then normal else -normal, edge * 0.5 + 0.5, t)
				Mesh.Row(b, 0, open[1] + (open[2] - open[1]) * t, tip[1] + (tip[2] - tip[1]) * t, own, 0)
				Mesh.Row(b, 1, sway * t * t, phase, tremble * t, thin)
			end
		end
		Mesh.Grid(b, first, 2, count, face == 1)
	end
end

return Shapes
