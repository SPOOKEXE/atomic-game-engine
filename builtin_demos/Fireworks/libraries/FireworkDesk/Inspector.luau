--!strict
-- The panel on the right: the firework that is pointed at or picked, burning, and under it what is
-- selected, with every number of it to change. Several cues are changed together.

local Desk = require(script.Parent.Desk)
local Library = require(script.Parent.Library)
local Preview = require(script.Parent.Preview)
local Theme = require(script.Parent.Theme)
type Cue = Desk.Cue

local Inspector = {}
Inspector.WIDE = 264

local EDGE, INNER = 10, 236
local PICTURE = 136

-- The racks a sequence goes over, in the order it does.
local WAYS: { { Name: string, Order: (count: number, at: number) -> { number } } } = {
	{ Name = "One rack", Order = function(_, at)
		return { at }
	end },
	{ Name = "Left to right", Order = function(count)
		local order: { number } = {}
		for index = 1, count do
			order[index] = index
		end
		return order
	end },
	{ Name = "Right to left", Order = function(count)
		local order: { number } = {}
		for index = 1, count do
			order[index] = count + 1 - index
		end
		return order
	end },
	{ Name = "Middle out", Order = function(count)
		local order: { number } = {}
		local middle = (count + 1) // 2
		for away = 0, count do
			for _, index in if away == 0 then { middle } else { middle - away, middle + away } do
				if index >= 1 and index <= count then
					table.insert(order, index)
				end
			end
		end
		return order
	end },
}

function Inspector.Build(parent: Frame)
	local body = Theme.Make("ScrollingFrame", parent, {
		Name = "Body",
		Size = UDim2.fromScale(1, 1),
		ScrollBarThickness = 5,
		ScrollBarImageColor3 = Theme.EDGE,
	}) :: ScrollingFrame

	-- Everything stands in one column. A row that is not shown takes no room.
	type Row = { Gui: GuiObject, High: number, Shown: boolean }
	local rows: { Row } = {}
	local function Put(gui: GuiObject, high: number): Row
		gui.Size = UDim2.fromOffset(INNER, high)
		local row = { Gui = gui, High = high, Shown = true }
		table.insert(rows, row)
		return row
	end
	local function Stack()
		local y = PICTURE + 72
		for _, row in rows do
			row.Gui.Visible = row.Shown
			if row.Shown then
				row.Gui.Position = UDim2.fromOffset(EDGE, y)
				y += row.High + 2
			end
		end
		body.CanvasSize = UDim2.fromOffset(0, y + 8)
	end
	local function Head(text: string): (Row, TextLabel)
		local gui = Theme.Make("Frame", body, { Name = text, BackgroundTransparency = 1 })
		Theme.Rule(gui, true, UDim.new(0, 5))
		local label = Theme.Label(gui, text, { Position = UDim2.fromOffset(0, 8), Size = UDim2.new(1, 0, 0, 20) })
		return Put(gui, 28), label
	end
	local function Buttons(list: { { any } }): Row
		local gui = Theme.Make("Frame", body, { Name = "Buttons", BackgroundTransparency = 1 })
		local wide = (INNER - (#list - 1) * 4) / #list
		for index, row in list do
			Theme.Button(gui, row[1], { Position = UDim2.fromOffset((index - 1) * (wide + 4), 2), Size = UDim2.fromOffset(wide, 22) }, row[2])
		end
		return Put(gui, 26)
	end
	local function Of(field: Theme.Field): Row
		return Put(field.Gui, 22)
	end

	-- --- the picture ---------------------------------------------------------------
	Theme.Make("ImageLabel", body, { Name = "Preview", BackgroundTransparency = 0, BackgroundColor3 = Theme.BLACK, Image = Preview.Image(), ScaleType = Enum.ScaleType.Crop, Position = UDim2.fromOffset(EDGE, 8), Size = UDim2.fromOffset(INNER, PICTURE) })
	local name = Theme.Label(body, "", { Position = UDim2.fromOffset(EDGE, PICTURE + 11), Size = UDim2.fromOffset(INNER - 52, 18), TextSize = 13 })
	local cost = Theme.Label(body, "", { Position = UDim2.fromOffset(EDGE + INNER - 60, PICTURE + 11), Size = UDim2.fromOffset(60, 18), Font = Theme.MONO, TextXAlignment = Enum.TextXAlignment.Right })
	local facts = Theme.Label(body, "", { Position = UDim2.fromOffset(EDGE, PICTURE + 28), Size = UDim2.fromOffset(INNER, 16), TextColor3 = Theme.MUTED, TextSize = 11, Font = Theme.MONO })
	local first = Theme.Make("Frame", body, { BackgroundTransparency = 1, Position = UDim2.fromOffset(EDGE, PICTURE + 47), Size = UDim2.fromOffset(INNER, 24) })
	Theme.Button(first, "Add at playhead", { Size = UDim2.fromOffset(INNER / 2 - 2, 22) }, Library.AddHere)
	Theme.Button(first, "Fire now", { Position = UDim2.fromOffset(INNER / 2 + 2, 0), Size = UDim2.fromOffset(INNER / 2 - 2, 22) }, function()
		local cues, places = Desk.Cues(), Desk.Show.Places
		if #cues > 0 then
			for _, cue in cues do
				Desk.Fire(cue.Place, cue.Work, cue.Lean, cue.Near)
			end
		elseif #places > 0 then
			Desk.Fire(Desk.Rack or places[(#places + 1) // 2].Id, Desk.Work, Desk.Lean, Desk.Near)
		end
	end)
	local shown = ""
	local function Picture()
		local cues = Desk.Cues()
		local work = Desk.Pointed or (if #cues > 0 then cues[1].Work else Desk.Work)
		local entry = Desk.Catalogue.Get(work) :: Desk.Entry
		if work ~= shown then
			shown = work
			name.Text = entry.Name
			facts.Text = string.format('%s  %d"  %.0f m up  %.0f m wide  %.1f s', entry.Id, entry.Inches, entry.High, entry.Wide, entry.Lift + entry.Burn)
		end
		cost.Text = Theme.Money(Desk.Cost(work))
		Preview.Show(work)
	end

	-- --- what is selected ------------------------------------------------------------
	local cueRows: { Row } = {}
	local head, headText = Head("Cue")
	table.insert(cueRows, head)
	local work = Theme.Choice(body, "Firework", function()
		local items: { Theme.Item } = {}
		for _, entry in Desk.Catalogue.Entries do
			table.insert(items, Theme.Item(entry.Name, entry.Id, function()
				Desk.Change({ Op = "Set", Work = entry.Id })
			end))
		end
		return items
	end)
	local rack = Theme.Choice(body, "Rack", function()
		local items: { Theme.Item } = {}
		for _, place in Desk.Show.Places do
			table.insert(items, Theme.Item(place.Name, (Desk.Racks.Get(place.Rack) :: any).Name, function()
				Desk.Change({ Op = "Set", Place = place.Id })
			end))
		end
		return items
	end)
	local function Shift(value: number, now: (cue: Cue) -> number)
		local cues = Desk.Cues()
		if #cues > 0 then
			Desk.Nudge(value - now(cues[1]), 0)
		end
	end
	local function Bursts(cue: Cue): number
		return cue.Time + (Desk.Catalogue.Get(cue.Work) :: Desk.Entry).Lift
	end
	local launch = Theme.Number(body, "Launch s", 2, 0.05, 0, 900, function(value)
		Shift(value, function(cue)
			return cue.Time
		end)
	end)
	local burst = Theme.Number(body, "Burst s", 2, 0.05, 0, 900, function(value)
		Shift(value, Bursts)
	end)
	local steep = Desk.Document.STEEPEST
	local lean = Theme.Number(body, "Lean, degrees", 0, 0.5, -steep, steep, function(value)
		Desk.Change({ Op = "Set", Lean = value })
	end)
	local near = Theme.Number(body, "Towards you", 0, 0.5, -steep, steep, function(value)
		Desk.Change({ Op = "Set", Near = value })
	end)
	for _, field in { work, rack, launch, burst, lean, near } do
		table.insert(cueRows, Of(field))
	end
	table.insert(cueRows, Buttons({ { "Duplicate", Desk.Duplicate }, { "Delete", Desk.Remove } }))

	-- --- the rack --------------------------------------------------------------------
	local rackRows: { Row } = {}
	local rackHead, rackText = Head("Rack")
	table.insert(rackRows, rackHead)
	local function SetRack(what: string, value: any)
		if Desk.Rack ~= nil then
			Desk.Ask({ Op = "SetPlace", Id = Desk.Rack, [what] = value })
		end
	end
	local called = Theme.Text(body, "Name", function(text)
		SetRack("Name", text)
	end)
	local kind = Theme.Choice(body, "Kind", function()
		local items: { Theme.Item } = {}
		for _, other in Desk.Racks.Kinds do
			table.insert(items, Theme.Item(other.Name, Theme.Money(Desk.Cost(other.Id)), function()
				SetRack("Rack", other.Id)
			end))
		end
		return items
	end)
	local wide = Desk.Document.WIDEST
	local x = Theme.Number(body, "Right, m", 1, 0.1, -wide, wide, function(value)
		SetRack("X", value)
	end)
	local z = Theme.Number(body, "Forward, m", 1, 0.1, -wide, wide, function(value)
		SetRack("Z", -value)
	end)
	local turn = Theme.Number(body, "Turn, degrees", 0, 1, -180, 180, function(value)
		SetRack("Turn", value)
	end)
	for _, field in { called, kind, x, z, turn } do
		table.insert(rackRows, Of(field))
	end
	table.insert(rackRows, Buttons({
		{ "Select its cues", function()
			local ids: { number } = {}
			for id, cue in Desk.Show.Cues do
				if cue.Place == Desk.Rack then
					table.insert(ids, id)
				end
			end
			Desk.Select(ids)
		end },
		{ "Delete rack", Desk.Remove },
	}))

	-- --- what comes next ---------------------------------------------------------------
	local nextRows: { Row } = {}
	local nextHead = Head("New cues")
	table.insert(nextRows, nextHead)
	local nextLean = Theme.Number(body, "Lean, degrees", 0, 0.5, -steep, steep, function(value)
		Desk.Lean = value
		Desk.Tell("Point")
	end)
	local nextNear = Theme.Number(body, "Towards you", 0, 0.5, -steep, steep, function(value)
		Desk.Near = value
		Desk.Tell("Point")
	end)
	nextLean.Set(0)
	nextNear.Set(0)
	table.insert(nextRows, Of(nextLean))
	table.insert(nextRows, Of(nextNear))

	-- --- a sequence --------------------------------------------------------------------
	Head("Sequence of the picked firework")
	local count, every, from, to, way = 9, 0.5, -30, 30, 2
	local countField = Theme.Number(body, "Shots", 0, 0.1, 1, 60, function(value)
		count = math.round(value)
	end)
	local everyField = Theme.Number(body, "Beats apart", 2, 0.01, 0, 16, function(value)
		every = value
	end)
	local fromField = Theme.Number(body, "First leans", 0, 0.5, -steep, steep, function(value)
		from = value
	end)
	local toField = Theme.Number(body, "Last leans", 0, 0.5, -steep, steep, function(value)
		to = value
	end)
	local wayField: Theme.Field
	wayField = Theme.Choice(body, "Over", function()
		local items: { Theme.Item } = {}
		for index, other in WAYS do
			table.insert(items, Theme.Item(other.Name, nil, function()
				way = index
				wayField.Set(other.Name)
			end))
		end
		return items
	end)
	countField.Set(count)
	everyField.Set(every)
	fromField.Set(from)
	toField.Set(to)
	wayField.Set(WAYS[way].Name)
	for _, field in { countField, everyField, fromField, toField, wayField } do
		Of(field)
	end
	Buttons({ { "Add sequence at playhead", function()
		local places = Desk.Show.Places
		if #places == 0 then
			Desk.Say("there is no rack to put it in", false)
			return
		end
		local cues = Desk.Cues()
		local mine = Desk.Rack or (if #cues > 0 then cues[1].Place else places[(#places + 1) // 2].Id)
		-- Left and right are as they stand in the world, not as they are listed.
		local line = table.clone(places)
		table.sort(line, function(a: Desk.Place, b: Desk.Place): boolean
			return a.X < b.X
		end)
		local at = 1
		for index, place in line do
			if place.Id == mine then
				at = index
			end
		end
		local order = WAYS[way].Order(#line, at)
		local start = Desk.Light(Desk.Work, Desk.Time())
		local shots: { any } = {}
		for index = 0, count - 1 do
			local time = start + index * every * Desk.Beat()
			if time <= Desk.Show.Seconds then
				local share = if count > 1 then index / (count - 1) else 0.5
				table.insert(shots, { Time = time, Work = Desk.Work, Place = line[order[index % #order + 1]].Id, Lean = from + (to - from) * share, Near = Desk.Near })
			end
		end
		Desk.AddAll(shots)
	end } })

	-- --- the show ----------------------------------------------------------------------
	Head("Show")
	local function SetHead(what: string): (value: any) -> ()
		return function(value)
			Desk.Ask({ Op = "Head", [what] = value })
		end
	end
	local seconds = Theme.Number(body, "Length, s", 0, 0.5, 5, Desk.Document.LONGEST, SetHead("Seconds"))
	local music = Theme.Choice(body, "Music", function()
		local items: { Theme.Item } = { Theme.Item("None", nil, function()
			SetHead("Track")("")
		end) }
		for _, track in Desk.Tracks.List do
			table.insert(items, Theme.Item(track.Name, Theme.Clock(track.Seconds), function()
				-- Its own beats come with it.
				Desk.Ask({ Op = "Head", Track = track.Id, Bpm = track.Bpm, First = track.First, Seconds = math.max(Desk.Show.Seconds, math.ceil(track.Seconds)) })
			end))
		end
		return items
	end)
	local volume = Theme.Number(body, "Volume", 2, 0.01, 0, 2, SetHead("Volume"))
	local bpm = Theme.Number(body, "Beats a minute", 1, 0.2, 20, 300, SetHead("Bpm"))
	local begins = Theme.Number(body, "First beat, s", 3, 0.005, 0, 30, SetHead("First"))
	for _, field in { seconds, music, volume, bpm, begins } do
		Of(field)
	end

	local function Fill()
		local cues = Desk.Cues()
		for _, row in cueRows do
			row.Shown = #cues > 0
		end
		for _, row in nextRows do
			row.Shown = #cues == 0
		end
		local place = if Desk.Rack ~= nil then Desk.Document.Place(Desk.Show, Desk.Rack :: number) else nil
		for _, row in rackRows do
			row.Shown = place ~= nil
		end
		if #cues > 0 then
			-- What they do not have in common is left empty.
			local function Same(value: (cue: Cue) -> any): any
				local common = value(cues[1])
				for _, cue in cues do
					if value(cue) ~= common then
						return nil
					end
				end
				return common
			end
			headText.Text = if #cues == 1 then "Cue" else `{#cues} cues`
			local which = Same(function(cue)
				return cue.Work
			end)
			work.Set(if which ~= nil then (Desk.Catalogue.Get(which) :: Desk.Entry).Name else "Several")
			local where = Same(function(cue)
				return cue.Place
			end)
			rack.Set(if where ~= nil then (Desk.Document.Place(Desk.Show, where) :: Desk.Place).Name else "Several")
			launch.Set(cues[1].Time)
			burst.Set(Bursts(cues[1]))
			lean.Set(Same(function(cue)
				return cue.Lean
			end))
			near.Set(Same(function(cue)
				return cue.Near
			end))
		end
		if place ~= nil then
			rackText.Text = `Rack {place.Name}`
			called.Set(place.Name)
			kind.Set((Desk.Racks.Get(place.Rack) :: any).Name)
			x.Set(place.X)
			z.Set(-place.Z)
			turn.Set(place.Turn)
		end
		local show = Desk.Show
		seconds.Set(show.Seconds)
		local track = Desk.Tracks.Get(show.Track)
		music.Set(if track ~= nil then track.Name else "None")
		volume.Set(show.Volume)
		bpm.Set(show.Bpm)
		begins.Set(show.First)
		Picture()
		Stack()
	end
	Desk.On({ "Show", "Select", "Pick" }, Fill)
	Desk.On({ "Point" }, function()
		Picture()
		nextLean.Set(Desk.Lean)
		nextNear.Set(Desk.Near)
	end)
	Fill()
end

return Inspector
