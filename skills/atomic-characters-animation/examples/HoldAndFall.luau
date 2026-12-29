--!strict
-- A tool in the hand and a hat from attachments, then the character goes limp.

local CharacterService = game:GetService("CharacterService")
local RunService = game:GetService("RunService")

local ground = Instance.new("Part")
ground.Anchored = true
ground.Size = Vector3.new(60, 1, 60)
ground.Position = Vector3.new(0, -0.5, 0)
ground.Parent = workspace

local model = CharacterService:CreateCharacter({ Name = "Holder" })
local humanoid = model:FindFirstChildWhichIsA("Humanoid") :: Humanoid

local function handle(owner: Instance, size: Vector3): Part
	local part = Instance.new("Part")
	part.Name = "Handle"
	part.Size = size
	part.CanCollide = false
	part.Parent = owner
	return part
end

local tool = Instance.new("Tool")
tool.Name = "Torch"
tool.ManualActivationOnly = true
handle(tool, Vector3.new(0.3, 2, 0.3))
tool.Activated:Connect(function()
	print("torch used")
end)
tool.Parent = model -- equipped: a direct child of the character

local hat = Instance.new("Accessory")
local brim = handle(hat, Vector3.new(1.4, 0.4, 1.4))
local onHat = Instance.new("Attachment")
onHat.Name = "HatAttachment"
onHat.Parent = brim
-- The character needs a point of the same name on a limb or on the root.
local onHead = Instance.new("Attachment")
onHead.Name = "HatAttachment"
onHead.Position = Vector3.new(0, 0.6, 0)
onHead.Parent = model:FindFirstChild("Head") :: Instance
print(`hat fitted: {humanoid:AddAccessory(hat)}`)

local ragdoll = Instance.new("RagdollController")
ragdoll.AutoRecover = false
ragdoll.Parent = model

local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks == 10 then
		tool:Activate()
		local held = tool:FindFirstChild("Handle") :: BasePart
		print(`torch held at height {held.Position.Y}`)
	elseif ticks == 30 then
		ragdoll.Active = true
	elseif ticks == 90 then
		print(`limp {ragdoll.Limp}, state {humanoid:GetState()}`)
		ragdoll.Active = false
	end
end)
