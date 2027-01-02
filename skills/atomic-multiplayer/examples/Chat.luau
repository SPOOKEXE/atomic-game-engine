--!strict
-- The built-in channels: the server writes system lines, a client sends to General.
-- Play with Chat.client.luau.
local ChatService = game:GetService("ChatService")

ChatService.MessageReceived:Connect(function(message)
	print("server log:", message.Channel, message.SenderName, message.Text, message.Status)
end)

local system = ChatService:WaitForChild("System", 5) :: ChatChannel
system:DisplaySystemMessage("round starts")

-- Every channel is an instance under the service.
for _, channel in ChatService:GetChildren() do
	print("channel", channel.Name)
end
