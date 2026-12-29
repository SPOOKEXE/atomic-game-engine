--!strict
--!native
-- What lies about on an island: rock that comes out of slopes, tops and capes, boulders at its foot, and on the beaches
-- stones in patches, driftwood where storms left it and a line of wrack where the last tide stood.
--
--   local strew = IsleStrew.New(workspace.Terrain)
--   strew.Lay(plan, land)     -- again for another plan: what lay is taken away first
--
-- Everything comes from the seed and the land, so an island is always strewn the same. All of it is points of a few
-- `InstanceGroup`s that share their meshes: the graphics card draws those near the eye, and each kind goes at a distance of
-- its own. Only rocks that would stop somebody have a shape to bump into. Nothing lies on roads, in houses or before
-- somebody who comes ashore.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Kit = (script.Parent :: any).IsleKit
local Manifest = require(Kit.Manifest)
local Materials = require(Kit.Materials)
local WildScout = require((script.Parent :: any).WildScout)

local IsleStrew = {}

export type Strew = {
	Lay: (plan: any, land: any) -> (),
	Clear: () -> (),
	-- How many of each kind lie there, and how many stop a foot.
	Count: () -> ({ [string]: number }, number),
}

-- Metres from the eye at which a kind is gone, and whether it throws a shadow.
type Kind = { Far: number, Shadow: boolean, Assets: { string } }
local KINDS: { [string]: Kind } = {
	outcrop = { Far = 1800, Shadow = true, Assets = { "rock/outcrop_1", "rock/outcrop_2", "rock/outcrop_3" } },
	boulder = {
		Far = 480,
		Shadow = true,
		Assets = { "rock/boulder_1", "rock/boulder_2", "rock/boulder_3", "rock/boulder_4", "rock/boulder_5", "rock/boulder_6" },
	},
	drift = { Far = 260, Shadow = true, Assets = { "strand/drift_tree", "strand/drift_log", "strand/drift_branch", "strand/crate_broken" } },
	cobble = { Far = 130, Shadow = true, Assets = { "strand/cobbles_a", "strand/cobbles_b" } },
	litter = { Far = 95, Shadow = false, Assets = { "strand/wrack_a", "strand/wrack_b", "strand/sticks" } },
	pebble = { Far = 45, Shadow = false, Assets = { "strand/pebbles_a", "strand/pebbles_b" } },
}
-- So that groups are made in one order.
local ORDER = { "outcrop", "boulder", "drift", "cobble", "litter", "pebble" }

-- Bytes of a point of an `InstanceGroup`.
local POINT = 48
-- Metres between two heights that are read, and how many of them a tile has on a side.
local FINE, SIDE = 1.5, 32
local TILE = FINE * SIDE
-- Metres of a cell of the beach, and of a cell of the map of what is taken.
local CELL, TAKEN = 5, 2
-- The highest place a beach is strewn at.
local STRAND = 2.7

type Points = { Data: buffer, Count: number, Asset: { [string]: number } }

function IsleStrew.New(ground: Terrain): Strew
	local folder: Folder? = nil
	local templates: Folder? = nil
	local counts: { [string]: number } = {}
	local bodies = 0
	-- Which plan is the one of now.
	local turn = 0

	local function clear()
		turn += 1
		if folder ~= nil then
			folder:Destroy()
			folder = nil
		end
		table.clear(counts)
		bodies = 0
	end

	-- One template a mesh of the kit, kept for all islands. Its index is the number in its kind.
	local function model(): Folder
		if templates ~= nil then
			return templates
		end
		local made = Instance.new("Folder")
		made.Name = "IsleStrew"
		for _, name in ORDER do
			local kind = KINDS[name]
			for _, asset in kind.Assets do
				for _, piece in Manifest[asset] do
					local part = Instance.new("MeshPart")
					part.Name = piece.Mesh
					part.MeshId = `demoassets/SurvivalIsles/mesh/{piece.Mesh}.amesh`
					part.Size = piece.Size
					part.Anchored = true
					part.CollisionShape = Enum.ShapeKind.Box
					part.CastShadow = kind.Shadow
					Materials.Apply(part, piece.Material)
					part.CastShadow = kind.Shadow
					part.Parent = made
				end
			end
		end
		made.Parent = ReplicatedStorage
		templates = made
		return made
	end

	local function lay(plan: any, land: any, mine: number)
		local seed: number = plan.Seed
		local random = Random.new(seed + 9001)

		-- --- the land ----------------------------------------------------------

		-- Heights in tiles, each read when something first lies in it.
		local tiles: { [number]: buffer } = {}
		local function tileAt(column: number, row: number): buffer
			local key = (row + 512) * 1024 + column + 512
			local known = tiles[key]
			if known == nil then
				-- The world's zero may move while this goes on.
				known = ground:ReadHeights((WildScout.Zero() :: Vector3) + Vector3.new(column * TILE, 0, row * TILE), FINE, SIDE + 1, SIDE + 1)
				tiles[key] = known
			end
			return known
		end
		local function height(x: number, z: number): number
			local column, row = x // TILE, z // TILE
			local tile = tileAt(column, row)
			local u, v = (x - column * TILE) / FINE, (z - row * TILE) / FINE
			local i, j = math.min(u // 1, SIDE - 1), math.min(v // 1, SIDE - 1)
			u -= i
			v -= j
			local at = (j * (SIDE + 1) + i) * 4
			local below = at + (SIDE + 1) * 4
			local a, b = buffer.readf32(tile, at), buffer.readf32(tile, at + 4)
			local c, d = buffer.readf32(tile, below), buffer.readf32(tile, below + 4)
			return (a + (b - a) * u) * (1 - v) + (c + (d - c) * u) * v
		end
		-- The way up off the ground, over `wide` metres.
		local function normal(x: number, z: number, wide: number): Vector3
			return Vector3.new(height(x - wide, z) - height(x + wide, z), 2 * wide, height(x, z - wide) - height(x, z + wide)).Unit
		end

		-- What houses, yards and roads take, in cells.
		local taken: { [number]: boolean } = {}
		local function cellOf(x: number, z: number): number
			return (z // TAKEN + 4096) * 8192 + x // TAKEN + 4096
		end
		for _, building in plan.Buildings do
			local angle = math.rad(building.Turn)
			local cos, sin = math.cos(angle), math.sin(angle)
			local x, z = building.Size.X / 2 + 1.5, building.Size.Y / 2 + 1.5
			if building.Length ~= nil then
				-- The boats of a harbour, at both sides of the pier and past its head.
				x, z = 14, math.max(18, building.Length)
			end
			for u = -x, x, TAKEN / 2 do
				for v = -z, z, TAKEN / 2 do
					taken[cellOf(building.X + u * cos + v * sin, building.Z - u * sin + v * cos)] = true
				end
			end
		end
		for _, road in plan.Roads do
			local half = road.Width / 2 + 0.9
			for index = 2, #road.Points do
				local a: Vector2, b: Vector2 = road.Points[index - 1], road.Points[index]
				local along = b - a
				local across = if along.Magnitude > 0 then Vector2.new(-along.Y, along.X).Unit else Vector2.zero
				for step = 0, math.ceil(along.Magnitude) do
					local at = a:Lerp(b, step / math.max(math.ceil(along.Magnitude), 1))
					for off = -half, half, half / 2 do
						taken[cellOf(at.X + across.X * off, at.Y + across.Y * off)] = true
					end
				end
			end
		end
		-- Whether a round place is free.
		local function free(x: number, z: number, radius: number): boolean
			for u = -radius, radius, TAKEN do
				for v = -radius, radius, TAKEN do
					if taken[cellOf(x + u, z + v)] then
						return false
					end
				end
			end
			return true
		end
		local spawn: Vector2, facing = plan.Spawn, math.rad(plan.Facing)
		local ahead = Vector2.new(math.sin(facing), -math.cos(facing))
		-- Somebody who comes ashore finds the ground before them set by hand.
		local function ashore(x: number, z: number, radius: number): boolean
			local off = Vector2.new(x, z) - spawn
			local along = off:Dot(ahead)
			return along > -4 - radius and along < 15 + radius and math.abs(off.X * ahead.Y - off.Y * ahead.X) < 9 + radius
		end

		-- --- what lies there ---------------------------------------------------

		local shape = Instance.new("Folder")
		shape.Name = "Rocks"
		local laid: { [string]: Points } = {}
		for _, name in ORDER do
			local index, number = {} :: { [string]: number }, 0
			for _, asset in KINDS[name].Assets do
				for _, piece in Manifest[asset] do
					number += 1
					index[piece.Mesh] = number
				end
			end
			laid[name] = { Data = buffer.create(256 * POINT), Count = 0, Asset = index }
		end

		-- `scale` for each of its own axes. `shade` is how bright it is, about 1.
		local function put(name: string, asset: string, at: CFrame, scale: Vector3, shade: number)
			local points = laid[name]
			local axis, angle = at:ToAxisAngle()
			local quaternion = axis * math.sin(angle / 2) * (if math.cos(angle / 2) < 0 then -1 else 1)
			local tone = math.clamp(math.round(shade * 215), 0, 255)
			for _, piece in Manifest[asset] do
				if (points.Count + 1) * POINT > buffer.len(points.Data) then
					local larger = buffer.create(buffer.len(points.Data) * 2)
					buffer.copy(larger, 0, points.Data)
					points.Data = larger
				end
				local middle = at:PointToWorldSpace(piece.Middle * scale)
				local data, base = points.Data, points.Count * POINT
				buffer.writef32(data, base, middle.X)
				buffer.writef32(data, base + 4, middle.Y)
				buffer.writef32(data, base + 8, middle.Z)
				buffer.writef32(data, base + 12, quaternion.X)
				buffer.writef32(data, base + 16, quaternion.Y)
				buffer.writef32(data, base + 20, quaternion.Z)
				buffer.writef32(data, base + 24, scale.X)
				buffer.writef32(data, base + 28, scale.Y)
				buffer.writef32(data, base + 32, scale.Z)
				buffer.writeu8(data, base + 36, tone)
				buffer.writeu8(data, base + 37, tone)
				buffer.writeu8(data, base + 38, tone)
				buffer.writeu8(data, base + 39, 255)
				buffer.writeu32(data, base + 40, points.Asset[piece.Mesh])
				points.Count += 1
			end
			counts[name] = (counts[name] or 0) + 1
		end

		-- Lies on the ground as it slopes there.
		local function lie(name: string, asset: string, x: number, z: number, yaw: number, scale: number, sink: number)
			local up = normal(x, z, 0.8)
			local flat = Vector3.new(math.cos(yaw), 0, math.sin(yaw))
			local right = (flat - up * flat:Dot(up)).Unit
			local frame = CFrame.fromMatrix(Vector3.new(x, height(x, z) - sink, z), right, up)
			put(name, asset, frame, Vector3.one * scale, random:NextNumber(0.75, 1.1))
		end

		-- A rock that comes out of the ground: upright as its layers are and sunk to the lowest ground under it, so that
		-- none hangs over a slope. One that is higher than a step stops a body.
		local function rock(name: string, asset: string, x: number, z: number, yaw: number, scale: Vector3, deep: number): boolean
			local piece = Manifest[asset][1]
			local size = piece.Size * scale
			local wide = math.max(size.X, size.Z) / 2
			if not free(x, z, wide * 0.8 + 0.5) or ashore(x, z, wide) then
				return false
			end
			local up = normal(x, z, math.max(wide * 0.6, 1))
			local lean = Vector3.yAxis:Lerp(up, 0.35).Unit
			local flat = Vector3.new(math.cos(yaw), 0, math.sin(yaw))
			local right = (flat - lean * flat:Dot(lean)).Unit
			local turned = CFrame.fromMatrix(Vector3.zero, right, lean)
			local foot = piece.Middle.Y * scale.Y - size.Y / 2
			local low: number = math.huge
			for _, corner in { { -0.36, -0.36 }, { 0.36, -0.36 }, { 0.36, 0.36 }, { -0.36, 0.36 }, { 0, 0 } } do
				local off = turned:VectorToWorldSpace(Vector3.new(corner[1] * size.X, 0, corner[2] * size.Z))
				low = math.min(low, height(x + off.X, z + off.Z) - off.Y)
			end
			local y = low - foot - deep * size.Y
			local at = turned + Vector3.new(x, y, z)
			local top = y + foot + size.Y - height(x, z)
			if top < 0.12 then
				return false
			end
			put(name, asset, at, scale, random:NextNumber(0.85, 1.1))
			if top > 0.75 then
				local body = Instance.new("MeshPart")
				body.Name = "Rock"
				body.MeshId = `demoassets/SurvivalIsles/mesh/{piece.Mesh}.amesh`
				body.CollisionShape = Enum.ShapeKind.Hull
				body.Size = size
				local middle: Vector3 = piece.Middle * scale
				body.CFrame = at * CFrame.new(middle)
				body.Anchored = true
				body.Transparency = 1
				body.CastShadow, body.CanTouch = false, false
				body:SetAttribute("Step", "Stone")
				body.Parent = shape
				bodies += 1
			end
			return true
		end
		local function boulder(x: number, z: number, scale: number, deep: number): boolean
			local which = random:NextInteger(1, 6)
			-- The largest mesh is four metres long already.
			local grow = scale * (if which == 6 then 0.55 elseif which == 1 then 1.3 else 1)
			local stretch = Vector3.new(random:NextNumber(0.85, 1.2), random:NextNumber(0.75, 1.05), random:NextNumber(0.85, 1.2)) * grow
			return rock("boulder", `rock/boulder_{which}`, x, z, random:NextNumber(0, 2 * math.pi), stretch, deep)
		end

		-- --- rock --------------------------------------------------------------

		-- The layers of an island all lie the same way, so its rocks do too.
		local strike = random:NextNumber(0, math.pi)
		-- A group about a place: a ledge that follows the layers, broken here and there, on a slope with a second one below it,
		-- smaller rocks beside them and what broke off further down.
		local function group(x: number, z: number, big: number, down: Vector3, most: number)
			local along = Vector3.new(math.cos(strike), 0, math.sin(strike))
			-- The side of the ledge that looks down.
			local across = Vector3.new(-along.Z, 0, along.X)
			across *= if across:Dot(down) < 0 then -1 else 1
			local stood = 0
			local rows = if most > 2 and random:NextNumber() < 0.55 then 2 else 1
			for row = 1, rows do
				local cursor = random:NextNumber(-7, 1) * big
				for index = 1, random:NextInteger(2, most + 1) do
					-- The tall one is an end, and seldom.
					local which = if random:NextNumber() < 0.16 then 3 elseif random:NextNumber() < 0.6 then 2 else 1
					local scale = big * (if row == 1 and index == 1 then 1 else random:NextNumber(0.45, 0.9))
					local stretch = Vector3.new(random:NextNumber(0.95, 1.35), if which == 3 then random:NextNumber(0.35, 0.6) else random:NextNumber(0.55, 0.9), random:NextNumber(0.9, 1.25)) * scale
					local long = Manifest[`rock/outcrop_{which}`][1].Size.X * stretch.X
					local off = along * (cursor + long / 2) + across * ((row - 1) * random:NextNumber(5, 8) * big + random:NextNumber(-1, 1))
					-- They grow into each other more often than not.
					cursor += long * random:NextNumber(0.55, 0.95) + (if random:NextNumber() < 0.2 then 4 * big else 0)
					local turned = strike + random:NextNumber(-0.16, 0.16) + (if random:NextNumber() < 0.5 then math.pi else 0)
					if rock("outcrop", `rock/outcrop_{which}`, x + off.X, z + off.Z, -turned, stretch, random:NextNumber(0.20, 0.34)) then
						stood += 1
					end
				end
			end
			if stood == 0 then
				return
			end
			for _ = 1, random:NextInteger(5, 10) do
				-- Most of them rolled down.
				local far = random:NextNumber(3, 13) * math.sqrt(big)
				local angle = random:NextNumber(0, 2 * math.pi)
				local out = Vector3.new(math.cos(angle), 0, math.sin(angle)) + down * 1.2
				boulder(x + out.X * far, z + out.Z * far, random:NextNumber(0.35, 1.15) * math.sqrt(big), random:NextNumber(0.18, 0.4))
			end
		end

		local step: number = land.Step
		local function rise(place: any, metres: number): number
			-- How far a place stands over the land round it.
			local sum = 0
			for quarter = 0, 7 do
				local angle = quarter * math.pi / 4
				local there = land.At(place.X + math.cos(angle) * metres, place.Z + math.sin(angle) * metres)
				sum += if there == nil then 0 else math.max(there.Height, 0)
			end
			return place.Height - sum / 8
		end
		for _, place in land.Places do
			local luck = random:NextNumber()
			if place.Height < 1 or place.Water > 0 then
				continue
			end
			-- Where weather has taken the soil away: steep ground, tops and edges. Seldom in the middle of a meadow.
			local bare = math.clamp((place.Slope - 0.20) / 0.35, 0, 1)
			local top = math.clamp(rise(place, 3 * step) / 22, 0, 1)
			-- They come in belts and not everywhere.
			local belt = math.noise(place.X / 260 + 3.7, place.Z / 260, seed * 0.13) + 0.5
			local chance = (0.014 + 0.16 * bare + 0.14 * top) * math.clamp(belt * 2.4 - 0.6, 0.08, 1.7) * (step / 32) ^ 2
			-- Roots hide most of it in a wood.
			chance *= if place.Wood > 0.5 then 0.45 else 1
			if luck < chance then
				local x, z = place.X + random:NextNumber(-0.45, 0.45) * step, place.Z + random:NextNumber(-0.45, 0.45) * step
				group(x, z, random:NextNumber(0.5, 0.85) + 0.5 * math.max(bare, top) * random:NextNumber(), place.Down, 3)
			elseif luck < chance + 0.06 + 0.12 * bare then
				-- One by itself, as ice leaves them.
				boulder(place.X + random:NextNumber(-0.5, 0.5) * step, place.Z + random:NextNumber(-0.5, 0.5) * step, random:NextNumber(0.5, 1.4), random:NextNumber(0.2, 0.45))
			end
		end
		-- A light and a lookout were set on rock.
		for _, site in plan.Sites do
			if site.Kind == "Lighthouse" or site.Kind == "Lookout" then
				local place = land.At(site.X, site.Z)
				local down: Vector3 = if place ~= nil then place.Down else Vector3.zAxis
				local first = random:NextNumber(0, 2 * math.pi)
				for index = 0, 4 do
					local angle, far = first + index * 1.257 + random:NextNumber(-0.3, 0.3), random:NextNumber(15, 34)
					local x, z = site.X + math.cos(angle) * far, site.Z + math.sin(angle) * far
					if height(x, z) > 0.3 then
						group(x, z, random:NextNumber(0.4, 0.72), down, 2)
					end
				end
			end
		end
		task.wait()
		if turn ~= mine then
			shape:Destroy()
			return
		end

		-- --- beaches -----------------------------------------------------------

		local function patch(x: number, z: number, metres: number, salt: number): number
			return math.noise(x / metres, z / metres, seed * 0.37 + salt) + 0.5
		end
		local laidIn, began = 0, os.clock()
		for _, place in land.Places do
			-- Only cells of the survey that have a shore in or beside them.
			if place.Inland > 1 or place.Height > 14 then
				continue
			end
			laidIn += 1
			for u = -step / 2 + CELL / 2, step / 2, CELL do
				for v = -step / 2 + CELL / 2, step / 2, CELL do
					local x, z = place.X + u + random:NextNumber(-2.5, 2.5), place.Z + v + random:NextNumber(-2.5, 2.5)
					local a, b, c, d = random:NextNumber(), random:NextNumber(), random:NextNumber(), random:NextNumber()
					local y = height(x, z)
					if y < -0.7 or y > STRAND or taken[cellOf(x, z)] then
						continue
					end
					local up = normal(x, z, 1.5)
					if up.Y < 0.86 then
						-- Too steep for sand: what fell from the bank lies at its foot.
						if a < 0.22 then
							boulder(x, z, 0.35 + 0.9 * b * b, 0.25 + 0.2 * c)
						end
						continue
					end
					-- Along the water, for what floats is laid down side on.
					local along = math.atan2(up.X, -up.Z)
					local set = ashore(x, z, 1.5)
					local stony = patch(x, z, 34, 1.3)
					if stony > 0.52 and not set then
						if y > -0.5 and y < 2.1 and a < 1.7 * (stony - 0.45) then
							lie("cobble", if b < 0.5 then "strand/cobbles_a" else "strand/cobbles_b", x, z, c * 6.283, 0.65 + 0.8 * d * d, 0.03)
						end
						if b < 0.55 * (stony - 0.5) then
							boulder(x + 1, z - 1, 0.3 + 0.8 * d * d, 0.22 + 0.2 * c)
						end
					end
					if y > 0 and y < 2.3 and patch(x, z, 17, 5.1) + 0.5 * stony > 0.72 and c < 0.7 then
						lie("pebble", if a < 0.5 then "strand/pebbles_a" else "strand/pebbles_b", x + 1.2, z + 0.7, d * 6.283, 0.8 + 0.7 * b, 0.008)
					end
					if set then
						continue
					end
					-- The line of the last tide goes up and down along the beach a little.
					local tide = 1.05 + 0.35 * math.noise(x / 23, z / 23, seed * 0.7)
					if math.abs(y - tide) < 0.16 and d < 0.8 and patch(x, z, 60, 8.8) > 0.36 then
						lie("litter", if a < 0.5 then "strand/wrack_a" else "strand/wrack_b", x, z, along + (b - 0.5) * 0.7, 0.7 + 0.5 * c, 0.02)
					elseif y > 1.25 and y < 2.5 then
						local wood = patch(x, z, 48, 12.4)
						if a < 0.30 * math.max(wood - 0.42, 0) then
							local asset = if b < 0.10 then "strand/drift_tree" elseif b < 0.55 then "strand/drift_log" else "strand/drift_branch"
							if free(x, z, 3) then
								lie("drift", asset, x, z, along + (c - 0.5) * 1.3, 0.7 + 0.5 * d, 0.05)
							end
						elseif a > 1 - 0.16 * math.max(wood - 0.40, 0) then
							lie("litter", "strand/sticks", x, z, along + (c - 0.5) * 2, 0.8 + 0.5 * d, 0.01)
						elseif b < 0.0022 and free(x, z, 2) then
							lie("drift", "strand/crate_broken", x, z, c * 6.283, 1, 0.07)
						end
					end
				end
			end
			-- A frame has room for a little of this.
			if os.clock() - began > 0.006 then
				task.wait()
				began = os.clock()
				if turn ~= mine then
					shape:Destroy()
					return
				end
			end
		end

		-- --- on the ground -----------------------------------------------------

		local from = model()
		local zero: Vector3 = WildScout.Zero()
		local made = Instance.new("Folder")
		made.Name = "Strewn"
		for _, name in ORDER do
			local points = laid[name]
			if points.Count == 0 then
				continue
			end
			local rocks = Instance.new("InstanceGroup")
			rocks.Name = name
			rocks.CullDistance = KINDS[name].Far
			rocks.CFrame = CFrame.new(zero)
			for mesh, index in points.Asset do
				local entry = Instance.new("InstanceMesh")
				entry.Name = mesh
				entry.Template = from:FindFirstChild(mesh) :: Instance
				entry.Index = index
				entry.Parent = rocks
			end
			local data = buffer.create(points.Count * POINT)
			buffer.copy(data, 0, points.Data, 0, points.Count * POINT)
			if not rocks:SetPoints(data) then
				warn(`{name}: the points were refused`)
			end
			rocks.Parent = made
		end
		for _, body in shape:GetChildren() do
			(body :: BasePart).Position += zero
		end
		shape.Parent = made
		made.Parent = workspace
		folder = made
	end

	return {
		Lay = function(plan: any, land: any)
			clear()
			lay(plan, land, turn)
		end,
		Clear = clear,
		Count = function(): ({ [string]: number }, number)
			return table.clone(counts), bodies
		end,
	}
end

return IsleStrew
