--!strict
-- A whole small game: coins on a floor, a score for each player, and a label that shows it.
-- The client plays both sides, so this one file runs in `just run --script`.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local StarterGui = game:GetService("StarterGui")

local COINS = 5

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(60, 1, 60)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Parent = workspace

-- Where characters appear.
local spawnPad = Instance.new("SpawnLocation")
spawnPad.Anchored = true
spawnPad.Size = Vector3.new(6, 0.2, 6)
spawnPad.Position = Vector3.new(0, 0.1, 6)
spawnPad.Parent = workspace

local screen = Instance.new("ScreenGui")
screen.Name = "Score"
screen.Parent = StarterGui -- each player gets a copy

local label = Instance.new("TextLabel")
label.Name = "Coins"
label.Size = UDim2.fromOffset(200, 32)
label.Text = `Coins: 0 of {COINS}`
label.Parent = screen

-- The copy a player sees is in their PlayerGui. The one in StarterGui is only the pattern.
local function showScore(player: Player, collected: number)
	local gui = player:FindFirstChild("PlayerGui")
	local mine = gui and gui:FindFirstChild("Coins", true) :: TextLabel?
	if mine then
		mine.Text = `Coins: {collected} of {COINS}`
	end
end

local function makeCoin(index: number): Part
	local coin = Instance.new("Part")
	coin.Name = `Coin{index}`
	coin.Shape = Enum.PartType.Cylinder
	coin.Anchored = true
	coin.CanCollide = false
	coin.Size = Vector3.new(0.3, 2, 2)
	coin.Position = Vector3.new(index * 5 - 15, 2, -12)
	coin.Color = Color3.fromRGB(255, 196, 40)
	coin.Parent = workspace

	coin.Touched:Connect(function(other: Instance)
		local player = other.Parent and Players:GetPlayerFromCharacter(other.Parent) :: Player?
		if not player or coin.Parent == nil then
			return
		end
		coin:Destroy()
		local collected = ((player:GetAttribute("Coins") :: number?) or 0) + 1
		player:SetAttribute("Coins", collected)
		showScore(player, collected)
		print(`{player.Name} has {collected} coins`)
	end)
	return coin
end

local coins: { Part } = {}
for index = 1, COINS do
	table.insert(coins, makeCoin(index))
end

RunService.Heartbeat:Connect(function(delta: number)
	for _, coin in coins do
		if coin.Parent ~= nil then
			coin.CFrame *= CFrame.Angles(delta * 2, 0, 0)
		end
	end
end)
print(`{#coins} coins are out`)

-- A server gives each player a character. A client that plays alone has to ask for one.
local alone = Players.LocalPlayer :: Player?
if RunService:IsServer() and alone and not alone.Character then
	alone:LoadCharacter()
end
