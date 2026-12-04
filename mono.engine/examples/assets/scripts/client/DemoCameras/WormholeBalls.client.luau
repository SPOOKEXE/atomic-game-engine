--!strict
-- Client half of WormholeBalls.luau: two views at once. The screen shows
-- room A's launch row, where balls go into the mouths; an inset in the upper
-- right shows room B's arrival row, where they come out. E cycles the main
-- view between room A's row, room B's row and a low view along the mouths.
--
-- The inset is a ViewportFrame, which draws only its own WorldModel, so it
-- holds a copy of room B (floor, a slab per mouth) and a pool of ball copies
-- moved onto the real balls in room B each frame. The mouths' lenses draw in
-- it too, from the world's lighting.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local ROOM_B_OFFSET = Vector3.new(400, 0, 0)
local ROW = Vector3.new(20, 4, 0)
local VIEWS = {
	CFrame.lookAt(ROW + Vector3.new(-6, 9, -22), ROW),
	CFrame.lookAt(ROW + ROOM_B_OFFSET + Vector3.new(6, 9, 22), ROW + ROOM_B_OFFSET),
	CFrame.lookAt(ROW + Vector3.new(-32, 0.5, -3), ROW + Vector3.new(0, 0, -3)),
}
-- Nearer room B's row than its main view, so arrivals read in the inset.
local INSET_VIEW = CFrame.lookAt(ROW + ROOM_B_OFFSET + Vector3.new(4, 5, 13), ROW + ROOM_B_OFFSET + Vector3.new(0, 0, 2))

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 60
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable

local viewIndex = 1
view.CFrame = VIEWS[viewIndex]

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or input.KeyCode ~= Enum.KeyCode.E then
		return
	end
	viewIndex = viewIndex % #VIEWS + 1
	view.CFrame = VIEWS[viewIndex]
end)

local player = Players.LocalPlayer
if player == nil then
	return
end
local playerGui = player:WaitForChild("PlayerGui", 10)
if playerGui == nil then
	return
end

local screen = Instance.new("ScreenGui")
screen.Name = "RoomBInset"
screen.Parent = playerGui

local inset = Instance.new("ViewportFrame")
inset.Name = "RoomB"
inset.AnchorPoint = Vector2.new(1, 0)
inset.Position = UDim2.new(1, -12, 0, 12)
inset.Size = UDim2.new(0.38, 0, 0.38, 0)
inset.BackgroundColor3 = Color3.fromRGB(20, 22, 30)
inset.BorderSizePixel = 0
inset.Ambient = Color3.fromRGB(150, 150, 160)
inset.LightColor = Color3.fromRGB(255, 245, 230)
inset.LightDirection = Vector3.new(-1, -2, -1)
-- The ball copies move every frame.
inset.UpdateMode = Enum.ViewportUpdateMode.EveryFrame
inset.Parent = screen

local stroke = Instance.new("UIStroke")
stroke.Color = Color3.fromRGB(90, 120, 230)
stroke.Thickness = 2
stroke.Parent = inset

local room = Instance.new("WorldModel")
room.Name = "RoomBCopy"
room.Parent = inset

local insetCamera = Instance.new("Camera")
insetCamera.Name = "InsetCamera"
insetCamera.FieldOfView = 60
insetCamera.CFrame = INSET_VIEW
insetCamera.Parent = room
inset.CurrentCamera = insetCamera

local floorB = workspace:WaitForChild("FloorB", 10)
if floorB ~= nil and floorB:IsA("BasePart") then
	local floor = Instance.new("Part")
	floor.Anchored = true
	floor.Size = floorB.Size
	floor.CFrame = floorB.CFrame
	floor.Color = floorB.Color
	floor.Parent = room
end

-- A thin dark slab where each mouth B stands, so arrivals are seen leaving
-- something. Mouths are named Mouth<Shape>B by the scene.
for _, child in workspace:GetChildren() do
	if child:IsA("Wormhole") and string.sub(child.Name, -1) == "B" then
		local marker = Instance.new("Part")
		marker.Anchored = true
		marker.Size = Vector3.new(3.4, 3.4, 0.05)
		marker.CFrame = child.CFrame
		marker.Color = Color3.fromRGB(30, 30, 40)
		marker.Transparency = 0.4
		marker.Parent = room
	end
end

-- A fixed pool of ball copies made up front, each lent to a real ball while
-- it is in room B and hidden otherwise.
local POOL = 96
local pool: {BasePart} = {}
for index = 1, POOL do
	local copy = Instance.new("MeshPart")
	copy.Name = `BallCopy{index}`
	copy.Anchored = true
	copy.MeshId = "engine.Sphere"
	-- Three times a ball's size, so it reads at the inset's scale.
	copy.Size = Vector3.new(0.9, 0.9, 0.9)
	copy.Transparency = 1
	copy.CFrame = INSET_VIEW
	copy.Parent = room
	table.insert(pool, copy)
end

RunService.Heartbeat:Connect(function()
	local used = 0
	for _, child in workspace:GetChildren() do
		if used < POOL and child:IsA("BasePart") and string.sub(child.Name, 1, 4) == "Ball"
			and child.Position.X > ROOM_B_OFFSET.X / 2 then
			used += 1
			local copy = pool[used]
			copy.CFrame = child.CFrame
			copy.Color = child.Color
			copy.Transparency = 0
		end
	end
	for index = used + 1, POOL do
		pool[index].Transparency = 1
	end
end)
