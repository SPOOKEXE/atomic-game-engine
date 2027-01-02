--!strict
-- A bot character walked by a driver lease, with its states, fidelity tier and arrival printed.

local CharacterService = game:GetService("CharacterService")
local RunService = game:GetService("RunService")

local ground = Instance.new("Part")
ground.Name = "Ground"
ground.Anchored = true
ground.Size = Vector3.new(80, 1, 80)
ground.Position = Vector3.new(0, -0.5, 0)
ground.Parent = workspace

print(`outfits: {table.concat(CharacterService:GetOutfits(), ", ")}`)
local model = CharacterService:CreateCharacter({ Name = "Walker", Outfit = "Explorer", CFrame = CFrame.new(0, 0, 0) })
local humanoid = model:FindFirstChildWhichIsA("Humanoid") :: Humanoid
local root = model:FindFirstChild("HumanoidRootPart") :: BasePart
humanoid.WalkSpeed = 6
CharacterService:SetImportant(model, true) -- step every tick, however far the camera is
humanoid.StateChanged:Connect(function(old: string, new: string)
	print(`state {old} -> {new}`)
end)

local lease = CharacterService:AcquireDriver(model, "Bot")
assert(lease ~= nil, "a fresh character takes a lease")
local start = root.Position
local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	-- A driver repeats its intent: one that stops writing stops steering.
	CharacterService:SetIntent(model, lease, Vector3.new(1, 0, 0), ticks == 30)
	if ticks == 100 then
		local fidelity = CharacterService:GetFidelity(model)
		print(`driver {CharacterService:GetDriver(model)}, tier {fidelity.Tier} ({fidelity.Reason})`)
		print(`walked {(root.Position - start).Magnitude} m, grounded {humanoid.Grounded}`)
	end
end)
