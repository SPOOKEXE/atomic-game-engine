--!strict
-- The player's half of the storm demos: the buttons at the side, the figures at the top, the sound and
-- the lightning. A demo says which buttons there are; each asks the server, and shows what the server
-- then says. H hides the panel.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Bolts = require(script.Bolts)
local Names = require(script.Names)
local Sounds = require(script.Sounds)
local Widgets = require((script.Parent :: any).DemoPanel)

local StormView = {}

-- One row of the panel. `Key` is what it asks the server for, and the attribute it shows.
export type Row = {
	Kind: string,
	Key: string,
	Label: string?,
	Hint: string?,
	Choices: { string }?,
	Columns: number?,
	Low: number?,
	High: number?,
	Write: ((value: number) -> string)?,
}
export type Section = { Name: string, Open: boolean, Rows: { Row } }
export type Figure = { Label: string, Read: (state: Instance) -> string }
export type Layout = { Title: string, Sections: { Section }, Figures: { Figure } }

local WIDE, MARGIN = 268, 8
-- Seconds between two looks at the state, and between two askings while a slider moves.
local LOOK, ASK = 0.1, 0.06

local function number(state: Instance, key: string): number
	local value = state:GetAttribute(key)
	return if type(value) == "number" then value else 0
end
StormView.Number = number

-- The figures every storm demo shows.
StormView.Wind = {
	Label = "Wind",
	Read = function(state: Instance): string
		local wind = state:GetAttribute("Wind")
		local speed = if typeof(wind) == "Vector3" then wind.Magnitude else 0
		return string.format("%3.0f m/s  %3.0f km/h", speed, speed * 3.6)
	end,
} :: Figure
StormView.Clock = {
	Label = "Time",
	Read = function(state: Instance): string
		local hour = number(state, "Hour")
		return string.format("%02d:%02d", math.floor(hour), math.floor(hour % 1 * 60))
	end,
} :: Figure

-- How far over somebody who lies down the camera looks, in metres.
local EYE_LIFT = 4

-- Follows the local player's character with the default camera from the moment there is one.
local function follow()
	local shot = script.Parent :: Instance
	local camera = Instance.new("Camera")
	camera.Name = "Storm Camera"
	local first = shot:GetAttribute("CFrame")
	if typeof(first) == "CFrame" then
		camera.CFrame = first
	end
	camera.FieldOfView = 70
	camera.FarPlaneZ = 14000
	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	camera.CameraType = Enum.CameraType.Scriptable
	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = shot
	-- A picture taken without a player keeps the first view.
	if shot:GetAttribute("Still") == true then
		return
	end
	local on: Instance? = nil
	RunService.Heartbeat:Connect(function()
		local player = Players.LocalPlayer :: Player?
		local character = player and player.Character
		local humanoid = character and character:FindFirstChild("Humanoid") :: Humanoid?
		local root = character and character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if humanoid == nil or root == nil or character == on then
			return
		end
		on = character
		local ahead = root.CFrame.LookVector
		camera.CFrame = CFrame.lookAt(root.Position - ahead * 15 + Vector3.new(0, 5, 0), root.Position + ahead * 20 + Vector3.new(0, 11, 0))
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
	end)

	-- Somebody whom the wind threw down lies in the grass, and the camera behind them would too. So it
	-- follows a point over them until they stand again.
	local eye = Instance.new("Part")
	eye.Name = "Storm eye"
	eye.Size = Vector3.one * 0.2
	eye.Transparency = 1
	eye.Anchored, eye.CanCollide, eye.CanQuery, eye.CanTouch, eye.CastShadow = true, false, false, false, false
	eye.Parent = workspace
	local lift = 0
	RunService:BindToRenderStep("StormEye", Enum.RenderPriority.Input, function(delta: number)
		local character = on :: Model?
		local ragdoll = character and character:FindFirstChildOfClass("RagdollController") :: RagdollController?
		local humanoid = character and character:FindFirstChildOfClass("Humanoid") :: Humanoid?
		local root = character and character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if ragdoll == nil or humanoid == nil or root == nil then
			return
		end
		lift = math.clamp(lift + (if ragdoll.Limp then delta else -delta) * 8, 0, EYE_LIFT)
		if lift > 0 then
			eye.CFrame = CFrame.new(root:GetRenderCFrame().Position + Vector3.new(0, lift, 0))
		end
		local subject: Instance = if lift > 0 then eye else humanoid
		if camera.CameraSubject ~= subject then
			camera.CameraSubject = subject
		end
	end)
end

type Shown = { Key: string, Show: (value: any) -> () }

local function draw(layout: Layout, state: Instance, control: RemoteEvent, playerGui: Instance)
	Widgets.ForTouch(UserInputService.TouchEnabled)
	local shown: { Shown } = {}
	-- What a slider was put at and the server has not answered yet.
	local asked: { [string]: { Value: any, Until: number } } = {}
	local waiting: { [string]: any } = {}
	local clock, looked, sent = 0, 0, 0

	local screen = Instance.new("ScreenGui")
	screen.Name = "StormPanel"
	screen.ResetOnSpawn = false
	screen.DisplayOrder = 20

	local head, foot = Widgets.ROW + 4, Widgets.ROW + 6
	local figures = #layout.Figures * 16 + 8
	local panel = Instance.new("Frame")
	panel.Name = "Panel"
	-- The pointer stops here, so a drag on the panel does not turn the camera.
	panel.Active = true
	panel.BackgroundColor3 = Widgets.BACK
	panel.BackgroundTransparency = 0.12
	panel.BorderSizePixel = 1
	panel.BorderColor3 = Widgets.LINE
	panel.AnchorPoint = Vector2.new(1, 0)
	panel.Position = UDim2.new(1, -MARGIN, 0, MARGIN)
	panel.ClipsDescendants = true
	panel.Parent = screen

	local title = Widgets.Label(panel, layout.Title, 14, Widgets.TEXT)
	title.Font = Enum.Font.Bold
	title.Position = UDim2.fromOffset(10, 0)
	title.Size = UDim2.new(1, -120, 0, head)
	local fold = Widgets.Button(panel, "Fold", "")
	fold.BackgroundTransparency = 1
	fold.AnchorPoint = Vector2.new(1, 0)
	fold.Position = UDim2.new(1, 0, 0, 0)
	fold.Size = UDim2.fromOffset(70, head)
	fold.TextColor3 = Widgets.ACCENT
	fold.TextSize = 12
	Widgets.Line(panel, UDim2.fromOffset(0, head), UDim2.new(1, 0, 0, 1))

	local lines: { { Read: (Instance) -> string, Text: TextLabel } } = {}
	for index, figure in layout.Figures do
		local y = head + 5 + (index - 1) * 16
		local name = Widgets.Label(panel, figure.Label, 12, Widgets.MUTED)
		name.Position = UDim2.fromOffset(10, y)
		name.Size = UDim2.fromOffset(90, 16)
		local text = Widgets.Label(panel, "", 12, Widgets.TEXT)
		text.Name = figure.Label
		text.Font = Enum.Font.Code
		text.TextXAlignment = Enum.TextXAlignment.Right
		text.Position = UDim2.fromOffset(90, y)
		text.Size = UDim2.new(1, -100, 0, 16)
		table.insert(lines, { Read = figure.Read, Text = text })
	end

	local rows = Instance.new("ScrollingFrame")
	rows.Name = "List"
	rows.BackgroundTransparency = 1
	rows.BorderSizePixel = 0
	rows.Position = UDim2.fromOffset(0, head + figures + 1)
	rows.Size = UDim2.new(1, 0, 1, -head - figures - foot - 2)
	rows.CanvasSize = UDim2.new()
	rows.AutomaticCanvasSize = Enum.AutomaticSize.Y
	rows.ScrollingDirection = Enum.ScrollingDirection.Y
	rows.ScrollBarThickness = 4
	rows.ScrollBarImageColor3 = Widgets.DIM
	rows.Selectable = false
	rows.Active = true
	rows.Parent = panel
	Widgets.Stack(rows)

	for index, section in layout.Sections do
		local place = Widgets.Section(rows, section.Name, section.Open);
		(place.Parent :: Frame).LayoutOrder = index
		for order, row in section.Rows do
			local key = row.Key
			local made: Widgets.Row
			if row.Kind == "grid" then
				made = Widgets.Grid(place, key, row.Choices or {}, row.Columns or 2, function(value: string)
					control:FireServer(key, value)
				end)
			elseif row.Kind == "switch" then
				made = Widgets.Switch(place, key, row.Label or key, row.Hint, function(value: boolean)
					control:FireServer(key, value)
				end)
			else
				local write = row.Write or tostring
				made = Widgets.Slider(place, key, row.Label or key, row.Hint, row.Low or 0, row.High or 1, write :: any, function(value: number)
					waiting[key] = value
					asked[key] = { Value = value, Until = clock + 0.5 }
				end)
			end
			made.Frame.LayoutOrder = order
			table.insert(shown, {
				Key = key,
				Show = function(value: any)
					made.Show(value, true)
				end,
			})
		end
	end

	local reset = Widgets.Button(panel, "Reset", "Reset scene")
	reset.AnchorPoint = Vector2.new(0, 1)
	reset.Position = UDim2.fromScale(0, 1)
	reset.Size = UDim2.new(1, 0, 0, foot - 1)
	reset.TextColor3 = Widgets.ACCENT
	Widgets.Line(panel, UDim2.new(0, 0, 1, -foot), UDim2.new(1, 0, 0, 1))
	reset.Activated:Connect(function()
		control:FireServer("Reset")
	end)

	local function refresh()
		for _, line in shown do
			local value: any = state:GetAttribute(line.Key)
			local hoped = asked[line.Key]
			if hoped ~= nil then
				if clock > hoped.Until then
					asked[line.Key] = nil
				else
					value = hoped.Value
				end
			end
			if value ~= nil then
				line.Show(value)
			end
		end
		for _, line in lines do
			line.Text.Text = line.Read(state)
		end
	end

	-- A small touch screen starts with the picture and a head to open the panel by.
	local folded = UserInputService.TouchEnabled
	local function fit()
		rows.Visible, reset.Visible = not folded, not folded
		fold.Text = if folded then "Show (H)" else "Hide (H)"
		panel.Size = if folded then UDim2.fromOffset(WIDE, head + figures) else UDim2.new(0, WIDE, 1, -2 * MARGIN)
	end
	local function flip()
		folded = not folded
		fit()
	end
	fit()
	fold.Activated:Connect(flip)
	UserInputService.InputBegan:Connect(function(input: InputObject, handled: boolean)
		if not handled and input.KeyCode == Enum.KeyCode.H then
			flip()
		end
	end)
	screen.Parent = playerGui
	refresh()

	RunService.RenderStepped:Connect(function(delta: number)
		clock += delta
		if clock - sent >= ASK and next(waiting) ~= nil then
			sent = clock
			for key, value in waiting do
				control:FireServer(key, value)
			end
			table.clear(waiting)
		end
		if clock - looked >= LOOK then
			looked = clock
			refresh()
		end
	end)
end

-- Starts the camera, the panel, the sounds and the lightning.
function StormView.Start(layout: Layout)
	follow()
	local state = ReplicatedStorage:WaitForChild(Names.STATE, 60)
	local control = ReplicatedStorage:WaitForChild(Names.CONTROL, 60) :: RemoteEvent?
	local strike = ReplicatedStorage:WaitForChild(Names.STRIKE, 60) :: RemoteEvent?
	assert(state ~= nil and control ~= nil and strike ~= nil, "the storm did not arrive")
	Sounds.Start(state)
	strike.OnClientEvent:Connect(function(at: any, seed: any)
		if typeof(at) == "Vector3" and type(seed) == "number" then
			Bolts.Strike(at, seed)
			Sounds.Thunder(at)
		end
	end)
	local player = Players.LocalPlayer :: Player?
	local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
	if playerGui ~= nil and (script.Parent :: Instance):GetAttribute("Panel") ~= false then
		draw(layout, state, control, playerGui)
	end
end

return StormView
