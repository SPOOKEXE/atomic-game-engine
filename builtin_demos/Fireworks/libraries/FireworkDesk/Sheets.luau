--!strict
-- The two tables under the picture, the list of cues and the datasheet, and the sheet of text that
-- a show or a table is copied from and read back in.

local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Parent.Desk)
local Theme = require(script.Parent.Theme)
type Cue = Desk.Cue
type Entry = Desk.Entry

local Sheets = {}

-- --- text ------------------------------------------------------------------------

local sheet: Frame? = nil
local function CloseText()
	if sheet ~= nil then
		(sheet :: Frame):Destroy()
		sheet = nil
	end
end
function Sheets.IsOpen(): boolean
	return sheet ~= nil
end
-- Shows text to copy. With `read` what is typed or pasted there can be taken back.
function Sheets.Text(title: string, note: string, text: string, read: ((text: string) -> ())?)
	CloseText()
	local screen = Theme.Over()
	local space = screen.AbsoluteSize
	local wide, high = math.min(720, space.X - 40), math.min(520, space.Y - 80)
	local gui = Theme.Make("Frame", screen, {
		Name = "Text",
		Active = true,
		BorderSizePixel = 1,
		BorderColor3 = Theme.EDGE,
		Position = UDim2.fromOffset((space.X - wide) // 2, (space.Y - high) // 2),
		Size = UDim2.fromOffset(wide, high),
	})
	sheet = gui
	Theme.Label(gui, title, { Position = UDim2.fromOffset(12, 8), Size = UDim2.new(1, -24, 0, 20), TextSize = 14 })
	Theme.Label(gui, note, { Position = UDim2.fromOffset(12, 28), Size = UDim2.new(1, -24, 0, 18), TextColor3 = Theme.MUTED })
	local scroll = Theme.Make("ScrollingFrame", gui, {
		BackgroundTransparency = 0,
		BackgroundColor3 = Theme.BLACK,
		Position = UDim2.fromOffset(12, 50),
		Size = UDim2.new(1, -24, 1, -92),
		ScrollBarThickness = 6,
		ScrollBarImageColor3 = Theme.EDGE,
	})
	local box = Theme.TextBox(scroll, {
		Name = "Words",
		MultiLine = true,
		TextTruncate = Enum.TextTruncate.None,
		TextYAlignment = Enum.TextYAlignment.Top,
		Font = Theme.MONO,
		BorderSizePixel = 0,
		Text = text,
	}, function() end)
	local function Fit()
		local _, breaks = string.gsub(box.Text, "\n", "")
		local tall = math.max((breaks + 2) * 16, high - 92)
		scroll.CanvasSize = UDim2.fromOffset(0, tall)
		box.Size = UDim2.new(1, -8, 0, tall)
	end
	box:GetPropertyChangedSignal("Text"):Connect(Fit)
	Fit()
	Theme.Button(gui, "Close", { Position = UDim2.new(1, -92, 1, -32), Size = UDim2.fromOffset(80, 22) }, CloseText)
	Theme.Button(gui, "Select all", { Position = UDim2.new(0, 12, 1, -32), Size = UDim2.fromOffset(80, 22) }, function()
		box:CaptureFocus()
		box.SelectionStart = 1
		box.CursorPosition = #box.Text + 1
	end)
	if read ~= nil then
		Theme.Button(gui, "Read this text", { Position = UDim2.new(1, -204, 1, -32), Size = UDim2.fromOffset(106, 22) }, function()
			local typed = box.Text
			CloseText()
			read(typed)
		end)
	end
end
Sheets.Close = CloseText

-- The whole show as text, to keep in a file or to put another in its place.
function Sheets.ShowText()
	Sheets.Text("The show as text", "Copy it to a file, or paste another over it and read it.", Desk.Document.ToText(Desk.Show), function(text)
		local PIECE = 3000
		local of = math.max(math.ceil(#text / PIECE), 1)
		for part = 1, of do
			Desk.Ask({ Op = "Text", Part = part, Of = of, Text = string.sub(text, (part - 1) * PIECE + 1, part * PIECE) })
		end
	end)
end

-- --- the list of cues ----------------------------------------------------------------

local function Entry(work: string): Entry
	return Desk.Catalogue.Get(work) :: Entry
end
local function RackOf(cue: Cue): string
	local place = Desk.Document.Place(Desk.Show, cue.Place)
	return if place ~= nil then place.Name else ""
end

type Listed = { Cue: Cue, At: number }
function Sheets.Cues(parent: Instance): Frame
	local list: Theme.Table
	local columns: { Theme.Column } = {
		{ Name = "#", Wide = 44, Right = true, Mono = true, Text = function(row: Listed) return tostring(row.At) end, Key = function(row: Listed) return row.At end },
		{ Name = "Launch", Wide = 78, Right = true, Mono = true, Text = function(row: Listed) return Theme.Clock(row.Cue.Time) end, Key = function(row: Listed) return row.Cue.Time end },
		{ Name = "Burst", Wide = 78, Right = true, Mono = true, Text = function(row: Listed) return Theme.Clock(row.Cue.Time + Entry(row.Cue.Work).Lift) end, Key = function(row: Listed) return row.Cue.Time + Entry(row.Cue.Work).Lift end },
		{ Name = "ID", Wide = 70, Mono = true, Text = function(row: Listed) return row.Cue.Work end },
		{ Name = "Firework", Wide = 0.6, Text = function(row: Listed) return Entry(row.Cue.Work).Name end },
		{ Name = "Rack", Wide = 0.4, Text = function(row: Listed) return RackOf(row.Cue) end },
		{ Name = "Lean", Wide = 56, Right = true, Mono = true, Text = function(row: Listed) return string.format("%g", row.Cue.Lean) end, Key = function(row: Listed) return row.Cue.Lean end },
		{ Name = "Towards", Wide = 66, Right = true, Mono = true, Text = function(row: Listed) return string.format("%g", row.Cue.Near) end, Key = function(row: Listed) return row.Cue.Near end },
		{ Name = "Cost", Wide = 66, Right = true, Mono = true, Text = function(row: Listed) return Theme.Money(Desk.Cost(row.Cue.Work)) end, Key = function(row: Listed) return Desk.Cost(row.Cue.Work) end },
	}
	list = Theme.Table(parent, columns, function(row: Listed)
		return Desk.Selected[row.Cue.Id] == true
	end, function(row: Listed, twice, from: Listed?)
		if UserInputService:IsKeyDown(Enum.KeyCode.LeftControl) then
			if Desk.Selected[row.Cue.Id] then
				Desk.Unselect(row.Cue.Id)
			else
				Desk.Select({ row.Cue.Id }, true)
			end
		elseif UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) and from ~= nil then
			-- All from the one pressed before to this one, as they are sorted now.
			local ids: { number } = {}
			local inside = false
			if Desk.Show.Cues[from.Cue.Id] == nil then
				from = row
			end
			for _, other: Listed in list.All() do
				local ends = other.Cue.Id == row.Cue.Id or other.Cue.Id == from.Cue.Id
				if ends or inside then
					table.insert(ids, other.Cue.Id)
				end
				inside = inside ~= (ends and row.Cue.Id ~= from.Cue.Id)
			end
			Desk.Select(ids)
		elseif twice then
			Desk.Seek(row.Cue.Time)
		else
			Desk.Select({ row.Cue.Id })
		end
	end, 2)
	local stale = true
	local function Fill()
		if not list.Gui.Visible then
			stale = true
			return
		end
		stale = false
		local rows: { Listed } = {}
		for index, cue in Desk.Document.Sorted(Desk.Show) do
			rows[index] = { Cue = cue, At = index }
		end
		list.Rows(rows)
	end
	Desk.On({ "Show" }, Fill)
	Desk.On({ "Select" }, function()
		if list.Gui.Visible then
			list.Again()
		end
	end)
	list.Gui:GetPropertyChangedSignal("Visible"):Connect(function()
		if list.Gui.Visible and stale then
			Fill()
		end
	end)
	return list.Gui
end

-- --- the datasheet ---------------------------------------------------------------------

-- One kind of firework or rack.
type Piece = { Id: string, Name: string, Kind: string, Entry: Entry? }
local pieces: { Piece } = {}
for _, entry in Desk.Catalogue.Entries do
	table.insert(pieces, { Id = entry.Id, Name = entry.Name, Kind = entry.Kind, Entry = entry })
end
for index, rack in Desk.Racks.Kinds do
	table.insert(pieces, { Id = `RK-{index}`, Name = rack.Name, Kind = "Rack" } :: Piece)
end
-- The show knows a rack by its kind.
local function Key(piece: Piece): string
	if piece.Entry ~= nil then
		return piece.Id
	end
	return Desk.Racks.Kinds[tonumber(string.sub(piece.Id, 4)) or 1].Id
end

local sums = Desk.Sums()
local function Used(piece: Piece): number
	return sums.Used[Key(piece)] or 0
end
local function Fact(value: (entry: Entry) -> number): (piece: Piece) -> number
	return function(piece)
		return if piece.Entry ~= nil then value(piece.Entry) else -1
	end
end
local INCHES, HIGH, WIDE = Fact(function(entry) return entry.Inches end), Fact(function(entry) return entry.High end), Fact(function(entry) return entry.Wide end)
local LIFT, BURN = Fact(function(entry) return entry.Lift end), Fact(function(entry) return entry.Burn end)
local function Written(value: (piece: Piece) -> number, form: string): (piece: Piece) -> string
	return function(piece)
		local number = value(piece)
		return if number < 0 then "" else string.format(form, number)
	end
end
local function Quiet(piece: Piece): Color3?
	return if Used(piece) == 0 then Theme.FAINT else nil
end

function Sheets.Datasheet(parent: Instance): Frame
	local gui = Theme.Make("Frame", parent, { Name = "Datasheet", BackgroundTransparency = 1, Size = UDim2.fromScale(1, 1) }) :: Frame
	local space = Theme.Make("Frame", gui, { BackgroundTransparency = 1, Size = UDim2.new(1, 0, 1, -26) })
	local list: Theme.Table
	local columns: { Theme.Column } = {
		{ Name = "ID", Wide = 74, Mono = true, Text = function(piece: Piece) return piece.Id end },
		{ Name = "Name", Wide = 0.99, Text = function(piece: Piece) return piece.Name end },
		{ Name = "Kind", Wide = 70, Text = function(piece: Piece) return piece.Kind end },
		{ Name = "Inches", Wide = 58, Right = true, Mono = true, Text = Written(INCHES, "%d"), Key = INCHES },
		{ Name = "Height m", Wide = 74, Right = true, Mono = true, Text = Written(HIGH, "%.0f"), Key = HIGH },
		{ Name = "Width m", Wide = 74, Right = true, Mono = true, Text = Written(WIDE, "%.0f"), Key = WIDE },
		{ Name = "Lift s", Wide = 62, Right = true, Mono = true, Text = Written(LIFT, "%.2f"), Key = LIFT },
		{ Name = "Burn s", Wide = 62, Right = true, Mono = true, Text = Written(BURN, "%.2f"), Key = BURN },
		{
			Name = "Approx cost $",
			Wide = 104,
			Right = true,
			Mono = true,
			Text = function(piece: Piece) return string.format("%.2f", Desk.Cost(Key(piece))) end,
			Key = function(piece: Piece) return Desk.Cost(Key(piece)) end,
			Edit = function(piece: Piece, text: string)
				-- Nothing typed takes the show's own price away again.
				local typed = tonumber((string.gsub(text, "[^%d%.]", "")))
				Desk.Ask({ Op = "Cost", Work = Key(piece), Cost = typed })
			end,
		},
		{ Name = "In show", Wide = 64, Right = true, Mono = true, Text = function(piece: Piece) return tostring(Used(piece)) end, Key = Used, Tint = Quiet },
		{ Name = "Sum", Wide = 78, Right = true, Mono = true, Text = function(piece: Piece) return Theme.Money(Used(piece) * Desk.Cost(Key(piece))) end, Key = function(piece: Piece) return Used(piece) * Desk.Cost(Key(piece)) end, Tint = Quiet },
	}
	list = Theme.Table(space, columns, function(piece: Piece)
		return piece.Id == Desk.Work
	end, function(piece: Piece, twice)
		if piece.Entry ~= nil then
			Desk.Pick(piece.Id)
			if not twice and next(Desk.Selected) ~= nil then
				Desk.Select({})
			end
			if twice then
				local ids: { number } = {}
				for id, cue in Desk.Show.Cues do
					if cue.Work == piece.Id then
						table.insert(ids, id)
					end
				end
				Desk.Select(ids)
			end
		end
	end)

	Theme.Rule(gui, true, UDim.new(1, -26))
	local total = Theme.Label(gui, "", { Position = UDim2.new(0, 8, 1, -24), Size = UDim2.new(1, -120, 0, 22), Font = Theme.MONO })
	Theme.Button(gui, "Copy as CSV", { Position = UDim2.new(1, -104, 1, -23), Size = UDim2.fromOffset(96, 20) }, function()
		local lines: { string } = {}
		local names: { string } = {}
		for index, column in columns do
			names[index] = column.Name
		end
		lines[1] = table.concat(names, ",")
		for _, piece in pieces do
			local cells: { string } = {}
			for index, column in columns do
				cells[index] = (string.gsub(column.Text(piece), "[,$]", ""))
			end
			table.insert(lines, table.concat(cells, ","))
		end
		Sheets.Text("The datasheet as CSV", "Select all, copy, and paste it into a spreadsheet.", table.concat(lines, "\n"))
	end)
	local stale = true
	local function Fill()
		if not gui.Visible then
			stale = true
			return
		end
		stale = false
		sums = Desk.Sums()
		total.Text = `{sums.Cues} fireworks {Theme.Money(sums.Fireworks)}   {#Desk.Show.Places} racks {Theme.Money(sums.Racks)}   total {Theme.Money(sums.Fireworks + sums.Racks)}`
		list.Rows(pieces)
	end
	Desk.On({ "Show" }, Fill)
	Desk.On({ "Pick" }, function()
		if gui.Visible then
			list.Again()
		end
	end)
	gui:GetPropertyChangedSignal("Visible"):Connect(function()
		if gui.Visible and stale then
			Fill()
		end
	end)
	return gui
end

return Sheets
