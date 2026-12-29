--!strict
-- What a person sees and hears of WildForest.luau: nine views and a flight that are found on the land, whatever its
-- seed, a walk on foot, and the keys that change the light.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local VegetationService = game:GetService("VegetationService")

local DemoViews = require((script :: any).DemoViews)
local WildScout = require((script :: any).WildScout)
local WildSky = require((script :: any).WildSky)
local WildSound = require((script :: any).WildSound)
local WildWalk = require((script :: any).WildWalk)

local wood = workspace:WaitForChild("Wildwood", 10) :: VegetationLayer
local radius = script:GetAttribute("Radius") :: number

-- --- places ------------------------------------------------------------------

local clock = os.clock()
local land = WildScout.Survey({ Radius = radius * 1.1, Step = 45, Layer = wood })

-- The modules hang under this script only while it runs, so their types are not to be had here.
type Place = any
type View = any
-- What a place is worth, or the middle of the land where no place will do.
local function find(score: (place: Place) -> number?): Place
	return land.Best(score) or land.At(0, 0) :: Place
end
local function woodAt(x: number, z: number): number
	local place = land.At(x, z)
	return if place ~= nil and place.Height > 0 then place.Wood else 0
end

-- `Eye.Y` is over the ground, `Aim.Y` over the sea, as `DemoViews` wants them.
local function view(name: string, place: Place, up: number, way: Vector3, tilt: number): View
	local eye = land.Height(place.X, place.Z) + up
	local ahead = way.Unit * 100
	return {
		Name = name,
		Eye = Vector3.new(place.X, up, place.Z),
		Aim = Vector3.new(place.X + ahead.X, eye + math.tan(math.rad(tilt)) * 100, place.Z + ahead.Z),
	}
end

local top = find(function(place)
	return if place.Wood < 0.43 then place.Height - 40 * math.max(place.Slope - 0.3, 0) else nil
end)
local farTop = WildScout.Outlook(land, top, 40, 2600)
-- A slope half way up, over a valley full of trees.
local over = find(function(place)
	if place.Inland < 6 or place.Height < 40 or place.Height > 120 then
		return nil
	end
	local below = place.Down * 320
	return woodAt(place.X + below.X, place.Z + below.Z) + woodAt(place.X + below.X * 2, place.Z + below.Z * 2) + place.Slope
end)
-- Open ground with trees on one side and more meadow on the other.
local meadow = find(function(place)
	if place.Wood > 0.42 or place.Slope > 0.2 or place.Inland < 5 then
		return nil
	end
	local most = 0
	for turn = 0, 7 do
		local angle = turn / 8 * 2 * math.pi
		most = math.max(most, woodAt(place.X + math.sin(angle) * 90, place.Z - math.cos(angle) * 90))
	end
	return most - place.Slope - 0.3 * math.abs(place.Wood - 0.36)
end)
local deep = find(function(place)
	return if place.Inland > 5 and place.Slope < 0.22 and place.River > 5 then place.Wood - 0.3 * place.Slope else nil
end)
local steep = find(function(place)
	return if place.Inland > 5 and place.Slope > 0.3 and place.Slope < 0.55 and place.River > 6 then place.Wood else nil
end)
local creek = find(function(place)
	return if place.Water > 0.05 and place.Inland > 3 then math.min(place.Water, 0.7) + 0.6 * place.Slope + 0.5 * place.Wood else nil
end)
local shore = find(function(place)
	return if place.Inland <= 2 and place.Height > 0.8 and place.Height < 6 and place.Wood < 0.46 then 0.5 * woodAt(place.X * 0.93, place.Z * 0.93) - place.Slope - 0.2 * place.Inland + math.min(place.River, 20) * 0.01 else nil
end)

-- Along the edge of the meadow, trees on one side.
local function edgeWay(place: Place): Vector3
	local best, most = Vector3.new(1, 0, 0), -math.huge
	for turn = 0, 15 do
		local angle = turn / 16 * 2 * math.pi
		local way = Vector3.new(math.sin(angle), 0, -math.cos(angle))
		local side = Vector3.new(-way.Z, 0, way.X)
		local score = math.abs(woodAt(place.X + way.X * 120 + side.X * 70, place.Z + way.Z * 120 + side.Z * 70) - woodAt(place.X + way.X * 120 - side.X * 70, place.Z + way.Z * 120 - side.Z * 70))
		if score > most then
			best, most = way, score
		end
	end
	return best
end

-- The creek from its bank: the bed is the lowest ground round it, and it is looked at up its way.
local function creekView(): View
	local up = -creek.Down
	local side = Vector3.new(-up.Z, 0, up.X)
	local eye = Vector3.new(creek.X, 0, creek.Z) - up * 7 + side * 2.2
	local height = land.Height(creek.X + up.X * 6, creek.Z + up.Z * 6)
	return { Name = "Creek", Eye = Vector3.new(eye.X, 1.5, eye.Z), Aim = Vector3.new(creek.X + up.X * 6, height + 0.4, creek.Z + up.Z * 6) }
end

-- The shortest way to the sea, and out over the sand along it until the feet are nearly wet.
local seaward, soonest = Vector3.new(0, 0, 1), math.huge
for turn = 0, 23 do
	local angle = turn / 24 * 2 * math.pi
	local way = Vector3.new(math.sin(angle), 0, -math.cos(angle))
	for metres = 5, 150, 5 do
		if metres >= soonest then
			break
		elseif land.Height(shore.X + way.X * metres, shore.Z + way.Z * metres) < 0.7 then
			seaward, soonest = way, metres
		end
	end
end
if soonest < math.huge then
	shore.X, shore.Z = shore.X + seaward.X * soonest, shore.Z + seaward.Z * soonest
end
local along = Vector3.new(-seaward.Z, 0, seaward.X)
local VIEWS: { View } = {
	view("Hills", top, 26, farTop, -9),
	view("Over the wood", over, 55, over.Down, -14),
	view("Meadow", meadow, 1.7, edgeWay(meadow), 1),
	view("Beech hall", deep, 1.7, WildScout.Outlook(land, deep, 2, 400), 2),
	view("Forest floor", deep, 0.7, -deep.Down, -7),
	view("Wooded slope", steep, 1.7, Vector3.new(-steep.Down.Z, 0, steep.Down.X), 3),
	creekView(),
	view("Shore", shore, 1.9, along - seaward * 0.1, -1),
	{ Name = "From above", Eye = Vector3.new(0, 1500, radius * 1.75), Aim = Vector3.new(0, -300, 0) },
}

-- In from the sea, up the wooded slope, low over the meadow and out over the hills.
local function flown(place: Place, up: number): Vector3
	return Vector3.new(place.X, up, place.Z)
end
local FLIGHT = {
	Vector3.new(shore.X * 1.35, 30, shore.Z * 1.35),
	flown(shore, 14),
	flown(over, 34),
	flown(meadow, 9),
	flown(deep, 32),
	flown(creek, 26),
	flown(steep, 40),
	flown(top, 22),
	Vector3.new(top.X + farTop.X * 900, 130, top.Z + farTop.Z * 900),
}
print(string.format("wild forest: looked the land over in %.0f ms", (os.clock() - clock) * 1000))

DemoViews.Show(script, VIEWS, FLIGHT, 7)
WildSky.Adapt(wood, 1.7)

-- --- on foot -----------------------------------------------------------------

local walk: any = nil
WildSound.Start({
	Layer = wood,
	Feet = function(): (Vector3?, boolean)
		if walk == nil then
			return nil, false
		end
		return walk.Feet()
	end,
} :: any)

-- Whoever goes to a view leaves the walk.
RunService.Heartbeat:Connect(function()
	if walk ~= nil and workspace.CurrentCamera ~= walk.Camera then
		walk.Stop()
		walk.Camera:Destroy()
		walk = nil
	end
end)

-- --- keys --------------------------------------------------------------------

local wishes = ReplicatedStorage:WaitForChild("WildForestWish", 10) :: RemoteEvent
local KEYS = { [Enum.KeyCode.T] = "Hour", [Enum.KeyCode.G] = "Fog", [Enum.KeyCode.H] = "Small", [Enum.KeyCode.J] = "Reach", [Enum.KeyCode.K] = "Smooth" }
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local wish = KEYS[input.KeyCode]
	if wish ~= nil then
		wishes:FireServer(wish)
	elseif input.KeyCode == Enum.KeyCode.X and walk == nil then
		local eye = (workspace.CurrentCamera :: Camera).CFrame
		walk = WildWalk.Start({ At = eye.Position, Facing = math.deg(math.atan2(eye.LookVector.X, -eye.LookVector.Z)) })
	end
end)

local playerGui = (Players.LocalPlayer :: Player):WaitForChild("PlayerGui", 10) :: Instance

-- How many trees there are in all, from a few plots: nobody has counted them, and the card draws only what is seen.
local function trees(): number
	local sum, plots, wooded = 0, 0, 0
	for index, place in land.Places do
		if place.Height > 6 and place.Wood > 0.5 then
			wooded += 1
			if index % 41 == 0 and plots < 24 then
				plots += 1
				for _, plant in VegetationService:GetPlantsNear(WildScout.Zero() + Vector3.new(place.X, place.Height, place.Z), 40, wood) do
					sum += if plant.Height > 6 then 1 else 0
				end
			end
		end
	end
	return if plots == 0 then 0 else sum / plots / (math.pi * 40 * 40) * wooded * land.Step ^ 2
end

if script:GetAttribute("Labels") ~= false then
		local screen = Instance.new("ScreenGui")
	screen.Name = "WildForest"
	screen.Parent = playerGui
	local line = Instance.new("TextLabel")
	line.Position = UDim2.fromOffset(12, 40)
	line.Size = UDim2.fromOffset(900, 24)
	line.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
	line.BorderSizePixel = 0
	line.TextColor3 = Color3.fromRGB(161, 161, 170)
	line.TextSize = 14
	line.Parent = screen
	local count = ""
	local function say()
		line.Text = `{wishes:GetAttribute("Says")}{count}`
	end
	wishes:GetAttributeChangedSignal("Says"):Connect(say)
	say()
	-- The plots are only grown once somebody stands near them, so the count waits for the first pictures.
	task.delay(3, function()
		local found = trees()
		if found > 0 then
			count = string.format("   about %d thousand trees", math.round(found / 1000))
			print(`wild forest:{count}`)
			say()
		end
	end)
end
-- Nobody chats here, and the bar of it would lie over every picture.
local chat = playerGui:WaitForChild("Chat", 5)
if chat ~= nil then
	(chat :: ScreenGui).Enabled = false
end
