--!strict
-- The client half: fires the event, invokes the function and reads what replicated back.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local player = game:GetService("Players").LocalPlayer :: Player

local shout = ReplicatedStorage:WaitForChild("Shout", 5) :: RemoteEvent
local ask = ReplicatedStorage:WaitForChild("Ask", 5) :: RemoteFunction

shout.OnClientEvent:Connect(function(message: string, crate: Instance?)
	print("client heard:", message, "with", if crate then crate.Name else "nil")
end)

shout:FireServer("hello")
print("answer to 4 is", ask:InvokeServer(4))
print("answer to 99 is", ask:InvokeServer(99))
print("coins attribute", player:GetAttribute("Coins"))

-- A client request is capped at 4096 bytes of arguments.
local ok, message = pcall(function()
	shout:FireServer(string.rep("x", 5000))
end)
print("oversized request sent:", ok, message)
