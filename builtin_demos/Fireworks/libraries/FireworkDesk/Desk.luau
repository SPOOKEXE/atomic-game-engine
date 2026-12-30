--!strict
-- What all parts of the editor share: the show as the server last told it, what is picked and
-- selected, and the clock. A part asks the server for a change through `Ask` and draws again when
-- `On` says that something is new; no part talks to another.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Catalogue = require(script.Parent.Parent.FireworkKit.Catalogue)
local Racks = require(script.Parent.Parent.FireworkKit.Racks)
local Document = require(script.Parent.Parent.FireworkShow.Document)
local Shows = require(script.Parent.Parent.FireworkShow.Shows)
local Tracks = require(script.Parent.Parent.FireworkShow.Tracks)

export type Cue = Document.Cue
export type Place = Document.Place
export type Show = Document.Show
export type Entry = Catalogue.Entry
export type Answer = { Op: string, Ok: boolean, Said: string?, Made: { number }?, Tag: number? }
-- What may be new: the show, what is picked, selected or pointed at, the mode, the snap, what the
-- server said, or how the panels lie.
export type News = "Show" | "Pick" | "Select" | "Point" | "Mode" | "Snap" | "Said" | "Lay" | "Clock"

local remote = ReplicatedStorage:WaitForChild("FireworksShow", 30) :: RemoteEvent

local Desk = {
	Show = Document.New(""),
	-- Whether the show has arrived.
	Ready = false,
	Names = {} :: { string },
	CanUndo = false,
	CanRedo = false,
	-- The firework that a press puts into the show.
	Work = Catalogue.Entries[1].Id,
	-- One that is only pointed at, for the preview.
	Pointed = nil :: string?,
	Selected = {} :: { [number]: boolean },
	Rack = nil :: number?,
	-- The rack under the pointer or the crosshair.
	Aimed = nil :: number?,
	Mode = "Fly" :: "Fly" | "Walk",
	Snap = true,
	-- Degrees a new cue leans, and leans towards who watches.
	Lean = 0,
	Near = 0,
	Said = "",
	SaidWell = true,
	SaidAt = 0,
	-- A firework on its way from the library to where it is dropped.
	Carried = nil :: string?,
}

local heard: { [string]: { () -> () } } = {}
function Desk.On(news: { News }, hear: () -> ())
	for _, name in news do
		local list = heard[name] or {}
		heard[name] = list
		table.insert(list, hear)
	end
end
local told: { [string]: boolean } = {}
-- Everybody hears of it once in a frame, however often it is told.
function Desk.Tell(news: News)
	told[news] = true
end
function Desk.Step()
	if next(told) == nil then
		return
	end
	local now = told
	told = {}
	local hearers: { [() -> ()]: boolean } = {}
	for name in now do
		for _, hear in heard[name] or {} do
			if not hearers[hear] then
				hearers[hear] = true
				hear()
			end
		end
	end
end

function Desk.Say(text: string, well: boolean?)
	Desk.Said, Desk.SaidWell, Desk.SaidAt = text, well ~= false, os.clock()
	Desk.Tell("Said")
end

-- --- the server ------------------------------------------------------------------

local waiting: { [number]: (answer: Answer) -> () } = {}
local tag = 0
-- Asks for an edit. `done` hears the answer, with the numbers of what was made.
function Desk.Ask(op: Document.Op, done: ((answer: Answer) -> ())?)
	tag += 1
	op.Tag = tag
	waiting[tag] = done
	remote:FireServer(op)
end

remote.OnClientEvent:Connect(function(kind: any, what: any)
	if kind == "Change" then
		local old = Desk.Show
		Desk.Show = Document.Merge(old, what)
		if what.Fresh then
			-- The numbers of its cues mean others than those of the last show.
			Desk.Selected, Desk.Rack = {}, nil
			Desk.Tell("Select")
		end
		Desk.Ready = true
		-- What is gone is not selected any more.
		for id in Desk.Selected do
			if Desk.Show.Cues[id] == nil then
				Desk.Selected = table.clone(Desk.Selected)
				Desk.Selected[id] = nil
				Desk.Tell("Select")
			end
		end
		if Desk.Rack ~= nil and Document.Place(Desk.Show, Desk.Rack :: number) == nil then
			Desk.Rack = nil
			Desk.Tell("Select")
		end
		Desk.Tell("Show")
	elseif kind == "Around" then
		Desk.CanUndo, Desk.CanRedo, Desk.Names = what.CanUndo, what.CanRedo, what.Names
		Desk.Tell("Said")
	elseif kind == "Answer" then
		local answer = what :: Answer
		if answer.Said ~= nil then
			Desk.Say(answer.Said, answer.Ok)
		end
		local done = waiting[answer.Tag or 0]
		if done ~= nil then
			waiting[answer.Tag or 0] = nil
			done(answer)
		end
	end
end)
function Desk.Hello()
	remote:FireServer({ Op = "Hello" })
end

-- --- the clock -------------------------------------------------------------------

-- Where the playhead is held while it is dragged, until the server's clock has come there.
local scrubbed: number? = nil
local since = -1

function Desk.Playing(): boolean
	return scrubbed == nil and workspace:GetAttribute("ShowPlaying") == true
end
function Desk.Time(): number
	local held = scrubbed
	if held ~= nil then
		return held
	end
	local at = tonumber(workspace:GetAttribute("ShowAt")) or 0
	if workspace:GetAttribute("ShowPlaying") == true then
		at += workspace:GetServerTimeNow() - (tonumber(workspace:GetAttribute("ShowSince")) or 0)
	end
	return math.clamp(at, 0, Desk.Show.Seconds)
end
-- From when the show plays now. What was lit before burns on as `Ghosts` drew it.
function Desk.Began(): number
	return tonumber(workspace:GetAttribute("ShowAt")) or 0
end
workspace:GetAttributeChangedSignal("ShowSince"):Connect(function()
	if since >= 0 then
		scrubbed, since = nil, -1
	end
	Desk.Tell("Clock")
end)

function Desk.Play(at: number?)
	remote:FireServer({ Op = "Play", At = at or Desk.Time() })
end
function Desk.Pause(at: number?)
	remote:FireServer({ Op = "Pause", At = at or Desk.Time() })
end
function Desk.Toggle()
	if Desk.Playing() then
		Desk.Pause()
	else
		Desk.Play()
	end
end
local resumes = false
-- Holds the playhead at a second. `Let` lets it go there, and it plays on if it did before.
function Desk.Scrub(at: number)
	if scrubbed == nil then
		resumes = Desk.Playing()
		if resumes then
			Desk.Pause()
		end
	end
	scrubbed, since = math.clamp(at, 0, Desk.Show.Seconds), -1
	Desk.Tell("Clock")
end
function Desk.Let()
	local at = scrubbed
	if at ~= nil then
		since = 0
		-- Played on from its end a show would begin again.
		if resumes and at < Desk.Show.Seconds - 0.05 then
			Desk.Play(at)
		else
			Desk.Pause(at)
		end
	end
end
function Desk.Seek(at: number)
	Desk.Scrub(at)
	Desk.Let()
end

function Desk.Beat(): number
	return 60 / Desk.Show.Bpm
end
-- The half beat nearest to a second.
function Desk.Nearest(at: number): number
	local half = Desk.Beat() / 2
	return Desk.Show.First + math.round((at - Desk.Show.First) / half) * half
end
-- When to light a firework so that it bursts at a second, on a beat if it snaps.
function Desk.Light(work: string, burst: number, loose: boolean?): number
	local entry = Catalogue.Get(work)
	local at = if Desk.Snap and not loose then Desk.Nearest(burst) else burst
	return math.clamp(at - (if entry ~= nil then entry.Lift else 0), 0, Desk.Show.Seconds)
end

-- --- what is chosen --------------------------------------------------------------

function Desk.Pick(work: string)
	if Desk.Work ~= work then
		Desk.Work = work
		Desk.Tell("Pick")
	end
end
function Desk.Point(work: string?)
	if Desk.Pointed ~= work then
		Desk.Pointed = work
		Desk.Tell("Point")
	end
end
function Desk.Aim(place: number?)
	if Desk.Aimed ~= place then
		Desk.Aimed = place
		Desk.Tell("Point")
	end
end
-- Does something to all selected cues, in one step of undo however many messages it takes.
function Desk.Change(op: Document.Op)
	local PIECE = 200
	local ids = Desk.Ids()
	local group = `{op.Op} {os.clock()}`
	for from = 1, #ids, PIECE do
		local piece = table.clone(op)
		piece.Ids, piece.Group = table.move(ids, from, math.min(from + PIECE - 1, #ids), 1, {}), group
		Desk.Ask(piece)
	end
end

-- The rack that was worked on last, which new cues go into when none is selected.
local last: number? = nil
function Desk.Target(): number?
	local cues, places = Desk.Cues(), Desk.Show.Places
	if Desk.Rack ~= nil then
		return Desk.Rack
	elseif #cues > 0 then
		return cues[1].Place
	elseif last ~= nil and Document.Place(Desk.Show, last) ~= nil then
		return last
	end
	return if #places > 0 then places[(#places + 1) // 2].Id else nil
end
-- What the panel on the right shows and its buttons use: the firework of what is selected, or the
-- picked one.
function Desk.Current(): string
	local cues = Desk.Cues()
	return if #cues > 0 then cues[1].Work else Desk.Work
end

-- Makes another firework of what is selected, which bursts when the one before it did.
function Desk.Swap(work: string)
	local group = `Swap {os.clock()}`
	local lift = (Catalogue.Get(work) :: Entry).Lift
	local PIECE = 200
	local byWork: { [string]: { number } } = {}
	for id in Desk.Selected do
		local cue = Desk.Show.Cues[id]
		if cue ~= nil then
			local ids = byWork[cue.Work] or {}
			byWork[cue.Work] = ids
			table.insert(ids, id)
		end
	end
	for old, ids in byWork do
		for from = 1, #ids, PIECE do
			Desk.Ask({ Op = "Set", Group = group, Work = work, By = (Catalogue.Get(old) :: Entry).Lift - lift, Ids = table.move(ids, from, math.min(from + PIECE - 1, #ids), 1, {}) })
		end
	end
end

-- Selects these cues and nothing else, or on top of what is.
function Desk.Select(ids: { number }, more: boolean?)
	local selected = if more then table.clone(Desk.Selected) else {}
	for _, id in ids do
		selected[id] = true
	end
	Desk.Selected, Desk.Rack = selected, nil
	local cue = if ids[1] ~= nil then Desk.Show.Cues[ids[1]] else nil
	last = if cue ~= nil then cue.Place else last
	Desk.Tell("Select")
end
function Desk.Unselect(id: number)
	Desk.Selected = table.clone(Desk.Selected)
	Desk.Selected[id] = nil
	Desk.Tell("Select")
end
function Desk.SelectRack(place: number?)
	if Desk.Rack ~= place or next(Desk.Selected) ~= nil then
		Desk.Rack, Desk.Selected, last = place, {}, place or last
		Desk.Tell("Select")
	end
end
-- The selected cues in the order they are fired.
function Desk.Cues(): { Cue }
	local cues: { Cue } = {}
	for id in Desk.Selected do
		local cue = Desk.Show.Cues[id]
		if cue ~= nil then
			table.insert(cues, cue)
		end
	end
	table.sort(cues, function(a: Cue, b: Cue): boolean
		return if a.Time ~= b.Time then a.Time < b.Time else a.Id < b.Id
	end)
	return cues
end
function Desk.Ids(): { number }
	local ids: { number } = {}
	for id in Desk.Selected do
		table.insert(ids, id)
	end
	return ids
end

-- --- edits that several parts make -------------------------------------------------

-- Puts the picked firework, or `work`, into a rack so that it bursts at `burst`.
-- An edit of the same `group` before it is one step of undo with it.
function Desk.Add(place: number, burst: number, work: string?, loose: boolean?, group: string?)
	local which = work or Desk.Work
	Desk.Ask({ Op = "Add", Group = group, Cues = { { Time = Desk.Light(which, burst, loose), Work = which, Place = place, Lean = Desk.Lean, Near = Desk.Near } } }, function(answer)
		if answer.Ok and answer.Made ~= nil then
			Desk.Select(answer.Made)
		end
	end)
end
function Desk.Remove()
	if Desk.Rack ~= nil then
		Desk.Ask({ Op = "RemovePlace", Id = Desk.Rack })
	elseif next(Desk.Selected) ~= nil then
		Desk.Change({ Op = "Remove" })
	end
end

-- `Time` is when it bursts after the first of them did.
type Copied = { Time: number, Work: string, Up: number, Lean: number, Near: number }
local copied: { Copied } = {}
local function Order(place: number): number
	for index, other in Desk.Show.Places do
		if other.Id == place then
			return index
		end
	end
	return 1
end
function Desk.Copy()
	local cues = Desk.Cues()
	if #cues == 0 then
		return
	end
	copied = {}
	local first = math.huge
	for _, cue in cues do
		first = math.min(first, cue.Time + (Catalogue.Get(cue.Work) :: Entry).Lift)
	end
	for _, cue in cues do
		table.insert(copied, { Time = cue.Time + (Catalogue.Get(cue.Work) :: Entry).Lift - first, Work = cue.Work, Up = Order(cue.Place), Lean = cue.Lean, Near = cue.Near })
	end
	Desk.Say(`{#cues} copied`)
end
function Desk.HasCopy(): boolean
	return #copied > 0
end
-- Puts what was copied down so that the first burst of it is at a second, on a beat if it snaps.
function Desk.Paste(at: number)
	local places = Desk.Show.Places
	if #copied == 0 or #places == 0 then
		return
	end
	local rows: { any } = {}
	local from = if Desk.Snap then Desk.Nearest(at) else at
	for _, cue in copied do
		-- Nothing is lit before the show begins.
		from = math.max(from, (Catalogue.Get(cue.Work) :: Entry).Lift - cue.Time)
	end
	for _, cue in copied do
		local time = from + cue.Time - (Catalogue.Get(cue.Work) :: Entry).Lift
		if time <= Desk.Show.Seconds then
			table.insert(rows, { Time = time, Work = cue.Work, Place = places[math.min(cue.Up, #places)].Id, Lean = cue.Lean, Near = cue.Near })
		end
	end
	if #rows < #copied then
		Desk.Say(`{#copied - #rows} would be after the end and were left out`, false)
	end
	if #rows > 0 then
		Desk.AddAll(rows)
	end
end
-- As many cues as one likes, in pieces that fit into a message.
function Desk.AddAll(rows: { any })
	local PIECE = 40
	if Document.Count(Desk.Show) + #rows > Document.MOST_CUES then
		Desk.Say(`a show holds {Document.MOST_CUES} cues, and {#rows} more are too many`, false)
		return
	end
	local made: { number } = {}
	local group = `{#rows} {os.clock()}`
	for from = 1, #rows, PIECE do
		local last = from + PIECE > #rows
		Desk.Ask({ Op = "Add", Group = group, Cues = table.move(rows, from, math.min(from + PIECE - 1, #rows), 1, {}) }, function(answer)
			for _, id in answer.Made or {} do
				table.insert(made, id)
			end
			if last and #made > 0 then
				Desk.Select(made)
			end
		end)
	end
end
function Desk.Duplicate()
	local cues = Desk.Cues()
	if #cues == 0 then
		return
	end
	local rows: { any } = {}
	for _, cue in cues do
		table.insert(rows, { Time = math.min(cue.Time + Desk.Beat(), Desk.Show.Seconds), Work = cue.Work, Place = cue.Place, Lean = cue.Lean, Near = cue.Near })
	end
	Desk.AddAll(rows)
end
-- How far the selection can go up or down the list of racks, of `up`, with none of it left behind.
function Desk.Reach(up: number): number
	local least, most = #Desk.Show.Places, 1
	for _, cue in Desk.Cues() do
		local at = Order(cue.Place)
		least = math.min(least, at)
		most = math.max(most, at)
	end
	return math.clamp(up, 1 - least, math.max(#Desk.Show.Places - most, 1 - least))
end
-- Moves the selection in time and to racks further down the list. All of it stops where the
-- first of it has to.
function Desk.Nudge(by: number, up: number)
	local cues = Desk.Cues()
	if #cues > 0 then
		local held = math.clamp(by, -cues[1].Time, math.max(Desk.Show.Seconds - cues[#cues].Time, 0))
		local along = Desk.Reach(up)
		if held ~= 0 or along ~= 0 then
			Desk.Change({ Op = "Move", By = held, Up = along })
		end
	end
end
function Desk.Fire(place: number, work: string, lean: number, near: number)
	remote:FireServer({ Op = "Fire", Place = place, Work = work, Lean = lean, Near = near })
end
-- Has the server take a rack out of sight while this client carries it, or none any more.
function Desk.Lift(place: number?)
	remote:FireServer({ Op = "Lift", Place = place })
end
function Desk.Lamps()
	remote:FireServer({ Op = "Lights" })
end
function Desk.Clear()
	remote:FireServer({ Op = "Clear" })
end
-- A rack of a kind at a place on the ground, named after how many there are.
function Desk.AddRack(kind: string, at: Vector3, turn: number, done: ((id: number) -> ())?, group: string?)
	local taken: { [string]: boolean } = {}
	for _, place in Desk.Show.Places do
		taken[place.Name] = true
	end
	local count = 1
	while taken[`P{count}`] do
		count += 1
	end
	Desk.Ask({ Op = "AddPlace", Group = group, Name = `P{count}`, X = at.X, Z = at.Z, Turn = turn, Rack = kind }, function(answer)
		local made = answer.Made
		if answer.Ok and made ~= nil then
			Desk.SelectRack(made[1])
			if done ~= nil then
				done(made[1])
			end
		end
	end)
end

-- --- the datasheet -----------------------------------------------------------------

-- What one piece costs in this show, a firework or a rack.
function Desk.Cost(id: string): number
	local own = Desk.Show.Costs[id]
	if own ~= nil then
		return own
	end
	local entry, rack = Catalogue.Get(id), Racks.Get(id)
	return if entry ~= nil then entry.Cost elseif rack ~= nil then rack.Cost else 0
end
export type Sums = { Used: { [string]: number }, Fireworks: number, Racks: number, Cues: number }
-- How many of each piece the show takes and what they come to.
function Desk.Sums(): Sums
	local sums: Sums = { Used = {}, Fireworks = 0, Racks = 0, Cues = 0 }
	for _, cue in Desk.Show.Cues do
		sums.Used[cue.Work] = (sums.Used[cue.Work] or 0) + 1
		sums.Fireworks += Desk.Cost(cue.Work)
		sums.Cues += 1
	end
	for _, place in Desk.Show.Places do
		sums.Used[place.Rack] = (sums.Used[place.Rack] or 0) + 1
		sums.Racks += Desk.Cost(place.Rack)
	end
	return sums
end

Desk.Catalogue, Desk.Racks, Desk.Document, Desk.Shows, Desk.Tracks = Catalogue, Racks, Document, Shows, Tracks

return Desk
