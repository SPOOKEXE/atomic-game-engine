--!strict
-- The viewer's half of Fireworks.luau: a camera that flies, the keys and one line of text.
--
-- Hold the right mouse button to look, W A S D and Q E fly, Shift is faster, V goes from one
-- place to watch from to the next and R back to the first. Space, 1 to 9 and 0, [ and ], F, L,
-- C and the arrow keys ask the server, which has the show.
--
-- For a picture: the attributes Eye and Aim, three numbers with spaces between, and Lens in
-- degrees put the camera somewhere, and Still takes the text away.

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local VIEWS = {
	CFrame.lookAt(Vector3.new(12, 2, 90), Vector3.new(1, 36.5, 0)),
	CFrame.lookAt(Vector3.new(0, 2, 36), Vector3.new(0, 38, 0)),
	CFrame.lookAt(Vector3.new(-62, 40, 60), Vector3.new(0, 50, 0)),
	CFrame.lookAt(Vector3.new(60, 6, 170), Vector3.new(0, 50, 0)),
}

local function Place(name: string): Vector3?
	local numbers: { number } = {}
	for number in string.gmatch(tostring(script:GetAttribute(name) or ""), "%-?[%d.]+") do
		table.insert(numbers, tonumber(number) or 0)
	end
	return if #numbers == 3 then Vector3.new(numbers[1], numbers[2], numbers[3]) else nil
end

local camera = Instance.new("Camera")
camera.Name = "Viewer"
camera.FieldOfView = tonumber(script:GetAttribute("Lens")) or 58
camera.FarPlaneZ = 2400
camera.CameraType = Enum.CameraType.Scriptable
camera.Parent = workspace
workspace.CurrentCamera = camera

local eye, turn, lift = Vector3.zero, 0, 0
local function Stand(view: CFrame)
	eye = view.Position
	local ahead = view.LookVector
	turn = math.atan2(-ahead.X, -ahead.Z)
	lift = math.asin(math.clamp(ahead.Y, -1, 1))
end
local watched = 1
local from, to = Place("Eye"), Place("Aim")
Stand(if from ~= nil and to ~= nil then CFrame.lookAt(from, to) else VIEWS[1])

local remote = ReplicatedStorage:WaitForChild("FireworksControl", 10) :: RemoteEvent?
local function Ask(what: string)
	if remote ~= nil then
		remote:FireServer(what)
	end
end

local ASKS: { [Enum_KeyCode]: string } = {
	[Enum.KeyCode.Space] = "Launch",
	[Enum.KeyCode.F] = "Finale",
	[Enum.KeyCode.C] = "Clear",
	[Enum.KeyCode.One] = "Preset1",
	[Enum.KeyCode.Two] = "Preset2",
	[Enum.KeyCode.Three] = "Preset3",
	[Enum.KeyCode.Four] = "Preset4",
	[Enum.KeyCode.Five] = "Preset5",
	[Enum.KeyCode.Six] = "Preset6",
	[Enum.KeyCode.Seven] = "Preset7",
	[Enum.KeyCode.Eight] = "Preset8",
	[Enum.KeyCode.Nine] = "Preset9",
	[Enum.KeyCode.Zero] = "Preset10",
	[Enum.KeyCode.LeftBracket] = "Previous",
	[Enum.KeyCode.RightBracket] = "Next",
	[Enum.KeyCode.L] = "Lights",
}
local STEPS: { [Enum_KeyCode]: Vector3 } = {
	[Enum.KeyCode.Left] = Vector3.new(-3, 0, 0),
	[Enum.KeyCode.Right] = Vector3.new(3, 0, 0),
	[Enum.KeyCode.Up] = Vector3.new(0, 0, -3),
	[Enum.KeyCode.Down] = Vector3.new(0, 0, 3),
}
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then
		return
	end
	local asked, step = ASKS[input.KeyCode], STEPS[input.KeyCode]
	if asked ~= nil then
		Ask(asked)
	elseif step ~= nil then
		-- Left is to the left of who watches.
		local moved = CFrame.Angles(0, turn, 0):VectorToWorldSpace(step)
		Ask(string.format("Move=%.2f,%.2f", moved.X, moved.Z))
	elseif input.KeyCode == Enum.KeyCode.V then
		watched = watched % #VIEWS + 1
		Stand(VIEWS[watched])
	elseif input.KeyCode == Enum.KeyCode.R then
		watched = 1
		Stand(VIEWS[1])
	end
end)
UserInputService.InputChanged:Connect(function(input: InputObject)
	if input.UserInputType == Enum.UserInputType.MouseMovement and UserInputService:IsMouseButtonPressed(Enum.UserInputType.MouseButton2) then
		turn -= input.Delta.X * 0.004
		lift = math.clamp(lift - input.Delta.Y * 0.004, -1.5, 1.5)
	end
end)

local FLY: { [Enum_KeyCode]: Vector3 } = {
	[Enum.KeyCode.W] = Vector3.new(0, 0, -1),
	[Enum.KeyCode.S] = Vector3.new(0, 0, 1),
	[Enum.KeyCode.A] = Vector3.new(-1, 0, 0),
	[Enum.KeyCode.D] = Vector3.new(1, 0, 0),
	[Enum.KeyCode.E] = Vector3.new(0, 1, 0),
	[Enum.KeyCode.Q] = Vector3.new(0, -1, 0),
}
RunService.RenderStepped:Connect(function(delta: number)
	local look = CFrame.Angles(0, turn, 0) * CFrame.Angles(lift, 0, 0)
	local way = Vector3.zero
	if UserInputService:GetFocusedTextBox() == nil then
		for key, along in FLY do
			if UserInputService:IsKeyDown(key) then
				way += along
			end
		end
	end
	if way.Magnitude > 0 then
		local fast = if UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) then 60 else 22
		eye += look:VectorToWorldSpace(way.Unit) * fast * delta
		eye = Vector3.new(eye.X, math.max(eye.Y, 0.6), eye.Z)
	end
	camera.CFrame = look + eye
end)

-- --- the line of text ----------------------------------------------------------

local player = Players.LocalPlayer
if player == nil then
	return
end
local gui = player:WaitForChild("PlayerGui", 30) :: Instance
if script:GetAttribute("Still") ~= nil then
	local chat = gui:WaitForChild("Chat", 5) :: ScreenGui?
	if chat ~= nil then
		chat.Enabled = false
	end
	return
end
local screen = Instance.new("ScreenGui")
screen.Name = "Fireworks"
screen.ResetOnSpawn = false
screen.Parent = gui
local line = Instance.new("TextLabel")
line.BackgroundTransparency = 1
line.AnchorPoint = Vector2.new(0, 1)
line.Position = UDim2.new(0, 12, 1, -10)
line.Size = UDim2.new(1, -24, 0, 16)
line.TextColor3 = Color3.fromRGB(161, 161, 170)
line.TextSize = 12
line.TextXAlignment = Enum.TextXAlignment.Left
line.Parent = screen
local function Tell()
	line.Text = `{workspace:GetAttribute("FireworksPreset")}    1-0 [ ] pick   Space launch   F finale   L lamps {if workspace:GetAttribute("FireworksLights") then "on" else "off"}   Arrows mortars   C clear   Right mouse look   WASD QE fly   V view   R reset`
end
Tell()
workspace:GetAttributeChangedSignal("FireworksPreset"):Connect(Tell)
workspace:GetAttributeChangedSignal("FireworksLights"):Connect(Tell)
