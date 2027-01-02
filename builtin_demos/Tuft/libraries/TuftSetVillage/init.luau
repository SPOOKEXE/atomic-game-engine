--!strict
-- The nest village: a creek through a dusky wood, woven houses, a stall, bridges and lanterns. One place seen
-- from five sides, in shots 1, 2, 3, 4 and 6.
--
-- `Layout` says where things stand, `Film` what the cameras and Tuft do, `Land` grows the ground, `Nests` weaves the
-- houses, `Joinery` and `Props` build the rest, `Moves` moves it and `Catch` is how Tuft takes the acorn.

local Nature = require(script.Parent.TuftNature)
local Pace = require(script.Parent.TuftShow.Pace)
local Types = require(script.Parent.TuftShow.Types)

local Air = require(script.Air)
local Catch = require(script.Catch)
local Film = require(script.Film)
local Joinery = require(script.Joinery)
local Land = require(script.Land)
local Layout = require(script.Layout)
local Moves = require(script.Moves)
local Nests = require(script.Nests)
local Props = require(script.Props)

Catch.Join()

local movers: { (shot: number, seconds: number) -> () } = {}

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

-- Posts with a lantern: where, how tall, which way the arm points, and how far the light goes.
local POSTS = {
	{ V(-3.7, 0, -12.9), 1.5, V(1, 0, 0.6), 6 },
	{ V(3.5, 0, -15.4), 1.55, V(-1, 0, -0.4), 6 },
	{ V(2.7, 0, -20.4), 1.9, V(-1, 0, 0.5), 6 },
	{ V(-2.9, 0, -23.4), 1.8, V(1, 0, 0.3), 6 },
	{ V(8.6, 0, -17.2), 2.3, V(-1, 0, 0.7), 7 },
	{ V(-10.2, 0, -19), 2.2, V(-0.6, 0, 1), 7 },
}

-- A light with nothing to be seen where it comes from. With `angle` it shines down in a cone.
local function shine(at: CFrame, bright: number, range: number, colour: Color3, origin: CFrame, parent: Instance, angle: number?)
	local part = Instance.new("Part")
	part.Name = "Shine"
	part.Size = V(0.05, 0.05, 0.05)
	part.Transparency = 1
	part.CastShadow = false
	part.Anchored = true
	part.CanCollide = false
	part.CanTouch = false
	part.CanQuery = false
	part.CFrame = origin * at
	local lamp: Light
	if angle then
		local cone = Instance.new("SpotLight")
		cone.Angle = angle
		cone.Face = Enum.NormalId.Bottom
		lamp = cone
	else
		lamp = Instance.new("PointLight")
	end
	lamp.Color = colour
	lamp.Brightness = bright
	lamp.Range = range
	lamp.Shadows = false
	lamp.Parent = part
	part.Parent = parent
end

-- What still has to be made.
local waiting: (() -> ())? = nil

local function later(origin: CFrame, parent: Instance)
	-- The boulders of the acorn, stretched so that Tuft's feet are on their tops.
	for index, stone in { Layout.BoulderNear, Layout.BoulderFar } do
		local foot = Layout.On(stone.At.X, stone.At.Y)
		local rock = Nature.Rock("Mossy", index * 5 + 2, stone.Size, origin * foot, parent)
		rock.CFrame = origin * foot * CFrame.Angles(0, index * 1.9, 0)
		rock.Size = V(stone.Size, stone.Top * 2, stone.Size)
	end
	for _, one in { { 15.2, -4, 1.9, 3 }, { 18.6, -0.2, 1.3, 4 }, { 14.4, 1.4, 1.2, 6 }, { 18, 3.4, 0.9, 8 }, { 17.6, -4.4, 1.5, 9 }, { 25, -20, 1.6, 2 }, { 29.4, -21.6, 1.2, 5 } } do
		Nature.Rock("Mossy", one[4], one[3], origin * Layout.On(one[1], one[2], -0.05), parent)
	end
	-- Soft light on Tuft's face and the top of the boulder in shot 3, where the sun stands behind.
	local far = Layout.On(Layout.BoulderFar.At.X, Layout.BoulderFar.At.Y, Layout.BoulderFar.Top)
	shine(far * CFrame.new(0.9, 1.75, 1.9), 5, 5, Color3.new(1, 0.95, 0.84), origin, parent)
	-- And daylight on the walls of the two houses behind, which stand in the shade of the wood.
	shine(CFrame.new(13.6, 4.6, -9.8), 34, 9, Color3.new(0.96, 1, 0.86), origin, parent)
	shine(CFrame.new(17.6, 4.8, -14.6), 34, 9, Color3.new(0.96, 1, 0.86), origin, parent)
	for _, mover in Moves.Later(origin, parent) do
		mover(0, 0)
		table.insert(movers, mover)
	end
	Pace.Work(6000)
	Land.Trunk(origin, parent)
end

local function build(parent: Instance, origin: CFrame)
	Land.Build(origin, parent)
	-- Gaps in the leaves over Tuft's way: two soft pools of daylight, and a lower one on the path and the grass of the
	-- first metres. That one hangs beside the way, or it is on the top of the head more than on the ground.
	shine(CFrame.new(-0.2, 9, 0.8), 95, 14, Color3.new(0.92, 1, 0.82), origin, parent, 62)
	shine(CFrame.new(1.1, 5.4, 1.3) * CFrame.Angles(0, 0, math.rad(-8)), 60, 11, Color3.new(1, 0.95, 0.78), origin, parent, 84)
	shine(CFrame.new(1.6, 9, -7.4), 80, 14, Color3.new(1, 0.95, 0.76), origin, parent, 58)

	local hooks: { { any } } = {}
	local leaves = Nature.Bed(parent, CFrame.identity, "NestLeaves")
	for index, nest in Layout.Nests do
		local at = CFrame.new(nest.At.X, nest.Up or Layout.Height(nest.At.X, nest.At.Y), nest.At.Y) * CFrame.Angles(0, -math.rad(nest.Face), 0)
		local window = Nests.Place(origin * at, parent, leaves, { Kind = nest.Kind, Radius = nest.Radius, Tall = nest.Tall, Seed = index, Lit = nest.Detail == 1 })
		if nest.Detail == 1 then
			-- What falls out of the window onto the wall and the grass before it.
			shine(origin:ToObjectSpace(window) * CFrame.new(0, -0.1, -0.75), 11, 6.5, Color3.new(1, 0.58, 0.22), origin, parent)
		end
		if nest.Kind == 1 and nest.Detail == 1 then
			-- Small lanterns on strings behind the great open window.
			for number, hang in { V(-0.42, 0.62, 0.5), V(0.02, 0.4, 0.62), V(0.36, 0.68, 0.45) } do
				table.insert(hooks, { origin:PointToObjectSpace(window:PointToWorldSpace(hang)), 0.17, if number == 2 then 4 else 0 })
			end
		end
	end
	Nature.Flush(leaves)

	local bench = Joinery.New()
	for index, hook in Props.Stall(bench) do
		table.insert(hooks, { hook, 0.3, if index == 3 then 5 else 6.5 })
	end
	Props.Bridge(bench)
	Props.TreeHouse(bench)
	for _, post in POSTS do
		local at = post[1] :: Vector3
		local tip = Props.Post(bench, V(at.X, Layout.Height(at.X, at.Z), at.Z), post[2] :: number, post[3] :: Vector3)
		table.insert(hooks, { tip, 0.32, post[4] })
	end
	-- Two at the gate of the tree house, two at the near end of its bridge, and some in the oaks.
	for side = -1, 1, 2 do
		local gate = Layout.RopeTo + V(side * 0.86, 0, 0.1)
		Joinery.Stick(bench, { gate - Vector3.yAxis * 0.2, gate + Vector3.yAxis * 1.4 }, 0.055, 0.045, Joinery.Wood, 0.03)
		table.insert(hooks, { gate + V(0, 1.42, 0), 0.26, if side > 0 then 6 else 0 })
	end
	for _, hook in { V(-4.9, 3.3, -7.6), V(2.9, 3.1, -11.2), V(9, 3, -18.2) } do
		Joinery.Rope(bench, hook, hook + Vector3.yAxis * 1.6, 0, 0.008)
		table.insert(hooks, { hook, 0.28, 5.5 })
	end
	-- Ladders to the windows of the two houses by the creek, and one on the far side.
	for _, one in {
		{ V(-5.35, 0, -0.9), V(-6.35, 3.1, -1.3) },
		{ V(-3.6, 0, -13), V(-4.75, 2.5, -13.2) },
		{ V(13.2, 0, -11.6), V(12.6, 3.1, -12.6) },
	} do
		local foot = one[1]
		local ground = Layout.Height(foot.X, foot.Z)
		Props.Ladder(bench, V(foot.X, ground, foot.Z), one[2] + V(0, ground, 0), 0.5)
	end
	-- What people left about: baskets, barrels, a heap of fruit by the lane.
	for index, place in { V(4.8, 0, -17.2), V(5.6, 0, -17.6), V(-6.1, 0, -18.6), V(7.9, 0, -21.8), V(-4.9, 0, -23.9) } do
		local ground = Layout.Height(place.X, place.Z)
		if index % 2 == 0 then
			Joinery.Barrel(bench, CFrame.new(place.X, ground - 0.03, place.Z), 0.31, 0.74)
		else
			Joinery.Basket(bench, CFrame.new(place.X, ground, place.Z), 0.36, 0.3)
			Joinery.Fruit(bench, V(place.X, ground + 0.26, place.Z), 18, 0.29, 0.085, if index == 1 then V(0.62, 0.05, 0.03) else V(0.95, 0.42, 0.05))
		end
	end
	movers = Moves.Build(origin, parent, bench)
	Joinery.Finish(bench, "Village", origin, parent)

	local lamps: { Props.Lamp } = {}
	for index, hook in hooks do
		lamps[index] = Props.Lantern(origin * hook[1], hook[2], hook[3], index, parent)
	end
	table.insert(movers, Moves.Lamps(origin, lamps))

	for _, mover in movers do
		mover(0, 0)
	end
	table.insert(movers, Air.Build(origin))

	-- The film waits for this set, but not for what no camera shows before shot 3. That is made while shots 1 and 2
	-- play, in a folder of its own, which the film carries in and out as one thing.
	local folder = Instance.new("Folder")
	folder.Name = "Later"
	folder.Parent = parent
	waiting = function()
		later(origin, folder)
	end
end

local function step(shot: number, seconds: number)
	local make = waiting
	if make ~= nil then
		waiting = nil
		task.spawn(make)
	end
	for _, mover in movers do
		mover(shot, seconds)
	end
end

return { Name = "Village", Build = build, Shots = Film.Shots, Step = step } :: Types.SetModule
