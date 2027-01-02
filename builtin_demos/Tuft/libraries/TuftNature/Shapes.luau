--!strict
--!native
--!optimize 2
-- Meshes put together point by point in one buffer. Luau is slow per point here, so shapes stay at a few
-- thousand points, are made once, and are shared by every copy.

local Skins = require(script.Parent.Skins)

local Shapes = {}

-- Position, normal, coordinates, colour, and two free rows of four. For things that wear a skin the first
-- row is moss, shade, 0 and whether the second row is the point's own place. For ground it is how much of
-- the first three surfaces shows. For plants the colour is linear light with the open sky as fourth number,
-- and the second row is metres of lean, metres of shake, phase, and what it is made of.
local STRIDE = 80

export type Shape = { Id: string, Low: Vector3, High: Vector3 }

export type Builder = {
	Points: buffer,
	Order: buffer,
	Welds: buffer,
	Count: number,
	Corners: number,
	Low: Vector3,
	High: Vector3,
	-- Some point has a colour of its own.
	Painted: boolean,
}

function Shapes.New(points: number?): Builder
	local room = points or 1024
	return {
		Points = buffer.create(room * STRIDE),
		Order = buffer.create(room * 6 * 4),
		Welds = buffer.create(room * 4),
		Count = 0,
		Corners = 0,
		Low = Vector3.one * math.huge,
		High = Vector3.one * -math.huge,
		Painted = false,
	}
end

local function Grown(old: buffer, need: number): buffer
	if buffer.len(old) >= need then
		return old
	end
	local larger = buffer.create(math.max(need, buffer.len(old) * 2))
	buffer.copy(larger, 0, old)
	return larger
end

-- Adds a point and returns its place in the order, from 0. A `colour` shows on a surface whose look has
-- `Points` set.
function Shapes.Point(b: Builder, at: Vector3, normal: Vector3, u: number, v: number, colour: Vector3?): number
	local index = b.Count
	local bytes, offset = b.Points, index * STRIDE
	if offset + STRIDE > buffer.len(bytes) then
		bytes = Grown(bytes, offset + STRIDE)
		b.Points = bytes
	end
	if index * 4 + 4 > buffer.len(b.Welds) then
		b.Welds = Grown(b.Welds, index * 4 + 4)
	end
	local paint = colour or Vector3.one
	b.Painted = b.Painted or colour ~= nil
	buffer.writef32(bytes, offset, at.X)
	buffer.writef32(bytes, offset + 4, at.Y)
	buffer.writef32(bytes, offset + 8, at.Z)
	buffer.writef32(bytes, offset + 12, normal.X)
	buffer.writef32(bytes, offset + 16, normal.Y)
	buffer.writef32(bytes, offset + 20, normal.Z)
	buffer.writef32(bytes, offset + 24, u)
	buffer.writef32(bytes, offset + 28, v)
	buffer.writef32(bytes, offset + 32, paint.X)
	buffer.writef32(bytes, offset + 36, paint.Y)
	buffer.writef32(bytes, offset + 40, paint.Z)
	buffer.writeu32(b.Welds, index * 4, index)
	b.Low, b.High = vector.min(b.Low, at), vector.max(b.High, at)
	b.Count = index + 1
	return index
end

-- The two free rows of the point made last, or of `index`.
function Shapes.Row(b: Builder, row: number, x: number, y: number, z: number, w: number, index: number?)
	local offset = (index or b.Count - 1) * STRIDE + 48 + row * 16
	local bytes = b.Points
	buffer.writef32(bytes, offset, x)
	buffer.writef32(bytes, offset + 4, y)
	buffer.writef32(bytes, offset + 8, z)
	buffer.writef32(bytes, offset + 12, w)
end

function Shapes.Place(b: Builder, index: number): Vector3
	local offset = index * STRIDE
	return Vector3.new(
		buffer.readf32(b.Points, offset),
		buffer.readf32(b.Points, offset + 4),
		buffer.readf32(b.Points, offset + 8)
	)
end

-- Counter-clockwise from outside.
function Shapes.Triangle(b: Builder, first: number, second: number, third: number)
	local order, offset = b.Order, b.Corners * 4
	if offset + 12 > buffer.len(order) then
		order = Grown(order, offset + 12)
		b.Order = order
	end
	buffer.writeu32(order, offset, first)
	buffer.writeu32(order, offset + 4, second)
	buffer.writeu32(order, offset + 8, third)
	b.Corners += 3
end

-- One corner is the same point as another, so the light runs on over the seam between them.
function Shapes.Weld(b: Builder, index: number, same: number)
	buffer.writeu32(b.Welds, index * 4, same)
end

export type Knot = { At: Vector3, Radius: number }

export type Tube = {
	Sides: number,
	-- What to add to the radius at an angle, 0 to 1 round, `along` metres from the start.
	Relief: ((turn: number, along: number, knot: number) -> number)?,
	-- Moss and shade there.
	Paint: ((turn: number, along: number, knot: number) -> (number, number))?,
	Close: boolean?,
	Colour: Vector3?,
	-- For plants: a colour for every point instead, where a trunk is too far off for a painted surface.
	Tone: ((turn: number, along: number) -> Vector3)?,
	-- For plants: lean, shake, phase and tissue at `along` metres.
	Sway: ((along: number) -> (number, number, number, number))?,
}

-- A tube through knots, coordinates in metres: round it, then along it.
function Shapes.Tube(b: Builder, knots: { Knot }, options: Tube)
	local sides, first = options.Sides, b.Count
	local side = Vector3.xAxis
	local along = 0
	-- A plant has its colour in the first free row.
	local colour = if options.Sway then nil else options.Colour
	for index, knot in knots do
		local before, after = knots[math.max(index - 1, 1)], knots[math.min(index + 1, #knots)]
		local way = (after.At - before.At).Unit
		side = side - way * side:Dot(way)
		side = if side.Magnitude < 0.05 then way:Cross(Vector3.zAxis).Unit else side.Unit
		local other = way:Cross(side)
		if index > 1 then
			along += (knot.At - knots[index - 1].At).Magnitude
		end
		-- Whole metres round, so that the tile meets itself at the seam.
		local around = math.max(math.round(knots[1].Radius * 6.28 / 1.5), 1) * 1.5
		for step = 0, sides do
			local turn = (step % sides) / sides
			local angle = turn * 2 * math.pi
			local out = side * math.cos(angle) + other * math.sin(angle)
			local radius = knot.Radius
			if options.Relief then
				radius += options.Relief(turn, along, index)
			end
			local point = Shapes.Point(b, knot.At + out * radius, out, step / sides * around, along, colour)
			if options.Paint then
				local moss, shade = options.Paint(turn, along, index)
				Shapes.Row(b, 0, moss, shade, 0, 0)
			end
			if options.Sway then
				local paint = if options.Tone then options.Tone(turn, along) else options.Colour or Vector3.one
				Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, 0.7)
				Shapes.Row(b, 1, options.Sway(along))
			end
			if step == sides then
				Shapes.Weld(b, point, point - sides)
			end
		end
	end
	for ring = 0, #knots - 2 do
		for step = 0, sides - 1 do
			local a = first + ring * (sides + 1) + step
			local c = a + sides + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	if options.Close then
		for _, last in { false, true } do
			local knot = if last then knots[#knots] else knots[1]
			local beside = if last then knots[#knots - 1] else knots[2]
			local normal = (knot.At - beside.At).Unit
			local ring = first + (if last then (#knots - 1) * (sides + 1) else 0)
			local middle = Shapes.Point(b, knot.At, normal, 0, 0, colour)
			local function wear()
				if options.Sway then
					local paint = options.Colour or Vector3.one
					Shapes.Row(b, 0, paint.X, paint.Y, paint.Z, 0.7)
					Shapes.Row(b, 1, options.Sway(if last then along else 0))
				end
			end
			wear()
			local rim = b.Count
			for step = 0, sides do
				local place = Shapes.Place(b, ring + step)
				Shapes.Point(b, place, normal, (place - knot.At).X, (place - knot.At).Z, colour)
				wear()
			end
			for step = 0, sides - 1 do
				if last then
					Shapes.Triangle(b, middle, rim + step, rim + step + 1)
				else
					Shapes.Triangle(b, middle, rim + step + 1, rim + step)
				end
			end
		end
	end
end

export type Sway = (along: number) -> (number, number, number, number)

-- A leaf: a strip bent along `spine`, `wide` metres at its widest, folded a little along the middle. `open` is
-- how much sky its foot sees, and its tip always sees all. `sway` is asked from 0 at the foot to 1.
function Shapes.Leaf(
	b: Builder,
	spine: { Vector3 },
	side: Vector3,
	wide: number,
	colour: Vector3,
	tip: Vector3,
	open: number,
	sway: Sway
)
	local first = b.Count
	local count = #spine
	for index, at in spine do
		local t = (index - 1) / (count - 1)
		local way = (spine[math.min(index + 1, count)] - spine[math.max(index - 1, 1)]).Unit
		local normal = side:Cross(way).Unit
		local half = wide * 0.5 * math.sin(math.clamp(t * 0.93 + 0.07, 0, 1) ^ 0.75 * math.pi)
		local paint = colour:Lerp(tip, t)
		local lift = normal * half * 0.35
		for corner = -1, 1 do
			local place = at + side * (corner * half) + (if corner == 0 then Vector3.zero else lift)
			local shown = if corner == 0 then paint * 0.8 else paint
			Shapes.Point(b, place, (normal - side * corner * 0.7).Unit, corner * 0.5 + 0.5, t)
			Shapes.Row(b, 0, shown.X, shown.Y, shown.Z, open + (1 - open) * t)
			Shapes.Row(b, 1, sway(t))
		end
	end
	for index = 0, count - 2 do
		for half = 0, 1 do
			local a = first + index * 3 + half
			Shapes.Triangle(b, a, a + 1, a + 3)
			Shapes.Triangle(b, a + 1, a + 4, a + 3)
		end
	end
end

-- The engine takes a mesh at the end of a frame, and whoever hands one over waits for that. Waiting for each made
-- one frame a mesh, which was most of the loading. So most go off by themselves and only every one of so many waits.
-- A part or a plant may name a mesh that is still on its way.
local TOGETHER = 24
local sent = 0
-- Meshes on their way, by name, and the names of those the engine would not take.
local coming: { [string]: number } = {}
local refused: { string } = {}

-- Waits until every mesh handed over so far is in, `seconds` at most (20 when left out). Returns how many are
-- missing, refused or late, and their names. Call it before a set is shown.
function Shapes.Settle(seconds: number?): (number, { string })
	local last = DateTime.now().UnixTimestampMillis + (seconds or 20) * 1000
	while next(coming) ~= nil and DateTime.now().UnixTimestampMillis < last do
		task.wait()
	end
	local missing = table.clone(refused)
	for name, count in coming do
		for _ = 1, count do
			table.insert(missing, name)
		end
	end
	return #missing, missing
end

-- Uploads what was built. `smooth` works the normals out from the triangles; without it the given ones stay.
function Shapes.Finish(b: Builder, name: string, smooth: boolean?): Shape
	assert(b.Corners > 0, `{name}: nothing was built`)
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = Skins.Store
	local points = buffer.create(b.Count * STRIDE)
	buffer.copy(points, 0, b.Points, 0, b.Count * STRIDE)
	local order = buffer.create(b.Corners * 4)
	buffer.copy(order, 0, b.Order, 0, b.Corners * 4)
	local layout: EditableMeshBufferLayout = {
		VertexCount = b.Count,
		IndexFormat = "u32",
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		UV = 24,
		-- As a free attribute and not as the mesh's own `Color`, of which every shade is a draw call.
		Attribute2 = if b.Painted then 32 else nil,
		Attribute0 = 48,
		Attribute1 = 64,
	}
	local welds = if smooth then buffer.create(b.Count * 4) else nil
	if welds then
		buffer.copy(welds, 0, b.Welds, 0, b.Count * 4)
	end
	local function upload()
		local taken, why = pcall(function()
			assert(mesh:SetGeometryFromBuffer(layout, points, order), "the geometry was refused")
			if welds then
				assert(mesh:SetVertexStreamFromBuffer("Weld", welds), "the seams were refused")
				assert(mesh:RecalculateNormals(), "the normals were refused")
			end
		end)
		coming[name] = (coming[name] or 1) - 1
		if coming[name] <= 0 then
			coming[name] = nil
		end
		if not taken then
			table.insert(refused, name)
			-- In a thread of its own: the log shows an error, and what is being built goes on.
			task.spawn(function()
				error(`{name}: {why}`, 0)
			end)
		end
	end
	coming[name] = (coming[name] or 0) + 1
	sent += 1
	if sent % TOGETHER == 0 then
		upload()
	else
		task.spawn(upload)
	end
	return { Id = mesh.ContentId, Low = b.Low, High = b.High }
end

-- A part that shows a shape. `at` is where the shape's own zero goes, `scale` is for each of its axes.
function Shapes.Part(name: string, shape: Shape, material: Material, at: CFrame, parent: Instance?, scale: Vector3?): MeshPart
	local grow = scale or Vector3.one
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanTouch = false
	part.CanQuery = false
	part.Size = ((shape.High - shape.Low) * grow):Max(Vector3.one * 0.01)
	part.CFrame = at * CFrame.new((shape.High + shape.Low) * 0.5 * grow)
	part.MeshId = shape.Id
	part.Color = Color3.new(1, 1, 1)
	part.MaterialInstance = material
	-- No parent is allowed: the caller places it later.
	part.Parent = parent :: Instance
	return part
end

-- A number from 0 to 1 that depends on whole numbers alone.
function Shapes.Chance(seed: number, index: number, salt: number?): number
	local h = bit32.bxor(
		(seed * 73856093) % 4294967296,
		(index * 19349663 + 0x9e37) % 4294967296,
		((salt or 0) * 83492791) % 4294967296
	)
	h = (bit32.bxor(h, bit32.rshift(h, 13)) % 65536 * 40503 + bit32.rshift(h, 16) * 30011) % 4294967296
	h = bit32.bxor(h, bit32.rshift(h, 11))
	return (h * 0.6180339887 + index * 0.7548776662) % 1
end

return Shapes
