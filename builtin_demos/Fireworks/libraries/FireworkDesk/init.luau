--!strict
-- The editor of a fireworks show, as it runs with each player. `Desk` has what its parts share,
-- `Timeline`, `Sheets`, `Library` and `Inspector` are its panels, `Stage` is the world between them,
-- `Walk` is the same on foot, `Ghosts` draws a show that stands still and `Preview` one firework.
--
--   FireworkDesk.Start({ View = CFrame?, Lens = number?, Still = boolean?, Walk = boolean? })
--
-- `Still` leaves out every panel, for a picture.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Desk)
local Inspector = require(script.Inspector)
local Library = require(script.Library)
local Preview = require(script.Preview)
local Sheets = require(script.Sheets)
local Stage = require(script.Stage)
local Theme = require(script.Theme)
local Timeline = require(script.Timeline)
local Walk = require(script.Walk)

local FireworkDesk = {}
export type Options = { View: CFrame?, Lens: number?, Still: boolean?, Walk: boolean? }

local TOP, TABS = 32, 28
-- How high the dock is on foot, where the timeline is only to be seen.
local LOW = 150

local KEYS = {
	{
		Name = "Everywhere",
		{ "Space", "play or pause (P on foot)" },
		{ "Home, End", "to the start, to the end" },
		{ ", and .", "playhead one beat back or on" },
		{ "Ctrl Z, Ctrl Y", "undo, redo" },
		{ "Ctrl S", "save" },
		{ "Tab", "fly or walk" },
		{ "H", "hide the editor" },
		{ "L", "lamps of the shells" },
		{ "K", "this list" },
	},
	{
		Name = "Flying",
		{ "Right mouse", "look round" },
		{ "W A S D, Q E", "fly, Shift is faster" },
		{ "V, R", "next view, first view" },
		{ "Z", "go to what is selected" },
		{ "B", "put a new rack on the grass" },
		{ "Press a rack", "select it, drag to move it" },
		{ "Drag a card", "onto the timeline, a rack or the grass" },
	},
	{
		Name = "Timeline",
		{ "Press twice", "add the picked firework" },
		{ "Drag a cue", "another time or rack, Alt does not snap" },
		{ "Drag nothing", "select what is inside, Shift for more" },
		{ "Wheel", "zoom, with Shift along" },
		{ "Middle mouse", "move the view" },
		{ "Arrows", "nudge half a beat, or a rack up or down" },
		{ "Ctrl C, V, D, A", "copy, paste, duplicate, all" },
		{ "Delete", "remove what is selected" },
	},
	{
		Name = "On foot",
		{ "W A S D, Shift, Space", "walk, run, jump" },
		{ "1 to 9, wheel", "firework in the hand" },
		{ "Click", "load it into the rack; fires it while playing" },
		{ "F", "light one by hand" },
		{ "E", "carry the rack, put it down" },
		{ "G, T", "new tube, another kind of rack" },
		{ "[ and ]", "lean left or right" },
		{ "X", "take the nearest cue out, or an empty rack away" },
		{ "Q or Escape", "free the pointer, click the grass to go on" },
	},
}

local main: ScreenGui
local shownTab = "Timeline"
local hidden = false
local high = 0
local tabs: { [string]: Theme.Button } = {}
local pages: { [string]: Frame } = {}
local tools: Frame
local top: Frame
local dock: Frame
local left: Frame
local right: Frame
local help: Frame
local said: TextLabel
local lay: () -> ()

local function Tab(name: string)
	shownTab = name
	for other, button in tabs do
		button.On(other == name)
		pages[other].Visible = other == name
	end
	tools.Visible = name == "Timeline"
	Timeline.Again()
end
local function SetMode(mode: "Fly" | "Walk")
	if Desk.Mode == mode then
		return
	end
	if mode == "Walk" then
		Stage.Put(nil)
		hidden = false
		Walk.Start()
	else
		Walk.Stop()
	end
	Desk.Mode = mode
	Desk.Tell("Mode")
	Desk.Tell("Lay")
end
local hint: TextLabel? = nil
local function Hide(on: boolean)
	hidden = on
	Desk.Tell("Lay")
	if hint ~= nil then
		(hint :: TextLabel):Destroy()
		hint = nil
	end
	if on then
		help.Visible = false
		local label = Theme.Label(Theme.Over(), "H or Escape brings the editor back", { Position = UDim2.fromOffset(12, 8), Size = UDim2.fromOffset(320, 18), TextStrokeTransparency = 0.3, TextStrokeColor3 = Theme.BLACK })
		hint = label
		task.delay(3, function()
			if hint == label then
				hint = nil
				label:Destroy()
			end
		end)
	end
end

local function Files(button: Theme.Button)
	local items: { Theme.Item } = {
		Theme.Item("New show", nil, function() Desk.Ask({ Op = "New" }) end),
		Theme.Item("Save on this server", "Ctrl S", function() Desk.Ask({ Op = "Save" }) end),
		Theme.Item("As text, to keep in a file", nil, Sheets.ShowText),
	}
	for _, entry in Desk.Shows.List do
		table.insert(items, Theme.Item(`Open {entry.Name}`, "demo", function() Desk.Ask({ Op = "Demo", Name = entry.Id }) end))
	end
	for _, name in Desk.Names do
		table.insert(items, Theme.Item(`Open {name}`, nil, function() Desk.Ask({ Op = "Load", Name = name }) end))
	end
	Theme.Menu(button.Gui.AbsolutePosition + Vector2.new(0, 24), items)
end
local function NewRack(at: Vector2)
	local items: { Theme.Item } = {}
	for _, kind in Desk.Racks.Kinds do
		table.insert(items, Theme.Item(kind.Name, Theme.Money(Desk.Cost(kind.Id)), function()
			SetMode("Fly")
			Stage.Put(kind.Id)
		end))
	end
	Theme.Menu(at, items)
end

local function BuildTop()
	top = Theme.Make("Frame", main, { Name = "Top", Active = true, Size = UDim2.new(1, 0, 0, TOP) })
	Theme.Rule(top, true, UDim.new(1, -1))
	local x = 8
	local function Put(parent: Instance, text: string, wide: number, press: () -> ()): Theme.Button
		local made = Theme.Button(parent, text, Theme.Box(x, 5, wide, 22), press)
		x += wide + 4
		return made
	end
	local file: Theme.Button
	file = Put(top, "File", 40, function()
		Files(file)
	end)
	local undo = Put(top, "Undo", 44, function()
		Desk.Ask({ Op = "Undo" })
	end)
	local redo = Put(top, "Redo", 44, function()
		Desk.Ask({ Op = "Redo" })
	end)
	local name = Theme.TextBox(top, { Name = "ShowName", Position = UDim2.fromOffset(x + 4, 5), Size = UDim2.fromOffset(150, 22) }, function(text)
		if text ~= Desk.Show.Name then
			Desk.Ask({ Op = "Head", Name = text })
		end
	end)
	-- What was done or why not, over the picture, where there is room for a sentence.
	said = Theme.Label(main, "", { Name = "Said", Size = UDim2.new(1, -Library.WIDE - Inspector.WIDE - 24, 0, 18), TextStrokeTransparency = 0.3, TextStrokeColor3 = Theme.BLACK })

	local transport = Theme.Make("Frame", top, { Name = "Transport", BackgroundTransparency = 1, Position = UDim2.new(0.5, -120, 0, 0), Size = UDim2.new(0, 300, 1, 0) })
	x = 0
	Put(transport, "Start", 44, function()
		Desk.Seek(0)
	end)
	local play = Put(transport, "Play", 52, Desk.Toggle)

	local ends = Theme.Make("Frame", top, { Name = "Modes", BackgroundTransparency = 1, Position = UDim2.new(1, -308, 0, 0), Size = UDim2.new(0, 300, 1, 0) })
	x = 0
	local fly = Put(ends, "Fly", 44, function()
		SetMode("Fly")
	end)
	local walk = Put(ends, "Walk", 44, function()
		SetMode("Walk")
	end)
	x += 10
	Put(ends, "View", 44, Stage.NextView)
	local lamps = Put(ends, "Lamps", 52, Desk.Lamps)
	local keys = Put(ends, "Keys", 44, function()
		help.Visible = not help.Visible
	end)
	Put(ends, "Hide", 44, function()
		Hide(true)
	end)

	local function Fill()
		undo.Can(Desk.CanUndo)
		redo.Can(Desk.CanRedo)
		if UserInputService:GetFocusedTextBox() ~= name then
			name.Text = Desk.Show.Name
		end
		said.Text = Desk.Said
		said.TextColor3 = if Desk.SaidWell then Theme.MUTED else Theme.TEXT
	end
	Desk.On({ "Show", "Said" }, Fill)
	local function Modes()
		fly.On(Desk.Mode == "Fly")
		walk.On(Desk.Mode == "Walk")
	end
	Desk.On({ "Mode" }, Modes)
	Modes()
	local function Lamps()
		lamps.On(workspace:GetAttribute("FireworksLights") == true)
	end
	workspace:GetAttributeChangedSignal("FireworksLights"):Connect(Lamps)
	Lamps()
	local function Playing()
		play.Gui.Text = if Desk.Playing() then "Pause" else "Play"
	end
	Desk.On({ "Clock" }, Playing)
	help:GetPropertyChangedSignal("Visible"):Connect(function()
		keys.On(help.Visible)
	end)
	Playing()
	Fill()
end

local function BuildDock()
	dock = Theme.Make("Frame", main, { Name = "Dock", Active = true })
	local bar = Theme.Make("Frame", dock, { Name = "Tabs", Active = true, BackgroundTransparency = 1, Size = UDim2.new(1, 0, 0, TABS) })
	Theme.Rule(bar, true, UDim.new(0, 0))
	Theme.Rule(bar, true, UDim.new(1, -1))
	local body = Theme.Make("Frame", dock, { Name = "Page", BackgroundTransparency = 1, Position = UDim2.fromOffset(0, TABS), Size = UDim2.new(1, 0, 1, -TABS) })
	pages["Timeline"] = Timeline.Build(body)
	pages["Cue list"] = Sheets.Cues(body)
	pages["Datasheet"] = Sheets.Datasheet(body)
	local x = 8
	for _, row in { { "Timeline", 68 }, { "Cue list", 60 }, { "Datasheet", 74 } } do
		local name, wide = row[1] :: string, row[2] :: number
		tabs[name] = Theme.Button(bar, name, Theme.Box(x, 4, wide, 20), function()
			Tab(name)
		end)
		x += wide + 4
	end
	tools = Theme.Make("Frame", bar, { Name = "Tools", BackgroundTransparency = 1, Position = UDim2.fromOffset(x + 12, 0), Size = UDim2.new(0, 320, 1, 0) })
	x = 0
	local function Put(text: string, wide: number, press: () -> ()): Theme.Button
		local made = Theme.Button(tools, text, Theme.Box(x, 4, wide, 20), press)
		x += wide + 4
		return made
	end
	local snap = Put("Snap", 46, function()
		Desk.Snap = not Desk.Snap
		Desk.Tell("Snap")
	end)
	snap.On(Desk.Snap)
	Desk.On({ "Snap" }, function()
		snap.On(Desk.Snap)
	end)
	Put("-", 22, function()
		Timeline.Zoom(1 / 1.4)
	end)
	Put("+", 22, function()
		Timeline.Zoom(1.4)
	end)
	Put("Fit", 34, Timeline.Fit)
	local rack: Theme.Button
	rack = Put("New rack", 68, function()
		NewRack(rack.Gui.AbsolutePosition + Vector2.new(0, 22))
	end)
	local totals = Theme.Label(bar, "", { Name = "Totals", Position = UDim2.new(1, -408, 0, 0), Size = UDim2.new(0, 400, 1, 0), TextColor3 = Theme.MUTED, Font = Theme.MONO, TextXAlignment = Enum.TextXAlignment.Right })
	Desk.On({ "Show" }, function()
		local sums = Desk.Sums()
		totals.Text = `{sums.Cues} cues  {#Desk.Show.Places} racks  approx {Theme.Money(sums.Fireworks + sums.Racks)}`
	end)
	bar.InputBegan:Connect(function(input: InputObject)
		if input.UserInputType == Enum.UserInputType.MouseButton1 and Desk.Mode == "Fly" then
			local start, from = Theme.Pointer(input).Y, high
			Theme.Drag(function(at)
				high = from + start - at.Y
				lay()
			end, function() end)
		end
	end)
	Tab("Timeline")
end

local function BuildHelp()
	help = Theme.Make("Frame", Theme.Over(), { Name = "Keys", Active = true, Visible = false, BorderSizePixel = 1, BorderColor3 = Theme.EDGE, AnchorPoint = Vector2.new(0.5, 0), Position = UDim2.new(0.5, 0, 0, TOP + 8) })
	local COLUMN, ROW = 372, 18
	local tallest = 0
	local y: { number } = { 10, 10 }
	for index, group in KEYS do
		local column = (index - 1) % 2 + 1
		local x = 14 + (column - 1) * COLUMN
		Theme.Label(help, group.Name, { Position = UDim2.fromOffset(x, y[column]), Size = UDim2.fromOffset(COLUMN - 20, ROW), TextColor3 = Theme.MUTED })
		y[column] += ROW + 2
		for _, row in group do
			if type(row) == "table" then
				local pair = row :: { string }
				Theme.Label(help, pair[1], { Position = UDim2.fromOffset(x, y[column]), Size = UDim2.fromOffset(134, ROW) })
				Theme.Label(help, pair[2], { Position = UDim2.fromOffset(x + 138, y[column]), Size = UDim2.fromOffset(COLUMN - 152, ROW), TextColor3 = Theme.MUTED })
				y[column] += ROW
			end
		end
		y[column] += 10
		tallest = math.max(tallest, y[column])
	end
	help.Size = UDim2.fromOffset(COLUMN * 2 + 14, tallest)
end

-- Letters are to be read from as far on a tall screen as on a small one.
local function Scale()
	local size = (workspace.CurrentCamera :: Camera).ViewportSize
	local scale = if size.Y >= 1800 then 2 elseif size.Y >= 1300 then 1.5 else 1
	Theme.Fit(size, scale)
end

function lay()
	local size = Theme.Over().AbsoluteSize
	if size.Y < 1 then
		return
	end
	local foot = Walk.Looking()
	main.Enabled = not hidden
	Stage.Named(not hidden)
	local most = size.Y - TOP - 160
	if high == 0 then
		high = math.floor(size.Y * 0.35)
	end
	high = math.clamp(high, 120, math.max(most, 120))
	local tall = if foot then math.min(LOW, high) else high
	local side = size.Y - TOP - tall
	left.Visible, right.Visible = not foot, not foot
	left.Position, left.Size = UDim2.fromOffset(0, TOP), UDim2.fromOffset(Library.WIDE, side)
	right.Position, right.Size = UDim2.new(1, -Inspector.WIDE, 0, TOP), UDim2.fromOffset(Inspector.WIDE, side)
	said.Position = UDim2.fromOffset(if foot then 12 else Library.WIDE + 12, TOP + 6)
	dock.Position, dock.Size = UDim2.fromOffset(0, size.Y - tall), UDim2.new(1, 0, 0, tall)
	if hidden then
		Stage.Free(0, 0, size.X, size.Y)
	else
		Stage.Free(Library.WIDE, TOP, size.X - Library.WIDE - Inspector.WIDE, side)
	end
	Walk.Lay(if hidden then size.Y else size.Y - tall)
	Timeline.Again()
end

local ASKS: { [Enum_KeyCode]: () -> () } = {
	[Enum.KeyCode.Home] = function() Desk.Seek(0) end,
	[Enum.KeyCode.End] = function() Desk.Seek(Desk.Show.Seconds) end,
	[Enum.KeyCode.Comma] = function() Desk.Seek(Desk.Nearest(Desk.Time() - Desk.Beat())) end,
	[Enum.KeyCode.Period] = function() Desk.Seek(Desk.Nearest(Desk.Time() + Desk.Beat())) end,
	[Enum.KeyCode.P] = Desk.Toggle,
	[Enum.KeyCode.L] = Desk.Lamps,
	[Enum.KeyCode.K] = function() help.Visible = not help.Visible end,
	[Enum.KeyCode.H] = function() Hide(not hidden) end,
	[Enum.KeyCode.Tab] = function() SetMode(if Desk.Mode == "Fly" then "Walk" else "Fly") end,
	[Enum.KeyCode.Delete] = Desk.Remove,
	[Enum.KeyCode.Backspace] = Desk.Remove,
}
local FLYING: { [Enum_KeyCode]: () -> () } = {
	[Enum.KeyCode.Space] = Desk.Toggle,
	[Enum.KeyCode.V] = Stage.NextView,
	[Enum.KeyCode.R] = function() Stage.View(1) end,
	[Enum.KeyCode.Z] = Stage.Focus,
	[Enum.KeyCode.B] = function() NewRack(Theme.Pointer()) end,
	[Enum.KeyCode.Left] = function() Desk.Nudge(-Desk.Beat() / 2, 0) end,
	[Enum.KeyCode.Right] = function() Desk.Nudge(Desk.Beat() / 2, 0) end,
	[Enum.KeyCode.Up] = function() Desk.Nudge(0, -1) end,
	[Enum.KeyCode.Down] = function() Desk.Nudge(0, 1) end,
}
local WITH: { [Enum_KeyCode]: () -> () } = {
	[Enum.KeyCode.Z] = function()
		Desk.Ask({ Op = if UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) then "Redo" else "Undo" })
	end,
	[Enum.KeyCode.Y] = function() Desk.Ask({ Op = "Redo" }) end,
	[Enum.KeyCode.S] = function() Desk.Ask({ Op = "Save" }) end,
	[Enum.KeyCode.C] = Desk.Copy,
	[Enum.KeyCode.V] = function() Desk.Paste(Desk.Time()) end,
	[Enum.KeyCode.D] = Desk.Duplicate,
	[Enum.KeyCode.A] = function()
		local ids: { number } = {}
		for id in Desk.Show.Cues do
			table.insert(ids, id)
		end
		Desk.Select(ids)
	end,
}

local function Keyboard()
	-- While a field is typed in no key counts as held, so this one is followed here.
	local held = false
	UserInputService.InputEnded:Connect(function(input: InputObject)
		held = held and input.KeyCode ~= Enum.KeyCode.LeftControl and input.KeyCode ~= Enum.KeyCode.RightControl
	end)
	UserInputService.InputBegan:Connect(function(input: InputObject)
		held = held or input.KeyCode == Enum.KeyCode.LeftControl or input.KeyCode == Enum.KeyCode.RightControl
		if input.KeyCode == Enum.KeyCode.Escape then
			Sheets.Close()
			help.Visible = false
			if hidden then
				Hide(false)
			end
			return
		end
		local control = UserInputService:IsKeyDown(Enum.KeyCode.LeftControl) or UserInputService:IsKeyDown(Enum.KeyCode.RightControl)
		local typing = UserInputService:GetFocusedTextBox()
		if held and typing ~= nil and input.KeyCode == Enum.KeyCode.S and not Sheets.IsOpen() then
			-- What is being typed, such as the name of the show, is part of what is saved.
			(typing :: TextBox):ReleaseFocus()
			task.delay(0.05, WITH[Enum.KeyCode.S])
			return
		end
		if input.UserInputType ~= Enum.UserInputType.Keyboard or typing ~= nil or Sheets.IsOpen() then
			return
		end
		local act = if control then WITH[input.KeyCode] else ASKS[input.KeyCode] or (if Desk.Mode == "Fly" then FLYING[input.KeyCode] else nil)
		if act ~= nil then
			act()
		end
	end)
end

-- The clock and the playhead have a layer to themselves, as they are new in every frame.
local function BuildClock(): () -> ()
	local layer = Theme.Screen("FireworkClock", 12)
	local time = Theme.Label(layer, "", { Name = "Time", Font = Theme.MONO, TextSize = 14, AnchorPoint = Vector2.new(0, 0), Position = UDim2.new(0.5, -12, 0, 0), Size = UDim2.fromOffset(82, TOP) })
	local rest = Theme.Label(layer, "", { Name = "Rest", Font = Theme.MONO, TextColor3 = Theme.MUTED, Position = UDim2.new(0.5, 66, 0, 0), Size = UDim2.fromOffset(130, TOP) })
	local head = Theme.Make("Frame", layer, { Name = "Playhead", BackgroundColor3 = Theme.ACCENT })
	local flag = Theme.Make("Frame", head, { BackgroundColor3 = Theme.ACCENT, Position = UDim2.fromOffset(-3, 0), Size = UDim2.fromOffset(7, 5) })
	flag.Name = "Flag"
	local was, wasRest, fresh = "", "", true
	local wasSeen, wasAt = true, Vector3.zero
	Desk.On({ "Show" }, function()
		fresh = true
	end)
	return function()
		layer.Enabled = main.Enabled
		if Desk.Said ~= "" and os.clock() - Desk.SaidAt > 6 then
			Desk.Said = ""
			Desk.Tell("Said")
		end
		local now, playing = Desk.Time(), Desk.Playing()
		-- Every change has the engine lay the editor out again, so a running clock shows tenths.
		local text = if playing then Theme.Tenths(now) else Theme.Clock(now)
		if text ~= was or fresh then
			was, fresh = text, false
			time.Text = text
			local beat = math.floor((now - Desk.Show.First) / Desk.Beat() + 0.001)
			local more = `/ {Theme.Clock(Desk.Show.Seconds)}  {beat // 4 + 1}.{beat % 4 + 1}`
			if more ~= wasRest then
				wasRest = more
				rest.Text = more
			end
		end
		local x, y, tall, seen = Timeline.Head(now, playing)
		if seen ~= wasSeen then
			wasSeen, head.Visible = seen, seen
		end
		local spot = Vector3.new(math.round(x), y, tall)
		if seen and spot ~= wasAt then
			wasAt = spot
			head.Position, head.Size = UDim2.fromOffset(spot.X, y), UDim2.fromOffset(1, tall)
		end
	end
end

function FireworkDesk.Start(options: Options)
	local player = Players.LocalPlayer
	if player == nil then
		return
	end
	-- Nothing to talk about here, and its line lies where the timeline is.
	task.spawn(function()
		local gui = player:WaitForChild("PlayerGui", 30)
		local chat = if gui ~= nil then gui:WaitForChild("Chat", 10) else nil
		if chat ~= nil then
			(chat :: any).Enabled = false
		end
	end)
	Stage.Build(options.View, options.Lens)
	Scale()
	if options.Still then
		-- The whole window is the picture, also once it has got its size.
		local function Whole()
			local size = Theme.Over().AbsoluteSize
			Stage.Free(0, 0, size.X, size.Y)
		end
		Theme.Over():GetPropertyChangedSignal("AbsoluteSize"):Connect(Whole)
		Whole()
		Stage.Named(false)
		Desk.Hello()
		RunService.RenderStepped:Connect(Desk.Step)
		return
	end
	Theme.Grip = function()
		local selected, rack = Desk.Selected, Desk.Rack
		return function(run: () -> ())
			local nowSelected, nowRack = Desk.Selected, Desk.Rack
			Desk.Selected, Desk.Rack = selected, rack
			run()
			Desk.Selected, Desk.Rack = nowSelected, nowRack
		end
	end
	main = Theme.Screen("FireworkEditor", 10)
	BuildHelp()
	BuildTop()
	left = Theme.Make("Frame", main, { Name = "Library", Active = true })
	Library.Build(left, Stage.Drop)
	Theme.Rule(left, false, UDim.new(1, -1))
	right = Theme.Make("Frame", main, { Name = "Inspector", Active = true })
	Inspector.Build(right)
	Theme.Rule(right, false, UDim.new(0, 0))
	BuildDock()
	Walk.Build()
	Scale()
	lay()
	Desk.On({ "Lay" }, lay)
	Theme.Over():GetPropertyChangedSignal("AbsoluteSize"):Connect(function()
		Desk.Tell("Lay")
	end)
	Keyboard()
	Desk.Hello()
	local clock = BuildClock()
	local size, looked = Vector2.zero, false
	RunService.RenderStepped:Connect(function(delta: number)
		local now = (workspace.CurrentCamera :: Camera).ViewportSize
		if now ~= size then
			size = now
			Scale()
		end
		if Walk.Looking() ~= looked then
			looked = Walk.Looking()
			Desk.Tell("Lay")
		end
		Theme.Step()
		Desk.Step()
		Walk.Step(delta)
		Preview.Step()
		Timeline.Step()
		clock()
	end)
	if options.Walk then
		task.spawn(function()
			while not Desk.Ready do
				task.wait()
			end
			SetMode("Walk")
		end)
	end
end

return FireworkDesk
