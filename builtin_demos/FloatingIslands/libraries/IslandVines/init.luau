--!strict
--!native
-- Ropes of old roots that hang from island to island: some stems wound round each other in the sag of a chain, with
-- ivy on them and curtains of it below.
--
--   local ivy = IslandVines.Hang(folder, "Island beds", { { From = a, To = b, Sag = 0.2, Thick = 0.4, Ivy = 0.5 } })
--   isles.Dress(ivy)
--
-- A rope with `Walk` carries whoever goes over it on flat boxes that nobody sees. On the server.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local IslandVines = {}

export type Rope = {
	From: Vector3,
	To: Vector3,
	-- How deep it hangs, as a share of its length.
	Sag: number,
	-- Metres from its middle to its outside.
	Thick: number,
	-- How much of it is hung with ivy, 0 to 1, and how long that is in metres.
	Ivy: number,
	Curtain: number?,
	Walk: boolean?,
}
-- As `IslandRock` takes its holds: 0 a mat, 1 a strand of `Size` metres.
export type Hold = { At: Vector3, Normal: Vector3, Size: number, Kind: number }

local SIDES = 7
-- Position, normal, coordinates.
local STRIDE = 32

-- Where a rope is at `t`, 0 to 1.
local function on(rope: Rope, t: number): Vector3
	local length = (rope.To - rope.From).Magnitude
	return rope.From:Lerp(rope.To, t) - Vector3.new(0, rope.Sag * length * 4 * t * (1 - t), 0)
end

local function wound(rope: Rope, seed: number, parent: Instance, material: Material, part: number, from: number, to: number)
	local random = Random.new(seed)
	local length = (rope.To - rope.From).Magnitude * (to - from)
	local stems = {}
	for index = 1, 7 do
		-- One goes nearly straight and carries the others.
		local heart = index == 1
		table.insert(stems, {
			Radius = rope.Thick * (if heart then 0.42 else random:NextNumber(0.13, 0.34)),
			Out = rope.Thick * (if heart then 0.08 else random:NextNumber(0.5, 0.95)),
			Turns = random:NextNumber(0.015, 0.06) * (if index % 3 == 0 then -1 else 1) / math.max(rope.Thick, 0.25) * 0.5,
			Start = index * 2.4 + random:NextNumber(0, 1),
			Slack = if heart or random:NextNumber() < 0.55 then 0 else random:NextNumber(0.4, 1.5),
			Wave = random:NextNumber(0, 6),
		})
	end
	local rings = math.max(math.ceil(length / 0.55), 6)
	local points = #stems * (rings + 1) * (SIDES + 1)
	local bytes, order = buffer.create(points * STRIDE), buffer.create(#stems * rings * SIDES * 24)
	local middle = on(rope, (from + to) / 2)
	local o, c, first = 0, 0, 0
	local whole = (rope.To - rope.From).Magnitude
	for _, stem in stems do
		local function at(t: number): Vector3
			local here = on(rope, t)
			local ahead = (on(rope, t + 0.002) - on(rope, t - 0.002)).Unit
			local aside = ahead:Cross(Vector3.yAxis).Unit
			local up = aside:Cross(ahead)
			local metres = t * whole
			local angle = stem.Start + metres * stem.Turns * 2 * math.pi
			-- They come apart at their ends, where they go into the rock.
			local open = 1 + 1.6 * (math.max(0, 1 - metres / 4) ^ 2 + math.max(0, 1 - (whole - metres) / 4) ^ 2)
			local out = stem.Out * open * (0.85 + 0.25 * math.sin(metres * 0.7 + stem.Wave))
			local slack = stem.Slack * (0.5 - 0.5 * math.cos(metres / 13 * 2 * math.pi + stem.Wave)) * math.min(metres / 6, (whole - metres) / 6, 1)
			-- And bend down into it.
			local dives = 1.6 * (math.max(0, 1 - metres / 2) ^ 2 + math.max(0, 1 - (whole - metres) / 2) ^ 2)
			return here + aside * math.cos(angle) * out + up * math.sin(angle) * out - Vector3.new(0, slack + dives, 0)
		end
		for ring = 0, rings do
			local t = from + (to - from) * ring / rings
			local centre, ahead = at(t), (at(t + 0.001) - at(t - 0.001)).Unit
			local aside = ahead:Cross(Vector3.yAxis).Unit
			local up = aside:Cross(ahead)
			local metres = t * whole
			local radius = stem.Radius * (0.85 + 0.3 * math.noise(metres * 0.6, stem.Wave, seed))
			for side = 0, SIDES do
				local angle = side / SIDES * 2 * math.pi
				local normal = aside * math.cos(angle) + up * math.sin(angle)
				local knot = 1 + 0.35 * math.noise(metres * 1.3, side % SIDES * 0.9, stem.Wave)
				local place = centre + normal * radius * knot - middle
				for index, value in { place.X, place.Y, place.Z, normal.X, normal.Y, normal.Z, 0.35 + 0.35 * normal.Y + 0.2, 0 } do
					buffer.writef32(bytes, o + (index - 1) * 4, value)
				end
				o += STRIDE
			end
		end
		for ring = 0, rings - 1 do
			for side = 0, SIDES - 1 do
				local a = first + ring * (SIDES + 1) + side
				local b = a + SIDES + 1
				for _, corner in { a, a + 1, b, a + 1, b + 1, b } do
					buffer.writeu32(order, c, corner)
					c += 4
				end
			end
		end
		first += (rings + 1) * (SIDES + 1)
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `Rope {seed} {part}`
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometryFromBuffer({ VertexCount = points, IndexFormat = "u32", Stride = STRIDE, Position = 0, Normal = 12, UV = 24 }, bytes, order), "a rope was refused")
	-- A part's own middle is that of the box round its mesh.
	local low: Vector3, high: Vector3 = Vector3.one * math.huge, -Vector3.one * math.huge
	for index = 0, points - 1 do
		local place = Vector3.new(buffer.readf32(bytes, index * STRIDE), buffer.readf32(bytes, index * STRIDE + 4), buffer.readf32(bytes, index * STRIDE + 8))
		low, high = low:Min(place) :: any, high:Max(place) :: any
	end
	local made = Instance.new("MeshPart")
	made.Name = mesh.Name
	made.MeshId = mesh.ContentId
	made.Size = high - low
	made.Position = middle + (low + high) / 2
	made.Anchored = true
	made.CanCollide, made.CanQuery, made.CanTouch = false, false, false
	made.MaterialInstance = material
	made.Parent = parent
end

-- A box nobody sees, whose top goes from one place to another.
local function tread(parent: Instance, name: string, a: Vector3, b: Vector3, thick: number)
	local plank = Instance.new("Part")
	plank.Name = name
	plank.Size = Vector3.new(math.max(thick * 3, 1.4), 0.2, (b - a).Magnitude + 0.25)
	plank.CFrame = CFrame.lookAt((a + b) / 2, b) * CFrame.new(0, -0.1, 0)
	plank.Anchored = true
	plank.Transparency = 1
	plank.CastShadow = false
	plank:SetAttribute("Step", "Wood")
	plank.Parent = parent
end

-- Leads one end of a rope with `Walk` onto its island, for the rock is seldom as high as the rope there. `rock` has to be
-- read by now.
function IslandVines.Land(parent: Instance, rope: Rope, atEnd: boolean, rock: MeshPart)
	local only = RaycastParams.new()
	only.FilterType = "Include"
	only.FilterDescendantsInstances = { rock }
	local length = (rope.To - rope.From).Magnitude
	local over = Vector3.new(0, rope.Thick * 0.9, 0)
	local last = if atEnd then rope.To else rope.From
	-- Up to where the rock is steepest seen from the rope, as wide as a body, so nothing of it is over the way. The way
	-- leaves the rope earlier where the rock is high.
	local gentlest, from, aim = math.huge, nil :: Vector3?, nil :: Vector3?
	for _, back in { 3, 5, 7, 9 } do
		local start = on(rope, if atEnd then 1 - math.min(back / length, 0.4) else math.min(back / length, 0.4)) + over
		local flat = (last - start) * Vector3.new(1, 0, 1)
		local inward = flat.Unit
		local aside = inward:Cross(Vector3.yAxis)
		local steepest, crest = -math.huge, nil :: Vector3?
		for far = 1, flat.Magnitude + 2.5, 0.25 do
			for lane = -0.45, 0.45, 0.45 do
				local hit = workspace:Raycast(start + inward * far + aside * lane + Vector3.new(0, 12, 0), Vector3.new(0, -24, 0), only)
				if hit ~= nil and (hit.Position.Y + 0.05 - start.Y) / far > steepest then
					steepest = (hit.Position.Y + 0.05 - start.Y) / far
					crest = start + inward * far + Vector3.new(0, steepest * far, 0)
				end
			end
		end
		if crest ~= nil and steepest < gentlest then
			gentlest, from, aim = steepest, start, crest
		end
		if gentlest < 0.6 then
			break
		end
	end
	if from ~= nil and aim ~= nil then
		tread(parent, "Landing", from, aim, rope.Thick)
	end
end

function IslandVines.Hang(parent: Instance, ropes: { Rope }): { Hold }
	local material = Instance.new("Material")
	material.Name = "Island roots"
	material.MaterialId = "demoassets/shared/image/ground/ledge.amat"
	material.Shader = "IslandRock"
	material:SetMaterialParameter("metres", 1.6)
	material:SetMaterialParameter("moss", 0.36)
	material:SetMaterialParameter("stone", Rect.new(0.3, 0.215, 0.15, 1))
	material:SetMaterialParameter("pale", Rect.new(0.5, 0.38, 0.27, 1))
	material.Parent = ReplicatedStorage

	local holds = {} :: { Hold }
	for index, rope in ropes do
		local length = (rope.To - rope.From).Magnitude
		local random = Random.new(index * 13)
		-- In pieces, so the far end of a long one is not drawn as fine as the near one.
		local pieces = math.max(math.round(length / 28), 1)
		for piece = 1, pieces do
			wound(rope, index, parent, material, piece, (piece - 1) / pieces, piece / pieces)
		end
		-- Ivy in bunches: nowhere, and then much.
		for metres = 0.6, length - 0.6, 0.45 do
			local t = metres / length
			local thick = math.noise(metres * 0.13, index * 3.7) + 0.5 + 0.5 * math.max(0, 1 - math.min(metres, length - metres) / 6)
			if random:NextNumber() > math.clamp((thick - 0.95 + rope.Ivy) * 1.6, 0, 1) then
				continue
			end
			local at = on(rope, t)
			local aside = (rope.To - rope.From):Cross(Vector3.yAxis).Unit
			local side = if random:NextNumber() < 0.5 then 1 else -1
			table.insert(holds, { At = at + Vector3.new(0, rope.Thick * 0.8, 0), Normal = (Vector3.yAxis + aside * side * 0.7).Unit, Size = random:NextNumber(0.5, 0.9), Kind = 0 })
			if random:NextNumber() < 0.75 then
				table.insert(holds, { At = at - Vector3.new(0, rope.Thick * 0.5, 0), Normal = aside * side, Size = (rope.Curtain or 2.5) * random:NextNumber(0.3, 1.1) * math.clamp(thick, 0.4, 1.1), Kind = 1 })
			end
		end
		if rope.Walk then
			local steps, over = math.ceil(length / 1.6), Vector3.new(0, rope.Thick * 0.9, 0)
			for step = 1, steps do
				tread(parent, "Footing", on(rope, (step - 1) / steps) + over, on(rope, step / steps) + over, rope.Thick)
			end
		end
	end
	return holds
end

return IslandVines
