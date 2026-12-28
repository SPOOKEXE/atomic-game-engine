--!strict
-- The Decals companion: the camera, and every stamp. A stamp shows only on the
-- machine that made it, so the shots, the blasts and the footprints are made here.

local RunService = game:GetService("RunService")

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
camera.CFrame = frame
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

local anchor = workspace:WaitForChild("DecalAnchor", 10)
if anchor == nil then
	return
end
local function Template(which: string): ProjectedDecal
	return anchor:WaitForChild(which, 10) :: ProjectedDecal
end
local hole, soot, embers, boot = Template("Hole"), Template("Soot"), Template("Embers"), Template("Print")

local random = Random.new(12)
local MUZZLE = Vector3.new(0, 3.2, 12)

-- One round at a random target. `lookAt` out of the surface is where a decal faces.
local AIM = {
	{ At = Vector3.new(-10.5, 2.6, -4), Spread = 2 },
	{ At = Vector3.new(-5.2, 2.7, -4), Spread = 1.7 },
	{ At = Vector3.new(0.4, 2.7, -4), Spread = 2.3 },
	{ At = Vector3.new(7, 3, -4), Spread = 1.4 },
}
local function Shoot()
	local aim = AIM[random:NextInteger(1, #AIM)]
	local at = aim.At
		+ Vector3.new(random:NextNumber(-1, 1) * aim.Spread, random:NextNumber(-1, 1) * aim.Spread, 0)
	local hit = workspace:Raycast(MUZZLE, (at - MUZZLE).Unit * 60)
	if hit == nil then
		return
	end
	local part = hit.Instance
	if part:IsA("BasePart") then
		hole:Stamp(CFrame.lookAt(hit.Position, hit.Position + hit.Normal), part)
	end
end

local FLOOR = CFrame.Angles(math.pi / 2, 0, 0)
local BLASTS = { Vector3.new(1.5, 0, 1.5), Vector3.new(-2.2, 0, 3.4), Vector3.new(11, 0, 0) }
local function Blast(which: number)
	local place = CFrame.new(BLASTS[which % #BLASTS + 1]) * FLOOR
	soot:Stamp(place)
	embers:Stamp(place)
end

-- A walker nobody sees goes round an oval and leaves a print a stride.
local STRIDE = 0.95
local steps = 0
local function Step()
	steps += 1
	local along = steps * STRIDE / 2.7
	local at = Vector3.new(math.cos(along) * 3.4, 0, 6.2 + math.sin(along) * 1.9)
	local ahead = Vector3.new(-math.sin(along) * 3.4, 0, math.cos(along) * 1.9).Unit
	local side = Vector3.new(-ahead.Z, 0, ahead.X) * (if steps % 2 == 0 then 0.24 else -0.24)
	-- Facing up with the picture's top the way the walker goes.
	boot:Stamp(CFrame.lookAt(at + side, at + side + Vector3.yAxis, ahead))
end

local shots, blasts, strides = 0, 1.2, 0
local blasted = 0
RunService.Heartbeat:Connect(function(delta: number)
	shots += delta * 26
	while shots >= 1 do
		shots -= 1
		Shoot()
	end
	blasts += delta
	if blasts >= 2.4 then
		blasts -= 2.4
		Blast(blasted)
		blasted += 1
	end
	strides += delta
	if strides >= 0.42 then
		strides -= 0.42
		Step()
	end
end)
