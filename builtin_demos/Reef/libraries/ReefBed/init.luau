--!native
--!strict
--!optimize 2
-- The sea floor: rock drawn round the shape that `Ground` tells, and sand between it, in square tiles so that
-- what is out of the picture is not drawn.

local Ground = require(script.Ground)
local Looks = require(script.Looks)
local Mesh = require(script.Parent.ReefKit.Mesh)

local Bed = { Ground = Ground }

-- Metres a tile and a cell of the rock are wide, and how many cells are asked about at once.
local TILE, COUNT, BLOCK = 20, 60, 3
local CELL = TILE / COUNT
local SAND_STEP = 0.625

-- A place where a coral may grow.
export type Site = { At: Vector3, Normal: Vector3, Open: number }

local sites: { Site } = {}

-- Every place on the rock that is open to the water, about 0.8 m apart, after `Build`.
function Bed.Sites(): { Site }
	return sites
end

-- The rock of one tile: a net over the cells that the surface passes through (Gibson, Constrained Elastic
-- Surface Nets, 1998). A tile reads one cell of the next, so that both have the same points on the seam.
local function Rock(x0: number, z0: number, material: Material, parent: Instance)
	local low = math.huge
	for step = 0, 8 do
		for other = 0, 8 do
			low = math.min(low, Ground.Sand(x0 + step / 8 * TILE, z0 + other / 8 * TILE))
		end
	end
	local y0 = math.floor((low - 1.2) / CELL) * CELL
	local tall = math.ceil((-1.6 - y0) / CELL / BLOCK) * BLOCK
	local nx, ny = COUNT + 2, tall + 2
	local field = buffer.create(nx * nx * ny * 4)
	local function place(i: number, j: number, k: number): number
		return (j * nx * nx + k * nx + i) * 4
	end
	-- The distance changes by at most 1.7 a metre, for the lumps on it.
	local near = CELL * BLOCK * 0.87 * 1.7
	local any = false
	for bj = 0, ny - 1, BLOCK do
		for bk = 0, nx - 1, BLOCK do
			for bi = 0, nx - 1, BLOCK do
				local middle = Ground.Rock(
					x0 + (bi + BLOCK / 2) * CELL,
					y0 + (bj + BLOCK / 2) * CELL,
					z0 + (bk + BLOCK / 2) * CELL
				)
				local far = math.abs(middle) > near
				any = any or not far
				for j = bj, math.min(bj + BLOCK, ny) - 1 do
					for k = bk, math.min(bk + BLOCK, nx) - 1 do
						for i = bi, math.min(bi + BLOCK, nx) - 1 do
							buffer.writef32(
								field,
								place(i, j, k),
								if far then middle else Ground.Rock(x0 + i * CELL, y0 + j * CELL, z0 + k * CELL)
							)
						end
					end
				end
			end
		end
	end
	if not any then
		return
	end
	local b = Mesh.New(6000)
	local cells = buffer.create(nx * nx * ny * 4)
	buffer.fill(cells, 0, 255)
	local strideX, strideY, strideZ = 4, nx * nx * 4, nx * 4
	for j = 0, ny - 2 do
		for k = 0, nx - 2 do
			for i = 0, nx - 2 do
				local at = place(i, j, k)
				local inside = 0
				for corner = 0, 7 do
					local offset = at + (corner % 2) * strideX + (corner // 2 % 2) * strideY + (corner // 4) * strideZ
					if buffer.readf32(field, offset) < 0 then
						inside += 1
					end
				end
				if inside == 0 or inside == 8 then
					continue
				end
				-- The mean of where the surface cuts the cell's edges, and the slope of the field in the cell.
				local sum, cuts = Vector3.zero, 0
				local slope = Vector3.zero
				for corner = 0, 7 do
					local cx, cy, cz = corner % 2, corner // 2 % 2, corner // 4
					local value = buffer.readf32(field, at + cx * strideX + cy * strideY + cz * strideZ)
					slope += Vector3.new(cx * 2 - 1, cy * 2 - 1, cz * 2 - 1) * value
					for axis = 0, 2 do
						if (if axis == 0 then cx elseif axis == 1 then cy else cz) == 1 then
							continue
						end
						local other = buffer.readf32(
							field,
							at
								+ (if axis == 0 then 1 else cx) * strideX
								+ (if axis == 1 then 1 else cy) * strideY
								+ (if axis == 2 then 1 else cz) * strideZ
						)
						if (value < 0) ~= (other < 0) then
							local t = value / (value - other)
							sum += Vector3.new(
								if axis == 0 then t else cx,
								if axis == 1 then t else cy,
								if axis == 2 then t else cz
							)
							cuts += 1
						end
					end
				end
				local point = Vector3.new(x0, y0, z0) + (Vector3.new(i, j, k) + sum / cuts) * CELL
				local normal = slope.Unit
				local sand = Ground.Sand(point.X, point.Z)
				local open = if point.Y > sand - 0.6 then Ground.Open(point, normal) else 0
				local index = Mesh.Point(b, point, normal)
				Mesh.Row(b, 0, open, point.Y - sand, 0, 0)
				buffer.writeu32(cells, at, index)
				if
					point.Y > sand + 0.15
					and i < COUNT
					and k < COUNT
					and Mesh.Chance(index, i + k * 71, j) < 0.17
				then
					table.insert(sites, { At = point, Normal = normal, Open = open })
				end
			end
		end
	end
	local function quad(a: number, c: number, d: number, e: number, flip: boolean)
		local pa, pc, pd, pe =
			buffer.readu32(cells, a), buffer.readu32(cells, c), buffer.readu32(cells, d), buffer.readu32(cells, e)
		-- What lies under the sand is not drawn.
		local top = -math.huge
		for _, index in { pa, pc, pd, pe } do
			local at = Mesh.Place(b, index)
			top = math.max(top, at.Y - Ground.Sand(at.X, at.Z))
		end
		if top < -0.35 then
			return
		end
		if flip then
			Mesh.Triangle(b, pa, pd, pc)
			Mesh.Triangle(b, pa, pe, pd)
		else
			Mesh.Triangle(b, pa, pc, pd)
			Mesh.Triangle(b, pa, pd, pe)
		end
	end
	for j = 0, ny - 2 do
		for k = 0, COUNT do
			for i = 0, COUNT do
				local at = place(i, j, k)
				local solid = buffer.readf32(field, at) < 0
				if i < COUNT and j > 0 and k > 0 and (buffer.readf32(field, at + strideX) < 0) ~= solid then
					quad(at, at - strideY, at - strideY - strideZ, at - strideZ, not solid)
				end
				if j < ny - 2 and i > 0 and k > 0 and (buffer.readf32(field, at + strideY) < 0) ~= solid then
					quad(at, at - strideZ, at - strideZ - strideX, at - strideX, not solid)
				end
				if k < COUNT and i > 0 and j > 0 and (buffer.readf32(field, at + strideZ) < 0) ~= solid then
					quad(at, at - strideX, at - strideX - strideY, at - strideY, not solid)
				end
			end
		end
	end
	if b.Corners > 0 then
		Mesh.Part("Rock", Mesh.Finish(b, `ReefRock {x0} {z0}`), material, CFrame.identity, parent)
	end
end

local function Sand(x0: number, z0: number, material: Material, parent: Instance)
	local b = Mesh.New(1200)
	local side = TILE // SAND_STEP + 1
	-- One more row than is drawn on every side, for the slope at the rim.
	local wide = side + 2
	local heights = buffer.create(wide * wide * 4)
	for k = 0, wide - 1 do
		for i = 0, wide - 1 do
			buffer.writef32(heights, (k * wide + i) * 4, Ground.Floor(x0 + (i - 1) * SAND_STEP, z0 + (k - 1) * SAND_STEP))
		end
	end
	for k = 1, side do
		for i = 1, side do
			local offset = (k * wide + i) * 4
			local at = Vector3.new(x0 + (i - 1) * SAND_STEP, buffer.readf32(heights, offset), z0 + (k - 1) * SAND_STEP)
			local normal = Vector3.new(
				buffer.readf32(heights, offset - 4) - buffer.readf32(heights, offset + 4),
				2 * SAND_STEP,
				buffer.readf32(heights, offset - wide * 4) - buffer.readf32(heights, offset + wide * 4)
			).Unit
			local rock = Ground.Rock(at.X, at.Y, at.Z)
			Mesh.Point(b, at, normal, at.X, at.Z)
			-- Nothing shades sand that has no rock near.
			Mesh.Row(b, 0, if rock < 3.6 then Ground.Open(at + Vector3.yAxis * 0.05, Vector3.yAxis) else 1, rock, 0, 0)
		end
	end
	Mesh.Grid(b, 0, side, side, true)
	Mesh.Part("Sand", Mesh.Finish(b, `ReefSand {x0} {z0}`), material, CFrame.identity, parent)
end

function Bed.Build(stage: { Root: Instance, Pause: () -> () })
	local looks = Looks.Make()
	table.clear(sites)
	for x = Ground.LOW.X, Ground.HIGH.X - 1, TILE do
		for z = Ground.LOW.Z, Ground.HIGH.Z - 1, TILE do
			Sand(x, z, looks.Sand, stage.Root)
			if x < 40 then
				Rock(x, z, looks.Rock, stage.Root)
			end
			stage.Pause()
		end
	end
end

return Bed
