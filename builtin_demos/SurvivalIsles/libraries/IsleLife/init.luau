--!strict
-- The rules of staying alive, on the server: what a person carries, what is found in houses, how a tree is felled, what
-- a fire is good for, and how hunger, thirst and cold come on.
--
-- What somebody has is an attribute of their `Player`, so their own machine shows it without asking: `Health`, `Food`,
-- `Water`, `Warmth` from 0 to 100, and a number of each thing in `THINGS`.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local VegetationService = game:GetService("VegetationService")

local WildScout = require((script.Parent :: any).WildScout)

local IsleLife = {}

IsleLife.THINGS = { "Axe", "Wood", "Tin", "Berries", "Bottle", "Matches", "Rope", "Cloth" }

-- Metres that a hand reaches.
local REACH = 3.2
-- Points that go in a minute. Nobody starves on the first walk.
local HUNGER, THIRST, CHILL = 2.2, 3.4, 9
-- What a meal gives.
local MEALS = { Tin = 34, Berries = 7 }
local DRINK = 45
local FIRE_WOOD = 3
local FIRE_BURNS = 240

-- What each place may hold: a thing, how likely it is, and the least and most of it.
type Find = { any }
local FINDS: { [string]: { Find } } = {
	crate = { { "Tin", 0.6, 1, 2 }, { "Rope", 0.4, 1, 1 }, { "Bottle", 0.4, 1, 1 } },
	chest = { { "Axe", 0.5, 1, 1 }, { "Matches", 0.6, 2, 5 }, { "Cloth", 0.7, 1, 3 }, { "Tin", 0.4, 1, 2 } },
	barrel = { { "Bottle", 0.6, 1, 2 }, { "Rope", 0.3, 1, 1 } },
	drum = { { "Wood", 0.3, 1, 1 }, { "Bottle", 0.2, 1, 1 } },
	sacks = { { "Tin", 0.5, 1, 1 }, { "Cloth", 0.8, 1, 2 } },
	woodpile = { { "Wood", 1, 2, 5 } },
	axe = { { "Axe", 1, 1, 1 }, { "Wood", 0.6, 1, 2 } },
	table = { { "Tin", 0.4, 1, 1 }, { "Matches", 0.4, 1, 3 }, { "Bottle", 0.4, 1, 1 } },
	workbench = { { "Axe", 0.6, 1, 1 }, { "Rope", 0.5, 1, 1 }, { "Matches", 0.3, 1, 3 } },
	bed = { { "Cloth", 0.9, 1, 2 } },
	shelf = { { "Tin", 0.7, 1, 2 }, { "Matches", 0.4, 1, 3 }, { "Bottle", 0.3, 1, 1 } },
	cupboard = { { "Tin", 0.8, 1, 3 }, { "Bottle", 0.5, 1, 2 } },
	stove = { { "Matches", 0.7, 2, 6 }, { "Wood", 0.5, 1, 2 } },
	boat = { { "Rope", 0.8, 1, 2 }, { "Bottle", 0.4, 1, 1 } },
	pots = { { "Rope", 0.6, 1, 1 }, { "Tin", 0.2, 1, 1 } },
}
local USUAL: { Find } = { { "Matches", 0.4, 1, 2 }, { "Cloth", 0.4, 1, 1 }, { "Tin", 0.3, 1, 1 } }

local wood: VegetationLayer
local houses: Instance
local news: RemoteEvent
-- Where everybody is, as their machines say.
local places: { [Player]: Vector3 } = {}
-- Blows a trunk has had, and bushes without berries, by the square metre they stand on.
local blows: { [string]: number } = {}
local bare: { [string]: number } = {}
local fires: { { Position: Vector3, Until: number, Model: Instance } } = {}
local clock = 0

local function has(player: Player, thing: string): number
	return (player:GetAttribute(thing) :: number?) or 0
end
local function give(player: Player, thing: string, count: number)
	player:SetAttribute(thing, math.max(has(player, thing) + count, 0))
end
local function add(player: Player, need: string, count: number)
	player:SetAttribute(need, math.clamp(has(player, need) + count, 0, 100))
end
local function tell(player: Player, text: string, sound: string?, at: Vector3?)
	news:FireClient(player, "Say", text, sound, at)
end
local function keyOf(at: Vector3): string
	local place = at - WildScout.Zero()
	return `{math.round(place.X)},{math.round(place.Z)}`
end

local function start(player: Player)
	for _, thing in IsleLife.THINGS do
		player:SetAttribute(thing, 0)
	end
	player:SetAttribute("Matches", 3)
	player:SetAttribute("Bottle", 1)
	for need, value in { Health = 100, Food = 78, Water = 72, Warmth = 90 } :: { [string]: number } do
		player:SetAttribute(need, value)
	end
end

-- --- things to take ----------------------------------------------------------

-- The mark of the kit nearest to a point, and the building it is in.
local function markAt(at: Vector3): (Attachment?, Model?)
	local found, house, soonest = nil :: Attachment?, nil :: Model?, 0.6
	for _, model in houses:GetChildren() do
		local anchor = model:FindFirstChild("Anchor") :: BasePart?
		if anchor ~= nil and (anchor.Position - at).Magnitude < 40 then
			for _, child in anchor:GetChildren() do
				if child:GetAttribute("Loot") ~= nil then
					local mark = child :: Attachment
					local far = (mark.WorldPosition - at).Magnitude
					if far < soonest then
						found, house, soonest = mark, model :: Model, far
					end
				end
			end
		end
	end
	return found, house
end

local function search(player: Player, at: Vector3)
	local mark, house = markAt(at)
	if mark == nil or house == nil then
		return
	end
	local kind = mark:GetAttribute("Loot") :: string
	if mark:GetAttribute("Searched") == true then
		return tell(player, "Nothing left")
	end
	mark:SetAttribute("Searched", true)
	-- The same place of the same island holds the same things for everybody.
	local spot = mark.Position
	local random = Random.new((house:GetAttribute("Seed") :: number? or 1) * 31 + math.round(spot.X * 10) * 7 + math.round(spot.Z * 10) * 13)
	local got = {}
	for _, find in FINDS[kind] or USUAL do
		if random:NextNumber() < find[2] then
			-- One axe is enough.
			local count = if find[1] == "Axe" and has(player, "Axe") > 0 then 0 else random:NextInteger(find[3], find[4])
			if count > 0 then
				give(player, find[1], count)
				table.insert(got, if count > 1 then `{count} {find[1]}` else find[1])
			end
		end
	end
	tell(player, if #got > 0 then `Found {table.concat(got, ", ")}` else "Empty", if #got > 0 then "rope" else "door", mark.WorldPosition)
end

local function pick(player: Player, at: Vector3)
	for _, plant in VegetationService:GetPlantsNear(at, 1.6, wood, { Ground = false }) do
		if plant.Species == "Wayfaring Bush" then
			local key = keyOf(plant.Position)
			if (bare[key] or 0) > clock then
				return tell(player, "No berries left on it")
			end
			bare[key] = clock + 600
			local count = 2 + #key % 3
			give(player, "Berries", count)
			return tell(player, `Picked {count} Berries`, "berries", plant.Position)
		end
	end
end

-- --- trees -------------------------------------------------------------------

-- A trunk that goes over: slowly at first, as a real one does, then it lies for a while.
local function fall(player: Player, plant: any, from: Vector3)
	local seed = 1 + math.round(math.abs(plant.Position.X * 3 + plant.Position.Z * 5)) % 40
	local tree = VegetationService:CreatePlant(plant.Species, { Seed = seed, Season = wood.Season, Collide = false })
	-- The one in the wood was grown from another seed, so this one is brought to its height.
	local parts, tall = {} :: { BasePart }, 0.1
	for _, child in tree:GetDescendants() do
		if child:IsA("BasePart") then
			local part = child :: BasePart
			table.insert(parts, part)
			tall = math.max(tall, part.Position.Y + part.Size.Y / 2)
		end
	end
	local scale = math.clamp(plant.Height / tall, 0.3, 3)
	for _, part in parts do
		part.Size *= scale
		part.CFrame = part.CFrame.Rotation + part.Position * scale
	end
	local foot = plant.Position - WildScout.Zero()
	local away = (plant.Position - from) * Vector3.new(1, 0, 1)
	away = if away.Magnitude > 0.05 then away.Unit else Vector3.xAxis
	local axis = Vector3.yAxis:Cross(away)
	local angle, speed = 0.03, 0
	-- Down to the slope it falls on.
	local reach = plant.Height * 0.7
	local low = workspace.Terrain:FindGround(plant.Position + away * reach + Vector3.new(0, 60, 0), Vector3.new(0, -200, 0))
	local rest = math.pi / 2 - (if low ~= nil then math.atan2(low.Y - plant.Position.Y, reach) else 0) - 0.05
	local function stand()
		tree:PivotTo(CFrame.fromAxisAngle(axis, angle) + WildScout.Zero() + foot)
	end
	stand()
	tree.Parent = workspace
	local logs = math.clamp(math.round(plant.Height / 3), 1, 8)
	local landed = false
	local falling: RBXScriptConnection
	falling = RunService.Heartbeat:Connect(function(passed: number)
		passed = math.min(passed, 0.05)
		-- A rod that turns about its foot, with a crown that the air holds back.
		speed += (1.5 * 9.81 / plant.Height * math.sin(angle) - 0.5 * speed * speed) * passed
		angle += speed * passed
		if angle >= rest then
			angle = rest
			if not landed then
				landed = true
				-- What stood where it comes down lies under it.
				for metres = 1, plant.Height, 1.5 do
					local along = WildScout.Zero() + foot + away * metres
					local ground = workspace.Terrain:FindGround(along + Vector3.new(0, 20, 0), Vector3.new(0, -60, 0))
					if ground ~= nil then
						VegetationService:Trample(ground, math.max(0.18 * plant.Height * metres / plant.Height, 0.6), 1)
					end
				end
			end
			speed *= -0.16
			if math.abs(speed) < 0.06 then
				falling:Disconnect()
				give(player, "Wood", logs)
				tell(player, `Cut {logs} Wood`)
				task.delay(40, function()
					tree:Destroy()
				end)
			end
		end
		stand()
	end)
end

local function swing(player: Player, origin: Vector3, way: Vector3)
	if has(player, "Axe") < 1 then
		return
	end
	-- Trunks are solid near whoever looks, and a server may have nobody who does: there the axe lands where it would.
	local hit = workspace:Raycast(origin, way.Unit * REACH)
	local at = if hit ~= nil then hit.Position else origin + way.Unit * 1.4
	local plants = VegetationService:GetPlantsNear(at, 1.4, wood, { Ground = false, MaxPlants = 1 })
	local plant = plants[1]
	if plant == nil or plant.Height < 2.5 then
		return
	end
	local key = keyOf(plant.Position)
	blows[key] = (blows[key] or 0) + 1
	news:FireAllClients("Chop", at, if hit ~= nil then hit.Normal else -way.Unit)
	if blows[key] >= math.clamp(math.ceil(plant.Height / 3), 2, 7) then
		blows[key] = nil
		local felled = VegetationService:Harvest(plant.Position, 0.5, wood, { Ground = false, MaxPlants = 1 })[1]
		if felled ~= nil then
			news:FireAllClients("Fell", felled.Position, felled.Height)
			fall(player, felled, origin)
		end
	end
end

-- --- fire --------------------------------------------------------------------

local function burn(player: Player, at: Vector3)
	if has(player, "Wood") < FIRE_WOOD or has(player, "Matches") < 1 then
		return tell(player, `A fire takes {FIRE_WOOD} Wood and Matches`)
	end
	local found = workspace:Raycast(at + Vector3.new(0, 1, 0), Vector3.new(0, -3, 0))
	local floor = if found ~= nil then found.Position else workspace.Terrain:FindGround(at + Vector3.new(0, 1, 0), Vector3.new(0, -3, 0))
	if floor == nil then
		return
	end
	give(player, "Wood", -FIRE_WOOD)
	give(player, "Matches", -1)
	local model = Instance.new("Model")
	model.Name = "Campfire"
	for index = 0, 4 do
		local log = Instance.new("Part")
		log.Shape = Enum.PartType.Cylinder
		log.Size = Vector3.new(0.62, 0.1, 0.1)
		log.Color = Color3.fromRGB(46, 34, 26)
		log.Material = Enum.Material.Wood
		log.Anchored, log.CanCollide = true, false
		log.CFrame = CFrame.new(floor) * CFrame.Angles(0, index / 5 * 2 * math.pi, 0) * CFrame.new(0.16, 0.2, 0) * CFrame.Angles(0, 0, math.rad(-38))
		log.Parent = model
	end
	model.Parent = workspace
	table.insert(fires, { Position = floor - WildScout.Zero(), Until = clock + FIRE_BURNS, Model = model })
	news:FireAllClients("Fire", floor, FIRE_BURNS)
	tell(player, "The fire keeps you warm")
end

-- --- wishes ------------------------------------------------------------------

function IsleLife.Here(player: Player, position: Vector3)
	places[player] = position
end

-- What a person does. Whatever comes from their machine is looked at before it counts.
function IsleLife.Wish(player: Player, key: string, value: any)
	local here = places[player]
	if here == nil then
		return
	end
	local near = typeof(value) == "Vector3" and value == value and (value - here).Magnitude < REACH + 2
	if key == "Search" and near then
		search(player, value)
	elseif key == "Pick" and near then
		pick(player, value)
	elseif key == "Fill" and near then
		local water = workspace:GetWaterAt(value)
		-- The sea is at height nought and nothing to drink.
		if water ~= nil and water.Height - WildScout.Zero().Y > 0.5 then
			add(player, "Water", DRINK)
			tell(player, "Fresh water", "wade", value)
		end
	elseif key == "Swing" and type(value) == "table" and typeof(value[1]) == "Vector3" and typeof(value[2]) == "Vector3" then
		if (value[1] - here).Magnitude < REACH and value[2].Magnitude > 0.5 and value[2] == value[2] then
			swing(player, value[1], value[2])
		end
	elseif key == "Fire" and near then
		burn(player, value)
	elseif key == "Eat" then
		for _, meal in { "Berries", "Tin" } do
			if has(player, meal) > 0 then
				give(player, meal, -1)
				add(player, "Food", MEALS[meal])
				return tell(player, if meal == "Tin" then "Ate a tin of fish" else "Ate some berries")
			end
		end
		tell(player, "Nothing to eat")
	elseif key == "Drink" then
		if has(player, "Bottle") > 0 then
			give(player, "Bottle", -1)
			add(player, "Water", DRINK)
			tell(player, "Drank a bottle")
		else
			tell(player, "Nothing to drink")
		end
	end
end

function IsleLife.Start(options: { Layer: VegetationLayer, Houses: Instance })
	wood, houses = options.Layer, options.Houses
	news = Instance.new("RemoteEvent")
	news.Name = "IsleNews"
	news.Parent = ReplicatedStorage
	local Players = game:GetService("Players")
	for _, player in Players:GetPlayers() do
		start(player :: Player)
	end
	Players.PlayerAdded:Connect(function(player)
		start(player :: Player)
	end)
	Players.PlayerRemoving:Connect(function(player)
		places[player :: Player] = nil
	end)

	local waited = 0
	RunService.Heartbeat:Connect(function(passed: number)
		clock += passed
		waited += passed
		if waited < 1 then
			return
		end
		local minutes = waited / 60
		waited = 0
		for index = #fires, 1, -1 do
			if fires[index].Until < clock then
				fires[index].Model:Destroy()
				table.remove(fires, index)
			end
		end
		local hour = (Lighting:GetAttribute("Hour") :: number?) or Lighting.ClockTime
		local night = hour < 6 or hour > 20
		for _, somebody in Players:GetPlayers() do
			local player = somebody :: Player
			local at = places[player]
			if at == nil then
				continue
			end
			local place = at - WildScout.Zero()
			local warm = false
			for _, fire in fires do
				warm = warm or (fire.Position - place).Magnitude < 5
			end
			local wet = place.Y < -0.6
			add(player, "Food", -HUNGER * minutes)
			add(player, "Water", -THIRST * minutes)
			add(player, "Warmth", minutes * (if warm then 90 elseif wet then -40 elseif night then -CHILL else 12))
			local lacking = 0
			for _, need in { "Food", "Water", "Warmth" } do
				lacking += if has(player, need) <= 0 then 1 else 0
			end
			add(player, "Health", minutes * (if lacking > 0 then -14 * lacking elseif has(player, "Food") > 40 then 6 else 0))
			if has(player, "Health") <= 0 then
				start(player)
				news:FireClient(player, "Wake")
			end
		end
	end)
end

return IsleLife
