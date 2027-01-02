--!strict
-- The client half: sends one line to General and reads the recent log.
local ChatService = game:GetService("ChatService")
local general = ChatService:WaitForChild("General", 5) :: ChatChannel

ChatService.MessageReceived:Connect(function(message)
	print("client got:", message.Channel, message.Text, message.Status)
end)

print("send answered", -- SendAsync checks the text and answers a status at once; the server decides later.
general:SendAsync("hi all"))
task.wait(1)
for _, line in ChatService:GetRecentMessages() do
	print("recent:", line.Channel, line.SenderName, line.Text)
end
