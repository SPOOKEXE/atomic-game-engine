--!strict
-- How the editor looks, and the few pieces it is made of: panels, buttons, fields, menus and one
-- table. Everything is laid out in pixels of a canvas that is the window over `Theme.Scale`.

local Players = game:GetService("Players")
local UserInputService = game:GetService("UserInputService")

local Theme = {}

Theme.BLACK = Color3.new(0, 0, 0)
Theme.PANEL = Color3.fromRGB(10, 10, 10)
Theme.RAISED = Color3.fromRGB(20, 20, 22)
Theme.HOVER = Color3.fromRGB(34, 34, 38)
Theme.LINE = Color3.fromRGB(31, 31, 35)
Theme.EDGE = Color3.fromRGB(52, 52, 58)
Theme.TEXT = Color3.new(1, 1, 1)
Theme.MUTED = Color3.fromRGB(161, 161, 170)
Theme.FAINT = Color3.fromRGB(122, 122, 131)
Theme.ACCENT = Color3.fromRGB(255, 122, 26)
Theme.MONO = Enum.Font.Code
Theme.SIZE = 12
-- How many pixels of the window one of the canvas is. A tall window gets larger letters.
Theme.Scale = 1

type Props = { [string]: any }

function Theme.Make(class: string, parent: Instance?, props: Props): any
	local made = (Instance :: any).new(class)
	if made:IsA("GuiObject") then
		made.BorderSizePixel = 0
		made.Selectable = false
		if class == "Frame" then
			made.BackgroundColor3 = Theme.PANEL
		else
			made.BackgroundTransparency = 1
		end
		if made:IsA("TextLabel") or made:IsA("TextButton") or made:IsA("TextBox") then
			made.TextColor3 = Theme.TEXT
			made.TextSize = Theme.SIZE
			made.TextXAlignment = Enum.TextXAlignment.Left
			made.TextTruncate = Enum.TextTruncate.AtEnd
			made.Text = ""
			made.PaddingMode = Enum.PaddingMode.Sides
		end
		if made:IsA("GuiButton") then
			made.AutoButtonColor = false
		end
	end
	for key, value in props do
		made[key] = value
	end
	made.Parent = parent
	return made
end

local screens: { ScreenGui } = {}
function Theme.Screen(name: string, order: number): ScreenGui
	local player = Players.LocalPlayer :: Player
	local made = Theme.Make("ScreenGui", player:WaitForChild("PlayerGui", 30), { Name = name, DisplayOrder = order, ResetOnSpawn = false, IgnoreGuiInset = true }) :: ScreenGui
	table.insert(screens, made)
	return made
end
-- Makes every pixel of the canvas `scale` of a window this large.
function Theme.Fit(window: Vector2, scale: number)
	Theme.Scale = scale
	for _, screen in screens do
		screen.ReferenceResolution = if scale == 1 then Vector2.zero else window / scale
	end
end

-- Where the pointer is on the canvas, or where it was at a press or a release. In a slow frame it
-- may be far from there by the time anybody hears of the press.
function Theme.Pointer(input: InputObject?): Vector2
	if input ~= nil then
		return Vector2.new(input.Position.X, input.Position.Y) / Theme.Scale
	end
	return UserInputService:GetMouseLocation() / Theme.Scale
end
function Theme.Inside(gui: GuiObject, at: Vector2): boolean
	local from, size = gui.AbsolutePosition, gui.AbsoluteSize
	return at.X >= from.X and at.Y >= from.Y and at.X < from.X + size.X and at.Y < from.Y + size.Y
end

function Theme.Box(x: number, y: number, w: number, h: number): Props
	return { Position = UDim2.fromOffset(x, y), Size = UDim2.fromOffset(w, h) }
end
-- A hairline. `Across` ones are as wide as what they are in, at `at` pixels from its top.
function Theme.Rule(parent: Instance, across: boolean, at: UDim): Frame
	return Theme.Make("Frame", parent, {
		Name = "Rule",
		BackgroundColor3 = Theme.LINE,
		Position = if across then UDim2.new(0, 0, at.Scale, at.Offset) else UDim2.new(at.Scale, at.Offset, 0, 0),
		Size = if across then UDim2.new(1, 0, 0, 1) else UDim2.new(0, 1, 1, 0),
	})
end

function Theme.Label(parent: Instance, text: string, props: Props): TextLabel
	local made = Theme.Make("TextLabel", parent, props) :: TextLabel
	made.Text = text
	return made
end

export type Button = { Gui: TextButton, On: (on: boolean) -> (), Can: (can: boolean) -> () }
-- A button says what it does in a word. `On` keeps it lit, `Can` greys it out.
function Theme.Button(parent: Instance, text: string, props: Props, press: () -> ()): Button
	local gui = Theme.Make("TextButton", parent, {
		Name = text,
		BackgroundTransparency = 0,
		BackgroundColor3 = Theme.RAISED,
		TextXAlignment = Enum.TextXAlignment.Center,
		CornerSize = UDim.new(0, 2),
	}) :: TextButton
	for key, value in props do
		(gui :: any)[key] = value
	end
	gui.Text = text
	local plain = gui.BackgroundColor3
	local on, can, over = false, true, false
	local function Paint()
		gui.BackgroundColor3 = if on or over and can then Theme.HOVER else plain
		gui.TextColor3 = if on then Theme.ACCENT elseif can then Theme.TEXT else Theme.EDGE
	end
	gui.MouseEnter:Connect(function()
		over = true
		Paint()
	end)
	gui.MouseLeave:Connect(function()
		over = false
		Paint()
	end)
	gui.MouseButton1Click:Connect(function()
		if can then
			press()
		end
	end)
	return {
		Gui = gui,
		On = function(lit: boolean)
			if on ~= lit then
				on = lit
				Paint()
			end
		end,
		Can = function(able: boolean)
			if can ~= able then
				can = able
				Paint()
			end
		end,
	}
end

function Theme.TextBox(parent: Instance, props: Props, commit: (text: string) -> ()): TextBox
	local box = Theme.Make("TextBox", parent, {
		BackgroundTransparency = 0,
		BackgroundColor3 = Theme.BLACK,
		BorderSizePixel = 1,
		BorderColor3 = Theme.LINE,
		BorderMode = Enum.BorderMode.Inset,
		PlaceholderColor3 = Theme.FAINT,
		PaddingLeft = UDim.new(0, 6),
		PaddingRight = UDim.new(0, 4),
		ClearTextOnFocus = false,
	}) :: TextBox
	for key, value in props do
		(box :: any)[key] = value
	end
	box.Focused:Connect(function()
		box.BorderColor3 = Theme.ACCENT
	end)
	box.FocusLost:Connect(function()
		box.BorderColor3 = Theme.LINE
		commit(box.Text)
	end)
	return box
end

-- Set by who knows what a field is about: remembers it now, and lets something run as if it still
-- were that. A press on another cue is heard before the field that was typed in lets go.
Theme.Grip = function(): (run: () -> ()) -> ()
	return function(run)
		run()
	end
end

export type Field = { Gui: Frame, Set: (value: any) -> (), Shown: (shown: boolean) -> () }

-- A number with its name before it. Type into it, or drag the name sideways: `step` is what a
-- pixel is worth. `commit` hears of it once, at the end.
function Theme.Number(parent: Instance, name: string, digits: number, step: number, least: number, most: number, commit: (value: number) -> ()): Field
	local gui = Theme.Make("Frame", parent, { Name = name, BackgroundTransparency = 1, Size = UDim2.new(1, 0, 0, 22) }) :: Frame
	local label = Theme.Label(gui, name, { Size = UDim2.new(0.42, 0, 1, 0), TextColor3 = Theme.MUTED, Active = true })
	local value: number? = nil
	local before: number? = nil
	local grip = Theme.Grip()
	local box: TextBox
	local asked = ""
	local function Show(text: number?)
		-- Whole numbers are shown as such, and what is between them is not hidden.
		box.Text = if text == nil then "" elseif digits == 0 then string.format("%g", math.round(text * 10) / 10) else string.format(`%.{digits}f`, text)
	end
	box = Theme.TextBox(gui, { Position = UDim2.fromScale(0.42, 0), Size = UDim2.new(0.58, 0, 1, -2), Font = Theme.MONO, PlaceholderText = "mixed" }, function(text)
		local typed = tonumber((string.gsub(text, "[^%d%.%-]", "")))
		if typed ~= nil and text ~= asked then
			local held = math.clamp(typed, least, most)
			if value == before then
				value = held
			end
			grip(function()
				commit(held)
			end)
		end
		Show(value)
	end)
	box.Focused:Connect(function()
		before, grip, asked = value, Theme.Grip(), box.Text
	end)
	label.InputBegan:Connect(function(input: InputObject)
		local from = value
		if input.UserInputType ~= Enum.UserInputType.MouseButton1 or from == nil then
			return
		end
		local start = Theme.Pointer(input).X
		local now = from
		Theme.Drag(function(at)
			now = math.clamp(from + (at.X - start) * step, least, most)
			Show(now)
		end, function(_, kept)
			if not kept then
				Show(value)
			elseif now ~= from then
				value = now
				commit(now)
			end
		end)
	end)
	label.MouseEnter:Connect(function()
		label.TextColor3 = Theme.TEXT
	end)
	label.MouseLeave:Connect(function()
		label.TextColor3 = Theme.MUTED
	end)
	return {
		Gui = gui,
		Set = function(new: number?)
			value = new
			if UserInputService:GetFocusedTextBox() ~= box then
				Show(new)
			end
		end,
		Shown = function(shown)
			gui.Visible = shown
		end,
	}
end

function Theme.Text(parent: Instance, name: string, commit: (text: string) -> ()): Field
	local gui = Theme.Make("Frame", parent, { Name = name, BackgroundTransparency = 1, Size = UDim2.new(1, 0, 0, 22) }) :: Frame
	Theme.Label(gui, name, { Size = UDim2.new(0.42, 0, 1, 0), TextColor3 = Theme.MUTED })
	local shown, before = "", ""
	local grip = Theme.Grip()
	local box: TextBox
	box = Theme.TextBox(gui, { Position = UDim2.fromScale(0.42, 0), Size = UDim2.new(0.58, 0, 1, -2) }, function(text)
		if text ~= before then
			grip(function()
				commit(text)
			end)
		end
		if shown ~= before then
			box.Text = shown
		end
	end)
	box.Focused:Connect(function()
		before, grip = shown, Theme.Grip()
	end)
	return {
		Gui = gui,
		Set = function(new: string)
			shown = new
			if UserInputService:GetFocusedTextBox() ~= box then
				box.Text = new
			end
		end,
		Shown = function(visible)
			gui.Visible = visible
		end,
	}
end

export type Item = { Text: string, Note: string?, Pick: () -> () }
function Theme.Item(text: string, note: string?, pick: () -> ()): Item
	return { Text = text, Note = note, Pick = pick }
end

-- One of several. Its list is made when it is opened.
function Theme.Choice(parent: Instance, name: string, items: () -> { Item }): Field
	local gui = Theme.Make("Frame", parent, { Name = name, BackgroundTransparency = 1, Size = UDim2.new(1, 0, 0, 22) }) :: Frame
	Theme.Label(gui, name, { Size = UDim2.new(0.42, 0, 1, 0), TextColor3 = Theme.MUTED })
	local button: Button
	button = Theme.Button(gui, "", {
		Name = "Choice",
		Position = UDim2.fromScale(0.42, 0),
		Size = UDim2.new(0.58, 0, 1, -2),
		TextXAlignment = Enum.TextXAlignment.Left,
		PaddingLeft = UDim.new(0, 6),
	}, function()
		local at, size = button.Gui.AbsolutePosition, button.Gui.AbsoluteSize
		Theme.Menu(at + Vector2.new(0, size.Y + 2), items(), size.X)
	end)
	return {
		Gui = gui,
		Set = function(new: string)
			button.Gui.Text = new
		end,
		Shown = function(visible)
			gui.Visible = visible
		end,
	}
end

-- --- what lies over everything ---------------------------------------------------

local over: ScreenGui? = nil
local open: Frame? = nil
function Theme.Over(): ScreenGui
	local made = over
	if made == nil then
		made = Theme.Screen("FireworkMenus", 30)
		over = made
	end
	return made :: ScreenGui
end

function Theme.Close()
	if open ~= nil then
		(open :: Frame):Destroy()
		open = nil
	end
end
function Theme.IsOpen(): boolean
	return open ~= nil
end

-- A list to pick from at a place of the canvas. Any press beside it closes it.
function Theme.Menu(at: Vector2, items: { Item }, wide: number?)
	Theme.Close()
	if #items == 0 then
		return
	end
	local screen = Theme.Over()
	local space = screen.AbsoluteSize
	local ROW = 22
	local least = 176
	for _, item in items do
		-- A note stands beside the text.
		least = if item.Note ~= nil then 224 else least
	end
	local w, h = math.max(wide or 0, least), math.min(#items * ROW + 8, space.Y - 16)
	local list = Theme.Make("ScrollingFrame", screen, {
		Name = "Menu",
		BackgroundTransparency = 0,
		BackgroundColor3 = Theme.RAISED,
		BorderSizePixel = 1,
		BorderColor3 = Theme.EDGE,
		Active = true,
		Position = UDim2.fromOffset(math.clamp(at.X, 4, math.max(space.X - w - 4, 4)), math.clamp(at.Y, 4, math.max(space.Y - h - 4, 4))),
		Size = UDim2.fromOffset(w, h),
		CanvasSize = UDim2.fromOffset(0, #items * ROW + 8),
		ScrollBarThickness = 4,
	})
	open = list
	for index, item in items do
		local row = Theme.Button(list, item.Text, {
			Position = UDim2.fromOffset(4, 4 + (index - 1) * ROW),
			Size = UDim2.new(1, -8, 0, ROW),
			TextXAlignment = Enum.TextXAlignment.Left,
			PaddingLeft = UDim.new(0, 6),
			PaddingRight = UDim.new(0, if item.Note ~= nil then 60 else 4),
		}, function()
			Theme.Close()
			item.Pick()
		end)
		if item.Note ~= nil then
			Theme.Label(row.Gui, item.Note, {
				Position = UDim2.new(1, 0, 0, 0),
				Size = UDim2.new(0, 54, 1, 0),
				TextXAlignment = Enum.TextXAlignment.Right,
				TextColor3 = Theme.FAINT,
				Font = Theme.MONO,
			})
		end
	end
end

-- --- the pointer while a button is down --------------------------------------------

local moving: ((at: Vector2) -> ())? = nil
local ending: ((at: Vector2, kept: boolean) -> ())? = nil
local held: Enum_UserInputType = Enum.UserInputType.MouseButton1
-- Not known until the first step, which may already have to catch up.
local movedTo: Vector2? = nil

-- Follows the pointer from now until the button is let go, wherever it goes. `kept` is false if
-- Escape gave it up.
function Theme.Drag(move: (at: Vector2) -> (), done: (at: Vector2, kept: boolean) -> (), button: Enum_UserInputType?)
	moving, ending, movedTo = move, done, nil
	held = button or Enum.UserInputType.MouseButton1
end
function Theme.IsDragging(): boolean
	return moving ~= nil
end
-- Has a drag look again though the pointer stands still, as what is under it moved.
function Theme.Again()
	movedTo = nil
end
-- Once a frame. A panel that was pressed keeps the pointer's moves to itself, so nobody else would
-- hear of them.
function Theme.Step()
	local now = Theme.Pointer()
	if moving ~= nil and now ~= movedTo then
		movedTo = now
		moving(now)
	end
end
local function Finish(at: Vector2, kept: boolean)
	if moving ~= nil then
		moving(at)
	end
	local done = ending
	moving, ending = nil, nil
	if done ~= nil then
		done(at, kept)
	end
end
UserInputService.InputEnded:Connect(function(input: InputObject)
	if moving ~= nil and input.UserInputType == held then
		Finish(Theme.Pointer(input), true)
	end
end)
UserInputService.InputBegan:Connect(function(input: InputObject)
	if input.KeyCode == Enum.KeyCode.Escape then
		Finish(Theme.Pointer(), false)
		Theme.Close()
	elseif input.UserInputType == Enum.UserInputType.MouseButton1 or input.UserInputType == Enum.UserInputType.MouseButton2 then
		if open ~= nil and not Theme.Inside(open :: Frame, Theme.Pointer(input)) then
			Theme.Close()
		end
	end
end)

-- --- a table -----------------------------------------------------------------------

export type Column = {
	Name: string,
	Wide: number, -- pixels, or a share of what is left if below 1
	Right: boolean?,
	Mono: boolean?,
	Edit: ((row: any, text: string) -> ())?, -- its cells can be typed into
	Text: (row: any) -> string,
	Key: ((row: any) -> any)?, -- what it is sorted by, if not its text
	Tint: ((row: any) -> Color3?)?,
}
export type Table = { Gui: Frame, Rows: (rows: { any }) -> (), All: () -> { any }, Again: () -> () }

local ROW = 22
-- Draws only the rows in view, however many there are. A press on a head sorts by it. `press` hears
-- which row was pressed, whether twice, and which one was before it.
function Theme.Table(parent: Instance, columns: { Column }, chosen: (row: any) -> boolean, press: (row: any, twice: boolean, from: any) -> (), first: number?): Table
	local gui = Theme.Make("Frame", parent, { Name = "Table", BackgroundTransparency = 1, Size = UDim2.fromScale(1, 1), ClipsDescendants = true }) :: Frame
	local body = Theme.Make("ScrollingFrame", gui, {
		Name = "Body",
		Position = UDim2.fromOffset(0, ROW),
		Size = UDim2.new(1, 0, 1, -ROW),
		ScrollBarThickness = 6,
		ScrollBarImageColor3 = Theme.EDGE,
		CanvasSize = UDim2.new(),
	}) :: ScrollingFrame
	Theme.Rule(gui, true, UDim.new(0, ROW - 1))
	local rows: { any } = {}
	local sorted, down = first or 1, false
	type Line = { Gui: TextButton, Cells: { any }, Row: any }
	local lines: { Line } = {}
	local heads: { TextButton } = {}
	local again: () -> ()

	local function Lay(target: { any }, wide: number)
		local fixed, shares = 16, 0
		for _, column in columns do
			if column.Wide < 1 then
				shares += column.Wide
			else
				fixed += column.Wide
			end
		end
		local x = 8
		for index, column in columns do
			local w = if column.Wide < 1 then math.max((wide - fixed) * column.Wide / shares, 60) else column.Wide
			target[index].Position = UDim2.fromOffset(x, 0)
			target[index].Size = UDim2.fromOffset(w - 8, ROW)
			x += w
		end
	end
	for index, column in columns do
		local head = Theme.Make("TextButton", gui, {
			Name = column.Name,
			TextColor3 = Theme.MUTED,
			TextXAlignment = if column.Right then Enum.TextXAlignment.Right else Enum.TextXAlignment.Left,
		})
		head.MouseButton1Click:Connect(function()
			down = if sorted == index then not down else false
			sorted = index
			again()
		end)
		heads[index] = head
	end

	local lastAt, lastPress = nil :: any, 0
	local function Line(): Line
		local line: Line
		local row = Theme.Make("TextButton", body, { Name = "Row", Size = UDim2.new(1, -8, 0, ROW), BackgroundColor3 = Theme.HOVER })
		local cells: { any } = {}
		for index, column in columns do
			local edit = column.Edit
			local props = {
				TextXAlignment = if column.Right then Enum.TextXAlignment.Right else Enum.TextXAlignment.Left,
				Font = if column.Mono then Theme.MONO else Enum.Font.Regular,
			}
			if edit ~= nil then
				-- The rows may have moved on under it by the time it is typed.
				local typed: any = nil
				local box = Theme.TextBox(row, props, function(text)
					if typed ~= nil and text ~= column.Text(typed) then
						edit(typed, text)
					end
					again()
				end)
				box.Focused:Connect(function()
					typed = line.Row
				end)
				cells[index] = box
			else
				cells[index] = Theme.Label(row, "", props)
			end
		end
		line = { Gui = row, Cells = cells, Row = nil :: any }
		row.MouseButton1Click:Connect(function()
			if line.Row ~= nil then
				local from = lastAt
				local twice = from == line.Row and os.clock() - lastPress < 0.4
				lastAt, lastPress = line.Row, os.clock()
				press(line.Row, twice, from)
				again()
			end
		end)
		row.MouseEnter:Connect(function()
			row.BackgroundTransparency = 0.4
		end)
		row.MouseLeave:Connect(function()
			row.BackgroundTransparency = if line.Row ~= nil and chosen(line.Row) then 0 else 1
		end)
		return line
	end

	local function Draw()
		local wide, high = body.AbsoluteSize.X, body.AbsoluteSize.Y
		if wide < 10 then
			return
		end
		local from = math.floor(body.CanvasPosition.Y / ROW)
		local count = math.min(math.ceil(high / ROW) + 1, #rows - from)
		for index = 1, math.max(count, #lines) do
			local line = lines[index]
			local row = rows[from + index]
			if line == nil then
				line = Line()
				lines[index] = line
			end
			if row == nil or index > count then
				line.Gui.Visible = false
				line.Row = nil
				continue
			end
			line.Row = row
			line.Gui.Visible = true
			line.Gui.Position = UDim2.fromOffset(0, (from + index - 1) * ROW)
			line.Gui.BackgroundTransparency = if chosen(row) then 0 else 1
			Lay(line.Cells, wide - 8)
			for at, column in columns do
				local cell = line.Cells[at]
				if UserInputService:GetFocusedTextBox() ~= cell then
					cell.Text = column.Text(row)
				end
				cell.TextColor3 = (if column.Tint ~= nil then column.Tint(row) else nil) or (if at == 1 then Theme.MUTED else Theme.TEXT)
			end
		end
		Lay(heads, wide - 8)
	end
	function again()
		local column = columns[sorted]
		local key = column.Key or column.Text
		local place: { [any]: number } = {}
		for index, row in rows do
			place[row] = index
		end
		table.sort(rows, function(a: any, b: any): boolean
			local left, right = key(a), key(b)
			if left == right then
				return place[a] < place[b]
			end
			return if down then left > right else left < right
		end)
		for index, head in heads do
			head.Text = columns[index].Name .. (if index == sorted then (if down then " -" else " +") else "")
			head.TextColor3 = if index == sorted then Theme.TEXT else Theme.MUTED
		end
		body.CanvasSize = UDim2.fromOffset(0, #rows * ROW)
		Draw()
	end
	body:GetPropertyChangedSignal("CanvasPosition"):Connect(Draw)
	body:GetPropertyChangedSignal("AbsoluteSize"):Connect(Draw)
	return {
		Gui = gui,
		Rows = function(new: { any })
			rows = new
			again()
		end,
		All = function()
			return rows
		end,
		Again = again,
	}
end

-- Seconds as a clock shows them.
function Theme.Clock(seconds: number): string
	local held = math.max(math.floor(seconds * 100 + 0.5), 0)
	return string.format("%d:%05.2f", held // 6000, held % 6000 / 100)
end
function Theme.Tenths(seconds: number): string
	local held = math.max(math.floor(seconds * 10), 0)
	return string.format("%d:%04.1f", held // 600, held % 600 / 10)
end
function Theme.Money(cost: number): string
	local whole = string.format("%.0f", cost)
	local parts = string.reverse((string.gsub(string.reverse(whole), "(%d%d%d)", "%1,")))
	return "$" .. (string.gsub(parts, "^,", ""))
end

return Theme
