--!strict
-- What grows on the land of the storm demos: grass, woods, single trees, wheat and corn. The engine
-- grows them and bends them with the wind of the weather. A tornado pulls trees out by the roots, and
-- `Restore` puts every one back.
local MaskService = game:GetService("MaskService")
local VegetationService = game:GetService("VegetationService")
local Country = require(script.Parent.Country)
local Town = require(script.Parent.Town)
local Wreck = require(script.Parent.Wreck)

local Grove = {}

-- The mask that says where the trees of the town stand. It is painted on a plate just under the level
-- ground, because smooth terrain takes no paint.
local TREES = "Storm trees"
-- Metres a second that pull a tree out, and what carries it.
local PULLS, CARRIES = 52, 44
-- Seconds between two looks for trees, trees pulled out at a look, and how many may lie about.
local LOOK, EACH_LOOK, MOST = 0.25, 2, 36

local woods: { VegetationLayer } = {}
local crops: { VegetationLayer } = {}
local meadow: VegetationLayer
-- A tree of each kind that is copied for each one that flies.
local uprooted: { [string]: Model } = {}
local thrown: { Model } = {}
local clock = 0
Grove.Pulled = 0

-- Everything here is about 2.2 times life size, as the character is.
local function recipes()
	VegetationService:SetRecipe("Oak", {
		Size = { Height = 27, Spread = 12 }, Stem = { StemRadius = 0.75 }, Leaves = { LeafLength = 1.05 },
		Placement = { Spacing = 13, PatchSize = 190, PatchStrength = 0.9 },
	})
	VegetationService:SetRecipe("Beech", {
		Size = { Height = 32 }, Stem = { StemRadius = 0.7 }, Leaves = { LeafLength = 0.8 }, Placement = { Spacing = 12, PatchSize = 190, PatchStrength = 0.9 },
	})
	VegetationService:SetRecipe("Hazel", { Size = { Height = 5, Spread = 2.4 }, Leaves = { LeafLength = 0.36 }, Placement = { Spacing = 5 } })
	VegetationService:SetRecipe("Meadow Grass", {
		Size = { Height = 1.05, Spread = 1.1 }, Blades = { BladeWidth = 0.026 }, Placement = { Spacing = 0.36, PatchSize = 7 },
	})
	VegetationService:SetRecipe("Poppy", { Size = { Height = 1.1 }, Placement = { Abundance = 0.12 } })
	VegetationService:SetRecipe("Storm Wheat", {
		Form = "Grass", Stratum = "Understory", Leaf = "None",
		Size = { Height = 2.7, Spread = 1.5, SizeVariation = 0.12 },
		Blades = { BladeCount = 60, BladeWidth = 0.045, BladeBend = 0.35, SeedHead = 1 },
		Leaves = { LeafColor = "#a88c46", LeafAccent = "#c4a65a", AutumnColor = "#b89a50", Evergreen = 1 },
		Niche = { Temperature = { -40, -30, 50, 60 }, Moisture = { 0, 0, 1, 1 }, Fertility = { 0, 0, 1, 1 } },
		Placement = { Spacing = 1.15, PatchStrength = 0, GroundTint = 0, Collision = 0, Abundance = 1 },
		Wind = { Flexibility = 1 },
	})
	VegetationService:SetRecipe("Storm Corn", {
		Form = "Grass", Stratum = "Understory", Leaf = "None",
		Size = { Height = 6.2, Spread = 1.7, SizeVariation = 0.12 },
		Blades = { BladeCount = 13, BladeWidth = 0.17, BladeBend = 0.62, SeedHead = 0 },
		Leaves = { LeafColor = "#47662a", LeafAccent = "#6d8238", AutumnColor = "#9a8648", Evergreen = 1 },
		Niche = { Temperature = { -40, -30, 50, 60 }, Moisture = { 0, 0, 1, 1 }, Fertility = { 0, 0, 1, 1 } },
		Placement = { Spacing = 1.7, PatchStrength = 0, GroundTint = 0, Collision = 0, Abundance = 1 },
		Wind = { Flexibility = 0.8 },
	})
end

local function grow(name: string, mask: string, species: string, view: number, cover: number, far: number): VegetationLayer
	local layer = Instance.new("VegetationLayer")
	layer.Name = name
	layer.Mask = mask
	layer.Species = species
	layer.Seed = 7
	layer.Temperature = 15
	layer.TemperatureVariation = 3
	layer.Moisture = 0.58
	layer.MoistureVariation = 0.12
	layer.Fertility = 0.7
	layer.FertilityVariation = 0.1
	layer.ViewDistance = view
	layer.GroundDistance = cover
	layer.FarDistance = far
	layer.CrownShade = 0.45
	layer.Parent = workspace
	return layer
end

-- True where a tree would stand in a house or on the road.
local function taken(at: Vector3, radius: number): boolean
	if math.abs(at.Z) < Country.ROAD + radius then
		return true
	end
	for _, spot in Town.Bare do
		if (Vector3.new(at.X, 0, at.Z) - spot.At).Magnitude < spot.Radius + radius then
			return true
		end
	end
	return (Vector3.new(at.X, 0, at.Z) - Vector3.new(Country.POND.X, 0, Country.POND.Z)).Magnitude < 40 + radius
end

-- The woods end where the level ground begins, and leave the road free.
local function clearWoods()
	for x = -330, 330, 110 do
		VegetationService:Clear(Vector3.new(x, 0, 0), 235, woods[2])
	end
	for x = 380, 1000, 25 do
		for side = -1, 1, 2 do
			VegetationService:Clear(Vector3.new(side * x, 0, 0), 24, woods[2])
		end
	end
end

-- Paints where things grow, and grows them.
function Grove.Plant()
	local random = Random.new(41)
	recipes()

	local plate = Instance.new("Part")
	plate.Name = "Bed of the town"
	plate.Anchored = true
	plate.CanCollide = false
	plate.CanQuery = false
	plate.CastShadow = false
	-- It is the ground one sees until the terrain is there, some seconds after the start.
	plate.Color = Color3.fromRGB(44, 48, 26)
	plate.Size = Vector3.new(2 * Country.HALF.X, 1, 2 * Country.HALF.Z)
	plate.Position = Vector3.new(0, -1.1, 0)
	plate.Parent = workspace;
	(plate :: any).MaskCellSize = 1

	-- Shade trees in the gardens, in hedgerows and along the fields.
	local function tree(x: number, z: number)
		local at = Vector3.new(x, -0.45, z)
		if not taken(at, 3) then
			MaskService:Paint(plate, at, 6, 1, TREES, { Hardness = 1 })
		end
	end
	for x = -230, 60, 21 do
		for side = -1, 1, 2 do
			tree(x + random:NextNumber(-5, 5), side * random:NextNumber(74, 84))
			if random:NextNumber() < 0.5 then
				tree(x + random:NextNumber(-3, 3), side * 24)
			end
		end
	end
	for x = 262, 370, 24 do
		tree(x, 24)
		tree(-x, 24)
		tree(x, -24)
	end
	for z = -180, -70, 14 do
		tree(-238, z)
		tree(120, z)
	end
	for _ = 1, 26 do
		tree(random:NextNumber(-230, 340), (if random:NextNumber() < 0.5 then -1 else 1) * random:NextNumber(100, 185))
	end
	for _, field in Country.Fields do
		local wide = 3
		for x = field.From.X + wide, field.To.X - wide, wide do
			local row = {}
			for z = field.From.Z + wide, field.To.Z - wide, wide do
				table.insert(row, Vector3.new(x, -0.45, z))
			end
			MaskService:PaintStroke(plate, row, wide, 1, field.Crop, { Hardness = 1 })
		end
	end

	woods = { grow("Town trees", TREES, "Oak", 260, 0, 1300), grow("Woods", "", "Oak, Beech, Hazel", 260, 0, 1600) }
	clearWoods()
	meadow = grow("Meadow", "", "Meadow Grass, Poppy", 90, 90, 0)
	crops = { grow("Wheat", "Wheat", "Storm Wheat", 170, 170, 0), grow("Corn", "Corn", "Storm Corn", 220, 220, 0) }
	for x = -1000, 1000, 8 do
		VegetationService:Clear(Vector3.new(x, 0, 0), 14, meadow)
	end
	for _, spot in Town.Bare do
		VegetationService:Clear(spot.At, spot.Radius, meadow)
	end
	for _, field in Country.Fields do
		for x = field.From.X + 8, field.To.X, 16 do
			for z = field.From.Z + 8, field.To.Z, 16 do
				VegetationService:Clear(Vector3.new(x, 0, z), 11.5, meadow)
			end
		end
	end

	local store = Instance.new("Folder")
	store.Name = "UprootedTrees"
	store.Parent = game:GetService("ReplicatedStorage")
	for _, species in { "Oak", "Beech" } do
		local model = VegetationService:CreatePlant(species, { Seed = 3, Age = 0.95, Collide = true })
		model.Parent = store
		uprooted[species] = model
	end
end

-- Pulls trees out where the wind is strong enough, for the wreck to carry.
--
-- @param foot Where the tornado stands, or nil for no tornado.
-- @param core How wide its strongest wind is.
function Grove.Step(delta: number, foot: Vector3?, core: number, windAt: (at: Vector3) -> Vector3)
	clock += delta
	if foot == nil or clock < LOOK then
		return
	end
	clock = 0
	-- One spot in its ring at a time, so trees go one after the other all round it.
	local turn = math.random() * 2 * math.pi
	local out = foot + Vector3.new(math.cos(turn), 0, math.sin(turn)) * core * (0.5 + math.random())
	local at = Vector3.new(out.X, Country.Height(out.X, out.Z), out.Z)
	if windAt(at + Vector3.new(0, 8, 0)).Magnitude < PULLS then
		return
	end
	local pulled = VegetationService:Harvest(at, 22, woods[1], { Ground = false, MaxPlants = EACH_LOOK })
	for _, plant in VegetationService:Harvest(at, 22, woods[2], { Ground = false, MaxPlants = EACH_LOOK }) do
		table.insert(pulled, plant)
	end
	for _, plant in pulled do
		local like = uprooted[plant.Species]
		if like == nil then
			continue
		end
		if #thrown >= MOST then
			local oldest = table.remove(thrown, 1) :: Model
			oldest:Destroy()
		end
		local model = like:Clone()
		local body: BasePart? = nil
		local parts: { BasePart } = {}
		for _, part in model:GetDescendants() do
			if part:IsA("BasePart") then
				table.insert(parts, part)
				if part.Name == "Trunk" then
					body = part
				end
			end
		end
		if body == nil then
			continue
		end
		model:PivotTo(CFrame.new(plant.Position))
		for _, part in parts do
			if part ~= body then
				part.CanCollide = false
				part.CustomPhysicalProperties = true
				part.Density = 0.001
				local weld = Instance.new("WeldConstraint")
				weld.Part0, weld.Part1 = body, part
				weld.Parent = part
			end
		end
		body.CustomPhysicalProperties = true
		body.Density = 0.12
		model.Parent = workspace
		for _, part in parts do
			part.Anchored = false
		end
		table.insert(thrown, model)
		Grove.Pulled += 1
		Wreck.Throw(body, parts, CARRIES, PULLS)
	end
end

-- Snow lies over grass and crops, and the trees stand bare in it.
function Grove.Winter(lies: boolean)
	meadow.Enabled = not lies
	for _, layer in crops do
		layer.Enabled = not lies
	end
	for _, layer in woods do
		layer.Season = if lies then 0.75 else 0.25
	end
end

-- Puts back every tree the storm took.
function Grove.Restore()
	for _, model in thrown do
		model:Destroy()
	end
	table.clear(thrown)
	Grove.Pulled = 0
	for _, layer in woods do
		VegetationService:Restore(layer)
	end
	-- That took back the clearings which were there from the start, too.
	clearWoods()
end

return Grove
