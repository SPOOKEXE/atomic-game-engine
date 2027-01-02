--!strict
-- A whole panel at the side of a demo: figures at the top, sections of rows that fold, and a button at the foot. The
-- demo keeps its settings as attributes of one instance on the server and listens to one `RemoteEvent`, so what the
-- panel shows is always what the server has. H hides it.
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Widgets = require((script.Parent :: any).DemoPanel)

local Board = {}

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
-- `Reset` is what the button at the foot says, and `Screen` the name of the `ScreenGui`.
export type Layout = { Title: string, Reset: string?, Screen: string?, Sections: { Section }, Figures: { Figure } }

local WIDE, MARGIN = 268, 8
-- Seconds between two looks at the state, and between two askings while a slider moves.
local LOOK, ASK = 0.1, 0.06

type Shown = { Key: string, Show: (value: any) -> () }

-- Puts the panel up. A row that a person changes is sent as `control:FireServer(key, value)`, and what it shows is the
-- attribute of that name on `state`. The button at the foot sends "Reset".
function Board.Show(layout: Layout, state: Instance, control: RemoteEvent, playerGui: Instance)
	Widgets.ForTouch(UserInputService.TouchEnabled)
	local shown: { Shown } = {}
	-- What a slider was put at and the server has not answered yet.
	local asked: { [string]: { Value: any, Until: number } } = {}
	local waiting: { [string]: any } = {}
	local clock, looked, sent = 0, 0, 0

	local screen = Instance.new("ScreenGui")
	screen.Name = layout.Screen or "StormPanel"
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

	local reset = Widgets.Button(panel, "Reset", layout.Reset or "Reset scene")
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

return Board
