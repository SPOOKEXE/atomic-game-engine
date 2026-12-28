--!strict
-- Client half of Fireworks.luau: the free-fly camera and the keys. Space
-- launches the selected preset, 1 to 6 select it, arrows move the rack, C
-- clears. WASD with Q and E down and up flies along the view, Shift boosts,
-- R resets, and V cycles the fixed views. Keys
-- that change the shared show go through the FireworksControl remote; the
-- camera and HUD are this client's alone.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local HOME = CFrame.lookAt(Vector3.new(24, 10, 72), Vector3.new(0, 36, 0))
local VIEWS = {
	HOME,
	CFrame.lookAt(Vector3.new(10, 3, 18), Vector3.new(0, 2, 0)),
	CFrame.lookAt(Vector3.new(24, 48, 30), Vector3.new(0, 52, 0)),
	CFrame.lookAt(Vector3.new(-30, 12, 34), Vector3.new(0, 30, 0)),
}

local view = Instance.new("Camera")
view.Name = "Viewer"
view.FieldOfView = 55
view.FarPlaneZ = 2000
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
view.CFrame = VIEWS[1]

local viewIndex = 1
local remote = game:GetService("ReplicatedStorage"):WaitForChild("FireworksControl", 10) :: RemoteEvent?

local function send(payload: string)
	if remote ~= nil then
		remote:FireServer(payload)
	end
end

local PRESET_KEYS = { Enum.KeyCode.One, Enum.KeyCode.Two, Enum.KeyCode.Three, Enum.KeyCode.Four, Enum.KeyCode.Five, Enum.KeyCode.Six }

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local key = input.KeyCode
	if key == Enum.KeyCode.Space then
		send("Launch")
	elseif key == Enum.KeyCode.C then
		send("Clear")
	elseif key == Enum.KeyCode.V then
		viewIndex = viewIndex % #VIEWS + 1
		view.CFrame = VIEWS[viewIndex]
	elseif key == Enum.KeyCode.R then
		viewIndex = 1
		view.CFrame = HOME
	else
		for index, presetKey in PRESET_KEYS do
			if key == presetKey then
				send(`Preset{index}`)
				break
			end
		end
	end
end)

local MOVE_STEP = 3
local function stepFor(key: Enum_KeyCode): Vector3?
	local ahead = view.CFrame.LookVector
	ahead = Vector3.new(ahead.X, 0, ahead.Z)
	if ahead.Magnitude < 0.01 then
		return nil
	end
	local forward = ahead.Unit
	local flatRight = Vector3.new(view.CFrame.RightVector.X, 0, view.CFrame.RightVector.Z)
	if flatRight.Magnitude < 0.01 then
		return nil
	end
	local right = flatRight.Unit
	if key == Enum.KeyCode.Left then
		return -right * MOVE_STEP
	elseif key == Enum.KeyCode.Right then
		return right * MOVE_STEP
	elseif key == Enum.KeyCode.Up then
		return forward * MOVE_STEP
	elseif key == Enum.KeyCode.Down then
		return -forward * MOVE_STEP
	end
	return nil
end

local function held(key: Enum_KeyCode): boolean
	return UserInputService:IsKeyDown(key)
end

RunService.Heartbeat:Connect(function(delta: number)
	local boost = if held(Enum.KeyCode.LeftShift) or held(Enum.KeyCode.RightShift) then 2.5 else 1
	local speed = 14 * boost * delta
	local basis = view.CFrame
	local move = Vector3.zero
	if held(Enum.KeyCode.W) then
		move += basis.LookVector
	end
	if held(Enum.KeyCode.S) then
		move -= basis.LookVector
	end
	if held(Enum.KeyCode.D) then
		move += basis.RightVector
	end
	if held(Enum.KeyCode.A) then
		move -= basis.RightVector
	end
	if held(Enum.KeyCode.E) then
		move += Vector3.new(0, 1, 0)
	end
	if held(Enum.KeyCode.Q) then
		move -= Vector3.new(0, 1, 0)
	end
	if move.Magnitude > 0.01 then
		view.CFrame = CFrame.new(basis.Position + move.Unit * speed) * (basis - basis.Position)
	end
end)

-- Arrow keys move the rack. They are one-shot steps, sent on the press the
-- InputBegan handler above already sees, through the same remote.
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local step = stepFor(input.KeyCode)
	if step ~= nil then
		send(string.format("Move=%.2f,%.2f", step.X, step.Z))
	end
end)

-- --- HUD ---------------------------------------------------------------------

local player = Players.LocalPlayer
local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
if playerGui == nil then
	return
end

local screen = Instance.new("ScreenGui")
screen.Name = "Fireworks"
screen.Parent = playerGui
local panel = Instance.new("Frame")
panel.BackgroundColor3 = Color3.new(0, 0, 0)
panel.BackgroundTransparency = 0.35
panel.BorderSizePixel = 0
panel.Position = UDim2.new(0, 12, 0, 12)
panel.Size = UDim2.new(0, 340, 0, 58)
panel.Parent = screen

local label = Instance.new("TextLabel")
label.BackgroundTransparency = 1
label.Position = UDim2.new(0, 8, 0, 4)
label.Size = UDim2.new(1, -16, 1, -8)
label.TextColor3 = Color3.new(0.9, 0.92, 1)
label.TextSize = 12
label.TextXAlignment = Enum.TextXAlignment.Left
label.TextYAlignment = Enum.TextYAlignment.Top
label.Parent = panel

local function refresh()
	local preset = workspace:GetAttribute("FireworksPreset")
	local shots = workspace:GetAttribute("FireworksShots")
	local stars = workspace:GetAttribute("FireworksStars")
	label.Text = string.format(
		"FIRE HAZARD / NIGHT FIELD\nSpace launch  1-6 preset  Arrows rack  C clear\nWASD fly  Q/E down/up  Shift boost  R reset  V view\n%s  -  %s shots, %s stars",
		if typeof(preset) == "string" then preset else "?",
		if typeof(shots) == "number" then tostring(shots) else "?",
		if typeof(stars) == "number" then tostring(stars) else "?"
	)
end
refresh()
workspace:GetAttributeChangedSignal("FireworksPreset"):Connect(refresh)
workspace:GetAttributeChangedSignal("FireworksShots"):Connect(refresh)
workspace:GetAttributeChangedSignal("FireworksStars"):Connect(refresh)
