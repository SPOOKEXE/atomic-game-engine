--!strict
--!native
-- What floats beside a pier: boats at their moorings and their buoys, which rise, pitch and roll with the sea. Runs on the
-- player's machine alone, so nothing of it goes over the wire.
--
--   IsleBoats.Start(workspace.Houses)
--
-- `IsleKit` marks each thing that floats, and each rope, when it is told `Adrift`. They are drawn here. The water is asked at
-- the bow, the stern and both sides of each boat: a hull rides on what it lies over and swings on past it, so a long boat lies
-- quieter than a dinghy, and all of them toss in a gale because the sea does.

local RunService = game:GetService("RunService")

local Kit = (script.Parent :: any).IsleKit
local Place = require(Kit.Place)

-- Metres from the eye within which boats are drawn, are taken away again, and move in every frame. Beyond `CLOSE` they move
-- in every fourth, and ropes are not seen.
local NEAR, FORGET, CLOSE, ROPES = 1000, 1150, 220, 175
-- Seconds between two looks for harbours.
local LOOK = 0.5
-- The most a hull leans, in radians, and metres of water it keeps under its keel.
local PITCH, ROLL, KEEL = 0.30, 0.42, 0.12

-- `Long` and `Wide` are metres from the middle to where the hull rests on the water, `Sway` metres it moves at its lines, and
-- `Swing` radians it turns about its buoy.
type Hull = { Long: number, Wide: number, Sway: number, Swing: number, Draught: number }
local HULLS: { [string]: Hull } = {
	["shore/smack"] = { Long = 2.7, Wide = 0.95, Sway = 0.10, Swing = 0.20, Draught = 0.5 },
	["shore/rowboat"] = { Long = 1.5, Wide = 0.5, Sway = 0.07, Swing = 0, Draught = 0.13 },
	["shore/buoy"] = { Long = 0.22, Wide = 0.22, Sway = 0.05, Swing = 0, Draught = 0.14 },
}

-- A value on a spring: where it is and how fast it goes.
type Spring = { At: number, Speed: number }
type Float = {
	Mark: Attachment,
	Hull: Hull,
	Own: number, -- its own beat, so that no two move alike
	Parts: { BasePart },
	Offsets: { CFrame },
	Moored: Vector3?, -- the buoy it swings about, in its own metres
	Bed: number?, -- the ground under it, from its mark
	Heave: Spring,
	Pitch: Spring,
	Roll: Spring,
	Frame: CFrame,
}
type Line = { Part: MeshPart, Float: Float, Own: Vector3, Mark: Attachment, Other: Float?, To: Vector3 }
type Harbour = { Model: Model, Folder: Folder, Floats: { Float }, Lines: { Line }, Bodies: { BasePart }, Middle: Attachment, Waited: number }

local IsleBoats = {}

-- One step towards `aim`. `beat` is how fast it swings, in radians a second, and `calm` how soon it comes to rest.
local function follow(spring: Spring, aim: number, beat: number, calm: number, passed: number)
	spring.Speed += ((aim - spring.At) * beat * beat - 2 * calm * beat * spring.Speed) * passed
	spring.At += spring.Speed * passed
end

-- Metres the water stands over its rest at a place, and the depth there when it is at rest. Nil on land.
local function swell(at: Vector3): (number?, number)
	local water = workspace:GetWaterAt(at)
	if water == nil then
		return nil, 0
	end
	return water.Height - water.RestHeight, water.Depth - (water.Height - water.RestHeight)
end

-- Where a thing is after `passed` more seconds, `clock` seconds after the start.
local function rock(float: Float, clock: number, passed: number)
	local hull, rest = float.Hull, float.Mark.WorldCFrame
	local flat = CFrame.lookAt(rest.Position, rest.Position + rest.LookVector * Vector3.new(1, 0, 1))
	if hull.Swing > 0 and float.Moored ~= nil then
		-- The wind moves it round its buoy.
		local pivot = CFrame.new(float.Moored)
		flat = flat * pivot * CFrame.Angles(0, hull.Swing * math.noise(clock * 0.045, float.Own), 0) * pivot:Inverse()
	end
	flat = flat * CFrame.new(hull.Sway * math.noise(clock * 0.21, float.Own + 3.3), 0, hull.Sway * 1.6 * math.noise(clock * 0.17, float.Own + 8.1))
	local middle, deep = swell(flat.Position)
	local bow = swell((flat * CFrame.new(0, 0, -hull.Long)).Position)
	local stern = swell((flat * CFrame.new(0, 0, hull.Long)).Position)
	local left = swell((flat * CFrame.new(-hull.Wide, 0, 0)).Position)
	local right = swell((flat * CFrame.new(hull.Wide, 0, 0)).Position)
	local here = middle or 0
	local ahead, behind, port, starboard = bow or here, stern or here, left or here, right or here
	if float.Bed == nil and middle ~= nil then
		float.Bed = deep
	end
	-- The whole hull carries it. It never touches the ground in the hollow of a wave.
	local aim = (here * 2 + ahead + behind + port + starboard) / 6
	if float.Bed ~= nil then
		aim = math.max(aim, math.min(hull.Draught + KEEL - float.Bed, 0))
	end
	-- Long frames in short steps, or the springs would run away.
	local steps = math.clamp(math.ceil(passed / 0.02), 1, 8)
	local part = math.min(passed, 0.16) / steps
	local pitch = math.clamp(math.atan2(ahead - behind, 2 * hull.Long), -PITCH, PITCH)
	local roll = math.clamp(math.atan2(starboard - port, 2 * hull.Wide), -ROLL, ROLL)
	for _ = 1, steps do
		follow(float.Heave, aim, 6.5, 0.8, part)
		follow(float.Pitch, pitch, 3.2, 0.35, part)
		follow(float.Roll, roll, 2.6, 0.22, part)
	end
	local lean = CFrame.Angles(math.clamp(float.Pitch.At, -PITCH, PITCH), 0, math.clamp(float.Roll.At, -ROLL, ROLL))
	-- How it was trimmed when it lay still.
	local trim = CFrame.lookAt(rest.Position, rest.Position + rest.LookVector * Vector3.new(1, 0, 1)):ToObjectSpace(rest)
	float.Frame = (flat + Vector3.yAxis * float.Heave.At) * lean * trim.Rotation
end

-- What a pier has afloat, or nil while some of its marks are still on their way.
local function launch(model: Model): Harbour?
	local anchor = model:FindFirstChild("Anchor")
	local wanted = if anchor ~= nil then anchor:GetAttribute("Floating") else nil
	if anchor == nil or type(wanted) ~= "number" then
		return nil
	end
	local floats: { [number]: Float } = {}
	local count = 0
	for _, mark in anchor:GetChildren() do
		if mark.Name == "Float" then
			count += 1
		end
	end
	if count < wanted then
		return nil
	end
	local folder = Instance.new("Folder")
	folder.Name = "Boats"
	local list: { Float }, bodies: { BasePart } = {}, {}
	for _, mark in anchor:GetChildren() do
		if mark.Name ~= "Float" then
			continue
		end
		local assets = string.split(mark:GetAttribute("Assets") :: string, " ")
		local far = mark:GetAttribute("Far") :: number
		local set = Place.New(assets[1], CFrame.identity, 1)
		for _, asset in assets do
			Place.Piece(set, asset, CFrame.identity, { Color = mark:GetAttribute("Color") :: Color3, Far = if far > 0 then far else nil })
		end
		set.Anchor:Destroy()
		-- What carries people goes with the boat.
		local hull = mark:GetAttribute("Hull")
		if typeof(hull) == "Vector3" then
			local body = Place.Collider(set, CFrame.new(0, hull.Y / 2, 0), hull, "Hull")
			-- `WildWalk` is told of it by `Hulls`, and casts would find it on some machines only.
			body.CanCollide, body.CanQuery = false, false
			table.insert(bodies, body)
		end
		local parts: { BasePart }, offsets: { CFrame } = {}, {}
		for _, part in set.Model:GetDescendants() do
			if part:IsA("BasePart") then
				table.insert(parts, part)
				table.insert(offsets, part.CFrame)
			end
		end
		set.Model.Parent = folder
		local number = mark:GetAttribute("Number") :: number
		local float: Float = {
			Mark = mark :: Attachment, Hull = HULLS[assets[1]] or HULLS["shore/buoy"], Own = number * 17.3 + 0.7, Parts = parts, Offsets = offsets,
			Heave = { At = 0, Speed = 0 }, Pitch = { At = 0, Speed = 0 }, Roll = { At = 0, Speed = 0 }, Frame = (mark :: Attachment).WorldCFrame,
		}
		floats[number] = float
		table.insert(list, float)
	end
	local lines: { Line } = {}
	for _, mark in anchor:GetChildren() do
		if mark.Name ~= "Line" then
			continue
		end
		local float = floats[mark:GetAttribute("Float") :: number]
		local other = mark:GetAttribute("Other")
		local set = Place.New("Rope", CFrame.identity, 1)
		local part = Place.Rope(set, Vector3.zero, Vector3.yAxis)
		part.Parent = folder
		set.Model:Destroy()
		local line: Line = {
			Part = part, Float = float, Own = mark:GetAttribute("Own") :: Vector3, Mark = mark :: Attachment,
			Other = if type(other) == "number" then floats[other] else nil,
			To = mark:GetAttribute("To") :: Vector3? or Vector3.zero,
		}
		if line.Other ~= nil then
			float.Moored = float.Mark.WorldCFrame:PointToObjectSpace(line.Other.Mark.WorldPosition)
		end
		table.insert(lines, line)
	end
	return { Model = model, Folder = folder, Floats = list, Lines = lines, Bodies = bodies, Middle = list[1].Mark, Waited = 1 }
end

-- Of the harbour that the eye is at.
local hulls: { BasePart } = {}

-- The unseen boxes of the boats near the eye, which rock with them, for whoever walks there.
function IsleBoats.Hulls(): { BasePart }
	return hulls
end

function IsleBoats.Start(houses: Instance)
	local known: { [Model]: Harbour } = {}
	local clock, since, beat = 0, LOOK, 0
	local moved: { Instance }, frames: { CFrame } = {}, {}

	local function look(eye: Vector3)
		for model, harbour in known do
			if model.Parent == nil or (harbour.Middle.WorldPosition - eye).Magnitude > FORGET then
				harbour.Folder:Destroy()
				known[model] = nil
			end
		end
		for _, model in houses:GetChildren() do
			if model:GetAttribute("Building") ~= "Pier" or known[model :: Model] ~= nil or ((model :: Model):GetPivot().Position - eye).Magnitude > NEAR then
				continue
			end
			local harbour = launch(model :: Model)
			if harbour ~= nil then
				known[model :: Model] = harbour
				for _, float in harbour.Floats do
					-- At rest with the sea of now, and not with one that was calm.
					rock(float, clock, 0)
				end
				harbour.Folder.Parent = workspace
			end
		end
	end

	RunService.RenderStepped:Connect(function(passed: number)
		clock += passed
		since += passed
		beat += 1
		local camera = workspace.CurrentCamera :: Camera?
		if camera == nil then
			return
		end
		local eye = camera.CFrame.Position
		if since >= LOOK then
			since = 0
			look(eye)
		end
		if next(known) == nil then
			hulls = {}
			return
		end
		table.clear(moved)
		table.clear(frames)
		hulls = {}
		for _, harbour in known do
			if harbour.Model.Parent == nil then
				-- Taken down since the last look.
				continue
			end
			local far = (harbour.Middle.WorldPosition - eye).Magnitude
			if far <= CLOSE and #hulls == 0 then
				hulls = harbour.Bodies
			end
			harbour.Waited += passed
			if far > CLOSE and beat % 4 ~= 0 then
				continue
			end
			for _, float in harbour.Floats do
				rock(float, clock, harbour.Waited)
				for index, part in float.Parts do
					table.insert(moved, part)
					table.insert(frames, float.Frame * float.Offsets[index])
				end
			end
			harbour.Waited = 0
			if far > ROPES then
				continue
			end
			for _, line in harbour.Lines do
				local from = line.Float.Frame:PointToWorldSpace(line.Own)
				local to = if line.Other ~= nil then line.Other.Frame:PointToWorldSpace(line.To) else line.Mark.WorldPosition
				local size = line.Part.Size
				line.Part.Size = Vector3.new(size.X, (to - from).Magnitude, size.Z)
				table.insert(moved, line.Part)
				table.insert(frames, CFrame.lookAt((from + to) / 2, to, Vector3.xAxis) * CFrame.Angles(-math.pi / 2, 0, 0))
			end
		end
		if #moved > 0 then
			workspace:BulkMoveTo(moved, frames)
		end
	end)
end

return IsleBoats
