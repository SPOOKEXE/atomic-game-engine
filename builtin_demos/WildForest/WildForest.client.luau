--!strict
-- What a person sees and hears of WildForest.luau: ten views and a flight that are found on the land, whatever its
-- seed, a walk on foot, and the keys that change the light.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local VegetationService = game:GetService("VegetationService")

local DemoViews = require((script :: any).DemoViews)
local GroundCover = require((script :: any).GroundCover)
local WildScout = require((script :: any).WildScout)
local WildSky = require((script :: any).WildSky)
local WildSound = require((script :: any).WildSound)
local WildWalk = require((script :: any).WildWalk)

local wood = workspace:WaitForChild("Wildwood", 10) :: VegetationLayer
local radius = script:GetAttribute("Radius") :: number

-- --- places ------------------------------------------------------------------

local land = WildScout.Survey({ Radius = radius * 1.1, Step = 45, Layer = wood })

local nature = WildScout.Nature(land)
-- The falls, from the near bank of their pool.
local glade = workspace:FindFirstChild("Forest falls")
local falls = nil
if glade ~= nil then
	local frame = glade:GetAttribute("Frame") :: CFrame
	local eye, aim = frame:PointToWorldSpace(Vector3.new(9.5, 0, 14.5)), frame:PointToWorldSpace(Vector3.new(-2.5, 2.6, -8))
	falls = { Name = "Waterfalls", Eye = Vector3.new(eye.X, 1.7, eye.Z), Aim = aim, Field = 52 }
end
local VIEWS = {
	nature.Hills, nature["Over the wood"], nature.Meadow, nature["Beech hall"], nature["Forest floor"], nature["Wooded slope"],
	nature.Creek, nature.Shore,
	falls or nature.Creek,
	{ Name = "From above", Key = Enum.KeyCode.Zero, Eye = Vector3.new(0, 900, radius * 1.12), Aim = Vector3.new(0, -100, radius * 0.1) },
}

-- In from the sea, up the wooded slope, low over the meadow and out over the hills.
local function flown(name: string, up: number): Vector3
	local eye = nature[name].Eye
	return Vector3.new(eye.X, up, eye.Z)
end
local shore, top = nature.Shore.Eye, nature.Hills
local FLIGHT = {
	Vector3.new(shore.X * 1.35, 30, shore.Z * 1.35),
	flown("Shore", 14),
	flown("Over the wood", 34),
	flown("Meadow", 9),
	flown("Beech hall", 32),
	flown("Creek", 26),
	flown("Wooded slope", 40),
	flown("Hills", 22),
	top.Eye + (top.Aim - top.Eye) * Vector3.new(9, 0, 9) + Vector3.new(0, 104, 0),
}

DemoViews.Show(script, VIEWS, FLIGHT, 7)
WildSky.Adapt(wood, 1.7)
GroundCover.Follow(wood)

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
			if index % 19 == 0 and plots < 48 then
				plots += 1
				-- A plot is grown for the count alone, some 15 ms of work, so they are small and come one by one.
				task.wait(0.2)
				for _, plant in VegetationService:GetPlantsNear(WildScout.Zero() + Vector3.new(place.X, place.Height, place.Z), 10, wood) do
					sum += if plant.Height > 6 then 1 else 0
				end
			end
		end
	end
	return if plots == 0 then 0 else sum / plots / (math.pi * 10 * 10) * wooded * land.Step ^ 2
end

if script:GetAttribute("Labels") ~= false then
	local screen = Instance.new("ScreenGui")
	screen.Name = "WildForest"
	screen.Parent = playerGui
	local line = Instance.new("TextLabel")
	line.Position = UDim2.fromOffset(12, 40)
	line.Size = UDim2.fromOffset(0, 24)
	line.AutomaticSize = Enum.AutomaticSize.X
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
