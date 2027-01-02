--!strict
-- The server half: a RemoteEvent, a RemoteFunction, a team, replicated state and body ownership.
-- Play with Remotes.client.luau.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Teams = game:GetService("Teams")

local shout = Instance.new("RemoteEvent")
shout.Name = "Shout"
shout.Parent = ReplicatedStorage
local ask = Instance.new("RemoteFunction")
ask.Name = "Ask"
ask.Parent = ReplicatedStorage

local red = Instance.new("Team")
red.Name = "Red"
red.TeamColor = Color3.new(1, 0, 0)
red.Parent = Teams

local crate = Instance.new("Part")
crate.Name = "Crate"
crate.Position = Vector3.new(0, 5, 0)
crate.Anchored = false
crate.Parent = workspace

-- The server never trusts what a client sends: check the type and the range.
ask.OnServerInvoke = function(player: Player, amount: unknown): number
	if typeof(amount) ~= "number" or amount < 0 or amount > 10 then
		return 0
	end
	player:SetAttribute("Coins", amount)
	return amount * 2
end

shout.OnServerEvent:Connect(function(player, word: unknown)
	if typeof(word) ~= "string" then
		return
	end
	player.Team = red
	crate:SetNetworkOwner(player)
	print("server heard", player.Name, word, "owner", tostring(crate:GetNetworkOwner()))
	shout:FireAllClients(`{player.Name} joined {red.Name}`, crate)
end)

for _, player in Players:GetPlayers() do
	print("server has player", player.Name, (player :: Player).UserId)
end
