--!strict
--!native
-- The near end of the station: the ribbed neck behind the torn ring, the white head with its
-- orange name band, and the round port on the side the tug comes from, with the tunnel in it.
-- Places are in set space: the head lies along X round the axis, the port looks to +Z.
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)
local Spine = require(script.Parent.Spine)
local Stock = require(script.Parent.Stock)

type Batch = Kit.Batch
type Patch = Kit.Patch
local S, G, M = Kit.Shape, Kit.Greeble, Kit.Mark
local v3, C = Vector3.new, CFrame.new
local LYING = CFrame.Angles(math.pi / 2, 0, 0)

local Head = {
	Radius = 21,
	From = 160,
	To = 262,
	-- The middle of the port's mouth, its radius, and how deep the tunnel goes.
	Port = v3(173, -1.5, 29),
	Mouth = 7,
	Deep = 40,
}
local RADIUS, PORT, MOUTH = Head.Radius, Head.Port, Head.Mouth

-- The port is lit by its own lamps and lies in shade: paler paint than the spine wears, or its
-- ribs and pipes stay as dark as the gaps between them.
local DOCK = {
	Metal = Stock.Shade(116, 113, 108), Aluminium = Stock.Shade(164, 159, 150), Copper = Stock.Shade(178, 116, 74),
	Black = Stock.Shade(56, 55, 54), InkBlack = Stock.Shade(30, 29, 28),
}

-- Ground of the head between two angles, 0 to +Z and 90 up, from `x0` on for `long` metres:
-- u runs along the station and v up.
local function side(radius: number, x0: number, long: number, from: number, to: number): Patch
	return {
		Width = long,
		Height = math.rad(to - from) * radius,
		Step = 6,
		At = function(u: number, v: number, h: number): CFrame
			local angle = math.rad(from) + v / radius
			local out = v3(0, math.sin(angle), math.cos(angle))
			return CFrame.fromMatrix(v3(x0 + u, 0, 0) + out * (radius + h), Vector3.xAxis, out:Cross(Vector3.xAxis), out)
		end,
	}
end

-- The same ground turned by a quarter, for the kit's plates: those bend along u only, so u runs
-- round the hull and v against the station's X.
local function round(radius: number, x0: number, long: number, from: number, to: number): Patch
	return {
		Width = math.rad(to - from) * radius,
		Height = long,
		Step = 1,
		At = function(u: number, v: number, h: number): CFrame
			local angle = math.rad(from) + u / radius
			local out = v3(0, math.sin(angle), math.cos(angle))
			return CFrame.fromMatrix(v3(x0 + long - v, 0, 0) + out * (radius + h), out:Cross(Vector3.xAxis), -Vector3.xAxis, out)
		end,
	}
end

-- A text of the hull in strokes that are cut into short pieces, so they lie on bent ground.
local function lettering(batch: Batch, ink: string, patch: Patch, u: number, v: number, text: string, height: number, weight: number, gaps: boolean): number
	local strokes, width = M.Strokes(text, height)
	local bag = Mesh.Bag(batch, ink)
	Mesh.Piece(batch)
	for _, stroke in strokes do
		for index = 1, #stroke - 1 do
			local a, b = stroke[index], stroke[index + 1]
			local way = (b - a).Unit
			local across = Vector2.new(-way.Y, way.X) * weight / 2
			-- Square ends, and at a bend just as far as the outer side of the turn needs.
			local start = a - way * weight * (if index == 1 then 0.5 else 0.2)
			local finish = b + way * weight * (if index == #stroke - 1 then 0.5 else 0.2)
			local pieces = math.max(1, math.ceil((finish - start).Magnitude / 0.8))
			for piece = 0, pieces - 1 do
				local low, high = piece / pieces, (piece + 1) / pieces
				-- A stencil has bridges, or its middles would fall out: a fifth of the stroke's width, and only
				-- in upright and level strokes. One in each arm of a K leaves four loose bars.
				if gaps and pieces >= 6 and piece == pieces // 2 and math.min(math.abs(way.X), math.abs(way.Y)) < 0.1 then
					low += weight * 0.2 / (finish - start).Magnitude
				end
				local p, q = start:Lerp(finish, low), start:Lerp(finish, high)
				local first = bag.VertexCount
				for _, point in { p - across, q - across, q + across, p + across } do
					local place = batch.Frame * patch.At(u + point.X, v + point.Y, 0.02)
					Mesh.Vertex(bag, place.Position, place.ZVector, u + point.X, v + point.Y, batch.Seed, 0, 0)
				end
				Mesh.Quad(bag, first, first + 1, first + 2, first + 3)
			end
		end
	end
	return width
end

-- A strip of small machines along the head between two angles.
local function strip(batch: Batch, x0: number, long: number, from: number, to: number, scale: number, density: number)
	G.Cover(batch, round(RADIUS, x0, long, from, to), {
		Scale = scale, Density = density, Height = 0.3, Ground = "",
		Panels = Stock.Hull, Blocks = Stock.Blocks,
		Pipes = { "Metal", "Aluminium" }, Lamps = { "LampWhite", "LampAmber" }, LampChance = 0.25,
	})
end

-- A quarter of the shaded side: large panels, most of them bare, pipe runs along the hull, and
-- machines in only a few places. `long` metres of 34 degrees.
local function belly(batch: Batch, long: number)
	local random = batch.Random
	local ground, along = round(RADIUS, 0, long, 0, 34), side(RADIUS, 0, long, 0, 34)
	local across = { 0, 0.3, 0.42, 0.72, 1 }
	for lane = 1, 4 do
		local u0, u1 = ground.Width * across[lane], ground.Width * across[lane + 1]
		-- The narrow lane is the trench of the pipes.
		if lane == 2 then
			S.Plate(batch, "Black", ground, u0, 0, u1, long, 0.04, 0.02)
			local middle = along.Height * (across[2] + across[3]) / 2
			G.Pipes(batch, "Metal", along, 0.2, long - 0.2, middle, 0.2, 3)
			G.Pipes(batch, "Aluminium", along, 0.2, long - 0.2, middle + 0.95, 0.12, 1)
			continue
		end
		local v = 0
		while v < long - 0.5 do
			local high = random:NextNumber(4.5, 9)
			if long - v - high < 3 then
				high = long - v
			end
			local rise = random:NextNumber(0.16, 0.34)
			local surface = ({ "Metal", "Metal", "Metal", "Aluminium", "White", "Metal" })[random:NextInteger(1, 6)]
			Kit.Piece(batch)
			S.Plate(batch, surface, ground, u0 + 0.09, v + 0.09, u1 - 0.09, v + high - 0.09, rise, 0.08)
			local top = G.Part(ground, u0 + 0.5, v + 0.5, u1 - 0.5, v + high - 0.5, rise)
			local kind = random:NextNumber()
			if kind < 0.28 then
				G.Cover(batch, top, {
					Scale = 1.7, Density = 0.55, Height = 0.4, Ground = "", Panels = Stock.Dark, Blocks = Stock.Blocks,
					Pipes = { "Metal", "Aluminium" }, Lamps = { "LampAmber" }, LampChance = 0.15,
				})
			elseif kind < 0.55 then
				-- One hatch or one vent on it, off its middle.
				local w, t = top.Width * random:NextNumber(0.3, 0.5), top.Height * random:NextNumber(0.2, 0.4)
				local x, y = random:NextNumber(0, top.Width - w), random:NextNumber(0, top.Height - t)
				S.Plate(batch, if random:NextNumber() < 0.5 then "Black" else "Aluminium", top, x, y, x + w, y + t, 0.2, 0.06)
			end
			v += high
		end
	end
end

local function neck(batch: Batch)
	-- A dome of long ribs that widens from the hub to the head.
	local outline = {}
	for step = 0, 10 do
		local t = step / 10
		local angle = t * math.pi / 2
		table.insert(outline, { X = 11 + 9.4 * math.sin(angle), Y = 144 + 16 * t, NX = math.cos(angle * 0.8), NY = -math.sin(angle * 0.8) * 0.4 - 0.3, Edge = 0 })
	end
	-- The lathe turns round Y, which is laid along X here.
	local along = CFrame.fromMatrix(Vector3.zero, -Vector3.yAxis, Vector3.xAxis, Vector3.zAxis)
	Kit.Piece(batch)
	S.Lathe(batch, "Black", along, outline, 64)
	for rib = 0, 59 do
		local angle = rib / 60 * math.pi * 2
		if math.sin(angle) * 0.7 + math.cos(angle) < -0.55 then
			continue
		end
		local line: { Vector3 } = {}
		for step = 0, 10, 2 do
			local corner = outline[step + 1]
			table.insert(line, v3(corner.Y, math.sin(angle) * (corner.X + 0.15), math.cos(angle) * (corner.X + 0.15)))
		end
		Kit.Piece(batch)
		S.Pipe(batch, if rib % 5 == 0 then "Aluminium" else "Metal", line, if rib % 5 == 0 then 0.34 else 0.2, { Sides = 6, Caps = false })
	end
	for band = 1, 3 do
		local corner = outline[1 + band * 3]
		Kit.Piece(batch)
		S.Cylinder(batch, "Metal", C(corner.Y, 0, 0) * CFrame.Angles(0, 0, math.pi / 2), corner.X + 0.75, 0.5, { Bevel = 0.1, Sides = 64 })
	end
	local random = batch.Random
	for _ = 1, 46 do
		local angle = math.rad(random:NextNumber(-60, 120))
		local t = random:NextNumber(0.15, 0.9)
		local radius = 11.7 + 9.4 * math.sin(t * math.pi / 2)
		local out = v3(0, math.sin(angle), math.cos(angle))
		local at = CFrame.fromMatrix(v3(144 + 16 * t, 0, 0) + out * radius, Vector3.xAxis, out:Cross(Vector3.xAxis), out)
		S.Box(batch, if random:NextNumber() < 0.5 then "LampWhite" else "LampAmber", at, v3(0.5, 0.24, 0.2), 0.02)
	end
end

local function hull(batch: Batch)
	local from, long = Head.From, Head.To - Head.From
	Kit.Piece(batch)
	local skin = side(RADIUS, from, long, -180, 180)
	-- The bare skin, in strips narrow enough to look round.
	local bag = Mesh.Bag(batch, "Hull")
	local first = bag.VertexCount
	for step = 0, 72 do
		local angle = step / 72 * skin.Height
		for x = 0, 1 do
			local place = skin.At(x * long, angle, 0)
			Mesh.Vertex(bag, place.Position, place.ZVector, x * long, angle, batch.Seed, 0, 0)
		end
	end
	for step = 0, 71 do
		-- The port goes through the skin, and its own collar covers the edge of the hole.
		local middle = (step + 0.5) * 5 - 180
		local a = first + step * 2
		if math.abs(middle) < 24 then
			local low, high = skin.At(0, step / 72 * skin.Height, 0), skin.At(0, (step + 1) / 72 * skin.Height, 0)
			for _, span in { Vector2.new(0, PORT.X - from - MOUTH - 2), Vector2.new(PORT.X - from + MOUTH + 2, long) } do
				local start = bag.VertexCount
				for corner = 0, 3 do
					local x = if corner == 1 or corner == 2 then span.Y else span.X
					local place = (if corner < 2 then low else high) * C(x, 0, 0)
					Mesh.Vertex(bag, place.Position, place.ZVector, x, 0, batch.Seed, 0, 0)
				end
				Mesh.Quad(bag, start, start + 1, start + 2, start + 3)
			end
			continue
		end
		Mesh.Quad(bag, a, a + 1, a + 3, a + 2)
	end
	-- The end that looks away along the station.
	Kit.Piece(batch)
	S.Cylinder(batch, "White", C(Head.To + 1, 0, 0) * CFrame.Angles(0, 0, -math.pi / 2), RADIUS + 0.5, 3, { Bevel = 1.2, Sides = 72 })
	S.Cylinder(batch, "Metal", C(Head.To + 4, 0, 0) * CFrame.Angles(0, 0, -math.pi / 2), RADIUS * 0.6, 6, { Bevel = 1, Sides = 48 })
	S.Cylinder(batch, "Metal", C(from + 0.4, 0, 0) * CFrame.Angles(0, 0, -math.pi / 2), RADIUS + 0.6, 1.4, { Bevel = 0.25, Sides = 72 })
end

-- What stands on the skin, from the bottom to the top.
local function rows(batch: Batch)
	local random = batch.Random
	local from, long = Head.From + 1.5, Head.To - Head.From - 2.5
	local past = PORT.X + 13
	-- The long dark channel with the windows, broken by the port.
	for _, span in { { from, PORT.X - 12 - from }, { past, Head.To - past - 1 } } do
		if span[2] < 3 then
			continue
		end
		local channel = side(RADIUS, span[1], span[2], -14, -2)
		Kit.Piece(batch)
		S.Plate(batch, "Black", channel, 0, 0, channel.Width, channel.Height, 0.15, 0.05)
		for _, v in { 0.2, channel.Height - 0.5 } do
			S.Plate(batch, "White", channel, 0, v, channel.Width, v + 0.3, 0.9, 0.08)
		end
		Spine.Windows(batch, G.Part(channel, 0, 0, channel.Width, channel.Height, 0.15), 0.4, channel.Width - 0.4, channel.Height * 0.62, 0.46, 0.5)
		Spine.Windows(batch, G.Part(channel, 0, 0, channel.Width, channel.Height, 0.15), 0.4, channel.Width - 0.4, channel.Height * 0.28, 0.4, 0.22)
		local u = 1
		while u < channel.Width - 1 do
			Kit.Piece(batch)
			S.Plate(batch, if random:NextNumber() < 0.12 then "Orange" else "Metal", channel, u, 0.3, u + 0.35, channel.Height - 0.3, 0.8, 0.05)
			u += random:NextNumber(4, 9)
		end
		strip(batch, span[1], span[2], -27, -15, 4.6, 0.38)
	end
	-- The name band. Its lettering is ours: KR-209 HALCYON.
	local band, ground = side(RADIUS, past, 72, 2, 34), round(RADIUS, past, 72, 2, 34)
	local pieces = 9
	for piece = 0, pieces - 1 do
		for row = 0, 3 do
			Kit.Piece(batch)
			S.Plate(batch, "Orange", ground, ground.Width * row / 4 + 0.03, ground.Height * piece / pieces + 0.03, ground.Width * (row + 1) / 4 - 0.03, ground.Height * (piece + 1) / pieces - 0.03, 0.22, 0.03)
		end
	end
	local paint = G.Part(band, 0, 0, band.Width, band.Height, 0.24)
	local middle = band.Height / 2
	-- The triangle, its mark, the name and the slashes.
	local size = 7.4
	for _, stroke in { { -0.56, -0.45, 0.56, -0.45 }, { 0.56, -0.45, 0, 0.5 }, { 0, 0.5, -0.56, -0.45 }, { 0, -0.08, 0, 0.16 }, { 0, -0.27, 0, -0.25 } } do
		local a = Vector2.new(6.5 + stroke[1] * size, middle + stroke[2] * size)
		local b = Vector2.new(6.5 + stroke[3] * size, middle + stroke[4] * size)
		local way = (b - a).Unit
		local across = Vector2.new(-way.Y, way.X) * 0.42
		local bag = Mesh.Bag(batch, "InkBlack")
		local count = math.max(1, math.ceil((b - a).Magnitude / 0.7))
		for piece = 0, count - 1 do
			local p, q = a:Lerp(b, piece / count) - way * 0.3, a:Lerp(b, (piece + 1) / count) + way * 0.3
			local start = bag.VertexCount
			for _, point in { p - across, q - across, q + across, p + across } do
				local place = batch.Frame * paint.At(point.X, point.Y, 0.02)
				Mesh.Vertex(bag, place.Position, place.ZVector, point.X, point.Y, batch.Seed, 0, 0)
			end
			Mesh.Quad(bag, start, start + 1, start + 2, start + 3)
		end
	end
	local width = lettering(batch, "InkBlack", paint, 13.5, middle - 2.2, "KR-209", 5.6, 1.05, true)
	lettering(batch, "InkBlack", paint, 13.7, middle - 4.6, "HALCYON", 1.3, 0.24, false)
	for slash = 0, 5 do
		local u = 13.5 + width + 3 + slash * 1.7
		lettering(batch, "InkBlack", paint, u, middle - 2.2, "/", 5.2, 0.7, false)
	end
	-- Above the band: long shelves with vents and small windows, then the calm back.
	strip(batch, PORT.X - 11, 23, 14, 35, 3.6, 0.55)
	strip(batch, from, long, 35, 47, 3.5, 0.7)
	local row = side(RADIUS, from, long, 48, 56)
	Spine.Windows(batch, row, 1, row.Width - 1, 1.2, 0.46, 0.3)
end

-- The round port: a white barrel out of the head, a ring of orange plates, and the tunnel.
local function port(batch: Batch)
	local random = batch.Random
	local mouth = C(PORT)
	-- The kit's lathes turn round Y, laid along +Z here; their Y is then metres out of the hull.
	local out = mouth * LYING
	local barrel = S.BevelledOutline({
		Vector2.new(15.1, -12), Vector2.new(14.2, -7), Vector2.new(12.2, -1.6), Vector2.new(10.9, -0.4), Vector2.new(10.5, -0.4),
	}, 0.5, false)
	Kit.Piece(batch)
	S.Lathe(batch, "Black", out, barrel, 72)
	-- Three rows of plates lie on it, each round to the mouth. Some are gone or changed, and
	-- small things stand on others.
	local rows: { { Vector2 } } = { { Vector2.new(15.3, -12), Vector2.new(14.45, -7.1) }, { Vector2.new(14.4, -6.9), Vector2.new(12.75, -2.3) }, { Vector2.new(12.6, -2.1), Vector2.new(11, -0.35) } }
	for row, ends in rows do
		local foot, top = ends[1], ends[2]
		local long = (top - foot).Magnitude
		local way = (top - foot).Unit
		local count = ({ 30, 26, 24 })[row]
		for plate = 0, count - 1 do
			if random:NextNumber() < 0.05 then
				continue
			end
			local width = math.pi * 2 / count
			local face: Patch = {
				Width = width * foot.X,
				Height = long,
				Step = 1.2,
				At = function(u: number, v: number, h: number): CFrame
					local angle = (plate + u / (width * foot.X)) * width
					local ring = v3(math.cos(angle), math.sin(angle), 0)
					local up = ring * way.X + Vector3.zAxis * way.Y
					local x = v3(-math.sin(angle), math.cos(angle), 0)
					return mouth * CFrame.fromMatrix(ring * (foot.X + way.X * v) + Vector3.zAxis * (foot.Y + way.Y * v) + x:Cross(up) * h, x, up, x:Cross(up))
				end,
			}
			-- The plates stay as wide as their foot, so they lap a little where the barrel narrows.
			local narrow = (1 - top.X / foot.X) * face.Width / 2
			Kit.Piece(batch)
			S.Plate(batch, if random:NextNumber() < 0.82 then "White" elseif random:NextNumber() < 0.5 then "Metal" else "Orange", face, 0.03 + narrow, 0.03, face.Width - 0.03 - narrow, long - 0.03, random:NextNumber(0.16, 0.22), 0.04)
			if random:NextNumber() < 0.42 then
				local w, h = random:NextNumber(0.4, 1.4), random:NextNumber(0.5, 1.8)
				local u, v = random:NextNumber(0.5, face.Width - w - 0.5), random:NextNumber(0.3, math.max(0.31, long - h - 0.3))
				if random:NextNumber() < 0.4 then
					G.Vent(batch, "Metal", G.Part(face, u, v, u + w, v + h, 0.2), 0.14)
				else
					S.Plate(batch, if random:NextNumber() < 0.5 then "Metal" else "Black", G.Part(face, 0, 0, face.Width, long, 0.2), u, v, u + w, math.min(v + h, long - 0.1), random:NextNumber(0.1, 0.5), 0.05)
				end
			end
		end
	end
	-- The orange ring, a plate and a gap 28 times round, and small things on each.
	for plate = 0, 27 do
		local a0, a1 = (plate + 0.02) / 28 * math.pi * 2, (plate + 0.98) / 28 * math.pi * 2
		local middle = (a0 + a1) / 2
		local face: Patch = {
			Width = 10.4 - 7.7,
			Height = 1,
			Step = math.huge,
			-- u outwards, v round the ring.
			At = function(u: number, v: number, h: number): CFrame
				local angle = a0 + (a1 - a0) * v
				local way = v3(math.cos(angle), math.sin(angle), 0)
				return mouth * CFrame.fromMatrix(way * (7.7 + u) + v3(0, 0, h - 0.15), way, Vector3.zAxis:Cross(way), Vector3.zAxis)
			end,
		}
		local bag = Mesh.Bag(batch, "Orange")
		Mesh.Piece(batch)
		local start = bag.VertexCount
		for step = 0, 3 do
			for u = 0, 3 do
				local metres = ({ 0, 0.06, face.Width - 0.06, face.Width })[u + 1]
				local rim = u == 0 or u == 3 or step == 0 or step == 3
				local share = ({ 0, 0.03, 0.97, 1 })[step + 1]
				local place = batch.Frame * face.At(metres, share, if rim then 0 else 0.12)
				Mesh.Vertex(bag, place.Position, place.ZVector, metres + plate * 0.7, share * 2, batch.Seed, if rim then 1 else 0.6, 0)
			end
		end
		for step = 0, 2 do
			for u = 0, 2 do
				local c = start + step * 4 + u
				Mesh.Quad(bag, c, c + 1, c + 5, c + 4)
			end
		end
		local seat = mouth * CFrame.fromMatrix(v3(math.cos(middle), math.sin(middle), 0) * 9.05 + v3(0, 0, 0.05), v3(-math.sin(middle), math.cos(middle), 0), v3(-math.cos(middle), -math.sin(middle), 0), Vector3.zAxis)
		local kind = plate % 4
		if kind == 0 then
			M.Label(batch, S.FlatPatch(seat, 1.4, 1), 0.7, 0.5, "K" .. (plate // 4 + 1), { Height = 0.34, Plate = "White" })
		elseif kind == 2 then
			Kit.Piece(batch)
			S.Box(batch, "Black", seat * C(0, 0, 0.1), v3(0.5, 1.4, 0.4), 0.05)
			S.Pipe(batch, "Aluminium", { (seat * C(-0.1, -0.9, 0.2)).Position, (seat * C(-0.1, 0.9, 0.2)).Position }, 0.06)
		elseif kind == 3 and random:NextNumber() < 0.7 then
			Kit.Piece(batch)
			S.Box(batch, "Metal", seat, v3(0.9, 0.5, 0.3), 0.04)
		end
		for _, radius in { 7.95, 10.15 } do
			for bolt = 0, 1 do
				local angle = a0 + (a1 - a0) * (0.15 + 0.7 * bolt)
				-- A peg: a cylinder's bevels are thinner than a pixel here, and there are 112 of these.
				local head = PORT + v3(math.cos(angle) * radius, math.sin(angle) * radius, 0)
				S.Pipe(batch, "Metal", { head - v3(0, 0, 0.06), head + v3(0, 0, 0.06) }, 0.07, { Sides = 6 })
			end
		end
	end
	local lip = S.BevelledOutline({ Vector2.new(7.75, -0.3), Vector2.new(7.75, 0.5), Vector2.new(MOUTH, 0.5), Vector2.new(MOUTH, -2) }, 0.12, false)
	S.Lathe(batch, "Metal", out, lip, 72)
	local rimmed = S.BevelledOutline({ Vector2.new(10.9, -0.6), Vector2.new(10.9, 0.35), Vector2.new(10.45, 0.35), Vector2.new(10.45, -0.6) }, 0.08, false)
	S.Lathe(batch, "Metal", out, rimmed, 72)

	-- The tunnel. A dark tube, ribs, long rails and pipes between them, lamps on the ribs.
	local tube = S.Inward({ { X = MOUTH + 1.6, Y = -Head.Deep, NX = 1, NY = 0, Edge = 0 }, { X = MOUTH + 1.6, Y = 0, NX = 1, NY = 0, Edge = 0 } })
	S.Lathe(batch, "Black", out, tube, 48)
	-- The ribs step inwards from the mouth to the lock, so each is seen past the one before it. Cold
	-- lamps burn near the mouth and warm ones deep inside.
	local function throat(z: number): number
		return MOUTH + 0.35 + z / Head.Deep * 1.7
	end
	for rib = 0, 12 do
		local z = -1.6 - rib * 2.9
		local broad = rib % 3 == 0
		local thin = if broad then 0.55 else 0.26
		local inner = throat(z) - (if broad then 0.35 else 0)
		Kit.Piece(batch)
		S.Lathe(batch, "Metal", out, S.BevelledOutline({
			Vector2.new(MOUTH + 1.6, z + thin), Vector2.new(inner, z + thin), Vector2.new(inner, z - thin), Vector2.new(MOUTH + 1.6, z - thin),
		}, 0.07, false), 48)
		for lamp = 0, 23 do
			if random:NextNumber() < (if broad then 0.6 else 0.3) - rib * 0.012 then
				local angle = (lamp + 0.5) / 24 * math.pi * 2
				local way = v3(math.cos(angle), math.sin(angle), 0)
				local at = mouth * CFrame.fromMatrix(way * (inner - 0.02) + v3(0, 0, z), Vector3.zAxis:Cross(way), Vector3.zAxis, way:Cross(Vector3.zAxis):Cross(Vector3.zAxis))
				S.Box(batch, if random:NextNumber() < 0.85 - rib * 0.11 then "LampWhite" else "LampAmber", at, v3(random:NextNumber(0.5, 0.95), 0.2, 0.08), 0.02)
			end
		end
	end
	-- Lattice beams run in along the ribs and meet at the lock.
	for beam = 0, 5 do
		local angle = (beam + 0.35) / 6 * math.pi * 2
		local way = v3(math.cos(angle), math.sin(angle), 0)
		S.Truss(batch, if beam % 3 == 1 then "Orange" else "Metal", PORT + way * (throat(-1) - 0.1) + v3(0, 0, -1), PORT + way * (throat(-Head.Deep) - 0.6) + v3(0, 0, -Head.Deep + 1), 0.8, { Radius = 0.07, Sides = 3, Bays = 12, Joints = false })
	end
	for line = 0, 33 do
		local angle = (line + random:NextNumber(-0.3, 0.3)) / 34 * math.pi * 2
		local radius = MOUTH + random:NextNumber(0.55, 1.3)
		local way = v3(math.cos(angle), math.sin(angle), 0) * radius
		Kit.Piece(batch)
		S.Pipe(batch, ({ "Copper", "Metal", "Aluminium", "Rubber" })[random:NextInteger(1, 4)], { PORT + way + v3(0, 0, -1 - random:NextNumber(0, 9)), PORT + way + v3(0, 0, -Head.Deep + random:NextNumber(1, 12)) }, random:NextNumber(0.05, 0.16), { Sides = 6, Caps = false })
	end
	-- Boxes on the walls between the ribs.
	for bay = 0, 11 do
		for _ = 1, 9 do
			local angle = random:NextNumber(0, math.pi * 2)
			local way = v3(math.cos(angle), math.sin(angle), 0)
			local at = mouth * CFrame.fromMatrix(way * (MOUTH + 1.1) + v3(0, 0, -3 - bay * 2.9), Vector3.zAxis:Cross(way), Vector3.zAxis, Vector3.zAxis:Cross(way):Cross(Vector3.zAxis))
			Kit.Piece(batch)
			S.Box(batch, ({ "Metal", "Black", "Metal", "Black", "Metal", "Aluminium", "Orange" })[random:NextInteger(1, 7)], at, v3(random:NextNumber(0.5, 1.7), random:NextNumber(0.6, 1.9), random:NextNumber(0.4, 1.1)), 0.05)
		end
	end
	-- Struts from the walls to the lock at the end, and cables that came loose.
	for strut = 0, 9 do
		local angle = (strut + 0.5) / 10 * math.pi * 2
		local way = v3(math.cos(angle), math.sin(angle), 0)
		S.Pipe(batch, if strut % 3 == 0 then "Orange" else "Metal", { PORT + way * (MOUTH + 0.8) + v3(0, 0, -24 - strut % 2 * 4), PORT + way * 4.6 + v3(0, 0, -Head.Deep + 1) }, 0.13)
	end
	for cable = 1, 15 do
		-- Loops that came off the ceiling, the thick ones near the mouth.
		local angle = random:NextNumber(0.15, math.pi - 0.15)
		local z = -1.5 - cable * 1.9
		local edge = throat(z)
		local a = PORT + v3(math.cos(angle), math.sin(angle), 0) * edge + v3(0, 0, z)
		local turn = angle + random:NextNumber(0.35, 0.8) * (if angle > math.pi / 2 then -1 else 1)
		local c = PORT + v3(math.cos(turn), math.sin(turn), 0) * edge + v3(0, 0, z - random:NextNumber(1, 5))
		local b = (a + c) / 2 - v3(0, random:NextNumber(1.6, 4.2), 0)
		local loose = random:NextNumber() < 0.35
		if loose then
			-- Torn off at one end: it hangs into the way and curls.
			c = a + v3(random:NextNumber(-0.8, 0.8), -random:NextNumber(2.5, 4.6), random:NextNumber(-1, 2))
			b = a:Lerp(c, 0.5) + v3(random:NextNumber(-0.7, 0.7), 0.3, random:NextNumber(-0.6, 0.6))
		end
		S.Cable(batch, ({ "Rubber", "Rubber", "Copper", "Orange" })[random:NextInteger(1, 4)], { a, b, c }, random:NextNumber(0.045, 0.1))
	end
	-- The end wall: a frame of machines round a lock with an amber ring.
	local wall = mouth * C(0, 0, -Head.Deep)
	Kit.Piece(batch)
	S.Cylinder(batch, "Black", wall * LYING, MOUTH + 1.6, 0.4, { Sides = 48 })
	G.Cover(batch, S.FlatPatch(wall * C(0, 0, 0.2), 10.6, 9.4), {
		Scale = 1.7, Density = 0.85, Height = 0.4, Panels = Stock.Dark, Blocks = Stock.Blocks, LampChance = 0.9,
	})
	Kit.Piece(batch)
	S.Box(batch, "Metal", wall * C(0, 0, 0.7), v3(6.4, 6.4, 1.2), 0.3)
	-- The door stands in a lit frame: it is what the eye goes to at the end of the way in.
	for _, side in { -1, 1 } do
		S.Box(batch, "Metal", wall * C(side * 3.75, 0, 1.1), v3(1, 7.6, 1.6), 0.15)
		S.Box(batch, "Metal", wall * C(0, side * 3.75, 1.1), v3(8.4, 1, 1.6), 0.15)
		S.Box(batch, "LampAmber", wall * C(side * 3.2, 0, 1.75), v3(0.2, 5.4, 0.12), 0.03)
		S.Box(batch, "LampAmber", wall * C(0, side * 3.2, 1.75), v3(3.6, 0.2, 0.12), 0.03)
	end
	S.Box(batch, "Black", wall * C(0, 0, 1.2), v3(5, 5, 0.8), 0.2)
	S.Cylinder(batch, "Black", wall * C(0, 0, 1.8) * LYING, 2, 0.6, { Bevel = 0.12 })
	S.Cylinder(batch, "LampAmber", wall * C(0, 0, 2) * LYING, 1.55, 0.34, { Bevel = 0.05 })
	S.Cylinder(batch, "Metal", wall * C(0, 0, 2.05) * LYING, 1.3, 0.5, { Bevel = 0.1 })
	for _, x in { -2.9, 2.9 } do
		for row = 0, 3 do
			S.Box(batch, "LampAmber", wall * C(x, -1.8 + row * 1.2, 1.35), v3(0.16, 0.7, 0.1), 0.02)
		end
	end
end

-- Small things on the rim of the port: patches on the orange ring, latches and studs on the lip. They
-- are a mesh of their own, as one more throw of the port's dice would build another tunnel.
local function trim(batch: Batch)
	local mouth = C(PORT)
	for plate = 1, 25, 4 do
		local angle = (plate + 0.5) / 28 * math.pi * 2
		local way = v3(math.cos(angle), math.sin(angle), 0)
		local seat = mouth * CFrame.fromMatrix(way * 9.05 + v3(0, 0, 0.05), v3(-way.Y, way.X, 0), -way, Vector3.zAxis)
		Kit.Piece(batch)
		S.Box(batch, if plate % 8 == 1 then "Orange" else "Metal", seat * C(0.3, -0.25, 0.02), v3(1, 0.8, 0.1), 0.03)
		S.Pipe(batch, "Black", { (seat * C(-0.7, 0.8, 0.05)).Position, (seat * C(-0.6, -0.1, 0.09)).Position, (seat * C(-0.2, -0.3, 0.1)).Position }, 0.045, { Sides = 6 })
	end
	for latch = 0, 11 do
		local angle = (latch + 0.5) / 12 * math.pi * 2
		local seat = mouth * CFrame.Angles(0, 0, angle) * C(7.3, 0, 0.5)
		Kit.Piece(batch)
		S.Box(batch, if latch % 3 == 0 then "Black" else "Metal", seat, v3(0.62, 0.5, 0.36), 0.05)
		S.Box(batch, "Metal", seat * C(0.05, 0.55, -0.04), v3(0.34, 0.3, 0.24), 0.04)
		for stud = 1, 3 do
			local at = mouth * CFrame.Angles(0, 0, angle + stud / 48 * math.pi * 2 + 0.03)
			S.Pipe(batch, "Black", { (at * C(7.45, 0, 0.45)).Position, (at * C(7.45, 0, 0.57)).Position }, 0.06, { Sides = 6 })
		end
	end
end

-- The grey tank and the masts on its back.
local function back(batch: Batch)
	Kit.Piece(batch)
	S.Tank(batch, "White", C(218, RADIUS + 5.4, -3) * CFrame.Angles(0, 0, math.pi / 2), 3.9, 46, 32)
	for _, x in { 200, 209, 218, 227, 236 } do
		Kit.Piece(batch)
		S.Cylinder(batch, "Metal", C(x, RADIUS + 5.4, -3) * CFrame.Angles(0, 0, math.pi / 2), 4.05, 0.4, { Bevel = 0.08, Sides = 32 })
		S.Box(batch, "Metal", C(x, RADIUS + 0.6, -3), v3(1.2, 4, 5), 0.1)
		S.Box(batch, "White", C(x + 2, RADIUS + 9.5, -3), v3(1.6, 0.8, 1), 0.1)
	end
end

export type Wear = { [string]: any }
function Head.Build(parent: Instance, origin: CFrame, wear: Wear)
	Stock.Build("Neck", parent, origin, neck, { Detail = 0.5, Seed = 31 })
	Stock.Build("Head", parent, origin, hull, { Detail = 1, Seed = 32, Wear = wear })
	Stock.Build("HeadRows", parent, origin, rows, { Detail = 0.25, Seed = 33 })
	task.wait()
	-- The shade below and the back are three pieces of 34 degrees and a quarter of the length.
	local long = (Head.To - Head.From - 2.5) / 4
	local tiles: { Stock.Item } = {}
	for kind = 1, 3 do
		tiles[kind] = Stock.Make("HeadTile" .. kind, function(batch)
			belly(batch, long)
		end, { Detail = 0.25, Seed = 70 + kind })
		task.wait()
	end
	for index, row in { { -62, 1, 2, 3, 1 }, { -96, 3, 1, 2, 3 }, { 57, 2, 3, 1, 2 }, { 91, 1, 3, 2, 3 } } do
		for place = 0, 3 do
			Stock.Put(tiles[row[place + 2]], parent, origin * C(Head.From + 1.5 + place * long, 0, 0) * CFrame.Angles(-math.rad(row[1] + (if index % 2 == 0 then 0 else 0.5)), 0, 0))
		end
	end
	Stock.Build("Port", parent, origin, port, { Detail = 0.5, Seed = 34, Paint = DOCK })
	Stock.Build("PortTrim", parent, origin, trim, { Detail = 0.25, Seed = 36, Paint = DOCK })
	Stock.Build("Back", parent, origin, back, { Detail = 1, Seed = 35 })
end

return Head
