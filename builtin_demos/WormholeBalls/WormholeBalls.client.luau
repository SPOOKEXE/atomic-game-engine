--!strict
-- Client half of WormholeBalls.luau: two views at once. The screen shows
-- room A's launch row, where balls go into the mouths; an inset in the upper
-- right shows room B's arrival row, where they come out. E cycles the main
-- view between room A's row, room B's row and a low view along the mouths.
--
-- The inset is a ViewportFrame, which draws only its own WorldModel, so it
-- holds a copy of room B's floor and a copy of every ball in room B, moved
-- onto it each frame (RenderStepped). The mouths' lenses draw in it too,
-- from the world's lighting.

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
-- Above and in front of room B's row, looking down on the ground balls cross
-- after they leave the mouths.
local INSET_VIEW = CFrame.lookAt(ROW + ROOM_B_OFFSET + Vector3.new(0, 26, 40), ROW + ROOM_B_OFFSET + Vector3.new(0, 0, 12))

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
insetCamera.FieldOfView = 70
insetCamera.CFrame = INSET_VIEW
insetCamera.Parent = room
inset.CurrentCamera = insetCamera

local floorB = workspace:WaitForChild("FloorB", 10)
if floorB ~= nil and floorB:IsA("BasePart") then
	local source = floorB :: BasePart
	local floor = Instance.new("Part") :: Part
	floor.Anchored = true
	floor.Size = source.Size
	floor.CFrame = source.CFrame
	floor.Color = source.Color
	floor.Parent = room
end

-- One copy per real ball while it is in room B, moved onto it every frame.
local copies: {[BasePart]: Part} = {}
RunService.RenderStepped:Connect(function()
	for ball, copy in copies do
		if ball.Parent == nil or ball.Position.X < ROOM_B_OFFSET.X / 2 then
			copy:Destroy()
			copies[ball] = nil
		end
	end
	for _, child in workspace:GetChildren() do
		if not child:IsA("BasePart") or string.sub(child.Name, 1, 4) ~= "Ball" then
			continue
		end
		local ball = child :: BasePart
		if ball.Position.X < ROOM_B_OFFSET.X / 2 then
			continue
		end
		local copy = copies[ball]
		if copy == nil then
			local made = Instance.new("Part") :: Part
			made.Anchored = true
			made.Shape = Enum.PartType.Ball
			-- Four times a ball's size, so it reads at the inset's scale.
			made.Size = ball.Size * 4
			made.Color = ball.Color
			made.Parent = room
			copies[ball] = made
			copy = made
		end
		(copy :: Part).CFrame = ball.CFrame
	end
end)
