--!strict
-- What stands and flows round an ear. A look takes several short turns, one at a time, so no frame pays for all of it:
-- trees, the ground cover, water near, water far, the roof, how high one stands.
local VegetationService = game:GetService("VegetationService")
local WorldStreamingService = game:GetService("WorldStreamingService")

local Choose = require("./Choose")

local Senses = {}

export type Crown = { Position: Vector3, Height: number }
export type Water = {
	-- "sea", "lake" or "creek".
	Kind: string,
	Position: Vector3,
	Depth: number,
	Speed: number,
	Rapids: number,
	Velocity: Vector3,
	-- Metres from crest to trough, for the sea.
	Waves: number,
	-- Seconds between its breakers.
	Period: number,
}

export type Sensed = {
	Broadleaf: number,
	Needle: number,
	Shrub: number,
	Grass: number,
	Exposed: number,
	Roof: number,
	Temperature: number,
	-- Tops of the trees near by, for birds to sit in.
	Crowns: { Crown },
	Flower: Vector3?,
	Sea: Water?,
	Lake: Water?,
	Creek: Water?,
	Fall: Vector3?,
	FallHeight: number,
}

-- Metres of the rings water is looked for on, and how many ways each looks.
local RINGS = { 2.5, 7, 16, 34, 70, 140, 280, 560, 1000 }
local WAYS = 10
-- A drop this steep over this many metres is a fall.
local FALL_STEP = 4
local FALL_DROP = 1.6
local BESIDE = { 0, 1.2, -1.2, 2.4, -2.4, 3.6, -3.6 }

local world = workspace
local now: Sensed
local seen: { [number]: { Water } } = {}
local rules: { Choose.Rule } = {}
local forms: { [string]: { Form: string, Needle: boolean } } = {}
local layer: VegetationLayer? = nil
local turn = 0
-- Where the world's zero of the start lies now.
local zero = Vector3.zero
-- What roads and yards cover, from that zero, and those still to be read.
local ways: Choose.Ways = {}
local unread: { Instance } = {}
local waysOld = true
local trace: { At: Vector3, Down: boolean, Steps: number }? = nil

local function fresh(): Sensed
	return {
		Broadleaf = 0,
		Needle = 0,
		Shrub = 0,
		Grass = 0,
		Exposed = 0,
		Roof = 0,
		Temperature = 15,
		Crowns = {},
		Flower = nil,
		Sea = nil,
		Lake = nil,
		Creek = nil,
		Fall = nil,
		FallHeight = 0,
	}
end
now = fresh()

function Senses.Reset(of: VegetationLayer?)
	layer = of
	now = fresh()
	seen, forms, turn, trace, zero = {}, {}, 0, nil, Vector3.zero
	waysOld = true
end

function Senses.Now(): Sensed
	return now
end

-- The layer that was named, or the first there is, as one may be planted after the start.
function Senses.Layer(): VegetationLayer?
	if layer == nil or layer.Parent == nil then
		layer = world:FindFirstChildWhichIsA("VegetationLayer", true) :: VegetationLayer?
	end
	return layer
end

-- What kind of plant a species is, asked once for each.
function Senses.Form(species: string): { Form: string, Needle: boolean }
	local known = forms[species]
	if known == nil then
		local recipe = VegetationService:GetRecipe(species)
		known = { Form = tostring(recipe.Form), Needle = recipe.Leaf == "Needle" }
		forms[species] = known
	end
	return known
end

local function trees(ear: Vector3)
	local broad, needle, shrub = 0, 0, 0
	local crowns: { Crown } = {}
	if Senses.Layer() ~= nil then
		for _, plant in VegetationService:GetPlantsNear(ear, 48, layer, { Ground = false, MaxPlants = 90, Standing = true }) do
			-- A crown shades the ear by how much of its sky it fills.
			local form = Senses.Form(plant.Species)
			local fills = (plant.Height / (plant.Distance + 9)) ^ 2
			if form.Form == "Shrub" or plant.Height < 3 then
				shrub += fills
			elseif form.Form == "Tree" or form.Form == "Palm" then
				if form.Needle then
					needle += fills
				else
					broad += fills
				end
				table.insert(crowns, { Position = plant.Position + plant.Up * (plant.Height * 0.72), Height = plant.Height })
			end
		end
	end
	-- Ten trees round a clearing do not make a wood, thirty close ones do.
	local all = broad + needle + 0.4 * shrub
	local closed = 1 - math.exp(-all / 3.2)
	now.Broadleaf = if all > 0 then closed * (broad + 0.4 * shrub) / all else 0
	now.Needle = if all > 0 then closed * needle / all else 0
	now.Shrub = 1 - math.exp(-shrub)
	now.Crowns = crowns
end

local function cover(ear: Vector3)
	local on = Senses.Layer()
	if on == nil then
		now.Grass, now.Flower = 0, nil
		return
	end
	local feet = ear - Vector3.new(0, 1.7, 0)
	local climate = VegetationService:SampleClimate(on, feet)
	now.Temperature = climate.Temperature
	local blades = 0
	local flower: Vector3? = nil
	for _, plant in VegetationService:GetPlantsNear(feet, 2.6, on, { Ground = true, MaxPlants = 40, Standing = true }) do
		local form = Senses.Form(plant.Species).Form
		if form == "Grass" and plant.Height > 0.08 then
			blades += 1
		elseif form == "Flower" and flower == nil and plant.Distance > 0.6 then
			blades += 0.5
			flower = plant.Position + plant.Up * plant.Height
		end
	end
	now.Grass = math.clamp(blades / 14, 0, 1)
	now.Flower = flower
end

local function kindOf(sample: WaterSample): string
	local body = sample.Body :: WaterBody
	if body.Shape == Enum.WaterShape.Ocean then
		return "sea"
	end
	return if sample.Velocity.Magnitude > 0.18 or sample.Rapids > 0.1 then "creek" else "lake"
end

-- Metres from trough to crest. A `WindSea` has them from its wind and not from `WaveHeight`, as the engine works it
-- out for a shore: they grow with the way the wind blows, up to a sea that is fully grown.
local function waveHeight(body: WaterBody): number
	if body.WaveModel == Enum.WaterWaveModel.Calm then
		return 0
	elseif body.WaveModel == Enum.WaterWaveModel.WindSea then
		local wind = body.WindSpeed
		return math.min(0.0016 * wind * math.sqrt(body.Fetch * 1000 / 9.81), 0.24 * wind * wind / 9.81)
	end
	return body.WaveHeight
end

local function describe(sample: WaterSample, at: Vector3): Water
	local body = sample.Body :: WaterBody
	local length = math.max(body.WaveLength, 1)
	return {
		Kind = kindOf(sample),
		Position = Vector3.new(at.X, sample.RestHeight, at.Z),
		Depth = sample.Depth,
		Speed = sample.Velocity.Magnitude,
		Rapids = sample.Rapids,
		Velocity = sample.Velocity,
		Waves = waveHeight(body),
		-- Deep water: a wave of 75 metres comes every seven seconds.
		Period = math.clamp(math.sqrt(2 * math.pi * length / 9.81), 3, 14),
	}
end

-- The water of any body over which `at` lies, asked from well above, so that a slope between hides none.
local function waterAt(at: Vector3, high: number): WaterSample?
	local over = Vector3.new(at.X, at.Y + high, at.Z)
	local sample = world:GetWaterAt(over)
	if sample == nil or (sample.Body :: WaterBody).Shape ~= Enum.WaterShape.Ocean then
		return sample
	end
	-- An ocean lies under the hills as well, and only the ground says where it is not seen.
	local ground = world.Terrain
	if ground.Enabled then
		return if (ground:GetDistance(Vector3.new(at.X, sample.RestHeight, at.Z)) or 0) > 0 then sample else nil
	end
	local down = over.Y - sample.RestHeight
	return if down > 0 and world:Raycast(over, Vector3.new(0, -down, 0)) ~= nil then nil else sample
end

local function nearer(found: Water?, best: Water?, ear: Vector3): boolean
	return found ~= nil and (best == nil or (found.Position - ear).Magnitude < (best.Position - ear).Magnitude)
end

local function gather(ear: Vector3)
	local best: { [string]: Water } = {}
	for _, ring in seen do
		for _, water in ring do
			if nearer(water, best[water.Kind], ear) then
				best[water.Kind] = water
			end
		end
	end
	-- Between the ear and the first water found lies the shore: halve the way to it four times.
	for kind, water in best do
		local wet, dry = water.Position, Vector3.new(ear.X, water.Position.Y, ear.Z)
		local over = waterAt(dry, math.max(ear.Y - dry.Y, 0) + 1)
		if over ~= nil and kindOf(over) == kind then
			best[kind] = describe(over, dry)
		else
			for _ = 1, 4 do
				local middle = (wet + dry) / 2
				local sample = waterAt(middle, 30)
				if sample ~= nil and kindOf(sample) == kind then
					wet = middle
					best[kind] = describe(sample, middle)
				else
					dry = middle
				end
			end
		end
	end
	now.Sea, now.Lake, now.Creek = best.sea, best.lake, best.creek
end

local function ring(ear: Vector3, index: number)
	local reach = RINGS[index]
	local found: { Water } = {}
	for way = 1, WAYS do
		local angle = (way + index * 0.37) / WAYS * 2 * math.pi
		local at = ear + Vector3.new(math.cos(angle) * reach, 0, math.sin(angle) * reach)
		local sample = waterAt(at, 30 + reach)
		if sample ~= nil and sample.Depth > 0.02 then
			table.insert(found, describe(sample, at))
		end
	end
	seen[index] = found
end

-- Walks a creek a step at a time, down from its nearest place and then up, and remembers where it falls.
local function follow(ear: Vector3)
	if now.Fall ~= nil and (now.Fall - ear).Magnitude > 260 then
		now.Fall = nil
	end
	local creek = now.Creek
	if trace == nil then
		if creek == nil or (creek.Position - ear).Magnitude > 160 then
			return
		end
		trace = { At = creek.Position, Down = turn % 2 == 0, Steps = 0 }
	end
	local walk = trace :: { At: Vector3, Down: boolean, Steps: number }
	for _ = 1, 8 do
		local here = waterAt(walk.At, 12)
		if here == nil or here.Velocity.Magnitude < 0.05 or walk.Steps > 40 then
			trace = nil
			return
		end
		local along = Vector3.new(here.Velocity.X, 0, here.Velocity.Z)
		if along.Magnitude < 0.01 then
			trace = nil
			return
		end
		local ahead = walk.At + along.Unit * (if walk.Down then FALL_STEP else -FALL_STEP)
		local side = Vector3.new(-along.Z, 0, along.X).Unit
		local to, there = ahead, nil :: WaterSample?
		-- A narrow creek bends away from a straight step, so it is felt for on both sides.
		for _, off in BESIDE do
			to = ahead + side * off
			there = waterAt(to, 12)
			if there ~= nil then
				break
			end
		end
		if there == nil or (there.Body :: WaterBody).Shape == Enum.WaterShape.Ocean then
			trace = nil
			return
		end
		local drop = math.abs(there.RestHeight - here.RestHeight)
		local foot = if there.RestHeight < here.RestHeight then to else walk.At
		if drop > FALL_DROP then
			local place = Vector3.new(foot.X, math.min(there.RestHeight, here.RestHeight) + 0.3, foot.Z)
			local old = now.Fall
			if old == nil or (place - ear).Magnitude < (old - ear).Magnitude + 1 then
				now.Fall, now.FallHeight = place, drop
			end
		end
		walk.At = Vector3.new(to.X, there.RestHeight, to.Z)
		walk.Steps += 1
	end
end

local ROOF = { Vector3.new(0, 25, 0), Vector3.new(9, 22, 0), Vector3.new(-9, 22, 0), Vector3.new(0, 22, 9), Vector3.new(0, 22, -9) }

-- A roof is something solid over the ear that is no tree: rays up and aslant, the share that hits.
local function roof(ear: Vector3, params: RaycastParams)
	local covered = 0
	for _, way in ROOF do
		local hit = world:Raycast(ear, way, params)
		if hit ~= nil and hit.Instance.Name ~= "VegetationTrunk" and not hit.Instance:IsA("VegetationTrunk") then
			covered += 1
		end
	end
	now.Roof = math.clamp((covered - 1) / 3, 0, 1)
end

-- How far the ear stands over the land sixty metres off.
local function height(ear: Vector3)
	local ground = world.Terrain
	if not ground.Enabled or not ground.Smooth then
		now.Exposed = 0
		return
	end
	local sum, count = 0, 0
	for way = 0, 3 do
		local angle = way * math.pi / 2 + 0.6
		local over = ear + Vector3.new(math.cos(angle) * 60, 120, math.sin(angle) * 60)
		local hit = ground:FindGround(over, Vector3.new(0, -400, 0))
		if hit ~= nil then
			sum += hit.Y
			count += 1
		end
	end
	now.Exposed = if count > 0 then math.clamp((ear.Y - 1.7 - sum / count) / 16, 0, 1) else 0
end

-- Reads one road or yard more, so that a town of them costs no frame anything one sees.
local function survey()
	local ground = world.Terrain
	if waysOld then
		waysOld = false
		ways, unread = {}, {}
		for _, child in ground:GetChildren() do
			if (child:IsA("TerrainRoad") or child:IsA("TerrainPad")) and (child :: any).Layer >= 0 then
				table.insert(unread, child)
			end
		end
	end
	local way = table.remove(unread) :: any
	if way == nil or way.Parent ~= ground then
		return
	end
	local name = nil :: string?
	for _, rule in rules do
		if rule.Index == way.Layer then
			name = rule.Material
		end
	end
	if name == nil then
		return
	end
	if way:IsA("TerrainPad") then
		local middle = WorldStreamingService:FromAbsolute({ X = way.Position.X, Y = 0, Z = way.Position.Z }) - zero
		local frame = CFrame.new(middle) * CFrame.Angles(0, math.rad(way.Turn), 0)
		local wide, deep = way.Size.X, way.Size.Y
		local across, along = math.max(math.ceil(wide / 3), 1), math.max(math.ceil(deep / 3), 1)
		for x = 1, across do
			for z = 1, along do
				local at = frame:PointToWorldSpace(Vector3.new(((x - 0.5) / across - 0.5) * wide, 0, ((z - 0.5) / along - 0.5) * deep))
				Choose.Cover(ways, at.X, at.Z, 2.1, name)
			end
		end
		return
	end
	local half = math.clamp(way.Width / 2, 0.4, 7)
	local last: Vector3? = nil
	local path = way:GetPath() :: { Vector3 }
	for _, point in path do
		local at = point - zero
		-- A bridge goes over the gaps, and has a floor of its own.
		local from = if last ~= nil and (at - last).Magnitude < 6 then last else at
		local parts = math.max(math.ceil((at - from).Magnitude / half), 1)
		for part = 1, parts do
			local spot = from:Lerp(at, part / parts)
			Choose.Cover(ways, spot.X, spot.Z, half * 1.12, name)
		end
		last = at
	end
	-- The ground makes a new road in the step after, so an empty one is asked again.
	if #path == 0 then
		table.insert(unread, 1, way)
	end
end

local TURNS = 6 + #RINGS

-- Takes the next turn of the look. All turns make one look.
function Senses.Look(ear: Vector3, params: RaycastParams)
	turn += 1
	survey()
	local step = turn % TURNS
	if step == 0 then
		trees(ear)
	elseif step == 3 then
		cover(ear)
	elseif step == 6 then
		roof(ear, params)
	elseif step == 9 then
		height(ear)
	elseif step == 12 then
		gather(ear)
	elseif step == 14 then
		follow(ear)
	else
		-- What is left are the rings of water, the near ones in turn with the far.
		local index = if step < 3 then step elseif step < 6 then step - 1 elseif step < 9 then step - 2 elseif step < 12 then step - 3 else 9
		ring(ear, index)
	end
end

-- Looks all round at once, before the first sound or after a jump to somewhere else.
function Senses.LookNow(ear: Vector3, params: RaycastParams)
	seen, trace = {}, nil
	now.Fall = nil
	for _ = 1, TURNS do
		Senses.Look(ear, params)
	end
	gather(ear)
	-- A hundred metres of the creek each way.
	for _ = 1, 8 do
		turn += 1
		follow(ear)
	end
end

function Senses.Shift(delta: Vector3)
	zero += delta
	for _, each in seen do
		for _, water in each do
			water.Position += delta
		end
	end
	for _, crown in now.Crowns do
		crown.Position += delta
	end
	for _, water in { now.Sea, now.Lake, now.Creek } :: { Water? } do
		if water then
			water.Position += delta
		end
	end
	if now.Fall then
		now.Fall += delta
	end
	if now.Flower then
		now.Flower += delta
	end
	if trace then
		trace.At += delta
	end
end

-- --- the ground under a foot --------------------------------------------------

-- Reads the layers of the smooth ground and its roads again. They seldom change.
function Senses.ReadLayers()
	waysOld = true
	rules = {}
	for _, child in world.Terrain:GetChildren() do
		-- No script is told where the patches of a layer lie, nor which ground is under trees. So one that covers half
		-- or less of its ground has no say.
		if child:IsA("TerrainLayer") and (child :: TerrainLayer).Cover > 0.5 and (child :: TerrainLayer).UnderTrees <= 0 then
			local each = child :: TerrainLayer
			table.insert(rules, {
				Index = each.Index,
				Material = `{each.MaterialId} {each.Name}`,
				MinimumSlope = each.MinimumSlope,
				MaximumSlope = each.MaximumSlope,
				MinimumHeight = each.MinimumHeight,
				MaximumHeight = each.MaximumHeight,
				NearWater = each.NearWater,
				From = each.From,
			})
		end
	end
end

-- Which step this ground gives, or nil when it does not say.
function Senses.Ground(hit: RaycastResult): string?
	-- An unseen floor under the boards one sees names itself.
	local named = hit.Instance:GetAttribute("Step")
	local kind = if type(named) == "string" then Choose.Material(named) else nil
	if kind ~= nil then
		return kind
	end
	kind = Choose.Material(hit.Material)
	if kind ~= nil then
		return kind
	end
	local material = hit.Instance:FindFirstChildWhichIsA("Material") :: Material?
	if material ~= nil then
		kind = Choose.Material(`{material.MaterialId} {material.Name}`)
		if kind ~= nil then
			return kind
		end
	end
	if world.Terrain.Enabled and (hit.Instance:IsDescendantOf(world.Terrain) or hit.Instance == world.Terrain) then
		local way = Choose.Covered(ways, hit.Position.X - zero.X, hit.Position.Z - zero.Z)
		if way ~= nil then
			return Choose.Material(way)
		end
		local slope = math.deg(math.acos(math.clamp(hit.Normal.Y, -1, 1)))
		-- The banks a layer keeps to are those of creeks and lakes, not the beach.
		local bank = math.huge
		for _, water in { now.Creek, now.Lake } :: { Water? } do
			if water then
				local way = water.Position - hit.Position
				bank = math.min(bank, Vector3.new(way.X, 0, way.Z).Magnitude)
			end
		end
		local name = Choose.Layer(rules, slope, hit.Position.Y - zero.Y, bank)
		return if name ~= nil then Choose.Material(name) else nil
	end
	kind = Choose.Material(hit.Instance.Name)
	if kind ~= nil then
		return kind
	end
	-- Something built that says nothing: unseen floors are mostly those of wooden houses.
	return if hit.Instance:IsA("BasePart") and (hit.Instance :: BasePart).Transparency >= 1 then "boards" else "rock"
end

return Senses
