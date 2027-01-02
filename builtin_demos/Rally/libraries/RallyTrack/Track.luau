--!strict
-- The whole road of the Rally demo and the ground beside it. Everything takes its height from `Path`.

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Ground = require(script.Parent.Ground)
local Look = require(script.Parent.Look)
local Paint = require(script.Parent.Paint)
local Puddle = require(script.Parent.Puddle)
local Ruts = require(script.Parent.Ruts)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Wake = require(script.Parent.Wake)

local Track = {}

local wake: Wake.Wake? = nil
local ruts: Ruts.Ruts? = nil
type Surfaces = { Road: Material, Wake: Material, Land: Material, Painting: thread, Painted: boolean }
-- Made ahead by `Warm`, for `Build` to take.
local warmed: Surfaces? = nil

-- The materials under `parent`, and a thread in which the card paints their surfaces.
local function Surface(parent: Instance): Surfaces
	local materials = Look.Materials(parent)
	local made: any = { Road = materials.Road, Wake = materials.Wake, Land = materials.Land, Painted = false }
	made.Painting = task.spawn(function()
		local answer, size = Paint.Run(parent, { materials.Road, materials.Wake, materials.Land })
		Puddle.Learn(answer, size)
		made.Painted = true
		print("rally track: surfaces painted")
	end)
	return made
end

-- Makes the materials under `parent` ahead of `Build`, so that their shaders are compiled with those of the other libraries
-- and the card paints while the scripts plant the wood. An error of the paint ends its own thread, and `Build` names it.
function Track.Warm(parent: Instance)
	warmed = Surface(parent)
end

-- Makes the road and the land under a folder in `parent`, once.
function Track.Build(parent: Instance): Folder
	local folder = Instance.new("Folder")
	folder.Name = "RallyTrack"
	folder.Parent = parent

	local materials = warmed or Surface(folder)
	warmed = nil
	local stats: Ground.Stats = { Parts = 0, Vertices = 0, Triangles = 0, Pending = 0, Threads = { materials.Painting } }
	local road = Ground.Strip(folder, materials.Road, stats)
	Ground.Land(folder, materials.Land, stats)
	-- With the line about the surfaces, its time stamp tells which of the two the load waits for.
	print("rally track: ground reckoned")
	-- An error in an engine call that waits ends its thread, whatever `pcall` stands round it. So wait for the threads
	-- to end and not for them to say so: a road that lacks something can still be driven.
	for _, thread in stats.Threads do
		while coroutine.status(thread) ~= "dead" do
			task.wait()
		end
	end
	if not materials.Painted then
		warn("rally track: the surfaces were not painted, the road stays plain grey")
	end
	if stats.Pending > 0 then
		warn(`rally track: parts of the ground missing: {stats.Pending}`)
	end
	print(`rally track: {stats.Parts} parts, {stats.Vertices} vertices, {stats.Triangles} triangles`)
	wake = Wake.new(materials.Wake, materials.Road, road, Ground.PartLength)
	ruts = Ruts.new(folder)
	return folder
end

-- The car's tracks in the water of the road, and whether it is seen from as low as the driver's seat, and its ruts
-- in the ground beside it. Call it once a tick with the car's state.
function Track.Step(state: Types.CarState, _: number)
	if wake then
		Wake.Step(wake, state)
	end
	if ruts then
		Ruts.Step(ruts, state)
	end
end

-- Where the car is drawn and how bright its brake lamps are, 0 to 1, for its mirror in the wet road. Call it on every frame.
function Track.Tail(frame: CFrame, brake: number)
	-- Traced light mirrors the car itself.
	if wake and not Day.Traced then
		Wake.Tail(wake, frame, brake)
	end
end

return Track
