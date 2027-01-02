--!strict
-- The tank that the drums stand on: a hull between two tracks, a low turret whose gun looks over the band to the crowd,
-- and a platform with a rail on top. Its own zero is on the deck, its nose looks along +Z.

local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)

local Tank = {}

local V = Vector3.new

-- A slab whose outline lies in the YZ plane, from one X to another. The outline runs counter-clockwise seen from +X.
local function slab(b: Mesh.Builder, outline: { Vector2 }, middle: Vector2, from: number, to: number, soft: number)
	-- The plate lies in XY with its thickness along Z: its X becomes -Z, and its Z becomes X.
	local at = CFrame.fromMatrix(V((from + to) / 2, 0, 0), V(0, 0, -1), V(0, 1, 0), V(1, 0, 0))
	local turned = {}
	for index, point in outline do
		turned[index] = Vector2.new(-point.X, point.Y)
	end
	Mesh.Plate(b, at, turned, Vector2.new(-middle.X, middle.Y), to - from, soft)
end

function Tank.Hull(): Mesh.Shape
	local b = Mesh.New(4096)
	-- Points of an outline are Z and Y. The nose is sloped.
	slab(b, {
		Vector2.new(2.55, 0.95),
		Vector2.new(2.1, 0.38),
		Vector2.new(-2.3, 0.38),
		Vector2.new(-2.6, 0.9),
		Vector2.new(-2.5, 1.5),
		Vector2.new(1.35, 1.5),
	}, Vector2.new(0, 0.95), -1.75, 1.75, 0.04)
	for side = -1, 1, 2 do
		-- Guards over the tracks.
		Mesh.Box(b, CFrame.new(side * 2.2, 1.42, 0), V(0.95, 0.05, 5.5))
		Mesh.Box(b, CFrame.new(side * 2.2, 1.30, 2.83) * CFrame.Angles(math.rad(35), 0, 0), V(0.95, 0.05, 0.42))
		-- Boxes and cans on the guards.
		Mesh.Box(b, CFrame.new(side * 2.25, 1.60, -0.9), V(0.6, 0.32, 1.1))
		Mesh.Box(b, CFrame.new(side * 2.25, 1.58, 0.65), V(0.5, 0.28, 0.7))
		Mesh.Bar(b, V(side * 1.95, 1.56, 1.3), V(side * 1.95, 1.56, 2.3), 0.05, 8, true)
		-- Head lamps with their cages.
		Mesh.Turn(b, CFrame.new(side * 1.35, 1.34, 2.05) * CFrame.Angles(math.rad(90), 0, 0), { Vector2.new(0.03, -0.12), Vector2.new(0.12, -0.08), Vector2.new(0.14, 0.04), Vector2.new(0.12, 0.05), Vector2.new(0.01, 0.03) }, 14)
	end
	-- Bolted plates and a visor on the slope.
	local slope = CFrame.fromMatrix(V(0, 1.24, 1.98), V(1, 0, 0), V(0, 0.42, -0.91).Unit, V(0, 0.91, 0.42).Unit)
	Mesh.Box(b, slope * CFrame.new(-0.75, 0.02, 0.03), V(0.7, 0.42, 0.08))
	Mesh.Box(b, slope * CFrame.new(-0.75, 0.05, 0.09), V(0.42, 0.10, 0.06))
	for x = -6, 6 do
		for row = -1, 1, 2 do
			Mesh.Turn(b, slope * CFrame.new(x * 0.26, row * 0.50, 0.02) * CFrame.Angles(math.rad(90), 0, 0), { Vector2.new(0.028, 0), Vector2.new(0.024, 0.02), Vector2.new(0.001, 0.028) }, 6)
		end
	end
	-- The turret: a ring, a sloped casting and the shield of the gun.
	Mesh.Turn(b, CFrame.new(0, 1.48, 0.55), {
		Vector2.new(1.18, 0), Vector2.new(1.2, 0.08), Vector2.new(1.42, 0.12), Vector2.new(1.40, 0.45), Vector2.new(1.22, 0.76), Vector2.new(1.0, 0.86), Vector2.new(0.01, 0.88),
	}, 18)
	Mesh.Box(b, CFrame.new(0, 1.98, 1.86), V(1.05, 0.56, 0.34))
	-- The platform for the drums, on legs over the engine.
	Mesh.Box(b, CFrame.new(0, 2.29, -0.75), V(4.2, 0.12, 3.5))
	for x = -1, 1, 2 do
		for z = -1, 1, 2 do
			Mesh.Bar(b, V(x * 1.9, 1.5, -0.75 + z * 1.5), V(x * 1.9, 2.26, -0.75 + z * 1.5), 0.05, 8)
		end
	end
	return Mesh.Finish(b, "ConcertTankHull")
end

-- Everything of bare metal: the gun, wheels, tracks, chains and rails.
function Tank.Metal(): Mesh.Shape
	local b = Mesh.New(16384)
	Mesh.Turn(b, CFrame.new(0, 1.98, 1.9) * CFrame.Angles(math.rad(90), 0, 0), {
		Vector2.new(0.17, 0), Vector2.new(0.17, 0.7), Vector2.new(0.115, 0.78), Vector2.new(0.10, 2.9), Vector2.new(0.15, 2.92), Vector2.new(0.15, 3.35), Vector2.new(0.115, 3.36), Vector2.new(0.075, 3.35), Vector2.new(0.07, 2.4),
	}, 16)
	for side = -1, 1, 2 do
		for wheel = 0, 5 do
			local z = -2.0 + wheel * 0.78
			local big = wheel > 0 and wheel < 5
			local radius, y = if big then 0.36 else 0.30, if big then 0.44 else 0.72
			local reach = if wheel == 0 then -0.30 elseif wheel == 5 then 0.30 else 0
			Mesh.Turn(b, CFrame.new(side * 2.2, y, z + reach) * CFrame.Angles(0, 0, math.rad(90)), {
				Vector2.new(0.02, -0.30), Vector2.new(0.10, -0.29), Vector2.new(0.12, -0.22), Vector2.new(radius * 0.8, -0.2), Vector2.new(radius, -0.27), Vector2.new(radius, 0.27), Vector2.new(radius * 0.8, 0.2), Vector2.new(0.12, 0.22), Vector2.new(0.10, 0.29), Vector2.new(0.02, 0.30),
			}, 18)
		end
		-- Links along the way round the wheels.
		local way: { Vector2 } = {}
		for step = 0, 10 do
			local a = math.rad(-90 + step * 18)
			table.insert(way, Vector2.new(2.2 + math.cos(a) * 0.36, 0.72 + math.sin(a) * 0.36))
		end
		for step = 0, 10 do
			local a = math.rad(90 + step * 18)
			table.insert(way, Vector2.new(-2.3 + math.cos(a) * 0.36, 0.72 + math.sin(a) * 0.36))
		end
		way[1], way[#way] = Vector2.new(1.6, 0.04), Vector2.new(-1.7, 0.04)
		local whole = 0
		for index, point in way do
			whole += (way[index % #way + 1] - point).Magnitude
		end
		local links, index, along = 78, 1, 0
		for link = 0, links - 1 do
			local want = link / links * whole
			while along + (way[index % #way + 1] - way[index]).Magnitude < want do
				along += (way[index % #way + 1] - way[index]).Magnitude
				index = index % #way + 1
			end
			local a, c = way[index], way[index % #way + 1]
			local d = (c - a).Unit
			local place = a + d * (want - along)
			local at = CFrame.fromMatrix(V(side * 2.2, place.Y, place.X), V(1, 0, 0), V(0, d.X, -d.Y), V(0, d.Y, d.X))
			Mesh.Box(b, at, V(0.62, 0.05, whole / links * 0.86))
			Mesh.Box(b, at * CFrame.new(0, -0.035, 0), V(0.56, 0.05, 0.045))
		end
	end
	-- Chains hung across the nose.
	for row = 0, 2 do
		local count, last = 34, nil :: Vector3?
		for link = 0, count do
			local x = (link / count * 2 - 1) * (1.7 - row * 0.16)
			local sag = (1 - (x / 1.75) ^ 2) * (0.22 + row * 0.10)
			local at = V(x, 1.20 - row * 0.2 - sag, 2.42 + row * 0.02 + 0.12 * (1 - math.abs(x) / 2))
			if last then
				local middle, way = (at + last) / 2, at - last
				local frame = CFrame.lookAt(middle, middle + way) * CFrame.Angles(0, 0, if link % 2 == 0 then math.rad(90) else 0)
				for edge = -1, 1, 2 do
					Mesh.Bar(b, frame:PointToWorldSpace(V(edge * 0.032, 0, 0.066)), frame:PointToWorldSpace(V(edge * 0.032, 0, -0.066)), 0.013, 5)
					Mesh.Bar(b, frame:PointToWorldSpace(V(-0.032, 0, edge * 0.066)), frame:PointToWorldSpace(V(0.032, 0, edge * 0.066)), 0.013, 5)
				end
			end
			last = at
		end
	end
	-- The rail behind and beside the drums, and two aerials.
	local corners = { V(-2.05, 2.35, 0.6), V(-2.05, 2.35, -2.45), V(2.05, 2.35, -2.45), V(2.05, 2.35, 0.6) }
	for index, corner in corners do
		Mesh.Bar(b, corner, corner + V(0, 0.75, 0), 0.022, 8)
		if index < 4 then
			for _, high in { 0.42, 0.75 } do
				Mesh.Bar(b, corner + V(0, high, 0), corners[index + 1] + V(0, high, 0), 0.02, 8)
			end
		end
	end
	Mesh.Bar(b, V(-1.6, 1.5, -2.4), V(-1.9, 5.0, -2.9), 0.018, 5, false, 0.005)
	Mesh.Bar(b, V(1.6, 1.5, -2.4), V(1.9, 5.0, -2.9), 0.018, 5, false, 0.005)
	return Mesh.Finish(b, "ConcertTankMetal")
end

return Tank
