--!strict
-- A WebSocket server and client in one script, and an HttpService call to it being refused.
-- Needs permission from whoever runs the program:
--   server --game SocketEcho.server.luau --websocket-listen 8080 --websocket-connect localhost:8080
local HttpService = game:GetService("HttpService")
local WebSocketService = game:GetService("WebSocketService")

local server = WebSocketService:Listen(8080, { MaximumClients = 4 })
server.ClientConnected:Connect(function(client)
	client.MessageReceived:Connect(function(data, _binary)
		client:Send(data)
	end)
end)

local socket = WebSocketService:Connect("ws://localhost:8080/")
socket.Opened:Connect(function()
	socket:Send(HttpService:JSONEncode({ score = 12 }))
end)
socket.MessageReceived:Connect(function(data, _binary)
	print("echo", HttpService:JSONDecode(data :: string).score)
	socket:Close(1000, "done")
	server:Close()
end)

local ok, reason = pcall(function()
	return HttpService:GetAsync("http://example.invalid/")
end)
print("request without --http-request", ok, reason)
