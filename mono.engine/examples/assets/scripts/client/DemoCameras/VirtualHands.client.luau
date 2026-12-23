--!strict
-- The client half of VirtualHands.luau: the camera, the two devices and what they show.

local VirtualDeviceService = game:GetService("VirtualDeviceService")

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
camera.CFrame = frame
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

-- --- the device ------------------------------------------------------------------

local POINTS = 21
local Kind = Enum.VirtualDeviceValueType

local schema: { [string]: VirtualDeviceFieldSchema } = {
	Tracked = { Type = Kind.Boolean, Default = false },
	Confidence = { Type = Kind.Scalar, Default = 0, Min = 0, Max = 1, Optional = true },
	Pinch = { Type = Kind.Scalar, Default = 0, Min = 0, Max = 1, Optional = true },
	Pinched = { Type = Kind.Boolean, Default = false, Optional = true },
}
for point = 1, POINTS do
	schema[`Point{point}`] = { Type = Kind.Vector3, Optional = true, Units = "metres", Space = "hand" }
end
local hands = VirtualDeviceService:DefineDevice("TrackedHand", Enum.VirtualDeviceDefinitions.Multiple, schema)

-- The tracker counts y down the picture and z away from the camera. The stage has y up
-- and z toward the viewer.
local function readHand(raw: any): { [string]: any }?
	local sample: { [string]: any } = { Tracked = raw.tracked }
	if raw.tracked then
		sample.Confidence = raw.confidence
		sample.Pinch = raw.pinch
		for point = 1, POINTS do
			local at = raw.landmarks[point]
			sample[`Point{point}`] = Vector3.new(at[1], -at[2], -at[3])
		end
	end
	return sample
end

-- --- what a hand shows -----------------------------------------------------------

-- A hand is about 20 centimetres long, and on the stage three metres.
local SCALE = 15
local LIT = Color3.fromRGB(250, 214, 110)
local DARK = Color3.fromRGB(70, 66, 58)

local function showHand(side: string, source: string, middle: Vector3, colour: Color3)
	local folder = Instance.new("Folder")
	folder.Name = side .. "Hand"
	folder.Parent = workspace

	local balls: { Part } = {}
	for point = 1, POINTS do
		local ball = Instance.new("Part")
		ball.Name = `Point{point}`
		ball.Shape = Enum.PartType.Ball
		ball.Size = Vector3.one * (if point == 1 then 0.4 else 0.26)
		ball.Color = colour
		ball.Anchored = true
		ball.CanCollide = false
		ball.Transparency = 1
		ball.Position = middle
		ball.Parent = folder
		balls[point] = ball
	end
	local lamp = Instance.new("Part")
	lamp.Name = "Lamp"
	lamp.Shape = Enum.PartType.Ball
	lamp.Size = Vector3.one
	lamp.Position = middle + Vector3.new(0, 3.4, -1.5)
	lamp.Color = DARK
	lamp.Anchored = true
	lamp.CanCollide = false
	lamp.Parent = folder
	folder:SetAttribute("Pinches", 0)

	local device = hands:CreateDevice(side, {
		ExternalSource = source,
		StaleAfterTicks = 30,
		Profile = {
			Name = "Pinch",
			Fields = { Pinched = { From = "Pinch", Press = 0.8, Release = 0.6 } },
		},
	})
	device.PreprocessData = readHand

	device.OnDataReceived:Connect(function(sample)
		if sample.Tracked then
			for point, ball in balls do
				ball.Position = middle + sample[`Point{point}`] * SCALE
			end
		end
	end)
	device.OnValueChanged:Connect(function(field, value)
		if field == "Tracked" then
			for _, ball in balls do
				ball.Transparency = if value then 0 else 1
			end
		elseif field == "Pinched" then
			lamp.Color = if value then LIT else DARK
			lamp.Material = if value then Enum.Material.Neon else Enum.Material.Plastic
			if value then
				folder:SetAttribute("Pinches", (folder:GetAttribute("Pinches") :: number) + 1)
			end
		end
	end)
	device.OnError:Connect(function(problem)
		warn(`{side} hand: {problem.Reason}: {problem.Message}`)
	end)
end

showHand("Left", "hand.left", Vector3.new(-3, 3, 0), Color3.fromRGB(96, 165, 250))
showHand("Right", "hand.right", Vector3.new(3, 3, 0), Color3.fromRGB(244, 114, 182))
