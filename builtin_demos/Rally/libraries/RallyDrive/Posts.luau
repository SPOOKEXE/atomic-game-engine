--!strict
-- The signs and posts at the road that a car runs down. They stand in the verge as parts of their own, known by name.
-- One that is hit breaks at the foot, is thrown ahead and aside, spins and falls on its face or back; all stand again
-- when the car is put back. The car catches up with what it has thrown, so it shoves that along or aside and never
-- drives through it.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Vehicle = require(script.Parent.Vehicle)

local Posts = {}
Posts.__index = Posts

-- Metres: half the width of the legs and of the board on them, how high its lower edge is, or the top of one without a
-- board, how deep the foot is in the ground. Then the metres a second that it costs the car: the sound of a hit tells a
-- board from a post by 1 or more.
type Kind = { Legs: number, Half: number, Low: number, Deep: number, Costs: number }
local KINDS: { [string]: Kind } = {
	Sign = { Legs = 0.03, Half = 0.46, Low = 1.42, Deep = 0.3, Costs = 1.7 },
	Chevron = { Legs = 0.56, Half = 0.85, Low = 0.62, Deep = 0.3, Costs = 2.1 },
	Reflector = { Legs = 0.05, Half = 0.05, Low = 0.84, Deep = 0.12, Costs = 0.25 },
	Post = { Legs = 0.05, Half = 0.05, Low = 1.12, Deep = 0.35, Costs = 0.7 },
}
-- A board is as wide as the chase camera's picture when it passes close by.
local BOARD = 0.4
local CELL = 8
local FALL = 0.9 -- seconds until one lies still
local SLOWEST = 1.5 -- metres a second: a car that only leans on one does not break it

-- The car as a box in its own frame, wider than it is drawn: the body hangs aslant by some centimetres. What lies lower
-- than `LOW` passes below the floor.
local WIDE, LONG, LOW = Vehicle.HalfWidth + 0.2, Vehicle.HalfLength + 0.2, 0.14
-- Metres high: the roof, and the bonnet, which ends 0.9 ahead of the middle. A fast car moves on by half a metre in a tick.
local ROOF, BONNET, SCREEN = 1.41, 1.05, 0.9 + 0.5
local ROOM = 0.2 -- the part of it that something still standing may be in
-- It is hit this much before the car is there, or the body, which leans, would be in it for a tick.
local EARLY = 0.12
local WIDTH, LENGTH = Vehicle.HalfWidth + EARLY, Vehicle.HalfLength + EARLY
-- What is shoved ahead slips off to the side by this share of the way.
local SLIP = 0.3

export type Post = {
	Part: BasePart,
	Home: CFrame,
	At: Vector3, -- its foot
	Half: number,
	Kind: Kind,
	Down: boolean,
	-- How it falls: which way it is laid, how far it is thrown and hops, how far it turns about itself.
	Since: number,
	Way: Vector3,
	Thrown: Vector3,
	Aside: Vector3, -- how far it must go to be clear of the car
	Side: number, -- of the car, right is 1
	Shoved: Vector3, -- by the car, on top of its own flight
	Apart: { number }, -- as `Apart` gave it a tick ago
	Lay: number,
	Hop: number,
	Floor: number,
	Turned: number,
}

export type Posts = typeof(setmetatable(
	{} :: {
		Boards: { Post }, -- those the chase camera keeps clear of
		Cells: { [number]: { Post } },
		Lying: { Post },
		Last: CFrame?, -- the car a tick ago
	},
	Posts
))

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

function Posts.new(): Posts
	return setmetatable({ Boards = {}, Cells = {}, Lying = {}, Last = nil :: CFrame? }, Posts)
end

-- Takes in all that stand in a folder.
function Posts.Learn(self: Posts, folder: Instance)
	for _, thing in folder:GetDescendants() do
		local kind = KINDS[thing.Name]
		if kind == nil or not thing:IsA("BasePart") then
			continue
		end
		local part = thing :: BasePart
		local home = part.CFrame
		local post: Post = {
			Part = part,
			Home = home,
			At = home.Position - Vector3.new(0, part.Size.Y / 2 - kind.Deep, 0),
			Half = kind.Half,
			Kind = kind,
			Down = false,
			Since = 0,
			Way = Vector3.zero,
			Thrown = Vector3.zero,
			Aside = Vector3.zero,
			Side = 1,
			Shoved = Vector3.zero,
			Apart = {},
			Lay = 0,
			Hop = 0,
			Floor = 0,
			Turned = 0,
		}
		local cell = CellOf(post.At.X, post.At.Z)
		local held = self.Cells[cell]
		if held == nil then
			held = {}
			self.Cells[cell] = held
		end
		table.insert(held, post)
		if kind.Half > BOARD then
			table.insert(self.Boards, post)
		end
	end
end

-- Puts all of them up again.
function Posts.Rise(self: Posts)
	for _, post in self.Lying do
		post.Part.CFrame, post.Down = post.Home, false
	end
	table.clear(self.Lying)
	self.Last = nil
end

-- Metres between a part and the car's box: ahead of it, behind, to the right, to the left, and below. Below zero there is
-- none on that side.
local function Apart(post: Post, frame: CFrame): { number }
	local part = post.Part
	local at = frame:ToObjectSpace(part.CFrame)
	local half = part.Size / 2
	local right, up, back = at.RightVector * half.X, at.UpVector * half.Y, at.LookVector * half.Z
	local wide = math.abs(right.X) + math.abs(up.X) + math.abs(back.X)
	local tall = math.abs(right.Y) + math.abs(up.Y) + math.abs(back.Y)
	local long = math.abs(right.Z) + math.abs(up.Z) + math.abs(back.Z)
	-- Only what lies may pass below: the car would press the rest deep into the ground.
	local below = if post.Since < FALL then -1 else LOW - at.Y - tall
	return { -at.Z - long - LONG, at.Z - long - LONG, at.X - wide - WIDE, -at.X - wide - WIDE, below }
end

-- Flat on the ground where it comes to rest, which is a bank more often than not.
local function Settle(post: Post)
	local rest = post.Home.Position + post.Thrown + post.Aside + post.Shoved
	local top = rest + CFrame.fromAxisAngle(Vector3.yAxis, post.Turned):VectorToWorldSpace(post.Way)
	local low = Path.Height(rest.X, rest.Z)
	post.Floor = low + 0.06
	post.Lay = math.pi / 2 - math.atan(Path.Height(top.X, top.Z) - low)
end

local function Pose(post: Post)
	local share = math.min(post.Since / FALL, 1)
	local middle = post.Home.Position
	-- Out of the car's way first, in less than half of the time.
	local clear = 1 - (1 - math.min(share / 0.4, 1)) ^ 2
	local at = middle + post.Thrown * (1 - (1 - share) ^ 3) + post.Aside * (0.75 * clear + 0.25 * share) + post.Shoved
	local high = middle.Y + (post.Floor - middle.Y) * share * share + post.Hop * 4 * share * (1 - share)
	-- It lies flat a little before it lands, or its end would dip into the ground.
	local over = 1 - (1 - math.min(share / 0.85, 1)) ^ 1.6
	local axis = Vector3.yAxis:Cross(post.Way)
	local laid = CFrame.fromAxisAngle(Vector3.yAxis, post.Turned * over) * CFrame.fromAxisAngle(axis, post.Lay * over)
	post.Part.CFrame = CFrame.new(at.X, high + post.Shoved.Y, at.Z) * laid * post.Home.Rotation
end

-- Keeps it out of the car. Two boxes that are apart on one side now and a tick ago were so all the way between: that is
-- asked for, and not only that they are apart now.
local function Shove(post: Post, frame: CFrame)
	local now = Apart(post, frame)
	local least, by = -math.huge, 1
	for index, gap in now do
		if post.Apart[index] >= 0 and gap > least then
			least, by = gap, index
		end
	end
	if least < 0 then
		local push = -least + 0.01
		local ahead, right = frame.LookVector * Vector3.new(1, 0, 1), frame.RightVector * Vector3.new(1, 0, 1)
		if by == 1 then
			post.Shoved += ahead.Unit * push + right.Unit * post.Side * push * SLIP
		elseif by == 2 then
			post.Shoved -= ahead.Unit * push
		elseif by == 5 then
			post.Shoved -= Vector3.new(0, push, 0)
		else
			post.Shoved += right.Unit * (if by == 3 then push else -push)
		end
		Settle(post)
		Pose(post)
		now = Apart(post, frame)
		now[by] = math.max(now[by], 0)
	end
	post.Apart = now
end

local function Break(post: Post, car: Vehicle.Vehicle, across: number, last: CFrame)
	local flat = car.Velocity * Vector3.new(1, 0, 1)
	local speed = flat.Magnitude
	local way = flat / speed
	post.Side = if across < 0 then -1 else 1
	local aside = Vector3.new(-way.Z, 0, way.X) * post.Side
	post.Down, post.Since, post.Shoved = true, 0, Vector3.zero
	-- `Pose` starts at three times the way over the time, so it leaves as fast as the car comes, and off to the nearer
	-- side, where it stays in sight. In a slide the car sweeps a wider track.
	local track = Vehicle.HalfWidth * math.cos(car.Drift) + Vehicle.HalfLength * math.abs(math.sin(car.Drift))
	post.Thrown = way * (speed * FALL / 3)
	post.Aside = aside * (0.9 + track + post.Kind.Half - math.abs(across))
	post.Way = (way + aside * 0.3).Unit
	post.Turned = -post.Side * math.rad(15 + speed / 2)
	post.Hop = 0.02 * math.min(speed, 40)
	Settle(post)
	-- Where it stood a tick ago, against the car itself. One that stands aslant can be in the box on every side.
	local apart = Apart(post, last)
	local best = math.max(apart[1], apart[2], apart[3], apart[4])
	for index = 1, 4 do
		apart[index] = if apart[index] >= math.min(best, -ROOM) then 0 else -1
	end
	apart[5] = -1
	post.Apart = apart
end

local function Meets(at: Vector3): boolean
	return math.abs(at.X) < WIDTH and math.abs(at.Z) < LENGTH and at.Y < (if at.Z < -SCREEN then BONNET else ROOF)
end

-- One tick, after the car has moved. `hang` is how the drawn body stands over the driven one. Gives how hard the car was
-- hit, in metres a second that it loses, and on which side: -1 at its left edge, 1 at its right.
function Posts.Step(self: Posts, car: Vehicle.Vehicle, hang: CFrame, seconds: number): (number, number)
	local frame = car:Frame() * hang
	local last = self.Last or frame
	self.Last = frame
	for _, post in self.Lying do
		if post.Since < FALL then
			post.Since += seconds
			Pose(post)
			Shove(post, frame)
		elseif (post.Part.Position - frame.Position).Magnitude < 6 then
			Shove(post, frame)
		end
	end
	if car.Velocity.Magnitude < SLOWEST then
		return 0, 0
	end
	local lost, side = 0, 0
	for across = -1, 1 do
		for along = -1, 1 do
			local held = self.Cells[CellOf(frame.X + across * CELL, frame.Z + along * CELL)]
			if held == nil then
				continue
			end
			for _, post in held do
				if post.Down then
					continue
				end
				local kind = post.Kind
				local foot = frame:PointToObjectSpace(post.At)
				local reach = kind.Half + 0.5
				if math.abs(foot.Y) > 1.5 or math.abs(foot.Z) > LENGTH + reach or math.abs(foot.X) > WIDTH + reach then
					continue
				end
				-- Its legs stand in a line, seldom square to the car, and on a bank the body leans over their feet and meets
				-- them, or the board, higher up.
				local line = frame:VectorToObjectSpace(post.Home.RightVector)
				local up = frame:VectorToObjectSpace(Vector3.yAxis)
				local hit = false
				for leg = -1, 1 do
					hit = hit
						or Meets(foot + line * leg * kind.Legs)
						or Meets(foot + line * leg * kind.Legs + up * math.min(kind.Low, BONNET - 0.05))
						or Meets(foot + line * leg * kind.Half + up * kind.Low)
				end
				if hit then
					Break(post, car, foot.X, last)
					table.insert(self.Lying, post)
					lost += post.Kind.Costs
					side = math.clamp(foot.X / Vehicle.HalfWidth, -1, 1)
					post.Since = seconds
					Pose(post)
					Shove(post, frame)
				end
			end
		end
	end
	if lost > 0 then
		car:Slow(lost)
	end
	return lost, side
end

return Posts
