--!strict
-- Tornadoes over a town: seven strengths and six shapes, one at a time or three at once. The wind of each is
-- one `WeatherVortex`; the funnel, the dust, the rubbish and the town all go by it. It strips roofs and
-- power lines first, lifts whole houses when it is strong, and pulls trees out by the roots. "Reset
-- scene" builds everything again. The `Weather` demo is the same town under every other weather.
--
-- A run without a mouse takes attributes: `Size`, `Shape`, `Hour`, `At` for how near it starts, in metres, and
-- `Life` for how far it grows, 0 to 1, so that a picture may show it on its way down.
--
--     client --script Tornado.luau --flag demo.attributes=Size=EF5,At=200
local Air = require((script :: any).StormKit.Air)
local Blown = require((script :: any).StormKit.Blown)
local Stage = require((script :: any).StormKit.Stage)
local Twister = require((script :: any).StormKit.Twister)

local size = Twister.SizeNamed(tostring(script:GetAttribute("Size") or "EF3")) or Twister.Sizes[4]
local shape = Twister.ShapeNamed((string.gsub(tostring(script:GetAttribute("Shape") or "Cone"), "_", " "))) or Twister.Shapes[1]
local pace = 1
local wanders = true

local function setSize(name: string)
	size = assert(Twister.SizeNamed(name))
	Stage.Tell("Size", name)
	for _, storm in Stage.Storms do
		Twister.Remake(storm.Twister, size, storm.Twister.Shape)
		storm.Pace = size.Pace * pace
	end
end

local function setShape(name: string)
	shape = assert(Twister.ShapeNamed(name))
	Stage.Tell("Shape", name)
	for _, storm in Stage.Storms do
		Twister.Remake(storm.Twister, storm.Twister.Size, shape)
	end
end

-- Lets one down `far` metres out, on a side the wind comes from, heading for the town.
local function drop(far: number)
	local turn = math.pi + (math.random() - 0.5) * 1.1
	local at = Vector3.new(math.cos(turn), 0, math.sin(turn)) * far
	local storm = Stage.Drop(size, shape, at, Vector3.new(-at.X, 0, -at.Z), wanders)
	storm.Pace = size.Pace * pace
	return storm
end

local hour = script:GetAttribute("Hour")
local companion = Stage.Share({ (script :: any).DemoPanel, (script :: any).DemoBoard }, CFrame.lookAt(Vector3.new(92, 9, 6), Vector3.new(-100, 46, -14)))
companion:SetAttribute("Still", script:GetAttribute("Still"))
companion:SetAttribute("Panel", script:GetAttribute("Panel"))

Stage.On("Size", function(name)
	if type(name) == "string" and Twister.SizeNamed(name) ~= nil then
		setSize(name)
	end
end)
Stage.On("Shape", function(name)
	if type(name) == "string" and Twister.ShapeNamed(name) ~= nil then
		setShape(name)
	end
end)
Stage.On("Do", function(what)
	if what == "New tornado" then
		drop(330)
	elseif what == "Three at once" then
		for _ = #Stage.Storms + 1, Stage.MOST do
			drop(260 + 90 * math.random())
		end
	elseif what == "Come to me" then
		local me = Blown.Someone()
		if #Stage.Storms == 0 then
			drop(330)
		end
		for _, storm in Stage.Storms do
			local foot = Twister.Foot(storm.Twister)
			if me ~= nil and foot ~= nil then
				local way = Vector3.new(me.X - foot.X, 0, me.Z - foot.Z)
				if way.Magnitude > 1 then
					storm.Way = way.Unit
				end
			end
		end
	elseif what == "Lift off" then
		Stage.Lift()
	end
end)
Stage.On("Pace", function(value)
	if type(value) == "number" and value == value then
		pace = math.clamp(value, 0, 3)
		Stage.Tell("Pace", pace)
		for _, storm in Stage.Storms do
			storm.Pace = storm.Twister.Size.Pace * pace
		end
	end
end)
Stage.On("Wander", function(value)
	wanders = value == true
	Stage.Tell("Wander", wanders)
	for _, storm in Stage.Storms do
		storm.Wanders = wanders
	end
end)
Stage.On("Sky", function(name)
	if name == "Supercell" or name == "Squall line" or name == "Shelf cloud" or name == "Dust storm" then
		Air.Turn(Air.Looks[name], 6)
		Stage.Tell("Sky", name)
	end
end)

Stage.Start(Air.Looks.Supercell, if type(hour) == "number" then hour else 17, CFrame.lookAt(Vector3.new(74, 0.4, 0), Vector3.new(-100, 0.4, 0)))
Stage.Tell("Size", size.Name)
Stage.Tell("Shape", shape.Name)
Stage.Tell("Pace", 1)
Stage.Tell("Wander", true)
Stage.Tell("Sky", "Supercell")
Stage.On("Reset", function()
	Stage.Reset()
	drop(420)
end)
local near = script:GetAttribute("At")
local begun = drop(if type(near) == "number" then near else 420)
local grows = script:GetAttribute("Life")
if type(grows) == "number" then
	begun.Goal = math.clamp(grows, 0.02, 1)
	Twister.SetLife(begun.Twister, begun.Goal, 0)
end
