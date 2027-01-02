--!strict
-- What a person sees and hears of FloatingIslands.luau: views and a flight, a walk on foot, and the keys for the air.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local DemoViews = require((script :: any).DemoViews)
local IslandBirds = require((script :: any).IslandBirds)
local WildSound = require((script :: any).WildSound)
local WildWalk = require((script :: any).WildWalk)

local level = script:GetAttribute("Level") :: number
local ground = workspace.Terrain

-- `DemoViews` counts an eye from the ground below it, and islands are counted from the floor of their valley.
local function up(x: number, y: number, z: number): Vector3
	local found = ground:FindGround(Vector3.new(x, 4000, z), Vector3.new(0, -8000, 0))
	return Vector3.new(x, level + y - (if found ~= nil then math.max(found.Y, 0) else 0), z)
end
local function view(name: string, eye: Vector3, aim: Vector3, field: number?)
	return { Name = name, Eye = up(eye.X, eye.Y, eye.Z), Aim = aim + Vector3.new(0, level, 0), Field = field }
end
local VIEWS = {
	view("Islands", Vector3.new(28, 83, 88), Vector3.new(28, 105.8, -14), 58.7),
	view("Crags", Vector3.new(-430, 110, 4), Vector3.new(-430, 95, -100), 47),
	view("On the island", Vector3.new(9, 118, 12), Vector3.new(-12, 115, -8), 62),
	view("Along the rim", Vector3.new(30, 122, 22), Vector3.new(0, 112, -2), 55),
	view("Under the spikes", Vector3.new(6, 74, 34), Vector3.new(-4, 100, 0), 66),
	view("The brook", Vector3.new(-42, 112, 34), Vector3.new(-16, 104, 6), 55),
	view("From above", Vector3.new(70, 205, 120), Vector3.new(-10, 112, -45), 58),
}
local FLIGHT = {
	up(140, 70, 220), up(66, 88, 124), up(42, 104, 58), up(44, 118, -8), up(14, 146, -78), up(-48, 160, -122), up(-140, 150, -118), up(-280, 118, -20),
	up(-410, 100, 16), up(-426, 100, -90), up(-400, 116, -200), up(-300, 140, -250), up(-180, 156, -220), up(-70, 164, -150),
}
DemoViews.Show(script, VIEWS, FLIGHT, 6)

-- Flocks round the crags, as far off as birds are seen, and some that cross between the islands.
IslandBirds.Fly({
	{ Middle = Vector3.new(-452, level + 104, -96), Far = 34, Count = 26, Round = 46 },
	{ Middle = Vector3.new(-392, level + 92, -150), Far = 46, Count = 30, Round = 60 },
	{ Middle = Vector3.new(40, level + 120, -60), Far = 70, Count = 22, Round = 75 },
	{ Middle = Vector3.new(-90, level + 140, -40), Far = 50, Count = 16, Round = -58 },
})

-- --- on foot -----------------------------------------------------------------

local walk: any = nil
WildSound.Start({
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

local wishes = ReplicatedStorage:WaitForChild("FloatingIslandsWish", 10) :: RemoteEvent
local KEYS = { [Enum.KeyCode.T] = "Air", [Enum.KeyCode.G] = "Cloud" }
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local wish = KEYS[input.KeyCode]
	if wish ~= nil then
		wishes:FireServer(wish)
	elseif input.KeyCode == Enum.KeyCode.X and walk == nil then
		-- On the large island, by the water: most views hang in the air.
		walk = WildWalk.Start({ At = Vector3.new(5, level + 120, 8), Facing = 300 })
	end
end)

local playerGui = (Players.LocalPlayer :: Player):WaitForChild("PlayerGui", 10) :: Instance
if script:GetAttribute("Labels") ~= false then
	local screen = Instance.new("ScreenGui")
	screen.Name = "FloatingIslands"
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
	local function say()
		line.Text = tostring(wishes:GetAttribute("Says"))
	end
	wishes:GetAttributeChangedSignal("Says"):Connect(say)
	say()
end
-- Nobody chats here, and the bar of it would lie over every picture.
local chat = playerGui:WaitForChild("Chat", 5)
if chat ~= nil then
	(chat :: ScreenGui).Enabled = false
end
