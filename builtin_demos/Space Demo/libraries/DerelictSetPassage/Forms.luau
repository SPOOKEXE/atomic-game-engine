--!strict
--!native
-- Shapes only the passage has: bulkheads with a rounded hole, puffed padding, a duffel bag,
-- and flat sheets. They write into the kit's batches as its own shapes do.
local Kit = script.Parent.Parent.DerelictKit
local Mesh = require(Kit.Mesh)
local Shapes = require(Kit.Shapes)

type Batch = Mesh.Batch
type Patch = Shapes.Patch

local Forms = {}

-- Ground on a wall: `left` faces +X, the other -X. It runs from `z0` to `z1` whichever is
-- nearer, and its u goes to the right for someone who looks at it.
function Forms.Wall(left: boolean, x: number, z0: number, z1: number, y0: number, y1: number): Patch
	local at = Vector3.new(x, (y0 + y1) / 2, (z0 + z1) / 2)
	local frame = if left
		then CFrame.fromMatrix(at, -Vector3.zAxis, Vector3.yAxis, Vector3.xAxis)
		else CFrame.fromMatrix(at, Vector3.zAxis, Vector3.yAxis, -Vector3.xAxis)
	return Shapes.FlatPatch(frame, math.abs(z1 - z0), y1 - y0)
end

-- Ground that faces the camera, down the corridor.
function Forms.Facing(x0: number, x1: number, y0: number, y1: number, z: number): Patch
	return Shapes.FlatPatch(CFrame.new((x0 + x1) / 2, (y0 + y1) / 2, z), x1 - x0, y1 - y0)
end

-- The floor, u to the right and v away from the camera.
function Forms.Floor(x0: number, x1: number, z0: number, z1: number, y: number): Patch
	local at = Vector3.new((x0 + x1) / 2, y, (z0 + z1) / 2)
	return Shapes.FlatPatch(CFrame.fromMatrix(at, Vector3.xAxis, -Vector3.zAxis, Vector3.yAxis), x1 - x0, math.abs(z1 - z0))
end

-- The ceiling, u to the right and v towards the camera.
function Forms.Ceiling(x0: number, x1: number, z0: number, z1: number, y: number): Patch
	local at = Vector3.new((x0 + x1) / 2, y, (z0 + z1) / 2)
	return Shapes.FlatPatch(CFrame.fromMatrix(at, Vector3.xAxis, Vector3.zAxis, -Vector3.yAxis), x1 - x0, math.abs(z1 - z0))
end

-- A colour as a picker shows it. Color3.fromRGB holds its numbers as light, which leaves
-- dark paint pale.
function Forms.Seen(r: number, g: number, b: number): Color3
	return Color3.new((r / 255) ^ 2.2, (g / 255) ^ 2.2, (b / 255) ^ 2.2)
end

-- How worn a place is: how far its paint is knocked off, and how much dirt lies there. 1 is
-- what the kit gives a bevel and a corner, and both may go to 1.5.
export type Wear = (u: number, v: number) -> (number, number)

-- Dirt of a sheet that is `wide` by `tall`: a thin line of it along the joins.
function Forms.Joins(wide: number, tall: number, u: number, v: number): number
	return 1.5 * math.exp(-math.max(math.min(u, wide - u, v, tall - v), 0) / 0.028)
end

-- Steps from 0 to `long`, close together at both ends where the dirt of the joins lies, and at
-- most `apart` between them.
function Forms.Steps(long: number, apart: number): { number }
	local list = { 0, 0.02, 0.06 }
	local count = math.max(1, math.ceil((long - 0.12) / apart))
	for index = 1, count - 1 do
		table.insert(list, 0.06 + (long - 0.12) * index / count)
	end
	for _, back in { 0.06, 0.02, 0 } do
		table.insert(list, long - back)
	end
	return list
end

-- A plate over the whole of a patch whose face is worn by place, and not only at its bevels as
-- the kit's plate is. The kit's surfaces do the rest. Below Detail 1 it is the kit's plate.
-- `apart` is the most between two places that are asked, and `across` the same for u alone.
function Forms.Leaf(batch: Batch, surface: string, patch: Patch, high: number, bevel: number, apart: number, wear: Wear, across: number?)
	if batch.Detail < 1 then
		Shapes.Plate(batch, surface, patch, 0, 0, patch.Width, patch.Height, high, bevel)
		return
	end
	-- The face lies a hair over the plate that has the edges.
	Shapes.Plate(batch, surface, patch, 0, 0, patch.Width, patch.Height, high - 0.0005, bevel)
	local bag = Mesh.Bag(batch, surface)
	local wide, tall = patch.Width - bevel * 2, patch.Height - bevel * 2
	local columns, rows = Forms.Steps(wide, across or apart), Forms.Steps(tall, apart)
	local first = bag.VertexCount
	for _, along in columns do
		for _, up in rows do
			local u, v = bevel + along, bevel + up
			local place = batch.Frame * patch.At(u, v, high)
			local edge, dirt = wear(u, v)
			Mesh.Vertex(bag, place.Position, place.ZVector, u, v, batch.Seed, math.clamp(edge, 0, 1.5), math.clamp(dirt, 0, 1.5))
		end
	end
	for column = 0, #columns - 2 do
		for row = 0, #rows - 2 do
			local a = first + column * #rows + row
			Mesh.Quad(bag, a, a + #rows, a + #rows + 1, a + 1)
		end
	end
end

-- A mark that something left in passing: a sliver `long` by `wide` with a point at either end,
-- its middle at (u, v) and turned by some degrees. Dark ink is the rubber of a boot, bare metal
-- a scratch that shines. 2 triangles.
function Forms.Scuff(batch: Batch, surface: string, patch: Patch, u: number, v: number, long: number, wide: number, degrees: number)
	local bag = Mesh.Bag(batch, surface)
	local c, s = math.cos(math.rad(degrees)), math.sin(math.rad(degrees))
	local first = bag.VertexCount
	-- Thickest before its middle, as pressure goes.
	for _, corner in { Vector2.new(-long / 2, 0), Vector2.new(-long * 0.12, -wide / 2), Vector2.new(long / 2, 0), Vector2.new(-long * 0.05, wide / 2) } do
		local x, y = u + corner.X * c - corner.Y * s, v + corner.X * s + corner.Y * c
		local place = batch.Frame * patch.At(x, y, 0.0008)
		Mesh.Vertex(bag, place.Position, place.ZVector, x, y, batch.Seed, 0, 0)
	end
	Mesh.Quad(bag, first, first + 1, first + 2, first + 3)
end

-- A flat plate with a rounded hole, seen from both sides: `at` is the middle of the hole,
-- `low` and `high` the corners of the plate round it.
function Forms.Bulkhead(batch: Batch, surface: string, at: CFrame, wide: number, tall: number, corner: number, low: Vector2, high: Vector2, deep: number)
	Mesh.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local outline = Shapes.RoundedOutline(wide, tall, corner, math.max(3, math.ceil(8 * batch.Detail)))
	-- Where the way out from the middle meets the edge of the plate.
	local function rim(x: number, y: number): Vector2
		local far = math.huge
		if math.abs(x) > 1e-6 then
			far = math.min(far, (if x > 0 then high.X else low.X) / x)
		end
		if math.abs(y) > 1e-6 then
			far = math.min(far, (if y > 0 then high.Y else low.Y) / y)
		end
		return Vector2.new(x * far, y * far)
	end
	local points: { { Vector2 } } = {}
	for index, corner_ in outline do
		local here = Vector2.new(corner_.X, corner_.Y)
		table.insert(points, { here, rim(here.X, here.Y) })
		-- A corner of the plate between two points gets a point of its own.
		local nextCorner = outline[index % #outline + 1]
		local after = rim(nextCorner.X, nextCorner.Y)
		local before = points[#points][2]
		if math.abs(before.X - after.X) > 1e-4 and math.abs(before.Y - after.Y) > 1e-4 then
			local edge = Vector2.new(
				if math.abs(before.X) > math.abs(after.X) then before.X else after.X,
				if math.abs(before.Y) > math.abs(after.Y) then before.Y else after.Y
			)
			table.insert(points, { here:Lerp(Vector2.new(nextCorner.X, nextCorner.Y), 0.5), edge })
		end
	end
	for _, side in { 1, -1 } do
		local first = bag.VertexCount
		for _, pair in points do
			-- Dirt lies along the frame of the hole and in the corner with the floor.
			local out = pair[2] - pair[1]
			local between = pair[1] + out * math.min(0.06 / math.max(out.Magnitude, 0.06), 0.5)
			for ring, corner_ in { pair[1], between, pair[2] } do
				local dirt = if ring == 1 then 1.1 elseif ring == 2 then 0.15 elseif corner_.Y < low.Y + 0.3 then 1.3 else 0.5
				local place = batch.Frame * at * CFrame.new(corner_.X, corner_.Y, side * deep / 2)
				Mesh.Vertex(bag, place.Position, place.ZVector * side, corner_.X, corner_.Y, batch.Seed, 0, dirt)
			end
		end
		for index = 0, #points - 1 do
			for ring = 0, 1 do
				local a, b = first + index * 3 + ring, first + (index + 1) % #points * 3 + ring
				if side == 1 then
					Mesh.Quad(bag, a, a + 1, b + 1, b)
				else
					Mesh.Quad(bag, a, b, b + 1, a + 1)
				end
			end
		end
	end
end

-- Padding sewn in diamonds, standing `high` off its ground and round at its edges. The
-- diamonds are those of the kit's quilt at half their size, 0.2 m across, as its own are too wide
-- for a wall this near. `fine` is the size of a cell in metres: 0.03 beside the camera. Cells too
-- wide for a diamond leave the dents to the picture.
function Forms.Pad(batch: Batch, surface: string, patch: Patch, high: number, puff: number, fine: number)
	Mesh.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local columns, rows = math.max(2, math.ceil(patch.Width / fine)), math.max(2, math.ceil(patch.Height / fine))
	local shift = batch.Seed * 10
	if fine > 0.05 then
		puff = 0
	end
	local function height(u: number, v: number): number
		-- The stitches lie where either diagonal is a whole number of diamonds.
		local one, two = (u + v) / 0.2, (u - v) / 0.2
		local a, b = math.abs(math.sin(one * math.pi)), math.abs(math.sin(two * math.pi))
		local pillow = math.sqrt(math.min(a, b))
		local edge = math.min(u, patch.Width - u, v, patch.Height - v)
		local round = math.sqrt(math.clamp(edge / 0.05, 0, 1))
		return round * (high + puff * pillow + 0.012 * math.noise(u * 3 + shift, v * 3, shift))
	end
	local first = bag.VertexCount
	for column = 0, columns do
		for row = 0, rows do
			local u, v = patch.Width * column / columns, patch.Height * row / rows
			local e = fine * 0.5
			local slope = Vector3.new(
				(height(math.max(u - e, 0), v) - height(math.min(u + e, patch.Width), v)) / (2 * e),
				(height(u, math.max(v - e, 0)) - height(u, math.min(v + e, patch.Height))) / (2 * e),
				1
			)
			local place = batch.Frame * patch.At(u, v, height(u, v))
			local near = math.min(u, patch.Width - u, v, patch.Height - v)
			Mesh.Vertex(bag, place.Position, place:VectorToWorldSpace(slope.Unit), u * 2, v * 2, batch.Seed, 0, 1 - math.clamp(near / 0.12, 0, 1))
		end
	end
	for column = 0, columns - 1 do
		for row = 0, rows - 1 do
			local a = first + column * (rows + 1) + row
			Mesh.Quad(bag, a, a + rows + 1, a + rows + 2, a + 1)
		end
	end
end

-- A soft bag lying along X, half full: cloth that sags, gathers into pleats at its `straps` and
-- falls in creases between them, with a sunk seam at each of `seams` (both are places along X).
function Forms.Duffel(batch: Batch, surface: string, at: CFrame, radius: number, long: number, straps: { number }, seams: { number })
	Mesh.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local sides = 64
	-- Rows of vertices: evenly spaced, and three close together for every seam.
	local rings: { number } = {}
	for ring = 0, 48 do
		table.insert(rings, ring / 48)
	end
	for _, seam in seams do
		for _, off in { -0.0035, 0, 0.0035 } do
			table.insert(rings, (seam + off) / long + 0.5)
		end
	end
	table.sort(rings)
	-- How far the cloth stands off a plain drum at a place: the place's height and its hollow.
	local function cloth(x: number, angle: number): (number, number)
		local c, s = math.cos(angle), math.sin(angle)
		local slack, pleats = 1, 0
		for _, strap in straps do
			local away = math.abs(x - strap)
			slack *= 1 - 0.75 * math.exp(-(away / 0.05) ^ 2)
			-- Pleats start at the webbing and run out along the bag.
			local pleat = math.sin(angle * 13 + strap * 40 + 5 * math.noise(c * 2, s * 2, strap * 9))
			pleats += pleat * 0.0045 * math.exp(-((away - 0.045) / 0.04) ^ 2)
		end
		local slow = math.noise(x * 6, c * 2.2, s * 2.2) * 0.026
		-- A crease is where a noise goes through zero: a narrow valley between two soft swells.
		local crease = math.exp(-math.abs(math.noise(x * 7 + s * 1.6, c * 2.6, s * 2.6 + 9)) / 0.055)
		local small = math.exp(-math.abs(math.noise(x * 17 - c, c * 5 + 4, s * 5)) / 0.08)
		local deep = (crease * 0.011 + small * 0.004) * slack
		local sewn = 0
		for _, seam in seams do
			sewn = math.max(sewn, math.exp(-((x - seam) / 0.003) ^ 2))
		end
		return slow * slack + pleats - deep - sewn * 0.004, math.min(crease * slack * 0.8 + small * slack * 0.3 + sewn + math.max(-pleats, 0) * 130, 1.4)
	end
	local function point(t: number, angle: number): (Vector3, number)
		local x = (t - 0.5) * long
		-- Ends are flat discs with a soft rim.
		local from = math.min(t, 1 - t) * long
		local round = if from < 0.05 then math.sqrt(math.max(1 - (1 - from / 0.05) ^ 2, 0)) * 0.07 + 0.93 else 1
		local high, hollow = cloth(x, angle)
		local r = radius * round + high * math.min(from / 0.03, 1)
		for _, strap in straps do
			r -= 0.02 * math.exp(-((x - strap) / 0.045) ^ 2)
		end
		return Vector3.new(x + high * 0.3, math.sin(angle) * r - 0.012 * math.sin(math.pi * t), math.cos(angle) * r), hollow
	end
	local first = bag.VertexCount
	local place = batch.Frame * at
	for _, t in rings do
		for side = 0, sides do
			local angle = side / sides * math.pi * 2
			local here, hollow = point(t, angle)
			local along = point(math.min(t + 0.005, 1), angle) - point(math.max(t - 0.005, 0), angle)
			local round = point(t, angle + 0.035) - point(t, angle - 0.035)
			-- The weave of a bag is coarser than that of a suit, so its picture is drawn larger.
			Mesh.Vertex(bag, place:PointToWorldSpace(here), place:VectorToWorldSpace(along:Cross(round).Unit), t * long * 0.6, angle * radius * 0.6, batch.Seed, 0, hollow)
		end
	end
	for ring = 0, #rings - 2 do
		for side = 0, sides - 1 do
			local a = first + ring * (sides + 1) + side
			local b = a + sides + 1
			Mesh.Quad(bag, a, b, b + 1, a + 1)
		end
	end
	for _, last in { false, true } do
		local face = if last then Vector3.xAxis else -Vector3.xAxis
		local normal = place:VectorToWorldSpace(face)
		local x = if last then long / 2 else -long / 2
		local middle = Mesh.Vertex(bag, place:PointToWorldSpace(Vector3.new(x + face.X * 0.012, 0, 0)), normal, 0, 0, batch.Seed, 0, 0)
		local start = bag.VertexCount
		for side = 0, sides do
			local here = point(if last then 1 else 0, side / sides * math.pi * 2)
			Mesh.Vertex(bag, place:PointToWorldSpace(here), normal, here.Y * 0.6, here.Z * 0.6, batch.Seed, 0, 0.9)
		end
		for side = 0, sides - 1 do
			if last then
				Mesh.Triangle(bag, middle, start + side + 1, start + side)
			else
				Mesh.Triangle(bag, middle, start + side, start + side + 1)
			end
		end
	end
end

export type Cut = { X: number, Y: number, W: number, H: number }

-- One sheet of paper as a part of its own, a hand's breadth curled. `front` and `back` are
-- pieces of the papers' picture, from 0 to 1. The picture side is +Z. It waits a tick or two for
-- the engine to take the mesh, so call it from a job.
function Forms.Sheet(name: string, wide: number, tall: number, curl: number, front: Cut, back: Cut?): MeshPart
	local columns, rows = 10, 6
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	local vertices: { any }, indices: { number } = {}, {}
	local behind: Cut = back or front
	for _, side in { 1, -1 } do
		local first = #vertices
		local cut = if side == 1 then front else behind
		for column = 0, columns do
			for row = 0, rows do
				local s, t = column / columns, row / rows
				local x, y = (s - 0.5) * wide, (0.5 - t) * tall
				-- Bent about one diagonal, as paper that was in a pocket is.
				local way = (s - 0.5) * 0.9 + (t - 0.5) * 0.45
				local z = curl * (way * way * 4 - 0.4)
				local tilt = -curl * 8 * way
				local normal = Vector3.new(tilt * 0.9 / wide, -tilt * 0.45 / tall, 1).Unit
				local across = if side == 1 then s else 1 - s
				table.insert(vertices, {
					Position = Vector3.new(x, y, z + side * 0.0003),
					Normal = normal * side,
					UV = Vector2.new(cut.X + across * cut.W, cut.Y + t * cut.H),
				})
			end
		end
		for column = 0, columns - 1 do
			for row = 0, rows - 1 do
				local a = first + column * (rows + 1) + row
				local b = a + rows + 1
				local quad = if side == 1 then { a, a + 1, b + 1, a, b + 1, b } else { a, b + 1, a + 1, a, b, b + 1 }
				for _, index in quad do
					table.insert(indices, index)
				end
			end
		end
	end
	assert(mesh:SetGeometry(vertices, indices), `{name}: the geometry was refused`)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
	part.MeshId = mesh.ContentId
	-- The depth its corners reach, as above: the bend runs from 0 to 0.675 along `way`.
	part.Size = Vector3.new(wide, tall, curl * 1.8225 + 0.0006)
	part.Color = Color3.new(1, 1, 1)
	mesh.Parent = part
	return part
end

return Forms
