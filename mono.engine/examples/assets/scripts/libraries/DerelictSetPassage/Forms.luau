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
			for ring = 1, 2 do
				local place = batch.Frame * at * CFrame.new(pair[ring].X, pair[ring].Y, side * deep / 2)
				Mesh.Vertex(bag, place.Position, place.ZVector * side, pair[ring].X, pair[ring].Y, batch.Seed, 0, 0)
			end
		end
		for index = 0, #points - 1 do
			local a, b = first + index * 2, first + (index + 1) % #points * 2
			if side == 1 then
				Mesh.Quad(bag, a, a + 1, b + 1, b)
			else
				Mesh.Quad(bag, a, b, b + 1, a + 1)
			end
		end
	end
end

-- Padding sewn in diamonds, standing `high` off its ground and round at its edges. The
-- diamonds are those of the kit's quilt, so its picture lies on them. `fine` is the size of
-- a cell in metres: 0.03 beside the camera.
function Forms.Pad(batch: Batch, surface: string, patch: Patch, high: number, puff: number, fine: number)
	Mesh.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local columns, rows = math.max(2, math.ceil(patch.Width / fine)), math.max(2, math.ceil(patch.Height / fine))
	local shift = batch.Seed * 10
	local function height(u: number, v: number): number
		-- The stitches lie where either diagonal is a whole number of diamonds.
		local one, two = (u + v) / 0.4, (u - v) / 0.4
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
			Mesh.Vertex(bag, place.Position, place:VectorToWorldSpace(slope.Unit), u, v, batch.Seed, 0, 1 - math.clamp(near / 0.12, 0, 1))
		end
	end
	for column = 0, columns - 1 do
		for row = 0, rows - 1 do
			local a = first + column * (rows + 1) + row
			Mesh.Quad(bag, a, a + rows + 1, a + rows + 2, a + 1)
		end
	end
end

-- A soft bag along X, its middle at `at`, full in the middle and drawn in where straps go
-- round it.
function Forms.Duffel(batch: Batch, surface: string, at: CFrame, radius: number, long: number, straps: { number })
	Mesh.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local rings, sides = 44, 48
	local function point(t: number, turn: number): Vector3
		local x = (t - 0.5) * long
		local angle = turn * math.pi * 2
		-- Ends are flat discs with a soft rim.
		local from = math.min(t, 1 - t) * long
		local round = if from < 0.05 then math.sqrt(math.max(1 - (1 - from / 0.05) ^ 2, 0)) * 0.07 + 0.93 else 1
		local r = radius * round
		local folds = math.noise(x * 6, math.cos(angle) * 2.2, math.sin(angle) * 2.2) * 0.022
			+ math.noise(x * 17, math.cos(angle) * 4, math.sin(angle) * 4 + 9) * 0.008
		local sag = -0.012 * math.sin(math.pi * t)
		for _, strap in straps do
			local away = (x - strap) / 0.045
			r -= 0.02 * math.exp(-away * away)
			folds *= 1 - 0.7 * math.exp(-away * away * 0.4)
		end
		r += folds
		return Vector3.new(x + folds * 0.4, math.sin(angle) * r + sag, math.cos(angle) * r)
	end
	local first = bag.VertexCount
	for ring = 0, rings do
		local t = ring / rings
		for side = 0, sides do
			local turn = side / sides
			local here = point(t, turn)
			local along = point(math.min(t + 0.008, 1), turn) - point(math.max(t - 0.008, 0), turn)
			local round = point(t, turn + 0.006) - point(t, turn - 0.006)
			local normal = (batch.Frame * at):VectorToWorldSpace(along:Cross(round).Unit)
			Mesh.Vertex(bag, (batch.Frame * at):PointToWorldSpace(here), normal, t * long, turn * radius * math.pi * 2, batch.Seed, 0, 0)
		end
	end
	for ring = 0, rings - 1 do
		for side = 0, sides - 1 do
			local a = first + ring * (sides + 1) + side
			local b = a + sides + 1
			Mesh.Quad(bag, a, b, b + 1, a + 1)
		end
	end
	for _, last in { false, true } do
		local face = if last then Vector3.xAxis else -Vector3.xAxis
		local normal = (batch.Frame * at):VectorToWorldSpace(face)
		local x = if last then long / 2 else -long / 2
		local middle = Mesh.Vertex(bag, (batch.Frame * at):PointToWorldSpace(Vector3.new(x + face.X * 0.012, 0, 0)), normal, 0, 0, batch.Seed, 0, 0)
		local start = bag.VertexCount
		for side = 0, sides do
			local here = point(if last then 1 else 0, side / sides)
			Mesh.Vertex(bag, (batch.Frame * at):PointToWorldSpace(here), normal, here.Y, here.Z, batch.Seed, 0, 0.3)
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

-- Every mesh waits a tick or two for the engine to take its geometry, so they are started
-- together and waited for once, with `Ready`.
local waiting = 0
local fault: string? = nil

-- Runs `give` beside the others. It answers whether it went well.
function Forms.Start(name: string, give: () -> boolean)
	waiting += 1
	task.spawn(function()
		local fine, answer = pcall(give)
		if fault == nil and not (fine and answer) then
			fault = if fine then `{name}: the geometry was refused` else `{name}: {answer}`
		end
		waiting -= 1
	end)
end

-- Waits for all that was started, and throws the first fault among them. A fault in a thread
-- of its own would reach nobody, and the film has a grey set for a build that throws.
function Forms.Ready()
	while waiting > 0 do
		task.wait()
	end
	local first = fault
	fault = nil
	if first ~= nil then
		error(first, 0)
	end
end

-- One sheet of paper as a part of its own, a hand's breadth curled. `front` and `back` are
-- pieces of the papers' picture, from 0 to 1. The picture side is +Z.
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
	Forms.Start(name, function()
		return mesh:SetGeometry(vertices, indices)
	end)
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
