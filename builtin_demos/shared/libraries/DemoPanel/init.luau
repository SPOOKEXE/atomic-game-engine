--!strict
-- The rows of a demo's panel: a switch, a slider, a choice and a section that folds. Each has `Show`,
-- which draws a value and greys the row out where it does nothing, and tells `changed` what a
-- person picked. None of them takes a key, so a character walks while the panel is open.
local UserInputService = game:GetService("UserInputService")

local Widgets = {}

Widgets.BACK = Color3.fromRGB(10, 10, 10)
Widgets.LINE = Color3.fromRGB(39, 39, 42)
Widgets.TEXT = Color3.fromRGB(255, 255, 255)
Widgets.MUTED = Color3.fromRGB(150, 150, 160)
Widgets.DIM = Color3.fromRGB(82, 82, 91)
Widgets.ACCENT = Color3.fromRGB(255, 170, 64)

local PAD = 10
local HINT = 16
local touch = false
Widgets.ROW = 24

-- Rows made from here on are as high as a finger needs, or as a mouse does.
function Widgets.ForTouch(on: boolean)
	touch = on
	Widgets.ROW = if on then 36 else 24
end

export type Row = { Frame: GuiObject, Show: (value: any, usable: boolean) -> () }

function Widgets.Label(parent: Instance, text: string, size: number, colour: Color3): TextLabel
	local label = Instance.new("TextLabel")
	label.BackgroundTransparency = 1
	label.BorderSizePixel = 0
	label.Text = text
	label.TextSize = size
	label.TextColor3 = colour
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.TextTruncate = Enum.TextTruncate.AtEnd
	label.Parent = parent
	return label
end

function Widgets.Button(parent: Instance, name: string, text: string): TextButton
	local button = Instance.new("TextButton")
	button.Name = name
	button.AutoButtonColor = false
	-- Neither Enter nor a gamepad picks it while somebody plays.
	button.Selectable = false
	button.BackgroundColor3 = Widgets.BACK
	button.BorderSizePixel = 0
	button.Text = text
	button.TextSize = 13
	button.TextColor3 = Widgets.TEXT
	button.Parent = parent
	return button
end

local function frame(parent: Instance, name: string, height: number): Frame
	local made = Instance.new("Frame")
	made.Name = name
	made.BackgroundTransparency = 1
	made.BorderSizePixel = 0
	made.Size = UDim2.new(1, 0, 0, height)
	made.Parent = parent
	return made
end

function Widgets.Line(parent: Instance, position: UDim2, size: UDim2)
	local line = Instance.new("Frame")
	line.Name = "Line"
	line.BorderSizePixel = 0
	line.BackgroundColor3 = Widgets.LINE
	line.Position = position
	line.Size = size
	line.Parent = parent
end

local function hintUnder(parent: Instance, text: string?, y: number): number
	if text == nil then
		return y
	end
	local hint = Widgets.Label(parent, text, 12, Widgets.MUTED)
	hint.Name = "Hint"
	hint.Position = UDim2.fromOffset(PAD, y - 3)
	hint.Size = UDim2.new(1, -2 * PAD, 0, HINT)
	return y + HINT
end

function Widgets.Switch(parent: Instance, name: string, text: string, hint: string?, changed: (boolean) -> ()): Row
	local height = Widgets.ROW
	local row = frame(parent, name, hintUnder(parent, nil, height) + (if hint then HINT else 0))
	hintUnder(row, hint, height)
	local label = Widgets.Label(row, text, 13, Widgets.TEXT)
	label.Position = UDim2.fromOffset(PAD, 0)
	label.Size = UDim2.new(1, -70, 0, height)
	local box = Instance.new("Frame")
	box.Name = "Box"
	box.AnchorPoint = Vector2.new(1, 0.5)
	box.Position = UDim2.new(1, -PAD, 0, height / 2)
	box.Size = UDim2.fromOffset(28, 14)
	box.BackgroundColor3 = Widgets.BACK
	box.BorderSizePixel = 1
	box.BorderColor3 = Widgets.DIM
	box.Parent = row
	local knob = Instance.new("Frame")
	knob.Name = "Knob"
	knob.BorderSizePixel = 0
	knob.Size = UDim2.fromOffset(12, 12)
	knob.Position = UDim2.fromOffset(1, 1)
	knob.Parent = box
	local hit = Widgets.Button(row, "Hit", "")
	hit.BackgroundTransparency = 1
	hit.Size = UDim2.fromScale(1, 1)
	local on, able = false, true
	hit.Activated:Connect(function()
		if able then
			changed(not on)
		end
	end)
	return {
		Frame = row,
		Show = function(value: any, usable: boolean)
			on, able = value == true, usable
			label.TextColor3 = if usable then Widgets.TEXT else Widgets.DIM
			knob.Position = UDim2.fromOffset(if on then 15 else 1, 1)
			knob.BackgroundColor3 = if not usable then Widgets.DIM elseif on then Widgets.ACCENT else Widgets.MUTED
		end,
	}
end

-- The slider a pointer holds. A finger only takes it once it goes sideways, so the list scrolls
-- when a finger lands on a slider and goes up.
type Hold = { Input: InputObject, From: Vector3, Live: boolean, Move: (x: number) -> (), Done: () -> () }
local held: Hold? = nil

UserInputService.InputChanged:Connect(function(input: InputObject)
	local hold = held
	if hold == nil then
		return
	end
	local finger = hold.Input.UserInputType == Enum.UserInputType.Touch
	if finger and input ~= hold.Input or not finger and input.UserInputType ~= Enum.UserInputType.MouseMovement then
		return
	end
	if not hold.Live and math.abs(input.Position.X - hold.From.X) > 6 then
		hold.Live = true
	end
	if hold.Live then
		hold.Move(input.Position.X)
	end
end)
UserInputService.InputEnded:Connect(function(input: InputObject)
	local hold = held
	if hold == nil or input.UserInputType ~= hold.Input.UserInputType then
		return
	end
	held = nil
	-- A tap sets it where the finger was.
	if not hold.Live and (input.Position - hold.From).Magnitude < 6 then
		hold.Move(input.Position.X)
	end
	hold.Done()
end)

function Widgets.Slider(
	parent: Instance,
	name: string,
	text: string,
	hint: string?,
	low: number,
	high: number,
	write: (value: number) -> string,
	changed: (number) -> ()
): Row
	local height = Widgets.ROW - 4
	local bar = if touch then 20 else 14
	local row = frame(parent, name, height + bar + (if hint then HINT else 0) + 4)
	hintUnder(row, hint, height + bar + 1)
	local label = Widgets.Label(row, text, 13, Widgets.TEXT)
	label.Position = UDim2.fromOffset(PAD, 0)
	label.Size = UDim2.new(1, -90, 0, height)
	local figure = Widgets.Label(row, "", 12, Widgets.TEXT)
	figure.Name = "Value"
	figure.Font = Enum.Font.Code
	figure.TextXAlignment = Enum.TextXAlignment.Right
	figure.AnchorPoint = Vector2.new(1, 0)
	figure.Position = UDim2.new(1, -PAD, 0, 0)
	figure.Size = UDim2.fromOffset(76, height)
	local track = Instance.new("Frame")
	track.Name = "Track"
	track.BorderSizePixel = 0
	track.BackgroundColor3 = Widgets.LINE
	track.Position = UDim2.new(0, PAD + 4, 0, height + bar / 2 - 1)
	track.Size = UDim2.new(1, -2 * PAD - 8, 0, 2)
	track.Parent = row
	local fill = Instance.new("Frame")
	fill.Name = "Fill"
	fill.BorderSizePixel = 0
	fill.Size = UDim2.fromScale(0, 1)
	fill.Parent = track
	local knob = Instance.new("Frame")
	knob.Name = "Knob"
	knob.BorderSizePixel = 0
	knob.AnchorPoint = Vector2.new(0.5, 0.5)
	knob.Size = UDim2.fromOffset(8, if touch then 16 else 10)
	knob.Parent = track
	local hit = Widgets.Button(row, "Hit", "")
	hit.BackgroundTransparency = 1
	hit.Position = UDim2.fromOffset(0, height - 4)
	hit.Size = UDim2.new(1, 0, 0, bar + 6)

	local able, mine = true, false
	local function draw(value: number)
		local share = math.clamp((value - low) / (high - low), 0, 1)
		fill.Size = UDim2.fromScale(share, 1)
		knob.Position = UDim2.fromScale(share, 0.5)
		figure.Text = write(value)
		local colour = if able then Widgets.TEXT else Widgets.DIM
		label.TextColor3, figure.TextColor3, knob.BackgroundColor3 = colour, colour, colour
		fill.BackgroundColor3 = if able then Widgets.ACCENT else Widgets.DIM
	end
	local function move(x: number)
		local wide = track.AbsoluteSize.X
		if wide > 0 then
			local value = low + math.clamp((x - track.AbsolutePosition.X) / wide, 0, 1) * (high - low)
			draw(value)
			changed(value)
		end
	end
	hit.InputBegan:Connect(function(input: InputObject)
		local finger = input.UserInputType == Enum.UserInputType.Touch
		if not able or not finger and input.UserInputType ~= Enum.UserInputType.MouseButton1 then
			return
		end
		mine = true
		held = {
			Input = input,
			From = input.Position,
			Live = not finger,
			Move = move,
			Done = function()
				mine = false
			end,
		}
		if not finger then
			move(input.Position.X)
		end
	end)
	return {
		Frame = row,
		Show = function(value: any, usable: boolean)
			able = usable
			-- A hand on the slider knows better than the server, which is a moment behind.
			if not mine and type(value) == "number" then
				draw(value)
			end
		end,
	}
end

-- Up to four choices, side by side.
function Widgets.Cells(
	parent: Instance,
	name: string,
	text: string,
	hint: string?,
	choices: { string },
	changed: (string) -> ()
): Row
	local height = Widgets.ROW
	local row = frame(parent, name, 2 * height + (if hint then HINT else 0) + 2)
	local label = Widgets.Label(row, text, 13, Widgets.TEXT)
	label.Position = UDim2.fromOffset(PAD, 0)
	label.Size = UDim2.new(1, -2 * PAD, 0, height)
	local at = hintUnder(row, hint, height)
	local cells = Instance.new("Frame")
	cells.Name = "Cells"
	cells.BackgroundColor3 = Widgets.LINE
	cells.BorderSizePixel = 1
	cells.BorderColor3 = Widgets.LINE
	cells.Position = UDim2.fromOffset(PAD + 1, at)
	cells.Size = UDim2.new(1, -2 * PAD - 2, 0, height - 4)
	cells.Parent = row
	local buttons: { [string]: TextButton } = {}
	local able = true
	for index, choice in choices do
		local cell = Widgets.Button(cells, choice, choice)
		cell.TextSize = 12
		cell.Position = UDim2.new((index - 1) / #choices, if index == 1 then 0 else 1, 0, 0)
		cell.Size = UDim2.new(1 / #choices, if index == 1 then 0 else -1, 1, 0)
		cell.Activated:Connect(function()
			if able then
				changed(choice)
			end
		end)
		buttons[choice] = cell
	end
	return {
		Frame = row,
		Show = function(value: any, usable: boolean)
			able = usable
			label.TextColor3 = if usable then Widgets.TEXT else Widgets.DIM
			for choice, cell in buttons do
				local chosen = choice == value
				cell.BackgroundColor3 = if chosen and usable then Widgets.ACCENT else Widgets.BACK
				cell.TextColor3 = if not usable then Widgets.DIM elseif chosen then Widgets.BACK else Widgets.MUTED
			end
		end,
	}
end

-- Many choices, all of them in sight: buttons in rows of `columns`. The chosen one stands out.
function Widgets.Grid(parent: Instance, name: string, choices: { string }, columns: number, changed: (string) -> ()): Row
	local height = Widgets.ROW + 2
	local rows = math.ceil(#choices / columns)
	local row = frame(parent, name, rows * height + 8)
	-- What shows between the buttons is the line round each.
	local cells = Instance.new("Frame")
	cells.Name = "Choices"
	cells.BackgroundTransparency = 1
	cells.BorderSizePixel = 0
	cells.Position = UDim2.fromOffset(PAD, 2)
	cells.Size = UDim2.new(1, -2 * PAD, 0, rows * height)
	cells.Parent = row
	local buttons: { [string]: TextButton } = {}
	local able = true
	for index, choice in choices do
		local cell = Widgets.Button(cells, choice, choice)
		cell.TextSize = 12
		cell.BorderSizePixel = 1
		cell.BorderColor3 = Widgets.LINE
		cell.Position = UDim2.new((index - 1) % columns / columns, 1, 0, math.floor((index - 1) / columns) * height)
		cell.Size = UDim2.new(1 / columns, -4, 0, height - 4)
		cell.Activated:Connect(function()
			if able then
				changed(choice)
			end
		end)
		buttons[choice] = cell
	end
	return {
		Frame = row,
		Show = function(value: any, usable: boolean)
			able = usable
			for choice, cell in buttons do
				local chosen = choice == value
				cell.BackgroundColor3 = if chosen and usable then Widgets.ACCENT else Widgets.BACK
				cell.BorderColor3 = if chosen and usable then Widgets.ACCENT else Widgets.LINE
				cell.TextColor3 = if not usable then Widgets.DIM elseif chosen then Widgets.BACK else Widgets.TEXT
			end
		end,
	}
end

-- Any number of choices, in a list that opens under the row.
function Widgets.Dropdown(
	parent: Instance,
	name: string,
	text: string,
	hint: string?,
	choices: { { Key: string, Label: string } },
	changed: (string) -> ()
): Row
	local height = Widgets.ROW
	local shut = height + (if hint then HINT else 0)
	local row = frame(parent, name, shut)
	row.ClipsDescendants = true
	local label = Widgets.Label(row, text, 13, Widgets.MUTED)
	label.Position = UDim2.fromOffset(PAD, 0)
	label.Size = UDim2.new(0, 74, 0, height)
	local open = Widgets.Button(row, "Open", "")
	open.Position = UDim2.fromOffset(84, 1)
	open.Size = UDim2.new(1, -84 - PAD - 1, 0, height - 4)
	open.BorderSizePixel = 1
	open.BorderColor3 = Widgets.LINE
	open.TextXAlignment = Enum.TextXAlignment.Left
	open.TextTruncate = Enum.TextTruncate.AtEnd
	local note = hintUnder(row, hint, height)
	local lines: { [string]: TextButton } = {}
	for index, choice in choices do
		local line = Widgets.Button(row, choice.Key, "  " .. choice.Label)
		line.Position = UDim2.fromOffset(84, note + (index - 1) * height)
		line.Size = UDim2.new(1, -84 - PAD, 0, height)
		line.TextXAlignment = Enum.TextXAlignment.Left
		line.TextTruncate = Enum.TextTruncate.AtEnd
		line.Visible = false
		lines[choice.Key] = line
	end
	local shown = false
	local function unfold(wide: boolean)
		shown = wide
		row.Size = UDim2.new(1, 0, 0, if wide then note + #choices * height + 4 else shut)
		for _, line in lines do
			line.Visible = wide
		end
	end
	open.Activated:Connect(function()
		unfold(not shown)
	end)
	for key, line in lines do
		line.Activated:Connect(function()
			unfold(false)
			changed(key)
		end)
	end
	return {
		Frame = row,
		Show = function(value: any)
			for _, choice in choices do
				local chosen = choice.Key == value
				lines[choice.Key].TextColor3 = if chosen then Widgets.ACCENT else Widgets.TEXT
				if chosen then
					open.Text = "  " .. choice.Label
				end
			end
		end,
	}
end

-- A heading whose rows fold away. Returns where the rows go.
function Widgets.Section(parent: Instance, name: string, open: boolean): Frame
	local box = Instance.new("Frame")
	box.Name = name
	box.BackgroundTransparency = 1
	box.BorderSizePixel = 0
	box.AutomaticSize = Enum.AutomaticSize.Y
	box.Size = UDim2.new(1, 0, 0, 0)
	box.Parent = parent
	Widgets.Line(box, UDim2.new(), UDim2.new(1, 0, 0, 1))
	local head = Widgets.Button(box, "Head", name)
	head.Font = Enum.Font.Bold
	head.TextXAlignment = Enum.TextXAlignment.Left
	head.BackgroundTransparency = 1
	head.Position = UDim2.fromOffset(PAD, 1)
	head.Size = UDim2.new(1, -2 * PAD, 0, Widgets.ROW + 2)
	local sign = Widgets.Label(box, "", 14, Widgets.MUTED)
	sign.TextXAlignment = Enum.TextXAlignment.Right
	sign.AnchorPoint = Vector2.new(1, 0)
	sign.Position = UDim2.new(1, -PAD, 0, 1)
	sign.Size = UDim2.fromOffset(20, Widgets.ROW + 2)
	local rows = Instance.new("Frame")
	rows.Name = "Rows"
	rows.BackgroundTransparency = 1
	rows.BorderSizePixel = 0
	rows.AutomaticSize = Enum.AutomaticSize.Y
	rows.Position = UDim2.fromOffset(0, Widgets.ROW + 3)
	rows.Size = UDim2.new(1, 0, 0, 0)
	rows.Parent = box
	Widgets.Stack(rows)
	local function unfold(wide: boolean)
		rows.Visible = wide
		sign.Text = if wide then "-" else "+"
	end
	unfold(open)
	head.Activated:Connect(function()
		unfold(not rows.Visible)
	end)
	return rows
end

function Widgets.Stack(parent: Instance)
	local stack = Instance.new("UIListLayout")
	stack.SortOrder = Enum.SortOrder.LayoutOrder
	stack.Parent = parent
end

return Widgets
