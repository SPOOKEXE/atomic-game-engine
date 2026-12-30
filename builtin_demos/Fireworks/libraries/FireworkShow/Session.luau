--!strict
-- The one show everybody on a server works on: what it is now, what it was before each edit, and
-- the store it is saved in.

local DataStoreService = game:GetService("DataStoreService")

local Document = require(script.Parent.Document)
local Shows = require(script.Parent.Shows)
local Starter = require(script.Parent.Starter)
type Show = Document.Show
type Op = Document.Op

-- How many edits can be taken back. A step holds only what differs from the next.
local STEPS = 200
local SHELF, LISTED = "fireworks/show/", "fireworks/shows"
-- A store takes values of 64 KiB.
local LARGEST = 60000
-- The group of a step that puts another show in the place of this one.
local OTHER = "another show"

export type Session = {
	Show: Show,
	Do: (op: Op) -> (boolean, string?, { number }),
	-- Which saved shows there are.
	Names: () -> { string },
	CanUndo: () -> boolean,
	CanRedo: () -> boolean,
}

local Session = {}

function Session.New(stock: Document.Stock, look: (id: string) -> any, first: Show, changed: (old: Show, new: Show, other: boolean) -> ()): Session
	-- A step knows which show it is one of, as opening another one can be taken back too.
	type Step = { Show: Show, Line: number }
	local undo: { Step }, redo: { Step } = {}, {}
	local line, lines = 1, 1
	-- Under which name each of these was saved or opened. Another show of that name is not written over.
	local kept: { [number]: string } = {}
	local names: { string } = {}
	-- Text that arrives in pieces.
	local pieces: { string } = {}
	local self = {} :: Session
	self.Show = first

	local function Become(show: Show, where: number)
		local old, other = self.Show, line ~= where
		self.Show, line = show, where
		changed(old, show, other)
	end
	-- A large edit comes in several messages with one name for all of them, and is one step.
	local grouped: any = nil
	local function Step(show: Show, group: any)
		if group == nil or group ~= grouped then
			table.insert(undo, { Show = self.Show, Line = line })
			if #undo > STEPS then
				table.remove(undo, 1)
			end
		end
		grouped = group
		table.clear(redo)
		Become(show, if group == OTHER then lines else line)
	end
	-- Puts another show in the place of this one. `name` is what it is saved as, if it is.
	local function Open(show: Show, name: string?)
		lines += 1
		if name ~= nil then
			kept[lines] = name
		end
		Step(show, OTHER)
		grouped = nil
	end

	local function Save(): (boolean, string?)
		local show = self.Show
		if show.Name ~= kept[line] and table.find(names, show.Name) ~= nil then
			local count = 2
			while table.find(names, `{string.sub(show.Name, 1, 36)} {count}`) ~= nil do
				count += 1
			end
			show = Document.Apply(show, stock, { Op = "Head", Name = `{string.sub(show.Name, 1, 36)} {count}` }) :: Show
		end
		local text = Document.ToText(show)
		if #text > LARGEST then
			return false, "the show is too large for the store: copy its text"
		end
		local _, status = DataStoreService:SetAsync(SHELF .. show.Name, text)
		if status ~= "Ok" then
			return false, `the store said {status}`
		end
		if table.find(names, show.Name) == nil then
			table.insert(names, show.Name)
			table.sort(names)
			DataStoreService:SetAsync(LISTED, table.concat(names, "\n"))
		end
		kept[line] = show.Name
		if show ~= self.Show then
			Step(show, nil)
			return true, `that name was taken: saved as {show.Name}`
		end
		return true, `saved {show.Name} on this server`
	end

	function self.Do(op: Op): (boolean, string?, { number })
		local kind = op.Op
		if kind == "Undo" or kind == "Redo" then
			local from, to = if kind == "Undo" then undo else redo, if kind == "Undo" then redo else undo
			local step = table.remove(from)
			if step == nil then
				return false, if kind == "Undo" then "nothing to undo" else "nothing to redo", {}
			end
			table.insert(to, { Show = self.Show, Line = line })
			grouped = nil
			Become(step.Show, step.Line)
			return true, nil, {}
		elseif kind == "New" then
			Open(Starter.Empty(stock))
			return true, "a new show", {}
		elseif kind == "Demo" then
			local entry = Shows.Get(op.Name)
			if entry == nil then
				return false, `there is no show {op.Name}`, {}
			end
			Open(entry.Make(stock, look))
			return true, `opened {entry.Name}`, {}
		elseif kind == "Save" then
			local ok, why = Save()
			return ok, why, {}
		elseif kind == "Load" then
			local text = DataStoreService:GetAsync(SHELF .. tostring(op.Name))
			if type(text) ~= "string" then
				return false, `there is no show {op.Name}`, {}
			end
			local show, why = Document.FromText(text, stock)
			if show == nil then
				return false, why, {}
			end
			Open(show, show.Name)
			return true, `opened {show.Name}`, {}
		elseif kind == "Text" then
			-- The text of a whole show, `Part` of `Of`.
			local part, of = tonumber(op.Part) or 0, tonumber(op.Of) or 0
			if type(op.Text) ~= "string" or part < 1 or part > of or of > 64 then
				return false, "that text is broken", {}
			end
			if part == 1 then
				table.clear(pieces)
			end
			if #pieces ~= part - 1 then
				return false, "a piece of the text is missing", {}
			end
			table.insert(pieces, op.Text)
			if part < of then
				return true, nil, {}
			end
			local show, why = Document.FromText(table.concat(pieces), stock)
			table.clear(pieces)
			if show == nil then
				return false, why, {}
			end
			Open(show)
			return true, `read {show.Name}`, {}
		end
		local show, why, made = Document.Apply(self.Show, stock, op)
		if show == nil then
			return false, why, made
		end
		Step(show, op.Group)
		return true, why, made
	end

	function self.Names()
		return names
	end
	function self.CanUndo()
		return #undo > 0
	end
	function self.CanRedo()
		return #redo > 0
	end

	-- What earlier sessions saved, when the server keeps its store on a disk.
	task.spawn(function()
		local listed = DataStoreService:GetAsync(LISTED)
		if type(listed) == "string" then
			for _, name in string.split(listed, "\n") do
				if name ~= "" and table.find(names, name) == nil then
					table.insert(names, name)
				end
			end
			changed(self.Show, self.Show, false)
		end
	end)
	return self
end

return Session
