--!strict
-- Every firework there is, as cards with a picture. Point at one to see it burn in the preview,
-- press it to pick it, press it twice to put it at the playhead, or drag it onto the timeline, a
-- rack or the grass.

local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Parent.Desk)
local Theme = require(script.Parent.Theme)
local Timeline = require(script.Parent.Timeline)
type Entry = Desk.Entry

local Library = {}
Library.WIDE = 232

local CARD, HIGH, GAP = 105, 96, 6

function Library.Picture(work: string): string
	return `demoassets/Fireworks/image/works/{string.lower(work)}.atex`
end

-- `drop` gets what is let go over the world.
function Library.Build(parent: Frame, drop: (at: Vector2, work: string) -> ())
	local kind, wanted = "All", ""
	Theme.TextBox(parent, { Name = "Search", Position = UDim2.fromOffset(8, 8), Size = UDim2.new(1, -16, 0, 22), PlaceholderText = "Name or number" }, function() end)
	local search = parent:FindFirstChild("Search") :: TextBox
	local kinds = Theme.Make("Frame", parent, { BackgroundTransparency = 1, Position = UDim2.fromOffset(8, 34), Size = UDim2.new(1, -16, 0, 20) })
	local list = Theme.Make("ScrollingFrame", parent, {
		Name = "Cards",
		Position = UDim2.fromOffset(0, 60),
		Size = UDim2.new(1, 0, 1, -60),
		ScrollBarThickness = 5,
		ScrollBarImageColor3 = Theme.EDGE,
	}) :: ScrollingFrame
	local empty = Theme.Label(list, "Nothing has that name", { Position = UDim2.fromOffset(8, 4), Size = UDim2.new(1, -16, 0, 20), TextColor3 = Theme.MUTED, Visible = false })

	type Card = { Entry: Entry, Gui: TextButton, Cost: TextLabel }
	local cards: { Card } = {}
	local function Lay()
		local shown = 0
		for _, card in cards do
			local entry = card.Entry
			local fits = (kind == "All" or entry.Kind == kind)
				and (wanted == "" or string.find(string.lower(entry.Name), wanted, 1, true) ~= nil or string.find(string.lower(entry.Id), wanted, 1, true) ~= nil)
			card.Gui.Visible = fits
			if fits then
				card.Gui.Position = UDim2.fromOffset(8 + shown % 2 * (CARD + GAP), shown // 2 * (HIGH + GAP))
				shown += 1
			end
		end
		empty.Visible = shown == 0
		list.CanvasSize = UDim2.fromOffset(0, math.ceil(shown / 2) * (HIGH + GAP) + 4)
		list.CanvasPosition = Vector2.zero
	end
	search:GetPropertyChangedSignal("Text"):Connect(function()
		wanted = string.lower(search.Text)
		Lay()
	end)

	local carried = Theme.Make("TextLabel", Theme.Over(), {
		Name = "Carried",
		BackgroundTransparency = 0,
		BackgroundColor3 = Theme.RAISED,
		BorderSizePixel = 1,
		BorderColor3 = Theme.ACCENT,
		PaddingLeft = UDim.new(0, 6),
		Size = UDim2.fromOffset(150, 20),
		Visible = false,
	})
	local mark = Theme.Make("Frame", Theme.Over(), { Name = "Mark", BackgroundColor3 = Theme.ACCENT, BackgroundTransparency = 0.6, BorderSizePixel = 1, BorderColor3 = Theme.ACCENT, Visible = false })
	local function Carry(entry: Entry, start: Vector2)
		local begun = false
		Theme.Drag(function(at)
			if not begun and (at - start).Magnitude < 5 then
				return
			end
			begun = true
			Desk.Carried = entry.Id
			carried.Visible = true
			carried.Text = entry.Name
			carried.Position = UDim2.fromOffset(at.X + 12, at.Y + 8)
			local from, size = Timeline.Over(at, entry.Id, UserInputService:IsKeyDown(Enum.KeyCode.LeftAlt))
			mark.Visible = from ~= nil
			if from ~= nil and size ~= nil then
				mark.Position, mark.Size = UDim2.fromOffset(from.X, from.Y), UDim2.fromOffset(size.X, size.Y)
			end
		end, function(at, kept)
			carried.Visible, mark.Visible = false, false
			Desk.Carried = nil
			if begun and kept and not Timeline.Drop(at, entry.Id, UserInputService:IsKeyDown(Enum.KeyCode.LeftAlt)) and not Theme.Inside(parent, at) then
				drop(at, entry.Id)
			end
		end)
	end

	local pressed, pressedOn = 0, ""
	for _, entry in Desk.Catalogue.Entries do
		local card = Theme.Make("TextButton", list, { Name = entry.Id, BackgroundTransparency = 0, BackgroundColor3 = Theme.RAISED, BorderMode = Enum.BorderMode.Inset, BorderColor3 = Theme.ACCENT, Size = UDim2.fromOffset(CARD, HIGH) })
		Theme.Make("ImageLabel", card, { Name = "Picture", BackgroundTransparency = 0, BackgroundColor3 = Theme.BLACK, Image = Library.Picture(entry.Id), ScaleType = Enum.ScaleType.Crop, Position = UDim2.fromOffset(1, 1), Size = UDim2.new(1, -2, 0, 60) })
		Theme.Make("Frame", card, { Name = "Tint", BackgroundColor3 = entry.Tint, Position = UDim2.fromOffset(1, 61), Size = UDim2.new(1, -2, 0, 2) })
		Theme.Label(card, entry.Name, { Position = UDim2.fromOffset(5, 64), Size = UDim2.new(1, -8, 0, 16) })
		Theme.Label(card, entry.Id, { Position = UDim2.fromOffset(5, 79), Size = UDim2.new(0.6, 0, 0, 14), TextColor3 = Theme.MUTED, TextSize = 11, Font = Theme.MONO })
		local cost = Theme.Label(card, "", { Position = UDim2.new(0.5, 0, 0, 79), Size = UDim2.new(0.5, -5, 0, 14), TextColor3 = Theme.MUTED, TextSize = 11, Font = Theme.MONO, TextXAlignment = Enum.TextXAlignment.Right })
		table.insert(cards, { Entry = entry, Gui = card, Cost = cost })
		card.MouseEnter:Connect(function()
			card.BackgroundColor3 = Theme.HOVER
			Desk.Point(entry.Id)
		end)
		card.MouseLeave:Connect(function()
			card.BackgroundColor3 = Theme.RAISED
			if Desk.Pointed == entry.Id then
				Desk.Point(nil)
			end
		end)
		card.InputBegan:Connect(function(input: InputObject)
			if input.UserInputType == Enum.UserInputType.MouseButton1 then
				local twice = pressedOn == entry.Id and os.clock() - pressed < 0.35
				pressed, pressedOn = if twice then 0 else os.clock(), entry.Id
				Desk.Pick(entry.Id)
				if twice then
					Library.AddHere()
				else
					Carry(entry, Theme.Pointer(input))
				end
			end
		end)
	end

	local tabs: { [string]: Theme.Button } = {}
	local x = 0
	for _, name in { "All", table.unpack(Desk.Catalogue.Kinds) } do
		local wide = ({ All = 26, Shell = 36, Multi = 36, Comet = 42, Mine = 34, Ground = 42 } :: { [string]: number })[name]
		tabs[name] = Theme.Button(kinds, name, { Position = UDim2.fromOffset(x, 0), Size = UDim2.fromOffset(wide, 18), TextSize = 11 }, function()
			tabs[kind].On(false)
			kind = name
			tabs[kind].On(true)
			Lay()
		end)
		x += wide
	end
	tabs.All.On(true)
	local function Paint()
		for _, card in cards do
			card.Gui.BorderSizePixel = if card.Entry.Id == Desk.Work then 1 else 0
		end
	end
	Desk.On({ "Pick" }, Paint)
	Desk.On({ "Show" }, function()
		for _, card in cards do
			card.Cost.Text = Theme.Money(Desk.Cost(card.Entry.Id))
		end
	end)
	Paint()
	Lay()
end

-- Puts the picked firework into the selected rack, or the middle one, to burst at the playhead.
function Library.AddHere()
	local places = Desk.Show.Places
	local place = Desk.Rack
	if place == nil then
		local cues = Desk.Cues()
		place = if #cues > 0 then cues[1].Place elseif #places > 0 then places[(#places + 1) // 2].Id else nil
	end
	if place ~= nil then
		Desk.Add(place, Desk.Time())
	else
		Desk.Say("there is no rack to put it in", false)
	end
end

return Library
