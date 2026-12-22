--!strict
-- Two fast bodies meet in midair, and the demo measures how exactly.
--
-- Twenty lanes, five cases at four closing speeds, fire together:
--
--   * head on: two equal balls that lose nothing
--   * crossing: paths at a right angle, a heavy ball and a light one
--   * graze: balls that overlap by a tenth of their width
--   * near miss: balls that pass 5 mm apart and must not touch
--   * plate: a small bullet through the middle of a 4 cm plate coming the
--     other way
--
-- Each volley flies under one `CollisionDetection`, with gravity or without,
-- and every volley meets at another moment of the step. The start of a shot is
-- worked back from the point and the time it should touch at, so both are known
-- exactly. The table holds the worst shot of each lane:
--
--   * mm: the reported contact point against the exact one
--   * us: how late the bodies part, traced back along the way they leave
--   * vel: the speed they leave each other at, percent of the closing speed
--   * mom: momentum gained or lost, percent of what the impact exchanged
--   * fall: how far the engine's stepped fall is from the exact parabola at the
--     impact. Both bodies share it, so `mm` is measured without it.
--
-- `Discrete` only looks where a step ends, so it misses at speed and is the
-- comparison. `Swept` finds every hit but stands still for the rest of its step,
-- which is its lateness. `Continuous` bounces inside the step.
--
-- The lines in the world are the volley just judged: the way in, the way out,
-- the bodies where they touched and a white dot where they should have.
--
-- Every `REPORT_CYCLES` cycles it prints one `midair` line per lane, mode and
-- gravity.
--
-- Run it:
--
--     client --script MidairCollision.luau
--     SCENE=MidairCollision.luau scripts/demos/run-local-server.sh

local Lighting = game:GetService("Lighting")
local PhysicsService = game:GetService("PhysicsService")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local StarterGui = game:GetService("StarterGui")

-- Flat light, so a colour reads the same everywhere and the wall stays black.
Lighting.ClockTime = 0
Lighting.Brightness = 0
Lighting.Ambient = Color3.new(1, 1, 1)
Lighting.OutdoorAmbient = Color3.new(1, 1, 1)

local FALL = 9.81
local BALL = 0.25
local BULLET = 0.05
local PLATE = Vector3.new(0.04, 1.6, 1.6)
local CLEARANCE = 0.005
local VOLLEY_SECONDS = 0.5
local REPORT_CYCLES = 8
-- Steps a pair may take past its moment before it counts as a miss.
local GRACE = 3
local TRACK = 1.1

-- --- the lanes -----------------------------------------------------------------

type Body = { Plate: boolean, Radius: number, Density: number, Mass: number }
type Case = {
	Name: string,
	Restitution: number,
	First: Body,
	Second: Body,
	-- The velocities as shares of the closing speed.
	FirstWay: Vector3,
	SecondWay: Vector3,
	-- How far apart the centres are across the closing line when they touch, in
	-- shares of the reach. Past one they never do.
	Offset: number,
}

local function Ball(radius: number, density: number): Body
	return { Plate = false, Radius = radius, Density = density, Mass = density * 4 / 3 * math.pi * radius ^ 3 }
end

local HALF_X = Vector3.new(0.5, 0, 0)
local cases: { Case } = {
	{
		Name = "head on",
		Restitution = 1,
		First = Ball(BALL, 1000),
		Second = Ball(BALL, 1000),
		FirstWay = HALF_X,
		SecondWay = -HALF_X,
		Offset = 0,
	},
	{
		Name = "crossing",
		Restitution = 0.5,
		First = Ball(BALL, 4000),
		Second = Ball(BALL, 1000),
		FirstWay = Vector3.new(0.5, 0.5, 0),
		SecondWay = Vector3.new(-0.5, 0.5, 0),
		Offset = 0,
	},
	{
		Name = "graze",
		Restitution = 1,
		First = Ball(BALL, 1000),
		Second = Ball(BALL, 1000),
		FirstWay = HALF_X,
		SecondWay = -HALF_X,
		Offset = 0.9,
	},
	{
		Name = "near miss",
		Restitution = 1,
		First = Ball(BALL, 1000),
		Second = Ball(BALL, 1000),
		FirstWay = HALF_X,
		SecondWay = -HALF_X,
		Offset = 1 + CLEARANCE / (2 * BALL),
	},
	{
		Name = "plate",
		Restitution = 0.25,
		First = Ball(BULLET, 8000),
		Second = { Plate = true, Radius = PLATE.X / 2, Density = 1000, Mass = 1000 * PLATE.X * PLATE.Y * PLATE.Z },
		FirstWay = Vector3.new(0.9, 0, 0),
		SecondWay = Vector3.new(-0.1, 0, 0),
		Offset = 0,
	},
}
-- Closing speeds, and how many steps each one flies before it meets.
local speeds = {
	{ Speed = 50, Steps = 7 },
	{ Speed = 200, Steps = 4 },
	{ Speed = 800, Steps = 2 },
	{ Speed = 3200, Steps = 2 },
}
local modes = {
	{ Mode = Enum.CollisionDetection.Discrete, Colour = Color3.fromRGB(255, 90, 80) },
	{ Mode = Enum.CollisionDetection.Swept, Colour = Color3.fromRGB(90, 160, 255) },
	{ Mode = Enum.CollisionDetection.Continuous, Colour = Color3.fromRGB(80, 230, 130) },
}

type Tally = {
	Shots: number,
	Hits: number,
	Point: number,
	Time: number,
	Velocity: number,
	Momentum: number,
	Fall: number,
}
type Drawing = { In: { Part }, Out: { Part }, Ghosts: { Part } }
type Lane = {
	Case: Case,
	Speed: number,
	Steps: number,
	At: Vector3,
	Name: string,
	Normal: Vector3,
	Reach: number,
	Touches: boolean,
	-- By mode, then without and with gravity.
	Tallies: { { Tally } },
	Drawing: Drawing,
}
-- What both bodies do at one heartbeat, in seconds since the launch: the second as seen from the first, and
-- the centre of their mass.
type Sample = { At: number, Apart: Vector3, Relative: Vector3, Centre: Vector3, Momentum: Vector3 }
type Shot = {
	Lane: Lane,
	First: Part,
	Second: Part,
	Meets: number,
	Elapsed: number,
	-- The last one ahead of the exact moment.
	Before: Sample,
	-- How far the centre of their mass went in the step up to then.
	Went: Vector3,
	Contact: Vector3?,
}

local function NewTally(): Tally
	return { Shots = 0, Hits = 0, Point = 0, Time = 0, Velocity = 0, Momentum = 0, Fall = 0 }
end

local function Still(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanTouch = false
	part.CanQuery = false
	part.CastShadow = false
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = workspace
	return part
end

local COLUMN, ROW, BOTTOM = 8, 2.9, 1.4
local WIDTH, HEIGHT = 54, 15
local EYE = Vector3.new(0, 0.2, 36)
local AWAY = Vector3.new(0, -500, 0)

local lanes: { Lane } = {}
-- The point at another depth that the camera sees in the same place.
local function Behind(at: Vector3, depth: number): Vector3
	return EYE + (at - EYE) * ((EYE.Z - depth) / (EYE.Z - at.Z))
end

for column, case in cases do
	for row, speed in speeds do
		local name = `lane{#lanes + 1}`
		-- Lanes overlap in flight, so a lane meets only itself.
		PhysicsService:RegisterCollisionGroup(name)
		for _, other in lanes do
			PhysicsService:CollisionGroupSetCollidable(name, other.Name, false)
		end
		PhysicsService:CollisionGroupSetCollidable(name, "Default", false)

		local offset = math.min(case.Offset, 1)
		local drawing: Drawing = { In = {}, Out = {}, Ghosts = {} }
		for side, body in { case.First, case.Second } do
			drawing.In[side] = Still("Track", Vector3.one, AWAY, Color3.fromRGB(110, 110, 110))
			drawing.Out[side] = Still("Track", Vector3.one, AWAY, Color3.new(1, 1, 1))
			local ghost = Still("Ghost", Vector3.one, AWAY, Color3.new(1, 1, 1))
			if body.Plate then
				ghost.Size = PLATE
			else
				ghost.Shape = Enum.PartType.Ball
				ghost.Size = Vector3.one * body.Radius * 2
			end
			drawing.Ghosts[side] = ghost
		end
		local at = Vector3.new((column - 3) * COLUMN + 1.5, BOTTOM + (#speeds - row) * ROW, 0)
		local dot = Still("Expected", Vector3.one * 0.14, Behind(at, 0.6), Color3.new(1, 1, 1))
		dot.Shape = Enum.PartType.Ball

		local tallies = {}
		for mode = 1, #modes do
			tallies[mode] = { NewTally(), NewTally() }
		end
		table.insert(lanes, {
			Case = case,
			Speed = speed.Speed,
			Steps = speed.Steps,
			At = at,
			Name = name,
			Normal = Vector3.new(math.sqrt(1 - offset * offset), offset, 0),
			Reach = case.First.Radius + case.Second.Radius,
			Touches = case.Offset <= 1,
			Tallies = tallies,
			Drawing = drawing,
		})
	end
end

-- --- the shots -----------------------------------------------------------------

local shots: { [string]: Shot } = {}
local volley = 0
local modeIndex, gravityIndex = 1, 1

local function Sampled(lane: Lane, first: Part, second: Part, at: number): Sample
	local one, two = lane.Case.First.Mass, lane.Case.Second.Mass
	local firstSpeed, secondSpeed = first:GetLinearVelocity(), second:GetLinearVelocity()
	return {
		At = at,
		Apart = second.Position - first.Position,
		Relative = secondSpeed - firstSpeed,
		Centre = (first.Position * one + second.Position * two) / (one + two),
		Momentum = firstSpeed * one + secondSpeed * two,
	}
end

local function Launch(lane: Lane, body: Body, at: Vector3, velocity: Vector3): Part
	local part = Instance.new("Part")
	part.Name = lane.Name
	if body.Plate then
		part.Size = PLATE
	else
		part.Shape = Enum.PartType.Ball
		part.Size = Vector3.one * body.Radius * 2
	end
	part.Position = at
	part.Color = modes[modeIndex].Colour
	part.CustomPhysicalProperties = true
	part.Density = body.Density
	part.Friction = 0
	part.Elasticity = lane.Case.Restitution
	part.CollisionGroup = lane.Name
	part.CollisionDetection = modes[modeIndex].Mode
	part.Anchored = false
	part.Parent = workspace
	part:SetLinearVelocity(velocity)
	return part
end

-- Where the two centres are at the moment of touch, or of closest approach.
local function Centres(lane: Lane): (Vector3, Vector3)
	local case = lane.Case
	if lane.Touches then
		return lane.At - lane.Normal * case.First.Radius, lane.At + lane.Normal * case.Second.Radius
	end
	local across = Vector3.yAxis * lane.Reach * case.Offset / 2
	return lane.At - across, lane.At + across
end

local function Fire(step: number)
	modeIndex = volley % #modes + 1
	gravityIndex = volley // #modes % 2 + 1
	local gravity = if gravityIndex == 2 then FALL else 0
	workspace.Gravity = gravity
	for index, lane in lanes do
		for _, parts in { lane.Drawing.In, lane.Drawing.Out, lane.Drawing.Ghosts } do
			for _, part in parts do
				part.Position = AWAY
			end
		end
		-- The golden ratio never comes back to the same moment of the step.
		local phase = ((volley // #modes + index * 7) * 0.6180339887) % 1
		local meets = (lane.Steps + phase) * step
		local firstAt, secondAt = Centres(lane)
		local firstSpeed, secondSpeed = lane.Case.FirstWay * lane.Speed, lane.Case.SecondWay * lane.Speed
		local drop = Vector3.new(0, gravity * meets * meets / 2, 0)
		local first = Launch(lane, lane.Case.First, firstAt - firstSpeed * meets + drop, firstSpeed)
		local second = Launch(lane, lane.Case.Second, secondAt - secondSpeed * meets + drop, secondSpeed)
		shots[lane.Name] = {
			Lane = lane,
			First = first,
			Second = second,
			Meets = meets,
			Elapsed = 0,
			Before = Sampled(lane, first, second, 0),
			Went = Vector3.zero,
			Contact = nil,
		}
	end
	volley += 1
end

PhysicsService.ContactBegan:Connect(function(contact)
	local shot = shots[contact.Part0.Name]
	if shot ~= nil and contact.Position ~= nil and contact.Part1.Name == contact.Part0.Name then
		shot.Contact = contact.Position
	end
end)

-- How long ago two bodies that part were in touch, from how they leave.
local function SinceTouch(lane: Lane, now: Sample): number
	local apart, speed = now.Apart, now.Relative
	if lane.Case.Second.Plate then
		return (apart.X - lane.Reach) / speed.X
	end
	local square = speed:Dot(speed)
	local half = apart:Dot(speed)
	local under = half * half - square * (apart:Dot(apart) - lane.Reach * lane.Reach)
	return (half - math.sqrt(math.max(under, 0))) / square
end

local function Stretch(part: Part, from: Vector3, to: Vector3, width: number)
	local along = to - from
	if along.Magnitude < 0.02 then
		part.Position = AWAY
		return
	end
	part.Size = Vector3.new(width, width, along.Magnitude)
	part.CFrame = CFrame.lookAt((from + to) / 2, to, Vector3.zAxis)
end

local function Draw(shot: Shot, since: number)
	local lane = shot.Lane
	local hit = shot.Contact ~= nil
	local firstAt, secondAt = Centres(lane)
	for side, part in { shot.First, shot.Second } do
		local velocity = part:GetLinearVelocity()
		local way = if side == 1 then lane.Case.FirstWay else lane.Case.SecondWay
		local at = if hit then part.Position - velocity * since elseif side == 1 then firstAt else secondAt
		Stretch(lane.Drawing.In[side], at - way.Unit * TRACK * 1.6, at, 0.05)
		local out = velocity / (lane.Speed * 0.5) * TRACK
		Stretch(lane.Drawing.Out[side], at, at + out / math.max(out.Magnitude / (TRACK * 1.6), 1), 0.09)
		lane.Drawing.Out[side].Color = modes[modeIndex].Colour
		lane.Drawing.Ghosts[side].Color = modes[modeIndex].Colour
		lane.Drawing.Ghosts[side].Position = if hit then at else AWAY
	end
end

local function Judge(shot: Shot, now: Sample, step: number)
	local lane = shot.Lane
	local case = lane.Case
	local tally = lane.Tallies[modeIndex][gravityIndex]
	tally.Shots += 1

	local one, two = case.First.Mass, case.Second.Mass
	local shared = one * two / (one + two)
	local came = (case.SecondWay - case.FirstWay) * lane.Speed
	local left = came
	if lane.Touches then
		left = came - lane.Normal * came:Dot(lane.Normal) * (1 + case.Restitution)
	end
	local gravity = Vector3.new(0, if gravityIndex == 2 then -FALL else 0, 0)
	local gained = now.Momentum - shot.Before.Momentum - gravity * (one + two) * (now.At - shot.Before.At)

	local since = 0
	local contact = shot.Contact
	if contact ~= nil then
		tally.Hits += 1
		since = SinceTouch(lane, now)
		tally.Time = math.max(tally.Time, math.abs(shot.Elapsed - since - shot.Meets) * 1e6)

		-- Every step falls in a straight line, one step of gravity faster than
		-- the last.
		local firstAt, secondAt = Centres(lane)
		local exact = (firstAt * one + secondAt * two) / (one + two)
		local into = shot.Meets - shot.Before.At
		local stepped = shot.Before.Centre + (shot.Went + gravity * step * step) * (into / step)
		local fall = if lane.Touches then stepped - exact else Vector3.zero
		tally.Fall = math.max(tally.Fall, fall.Magnitude * 1e3)
		tally.Point = math.max(tally.Point, (contact - fall - lane.At).Magnitude * 1e3)
	end
	if contact ~= nil or not lane.Touches then
		tally.Velocity = math.max(tally.Velocity, (now.Relative - left).Magnitude / lane.Speed * 100)
		tally.Momentum = math.max(tally.Momentum, gained.Magnitude / (shared * lane.Speed) * 100)
	end
	Draw(shot, since)
end

-- --- the results ---------------------------------------------------------------

-- Both gravities of one lane and mode as one.
local function Merged(pair: { Tally }): Tally
	local all = NewTally()
	for _, tally in pair do
		all.Shots += tally.Shots
		all.Hits += tally.Hits
		all.Point = math.max(all.Point, tally.Point)
		all.Time = math.max(all.Time, tally.Time)
		all.Velocity = math.max(all.Velocity, tally.Velocity)
		all.Momentum = math.max(all.Momentum, tally.Momentum)
		all.Fall = math.max(all.Fall, tally.Fall)
	end
	return all
end

local screen = Instance.new("ScreenGui")
screen.Name = "MidairResults"
local localPlayer = Players.LocalPlayer
local playerGui = if localPlayer then localPlayer:FindFirstChild("PlayerGui") else nil
screen.Parent = if playerGui then playerGui else StarterGui

local board = Instance.new("TextLabel")
board.Name = "Table"
board.BackgroundColor3 = Color3.new(0, 0, 0)
board.BackgroundTransparency = 0
board.BorderSizePixel = 0
board.AnchorPoint = Vector2.new(0, 1)
board.Position = UDim2.new(0, 0, 1, 0)
board.Size = UDim2.new(1, 0, 0, 345)
board.Font = Enum.Font.Code
board.TextColor3 = Color3.new(1, 1, 1)
board.TextSize = 15
board.TextXAlignment = Enum.TextXAlignment.Center
board.TextYAlignment = Enum.TextYAlignment.Center
board.Text = ""
board.Parent = screen

local function Cells(tally: Tally, touches: boolean): string
	local hits = string.format("%7s", `{tally.Hits}/{tally.Shots}`)
	if tally.Hits == 0 then
		local speed = if touches then string.format("%7s %7s", "-", "-") else string.format("%7.3f %7.3f", tally.Velocity, tally.Momentum)
		return `{hits} {string.format("%8s %8s", "-", "-")} {speed}`
	end
	return hits .. string.format(" %8.3f %8.2f %7.3f %7.3f", tally.Point, tally.Time, tally.Velocity, tally.Momentum)
end

local function Show()
	local lines = {
		string.format("%-9s %5s %s", "", "", string.format("%-42s%-42s%-42s%7s", "   Discrete", "   Swept", "   Continuous", "")),
		string.format("%-9s %5s", "", "m/s") .. string.rep(string.format("%9s %8s %8s %7s %7s", "hit", "mm", "us", "vel%", "mom%"), 3) .. string.format("%9s", "fall mm"),
	}
	for _, lane in lanes do
		local line = string.format("%-9s %5d", lane.Case.Name, lane.Speed)
		local fall = 0
		for mode = 1, #modes do
			local all = Merged(lane.Tallies[mode])
			line ..= "  " .. Cells(all, lane.Touches)
			fall = all.Fall
		end
		table.insert(lines, line .. string.format("%9.2f", fall))
	end
	board.Text = table.concat(lines, "\n")
end

local function Report()
	for _, lane in lanes do
		for mode, entry in modes do
			for pull, tally in lane.Tallies[mode] do
				print(
					string.format(
						"midair case=%s closing=%d mode=%s gravity=%s expect=%s shots=%d hits=%d point_mm=%.4f time_us=%.3f velocity_pct=%.4f momentum_pct=%.4f fall_mm=%.3f",
						(string.gsub(lane.Case.Name, " ", "-")),
						lane.Speed,
						entry.Mode.Name,
						if pull == 2 then "on" else "off",
						if lane.Touches then "hit" else "miss",
						tally.Shots,
						tally.Hits,
						tally.Point,
						tally.Time,
						tally.Velocity,
						tally.Momentum,
						tally.Fall
					)
				)
			end
		end
	end
end

-- The same numbers as values, one folder a mode and case, worst over the
-- speeds, for whoever watches the world from outside.
local values: { { { [string]: NumberValue } } } = {}
for mode, entry in modes do
	values[mode] = {}
	local folder = Instance.new("Folder")
	folder.Name = entry.Mode.Name
	folder.Parent = workspace
	for index, case in cases do
		local inner = Instance.new("Folder")
		inner.Name = case.Name
		inner.Parent = folder
		local held = {}
		for _, name in { "Shots", "Hits", "Point", "Time", "Velocity", "Momentum" } do
			local value = Instance.new("NumberValue")
			value.Name = name
			value.Parent = inner
			held[name] = value
		end
		values[mode][index] = held
	end
end

local function Publish()
	for mode = 1, #modes do
		for index, case in cases do
			local all: { Tally } = {}
			for _, lane in lanes do
				if lane.Case == case then
					table.insert(all, Merged(lane.Tallies[mode]))
				end
			end
			local worst: any = Merged(all)
			for name, value in values[mode][index] do
				value.Value = worst[name]
			end
		end
	end
end

-- --- the wall ------------------------------------------------------------------

local SIGN_Z = -1.7
Still("Wall", Vector3.new(80, 60, 0.2), Vector3.new(0, 0, -2), Color3.new(0, 0, 0))
local sign = Still("Sign", Vector3.new(WIDTH, HEIGHT, 0.1), Vector3.new(0, 6, SIGN_Z - 0.05), Color3.new(0, 0, 0))
local surface = Instance.new("SurfaceGui")
surface.Name = "SignSurface"
surface.Adornee = sign
surface.Face = Enum.NormalId.Back
surface.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
surface.PixelsPerStud = 32
surface.Parent = sign

local function Label(text: string, x: number, y: number): TextLabel
	local seen = Behind(Vector3.new(x, y, 0), SIGN_Z)
	local label = Instance.new("TextLabel")
	label.Name = if text == "" then "Mode" else text
	label.BackgroundTransparency = 1
	label.AnchorPoint = Vector2.new(0.5, 0.5)
	label.Position = UDim2.new(0.5 + seen.X / WIDTH, 0, 0.5 - (seen.Y - 6) / HEIGHT, 0)
	label.Size = UDim2.new(0, 260, 0, 28)
	label.TextColor3 = Color3.new(1, 1, 1)
	label.TextSize = 22
	label.Text = text
	label.Parent = surface
	return label
end
for _, lane in lanes do
	if lane.Speed == speeds[1].Speed then
		Label(lane.Case.Name, lane.At.X, lane.At.Y + 2.1)
	end
	if lane.Case == cases[1] then
		Label(`{lane.Speed} m/s`, -20.5, lane.At.Y)
	end
end
local current = Label("", -20.5, BOTTOM + 3 * ROW + 2.1)

-- --- the clock -----------------------------------------------------------------

Show()
local untilVolley = 0.5
RunService.Heartbeat:Connect(function(step: number)
	if step <= 0 then
		return
	end
	for name, shot in shots do
		shot.Elapsed += step
		local now = Sampled(shot.Lane, shot.First, shot.Second, shot.Elapsed)
		if shot.Contact ~= nil or shot.Elapsed > shot.Meets + GRACE * step then
			Judge(shot, now, step)
			shot.First:Destroy()
			shot.Second:Destroy()
			shots[name] = nil
		elseif shot.Elapsed <= shot.Meets then
			shot.Went = now.Centre - shot.Before.Centre
			shot.Before = now
		end
	end
	untilVolley -= step
	if untilVolley > 0 then
		return
	end
	untilVolley += VOLLEY_SECONDS
	local cycle = #modes * 2
	if volley > 0 and volley % cycle == 0 then
		Show()
		Publish()
		if volley % (cycle * REPORT_CYCLES) == 0 then
			Report()
		end
	end
	Fire(step)
	current.Text = `{modes[modeIndex].Mode.Name}{if gravityIndex == 2 then ", falling" else ""}`
	current.TextColor3 = modes[modeIndex].Colour
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "MidairCamera")
eye:SetAttribute("FieldOfView", 40)
eye:SetAttribute("CFrame", CFrame.new(EYE))
