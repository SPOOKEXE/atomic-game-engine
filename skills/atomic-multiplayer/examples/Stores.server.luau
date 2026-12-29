--!strict
-- The server's shared stores: DataStore with versions, MemoryStore compare and set, and topics.
local DataStoreService = game:GetService("DataStoreService")
local MemoryStoreService = game:GetService("MemoryStoreService")
local MessagingService = game:GetService("MessagingService")

-- Every call yields and answers (value, status, version). Check the status.
local _, saved = DataStoreService:SetAsync("player:7", { coins = 5 })
local profile, status, version = DataStoreService:GetAsync("player:7")
print("saved", saved, "read", status, "coins", profile.coins, "version", version)
local _, missing = DataStoreService:GetAsync("player:8")
print("unknown key", missing)

-- UpdateAsync writes only when `version` still matches. A new write answers the next version.
MemoryStoreService:SetAsync("round", "lobby")
local _, stale = MemoryStoreService:UpdateAsync("round", 5, "playing")
local _, fresh, now = MemoryStoreService:UpdateAsync("round", 0, "playing")
print("stale update", stale, "fresh update", fresh, "version", now)

-- A publish is never delivered back to the world that sent it.
local echoed = false
MessagingService:SubscribeAsync("boss", function(_message)
	echoed = true
end)
MessagingService:PublishAsync("boss", { name = "ogre" })
task.wait(0.5)
print("publisher heard itself", echoed)

-- A value that leaves the world is at most 64 KiB.
local ok, reason = pcall(function()
	DataStoreService:SetAsync("big", string.rep("x", 70000))
end)
print("70 KB value", ok, reason)
