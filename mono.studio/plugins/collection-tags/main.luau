--!strict
-- Collection Tags: a panel for CollectionService tags.
--
-- The list shows every tag in the place. The box at the left of a row adds the
-- tag to the selection or removes it, and shows "-" when only some of the
-- selected instances carry it. The colour square switches the tag's drawing in
-- the viewport. Clicking a name opens its settings: name, group, icon, how it
-- is drawn, its colour, and the instances that carry it.

local Selection = game:GetService("Selection")
local CollectionService = game:GetService("CollectionService")
local RunService = game:GetService("RunService")

local TagManager = require("./TagManager")
local WorldView = require("./WorldView")

type TagInfo = TagManager.TagInfo

local BLACK = Color3.new(0, 0, 0)
local WHITE = Color3.new(1, 1, 1)
local DIM = Color3.fromRGB(140, 140, 140)
local LINE = Color3.fromRGB(48, 48, 48)
local RAISED = Color3.fromRGB(26, 26, 26)
local ROW = 22
local STRIP = 14
local INSTANCE_ROWS = 6

-- Preset colours, picked to stay apart from each other on black.
local PALETTE = {
	Color3.fromRGB(239, 83, 80),
	Color3.fromRGB(255, 152, 0),
	Color3.fromRGB(255, 235, 59),
	Color3.fromRGB(139, 195, 74),
	Color3.fromRGB(38, 166, 154),
	Color3.fromRGB(41, 182, 246),
	Color3.fromRGB(92, 107, 192),
	Color3.fromRGB(171, 71, 188),
	Color3.fromRGB(236, 64, 122),
	Color3.fromRGB(141, 110, 99),
	Color3.fromRGB(189, 189, 189),
	Color3.fromRGB(255, 255, 255),
}

local state = {
	search = "",
	open = nil :: string?,
	collapsed = {} :: { [string]: boolean },
	world = plugin:GetSetting("worldView") ~= false,
	message = "",
	dirty = true,
	worldDirty = true,
}

-- Makes an instance and sets its properties.
local function new(class: string, props: { [string]: any }, parent: Instance?): any
	local instance: any = (Instance.new :: any)(class)
	for key, value in props do
		instance[key] = value
	end
	if parent then
		instance.Parent = parent
	end
	return instance
end

local function label(props: { [string]: any }, parent: Instance): any
	local made = new("TextLabel", {
		BackgroundTransparency = 1,
		BorderSizePixel = 0,
		TextColor3 = WHITE,
		TextSize = 13,
		TextXAlignment = Enum.TextXAlignment.Left,
		TextTruncate = Enum.TextTruncate.AtEnd,
	}, parent)
	for key, value in props do
		made[key] = value
	end
	return made
end

local function button(props: { [string]: any }, parent: Instance, onClick: () -> ()): any
	local made = new("TextButton", {
		BackgroundColor3 = RAISED,
		BackgroundTransparency = 0,
		BorderColor3 = LINE,
		BorderSizePixel = 1,
		AutoButtonColor = false,
		TextColor3 = WHITE,
		TextSize = 13,
	}, parent)
	for key, value in props do
		made[key] = value
	end
	made.Activated:Connect(onClick)
	return made
end

local function field(props: { [string]: any }, parent: Instance, onCommit: (text: string) -> ()): any
	local made = new("TextBox", {
		BackgroundColor3 = BLACK,
		BorderColor3 = LINE,
		BorderSizePixel = 1,
		ClearTextOnFocus = false,
		TextColor3 = WHITE,
		PlaceholderColor3 = DIM,
		TextSize = 13,
		TextXAlignment = Enum.TextXAlignment.Left,
	}, parent)
	for key, value in props do
		made[key] = value
	end
	made.FocusLost:Connect(function(_enterPressed: boolean)
		onCommit(made.Text)
	end)
	return made
end

local function selected(): { Instance }
	return Selection:Get()
end

local function say(message: string)
	state.message = message
	state.dirty = true
end

local function changed()
	state.dirty = true
	state.worldDirty = true
end

-- Runs a panel edit, showing its error rather than raising out of a click.
local function edit(action: () -> ())
	local ok, failure = pcall(action)
	if not ok then
		say(tostring(failure))
	end
	changed()
end

-- --- the widget -------------------------------------------------------------

local info = DockWidgetPluginGuiInfo.new(
	Enum.InitialDockState.Right,
	plugin:GetSetting("open") == true,
	false,
	300,
	560,
	220,
	260
)
local widget = plugin:CreateDockWidgetPluginGui("CollectionTags", info)
widget.Title = "Collection Tags"
-- Listed as a toggle in Studio's Windows menu, beside Explorer and Properties.
widget.WindowsMenuSection = "General"

-- The button joins Studio's View tab rather than making a tab of its own.
local toolbar = plugin:CreateToolbar("Collection Tags", "atomic.default-studio/view")
local toggle = toolbar:CreateButton("collection-tags", "Show or hide Collection Tags", "", "Tags")
toggle:SetActive(widget.Enabled)

local function setOpen(open: boolean)
	widget.Enabled = open
	toggle:SetActive(open)
	plugin:SetSetting("open", open)
	if open then
		state.dirty = true
	end
end

toggle.Click:Connect(function()
	setOpen(not widget.Enabled)
end)
widget:BindToClose(function()
	setOpen(false)
end)

local root = new("Frame", {
	Name = "Root",
	Size = UDim2.fromScale(1, 1),
	BackgroundColor3 = BLACK,
	BorderSizePixel = 0,
}, widget)

local search = field({
	Name = "Search",
	Position = UDim2.fromOffset(4, 2),
	Size = UDim2.new(1, -84, 0, 20),
	PlaceholderText = "search or new tag",
}, root, function(text: string)
	state.search = text
	state.dirty = true
end)

local function createFromSearch()
	edit(function()
		local name, why = TagManager.Create(search.Text)
		if name == nil then
			say(why or "")
			return
		end
		search.Text = ""
		state.search = ""
		state.open = name
		say("")
	end)
end

button({
	Name = "Create",
	Text = "+",
	Position = UDim2.new(1, -76, 0, 2),
	Size = UDim2.fromOffset(22, 20),
}, root, createFromSearch)

local worldButton = button({
	Name = "World",
	Text = "World",
	Position = UDim2.new(1, -50, 0, 2),
	Size = UDim2.fromOffset(46, 20),
}, root, function()
	state.world = not state.world
	plugin:SetSetting("worldView", state.world)
	changed()
end)

local status = label({
	Name = "Status",
	Position = UDim2.fromOffset(6, 24),
	Size = UDim2.new(1, -12, 0, 18),
	TextColor3 = DIM,
	TextSize = 12,
}, root)

local list = new("ScrollingFrame", {
	Name = "List",
	Position = UDim2.fromOffset(0, 44),
	Size = UDim2.new(1, 0, 1, -44),
	BackgroundTransparency = 1,
	BorderSizePixel = 0,
	ScrollBarThickness = 6,
	ScrollBarImageColor3 = LINE,
	CanvasSize = UDim2.new(),
}, root)

local detail = new("ScrollingFrame", {
	Name = "Detail",
	Position = UDim2.fromScale(0, 0.45),
	Size = UDim2.fromScale(1, 0.55),
	BackgroundColor3 = BLACK,
	BorderColor3 = LINE,
	BorderSizePixel = 1,
	ScrollBarThickness = 6,
	ScrollBarImageColor3 = LINE,
	Visible = false,
}, root)

-- --- the list ---------------------------------------------------------------

local function matches(tag: TagInfo): boolean
	if state.search == "" then
		return true
	end
	local needle = string.lower(state.search)
	return string.find(string.lower(tag.Name), needle, 1, true) ~= nil
		or string.find(string.lower(tag.Group), needle, 1, true) ~= nil
end

local MEMBERSHIP_TEXT = { all = "x", some = "-", none = "" }

local function tagRow(tag: TagInfo, y: number, chosen: { Instance })
	local row = new("Frame", {
		Name = tag.Name,
		Position = UDim2.fromOffset(0, y),
		Size = UDim2.new(1, -8, 0, ROW),
		BackgroundColor3 = RAISED,
		BackgroundTransparency = if state.open == tag.Name then 0 else 1,
		BorderSizePixel = 0,
	}, list)

	local membership = TagManager.Membership(chosen, tag.Name)
	button({
		Name = "Apply",
		Text = MEMBERSHIP_TEXT[membership],
		Position = UDim2.fromOffset(6, 3),
		Size = UDim2.fromOffset(16, 16),
		BackgroundColor3 = BLACK,
		BorderColor3 = if #chosen > 0 then DIM else LINE,
	}, row, function()
		local current = selected()
		if #current == 0 then
			say("select instances to tag them")
			return
		end
		edit(function()
			local on = TagManager.Membership(current, tag.Name) ~= "all"
			local count, why = TagManager.Apply(current, tag.Name, on)
			say(if count == nil then why or "" else "")
		end)
	end)

	button({
		Name = "Visible",
		Text = "",
		Position = UDim2.fromOffset(28, 5),
		Size = UDim2.fromOffset(12, 12),
		BackgroundColor3 = tag.Color,
		BackgroundTransparency = if tag.Visible then 0 else 1,
		BorderColor3 = tag.Color,
	}, row, function()
		edit(function()
			TagManager.Set(tag.Name, "Visible", not tag.Visible)
		end)
	end)

	local left = 46
	if tag.Icon ~= "" then
		label({ Text = tag.Icon, Position = UDim2.fromOffset(46, 0), Size = UDim2.fromOffset(18, ROW) }, row)
		left = 66
	end

	button({
		Name = "Name",
		Text = tag.Name,
		Position = UDim2.fromOffset(left, 0),
		Size = UDim2.new(1, -(left + 40), 0, ROW),
		BackgroundTransparency = 1,
		BorderSizePixel = 0,
		TextXAlignment = Enum.TextXAlignment.Left,
		TextTruncate = Enum.TextTruncate.AtEnd,
	}, row, function()
		state.open = if state.open == tag.Name then nil else tag.Name
		state.dirty = true
	end)

	label({
		Name = "Count",
		Text = tostring(#TagManager.Tagged(tag.Name)),
		Position = UDim2.new(1, -38, 0, 0),
		Size = UDim2.fromOffset(32, ROW),
		TextColor3 = DIM,
		TextXAlignment = Enum.TextXAlignment.Right,
	}, row)
end

local function groupRow(group: string, y: number)
	local folded = state.collapsed[group] == true
	button({
		Name = "Group " .. group,
		Text = (if folded then "+ " else "- ") .. group,
		Position = UDim2.fromOffset(0, y),
		Size = UDim2.new(1, -8, 0, ROW),
		BackgroundTransparency = 1,
		BorderSizePixel = 0,
		TextColor3 = DIM,
		TextXAlignment = Enum.TextXAlignment.Left,
	}, list, function()
		state.collapsed[group] = not folded
		state.dirty = true
	end)
end

local function renderList(tags: { TagInfo }, chosen: { Instance })
	list:ClearAllChildren()
	local y = 0
	local group: string? = nil
	for _, tag in tags do
		if matches(tag) then
			if tag.Group ~= "" and tag.Group ~= group then
				group = tag.Group
				groupRow(tag.Group, y)
				y += ROW
			end
			if tag.Group == "" or not state.collapsed[tag.Group] then
				tagRow(tag, y, chosen)
				y += ROW
			end
		end
	end
	if y == 0 then
		label({
			Text = if state.search ~= "" then "no match; + makes it" else "no tags yet",
			Position = UDim2.fromOffset(8, 0),
			Size = UDim2.new(1, -16, 0, ROW),
			TextColor3 = DIM,
		}, list)
	end
	list.CanvasSize = UDim2.fromOffset(0, y)
end

-- --- the open tag's settings -----------------------------------------------

local function line(y: number, caption: string): number
	label({ Text = caption, Position = UDim2.fromOffset(8, y), Size = UDim2.fromOffset(52, ROW), TextColor3 = DIM }, detail)
	return y
end

local function strip(y: number, steps: number, colorAt: (number) -> Color3, current: number, pick: (number) -> ())
	for index = 0, steps - 1 do
		local position = index / (steps - 1)
		local near = math.abs(position - current) <= 0.5 / (steps - 1)
		button({
			Name = "Step",
			Text = "",
			Position = UDim2.new(index / steps, 0, 0, y),
			Size = UDim2.new(1 / steps, 0, 0, STRIP),
			BackgroundColor3 = colorAt(position),
			BorderColor3 = WHITE,
			BorderSizePixel = if near then 1 else 0,
		}, detail, function()
			pick(position)
		end)
	end
end

local function renderDetail(tags: { TagInfo })
	detail:ClearAllChildren()
	local open: TagInfo? = nil
	for _, tag in tags do
		if tag.Name == state.open then
			open = tag
		end
	end
	if open == nil then
		state.open = nil
		detail.Visible = false
		list.Size = UDim2.new(1, 0, 1, -44)
		return
	end
	local tag: TagInfo = open
	detail.Visible = true
	list.Size = UDim2.new(1, 0, 0.45, -44)

	local function set(key: string, value: any)
		edit(function()
			TagManager.Set(tag.Name, key, value)
		end)
	end

	local y = 4
	field({
		Name = "Rename",
		Text = tag.Name,
		Position = UDim2.fromOffset(60, line(y, "Name")),
		Size = UDim2.new(1, -68, 0, 20),
	}, detail, function(text: string)
		if text == tag.Name then
			return
		end
		edit(function()
			local ok, why = TagManager.Rename(tag.Name, text)
			if ok then
				state.open = string.match(text, "^%s*(.-)%s*$")
				say("")
			else
				say(why or "")
			end
		end)
	end)
	y += ROW + 2

	field({
		Name = "Group",
		Text = tag.Group,
		PlaceholderText = "none",
		Position = UDim2.fromOffset(60, line(y, "Group")),
		Size = UDim2.new(1, -68, 0, 20),
	}, detail, function(text: string)
		if text ~= tag.Group then
			set("Group", text)
		end
	end)
	y += ROW + 2

	field({
		Name = "Icon",
		Text = tag.Icon,
		PlaceholderText = "a character or two",
		Position = UDim2.fromOffset(60, line(y, "Icon")),
		Size = UDim2.new(1, -68, 0, 20),
	}, detail, function(text: string)
		if text ~= tag.Icon then
			set("Icon", text)
		end
	end)
	y += ROW + 2

	line(y, "Draw")
	for index, draw in TagManager.DRAW_TYPES do
		local chosen = tag.DrawType == draw
		button({
			Name = "Draw " .. draw,
			Text = draw,
			Position = UDim2.new((index - 1) / 5, 60 - (index - 1) * 68 / 5, 0, y),
			Size = UDim2.new(0.2, -68 / 5 - 2, 0, 20),
			BackgroundColor3 = if chosen then WHITE else RAISED,
			TextColor3 = if chosen then BLACK else WHITE,
			TextSize = 12,
		}, detail, function()
			set("DrawType", draw)
		end)
	end
	y += ROW + 2

	button({
		Name = "Shown",
		Text = if tag.Visible then "Drawn" else "Hidden",
		Position = UDim2.fromOffset(60, y),
		Size = UDim2.new(0.5, -34, 0, 20),
		TextColor3 = if tag.Visible then WHITE else DIM,
	}, detail, function()
		set("Visible", not tag.Visible)
	end)
	button({
		Name = "OnTop",
		Text = if tag.AlwaysOnTop then "On top" else "Depth tested",
		Position = UDim2.new(0.5, 30, 0, y),
		Size = UDim2.new(0.5, -38, 0, 20),
		TextColor3 = if tag.AlwaysOnTop then WHITE else DIM,
	}, detail, function()
		set("AlwaysOnTop", not tag.AlwaysOnTop)
	end)
	y += ROW + 2

	line(y, "Colour")
	new("Frame", {
		Position = UDim2.fromOffset(60, y + 2),
		Size = UDim2.fromOffset(16, 16),
		BackgroundColor3 = tag.Color,
		BorderSizePixel = 0,
	}, detail)
	field({
		Name = "Hex",
		Text = tag.Color:ToHex(),
		Position = UDim2.fromOffset(82, y),
		Size = UDim2.new(1, -90, 0, 20),
	}, detail, function(text: string)
		if string.lower(text) == tag.Color:ToHex() then
			return
		end
		local ok, color = pcall(Color3.fromHex, text)
		if ok then
			set("Color", color)
		else
			say("a colour is six hex digits")
		end
	end)
	y += ROW + 2

	local hue, saturation, value = tag.Color:ToHSV()
	strip(y, 24, function(at: number): Color3
		return Color3.fromHSV(at, 1, 1)
	end, hue, function(at: number)
		set("Color", Color3.fromHSV(at, math.max(saturation, 0.5), math.max(value, 0.5)))
	end)
	y += STRIP + 3
	strip(y, 12, function(at: number): Color3
		return Color3.fromHSV(hue, at, math.max(value, 0.2))
	end, saturation, function(at: number)
		set("Color", Color3.fromHSV(hue, at, value))
	end)
	y += STRIP + 3
	strip(y, 12, function(at: number): Color3
		return Color3.fromHSV(hue, saturation, at)
	end, value, function(at: number)
		set("Color", Color3.fromHSV(hue, saturation, at))
	end)
	y += STRIP + 3
	strip(y, #PALETTE, function(at: number): Color3
		return PALETTE[math.floor(at * (#PALETTE - 1) + 0.5) + 1]
	end, -1, function(at: number)
		set("Color", PALETTE[math.floor(at * (#PALETTE - 1) + 0.5) + 1])
	end)
	y += STRIP + 6

	local carriers = TagManager.Tagged(tag.Name)
	button({
		Name = "SelectTagged",
		Text = `Select {#carriers}`,
		Position = UDim2.fromOffset(8, y),
		Size = UDim2.new(0.5, -12, 0, 20),
	}, detail, function()
		Selection:Set(TagManager.Tagged(tag.Name))
	end)
	button({
		Name = "Delete",
		Text = "Delete tag",
		Position = UDim2.new(0.5, 4, 0, y),
		Size = UDim2.new(0.5, -12, 0, 20),
		TextColor3 = Color3.fromRGB(239, 83, 80),
	}, detail, function()
		edit(function()
			TagManager.Delete(tag.Name)
			state.open = nil
		end)
	end)
	y += ROW + 4

	for index = 1, math.min(#carriers, INSTANCE_ROWS) do
		local carrier = carriers[index]
		button({
			Name = "Carrier",
			Text = carrier:GetFullName(),
			Position = UDim2.fromOffset(8, y),
			Size = UDim2.new(1, -16, 0, 18),
			BackgroundTransparency = 1,
			BorderSizePixel = 0,
			TextColor3 = DIM,
			TextSize = 12,
			TextXAlignment = Enum.TextXAlignment.Left,
			TextTruncate = Enum.TextTruncate.AtEnd,
		}, detail, function()
			Selection:Set({ carrier })
		end)
		y += 18
	end
	if #carriers > INSTANCE_ROWS then
		label({
			Text = `and {#carriers - INSTANCE_ROWS} more`,
			Position = UDim2.fromOffset(8, y),
			Size = UDim2.new(1, -16, 0, 18),
			TextColor3 = DIM,
			TextSize = 12,
		}, detail)
		y += 18
	end
	detail.CanvasSize = UDim2.fromOffset(0, y + 4)
end

-- --- keeping up with the place ---------------------------------------------

-- One string describing every tag, so a change made elsewhere (another panel,
-- an undo) is noticed without a signal for it.
local function signature(tags: { TagInfo }): string
	local parts = {}
	for _, tag in tags do
		table.insert(
			parts,
			table.concat({
				tag.Name,
				tag.Color:ToHex(),
				tag.Icon,
				tag.Group,
				tag.DrawType,
				tostring(tag.Visible),
				tostring(tag.AlwaysOnTop),
				tostring(#TagManager.Tagged(tag.Name)),
			}, "|")
		)
	end
	return table.concat(parts, "\n")
end

local listening: { [string]: { RBXScriptConnection } } = {}

-- Hears each tag's instance edges, so the world view follows a tag added from
-- a script or the Properties panel at once.
local function listen(tags: { TagInfo })
	local wanted: { [string]: boolean } = {}
	for _, tag in tags do
		wanted[tag.Name] = true
		if listening[tag.Name] == nil then
			listening[tag.Name] = {
				CollectionService:GetInstanceAddedSignal(tag.Name):Connect(changed),
				CollectionService:GetInstanceRemovedSignal(tag.Name):Connect(changed),
			}
		end
	end
	for name, connections in listening do
		if not wanted[name] then
			for _, connection in connections do
				connection:Disconnect()
			end
			listening[name] = nil
		end
	end
end

local lastSignature = ""

local function render()
	local tags = TagManager.List()
	local now = signature(tags)
	if now ~= lastSignature then
		lastSignature = now
		state.worldDirty = true
	end
	listen(tags)
	if state.worldDirty then
		state.worldDirty = false
		WorldView.Refresh(state.world)
	end
	worldButton.BackgroundColor3 = if state.world then WHITE else RAISED
	worldButton.TextColor3 = if state.world then BLACK else WHITE
	if not state.dirty or not widget.Enabled then
		return
	end
	state.dirty = false
	local chosen = selected()
	status.Text = if state.message ~= ""
		then state.message
		else `{#tags} tags, {#chosen} selected`
	renderList(tags, chosen)
	renderDetail(tags)
end

TagManager.OnChanged(changed)
CollectionService.TagAdded:Connect(function(_tag: string)
	changed()
end)
CollectionService.TagRemoved:Connect(function(_tag: string)
	changed()
end)
Selection.SelectionChanged:Connect(function()
	state.message = ""
	state.dirty = true
end)

-- Edits made outside this panel are found by comparing the signature once a
-- second; the panel's own edits and the signals above redraw on the next beat.
local sincePoll = 0
local shownOpen = widget.Enabled
RunService.Heartbeat:Connect(function(delta: number)
	-- The Windows menu and the dock's close box change Enabled without the
	-- button, so the button and saved setting follow the widget here.
	if widget.Enabled ~= shownOpen then
		shownOpen = widget.Enabled
		toggle:SetActive(shownOpen)
		plugin:SetSetting("open", shownOpen)
		if shownOpen then
			state.dirty = true
		end
	end
	sincePoll += delta
	if sincePoll >= 1 then
		sincePoll = 0
		local now = signature(TagManager.List())
		if now ~= lastSignature then
			changed()
		end
	end
	if state.worldDirty or (state.dirty and widget.Enabled) then
		render()
	end
end)

plugin.Unloading:Connect(function()
	WorldView.Clear()
end)

render()
