--!strict
--!native
-- The timeline: one lane for each rack and one bar for each cue. A thin line is the shell on its
-- way up, the block is how long its stars burn, so the left edge of a block is the burst.
--
-- Press a bar to select it, drag it to another time or rack, drag over nothing to select what is
-- inside, press nothing to put the playhead there, press twice to put the picked firework there.
-- The wheel zooms at the pointer, Shift and the wheel or the middle button move along, and the
-- wheel over the names moves up and down.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Parent.Desk)
local Theme = require(script.Parent.Theme)
type Cue = Desk.Cue

local HEAD, RULER, WAVE, ROW, FOOT, SIDE = 116, 20, 34, 16, 10, 8
-- More rows than this in a lane lie over each other.
local DEEPEST = 6
local MOST_BARS = Desk.Document.MOST_CUES
-- How near to an edge a drag scrolls, in pixels, and how fast at most, in pixels a second.
local BRINK, FASTEST = 14, 900

local Timeline = {}

type Bar = { Line: Frame, Block: TextLabel, Edge: Frame, Id: number, Shown: boolean }
type Lane = { Place: Desk.Place, Top: number, High: number, Cues: { Cue } }

local root: Frame
local area: Frame
local heads: Frame
local left, scale = 0, 24 -- the second at the left end, and pixels in a second
local down = 0
local lanes: { Lane } = {}
local tall = 0
local rowOf: { [number]: number } = {}
local laneOf: { [number]: number } = {}
local bars: { Bar } = {}
-- Of a drag that is not let go yet.
local shift, lift, ghosted = 0, 0, false
-- Whether a drag is on that goes on past the edges.
local reaching = false
-- Whether what was just selected is to be brought into view.
local seek = false
-- What a marquee selects is where the pointer is, so nothing moves for it.
local mine = false
-- Whether the playhead was put somewhere and is to be brought into view, and where it was drawn.
local jumped, headAt = true, 0
local drawn = false

local function X(time: number): number
	return (time - left) * scale
end
local function At(x: number): number
	return left + x / scale
end
local function Wide(): number
	return area.AbsoluteSize.X
end
local function Length(cue: Cue): (number, number)
	local entry = Desk.Catalogue.Get(cue.Work) :: Desk.Entry
	return entry.Lift, entry.Burn
end

function Timeline.Again()
	drawn = false
end

local function Hold()
	local seconds = Desk.Show.Seconds
	scale = math.clamp(scale, math.min(Wide() / (seconds * 1.04), 24), 400)
	left = math.clamp(left, 0, math.max(seconds * 1.04 - Wide() / scale, 0))
	down = math.clamp(down, 0, math.max(tall - area.AbsoluteSize.Y, 0))
end
function Timeline.Zoom(by: number, at: number?)
	local x = at or Wide() / 2
	local time = At(x)
	scale *= by
	Hold()
	left = time - x / scale
	Hold()
	Timeline.Again()
end
-- All of the show, or of what is selected.
function Timeline.Fit()
	local cues = Desk.Cues()
	local from, to = 0, Desk.Show.Seconds * 1.02
	if #cues > 1 then
		from, to = math.max(cues[1].Time - 1, 0), cues[#cues].Time + 4
	end
	scale = Wide() / math.max(to - from, 1)
	Hold()
	left = from
	Hold()
	Timeline.Again()
end

-- Which row each cue lies in, so that no block hides another, and how high each lane is. The line
-- of a shell on its way up may pass under a block.
local function Pack()
	lanes = {}
	rowOf, laneOf = {}, {}
	local byPlace: { [number]: Lane } = {}
	for index, place in Desk.Show.Places do
		local lane: Lane = { Place = place, Top = 0, High = 0, Cues = {} }
		lanes[index], byPlace[place.Id] = lane, lane
	end
	for _, cue in Desk.Document.Sorted(Desk.Show) do
		table.insert(byPlace[cue.Place].Cues, cue)
	end
	local top = 0
	for index, lane in lanes do
		local ends: { number } = {}
		for _, cue in lane.Cues do
			local up, burn = Length(cue)
			local row = 1
			while row < DEEPEST and ends[row] ~= nil and ends[row] > cue.Time + up do
				row += 1
			end
			ends[row] = cue.Time + up + burn
			rowOf[cue.Id], laneOf[cue.Id] = row, index
		end
		lane.Top, lane.High = top, math.max(#ends, 1) * ROW + 5
		top += lane.High
	end
	tall = top
end

-- --- what is drawn ---------------------------------------------------------------

local grid: { Frame } = {}
local ticks: { TextLabel } = {}
local rows: { { Head: TextButton, Name: TextLabel, Kind: TextLabel, Rule: Frame, Shade: Frame } } = {}
local wave: EditableImage
local waveGui: ImageLabel
local bar: Frame
local thumb: Frame
local thumbDown: Frame
local ruler: Frame

local function Bar(): Bar
	local line = Theme.Make("Frame", area, { Name = "Lift", ZIndex = 2 })
	local block = Theme.Make("TextLabel", area, {
		Name = "Cue",
		BackgroundTransparency = 0,
		TextSize = 11,
		PaddingLeft = UDim.new(0, 6),
		ZIndex = 3,
		BorderMode = Enum.BorderMode.Inset,
		BorderColor3 = Theme.TEXT,
	})
	local edge = Theme.Make("Frame", area, { Name = "Burst", ZIndex = 4 })
	return { Line = line, Block = block, Edge = edge, Id = 0, Shown = true }
end

local function DrawBars()
	local wide, high = Wide(), area.AbsoluteSize.Y
	local count = 0
	for index, lane in lanes do
		for _, cue in lane.Cues do
			local moved = ghosted and Desk.Selected[cue.Id] == true
			local time = if moved then cue.Time + shift else cue.Time
			local up, burn = Length(cue)
			local x = X(time)
			local from, to = x + up * scale, x + (up + burn) * scale
			local onto = if moved then lanes[math.clamp(index + lift, 1, #lanes)] else lane
			local top = onto.Top - down + 3 + (math.min(rowOf[cue.Id], if moved then math.max((onto.High - 5) // ROW, 1) else DEEPEST) - 1) * ROW
			if to < 0 or x > wide or top > high or top + ROW < 0 or count >= MOST_BARS then
				continue
			end
			count += 1
			local made = bars[count]
			if made == nil then
				made = Bar()
				bars[count] = made
			end
			if not made.Shown then
				made.Shown = true
				made.Line.Visible, made.Block.Visible, made.Edge.Visible = true, true, true
			end
			made.Id = cue.Id
			local entry = Desk.Catalogue.Get(cue.Work) :: Desk.Entry
			local tint, on = entry.Tint, Desk.Selected[cue.Id] == true
			made.Line.Position = UDim2.fromOffset(x, top + ROW / 2 - 1)
			made.Line.Size = UDim2.fromOffset(math.max(up * scale, 1), 1)
			made.Line.BackgroundColor3 = if on then Theme.TEXT else tint:Lerp(Theme.BLACK, 0.35)
			local block = math.max(to - from, 3)
			made.Block.Position = UDim2.fromOffset(from, top)
			made.Block.Size = UDim2.fromOffset(block, ROW - 2)
			made.Block.BackgroundColor3 = tint:Lerp(Theme.BLACK, if on then 0.35 else 0.68)
			made.Block.BorderSizePixel = if on then 1 else 0
			made.Block.Text = if block > 26 then entry.Name else ""
			made.Edge.Position = UDim2.fromOffset(from, top)
			made.Edge.Size = UDim2.fromOffset(2, ROW - 2)
			made.Edge.BackgroundColor3 = if on then Theme.TEXT else tint
		end
	end
	for index = count + 1, #bars do
		local made = bars[index]
		if made.Shown then
			made.Shown, made.Id = false, 0
			made.Line.Visible, made.Block.Visible, made.Edge.Visible = false, false, false
		end
	end
end

local function DrawLanes()
	for index = 1, math.max(#lanes, #rows) do
		local row, lane = rows[index], lanes[index]
		if row == nil then
			local head = Theme.Make("TextButton", heads, { Name = "Rack", BackgroundColor3 = Theme.RAISED })
			local name = Theme.Label(head, "", { Position = UDim2.fromOffset(8, 3), Size = UDim2.new(1, -8, 0, 16) })
			local kind = Theme.Label(head, "", { Position = UDim2.fromOffset(48, 3), Size = UDim2.new(1, -52, 0, 16), TextColor3 = Theme.FAINT, TextSize = 11, TextXAlignment = Enum.TextXAlignment.Right })
			row = { Head = head, Name = name, Kind = kind, Rule = Theme.Rule(area, true, UDim.new(0, 0)), Shade = Theme.Make("Frame", area, { Name = "Lane", BackgroundColor3 = Theme.RAISED }) }
			rows[index] = row
			head.MouseButton1Click:Connect(function()
				local at = lanes[index]
				if at ~= nil then
					Desk.SelectRack(at.Place.Id)
				end
			end)
		end
		local shown = lane ~= nil and lane.Top - down < area.AbsoluteSize.Y and lane.Top + lane.High > down
		row.Head.Visible, row.Rule.Visible = shown, shown
		row.Shade.Visible = shown and (Desk.Rack == lane.Place.Id or Desk.Aimed == lane.Place.Id)
		if shown then
			local top = lane.Top - down
			row.Head.Position, row.Head.Size = UDim2.fromOffset(0, top), UDim2.new(1, 0, 0, lane.High - 1)
			row.Head.BackgroundTransparency = if row.Shade.Visible then 0 else 1
			row.Shade.Position, row.Shade.Size = UDim2.fromOffset(0, top), UDim2.new(1, 0, 0, lane.High - 1)
			row.Rule.Position = UDim2.fromOffset(0, top + lane.High - 1)
			row.Name.Text = lane.Place.Name
			row.Name.TextColor3 = if Desk.Rack == lane.Place.Id then Theme.ACCENT else Theme.TEXT
			row.Kind.Text = (Desk.Racks.Get(lane.Place.Rack) :: any).Name
		end
	end
end

-- Lines on the beats where they are wide enough apart, and on every bar or every few else.
local function DrawGrid()
	local beat, first = Desk.Beat(), Desk.Show.First
	local every = 1
	while every * beat * scale < 9 do
		every *= if every == 1 then 4 else 2
	end
	local index = math.ceil((left - first) / beat / every) * every
	local used = 0
	while used < 400 do
		local x = X(first + index * beat)
		if x > Wide() then
			break
		end
		if x >= 0 then
			used += 1
			local line = grid[used]
			if line == nil then
				line = Theme.Make("Frame", area, { Name = "Beat" })
				grid[used] = line
			end
			line.Visible = true
			line.Position, line.Size = UDim2.fromOffset(x, 0), UDim2.new(0, 1, 1, 0)
			line.BackgroundColor3 = if index % (every * 4) == 0 then Theme.LINE else Color3.fromRGB(19, 19, 22)
		end
		index += every
	end
	for more = used + 1, #grid do
		grid[more].Visible = false
	end

	local step = 0.5
	for _, wider in { 1, 2, 5, 10, 15, 30, 60, 120 } do
		if step * scale < 62 then
			step = wider
		end
	end
	used = 0
	for at = math.ceil(left / step), math.floor(At(Wide()) / step) do
		used += 1
		local tick = ticks[used]
		if tick == nil then
			tick = Theme.Label(ruler, "", { TextColor3 = Theme.MUTED, TextSize = 11, Font = Theme.MONO, Size = UDim2.fromOffset(60, RULER) })
			Theme.Make("Frame", tick, { BackgroundColor3 = Theme.EDGE, Position = UDim2.new(0, -4, 1, -7), Size = UDim2.fromOffset(1, 6) })
			ticks[used] = tick
		end
		local time = at * step
		tick.Visible = true
		tick.Position = UDim2.fromOffset(X(time) + 4, 0)
		tick.Text = if step < 1 then string.format("%d:%04.1f", time // 60, time % 60) else string.format("%d:%02d", time // 60, time % 60)
	end
	for more = used + 1, #ticks do
		ticks[more].Visible = false
	end
end

local waved = ""
-- The loudness of the music, one column of pixels at a time.
local function DrawWave()
	local wide = math.clamp(math.floor(Wide()), 1, 4096)
	local track = Desk.Tracks.Get(Desk.Show.Track)
	local key = `{wide} {left} {scale} {if track ~= nil then track.Id else ""}`
	waveGui.Visible = track ~= nil
	if track == nil or key == waved then
		return
	end
	waved = key
	if wave.Size.X ~= wide then
		wave:Resize(wide, WAVE)
	end
	local pixels = buffer.create(wide * WAVE * 4)
	local peaks, middle = track.Peaks, WAVE / 2
	for x = 0, wide - 1 do
		local from, to = math.floor(At(x) * 10), math.floor(At(x + 1) * 10)
		local loud = 0
		for at = from, to do
			loud = math.max(loud, tonumber(string.sub(peaks, at * 2 + 1, at * 2 + 2), 16) or 0)
		end
		if loud > 0 then
			local half = math.max(loud / 255 * (middle - 2), 0.5)
			for y = math.floor(middle - half), math.ceil(middle + half) - 1 do
				buffer.writeu32(pixels, (y * wide + x) * 4, 0xFF69605C)
			end
		end
	end
	wave:FromBuffer(pixels)
end

-- Goes to what was selected, if none of it is in view, or to a rack.
local function Reveal(place: number?)
	local wide, high = Wide(), area.AbsoluteSize.Y
	local top, tallness: number, number = 0, 0
	if place ~= nil then
		for _, lane in lanes do
			if lane.Place.Id == place then
				top, tallness = lane.Top, lane.High
			end
		end
	else
		local cues = Desk.Cues()
		for _, cue in cues do
			local x, y = X(cue.Time + Length(cue)), lanes[laneOf[cue.Id]].Top + (rowOf[cue.Id] - 1) * ROW - down
			if x >= 0 and x < wide and y >= 0 and y + ROW <= high then
				return
			end
		end
		local cue = cues[1]
		if cue == nil then
			return
		end
		top, tallness = lanes[laneOf[cue.Id]].Top + (rowOf[cue.Id] - 1) * ROW, ROW + 5
		local x = X(cue.Time + Length(cue))
		if x < 0 or x > wide - 20 then
			left = cue.Time - wide / scale * 0.2
		end
	end
	if top < down or tallness > high then
		down = top
	elseif top + tallness > down + high then
		down = top + tallness - high
	end
	Hold()
	Timeline.Again()
end

local stepped = os.clock()
-- Scrolls under a drag that is held at an edge.
local function Reach(delta: number)
	local at, from, size = Theme.Pointer(), area.AbsolutePosition, area.AbsoluteSize
	local function Push(place: number, length: number): number
		local out = if place < BRINK then place - BRINK elseif place > length - BRINK then place - length + BRINK else 0
		return math.clamp(out / 40, -1, 1) * FASTEST * delta
	end
	local wasLeft, wasDown = left, down
	left += Push(at.X - from.X, size.X) / scale
	down += Push(at.Y - from.Y, size.Y)
	Hold()
	if left ~= wasLeft or down ~= wasDown then
		Theme.Again()
		Timeline.Again()
	end
end

function Timeline.Step()
	local now = os.clock()
	if root.Visible and Wide() >= 20 then
		if reaching and Theme.IsDragging() then
			Reach(math.min(now - stepped, 0.1))
		elseif seek then
			seek = false
			Reveal(Desk.Rack)
		end
	end
	stepped = now
	if drawn or not root.Visible or Wide() < 20 then
		return
	end
	drawn = true
	Hold()
	DrawLanes()
	DrawGrid()
	DrawWave()
	DrawBars()
	local whole = Desk.Show.Seconds * 1.04
	thumb.Position = UDim2.new(left / whole, 0, 0, 3)
	thumb.Size = UDim2.new(math.min(Wide() / scale / whole, 1), 0, 1, -6)
	local high = area.AbsoluteSize.Y
	thumbDown.Visible = tall > high
	thumbDown.Position, thumbDown.Size = UDim2.new(0, 3, down / math.max(tall, 1), 0), UDim2.new(1, -4, math.min(high / math.max(tall, 1), 1), 0)
end

-- Where the playhead stands on the canvas, and whether it can be seen. It turns the page when the
-- show plays past the right end, but not when somebody has scrolled away from it.
function Timeline.Head(time: number, follow: boolean): (number, number, number, boolean)
	local x = X(time)
	local out = x > Wide() - 8 or x < 0
	local passed = follow and x > Wide() - 8 and headAt <= Wide() - 8 and headAt >= 0
	if Wide() >= 20 and out and not Theme.IsDragging() and (passed or jumped) then
		left = math.max(if follow then time - 0.5 else time - Wide() / scale * 0.3, 0)
		Hold()
		Timeline.Again()
		x = X(time)
	end
	headAt = x
	jumped = jumped and (Wide() < 20 or Theme.IsDragging())
	local at = ruler.AbsolutePosition
	return at.X + x, at.Y, RULER + WAVE + area.AbsoluteSize.Y, root.Visible and x >= 0 and x <= Wide()
end

-- --- the pointer -----------------------------------------------------------------

local function Point(at: Vector2): (number, number)
	local from = area.AbsolutePosition
	return at.X - from.X, at.Y - from.Y
end
local function LaneAt(y: number): (number?, Lane?)
	for index, lane in lanes do
		if y + down >= lane.Top and y + down < lane.Top + lane.High then
			return index, lane
		end
	end
	return nil, nil
end
local function CueAt(x: number, y: number): Cue?
	local _, lane = LaneAt(y)
	if lane == nil then
		return nil
	end
	local row = math.floor((y + down - lane.Top - 3) / ROW) + 1
	-- A block lies over the lines of those that go up under it.
	local block: Cue?, line: Cue? = nil, nil
	for _, cue in lane.Cues do
		if rowOf[cue.Id] == row then
			local up, burn = Length(cue)
			local from, burst = X(cue.Time), X(cue.Time + up)
			if x >= burst - 1 and x <= math.max(burst + burn * scale, burst + 4) then
				block = cue
			elseif x >= from - 2 and x < burst then
				line = cue
			end
		end
	end
	return block or line
end

-- Whether a firework let go here goes into the show, and where. For the library's drags.
function Timeline.Drop(at: Vector2, work: string, loose: boolean): boolean
	if not root.Visible or not Theme.Inside(area, at) then
		return false
	end
	local x, y = Point(at)
	local _, lane = LaneAt(y)
	if lane ~= nil then
		Desk.Add(lane.Place.Id, At(x), work, loose)
	end
	return true
end
-- Where the burst of a carried firework would lie, for the marker, or nil beside the lanes.
function Timeline.Over(at: Vector2, work: string, loose: boolean): (Vector2?, Vector2?)
	if not root.Visible or not Theme.Inside(area, at) then
		return nil, nil
	end
	local x, y = Point(at)
	local _, lane = LaneAt(y)
	if lane == nil then
		return nil, nil
	end
	local entry = Desk.Catalogue.Get(work) :: Desk.Entry
	local time = Desk.Light(work, At(x), loose)
	local from = area.AbsolutePosition
	return Vector2.new(from.X + X(time), from.Y + lane.Top - down + 2), Vector2.new((entry.Lift + entry.Burn) * scale, lane.High - 5)
end

local function Loose(): boolean
	return UserInputService:IsKeyDown(Enum.KeyCode.LeftAlt)
end
local function More(): boolean
	return UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) or UserInputService:IsKeyDown(Enum.KeyCode.LeftControl)
end

local tip: TextLabel
local function Tip(at: Vector2?, text: string?)
	tip.Visible = at ~= nil
	if at ~= nil then
		tip.Position = UDim2.fromOffset(at.X + 14, at.Y - 20)
		tip.Text = text or ""
	end
end

local function DragCue(cue: Cue, start: Vector2)
	local up = Length(cue)
	local begun = false
	local grabbed = At((Point(start))) - cue.Time
	Theme.Drag(function(at)
		if not begun and (at - start).Magnitude < 4 then
			return
		end
		begun, ghosted, reaching = true, true, true
		local time = At((Point(at))) - grabbed
		if Desk.Snap and not Loose() then
			time = Desk.Nearest(time + up) - up
		end
		-- The first of what is selected stops at the start, and so do the others.
		local cues = Desk.Cues()
		shift = math.clamp(time - cue.Time, -cues[1].Time, math.max(Desk.Show.Seconds - cues[#cues].Time, 0))
		local _, y = Point(at)
		lift = Desk.Reach((LaneAt(math.clamp(y, 1 - down, tall - down - 1)) or laneOf[cue.Id]) - laneOf[cue.Id])
		local lane = lanes[math.clamp(laneOf[cue.Id] + lift, 1, #lanes)]
		Tip(at, `{Theme.Clock(cue.Time + shift + up)}  {lane.Place.Name}`)
		Timeline.Again()
	end, function(_, kept)
		reaching = false
		Tip(nil)
		if begun and kept and (shift ~= 0 or lift ~= 0) then
			-- The bars stay where they were let go until the server has moved them.
			Desk.Nudge(shift, lift)
			task.delay(0.6, function()
				if ghosted and not Theme.IsDragging() then
					ghosted, shift, lift = false, 0, 0
					Timeline.Again()
				end
			end)
		else
			ghosted, shift, lift = false, 0, 0
			Timeline.Again()
			if not begun and kept then
				-- Only pressed, and not dragged with all the others.
				mine = true
				Desk.Select({ cue.Id })
			end
		end
	end)
end

local function Marquee(start: Vector2, more: boolean)
	local before = Desk.Ids()
	local begun = false
	-- Where it began in the show and in the list of racks, as both may scroll under it.
	local time, deep = At((Point(start))), select(2, Point(start)) + down
	Theme.Drag(function(at)
		if not begun and (at - start).Magnitude < 4 then
			return
		end
		begun, reaching = true, true
		local ax, ay = X(time), deep - down
		local bx, by = Point(at)
		local x0, x1 = math.clamp(math.min(ax, bx), 0, Wide()), math.clamp(math.max(ax, bx), 0, Wide())
		local y0, y1 = math.min(ay, by), math.max(ay, by)
		local from, to = math.min(ax, bx), math.max(ax, bx)
		bar.Visible = true
		bar.Position, bar.Size = UDim2.fromOffset(x0, y0), UDim2.fromOffset(x1 - x0, y1 - y0)
		local inside: { number } = if more then table.clone(before) else {}
		for _, lane in lanes do
			for _, cue in lane.Cues do
				local up, burn = Length(cue)
				local top = lane.Top - down + 3 + (rowOf[cue.Id] - 1) * ROW
				if X(cue.Time + up) <= to and X(cue.Time + up + burn) >= from and top <= y1 and top + ROW >= y0 then
					table.insert(inside, cue.Id)
				end
			end
		end
		mine = true
		Desk.Select(inside)
	end, function(at)
		reaching = false
		bar.Visible = false
		if not begun and not more then
			Desk.Select({})
			Desk.Seek(At((Point(at))))
		end
	end)
end

local function Pan(button: Enum_UserInputType)
	local start, from, top = Theme.Pointer(), left, down
	Theme.Drag(function(at)
		left, down = from - (at.X - start.X) / scale, top - (at.Y - start.Y)
		Hold()
		Timeline.Again()
	end, function() end, button)
end

local function Context(at: Vector2)
	local x, y = Point(at)
	local time = At(x)
	local cue = CueAt(x, y)
	local _, lane = LaneAt(y)
	local items: { Theme.Item } = {}
	if cue ~= nil then
		if not Desk.Selected[cue.Id] then
			Desk.Select({ cue.Id })
		end
		local entry = Desk.Catalogue.Get(cue.Work) :: Desk.Entry
		items = {
			Theme.Item("Fire it now", nil, function() Desk.Fire(cue.Place, cue.Work, cue.Lean, cue.Near) end),
			Theme.Item("Duplicate", "Ctrl D", Desk.Duplicate),
			Theme.Item("Copy", "Ctrl C", Desk.Copy),
			Theme.Item("Delete", "Del", Desk.Remove),
			Theme.Item(`Select every {entry.Name}`, nil, function()
				local ids: { number } = {}
				for id, other in Desk.Show.Cues do
					if other.Work == cue.Work then
						table.insert(ids, id)
					end
				end
				Desk.Select(ids)
			end),
			Theme.Item("Pick this firework", nil, function() Desk.Pick(cue.Work) end),
		}
	elseif lane ~= nil then
		local entry = Desk.Catalogue.Get(Desk.Work) :: Desk.Entry
		table.insert(items, Theme.Item(`Add {entry.Name}`, nil, function() Desk.Add(lane.Place.Id, time) end))
		if Desk.HasCopy() then
			table.insert(items, Theme.Item("Paste here", "Ctrl V", function() Desk.Paste(time) end))
		end
		table.insert(items, Theme.Item(`Select all of {lane.Place.Name}`, nil, function()
			local ids: { number } = {}
			for _, other in lane.Cues do
				table.insert(ids, other.Id)
			end
			Desk.Select(ids)
		end))
	end
	Theme.Menu(at, items)
end

function Timeline.Build(parent: Instance): Frame
	root = Theme.Make("Frame", parent, { Name = "Timeline", BackgroundTransparency = 1, Size = UDim2.fromScale(1, 1) })
	local side = Theme.Make("Frame", root, { Name = "Music", BackgroundTransparency = 1, Size = UDim2.fromOffset(HEAD, RULER + WAVE) })
	local track = Theme.Label(side, "", { Position = UDim2.fromOffset(8, RULER), Size = UDim2.new(1, -10, 0, WAVE), TextColor3 = Theme.MUTED, TextWrapped = true })
	ruler = Theme.Make("Frame", root, { Name = "Ruler", Active = true, BackgroundColor3 = Theme.BLACK, Position = UDim2.fromOffset(HEAD, 0), Size = UDim2.new(1, -HEAD - SIDE, 0, RULER + WAVE), ClipsDescendants = true })
	waveGui = Theme.Make("ImageLabel", ruler, { Name = "Wave", Position = UDim2.fromOffset(0, RULER), Size = UDim2.new(1, 0, 0, WAVE) })
	wave = Theme.Make("EditableImage", ReplicatedStorage, { Name = "ShowWave" }) :: EditableImage
	wave:Resize(8, WAVE)
	waveGui.Image = wave.ContentId
	heads = Theme.Make("Frame", root, { Name = "Racks", Active = true, BackgroundTransparency = 1, Position = UDim2.fromOffset(0, RULER + WAVE), Size = UDim2.new(0, HEAD, 1, -RULER - WAVE - FOOT), ClipsDescendants = true })
	area = Theme.Make("Frame", root, { Name = "Lanes", Active = true, BackgroundColor3 = Theme.BLACK, Position = UDim2.fromOffset(HEAD, RULER + WAVE), Size = UDim2.new(1, -HEAD - SIDE, 1, -RULER - WAVE - FOOT), ClipsDescendants = true })
	Theme.Rule(root, true, UDim.new(0, RULER + WAVE - 1))
	Theme.Rule(root, false, UDim.new(0, HEAD - 1))
	bar = Theme.Make("Frame", area, { Name = "Marquee", BackgroundColor3 = Theme.ACCENT, BackgroundTransparency = 0.8, BorderSizePixel = 1, BorderColor3 = Theme.ACCENT, Visible = false, ZIndex = 6 })
	local scroll = Theme.Make("Frame", root, { Name = "Scroll", Active = true, Position = UDim2.new(0, HEAD, 1, -FOOT), Size = UDim2.new(1, -HEAD - SIDE, 0, FOOT) })
	local scrollDown = Theme.Make("Frame", root, { Name = "ScrollDown", Active = true, Position = UDim2.new(1, -SIDE, 0, RULER + WAVE), Size = UDim2.new(0, SIDE, 1, -RULER - WAVE - FOOT) })
	thumbDown = Theme.Make("Frame", scrollDown, { Name = "Thumb", BackgroundColor3 = Theme.EDGE, CornerSize = UDim.new(0, 2) })
	thumb = Theme.Make("Frame", scroll, { Name = "Thumb", BackgroundColor3 = Theme.EDGE, CornerSize = UDim.new(0, 2) })
	tip = Theme.Make("TextLabel", Theme.Over(), { Name = "Tip", BackgroundTransparency = 0, BackgroundColor3 = Theme.RAISED, Font = Theme.MONO, Size = UDim2.fromOffset(128, 18), PaddingLeft = UDim.new(0, 6), Visible = false })

	local pressed, pressedAt = 0, Vector2.zero
	area.InputBegan:Connect(function(input: InputObject)
		local at = Theme.Pointer(input)
		local x, y = Point(at)
		if input.UserInputType == Enum.UserInputType.MouseButton3 then
			Pan(Enum.UserInputType.MouseButton3)
		elseif input.UserInputType == Enum.UserInputType.MouseButton2 then
			Context(at)
		elseif input.UserInputType == Enum.UserInputType.MouseButton1 then
			local twice = os.clock() - pressed < 0.35 and (at - pressedAt).Magnitude < 5
			pressed, pressedAt = if twice then 0 else os.clock(), at
			local cue = CueAt(x, y)
			local _, lane = LaneAt(y)
			if cue == nil then
				if twice and lane ~= nil then
					Desk.Add(lane.Place.Id, At(x), nil, Loose())
				else
					Marquee(at, More())
				end
			elseif twice then
				Desk.Pick(cue.Work)
				Desk.Seek(cue.Time)
			elseif More() then
				if Desk.Selected[cue.Id] then
					Desk.Unselect(cue.Id)
				else
					Desk.Select({ cue.Id }, true)
				end
			else
				if not Desk.Selected[cue.Id] then
					Desk.Select({ cue.Id })
				end
				DragCue(cue, at)
			end
		end
	end)
	local function Scrub(at: Vector2)
		Desk.Scrub(At((Point(at))))
	end
	ruler.InputBegan:Connect(function(input: InputObject)
		if input.UserInputType == Enum.UserInputType.MouseButton1 then
			Scrub(Theme.Pointer(input))
			Theme.Drag(Scrub, function()
				Desk.Let()
			end)
		elseif input.UserInputType == Enum.UserInputType.MouseButton3 then
			Pan(Enum.UserInputType.MouseButton3)
		end
	end)
	scroll.InputBegan:Connect(function(input: InputObject)
		if input.UserInputType ~= Enum.UserInputType.MouseButton1 then
			return
		end
		local start, from = Theme.Pointer(input).X, left
		Theme.Drag(function(at)
			left = from + (at.X - start) / Wide() * Desk.Show.Seconds * 1.04
			Hold()
			Timeline.Again()
		end, function() end)
	end)
	scrollDown.InputBegan:Connect(function(input: InputObject)
		if input.UserInputType ~= Enum.UserInputType.MouseButton1 then
			return
		end
		local start, from = Theme.Pointer(input).Y, down
		Theme.Drag(function(at)
			down = from + (at.Y - start) / math.max(area.AbsoluteSize.Y, 1) * tall
			Hold()
			Timeline.Again()
		end, function() end)
	end)
	local function Wheel(input: InputObject)
		if input.UserInputType ~= Enum.UserInputType.MouseWheel then
			return
		end
		local notches = input.Position.Z
		if UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) then
			left -= notches * 80 / scale
			Hold()
			Timeline.Again()
		else
			Timeline.Zoom(1.2 ^ notches, (Point(Theme.Pointer())))
		end
	end
	area.InputChanged:Connect(Wheel)
	ruler.InputChanged:Connect(Wheel)
	heads.InputChanged:Connect(function(input: InputObject)
		if input.UserInputType == Enum.UserInputType.MouseWheel then
			down -= input.Position.Z * ROW * 2
			Hold()
			Timeline.Again()
		end
	end)
	area:GetPropertyChangedSignal("AbsoluteSize"):Connect(Timeline.Again)

	Desk.On({ "Show" }, function()
		if not Theme.IsDragging() then
			ghosted, shift, lift = false, 0, 0
		end
		Pack()
		local music = Desk.Tracks.Get(Desk.Show.Track)
		track.Text = if music ~= nil then music.Name else "No music"
		Timeline.Again()
	end)
	Desk.On({ "Select" }, function()
		seek = seek or not mine
		mine = false
		Timeline.Again()
	end)
	Desk.On({ "Clock" }, function()
		jumped = true
	end)
	local aimed: number? = nil
	Desk.On({ "Point" }, function()
		-- On foot the timeline shows the rack one stands before.
		if Desk.Mode == "Walk" and Desk.Aimed ~= nil and Desk.Aimed ~= aimed then
			Reveal(Desk.Aimed)
		end
		aimed = Desk.Aimed
		Timeline.Again()
	end)
	Pack()
	return root
end

return Timeline
