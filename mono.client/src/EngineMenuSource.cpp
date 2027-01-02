#include <client/EngineMenu.hpp>

// The menu's program. It is part of this binary on purpose: nothing reads it from a game, a
// plugin folder or the assets, so nobody can hand the engine another one.

namespace client {

	namespace {
		constexpr std::string_view SOURCE =
			R"LUAU(
-- The engine's Escape menu. `menu` is the host: it tells rows and steps to the function given
-- to `Listen`, and takes `Set`, `Reset`, `Press`, `Leave` and `Resume`. It checks each again.
local Players = game:GetService('Players')

local PAGES = { 'Graphics', 'Display', 'Sound', 'Controls', 'Game' }
local PANEL = Color3.fromRGB(10, 10, 10)
local RAISED = Color3.fromRGB(18, 18, 18)
local LINE = Color3.fromRGB(31, 31, 35)
local EDGE = Color3.fromRGB(63, 63, 70)
local WHITE = Color3.new(1, 1, 1)
local DIM = Color3.fromRGB(140, 140, 150)
local GREY = Color3.fromRGB(161, 161, 170)
local FAINT = Color3.fromRGB(113, 113, 122)
local ACCENT = Color3.fromRGB(59, 130, 246)
local WIDE, HIGH = 720, 560
-- Narrower than this a row's control stands under its name.
local NARROW = 560
local CONTROL = 300
local RESET = 52

-- What the host said last.
local rows, actions, leaveText = {}, {}, 'Quit'
local touch = false
-- Where the person is. `selected` counts the page's rows, then Resume and Leave.
local page = PAGES[1]
local selected = 1
-- The row whose choices are listed under it, and which of them is picked.
local opened, picked = nil, 1
-- A host's no to one row, until the row is tried again.
local refusedId, refusedWhy = nil, ''
-- The slider that is held.
local drag = nil
local follow = false
local narrow = false
local paint

-- Writes a property only when it differs, so that a still menu stays one.
local held = setmetatable({}, { __mode = 'k' })
local function set(object, property, value)
	local known = held[object]
	if not known then
		known = {}
		held[object] = known
	end
	if known[property] == value then return end
	known[property] = value
	object[property] = value
end

local function make(class, parent, properties)
	local made = Instance.new(class)
	for name, value in properties do made[name] = value end
	made.Parent = parent
	return made
end

local function box(parent, name, properties)
	local made = make('Frame', nil, { Name = name, BorderSizePixel = 0, BackgroundTransparency = 1 })
	for property, value in properties do made[property] = value end
	made.Parent = parent
	return made
end

local function label(parent, name, properties)
	local made = make('TextLabel', nil, {
		Name = name,
		BackgroundTransparency = 1,
		BorderSizePixel = 0,
		Font = Enum.Font.Regular,
		TextSize = 14,
		TextColor3 = WHITE,
		TextXAlignment = Enum.TextXAlignment.Left,
		TextTruncate = Enum.TextTruncate.AtEnd,
	})
	for property, value in properties do made[property] = value end
	made.Parent = parent
	return made
end

local function button(parent, name, properties)
	local made = make('TextButton', nil, {
		Name = name,
		BackgroundColor3 = RAISED,
		BorderSizePixel = 0,
		AutoButtonColor = false,
		Font = Enum.Font.Regular,
		TextSize = 14,
		TextColor3 = WHITE,
		Text = '',
	})
	for property, value in properties do made[property] = value end
	made.Parent = parent
	return made
end

local function outline(parent, colour)
	return make('UIStroke', parent, {
		Color = colour,
		Thickness = 1,
		ApplyStrokeMode = Enum.ApplyStrokeMode.Border,
	})
end

local player = Players.LocalPlayer
local screen = make('ScreenGui', player:WaitForChild('PlayerGui', 5), {
	Name = 'EngineMenu',
	ResetOnSpawn = false,
	IgnoreGuiInset = true,
})
box(screen, 'Shade', {
	Size = UDim2.fromScale(1, 1),
	BackgroundColor3 = Color3.new(0, 0, 0),
	BackgroundTransparency = 0.45,
	Active = true,
})
local panel = box(screen, 'Panel', {
	AnchorPoint = Vector2.new(0.5, 0.5),
	Position = UDim2.fromScale(0.5, 0.5),
	BackgroundColor3 = PANEL,
	BackgroundTransparency = 0,
	Active = true,
})
outline(panel, LINE)
local tabs = box(panel, 'Tabs', {})
local tabRule = box(panel, 'TabRule', { BackgroundColor3 = LINE, BackgroundTransparency = 0 })
local body = make('ScrollingFrame', panel, {
	Name = 'Rows',
	BackgroundTransparency = 1,
	BorderSizePixel = 0,
	ScrollBarThickness = 4,
	ScrollBarImageColor3 = EDGE,
	ScrollingDirection = Enum.ScrollingDirection.Y,
	ElasticBehavior = Enum.ElasticBehavior.Never,
	CanvasSize = UDim2.new(),
	AutomaticCanvasSize = Enum.AutomaticSize.Y,
})
make('UIListLayout', body, { SortOrder = Enum.SortOrder.LayoutOrder })
local footRule = box(panel, 'FootRule', { BackgroundColor3 = LINE, BackgroundTransparency = 0 })
local foot = box(panel, 'Foot', {})
local resume = button(foot, 'Resume', { Text = 'Resume' })
local resumeLine = outline(resume, EDGE)
local leave = button(foot, 'Leave', { AnchorPoint = Vector2.new(1, 0) })
local leaveLine = outline(leave, EDGE)
local hint = label(foot, 'Hint', {
	AnchorPoint = Vector2.new(0.5, 0),
	TextColor3 = FAINT,
	TextSize = 12,
	TextXAlignment = Enum.TextXAlignment.Center,
	Text = 'Arrows  move and change     Enter  choose     Backspace  reset     Q E  page     Esc  back',
})

local tabOf = {}
local function turnTo(name)
	page = name
	selected = 1
	opened = nil
	drag = nil
	body.CanvasPosition = Vector2.zero
	paint()
end
for index, name in PAGES do
	local tab = button(tabs, name, {
		Size = UDim2.fromScale(1 / #PAGES, 1),
		Position = UDim2.fromScale((index - 1) / #PAGES, 0),
		BackgroundTransparency = 1,
		Text = name,
	})
	local mark = box(tab, 'Mark', {
		AnchorPoint = Vector2.new(0, 1),
		Position = UDim2.fromScale(0, 1),
		Size = UDim2.new(1, 0, 0, 2),
		BackgroundColor3 = ACCENT,
		BackgroundTransparency = 0,
	})
	tabOf[name] = { Tab = tab, Mark = mark }
	tab.Activated:Connect(function() turnTo(name) end)
end

-- The rows of the page that is shown, the game's own among them.
local function shownRows()
	local list = {}
	for _, row in rows do
		if row.Page == page then table.insert(list, row) end
	end
	if page == 'Game' then
		for _, action in actions do
			table.insert(list, { Id = 'game:' .. action.Id, Action = action.Id, Label = action.Label, Kind = 'press', Shown = 'Select', Choices = {} })
		end
		if #list == 0 then
			table.insert(list, { Id = 'none', Label = 'This game has no rows of its own.', Kind = 'text', Choices = {} })
		end
	end
	return list
end
local shown = {}

local function free(row) return (row.Refusal or '') == '' end

local function change(row, value)
	refusedId = nil
	if free(row) and value ~= row.Value then menu.Set(row.Id, value) end
end

local function indexOf(row)
	for index, choice in row.Choices do
		if choice.Value == row.Value then return index end
	end
	return 0
end

-- The next choice that can be had, without running round the end.
local function stepChoice(row, direction)
	local at = indexOf(row) + direction
	while row.Choices[at] do
		if row.Choices[at].Refusal == '' then
			change(row, row.Choices[at].Value)
			return
		end
		at += direction
	end
end

local function numberText(value) return string.format('%.6g', value) end

local function setNumber(row, value)
	local step = row.Step
	if step > 0 then value = row.Minimum + math.round((value - row.Minimum) / step) * step end
	change(row, numberText(math.clamp(value, row.Minimum, row.Maximum)))
end

local function numberOf(row) return tonumber(row.Value) or row.Minimum end

local function press(row)
	refusedId = nil
	if not free(row) then return end
	if row.Action then menu.Press(row.Action) else menu.Set(row.Id, '') end
end

local function toggle(row) change(row, if row.Value == 'on' then 'off' else 'on') end

local function openChoices(row)
	if not free(row) then return end
	opened = if opened == row.Id then nil else row.Id
	picked = math.max(indexOf(row), 1)
	follow = true
	paint()
end

local function choose(row, index)
	local choice = row.Choices[index]
	if not choice or choice.Refusal ~= '' then return end
	opened = nil
	change(row, choice.Value)
	paint()
end

local function startDrag(row, track)
	if not free(row) then return end
	refusedId = nil
	drag = { Id = row.Id, Track = track }
end

local function select(index)
	if selected == index then return end
	selected = index
	paint()
end

)LUAU"
			// Two literals: one compiler takes no longer one.
			R"LUAU(-- One row on the screen. Its parts are made for its kind and then only written to.
local widgets = {}
local function build(row)
	local w = { Row = row, Kind = row.Kind, Choices = {} }
	w.Frame = box(body, row.Id, { Size = UDim2.fromScale(1, 0), AutomaticSize = Enum.AutomaticSize.Y, BackgroundColor3 = RAISED, Active = true })
	make('UIListLayout', w.Frame, { SortOrder = Enum.SortOrder.LayoutOrder })
	w.Line = box(w.Frame, 'Line', { LayoutOrder = 1 })
	w.Label = label(w.Line, 'Label', {})
	w.Note = label(w.Frame, 'Note', {
		LayoutOrder = 2,
		Size = UDim2.fromScale(1, 0),
		AutomaticSize = Enum.AutomaticSize.Y,
		TextColor3 = DIM,
		TextSize = 13,
		TextWrapped = true,
		TextTruncate = Enum.TextTruncate.None,
		TextYAlignment = Enum.TextYAlignment.Top,
	})
	w.NotePad = make('UIPadding', w.Note, { PaddingLeft = UDim.new(0, 16), PaddingRight = UDim.new(0, 16), PaddingBottom = UDim.new(0, 8) })
	if row.Kind == 'text' then return w end

	w.Mark = box(w.Line, 'Mark', { Size = UDim2.new(0, 2, 1, 0), BackgroundColor3 = ACCENT, BackgroundTransparency = 0 })
	w.Reset = button(w.Line, 'Reset', {
		AnchorPoint = Vector2.new(1, 0),
		BackgroundTransparency = 1,
		TextColor3 = GREY,
		TextSize = 12,
		Text = 'Reset',
	})
	w.Reset.Activated:Connect(function()
		refusedId = nil
		menu.Reset(w.Row.Id)
	end)
	w.Control = box(w.Line, 'Control', { AnchorPoint = Vector2.new(1, 0) })
	local last
	w.Frame.MouseMoved:Connect(function(x, y)
		-- A list that scrolls under a still pointer is not a move.
		local at = x * 65536 + y
		if touch or at == last then return end
		last = at
		select(w.Index)
	end)

	if row.Kind == 'choice' then
		w.Before = button(w.Control, 'Before', { Text = '<', TextColor3 = GREY })
		w.Value = button(w.Control, 'Value', { TextTruncate = Enum.TextTruncate.AtEnd })
		w.After = button(w.Control, 'After', { AnchorPoint = Vector2.new(1, 0), Position = UDim2.fromScale(1, 0), Text = '>', TextColor3 = GREY })
		w.ControlLine = outline(w.Control, LINE)
		w.Before.Activated:Connect(function() stepChoice(w.Row, -1) end)
		w.After.Activated:Connect(function() stepChoice(w.Row, 1) end)
		w.Value.Activated:Connect(function() openChoices(w.Row) end)
	elseif row.Kind == 'toggle' then
		w.ControlLine = outline(w.Control, LINE)
		w.Off = button(w.Control, 'Off', { Size = UDim2.fromScale(0.5, 1), Text = 'Off' })
		w.On = button(w.Control, 'On', { Size = UDim2.fromScale(0.5, 1), Position = UDim2.fromScale(0.5, 0), Text = 'On' })
		w.Off.Activated:Connect(function() change(w.Row, 'off') end)
		w.On.Activated:Connect(function() change(w.Row, 'on') end)
	elseif row.Kind == 'range' then
		w.Track = button(w.Control, 'Track', { Size = UDim2.new(1, -92, 1, 0), BackgroundTransparency = 1 })
		w.Rail = box(w.Track, 'Rail', {
			AnchorPoint = Vector2.new(0, 0.5),
			Position = UDim2.fromScale(0, 0.5),
			Size = UDim2.new(1, 0, 0, 4),
			BackgroundColor3 = EDGE,
			BackgroundTransparency = 0,
		})
		w.Fill = box(w.Rail, 'Fill', { BackgroundColor3 = ACCENT, BackgroundTransparency = 0 })
		w.Knob = box(w.Track, 'Knob', { AnchorPoint = Vector2.new(0.5, 0.5), Size = UDim2.fromOffset(6, 16), BackgroundColor3 = WHITE, BackgroundTransparency = 0 })
		w.Value = label(w.Control, 'Value', {
			AnchorPoint = Vector2.new(1, 0),
			Position = UDim2.fromScale(1, 0),
			Size = UDim2.new(0, 84, 1, 0),
			Font = Enum.Font.Code,
			TextSize = 13,
			TextXAlignment = Enum.TextXAlignment.Right,
		})
		w.Track.MouseButton1Down:Connect(function() startDrag(w.Row, w.Track) end)
		w.Track.InputEnded:Connect(function()
			if drag then drag.Ended = true end
		end)
	else
		w.ControlLine = outline(w.Control, EDGE)
		w.Value = button(w.Control, 'Value', { Size = UDim2.fromScale(1, 1), TextTruncate = Enum.TextTruncate.AtEnd })
		w.Value.Activated:Connect(function() press(w.Row) end)
	end
	return w
end

local function paintChoices(w, height)
	local row = w.Row
	local count = if opened == row.Id then #row.Choices else 0
	for index = #w.Choices, count + 1, -1 do
		w.Choices[index].Button:Destroy()
		w.Choices[index] = nil
	end
	for index = 1, count do
		local item = w.Choices[index]
		if not item then
			item = { Button = button(w.Frame, 'Choice' .. index, { LayoutOrder = 2 + index }) }
			item.Name = label(item.Button, 'Name', { Position = UDim2.fromOffset(32, 0) })
			item.Why = label(item.Button, 'Why', {
				AnchorPoint = Vector2.new(1, 0),
				Position = UDim2.new(1, -16, 0, 0),
				TextColor3 = DIM,
				TextSize = 13,
				TextXAlignment = Enum.TextXAlignment.Right,
			})
			item.Dot = box(item.Button, 'Dot', { AnchorPoint = Vector2.new(0, 0.5), Position = UDim2.new(0, 16, 0.5, 0), Size = UDim2.fromOffset(6, 6), BackgroundColor3 = ACCENT, BackgroundTransparency = 0 })
			item.Button.Activated:Connect(function() choose(w.Row, index) end)
			w.Choices[index] = item
		end
		local choice = row.Choices[index]
		local can = choice.Refusal == ''
		set(item.Button, 'Size', UDim2.new(1, 0, 0, height))
		set(item.Button, 'BackgroundColor3', if index == picked then LINE else RAISED)
		local share = if can then 1 elseif narrow then 0.3 else 0.35
		set(item.Name, 'Size', UDim2.new(share, -40, 1, 0))
		set(item.Name, 'Text', choice.Label)
		set(item.Name, 'TextColor3', if can then WHITE else FAINT)
		set(item.Why, 'Size', UDim2.new(1 - share, -16, 1, 0))
		set(item.Why, 'Text', choice.Refusal)
		set(item.Why, 'Visible', not can)
		set(item.Dot, 'Visible', choice.Value == row.Value)
	end
end

local function paintRow(w, index)
	local row = w.Row
	w.Index = index
	local can = free(row)
	local here = index == selected
	local control = if touch then 44 else 28
	local stacked = narrow and row.Kind ~= 'text'
	local height = if stacked then control + 32 elseif touch then 52 else 36
	set(w.Frame, 'LayoutOrder', index)
	set(w.Frame, 'Visible', true)
	set(w.Line, 'Size', UDim2.new(1, 0, 0, height))
	set(w.Label, 'Text', row.Label)
	local note = if refusedId == row.Id then refusedWhy elseif not can then row.Refusal else row.Note or ''
	set(w.Note, 'Text', note)
	set(w.Note, 'Visible', note ~= '')
	set(w.NotePad, 'PaddingTop', UDim.new(0, if stacked then 6 else 0))
	set(w.Note, 'TextColor3', if refusedId == row.Id then WHITE else DIM)
	if row.Kind == 'text' then
		set(w.Label, 'Position', UDim2.fromOffset(16, 0))
		set(w.Label, 'Size', UDim2.new(1, -32, 1, 0))
		set(w.Label, 'TextColor3', GREY)
		set(w.Label, 'TextSize', 12)
		return
	end
	set(w.Frame, 'BackgroundTransparency', if here then 0 else 1)
	set(w.Mark, 'Visible', here)
	set(w.Label, 'TextColor3', if can then WHITE else FAINT)
	set(w.Label, 'Position', UDim2.fromOffset(16, 0))
	set(w.Label, 'Size', if stacked then UDim2.new(1, -16 - RESET - 16, 0, 30) else UDim2.new(1, -CONTROL - RESET - 40, 1, 0))
	set(w.Reset, 'Visible', row.Changed == true and can)
	set(w.Reset, 'Size', if stacked then UDim2.fromOffset(RESET, 30) else UDim2.new(0, RESET, 1, 0))
	set(w.Reset, 'Position', UDim2.new(1, -8, 0, 0))
	set(w.Control, 'Size', if stacked then UDim2.new(1, -32, 0, control) else UDim2.fromOffset(CONTROL, control))
	set(w.Control, 'Position', if stacked then UDim2.new(1, -16, 0, 30) else UDim2.new(1, -RESET - 16, 0, (height - control) / 2))

	local ink = if can then WHITE else FAINT
	if row.Kind == 'choice' then
		local at = indexOf(row)
		local function reaches(direction)
			local next = at + direction
			while row.Choices[next] do
				if row.Choices[next].Refusal == '' then return true end
				next += direction
			end
			return false
		end
		set(w.Before, 'Size', UDim2.new(0, control, 1, 0))
		set(w.After, 'Size', UDim2.new(0, control, 1, 0))
		set(w.Value, 'Size', UDim2.new(1, -2 * control, 1, 0))
		set(w.Value, 'Position', UDim2.fromOffset(control, 0))
		set(w.Value, 'Text', row.Shown)
		set(w.Value, 'TextColor3', ink)
		set(w.Before, 'TextColor3', if can and reaches(-1) then WHITE else EDGE)
		set(w.After, 'TextColor3', if can and reaches(1) then WHITE else EDGE)
	elseif row.Kind == 'toggle' then
		local on = row.Value == 'on'
		set(w.On, 'BackgroundColor3', if on and can then ACCENT else RAISED)
		set(w.Off, 'BackgroundColor3', if on or not can then RAISED else EDGE)
		set(w.On, 'TextColor3', if on and can then WHITE else FAINT)
		set(w.Off, 'TextColor3', if on or not can then FAINT else WHITE)
	elseif row.Kind == 'range' then
		local span = row.Maximum - row.Minimum
		local part = if span > 0 then math.clamp((numberOf(row) - row.Minimum) / span, 0, 1) else 0
		set(w.Fill, 'Size', UDim2.fromScale(part, 1))
		set(w.Fill, 'BackgroundColor3', if can then ACCENT else FAINT)
		set(w.Knob, 'Position', UDim2.fromScale(part, 0.5))
		set(w.Knob, 'BackgroundColor3', ink)
		set(w.Value, 'Text', row.Shown)
		set(w.Value, 'TextColor3', ink)
	else
		set(w.Value, 'Text', row.Shown)
		set(w.Value, 'TextColor3', ink)
	end
	paintChoices(w, if touch then 44 else 30)
end

-- Brings the picked row or choice into the list's window.
local function scrollTo()
	local w = shown[selected] and widgets[shown[selected].Id]
	if not w then return end
	local target = if opened == w.Row.Id and w.Choices[picked] then w.Choices[picked].Button else w.Frame
	local top = target.AbsolutePosition.Y - body.AbsolutePosition.Y + body.CanvasPosition.Y
	local high = body.AbsoluteWindowSize.Y
	local at = body.CanvasPosition.Y
	if selected == 1 and not opened then
		at = 0
	elseif top < at then
		at = top
	elseif top + target.AbsoluteSize.Y > at + high then
		at = top + target.AbsoluteSize.Y - high
	end
	if at ~= body.CanvasPosition.Y then body.CanvasPosition = Vector2.new(0, at) end
end

function paint()
	local room = screen.AbsoluteSize
	narrow = room.X > 0 and room.X < NARROW
	local bar = if touch then 48 else 40
	local wide = if narrow then room.X else math.min(WIDE, room.X - 32)
	local high = if narrow then room.Y else math.min(HIGH, room.Y - 32)
	set(panel, 'Size', UDim2.fromOffset(wide, high))
	set(tabs, 'Size', UDim2.new(1, 0, 0, bar))
	set(tabRule, 'Position', UDim2.fromOffset(0, bar))
	set(tabRule, 'Size', UDim2.new(1, 0, 0, 1))
	set(body, 'Position', UDim2.fromOffset(0, bar + 1))
	set(body, 'Size', UDim2.new(1, 0, 1, -bar - 2 - bar - 16))
	set(footRule, 'Position', UDim2.new(0, 0, 1, -bar - 17))
	set(footRule, 'Size', UDim2.new(1, 0, 0, 1))
	set(foot, 'Position', UDim2.new(0, 8, 1, -bar - 8))
	set(foot, 'Size', UDim2.new(1, -16, 0, bar))
	set(resume, 'Size', if narrow then UDim2.new(0.5, -4, 1, 0) else UDim2.new(0, 104, 1, 0))
	set(leave, 'Size', if narrow then UDim2.new(0.5, -4, 1, 0) else UDim2.new(0, 104, 1, 0))
	set(leave, 'Position', UDim2.fromScale(1, 0))
	set(leave, 'Text', leaveText)
	set(hint, 'Position', UDim2.fromScale(0.5, 0))
	set(hint, 'Size', UDim2.new(1, -224, 1, 0))
	set(hint, 'Visible', not touch and wide >= 700)
	for name, tab in tabOf do
		set(tab.Tab, 'TextColor3', if name == page then WHITE else GREY)
		set(tab.Mark, 'Visible', name == page)
	end

	shown = shownRows()
	local count = #shown
	if selected <= count and shown[selected].Kind == 'text' then
		-- A head of a group is read, not picked.
		local at = selected
		while at <= count and shown[at].Kind == 'text' do at += 1 end
		selected = at
	end
	selected = math.clamp(selected, 1, count + 2)
	local live = {}
	for index, row in shown do
		local w = widgets[row.Id]
		if w and w.Kind ~= row.Kind then
			w.Frame:Destroy()
			w = nil
		end
		if not w then
			w = build(row)
			widgets[row.Id] = w
		end
		w.Row = row
		live[row.Id] = true
		paintRow(w, index)
	end
	local known = {}
	for _, row in rows do known[row.Id] = true end
	for id, w in widgets do
		if live[id] then continue end
		if known[id] then
			set(w.Frame, 'Visible', false)
		else
			w.Frame:Destroy()
			widgets[id] = nil
		end
	end
	set(resumeLine, 'Color', if selected == count + 1 then ACCENT else EDGE)
	set(leaveLine, 'Color', if selected == count + 2 then ACCENT else EDGE)
end

local function move(direction)
	local count = #shown
	local at = selected
	if at > count then
		-- Resume and Leave stand side by side.
		at = if direction < 0 then count else 1
	else
		at += direction
	end
	while shown[at] and shown[at].Kind == 'text' do at += direction end
	if at < 1 or at > count then at = count + 1 end
	selected = at
	opened = nil
	follow = true
	paint()
end

local function turn(direction)
	local at = table.find(PAGES, page) + direction
	turnTo(PAGES[(at - 1) % #PAGES + 1])
end

local function act(step)
	local count = #shown
	local row = shown[selected]
	if step == 'previous' or step == 'next' then
		turn(if step == 'next' then 1 else -1)
	elseif step == 'back' then
		if not opened then
			menu.Resume()
			return
		end
		opened = nil
		paint()
	elseif opened and row and opened == row.Id then
		if step == 'up' or step == 'down' then
			picked = math.clamp(picked + (if step == 'down' then 1 else -1), 1, #row.Choices)
			follow = true
			paint()
		elseif step == 'accept' then
			choose(row, picked)
		end
	elseif step == 'up' or step == 'down' then
		move(if step == 'down' then 1 else -1)
	elseif not row then
		if step == 'accept' then
			if selected == count + 1 then menu.Resume() else menu.Leave() end
		elseif step == 'left' or step == 'right' then
			select(if step == 'left' then count + 1 else count + 2)
		end
	elseif step == 'reset' then
		if row.Changed and free(row) then
			refusedId = nil
			menu.Reset(row.Id)
		end
	elseif step == 'accept' then
		if row.Kind == 'choice' then
			openChoices(row)
		elseif row.Kind == 'toggle' then
			toggle(row)
		elseif row.Kind == 'press' then
			press(row)
		end
	else
		local direction = if step == 'right' then 1 else -1
		if row.Kind == 'choice' then
			stepChoice(row, direction)
		elseif row.Kind == 'toggle' then
			change(row, if direction > 0 then 'on' else 'off')
		elseif row.Kind == 'range' then
			setNumber(row, numberOf(row) + direction * row.Step)
		end
	end
end

-- A held slider follows the pointer wherever it goes. A finger has to go sideways first, or
-- lift where it landed, because it may be about to scroll.
local function pointed(at)
	if not drag then return end
	local w = widgets[drag.Id]
	if not w or not w.Track or opened then
		drag = nil
		return
	end
	if drag.Ended and drag.From and at.Touch and at.Down and not drag.Moved then
		-- The press ended and the finger is still there: it scrolls the list.
		drag = nil
		return
	end
	drag.From = drag.From or at.X
	if at.Touch and at.Down and not drag.Moved then
		if math.abs(at.X - drag.From) < 6 then return end
		drag.Moved = true
	end
	local left, wide = w.Track.AbsolutePosition.X, w.Track.AbsoluteSize.X
	if wide > 0 then
		local row = w.Row
		setNumber(row, row.Minimum + math.clamp((at.X - left) / wide, 0, 1) * (row.Maximum - row.Minimum))
	end
	if not at.Down then drag = nil end
end

resume.Activated:Connect(function() menu.Resume() end)
leave.Activated:Connect(function() menu.Leave() end)
screen:GetPropertyChangedSignal('AbsoluteSize'):Connect(function() paint() end)
body:GetPropertyChangedSignal('AbsoluteCanvasSize'):Connect(function()
	if follow then scrollTo() end
end)

local told = {
	open = function()
		selected = 1
		opened = nil
		drag = nil
		refusedId = nil
		body.CanvasPosition = Vector2.zero
	end,
	rows = function(value)
		rows = value.Rows
		actions = value.Game
		leaveText = value.Leave
		paint()
	end,
	touch = function(value)
		touch = value
		paint()
	end,
	step = function(value)
		follow = false
		act(value)
		if follow then scrollTo() end
	end,
	pointer = pointed,
	refused = function(value)
		refusedId, refusedWhy = value.Id, value.Why
		paint()
	end,
}
menu.Listen(function(what, value) told[what](value) end)
)LUAU";
	}

	std::string_view EngineMenuSource() {
		return SOURCE;
	}
}
