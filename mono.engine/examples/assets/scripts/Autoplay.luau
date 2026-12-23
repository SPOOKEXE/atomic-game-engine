--!strict
-- A small game that a script plays: press Start, pick up four coins over hurdles
-- and a ledge, claim the prize.
--
-- Features:
-- - The game (this file): a gate that opens on Start, coins on `Touched`, a stage
--   kept in attributes, a HUD in `StarterGui`. It knows nothing of who plays it.
-- - The player (client/DemoCameras/Autoplay.client.luau): it finds the buttons on
--   the screen and the coins in the picture, and plays with the mouse and the
--   keyboard of `AutomationService`. It never calls the game.
-- - The line at the top of the screen says that a script has the input. F11 takes
--   it back, and F11 again hands it over.
--
-- Run it: `client --script Autoplay.luau`

local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterGui = game:GetService("StarterGui")
local StarterPlayer = game:GetService("StarterPlayer")

Lighting.ClockTime = 15
Lighting.Brightness = 1.8
Lighting.Ambient = Color3.fromRGB(48, 52, 62)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.Parent = Lighting

local GRASS = Color3.fromRGB(70, 98, 62)
local STONE = Color3.fromRGB(148, 142, 132)
local WOOD = Color3.fromRGB(150, 104, 62)
local GOLD = Color3.fromRGB(240, 190, 60)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- --- the course ------------------------------------------------------------------

-- The lane runs to -Z, the way a new character faces.
local LANE = 14

block("Ground", Vector3.new(120, 4, 160), Vector3.new(0, -2, -40), GRASS)
block("SpawnLocation", Vector3.new(8, 0.4, 8), Vector3.new(0, 0.2, 6), STONE)
for _, side in { -1, 1 } do
	block("Kerb", Vector3.new(1, 6, 70), Vector3.new(side * (LANE / 2 + 0.5), 3, -25), STONE)
end
local gate = block("Gate", Vector3.new(LANE, 6, 0.6), Vector3.new(0, 3, -4), WOOD)
block("Hurdle", Vector3.new(LANE, 2, 1), Vector3.new(0, 1, -18), WOOD)
block("Hurdle", Vector3.new(LANE, 2, 1), Vector3.new(0, 1, -32), WOOD)
block("Ledge", Vector3.new(LANE, 2, 10), Vector3.new(0, 1, -50), STONE)

local coins = Instance.new("Folder")
coins.Name = "Coins"
coins.Parent = workspace

local COINS = {
	Vector3.new(0, 2, -11),
	Vector3.new(-4, 2, -25),
	Vector3.new(4, 2, -39),
	Vector3.new(0, 4, -51),
}

-- --- the rules -------------------------------------------------------------------

-- What everybody sees of the game: `Stage` is Waiting, Running, Finished or Won.
local course = Instance.new("Folder")
course.Name = "Course"
course:SetAttribute("Stage", "Waiting")
course:SetAttribute("Coins", 0)
course:SetAttribute("Total", #COINS)
course.Parent = workspace

for index, at in COINS do
	local coin = block("Coin" .. index, Vector3.new(2, 2, 2), at, GOLD)
	coin.Shape = Enum.PartType.Ball
	coin.CanCollide = false
	coin.EmissiveStrength = 0.6
	coin.Parent = coins
	coin.Touched:Connect(function(other: Instance)
		local character = other.Parent
		if character == nil or character:FindFirstChild("Humanoid") == nil then
			return
		end
		if course:GetAttribute("Stage") ~= "Running" or coin.Parent == nil then
			return
		end
		coin:Destroy()
		local taken = (course:GetAttribute("Coins") :: number) + 1
		course:SetAttribute("Coins", taken)
		if taken == #COINS then
			course:SetAttribute("Stage", "Finished")
		end
	end)
end

local request = Instance.new("RemoteEvent")
request.Name = "CourseRequest"
request.OnServerEvent:Connect(function(_: Player, action: unknown)
	local stage = course:GetAttribute("Stage")
	if action == "Start" and stage == "Waiting" then
		course:SetAttribute("Stage", "Running")
		gate:Destroy()
	elseif action == "Claim" and stage == "Finished" then
		course:SetAttribute("Stage", "Won")
	end
end)
request.Parent = ReplicatedStorage

-- --- the HUD ---------------------------------------------------------------------

local hud = Instance.new("ScreenGui")
hud.Name = "CourseHud"

local panel = Instance.new("Frame")
panel.Name = "Panel"
panel.Position = UDim2.fromOffset(16, 48)
panel.Size = UDim2.fromOffset(220, 88)
panel.BackgroundColor3 = Color3.fromRGB(14, 14, 16)
panel.BorderSizePixel = 0
panel.Parent = hud

local status = Instance.new("TextLabel")
status.Name = "Status"
status.Position = UDim2.fromOffset(12, 8)
status.Size = UDim2.fromOffset(196, 28)
status.BackgroundTransparency = 1
status.TextColor3 = Color3.new(1, 1, 1)
status.TextSize = 16
status.TextXAlignment = Enum.TextXAlignment.Left
status.Text = "Press Start"
status.Parent = panel

local function button(name: string, text: string, visible: boolean)
	local made = Instance.new("TextButton")
	made.Name = name
	made.Text = text
	made.Position = UDim2.fromOffset(12, 44)
	made.Size = UDim2.fromOffset(196, 32)
	made.BackgroundColor3 = GOLD
	made.BorderSizePixel = 0
	made.TextColor3 = Color3.fromRGB(14, 14, 16)
	made.TextSize = 16
	made.Visible = visible
	made.Parent = panel
end
button("StartButton", "Start", true)
button("ClaimButton", "Claim the prize", false)
hud.Parent = StarterGui

-- --- the view --------------------------------------------------------------------

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local eye = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client half is missing")
eye:SetAttribute("Name", "CourseCamera")
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 12, 26), Vector3.new(0, 2, -20)))

-- A client on its own has no server to give its player a character.
local alone = Players.LocalPlayer :: Player?
if RunService:IsServer() and alone ~= nil and alone.Character == nil then
	alone:LoadCharacter()
end
