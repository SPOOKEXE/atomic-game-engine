--!strict
-- Wire fences: posts a few metres apart, old and out of line, with lengths that have fallen. A post that the car runs
-- down takes its wires along. A car that is fast enough tears the wires between two posts: their ends swing with it, the
-- posts lean after them and the wires beyond sag. All of it is up again when the car is put back.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Breaks = require(script.Parent.Breaks)
local Chips = require(script.Parent.Chips)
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
-- Wires stop a car by circles this far apart, metres. The round corner of the car sinks some 6 cm between two of them.
local EVERY, WIRE_THICK = 0.5, 0.04
-- Metres a second into the wires that tear them, and what they take of it.
local TEARS, COSTS = 6, 1
-- Seconds until torn wires and leaning posts are at rest.
local SWINGS = 1.1
-- How far a post leans at most, as metres aside for each metre of height, and what the leaning shapes are drawn with.
local LEANS = 0.3
-- Half of the car, and some.
local CAR = 1
-- Seconds for which wires stay in the way of a fast car after their post fell: it meets the post a tick ahead of them, and is
-- to tear them too.
local FRESH = 0.2

export type Put = (name: string, shape: Shapes.Shape, at: CFrame, scale: number, stretch: Vector3?) -> MeshPart

export type Stop = (at: Vector3, radius: number, thing: Breaks.Thing) -> ()

type Group = { Part: MeshPart, Spans: { Span }, Open: boolean }
-- The wires that a torn span leaves on one of its posts: `Along` to the other post and `Lies` where they come to rest, both
-- from the foot, and how far they swing at first, 1 being to where they rest.
type Rest = { Part: MeshPart, Post: Post, Along: Vector3, Lies: Vector3 }
type Torn = { Since: number, Share: number, Way: Vector3, Rests: { Rest } }
type Span = {
	From: Post,
	To: Post,
	Slack: boolean,
	Group: Group?,
	Part: MeshPart?,
	Thing: Breaks.Thing?, -- what lay on the ground from the start has none
	Torn: Torn?,
}
export type Post = {
	Foot: Vector3,
	Part: MeshPart?, -- without one it lay down years ago
	Home: CFrame,
	Stands: CFrame, -- as this module left it: anywhere else it was run down
	Spans: { Span },
	Down: boolean,
	Fresh: number, -- seconds, as `FRESH`
	Lean: Vector3, -- metres aside for each metre of height
}

type Wires = {
	Whole: Shapes.Shape,
	Slack: Shapes.Shape,
	Hung: Shapes.Shape,
	Down: Shapes.Shape,
	Leant: { Shapes.Shape }, -- slack ones whose first post leans by `LEANS` to +Z, and to -Z
}

export type Fence = typeof(setmetatable(
	{} :: {
		Put: Put,
		Stop: Stop,
		Store: Instance,
		Random: Random,
		Wires: Wires,
		Cells: { [number]: { Post } },
		Down: { Post },
		Row: { Span }, -- whole spans that wait for a mesh
		Swinging: { Span },
		Last: Vector3, -- the car a tick ago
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
	local leant = { Sheet(), Sheet() }
	local function Off(size: number): number
		return (random:NextNumber() - 0.5) * 2 * size
	end
	for index, high in HIGH do
		Line(whole, { Vector3.new(0, high, 0), Vector3.new(LONG / 2, high - 0.04, 0), Vector3.new(LONG, high, 0) })
		local sag = 0.1 + 0.3 * random:NextNumber()
		if index ~= 4 then
			local wire = {
				Vector3.new(0, high, 0), Vector3.new(LONG * 0.25, high - sag * 0.75, Off(0.03)), Vector3.new(LONG * 0.5, high - sag, Off(0.05)),
				Vector3.new(LONG * 0.75, high - sag * 0.75, Off(0.03)), Vector3.new(LONG, high, 0),
			}
			Line(slack, wire)
			for side, sheet in leant do
				local lent = {}
				for step, at in wire do
					lent[step] = at + Vector3.zAxis * (if side == 1 then LEANS else -LEANS) * high * (1 - at.X / LONG)
				end
				Line(sheet, lent)
			end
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
		Leant = { Shapes.Finish(leant[1], "WireLeant1", store, false), Shapes.Finish(leant[2], "WireLeant2", store, false) },
	}
end

function Fence.new(store: Instance, put: Put, stop: Stop): Fence
	local random = Random.new(9041)
	return setmetatable({
		Put = put, Stop = stop, Store = store, Random = random, Wires = Draw(store, random), Cells = {}, Down = {}, Row = {}, Swinging = {}, Last = Vector3.zero,
	}, Fence)
end

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

-- Where a span of `LONG` metres along X goes that begins at `at` and is as long as `way`.
local function Along(at: Vector3, way: Vector3): CFrame
	local along = way.Unit
	local back = along:Cross(Vector3.yAxis).Unit
	return CFrame.fromMatrix(at, along, back:Cross(along), back)
end

-- Lays a part that has the shape already.
local function Lay(part: MeshPart, shape: Shapes.Shape, at: CFrame, stretch: Vector3)
	part.Size = shape.Size * stretch
	part.CFrame = at * CFrame.new(shape.Middle * stretch)
end

-- The wires between a post that leans and one that does not, and which way round they are drawn.
local function Leant(self: Fence, span: Span): (Shapes.Shape, CFrame, Vector3)
	local from, to = span.From, span.To
	if to.Lean.Magnitude > from.Lean.Magnitude then
		from, to = to, from
	end
	local way = to.Foot - from.Foot
	local at = Along(from.Foot, way)
	local aside = from.Lean:Dot(at.LookVector) * -1
	return self.Wires.Leant[if aside > 0 then 1 else 2], at, Vector3.new(way.Magnitude / LONG, 1, math.max(math.abs(aside) / LEANS, 0.05))
end

-- Torn wires as they are now: they swing from the line of the fence past where they come to rest, and back.
local function Swing(self: Fence, torn: Torn)
	local since = torn.Since
	local share = 1 - math.exp(-16 * since) + 0.22 * math.exp(-3.5 * since) * math.sin(math.min(since / 0.45, 1) * math.pi)
	for _, rest in torn.Rests do
		local way = rest.Along:Lerp(rest.Lies, share)
		way = way.Unit * rest.Lies.Magnitude
		Lay(rest.Part, self.Wires.Hung, Along(rest.Post.Foot + rest.Post.Lean * 0.6, way), Vector3.new(way.Magnitude / LONG, 1, 1))
	end
end

local function Rests(self: Fence, span: Span, torn: Torn)
	local whole = span.To.Foot - span.From.Foot
	for side, post in { span.From, span.To } do
		if post.Down then
			continue
		end
		local along = if side == 1 then whole else -whole
		local share = if side == 1 then torn.Share else 1 - torn.Share
		-- They end where they were torn, and swing so far that the car can pass.
		local long = math.max(share * whole.Magnitude + 0.25, 1.1)
		local line = (along * Vector3.new(1, 0, 1)).Unit
		local aside = torn.Way - line * torn.Way:Dot(line)
		aside = if aside.Magnitude > 0.05 then aside.Unit else line:Cross(Vector3.yAxis)
		local free = math.clamp((share * whole.Magnitude - CAR) / long, 0.1, 0.64)
		local lies = (line * free + aside * math.sqrt(1 - free * free)) * long
		local low = Path.Height(post.Foot.X + lies.X, post.Foot.Z + lies.Z) - post.Foot.Y
		table.insert(torn.Rests, {
			Part = self.Put("Wires", self.Wires.Hung, CFrame.identity, 1), Post = post,
			Along = along.Unit * long, Lies = Vector3.new(lies.X, low, lies.Z),
		})
	end
	Swing(self, torn)
end

local function Take(span: Span)
	if span.Part then
		span.Part:Destroy()
		span.Part = nil
	end
	if span.Torn then
		for _, rest in span.Torn.Rests do
			rest.Part:Destroy()
		end
		table.clear(span.Torn.Rests)
	end
end

-- Draws one span by itself, as it and its two posts are now.
local function Hang(self: Fence, span: Span)
	Take(span)
	local from, to = span.From, span.To
	local wires, shape = self.Wires, nil :: Shapes.Shape?
	if from.Down and to.Down then
		shape = wires.Down
	elseif span.Torn then
		Rests(self, span, span.Torn)
		return
	elseif from.Down or to.Down then
		shape = wires.Hung
	elseif from.Lean ~= Vector3.zero or to.Lean ~= Vector3.zero then
		local leant, at, stretch = Leant(self, span)
		span.Part = self.Put("Wires", leant, at, 1, stretch)
		return
	else
		shape = if span.Slack then wires.Slack else wires.Whole
	end
	-- Hung wires begin at the post that stands.
	local a, b = if from.Down then to.Foot else from.Foot, if from.Down then from.Foot else to.Foot
	span.Part = self.Put("Wires", shape :: Shapes.Shape, Along(a, b - a), 1, Vector3.new((b - a).Magnitude / LONG, 1, 1))
end

local function Whole(span: Span): boolean
	return span.Torn == nil and not span.From.Down and not span.To.Down and span.From.Lean == Vector3.zero and span.To.Lean == Vector3.zero
end

-- After a span or one of its posts has changed: draws it anew, by itself or with the others of its mesh.
local function Refresh(self: Fence, span: Span)
	local thing = span.Thing
	if thing then
		local lies = (span.From.Down and span.From.Fresh <= 0) or (span.To.Down and span.To.Fresh <= 0)
		thing.Down = span.Torn ~= nil or lies
	end
	local group = span.Group
	if group == nil then
		Hang(self, span)
		return
	end
	local open = false
	for _, one in group.Spans do
		open = open or not Whole(one)
	end
	if open then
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
			Take(one)
		end
		group.Part.Transparency = 0
	end
	group.Open = open
end

-- The car went through between two posts.
local function Tear(self: Fence, span: Span, hit: Breaks.Hit)
	local way = span.To.Foot - span.From.Foot
	local share = (hit.At - span.From.Foot):Dot(way) / way:Dot(way)
	span.Torn = { Since = 0, Share = math.clamp(share, 0.05, 0.95), Way = hit.Way, Rests = {} }
	table.insert(self.Swinging, span)
	Chips.Drops(span.From.Foot, span.To.Foot, hit.Way, hit.Speed)
	Refresh(self, span)
end

-- How a post leans after the wires that were torn off it, which rocks it first. `near` is 0 for a tear beside it and 1 for
-- one at the other post.
local function Rock(post: Post, torn: Torn, line: Vector3, near: number)
	local aside = torn.Way - line * torn.Way:Dot(line)
	if post.Down or post.Part == nil or aside.Magnitude < 0.05 then
		return
	end
	-- The nearer it was torn, the more of it the post has taken.
	local pull = LEANS * (0.35 + 0.5 * math.exp(-(near * 3) ^ 2) + 0.15 * math.sin(post.Foot.X * 7))
	if post.Part.Name == "GatePost" then
		pull *= 0.35
	end
	local share = 1 - math.exp(-5 * torn.Since) * math.cos(13 * torn.Since)
	local lean = aside.Unit * pull * share
	-- Between two torn spans it goes with the one that pulls harder.
	for _, other in post.Spans do
		if other.Torn and other.Torn ~= torn and other.Torn.Since <= torn.Since and post.Lean.Magnitude > lean.Magnitude then
			return
		end
	end
	post.Lean = lean
	post.Stands = CFrame.new(post.Foot) * CFrame.fromAxisAngle(Vector3.yAxis:Cross(lean).Unit, math.atan(lean.Magnitude)) * CFrame.new(-post.Foot) * post.Home
	post.Part.CFrame = post.Stands
	post.Stands = post.Part.CFrame
end

local function Straighten(post: Post)
	if post.Part and not post.Down then
		post.Part.CFrame = post.Home
	end
	post.Lean, post.Stands = Vector3.zero, post.Home
end

-- Wires and posts as they were before the car came.
local function Mend(self: Fence, span: Span)
	Take(span)
	span.Torn = nil
	local at = table.find(self.Swinging, span)
	if at then
		table.remove(self.Swinging, at)
	end
	for _, post in { span.From, span.To } do
		local torn = false
		for _, other in post.Spans do
			torn = torn or other.Torn ~= nil
		end
		if not torn then
			Straighten(post)
			for _, other in post.Spans do
				if other ~= span then
					Refresh(self, other)
				end
			end
		end
	end
	Refresh(self, span)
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
	local span: Span = { From = before, To = post, Slack = slack == true, Group = nil, Part = nil, Thing = nil, Torn = nil }
	table.insert(before.Spans, span)
	table.insert(post.Spans, span)
	if not before.Down and not post.Down then
		local thing: Breaks.Thing = {
			Breaks = TEARS, Costs = COSTS, Sound = "Wire", Size = 0.35, Down = false,
			Break = function(hit)
				Tear(self, span, hit)
			end,
			Mend = function()
				Mend(self, span)
			end,
		}
		span.Thing = thing
		local way = post.Foot - before.Foot
		local count = math.max(math.round(way.Magnitude / EVERY), 2)
		for step = 0.5, count - 0.5 do
			self.Stop(before.Foot + way * step / count, WIRE_THICK, thing)
		end
	end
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
	local home = if part then part.CFrame else CFrame.identity
	local post: Post = { Foot = foot, Part = part, Home = home, Stands = home, Spans = {}, Down = part == nil, Fresh = 0, Lean = Vector3.zero }
	if part then
		Breaks.Keep(part)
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
		Refresh(self, span)
	end
end

-- Torn wires and their posts go on moving for a second.
local function Sway(self: Fence, span: Span, torn: Torn, seconds: number)
	torn.Since = math.min(torn.Since + seconds, SWINGS)
	local line = ((span.To.Foot - span.From.Foot) * Vector3.new(1, 0, 1)).Unit
	for side, post in { span.From, span.To } do
		local before = post.Lean
		Rock(post, torn, line, if side == 1 then torn.Share else 1 - torn.Share)
		if post.Lean == before then
			continue
		end
		for _, other in post.Spans do
			if other.Torn or other.From.Down or other.To.Down then
				continue
			elseif before == Vector3.zero or other.Part == nil then
				Refresh(self, other)
				continue
			end
			local shape, at, stretch = Leant(self, other)
			local part = other.Part :: MeshPart
			if part.MeshId ~= shape.Id then
				part.MeshId = shape.Id
			end
			Lay(part, shape, at, stretch)
		end
	end
	Swing(self, torn)
end

-- One tick with the car at `at`: wires follow posts that were run down or put up again since the last, and torn ones swing.
function Fence.Step(self: Fence, at: Vector3, seconds: number)
	local went = (at - self.Last) * Vector3.new(1, 0, 1)
	local fast = went.Magnitude > TEARS * seconds
	self.Last = at
	local lying = self.Down
	for index = #lying, 1, -1 do
		local post = lying[index]
		if (post.Part :: MeshPart).CFrame == post.Home then
			post.Down = false
			Straighten(post)
			lying[index] = lying[#lying]
			table.remove(lying)
			Changed(self, post)
		elseif post.Fresh > 0 then
			post.Fresh -= seconds
			if post.Fresh <= 0 then
				Changed(self, post)
			end
		end
	end
	for across = -1, 1 do
		for along = -1, 1 do
			for _, post in self.Cells[CellOf(at.X + across * CELL, at.Z + along * CELL)] or {} do
				if not post.Down and (post.Foot - at).Magnitude < NEAR and (post.Part :: MeshPart).CFrame ~= post.Stands then
					post.Down, post.Fresh = true, if fast then FRESH else 0
					table.insert(lying, post)
					if fast and (post.Part :: MeshPart).Name == "Post" then
						Chips.Splinters(post.Foot + Vector3.yAxis * 0.4, went.Unit, went.Magnitude / seconds)
					end
					Changed(self, post)
				end
			end
		end
	end
	local swinging = self.Swinging
	for index = #swinging, 1, -1 do
		local span = swinging[index]
		local torn = span.Torn :: Torn
		Sway(self, span, torn, seconds)
		if torn.Since >= SWINGS then
			table.remove(swinging, index)
		end
	end
end

return Fence
