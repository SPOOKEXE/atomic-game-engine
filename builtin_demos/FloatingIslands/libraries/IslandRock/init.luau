--!strict
--!native
-- Islands that hang in the air: the rock, what it wears and what grows on it.
--
--   local IslandRock = require((script :: any).IslandRock)
--   local isles = IslandRock.Build({ { Rock = "great", At = Vector3.new(0, 330, 0), Turn = 0, Scale = 1 } })
--   isles.Rim(1, Vector3.new(0, 300, 200))  -- a place on the edge of the first, on that side
--
-- `source/make.py` carves the meshes and finds where plants hold on to them: ivy over the rim and down the sides, strands
-- that hang free, bushes on ledges and trees on top. Those are plants of one `FoliageField` and not of a
-- `VegetationLayer`, for they have to be there from as far as an island is seen. Grass and flowers for whoever stands on
-- top come from a layer. Call it on the server.
local MaskService = game:GetService("MaskService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local VegetationService = game:GetService("VegetationService")

local Rocks = require((script :: any).Rocks) :: { [string]: { Middle: Vector3, Size: Vector3, Holds: string } }
local Weave = require((script :: any).Weave)

local IslandRock = {}

export type Place = {
	-- A name in `Rocks`.
	Rock: string,
	-- Where the middle of its top is.
	At: Vector3,
	-- Degrees round the upright, and off it.
	Turn: number,
	Tilt: number?,
	Scale: number,
}
-- Where a plant holds on, in the frame of its rock.
export type Hold = { At: Vector3, Normal: Vector3, Size: number, Kind: number }
export type Isles = {
	Folder: Folder,
	Parts: { MeshPart },
	Frames: { CFrame },
	-- A place on the edge of an island, on the side of `toward`, and how its rock looks there.
	Rim: (island: number, toward: Vector3) -> (Vector3, Vector3),
	-- Hangs ivy on more places, those of ropes, given in the space of the world.
	Dress: (holds: { Hold }) -> (),
}

-- Those of limestone.
local LIME = { crag = true, spire = true }
local MAT, STRAND, BUSH, TREE = 0, 1, 2, 3
-- The paint for what `Grow` lays on the tops.
local TOPS = "Island tops"

local ANY = { 0, 0, 1, 1 }
local MILD = { 0, 6, 22, 30 }
local PLANTS: { [string]: { [string]: any } } = {
	-- A pine that has stood in the wind all its life: a crooked stem, and its needles in flat shelves.
	["Isle Pine"] = {
		Form = "Tree", Stratum = "Canopy", Crown = "Umbrella", Leaf = "Needle",
		Size = { Height = 7.5, Spread = 3.6, SizeVariation = 0.2 },
		Stem = { StemRadius = 0.2, RootFlare = 0.9, BareStem = 0.4, Lean = 16, Crook = 0.9, BarkColor = "#5e4a3c", BarkAccent = "#3a2d25" },
		Branches = { BranchCount = 26, BranchAngleLow = 95, BranchAngleHigh = 62, BranchDroop = 0.1, LightSeeking = 0.35, TwigCount = 8, TwigLength = 0.42 },
		Leaves = { LeafCount = 13000, LeafLength = 0.2, LeafWidth = 0.14, LeafColor = "#1c2f18", LeafAccent = "#3a5026", Translucency = 0.35, Evergreen = 1 },
		Placement = { Abundance = 0 },
	},
	-- Low and round, over the edge of the rock.
	["Isle Oak"] = {
		Form = "Tree", Stratum = "Canopy", Crown = "Round", Leaf = "Ovate",
		Size = { Height = 6, Spread = 3.4, SizeVariation = 0.25 },
		Stem = { StemRadius = 0.2, RootFlare = 1, BareStem = 0.2, Lean = 14, Crook = 0.9, BarkColor = "#57493b", BarkAccent = "#352c24" },
		Branches = { BranchCount = 34, BranchAngleLow = 98, BranchAngleHigh = 34, BranchDroop = 0.2, LightSeeking = 0.35, TwigCount = 9, TwigLength = 0.42 },
		Leaves = { LeafCount = 6500, LeafLength = 0.34, LeafWidth = 0.6, LeafDroop = 0.35, LeafColor = "#2a421a", LeafAccent = "#5b782f", Translucency = 0.8 },
		Placement = { Abundance = 0 },
	},
	["Isle Shrub"] = {
		Form = "Shrub", Stratum = "Understory", Leaf = "Ovate",
		Size = { Height = 1.5, Spread = 1.3, SizeVariation = 0.3, Stems = 9 },
		Stem = { StemRadius = 0.016, BareStem = 0.03, Lean = 56, Crook = 0.4, BarkColor = "#5b4d3e", BarkAccent = "#3a3028" },
		Branches = { BranchCount = 54, BranchAngleLow = 95, BranchAngleHigh = 45, BranchDroop = 0.5, TwigCount = 4, TwigDroop = 0.5 },
		Leaves = { LeafCount = 2400, LeafLength = 0.11, LeafWidth = 0.6, LeafDroop = 0.5, LeafColor = "#2c451c", LeafAccent = "#546f30", Translucency = 0.6 },
		Placement = { Abundance = 0 },
	},
	["Isle Grass"] = {
		Form = "Grass", Stratum = "Ground",
		Size = { Height = 0.42, Spread = 0.44, SizeVariation = 0.5 },
		Blades = { BladeCount = 72, BladeWidth = 0.0125, BladeBend = 0.9 },
		Leaves = { LeafColor = "#33481f", LeafAccent = "#5f7434", Translucency = 0.5, Evergreen = 0.6 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 42, 56 } },
		Placement = { Abundance = 7, Spacing = 0.14, PatchSize = 3, PatchStrength = 0.3, SlopeAlign = 0.7, Collision = 0 },
		Wind = { Flexibility = 1 },
	},
	["Isle Fern"] = {
		Form = "Fern", Stratum = "Understory",
		Size = { Height = 0.5, Spread = 0.55, SizeVariation = 0.5 },
		Leaves = { LeafCount = 12, LeafLength = 0.7, LeafWidth = 0.36, LeafDroop = 0.85, LeafColor = "#2f4c1c", LeafAccent = "#5a7630", Translucency = 0.8 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 52, 66 } },
		Placement = { Abundance = 0.6, Spacing = 0.7, PatchSize = 4, PatchStrength = 0.9, SlopeAlign = 0.5, Collision = 0 },
		Wind = { Flexibility = 0.7 },
	},
	["Isle Anemone"] = {
		Form = "Flower", Stratum = "Ground",
		Size = { Height = 0.36, Spread = 0.26, SizeVariation = 0.3, Stems = 7 },
		Stem = { StemRadius = 0.002, Lean = 18 },
		Blades = { BladeCount = 12, BladeWidth = 0.03, BladeBend = 0.8 },
		Leaves = { LeafColor = "#2c4a1e", LeafAccent = "#4a6a2c" },
		Flowers = { FlowerCount = 8, PetalCount = 7, PetalLength = 0.036, PetalWidth = 0.6, PetalCup = 24, PetalColor = "#d6d8d8", PetalAccent = "#e2e0e2", CenterColor = "#c8b040", CenterSize = 0.28, BloomStart = 0, BloomEnd = 1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 40, 52 } },
		Placement = { Abundance = 1, Spacing = 0.24, PatchSize = 4, PatchStrength = 1, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	["Isle Bell"] = {
		Form = "Flower", Stratum = "Ground",
		Size = { Height = 0.55, Spread = 0.22, SizeVariation = 0.35, Stems = 4 },
		Stem = { StemRadius = 0.0026, Lean = 14 },
		Blades = { BladeCount = 12, BladeWidth = 0.02, BladeBend = 0.7 },
		Leaves = { LeafColor = "#34501f", LeafAccent = "#55702f" },
		Flowers = { FlowerCount = 16, FlowerSpike = 0.4, PetalCount = 5, PetalLength = 0.03, PetalWidth = 0.7, PetalCup = 55, PetalColor = "#5a62c0", PetalAccent = "#8f8fe0", CenterColor = "#e8dcc0", CenterSize = 0.2, BloomStart = 0, BloomEnd = 1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 40, 52 } },
		Placement = { Abundance = 0.7, Spacing = 0.3, PatchSize = 5, PatchStrength = 1, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
}

-- --- reading the holds ---------------------------------------------------------

local LETTERS = {} :: { [number]: number }
for index = 1, 64 do
	LETTERS[string.byte("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", index)] = index - 1
end

local function unpacked(text: string): { Hold }
	local bytes, at = buffer.create(#text // 4 * 3), 0
	for index = 1, #text, 4 do
		local a, b, c, d = string.byte(text, index, index + 3)
		local whole = LETTERS[a] * 262144 + LETTERS[b] * 4096 + (LETTERS[c] or 0) * 64 + (LETTERS[d] or 0)
		buffer.writeu8(bytes, at, whole // 65536)
		buffer.writeu8(bytes, at + 1, whole // 256 % 256)
		buffer.writeu8(bytes, at + 2, whole % 256)
		at += 3
	end
	local holds = {}
	for from = 0, buffer.len(bytes) - 10, 10 do
		local x, z, kind = buffer.readi8(bytes, from + 6) / 127, buffer.readi8(bytes, from + 7) / 127, buffer.readu8(bytes, from + 9)
		local y = math.sqrt(math.max(1 - x * x - z * z, 0)) * (if kind >= 8 then -1 else 1)
		table.insert(holds, {
			At = Vector3.new(buffer.readi16(bytes, from), buffer.readi16(bytes, from + 2), buffer.readi16(bytes, from + 4)) / 100,
			Normal = Vector3.new(x, y, z),
			Size = buffer.readu8(bytes, from + 8) / 20,
			Kind = kind % 8,
		})
	end
	return holds
end

-- --- plants --------------------------------------------------------------------

-- Rows of 32 bytes for `FoliageField:AddPlants`, by the name of their species.
type Beds = { [string]: { { At: CFrame, Scale: number, Tint: number } } }

local function row(beds: Beds, species: string, at: CFrame, scale: number, tint: number)
	local bed = beds[species]
	if bed == nil then
		bed = {}
		beds[species] = bed
	end
	table.insert(bed, { At = at, Scale = scale, Tint = tint })
end

-- The turn of a frame as X, Y, Z and W, from its largest part: by an axis and an angle a half turn comes out wrong.
local function turnOf(frame: CFrame): { number }
	local x, y, z = frame.RightVector, frame.UpVector, -frame.LookVector
	local w, i, j, k = 1 + x.X + y.Y + z.Z, 1 + x.X - y.Y - z.Z, 1 - x.X + y.Y - z.Z, 1 - x.X - y.Y + z.Z
	local most = math.max(w, i, j, k)
	local q = if most == w then { y.Z - z.Y, z.X - x.Z, x.Y - y.X, w }
		elseif most == i then { i, x.Y + y.X, z.X + x.Z, y.Z - z.Y }
		elseif most == j then { x.Y + y.X, j, y.Z + z.Y, z.X - x.Z }
		else { z.X + x.Z, y.Z + z.Y, k, x.Y - y.X }
	local size = 2 * math.sqrt(most)
	return { q[1] / size, q[2] / size, q[3] / size, q[4] / size }
end

local function plant(field: FoliageField, beds: Beds)
	for species, bed in beds do
		local bytes = buffer.create(#bed * 32)
		for index, each in bed do
			local o, place = (index - 1) * 32, each.At.Position
			buffer.writef32(bytes, o, place.X)
			buffer.writef32(bytes, o + 4, place.Y)
			buffer.writef32(bytes, o + 8, place.Z)
			buffer.writef32(bytes, o + 12, each.Scale)
			for k, value in turnOf(each.At) do
				buffer.writei16(bytes, o + 14 + k * 2, math.round(math.clamp(value, -1, 1) * 32767))
			end
			-- Lighter and darker, yellower and bluer, each a little.
			local light = 200 + each.Tint * 55
			buffer.writeu32(bytes, o + 24, bit32.bor(math.round(light), bit32.lshift(math.round(light * (0.94 + 0.06 * each.Tint)), 8), bit32.lshift(math.round(light * (0.98 - 0.22 * each.Tint)), 16), 0xFF000000))
			buffer.writeu16(bytes, o + 28, 65535)
			buffer.writeu16(bytes, o + 30, math.floor(each.Tint * 65535))
		end
		assert(field:AddPlants(species, bytes), `the islands have no room for their {species}`)
	end
end

-- The kinds of plants that the field holds. Strands come in three lengths, for one that is stretched has long leaves.
local HANGS = { 1.8, 3.6, 7 }
local TREES, BUSHES = { "Isle Pine", "Isle Oak" }, { "Isle Shrub" }
local WAYS = 3

local function species(field: FoliageField)
	local function kind(name: string, meshes: { string }, levels: { number }, rest: { [string]: any })
		local made = Instance.new("FoliageSpecies")
		made.Name = name
		made.MeshId = meshes[1]
		for level = 2, 4 do
			if meshes[level] ~= nil then
				(made :: any)[`Lod{level - 1}MeshId`] = meshes[level]
				;(made :: any)[`Lod{level - 1}Distance`] = levels[level - 1]
			end
		end
		made.Roughness = 0.6
		for property, value in rest do
			(made :: any)[property] = value
		end
		made.Parent = field
	end
	for way = 1, WAYS do
		kind(`Mat{way}`, { Weave.Mat(way, 110, 0.105), Weave.Mat(way + 10, 34, 0.2, 1.2), Weave.Mat(way + 20, 7, 0.5, 1.2) }, { 26, 80 }, { Translucency = 0.95, CullDistance = 1200, ImpostorDistance = -1 })
		for index, drop in HANGS do
			kind(`Hang{index}{way}`, {
				Weave.Strand(way + index * 10, drop, 6, 0.1, 0.15),
				Weave.Strand(way + index * 10 + 100, drop, 5, 0.22, 0.26, 1.2),
				Weave.Strand(way + index * 10 + 200, drop, 4, 0.55, 0.5, 1.2),
			}, { 28, 85 }, { Translucency = 0.7, CullDistance = 1200, ImpostorDistance = -1 })
		end
	end
	for _, name in { table.unpack(TREES), table.unpack(BUSHES) } do
		for way = 1, WAYS do
			local meshes = {}
			for level = 0, 3 do
				local mesh = VegetationService:CreatePlantMesh(name, { Seed = way * 17, Age = 1, Season = 0.25, Level = level })
				mesh.Name = `{name} {way} {level}`
				mesh.Parent = ReplicatedStorage
				table.insert(meshes, mesh.ContentId)
			end
			kind(`{name} {way}`, meshes, if name == "Isle Shrub" then { 16, 45, 110 } else { 35, 90, 220 }, { Translucency = 0.6, CrownShade = 0.7, CullDistance = 3000, BendStrength = 0.4 })
		end
	end
end

-- A frame on the rock whose Y is `up`, and whose Z goes down along it, or away from it where it is level.
local function standing(at: Vector3, up: Vector3, down: Vector3): CFrame
	local z = down - up * down:Dot(up)
	z = if z.Magnitude < 0.05 then up:Cross(Vector3.xAxis).Unit else z.Unit
	return CFrame.fromMatrix(at, up:Cross(z).Unit, up)
end

-- `bare` says that all holds are wanted, as on a rope.
local function dress(beds: Beds, holds: { Hold }, home: CFrame, scale: number, seed: number, bare: boolean?)
	local random = Random.new(seed)
	for _, hold in holds do
		local at, normal = home:PointToWorldSpace(hold.At * scale), home:VectorToWorldSpace(hold.Normal)
		local way, tint = random:NextInteger(1, WAYS), random:NextNumber()
		if hold.Kind == MAT then
			-- All along the rim, and from there down in tongues with bare rock between them.
			local tongue = math.noise(math.atan2(hold.At.Z, hold.At.X) * hold.At.Magnitude * 0.16, seed * 0.7, hold.At.Y * 0.03) + 0.5
			if not bare and hold.Normal.Y < 0.55 and -hold.At.Y > 2.2 + 34 * math.max(tongue - 0.56, 0) then
				continue
			end
			-- One island in the large has as many leaves for each metre as a small one.
			row(beds, `Mat{way}`, standing(at + normal * 0.02, normal, -Vector3.yAxis) * CFrame.Angles(0, random:NextNumber(-0.5, 0.5), 0), hold.Size * math.max(scale, 0.8), tint)
		elseif hold.Kind == STRAND then
			local length = hold.Size * scale
			local index = if length < 2.6 then 1 elseif length < 5 then 2 else 3
			local level = Vector3.new(normal.X, 0, normal.Z)
			local out = if level.Magnitude > 0.05 then level.Unit else Vector3.xAxis
			row(beds, `Hang{index}{way}`, standing(at, Vector3.yAxis, out), math.clamp(length / HANGS[index], 0.7, 1.35), tint)
		else
			local tree = hold.Kind == TREE
			local names = if tree then TREES else BUSHES
			local up = (normal * (if tree then 0.35 else 0.8) + Vector3.yAxis).Unit
			local frame = standing(at - up * 0.12, up, home.LookVector) * CFrame.Angles(0, random:NextNumber(0, 6.28), 0)
			row(beds, `{names[random:NextInteger(1, #names)]} {way}`, frame, hold.Size * math.max(scale, 0.7), tint)
		end
	end
end

-- --- the rock --------------------------------------------------------------------

function IslandRock.Build(places: { Place }): Isles
	local folder = Instance.new("Folder")
	folder.Name = "Floating islands"
	for name, recipe in PLANTS do
		VegetationService:SetRecipe(name, recipe :: any)
	end

	local shader = Instance.new("ShaderScript")
	shader.Name = "IslandRock"
	shader.Source = require((script :: any).Face) :: any
	shader.Parent = ReplicatedStorage
	local function stone(name: string, picture: string): Material
		local made = Instance.new("Material")
		made.Name = name
		made.MaterialId = `demoassets/shared/image/ground/{picture}.amat`
		made.Shader = "IslandRock"
		made.Parent = ReplicatedStorage
		return made
	end
	local earthy, lime = stone("Island beds", "ledge"), stone("Island limestone", "cliff")
	-- What is seen from afar shows a large picture, or one sees it repeat.
	local far = stone("Island stack", "crag")
	far:SetMaterialParameter("metres", 34)
	far:SetMaterialParameter("moss", 0.42)
	lime:SetMaterialParameter("metres", 11)
	lime:SetMaterialParameter("stone", Rect.new(0.8, 0.77, 0.72, 1))
	lime:SetMaterialParameter("pale", Rect.new(1.5, 1.42, 1.28, 1))
	lime:SetMaterialParameter("moss", 0.56)

	local holds = {} :: { [string]: { Hold } }
	local parts, frames, beds = {}, {}, {} :: Beds
	for index, place in places do
		local rock = Rocks[place.Rock]
		assert(rock, `there is no rock "{place.Rock}"`)
		local home = CFrame.new(place.At) * CFrame.Angles(0, math.rad(place.Turn), 0) * CFrame.Angles(math.rad(place.Tilt or 0), 0, 0)
		local part = Instance.new("MeshPart")
		part.Name = `Island {index} {place.Rock}`
		part.MeshId = `demoassets/FloatingIslands/mesh/{place.Rock}.amesh`
		part.Size = rock.Size * place.Scale
		part.CFrame = home * CFrame.new(rock.Middle * place.Scale)
		part.Anchored = true
		part.CollisionShape = Enum.ShapeKind.Mesh
		part.CollisionGeometry = part.MeshId
		part.MaterialInstance = if place.Rock == "stack" then far elseif LIME[place.Rock] then lime else earthy
		part.MaskCellSize = 1
		part:SetAttribute("Step", "Grass")
		part.Parent = folder
		parts[index], frames[index] = part, home
		holds[place.Rock] = holds[place.Rock] or unpacked(rock.Holds)
		dress(beds, holds[place.Rock], home, place.Scale, index * 71)
	end

	local field = Instance.new("FoliageField")
	field.Name = "Island plants"
	species(field)
	field.Parent = folder
	plant(field, beds)
	folder.Parent = workspace

	return {
		Folder = folder,
		Parts = parts,
		Frames = frames,
		Dress = function(more: { Hold })
			local own = {} :: Beds
			dress(own, more, CFrame.identity, 1, 5, true)
			plant(field, own)
		end,
		Rim = function(island: number, toward: Vector3): (Vector3, Vector3)
			local place, home = places[island], frames[island]
			local aim = home:PointToObjectSpace(toward) / place.Scale
			local flat = Vector3.new(aim.X, 0, aim.Z).Unit
			local best, found = -math.huge, nil :: Hold?
			for _, hold in holds[place.Rock] do
				if hold.Kind == MAT and hold.At.Y > -4.5 then
					-- Out on that side, not off to one side of it, and on a face that looks there.
					local out, aside = hold.At:Dot(flat), hold.At:Dot(Vector3.new(-flat.Z, 0, flat.X))
					local score = out - 1.3 * math.abs(aside) + 3 * hold.Normal:Dot(flat)
					if score > best then
						best, found = score, hold
					end
				end
			end
			assert(found, "an island with no ivy has no rim")
			-- Halfway up to the lip over that face: whoever comes over a rope from lower down stands before a wall, and a
			-- rope from higher up ends in the air.
			local at = found.At
			local lip, inward = at.Y, (at - found.Normal * 1.4) * Vector3.new(1, 0, 1)
			for _, hold in holds[place.Rock] do
				if hold.Kind == MAT and hold.Normal.Y > 0.5 and (hold.At * Vector3.new(1, 0, 1) - inward).Magnitude < 1.6 then
					lip = math.max(lip, hold.At.Y)
				end
			end
			return home:PointToWorldSpace(Vector3.new(at.X, (at.Y + lip) / 2, at.Z) * place.Scale), home:VectorToWorldSpace(found.Normal)
		end,
	}
end

-- Whether a part has the shape of its mesh by now: until its file is read it is a box, and a ray meets its lid.
local function isRead(part: MeshPart): boolean
	local only = RaycastParams.new()
	only.FilterType = "Include"
	only.FilterDescendantsInstances = { part }
	local corner = part.CFrame:PointToWorldSpace(part.Size * Vector3.new(0.49, 0.5, 0.49))
	local middle = part.Position + Vector3.new(0, part.Size.Y, 0)
	local down = Vector3.new(0, -2 * part.Size.Y, 0)
	return workspace:Raycast(corner + Vector3.new(0, 1, 0), down, only) == nil and workspace:Raycast(middle, down, only) ~= nil
end

-- Calls back once a ray meets the rock of an island and not the box around it.
function IslandRock.WhenRead(part: MeshPart, done: () -> ())
	task.spawn(function()
		for _ = 1, 300 do
			if isRead(part) then
				done()
				return
			end
			task.wait(0.1)
		end
		warn(`IslandRock: the mesh of {part.Name} never came`)
	end)
end

-- Grass, ferns and flowers on every top, for whoever comes near. It waits for the meshes, so it answers at once and
-- plants later.
function IslandRock.Grow(isles: Isles): VegetationLayer
	local layer = Instance.new("VegetationLayer")
	layer.Name = "Island meadow"
	layer.Mask = TOPS
	layer.Species = "Isle Grass, Isle Fern, Isle Anemone, Isle Bell"
	layer.Density = 0.45
	layer.Temperature, layer.TemperatureVariation, layer.LapseRate = 14, 0, 0
	layer.Moisture, layer.MoistureVariation = 0.7, 0
	layer.Fertility, layer.FertilityVariation = 0.6, 0
	layer.WaterLevel = -10000
	layer.Season = 0.25
	layer.ViewDistance, layer.GroundDistance, layer.FarDistance = 120, 60, 0
	layer.TrailSeconds = 90
	layer.LushColor = Color3.fromRGB(64, 88, 30)
	layer.Parent = workspace
	for _, part in isles.Parts do
		-- Nobody comes near enough to see grass on a crag, and its tall sides are much to look through for a top.
		if string.find(part.Name, "crag") or string.find(part.Name, "spire") or string.find(part.Name, "stack") then
			continue
		end
		IslandRock.WhenRead(part, function()
			MaskService:Fill(part, TOPS, 1, Vector3.yAxis)
		end)
	end
	return layer
end

return IslandRock
