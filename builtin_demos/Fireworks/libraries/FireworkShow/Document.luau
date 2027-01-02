--!strict
-- A show as data: where the racks stand, what goes up when, and what each piece costs. Nothing
-- here touches the world, so the server that owns a show and the editor that draws it both use
-- this, and a show can be written out as text and read again.
--
-- A show is never changed. An edit makes a new one that shares every cue it left alone, so undo
-- keeps the old ones for little, and `Changes` finds what is new by comparing the cues' tables.

export type Cue = {
	Id: number,
	Time: number, -- when the fuse is lit, seconds from the start of the show
	Work: string, -- its number in the catalogue
	Place: number, -- the rack it goes up from
	Lean: number, -- degrees to the right of straight up
	Near: number, -- degrees towards who watches
}
export type Place = { Id: number, Name: string, X: number, Z: number, Turn: number, Rack: string }
export type Show = {
	Name: string,
	Seconds: number,
	Track: string, -- "" for no music
	Volume: number,
	Bpm: number,
	First: number, -- when the first beat is
	Cues: { [number]: Cue },
	Places: { Place },
	Costs: { [string]: number }, -- of what costs something else than the catalogue says
	Next: number, -- the number of the next cue or rack
}
-- What the server tells an editor: all of it after `Fresh`, or only what differs.
export type Change = {
	Fresh: boolean?,
	Head: { [string]: any }?,
	Places: { Place }?,
	Costs: { [string]: number }?,
	Cues: { Cue }?,
	Gone: { number }?,
}
-- What there is to choose from. The document takes nothing it does not know.
export type Stock = { Work: (id: string) -> boolean, Rack: (id: string) -> boolean, Track: (id: string) -> boolean }
export type Op = { [string]: any }

local Document = {}

Document.MOST_CUES = 1500
Document.MOST_PLACES = 48
Document.LONGEST = 900
Document.WIDEST = 180 -- metres from the middle a rack may stand
Document.STEEPEST = 75

local HEAD = { "Name", "Seconds", "Track", "Volume", "Bpm", "First", "Next" }

-- Text of a show is one thing in a line and commas between, so a name has neither.
local function Name(text: string): string
	return (string.gsub(string.sub(text, 1, 40), "[%c,]", " "))
end
local function Finite(value: any): number?
	if type(value) ~= "number" or value ~= value or math.abs(value) == math.huge then
		return nil
	end
	return value
end
local function Within(value: any, least: number, most: number, step: number): number?
	local number = Finite(value)
	return if number ~= nil then math.clamp(math.round(number / step) * step, least, most) else nil
end

function Document.New(name: string): Show
	return { Name = Name(name), Seconds = 60, Track = "", Volume = 0.6, Bpm = 120, First = 0, Cues = {}, Places = {}, Costs = {}, Next = 1 }
end

function Document.Place(show: Show, id: number): Place?
	for _, place in show.Places do
		if place.Id == id then
			return place
		end
	end
	return nil
end

-- Where a rack stands in the world, turned by its degrees.
function Document.Foot(place: Place): CFrame
	return CFrame.new(place.X, 0, place.Z) * CFrame.Angles(0, -math.rad(place.Turn), 0)
end

function Document.Count(show: Show): number
	local count = 0
	for _ in show.Cues do
		count += 1
	end
	return count
end

-- The cues in the order they are fired.
function Document.Sorted(show: Show): { Cue }
	local list: { Cue } = {}
	for _, cue in show.Cues do
		table.insert(list, cue)
	end
	table.sort(list, function(a: Cue, b: Cue): boolean
		return if a.Time ~= b.Time then a.Time < b.Time else a.Id < b.Id
	end)
	return list
end

-- A cue out of what somebody asked for, with what is missing taken from `from`, or nil if it
-- makes no sense.
local function Checked(show: Show, stock: Stock, asked: Op, from: Cue?, id: number): Cue?
	local work = if asked.Work ~= nil then asked.Work elseif from ~= nil then from.Work else nil
	local place = if asked.Place ~= nil then asked.Place elseif from ~= nil then from.Place else nil
	local time = Within(if asked.Time ~= nil then asked.Time elseif from ~= nil then from.Time else nil, 0, show.Seconds, 0.001)
	local lean = Within(if asked.Lean ~= nil then asked.Lean elseif from ~= nil then from.Lean else 0, -Document.STEEPEST, Document.STEEPEST, 0.1)
	local near = Within(if asked.Near ~= nil then asked.Near elseif from ~= nil then from.Near else 0, -Document.STEEPEST, Document.STEEPEST, 0.1)
	if type(work) ~= "string" or not stock.Work(work) or type(place) ~= "number" or Document.Place(show, place) == nil or time == nil or lean == nil or near == nil then
		return nil
	end
	return { Id = id, Time = time, Work = work, Place = place, Lean = lean, Near = near }
end

local function CheckedPlace(stock: Stock, asked: Op, from: Place?, id: number): Place?
	local plain = from or { Id = id, Name = `P{id}`, X = 0, Z = 0, Turn = 0, Rack = "" }
	local x = Within(if asked.X ~= nil then asked.X else plain.X, -Document.WIDEST, Document.WIDEST, 0.01)
	local z = Within(if asked.Z ~= nil then asked.Z else plain.Z, -Document.WIDEST, Document.WIDEST, 0.01)
	local turn = Finite(if asked.Turn ~= nil then asked.Turn else plain.Turn)
	local rack = if asked.Rack ~= nil then asked.Rack else plain.Rack
	local name = if asked.Name ~= nil then asked.Name else plain.Name
	if x == nil or z == nil or turn == nil or type(rack) ~= "string" or not stock.Rack(rack) or type(name) ~= "string" then
		return nil
	end
	return { Id = id, Name = if name == "" then plain.Name else string.sub(Name(name), 1, 12), X = x, Z = z, Turn = math.round((turn + 180) % 360 - 180), Rack = rack }
end

local function List(value: any): { any }
	return if type(value) == "table" then value else {}
end

-- Does what an editor asks. Returns the new show, or nil, then why not or what else there is to say,
-- and the numbers of what it made. An edit is done whole or not at all.
--
--   Add     Cues = { { Time, Work, Place, Lean?, Near? } }
--   Set     Ids, and any of Time, Work, Place, Lean, Near for all of them, By seconds later
--   Move    Ids, By seconds, Up places further down the list
--   Remove  Ids
--   AddPlace / SetPlace / RemovePlace   Id, Name, X, Z, Turn, Rack
--   Cost    Work, Cost, or no Cost to go back to the catalogue's
--   Head    any of Name, Seconds, Track, Volume, Bpm, First
function Document.Apply(show: Show, stock: Stock, op: Op): (Show?, string?, { number })
	local made: { number } = {}
	local kind = op.Op
	local next = table.clone(show)
	-- What there is to say though it was done.
	local note: string? = nil
	if kind == "Add" then
		next.Cues = table.clone(show.Cues)
		local asked = List(op.Cues)
		if Document.Count(show) + #asked > Document.MOST_CUES then
			return nil, `a show holds {Document.MOST_CUES} cues`, made
		end
		for _, row in asked do
			local cue = if type(row) == "table" then Checked(show, stock, row, nil, next.Next) else nil
			if cue == nil then
				return nil, "that cue names nothing there is", made
			end
			next.Cues[cue.Id] = cue
			next.Next += 1
			table.insert(made, cue.Id)
		end
		if #made == 0 then
			return nil, "nothing to add", made
		end
	elseif kind == "Set" or kind == "Move" or kind == "Remove" then
		next.Cues = table.clone(show.Cues)
		local ids = List(op.Ids)
		local by: number, up: number = 0, 0
		local order: { [number]: number } = {}
		for index, place in show.Places do
			order[place.Id] = index
		end
		if kind == "Move" then
			by = Finite(op.By) or 0
			up = math.round(Finite(op.Up) or 0)
			-- All of them stop where the first of them has to, and so keep their distances.
			for _, id in ids do
				local cue = show.Cues[id]
				if cue ~= nil then
					by = math.clamp(by, -cue.Time, show.Seconds - cue.Time)
					local at = order[cue.Place] :: number
					up = math.clamp(up, 1 - at, #show.Places - at)
				end
			end
		end
		local touched = 0
		for _, id in ids do
			local cue = show.Cues[id]
			if cue == nil then
				continue
			end
			touched += 1
			if kind == "Remove" then
				next.Cues[id] = nil
			else
				local wish: Op = op
				local later = Finite(op.By)
				if kind == "Set" and later ~= nil then
					wish = table.clone(op)
					wish.Time = cue.Time + later
				end
				if kind == "Move" then
					wish = { Time = cue.Time + by, Place = show.Places[(order[cue.Place] :: number) + up].Id }
				end
				local changed = Checked(show, stock, wish, cue, id)
				if changed == nil then
					return nil, "that change makes no sense", made
				end
				next.Cues[id] = changed
			end
		end
		if touched == 0 then
			return nil, "those cues are gone", made
		end
	elseif kind == "AddPlace" then
		if #show.Places >= Document.MOST_PLACES then
			return nil, `a show holds {Document.MOST_PLACES} racks`, made
		end
		local place = CheckedPlace(stock, op, nil, show.Next)
		if place == nil then
			return nil, "that rack makes no sense", made
		end
		next.Places = table.clone(show.Places)
		table.insert(next.Places, place)
		next.Next += 1
		table.insert(made, place.Id)
	elseif kind == "SetPlace" or kind == "RemovePlace" then
		local at = 0
		for index, place in show.Places do
			if place.Id == op.Id then
				at = index
			end
		end
		if at == 0 then
			return nil, "that rack is gone", made
		end
		next.Places = table.clone(show.Places)
		if kind == "SetPlace" then
			local place = CheckedPlace(stock, op, show.Places[at], show.Places[at].Id)
			if place == nil then
				return nil, "that rack makes no sense", made
			end
			next.Places[at] = place
		else
			-- What was loaded in it goes with it.
			table.remove(next.Places, at)
			next.Cues = table.clone(show.Cues)
			for id, cue in show.Cues do
				if cue.Place == op.Id then
					next.Cues[id] = nil
				end
			end
		end
	elseif kind == "Cost" then
		if type(op.Work) ~= "string" or not (stock.Work(op.Work) or stock.Rack(op.Work)) then
			return nil, "there is no such piece", made
		end
		next.Costs = table.clone(show.Costs)
		next.Costs[op.Work] = if op.Cost ~= nil then Within(op.Cost, 0, 1e6, 0.01) else nil
	elseif kind == "Head" then
		if type(op.Name) == "string" and string.match(op.Name, "%S") ~= nil then
			next.Name = Name(op.Name)
		end
		if type(op.Track) == "string" and (op.Track == "" or stock.Track(op.Track)) then
			next.Track = op.Track
		end
		next.Volume = Within(op.Volume, 0, 2, 0.01) or show.Volume
		next.Bpm = Within(op.Bpm, 20, 300, 0.01) or show.Bpm
		next.First = Within(op.First, 0, 30, 0.001) or show.First
		local seconds = Within(op.Seconds, 5, Document.LONGEST, 0.1)
		if seconds ~= nil then
			-- No shorter than its last cue, or that would never be fired.
			local last = 0
			for _, cue in show.Cues do
				last = math.max(last, math.ceil(cue.Time))
			end
			if last > seconds then
				note, seconds = `its last cue is fired after {last - 1} seconds`, last
			end
			next.Seconds = seconds
		end
	else
		return nil, "no such edit", made
	end
	return next, note, made
end

-- --- what differs --------------------------------------------------------------

-- What makes `new` of `old`, in pieces small enough to send.
function Document.Changes(old: Show?, new: Show): { Change }
	local PIECE = 300
	local first: Change = {}
	if old == nil then
		first.Fresh = true
	end
	local differs = false
	local head: { [string]: any } = {}
	for _, key in HEAD do
		head[key] = (new :: any)[key]
		differs = differs or old == nil or (old :: any)[key] ~= (new :: any)[key]
	end
	first.Head = if differs then head else nil
	if old == nil or old.Places ~= new.Places then
		first.Places = new.Places
	end
	if old == nil or old.Costs ~= new.Costs then
		first.Costs = new.Costs
	end
	local changes = { first }
	local cues: { Cue }, gone: { number } = {}, {}
	if old == nil or old.Cues ~= new.Cues then
		for id, cue in new.Cues do
			if old == nil or old.Cues[id] ~= cue then
				table.insert(cues, cue)
			end
		end
		if old ~= nil then
			for id in old.Cues do
				if new.Cues[id] == nil then
					table.insert(gone, id)
				end
			end
		end
	end
	for from = 1, math.max(#cues, #gone), PIECE do
		local piece = if from == 1 then first else {} :: Change
		if from <= #cues then
			piece.Cues = table.move(cues, from, math.min(from + PIECE - 1, #cues), 1, {})
		end
		if from <= #gone then
			piece.Gone = table.move(gone, from, math.min(from + PIECE - 1, #gone), 1, {})
		end
		if from > 1 then
			table.insert(changes, piece)
		end
	end
	return changes
end

function Document.Merge(show: Show?, change: Change): Show
	local next = if show == nil or change.Fresh then Document.New("") else table.clone(show)
	for key, value in change.Head or {} do
		(next :: any)[key] = value
	end
	next.Places = change.Places or next.Places
	if change.Costs ~= nil then
		next.Costs = change.Costs
	end
	if change.Cues ~= nil or change.Gone ~= nil then
		next.Cues = table.clone(next.Cues)
		for _, cue in change.Cues or {} do
			next.Cues[cue.Id] = cue
		end
		for _, id in change.Gone or {} do
			next.Cues[id] = nil
		end
	end
	return next
end

-- --- as text -------------------------------------------------------------------

-- One thing in a line, so that a show can be kept in a file, read by a person or a sheet, and
-- pasted back. Racks are named by the order they stand in.
function Document.ToText(show: Show): string
	local lines = { `show,{show.Name},{show.Seconds},{show.Track},{show.Volume},{show.Bpm},{show.First}` }
	local order = {}
	for index, place in show.Places do
		order[place.Id] = index
		table.insert(lines, `rack,{place.Name},{place.X},{place.Z},{place.Turn},{place.Rack}`)
	end
	local priced = {}
	for work in show.Costs do
		table.insert(priced, work)
	end
	table.sort(priced)
	for _, work in priced do
		table.insert(lines, `cost,{work},{show.Costs[work]}`)
	end
	for _, cue in Document.Sorted(show) do
		table.insert(lines, string.format("cue,%.3f,%s,%d,%g,%g", cue.Time, cue.Work, order[cue.Place], cue.Lean, cue.Near))
	end
	return table.concat(lines, "\n")
end

-- Returns the show, or nil and which line is wrong.
function Document.FromText(text: string, stock: Stock): (Show?, string?)
	local show = Document.New("Show")
	local cues: { Op } = {}
	local number = 0
	for line in string.gmatch(text, "[^\r\n]+") do
		number += 1
		if string.match(line, "%S") == nil then
			continue
		end
		local f = string.split(line, ",")
		local kind = string.match(f[1], "%S+")
		local op: Op?
		if kind == "show" then
			op = { Op = "Head", Name = f[2], Seconds = tonumber(f[3]), Track = f[4], Volume = tonumber(f[5]), Bpm = tonumber(f[6]), First = tonumber(f[7]) }
		elseif kind == "rack" then
			op = { Op = "AddPlace", Name = f[2], X = tonumber(f[3]), Z = tonumber(f[4]), Turn = tonumber(f[5]), Rack = f[6] }
		elseif kind == "cost" then
			op = { Op = "Cost", Work = f[2], Cost = tonumber(f[3]) }
		elseif kind == "cue" then
			local place = show.Places[tonumber(f[4]) or 0]
			table.insert(cues, { Time = tonumber(f[2]), Work = f[3], Place = if place ~= nil then place.Id else nil, Lean = tonumber(f[5]), Near = tonumber(f[6]) } :: Op)
			continue
		else
			return nil, `line {number}: "{string.sub(line, 1, 24)}" starts with no word of a show`
		end
		local next, why = Document.Apply(show, stock, op :: Op)
		if next == nil then
			return nil, `line {number}: {why}`
		end
		show = next
	end
	if number == 0 then
		return nil, "there is no text"
	end
	if #cues > 0 then
		local next, why = Document.Apply(show, stock, { Op = "Add", Cues = cues })
		if next == nil then
			return nil, `the cues: {why}`
		end
		show = next
	end
	return show, nil
end

return Document
