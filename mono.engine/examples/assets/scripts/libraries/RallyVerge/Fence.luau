--!strict
-- Wire fences: posts a few metres apart, old and out of line, with lengths that have fallen. A post that the car runs
-- down takes its wires along, and they are up again when it is put back.

local Pen = require(script.Parent.Pen)
local Shapes = require(script.Parent.Shapes)
local Skin = require(script.Parent.Skin)

local Fence = {}
Fence.__index = Fence

local HIGH = { 0.28, 0.5, 0.72, 0.94, 1.1 }
-- Thicker than wire is, or at ten metres it is finer than a pixel and only its posts are seen. Beyond that `Skin` lets it fade.
local THICK = 0.0062
-- The wires of so many spans share a mesh. One for a whole fence would be a box over the road, which every ray there has
-- to search.
local SPANS_A_MESH = 8
-- Metres of wire in one shape of it, which is stretched from post to post.
local LONG = 3
local CELL = 8
-- Metres from the car's middle at which posts are looked at.
local NEAR = 6

export type Put = (name: string, shape: Shapes.Shape, at: CFrame, scale: number, stretch: Vector3?) -> MeshPart

type Group = { Part: MeshPart, Spans: { Span }, Open: boolean }
type Span = { From: Post, To: Post, Slack: boolean, Group: Group?, Part: MeshPart? }
export type Post = {
	Foot: Vector3,
	Part: MeshPart?, -- without one it lay down years ago
	Home: CFrame,
	Spans: { Span },
	Down: boolean,
}

type Wires = { Whole: Shapes.Shape, Slack: Shapes.Shape, Hung: Shapes.Shape, Down: Shapes.Shape }

export type Fence = typeof(setmetatable(
	{} :: {
		Put: Put,
		Store: Instance,
		Random: Random,
		Wires: Wires,
		Cells: { [number]: { Post } },
		Down: { Post },
		Row: { Span }, -- whole spans that wait for a mesh
	},
	Fence
))

local function Sheet(): Shapes.Sheet
	local s = Shapes.New()
	s.Colour, s.Made, s.Rough = Pen.Colour(120, 124, 126), Skin.WIRE, 0.35
	return s
end

local function Line(s: Shapes.Sheet, places: { Vector3 })
	for index = 2, #places do
		Shapes.Rod(s, places[index - 1], places[index], THICK, THICK, 3, nil, true)
	end
end

-- Every state of a span, from a post at zero to one at `LONG` along X.
local function Draw(store: Instance, random: Random): Wires
	local whole, slack, hung, down = Sheet(), Sheet(), Sheet(), Sheet()
	local function Off(size: number): number
		return (random:NextNumber() - 0.5) * 2 * size
	end
	for index, high in HIGH do
		Line(whole, { Vector3.new(0, high, 0), Vector3.new(LONG / 2, high - 0.04, 0), Vector3.new(LONG, high, 0) })
		local sag = 0.1 + 0.3 * random:NextNumber()
		if index ~= 4 then
			Line(slack, {
				Vector3.new(0, high, 0), Vector3.new(LONG * 0.25, high - sag * 0.75, Off(0.03)), Vector3.new(LONG * 0.5, high - sag, Off(0.05)),
				Vector3.new(LONG * 0.75, high - sag * 0.75, Off(0.03)), Vector3.new(LONG, high, 0),
			})
		end
		-- From the post that still stands down to the ground, then on over it.
		local lands = 0.7 + 1.1 * random:NextNumber()
		local fall = { Vector3.new(0, high, 0) }
		for step = 1, 4 do
			local t = step / 4
			table.insert(fall, Vector3.new(lands * t, math.max(high * (1 - t) ^ 1.7, 0.04), Off(0.05) * t))
		end
		for step = 1, 3 do
			table.insert(fall, Vector3.new(lands + (LONG * 0.95 - lands) * step / 3, 0.04 + 0.12 * random:NextNumber(), Off(0.35)))
		end
		Line(hung, fall)
		local lie = {}
		for step = 0, 6 do
			table.insert(lie, Vector3.new(LONG * step / 6, 0.04 + 0.16 * random:NextNumber(), Off(0.4)))
		end
		Line(down, lie)
	end
	-- The end of the one that broke.
	Line(slack, { Vector3.new(0, 0.94, 0), Vector3.new(0.12, 0.6, 0.05), Vector3.new(0.3, 0.2, 0.1), Vector3.new(0.55, 0.12, 0.02) })
	return {
		Whole = Shapes.Finish(whole, "WireWhole", store, false),
		Slack = Shapes.Finish(slack, "WireSlack", store, false),
		Hung = Shapes.Finish(hung, "WireHung", store, false),
		Down = Shapes.Finish(down, "WireDown", store, false),
	}
end

function Fence.new(store: Instance, put: Put): Fence
	local random = Random.new(9041)
	return setmetatable({
		Put = put, Store = store, Random = random, Wires = Draw(store, random), Cells = {}, Down = {}, Row = {},
	}, Fence)
end

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

-- Draws one span by itself, as its two posts are now.
local function Hang(self: Fence, span: Span)
	if span.Part then
		span.Part:Destroy()
	end
	local from, to = span.From, span.To
	local wires, shape = self.Wires, nil :: Shapes.Shape?
	if from.Down and to.Down then
		shape = wires.Down
	elseif from.Down or to.Down then
		shape = wires.Hung
	else
		shape = if span.Slack then wires.Slack else wires.Whole
	end
	-- Hung wires begin at the post that stands.
	local a, b = if from.Down then to.Foot else from.Foot, if from.Down then from.Foot else to.Foot
	local way = b - a
	local along = way.Unit
	local back = along:Cross(Vector3.yAxis).Unit
	span.Part = self.Put("Wires", shape :: Shapes.Shape, CFrame.fromMatrix(a, along, back:Cross(along), back), 1, Vector3.new(way.Magnitude / LONG, 1, 1))
end

-- Whole spans of a row go into one mesh.
local function Bundle(self: Fence)
	local row = self.Row
	if #row == 0 then
		return
	end
	local s, start = Sheet(), row[1].From.Foot
	for _, span in row do
		for _, high in HIGH do
			local from, to = span.From.Foot - start + Vector3.yAxis * high, span.To.Foot - start + Vector3.yAxis * high
			Line(s, { from, (from + to) * 0.5 - Vector3.yAxis * (0.015 + 0.13 * self.Random:NextNumber() ^ 2), to })
		end
	end
	local group: Group = { Part = self.Put("Wires", Shapes.Finish(s, "Wires", self.Store, false), CFrame.new(start), 1), Spans = row, Open = false }
	for _, span in row do
		span.Group = group
	end
	self.Row = {}
end

-- Hangs wires between two posts.
function Fence.Join(self: Fence, before: Post, post: Post, slack: boolean?)
	local span: Span = { From = before, To = post, Slack = slack == true, Group = nil, Part = nil }
	table.insert(before.Spans, span)
	table.insert(post.Spans, span)
	if slack or before.Down or post.Down then
		Bundle(self)
		Hang(self, span)
	else
		table.insert(self.Row, span)
		if #self.Row == SPANS_A_MESH then
			Bundle(self)
		end
	end
end

-- Adds a post. Give the one before it in the same row to hang wires between them.
function Fence.Post(self: Fence, foot: Vector3, part: MeshPart?, before: Post?, slack: boolean): Post
	local post: Post = { Foot = foot, Part = part, Home = if part then part.CFrame else CFrame.identity, Spans = {}, Down = part == nil }
	if part then
		local cell = CellOf(foot.X, foot.Z)
		local held = self.Cells[cell] or {}
		self.Cells[cell] = held
		table.insert(held, post)
	end
	if before == nil then
		Bundle(self)
		return post
	end
	self:Join(before, post, slack)
	return post
end

-- After the last post.
function Fence.Close(self: Fence)
	Bundle(self)
end

local function Changed(self: Fence, post: Post)
	for _, span in post.Spans do
		local group = span.Group
		if group == nil then
			Hang(self, span)
			continue
		end
		local down = false
		for _, one in group.Spans do
			down = down or one.From.Down or one.To.Down
		end
		if down then
			if not group.Open then
				group.Part.Transparency = 1
			end
			for _, one in group.Spans do
				if one == span or not group.Open then
					Hang(self, one)
				end
			end
		elseif group.Open then
			for _, one in group.Spans do
				if one.Part then
					one.Part:Destroy()
					one.Part = nil
				end
			end
			group.Part.Transparency = 0
		end
		group.Open = down
	end
end

-- One tick: wires follow posts that were run down or put up again since the last.
function Fence.Step(self: Fence, at: Vector3)
	local lying = self.Down
	for index = #lying, 1, -1 do
		local post = lying[index]
		if (post.Part :: MeshPart).CFrame == post.Home then
			post.Down = false
			lying[index] = lying[#lying]
			table.remove(lying)
			Changed(self, post)
		end
	end
	for across = -1, 1 do
		for along = -1, 1 do
			for _, post in self.Cells[CellOf(at.X + across * CELL, at.Z + along * CELL)] or {} do
				if not post.Down and (post.Foot - at).Magnitude < NEAR and (post.Part :: MeshPart).CFrame ~= post.Home then
					post.Down = true
					table.insert(lying, post)
					Changed(self, post)
				end
			end
		end
	end
end

return Fence
