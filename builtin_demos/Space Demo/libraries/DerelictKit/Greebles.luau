--!strict
--!native
-- Small machinery on a patch of ground: panels first, then boxes, vents and tanks in
-- clusters, then pipes, conduits and lamps between them, with calm places left alone.
-- All of it goes into the batch's few surfaces.

local Mesh = require(script.Parent.Mesh)
local Shapes = require(script.Parent.Shapes)
type Batch = Mesh.Batch
type Patch = Shapes.Patch

local Greebles = {}

-- A smaller patch of a patch.
function Greebles.Part(patch: Patch, u0: number, v0: number, u1: number, v1: number, h: number?): Patch
	local up = h or 0
	return {
		Width = u1 - u0,
		Height = v1 - v0,
		Step = patch.Step,
		At = function(u: number, v: number, high: number): CFrame
			return patch.At(u0 + u, v0 + v, up + high)
		end,
	}
end

-- A louvred vent that fills `patch`, standing `height` off it. 42 tris for the frame and
-- 10 or so for each slat, 200 in all; a plain plate below Detail 0.5.
function Greebles.Vent(batch: Batch, surface: string, patch: Patch, height: number)
	local w, h = patch.Width, patch.Height
	Mesh.Piece(batch)
	if batch.Detail < 0.5 then
		Shapes.Plate(batch, surface, patch, 0, 0, w, h, height)
		return
	end
	local rim = math.min(w, h) * 0.12
	Shapes.Plate(batch, surface, patch, 0, 0, w, rim, height)
	Shapes.Plate(batch, surface, patch, 0, h - rim, w, h, height)
	Shapes.Plate(batch, surface, patch, 0, rim, rim, h - rim, height)
	Shapes.Plate(batch, surface, patch, w - rim, rim, w, h - rim, height)
	Shapes.Ground(batch, "Black", Greebles.Part(patch, rim, rim, w - rim, h - rim, height * 0.1), 0.9)
	local slats = math.clamp(math.floor((h - rim * 2) / (rim * 0.75)), 3, 14)
	local bag = Mesh.Bag(batch, surface)
	for slat = 0, slats - 1 do
		local low = rim + (h - rim * 2) * (slat + 0.1) / slats
		local high = rim + (h - rim * 2) * (slat + 0.95) / slats
		-- A leaning blade and its lip.
		local first = bag.VertexCount
		for side = 0, 1 do
			local u = rim + (w - rim * 2) * side
			local a = batch.Frame * patch.At(u, low, height * 0.85)
			local b = batch.Frame * patch.At(u, high, height * 0.2)
			local lean = (a.ZVector * 0.75 + a.YVector * 0.66).Unit
			Mesh.Vertex(bag, a.Position, lean, u, low, batch.Seed, 0.9, 0)
			Mesh.Vertex(bag, b.Position, lean, u, high, batch.Seed, 0, 0.8)
			Mesh.Vertex(bag, a.Position, -a.YVector, u, low, batch.Seed, 0.9, 0)
			Mesh.Vertex(bag, (batch.Frame * patch.At(u, low, height * 0.6)).Position, -a.YVector, u, low, batch.Seed, 0.2, 0.6)
		end
		Mesh.Quad(bag, first, first + 4, first + 5, first + 1)
		Mesh.Quad(bag, first + 3, first + 7, first + 6, first + 2)
	end
end

-- A lamp: a dark housing and a glowing face. `light` is a lamp surface. 180 tris, 84 at Detail 0.5.
function Greebles.Lamp(batch: Batch, light: string, patch: Patch, u0: number, v0: number, u1: number, v1: number, height: number)
	local rim = math.min(u1 - u0, v1 - v0) * 0.2
	Mesh.Piece(batch)
	Shapes.Plate(batch, "Black", patch, u0, v0, u1, v1, height)
	Shapes.Plate(batch, light, Greebles.Part(patch, 0, 0, patch.Width, patch.Height, height), u0 + rim, v0 + rim, u1 - rim, v1 - rim, height * 0.35)
end

-- Pipes side by side along u from `u0` to `u1`, with clamps. 160 tris a metre each, 60 at 0.5.
function Greebles.Pipes(batch: Batch, surface: string, patch: Patch, u0: number, u1: number, v: number, radius: number, count: number)
	local pieces = math.max(1, math.ceil((u1 - u0) / patch.Step))
	for pipe = 0, count - 1 do
		local across = v + (pipe - (count - 1) / 2) * radius * 2.7
		local line: { Vector3 } = {}
		table.insert(line, patch.At(u0, across, -radius).Position)
		for piece = 0, pieces do
			table.insert(line, patch.At(u0 + radius * 2 + (u1 - u0 - radius * 4) * piece / pieces, across, radius * 1.5).Position)
		end
		table.insert(line, patch.At(u1, across, -radius).Position)
		Mesh.Piece(batch)
		Shapes.Pipe(batch, surface, line, radius, { Caps = false })
	end
	local apart = math.max(radius * 24, 0.2)
	local clamps = if batch.Detail < 0.5 then 0 else math.floor((u1 - u0) / apart)
	for clamp = 1, clamps do
		local u = u0 + (u1 - u0) * clamp / (clamps + 1)
		local half = count * radius * 1.35 + radius
		Shapes.Plate(batch, "Metal", patch, u - radius * 1.1, v - half, u + radius * 1.1, v + half, radius * 2.75, radius * 0.4)
	end
end

-- A line that runs along u and steps sideways, as conduits go round things.
local function Conduit(batch: Batch, surface: string, patch: Patch, u0: number, u1: number, v: number, radius: number, steps: number)
	local line: { Vector3 } = {}
	local random = batch.Random
	local at = v
	local count = math.max(1, steps)
	local lift = radius * 1.3
	table.insert(line, patch.At(u0, at, -radius).Position)
	for step = 0, count do
		local u = u0 + radius * 3 + (u1 - u0 - radius * 6) * step / count
		table.insert(line, patch.At(u, at, lift).Position)
		if step < count then
			-- Bent ground needs a point now and then, or the line cuts through it.
			local pieces = math.floor((u1 - u0) / count / (patch.Step * 1.4))
			for piece = 1, pieces do
				table.insert(line, patch.At(u + (u1 - u0 - radius * 6) / count * piece / (pieces + 1), at, lift).Position)
			end
		end
		if step > 0 and step < count then
			at = math.clamp(at + (random:NextInteger(0, 1) * 2 - 1) * random:NextNumber(4, 14) * radius, radius * 2, patch.Height - radius * 2)
			table.insert(line, patch.At(u, at, lift).Position)
		end
	end
	table.insert(line, patch.At(u1, at, -radius).Position)
	Mesh.Piece(batch)
	Shapes.Pipe(batch, surface, line, radius, { Caps = false, Bend = radius * 2 })
end

export type CoverOptions = {
	-- Size of the big panels in metres: 3 for a hull, 0.6 for a wall beside the camera.
	Scale: number?,
	-- How full the clusters are and how much of the patch they take, 0 to 1.
	Density: number?,
	-- Tallest block as a share of Scale, 0.35 unless said.
	Height: number?,
	-- Surfaces of the panels and of the blocks on them, picked by chance.
	Panels: { string }?,
	Blocks: { string }?,
	Pipes: { string }?,
	Lamps: { string }?,
	-- Lamps for each cluster panel, 0.35 unless said.
	LampChance: number?,
	-- What shows between the panels; "" for none.
	Ground: string?,
}

local function Pick(random: Random, list: { string }): string
	return list[random:NextInteger(1, #list)]
end

-- Fills one panel of a cluster with middle-sized things.
local function Fill(batch: Batch, patch: Patch, scale: number, tallest: number, blocks: { string }, pipes: { string }, full: number)
	local random = batch.Random
	local w, h = patch.Width, patch.Height
	local kind = random:NextNumber()
	local gap = math.min(w, h) * 0.08
	if kind < 0.18 and w > h * 0.8 then
		Greebles.Vent(batch, Pick(random, blocks), Greebles.Part(patch, gap, gap, w - gap, h - gap), tallest * 0.3)
	elseif kind < 0.34 then
		-- A tank lying along u, in two cradles.
		local radius = math.min(h * 0.3, tallest * 0.8, w * 0.25)
		local surface = Pick(random, blocks)
		local middle = patch.At(w / 2, h / 2, radius * 1.05)
		Mesh.Piece(batch)
		Shapes.Tank(batch, surface, middle * CFrame.Angles(0, 0, math.pi / 2), radius, w - gap * 2, math.max(6, math.ceil(16 * batch.Detail)))
		for _, side in { 0.28, 0.72 } do
			Shapes.Plate(batch, "Metal", patch, w * side - radius * 0.12, h / 2 - radius * 1.1, w * side + radius * 0.12, h / 2 + radius * 1.1, radius * 0.9)
		end
	elseif kind < 0.5 then
		local radius = math.min(h * 0.07, tallest * 0.18)
		Greebles.Pipes(batch, Pick(random, pipes), patch, gap, w - gap, h / 2, radius, math.clamp(math.floor(h / radius / 3.2), 2, 6))
	else
		-- Blocks in a loose grid, the tall ones together.
		local columns = math.max(1, math.round(w / scale * random:NextInteger(2, 4)))
		local rows = math.max(1, math.round(h / scale * random:NextInteger(2, 4)))
		for column = 0, columns - 1 do
			for row = 0, rows - 1 do
				if random:NextNumber() > full then
					continue
				end
				local cw, ch = (w - gap) / columns, (h - gap) / rows
				local u, v = gap / 2 + column * cw, gap / 2 + row * ch
				local tall = tallest * random:NextNumber(0.12, 1) ^ 1.8
				local inset = math.min(cw, ch) * random:NextNumber(0.04, 0.2)
				Mesh.Piece(batch)
				local surface = Pick(random, blocks)
				Shapes.Plate(batch, surface, patch, u + inset, v + inset, u + cw - inset, v + ch - inset, tall)
				-- A second, smaller step on top gives the third size.
				if random:NextNumber() < 0.55 and batch.Detail >= 0.5 then
					local more = inset + math.min(cw, ch) * 0.16
					local top = Greebles.Part(patch, u + more, v + more, u + cw - more, v + ch - more, tall)
					if random:NextNumber() < 0.4 then
						Greebles.Vent(batch, "Metal", top, tall * 0.25 + 0.004)
					else
						Shapes.Plate(batch, Pick(random, blocks), top, 0, 0, top.Width * random:NextNumber(0.4, 1), top.Height, tall * 0.3 + 0.004)
					end
				end
			end
		end
	end
end

-- Covers a patch with machinery. Triangles for a square metre at Scale 1 and Density 0.5:
-- about 2,000 at Detail 1, 900 at 0.5 and 260 at 0.25; four times fewer at twice the Scale,
-- so 10 by 10 m of hull at Scale 3 are 22,000, 10,000 or 2,900.
function Greebles.Cover(batch: Batch, patch: Patch, options: CoverOptions?)
	local choice: CoverOptions = options or {}
	local random = batch.Random
	local scale = choice.Scale or 3
	local density = choice.Density or 0.5
	local tallest = scale * (choice.Height or 0.35)
	local panels = choice.Panels or { "Metal", "Metal", "White", "Black" }
	local blocks = choice.Blocks or { "Metal", "Metal", "White", "Black", "Aluminium" }
	local pipes = choice.Pipes or { "Metal", "Copper", "Rubber" }
	local lamps = choice.Lamps or { "LampAmber", "LampWhite" }
	local chance = choice.LampChance or 0.35
	local fine = batch.Detail >= 0.5
	local ground = choice.Ground or "Black"
	if ground ~= "" then
		Mesh.Piece(batch)
		Shapes.Ground(batch, ground, patch, 0.7)
	end
	local offset = random:NextNumber() * 100

	-- Where the ground is busy: a slow noise, so clusters and calm places take turns.
	local function busy(u: number, v: number): number
		local slow = math.noise(u / scale / 3.1 + offset, v / scale / 3.1, offset) + 0.5
		return math.clamp((slow + density - 0.62) / 0.3, 0, 1)
	end

	-- Cuts the ground in two again and again; the pieces are the big panels.
	local function cut(u0: number, v0: number, u1: number, v1: number, depth: number)
		local w, h = u1 - u0, v1 - v0
		local limit = scale * random:NextNumber(0.7, 1.7)
		if depth < 14 and (w > limit or h > limit) then
			local share = random:NextNumber(0.32, 0.68)
			if w > h * random:NextNumber(0.75, 1.3) then
				cut(u0, v0, u0 + w * share, v1, depth + 1)
				cut(u0 + w * share, v0, u1, v1, depth + 1)
			else
				cut(u0, v0, u1, v0 + h * share, depth + 1)
				cut(u0, v0 + h * share, u1, v1, depth + 1)
			end
			return
		end
		local gap = scale * 0.012
		local here = busy((u0 + u1) / 2, (v0 + v1) / 2)
		local lift = scale * random:NextNumber(0.01, 0.04) + here * scale * 0.03
		Mesh.Piece(batch)
		Shapes.Plate(batch, Pick(random, panels), patch, u0 + gap, v0 + gap, u1 - gap, v1 - gap, lift)
		local top = Greebles.Part(patch, u0 + gap * 2, v0 + gap * 2, u1 - gap * 2, v1 - gap * 2, lift)
		if top.Width <= gap or top.Height <= gap then
			return
		end
		if here > 0.05 and random:NextNumber() < 0.35 + here then
			Fill(batch, top, scale, tallest * (0.35 + 0.65 * here), blocks, pipes, 0.35 + 0.5 * here)
			if random:NextNumber() < chance then
				local size = scale * 0.05
				local u, v = random:NextNumber(0.1, 0.8) * top.Width, random:NextNumber(0.05, 0.9) * top.Height
				local row = random:NextInteger(1, 3)
				for lamp = 0, row - 1 do
					local place = u + lamp * size * 2.6
					if place + size * 2 < top.Width then
						Greebles.Lamp(batch, Pick(random, lamps), top, place, v, place + size * 2, v + size, tallest * 0.5)
					end
				end
			end
		elseif fine and random:NextNumber() < 0.5 then
			-- Calm panels still have a hatch or a small box near one corner.
			local size = scale * random:NextNumber(0.08, 0.16)
			local u = if random:NextNumber() < 0.5 then size * 0.4 else math.max(top.Width - size * 1.8, 0)
			local v = if random:NextNumber() < 0.5 then size * 0.4 else math.max(top.Height - size * 1.4, 0)
			Shapes.Plate(batch, Pick(random, blocks), top, u, v, math.min(u + size * 1.4, top.Width), math.min(v + size, top.Height), scale * 0.02)
		end
	end
	cut(0, 0, patch.Width, patch.Height, 0)

	-- Long thin lines tie the clusters together.
	if fine then
		local lines = math.floor(patch.Width * patch.Height / (scale * scale) * (0.12 + density * 0.3))
		for _ = 1, lines do
			local long = math.min(scale * random:NextNumber(1.2, 4), patch.Width * 0.95)
			local u = random:NextNumber() * (patch.Width - long)
			local v = random:NextNumber(0.06, 0.94) * patch.Height
			if busy(u + long / 2, v) > 0 or random:NextNumber() < 0.3 then
				local radius = scale * random:NextNumber(0.006, 0.016)
				local together = random:NextInteger(1, 3)
				local surface = Pick(random, pipes)
				local lifted = Greebles.Part(patch, 0, 0, patch.Width, patch.Height, scale * 0.07)
				if together > 1 then
					Greebles.Pipes(batch, surface, lifted, u, u + long, v, radius, together)
				else
					Conduit(batch, surface, lifted, u, u + long, v, radius, random:NextInteger(1, 3))
				end
			end
		end
	end
end

return Greebles
