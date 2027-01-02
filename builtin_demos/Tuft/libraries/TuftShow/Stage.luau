--!strict
-- Which sets stand in the world: the one on the screen, and the one the film goes to next.
--
-- A set that stands in the world costs time in every frame though nobody sees it, and to carry a whole
-- one in or out at once stops the picture for a tenth of a second. So the next set comes in and the last
-- one goes out piece by piece, while the shot between them plays. A set that has stood in the world for a
-- moment is ready: its meshes and plants are on the graphics card before the cut.
--
-- What is everywhere at once, such as an ocean, comes and goes on the cut itself.
--
-- So does what a set moves into place when a shot begins, such as a flock that starts its round again. The engine
-- draws a part between where it was and where it is, so a part that jumps is seen on the way for one picture; only
-- one that comes into the world is there at once. A set marks such a part, or a folder of them, with the attribute
-- `OnCut`. It comes in with its set, so that its mesh is loaded, goes out again, and is back on the cut.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Pace = require(script.Parent.Pace)

local Stage = {}

-- A piece goes in and out as a whole, back to the place it was made in.
type Piece = { Thing: Instance, Home: Instance, Size: number, Everywhere: boolean, OnCut: boolean }
type Set = { Pieces: { Piece }, Inside: { [Piece]: boolean } }

-- Pieces with more things in them than this are carried child by child, when nothing hangs on them.
local LARGEST = 32
-- By this part of a shot the next set is in and the last one out, so its first pictures have time to load.
local READY_BY = 0.6
-- For how many ticks the next set must have stood in the world, whole, before the film goes there. Half way through
-- them its pieces for the cut go out.
Stage.Warm = 20

local MARK = "OnCut"

local function holdsMarked(things: { Instance }): boolean
	for _, thing in things do
		if thing:GetAttribute(MARK) == true then
			return true
		end
	end
	return false
end

local function gather(home: Instance, pieces: { Piece })
	for _, thing in home:GetChildren() do
		local under = thing:GetDescendants()
		local size = 1 + #under
		local marked = thing:GetAttribute(MARK) == true
		if not marked and (thing.ClassName == "Folder" or thing.ClassName == "Model") and (size > LARGEST or holdsMarked(under)) then
			gather(thing, pieces)
		else
			local everywhere = thing:IsA("WaterBody") and (thing :: any).Shape == Enum.WaterShape.Ocean
			table.insert(pieces, { Thing = thing, Home = home, Size = size, Everywhere = everywhere, OnCut = marked })
			-- To look at a thing and carry it costs about as much as some points of a mesh.
			Pace.Work(size * 8)
		end
	end
end

export type Stage = {
	-- Where a set is made that must not be seen yet: its folder goes here, and `Add` takes it on.
	Wings: Instance,
	-- Takes over what is under `folder`, which is in the world or in the wings.
	Add: (name: string, folder: Instance) -> (),
	-- On a cut: `now` is on the screen, all of it, and `after` comes next, `seconds` from here.
	Cut: (now: string, after: string?, seconds: number) -> (),
	-- When it turns out only later what comes after `now`.
	Next: (now: string, after: string?, seconds: number) -> (),
	-- On every other tick, `delta` seconds after the last one, or one sixtieth.
	Step: (delta: number?) -> (),
	-- For how many ticks the set that comes next has stood there whole.
	Stood: () -> number,
	-- How many things of a set are in the world, and how many it has.
	Count: (name: string) -> (number, number),
}

function Stage.new(): Stage
	local store: Instance = Instance.new("Folder")
	store.Name = "TuftSets"
	store.Parent = ReplicatedStorage

	local sets: { [string]: Set } = {}
	local queue: { { Set: Set, Piece: Piece, Inside: boolean } } = {}
	-- `share` is how many things a second go in or out.
	local at, share, due, stood = 1, 0, 0, 0
	-- The set that comes next, when it is another one.
	local coming: Set? = nil

	local function carry(set: Set, piece: Piece, inside: boolean)
		if set.Inside[piece] ~= inside then
			set.Inside[piece] = inside
			piece.Thing.Parent = if inside then piece.Home else store
		end
	end

	local function plan(now: string, after: string?, seconds: number)
		queue = {}
		at, due, stood = 1, 0, 0
		local size = 0
		local function wish(name: string, inside: boolean)
			local set = sets[name]
			for _, piece in set.Pieces do
				if not piece.Everywhere and set.Inside[piece] ~= inside then
					table.insert(queue, { Set = set, Piece = piece, Inside = inside })
					size += piece.Size
				end
			end
		end
		coming = nil
		if after ~= nil and after ~= now then
			coming = sets[after]
			wish(after, true)
		end
		for name in sets do
			if name ~= now and name ~= after then
				wish(name, false)
			end
		end
		share = size / math.max(seconds * READY_BY, 1 / 60)
	end

	local stage = {}
	stage.Wings = store

	function stage.Add(name: string, folder: Instance)
		local set: Set = { Pieces = {}, Inside = {} }
		local inside = folder:IsDescendantOf(workspace)
		gather(folder, set.Pieces)
		for _, piece in set.Pieces do
			set.Inside[piece] = inside
			if not inside then
				piece.Thing.Parent = store
				Pace.Work(piece.Size * 8)
			end
		end
		-- What is left of it are the empty homes of the pieces.
		if not inside then
			folder.Parent = workspace
		end
		sets[name] = set
	end

	function stage.Cut(now: string, after: string?, seconds: number)
		-- All there already when the shot before was long enough.
		for _, piece in sets[now].Pieces do
			carry(sets[now], piece, true)
		end
		for name, set in sets do
			if name ~= now then
				for _, piece in set.Pieces do
					if piece.Everywhere then
						carry(set, piece, false)
					end
				end
			end
		end
		plan(now, after, seconds)
	end

	function stage.Next(now: string, after: string?, seconds: number)
		plan(now, after, seconds)
	end

	function stage.Step(delta: number?)
		if queue[at] == nil then
			stood += 1
			local set = coming
			if set ~= nil and stood == Stage.Warm // 2 then
				for _, piece in set.Pieces do
					if piece.OnCut then
						carry(set, piece, false)
					end
				end
			end
			return
		end
		due += share * (delta or 1 / 60)
		while due > 0 and queue[at] ~= nil do
			local move = queue[at]
			carry(move.Set, move.Piece, move.Inside)
			due -= move.Piece.Size
			at += 1
		end
	end

	function stage.Stood(): number
		return stood
	end

	function stage.Count(name: string): (number, number)
		local set = sets[name]
		local inside = 0
		for _, piece in set.Pieces do
			if set.Inside[piece] then
				inside += 1
			end
		end
		return inside, #set.Pieces
	end

	return stage
end

return Stage
