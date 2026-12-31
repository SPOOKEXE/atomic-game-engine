--!strict
-- Client half of StreamedTown.luau: how much of the town is here, whether the
-- dungeon under it is, and which cell the player is in.

local Players = game:GetService("Players")
local streaming = game:GetService("WorldStreamingService")

local player = Players.LocalPlayer :: Player?
if player == nil then
	return
end
local playerGui = player:WaitForChild("PlayerGui", 10)
assert(playerGui ~= nil, "PlayerGui did not arrive")

local screen = Instance.new("ScreenGui")
screen.Name = "StreamedTown"
screen.Parent = playerGui

local label = Instance.new("TextLabel")
label.Position = UDim2.new(0, 12, 1, -44)
label.Size = UDim2.new(0, 820, 0, 32)
label.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
label.BorderSizePixel = 0
label.TextColor3 = Color3.fromRGB(255, 255, 255)
label.TextSize = 18
label.Parent = screen

-- Each house is counted as it comes and goes. The workspace has thousands of children here, and
-- to go through them for a line of text would hold up a frame four times a second.
local houses: { [Instance]: true } = {}
local here = 0
local function Came(child: Instance)
	if houses[child] == nil and string.sub(child.Name, 1, 6) == "House " then
		houses[child] = true
		here += 1
	end
end
workspace.ChildAdded:Connect(Came)
workspace.ChildRemoved:Connect(function(child: Instance)
	if houses[child] ~= nil then
		houses[child] = nil
		here -= 1
	end
end)
for _, child in workspace:GetChildren() do
	Came(child)
end

while true do
	local root = if player.Character ~= nil then player.Character:FindFirstChild("HumanoidRootPart") else nil
	local cell = if root ~= nil then streaming:GetCellName((root :: BasePart).Position) else nil
	local below = if workspace:FindFirstChild("Dungeon floor") ~= nil then "here" else "not here"
	label.Text = `{here} of {workspace:GetAttribute("TownHouses") or "?"} houses here, dungeon {below}, in {cell or "no cell"}`
	task.wait(0.25)
end
