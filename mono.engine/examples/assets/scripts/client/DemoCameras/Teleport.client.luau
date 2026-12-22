--!strict
-- Client half of Teleport.luau: asks the server for a teleport, shows every
-- step of one, and carries a loading screen into the next server.

local Players = game:GetService("Players")
local TeleportService = game:GetService("TeleportService")

local player = Players.LocalPlayer :: Player?
if player == nil then
	return
end
local playerGui = player:WaitForChild("PlayerGui", 10)
assert(playerGui ~= nil, "PlayerGui did not arrive")

local BLACK = Color3.fromRGB(0, 0, 0)
local WHITE = Color3.fromRGB(255, 255, 255)
local IS_ARENA = game.PlaceId == "TeleportArena"
local HERE = if game.PrivateServerId ~= "" then `a private {game.PlaceId}` else game.PlaceId

local screen = Instance.new("ScreenGui")
screen.Name = "Teleport"
screen.Parent = playerGui

local function words(parent: Instance, at: UDim2, size: UDim2, text: string): TextLabel
	local label = Instance.new("TextLabel")
	label.Position = at
	label.Size = size
	label.BackgroundColor3 = BLACK
	label.BorderSizePixel = 0
	label.TextColor3 = WHITE
	label.TextSize = 18
	label.Text = text
	label.Parent = parent
	return label
end

local status = words(screen, UDim2.new(0, 12, 1, -44), UDim2.new(0, 560, 0, 32), HERE)

-- A button that asks the server for a place. The server's policy decides.
local function ask(text: string, place: string, x: number)
	local button = Instance.new("TextButton")
	button.Name = place
	button.Position = UDim2.new(0, x, 1, -84)
	button.Size = UDim2.new(0, 180, 0, 32)
	button.BackgroundColor3 = BLACK
	button.BorderSizePixel = 1
	button.BorderColor3 = WHITE
	button.TextColor3 = WHITE
	button.TextSize = 18
	button.Text = text
	button.Parent = screen
	button.Activated:Connect(function()
		TeleportService:Teleport(place, nil, { From = "a client request" })
	end)
end
if not IS_ARENA then
	ask("Ask for the arena", "TeleportArena", 12)
	ask("Ask for the vault", "TeleportVault", 204)
end

TeleportService.TeleportResult:Connect(function(_request, decision, message)
	status.Text = if message == "" then decision.Name else `{decision.Name}: {message}`
end)
player.OnTeleport:Connect(function(state, place)
	status.Text = `{state.Name}: {place}`
end)
TeleportService.TeleportInitFailed:Connect(function(_player, result, message)
	status.Text = `{result.Name}: {message}`
end)

-- Shown over the next server while it loads. It travels with the client, and
-- that server never hears of it.
local loading = Instance.new("ScreenGui")
loading.Name = "TeleportLoading"
words(loading, UDim2.new(0, 0, 0, 0), UDim2.new(1, 0, 1, 0), "Teleporting")
TeleportService:SetTeleportGui(loading)

local hops = TeleportService:GetTeleportSetting("Hops")
TeleportService.LocalPlayerArrivedFromTeleport:Connect(function(gui, data)
	hops = (if type(hops) == "number" then hops else 0) + 1
	TeleportService:SetTeleportSetting("Hops", hops)
	local from = if type(data) == "table" and data.From then ` from {data.From}` else ""
	status.Text = `Arrived in {HERE}{from}, teleport {hops}`
	print(`teleport demo: arrived in {game.JobId}, teleport {hops}`)
	if gui then
		gui.Parent = playerGui
		task.wait(0.75)
		gui:Destroy()
	end
end)
