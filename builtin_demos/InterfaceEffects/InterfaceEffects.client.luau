--!strict
-- The Interface Effects companion: the camera, and what moves and bursts on the
-- player's own copy of the reward screen.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

local place = script:GetAttribute("CFrame")
if typeof(place) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
camera.CFrame = place
local fieldOfView = script:GetAttribute("FieldOfView")
if type(fieldOfView) == "number" then
	camera.FieldOfView = fieldOfView
end
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue", script)
published.Name = "PublishedCamera"
published.Value = camera

local player = Players.LocalPlayer
if player == nil then
	return
end
local function child(parent: Instance, which: string): Instance
	local found = parent:WaitForChild(which, 10)
	assert(found ~= nil, which .. " did not arrive")
	return found :: Instance
end

local screen = child(child(player, "PlayerGui"), "RewardScreen")
local card = child(screen, "Card") :: Frame
local prize = child(card, "Prize") :: ImageLabel
local cord = child(child(screen, "Fuse"), "Cord") :: Frame
local halo = child(child(screen, "Ready"), "Halo") :: ParticleEmitter2D
local nib = child(child(screen, "Letter"), "Nib") :: Frame
local ink = child(nib, "Ink") :: ParticleEmitter2D
local purse = child(screen, "Purse") :: Frame
local sum = child(purse, "Sum") :: TextLabel
local pay = child(purse, "Pay") :: ParticleEmitter2D
local flying = child(screen, "Flying") :: Frame
local confetti: { ParticleEmitter2D } = {}
for index = 1, 4 do
	table.insert(confetti, child(card, "Confetti" .. tostring(index)) :: ParticleEmitter2D)
end

-- A chest opens when the fuse is through, and its coin sets out a moment after.
local BURN = 5
local FLIGHT = 0.75
local burning, coin, ready, pen = 0, -1, 0, 0
local purseHolds = 1240

local function open()
	for _, paper in confetti do
		paper:Emit(28)
	end
	coin = -0.5
end

RunService.Heartbeat:Connect(function(delta: number)
	if burning == 0 then
		open()
	end
	burning += delta
	if burning >= BURN then
		burning = 0
	end
	cord.Size = UDim2.new(1 - burning / BURN, 0, 1, 0)

	-- The stone jumps as the chest opens and settles.
	local since = burning
	local jump = 1 + 0.35 * math.exp(-since * 5) * math.cos(since * 16)
	prize.Size = UDim2.new(0, 124 * jump, 0, 124 * jump)

	ready += delta
	if ready >= 1.6 then
		ready -= 1.6
		halo:Emit(34)
	end

	if coin > -1 then
		coin += delta
		local along = math.clamp(coin / FLIGHT, 0, 1)
		flying.Visible = coin > 0 and along < 1
		-- From the prize to the purse, up and over.
		local from = card.AbsolutePosition + card.AbsoluteSize * Vector2.new(0.5, 0.44)
		local to = purse.AbsolutePosition + Vector2.new(20, 20)
		local eased = along * along * (3 - 2 * along)
		local at = from:Lerp(to, eased) + Vector2.new(0, -130 * math.sin(eased * math.pi))
		flying.Position = UDim2.new(0, at.X, 0, at.Y)
		if along >= 1 then
			coin = -1
			pay:Emit(30)
			purseHolds += 25
			sum.Text = `{purseHolds // 1000},{string.format("%03d", purseHolds % 1000)}`
		end
	end

	-- Loops along a line, then back to the start of the next with the nib off the
	-- paper, or the way back would be drawn too.
	pen = (pen + delta * 0.28) % 3
	local line, along = math.floor(pen), pen % 1
	ink.Enabled = along > 0.04 and along < 0.98
	local loop = along * 46
	nib.Position = UDim2.new(
		0,
		24 + along * 190 + 7 * math.cos(loop),
		0,
		34 + line * 34 + (8 + 4 * math.sin(along * 17)) * math.sin(loop)
	)
end)
