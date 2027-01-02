--!strict
-- The world as one edits it from the air: a camera that flies, the names over the racks, and the
-- pointer, which picks racks, moves them over the grass and drops fireworks on them.

local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Parent.Desk)
local Ghosts = require(script.Parent.Ghosts)
local Theme = require(script.Parent.Theme)
type Place = Desk.Place

local Stage = {}

-- Where to watch from, and what is in the middle of what no panel covers.
local VIEWS = {
	CFrame.lookAt(Vector3.new(0, 4, 150), Vector3.new(0, 48, 0)),
	CFrame.lookAt(Vector3.new(0, 9, 30), Vector3.new(0, 2, 0)),
	CFrame.lookAt(Vector3.new(-92, 52, 78), Vector3.new(0, 50, 0)),
	CFrame.lookAt(Vector3.new(80, 6, 200), Vector3.new(0, 64, 0)),
}

local camera: Camera
local eye, turn, tilt = Vector3.zero, 0, 0
local watched = 1
local flown = Vector3.zero
-- The part of the window no panel covers, in pixels of the canvas.
local free = { X = 0, Y = 0, W = 100, H = 100 }
-- A drag that is not let go: which rack goes where.
local moved: { Id: number, At: Vector3 }? = nil
-- A rack to be put where the next press on the grass is.
local placing: string? = nil

function Stage.Camera(): Camera
	return camera
end
local function Stand(view: CFrame)
	local ahead = view.LookVector
	eye, turn, tilt = view.Position, math.atan2(-ahead.X, -ahead.Z), math.asin(math.clamp(ahead.Y, -1, 1))
	flown = Vector3.zero
end
function Stage.View(index: number)
	watched = (index - 1) % #VIEWS + 1
	Stand(VIEWS[watched])
end
function Stage.NextView()
	Stage.View(watched + 1)
end
-- Goes to where one sees what is selected, or the whole line.
function Stage.Focus()
	local at = Vector3.zero
	local cues = Desk.Cues()
	local place = Desk.Document.Place(Desk.Show, Desk.Rack or (if #cues > 0 then cues[1].Place else 0))
	if place ~= nil then
		at = Vector3.new(place.X, 0, place.Z)
	end
	Stand(CFrame.lookAt(at + Vector3.new(0, 5, 13), at + Vector3.new(0, 0.6, 0)))
end
function Stage.Free(x: number, y: number, w: number, h: number)
	free = { X = x, Y = y, W = w, H = h }
end
-- Where the camera is, for a walk that begins there.
function Stage.Where(): (Vector3, number)
	return eye, -math.deg(turn)
end
function Stage.Return(at: Vector3, facing: number)
	eye, turn, tilt = at, -math.rad(facing), math.max(tilt, 0.1)
end
function Stage.Put(kind: string?)
	placing = kind
	if kind ~= nil then
		Desk.Say("press the grass where it should stand, Escape gives up")
	end
	Desk.Tell("Mode")
end
function Stage.Placing(): string?
	return placing
end

-- --- where things are on the screen ----------------------------------------------------

-- How many radians a pixel of the canvas is, near the middle.
local function Pixel(): number
	return 2 * math.tan(math.rad((workspace.CurrentCamera :: Camera).FieldOfView / 2)) / math.max(Theme.Over().AbsoluteSize.Y, 1)
end
Stage.Pixel = Pixel
local function OnScreen(at: Vector3): Vector2?
	-- On foot it is the walker's camera.
	local seen = workspace.CurrentCamera :: Camera
	local own = seen.CFrame:PointToObjectSpace(at)
	if own.Z > -0.2 then
		return nil
	end
	local size = Theme.Over().AbsoluteSize
	local wide = -own.Z * 2 * math.tan(math.rad(seen.FieldOfView / 2)) / math.max(size.Y, 1)
	return Vector2.new(size.X / 2 + own.X / wide, size.Y / 2 - own.Y / wide)
end
local function Way(at: Vector2): Vector3
	local size = Theme.Over().AbsoluteSize
	local pixel = Pixel()
	-- On foot the walker's, here as well.
	return (workspace.CurrentCamera :: Camera).CFrame:VectorToWorldSpace(Vector3.new((at.X - size.X / 2) * pixel, (size.Y / 2 - at.Y) * pixel, -1).Unit)
end
-- Where the pointer meets the grass.
local function Ground(at: Vector2): Vector3?
	local way = Way(at)
	if way.Y > -0.004 then
		return nil
	end
	local from = (workspace.CurrentCamera :: Camera).CFrame.Position
	local far = -from.Y / way.Y
	local place = from + way * far
	local most = Desk.Document.WIDEST
	return if math.abs(place.X) <= most and math.abs(place.Z) <= most then Vector3.new(place.X, 0, place.Z) else nil
end
local function Foot(place: Place): CFrame
	local held = moved
	local foot = Desk.Document.Foot(place)
	return if held ~= nil and held.Id == place.Id then foot.Rotation + held.At else foot
end
-- The rack under the pointer, by where its name and its box are on the screen.
local function RackAt(at: Vector2, reach: number): Place?
	local best: Place?, near = nil, reach
	for _, place in Desk.Show.Places do
		local kind = Desk.Racks.Get(place.Rack) :: any
		local foot = Foot(place)
		local low, high = OnScreen(foot.Position), OnScreen(foot.Position + Vector3.new(0, kind.Size.Y, 0))
		if low ~= nil and high ~= nil then
			local wide = math.max(kind.Size.X / 2 / ((foot.Position - (workspace.CurrentCamera :: Camera).CFrame.Position).Magnitude * Pixel()), 4)
			local x = math.max(math.abs(at.X - low.X) - wide, 0)
			local y = math.max(high.Y - 24 - at.Y, at.Y - low.Y, 0)
			local away = math.sqrt(x * x + y * y)
			if away < near then
				best, near = place, away
			end
		end
	end
	return best
end

-- Whether a point of the canvas is over the world and no panel.
function Stage.Has(at: Vector2): boolean
	return at.X >= free.X and at.Y >= free.Y and at.X < free.X + free.W and at.Y < free.Y + free.H
end

-- Lets go a firework over the world: into the rack there, or into a new tube on the grass.
function Stage.Drop(at: Vector2, work: string)
	if not Stage.Has(at) then
		return
	end
	local rack = RackAt(at, 26)
	if rack ~= nil then
		Desk.Add(rack.Id, Desk.Time(), work)
		return
	end
	local ground = Ground(at)
	if ground ~= nil then
		local group = `Drop {os.clock()}`
		Desk.AddRack("SingleTube", ground, 0, function(id)
			Desk.Add(id, Desk.Time(), work, nil, group)
		end, group)
	else
		Desk.Say("drop it on a rack or on the grass", false)
	end
end

-- --- names over the racks ------------------------------------------------------------------

-- They are labels of the window and not signs in the world: one of those has the engine keep a copy
-- of the whole editor for every frame.
local signs: { [number]: TextLabel } = {}
local layer: ScreenGui? = nil
local named = true
local function PlaceSigns()
	for _, place in Desk.Show.Places do
		local sign = signs[place.Id]
		if sign ~= nil then
			local top = Foot(place).Position + Vector3.new(0, (Desk.Racks.Get(place.Rack) :: any).Size.Y + 0.35, 0)
			local at = OnScreen(top)
			-- On foot the name of the rack that is looked at is in the line above the hand.
			sign.Visible = at ~= nil and not (Desk.Mode == "Walk" and Desk.Aimed == place.Id)
			if at ~= nil then
				sign.Position = UDim2.fromOffset(math.round(at.X) - 48, math.round(at.Y) - 8)
			end
		end
	end
end
local function Signs()
	if not named then
		return
	end
	local screen = layer
	if screen == nil then
		screen = Theme.Screen("FireworkSigns", 5)
		layer = screen
	end
	local wanted: { [number]: boolean } = {}
	for _, place in Desk.Show.Places do
		wanted[place.Id] = true
		local sign = signs[place.Id]
		if sign == nil then
			sign = Theme.Label(screen :: ScreenGui, "", { Name = "Sign", Size = UDim2.fromOffset(96, 16), TextXAlignment = Enum.TextXAlignment.Center, TextStrokeTransparency = 0.4, TextStrokeColor3 = Theme.BLACK })
			signs[place.Id] = sign
		end
		local label = sign :: TextLabel
		label.Text = place.Name
		label.TextColor3 = if Desk.Rack == place.Id then Theme.ACCENT elseif Desk.Aimed == place.Id then Theme.TEXT else Theme.MUTED
	end
	for id, sign in signs do
		if not wanted[id] then
			sign:Destroy()
			signs[id] = nil
		end
	end
	PlaceSigns()
end

local planned = true
local function replan()
	planned = true
end
-- Whether the names are shown, which are in the way of who only watches.
function Stage.Named(on: boolean)
	if named ~= on then
		named = on
		if layer ~= nil then
			(layer :: ScreenGui).Enabled = on
		end
		replan()
		Signs()
	end
end

-- A rack that is carried is a part of this client's own, as a client may not move the server's.
-- That one is out of sight meanwhile.
local carried: { Id: number, Part: BasePart, Down: boolean }? = nil
function Stage.Carry(place: Place, foot: CFrame)
	local now = carried
	if now == nil or now.Id ~= place.Id or now.Down then
		if now ~= nil then
			now.Part:Destroy()
		end
		local part = Desk.Racks.Part(Desk.Racks.Get(place.Rack) :: any, foot) :: BasePart
		part.Parent = workspace
		carried = { Id = place.Id, Part = part, Down = false }
		Desk.Lift(place.Id)
	else
		now.Part.CFrame = foot * CFrame.new(0, now.Part.Size.Y / 2, 0)
	end
end
-- Ends it. The copy stays for a moment, until the server's own part is surely back on the grass.
function Stage.PutDown()
	local now = carried
	if now ~= nil and not now.Down then
		now.Down = true
		Desk.Lift(nil)
		task.delay(0.5, function()
			if carried == now then
				carried = nil
				now.Part:Destroy()
			end
		end)
	end
end

Desk.On({ "Show", "Select", "Point", "Pick", "Mode" }, function()
	Signs()
	planned = true
end)
local extra: { Ghosts.Planned } = {}
-- What else is to be drawn as a way up, such as the shell in somebody's hand.
function Stage.Plan(shots: { Ghosts.Planned })
	extra = shots
	planned = true
end
local lookedFrom = CFrame.identity
local function Plan(from: CFrame, pixel: number)
	if not planned and (from.Position - lookedFrom.Position).Magnitude < 0.02 then
		return
	end
	planned, lookedFrom = false, from
	local shots: { Ghosts.Planned } = table.clone(extra)
	local cues = Desk.Cues()
	-- A crowd of them would hide the sky, and who only watches wants none.
	for index = 1, if named then math.min(#cues, 24) else 0 do
		local cue = cues[index]
		local mouth = Ghosts.Mouth(cue)
		if mouth ~= nil then
			table.insert(shots, { Mouth = mouth, Work = cue.Work } :: Ghosts.Planned)
		end
	end
	local feet: { { At: CFrame, Size: Vector3, Tint: Color3 } } = {}
	for _, place in Desk.Show.Places do
		if named and (place.Id == Desk.Rack or place.Id == Desk.Aimed) then
			table.insert(feet, {
				At = Foot(place),
				Size = (Desk.Racks.Get(place.Rack) :: any).Size,
				Tint = if place.Id == Desk.Rack then Color3.new(1, 0.2, 0.01) else Color3.new(0.3, 0.3, 0.32),
			})
		end
	end
	Ghosts.Plan(from.Position, pixel, shots, feet)
end

-- --- the pointer ---------------------------------------------------------------------------

local function DragRack(place: Place, start: Vector2)
	local begun = false
	local from = Ground(start)
	Theme.Drag(function(at)
		if not begun and (at - start).Magnitude < 5 then
			return
		end
		local to = Ground(at)
		if from == nil or to == nil then
			return
		end
		begun = true
		local target = Vector3.new(place.X, 0, place.Z) + to - from
		if Desk.Snap and not UserInputService:IsKeyDown(Enum.KeyCode.LeftAlt) then
			target = Vector3.new(math.round(target.X * 2) / 2, 0, math.round(target.Z * 2) / 2)
		end
		moved = { Id = place.Id, At = target }
		Stage.Carry(place, Foot(place))
		Signs()
		planned = true
	end, function(_, kept)
		local held = moved
		if begun and held ~= nil and kept then
			Desk.Ask({ Op = "SetPlace", Id = place.Id, X = held.At.X, Z = held.At.Z })
			Stage.PutDown()
			task.delay(0.5, function()
				if moved == held then
					moved = nil
					Desk.Tell("Mode")
				end
			end)
		elseif held ~= nil then
			moved = nil
			Stage.Carry(place, Foot(place))
			Stage.PutDown()
			Desk.Tell("Mode")
		end
	end)
end

local function Press(input: InputObject, processed: boolean)
	if Desk.Mode ~= "Fly" or processed or Theme.IsDragging() then
		return
	end
	local at = Theme.Pointer(input)
	if input.UserInputType == Enum.UserInputType.MouseButton1 and Stage.Has(at) then
		local kind = placing
		if kind ~= nil then
			local ground = Ground(at)
			if ground ~= nil then
				placing = nil
				Desk.AddRack(kind, ground, 0)
				Desk.Tell("Mode")
			end
			return
		end
		local rack = RackAt(at, 8)
		if rack ~= nil then
			Desk.SelectRack(rack.Id)
			DragRack(rack, at)
		else
			Desk.Select({})
		end
	elseif input.KeyCode == Enum.KeyCode.Escape and placing ~= nil then
		placing = nil
		Desk.Tell("Mode")
	end
end

local FLY: { [Enum_KeyCode]: Vector3 } = {
	[Enum.KeyCode.W] = Vector3.new(0, 0, -1),
	[Enum.KeyCode.S] = Vector3.new(0, 0, 1),
	[Enum.KeyCode.A] = Vector3.new(-1, 0, 0),
	[Enum.KeyCode.D] = Vector3.new(1, 0, 0),
	[Enum.KeyCode.E] = Vector3.new(0, 1, 0),
	[Enum.KeyCode.Q] = Vector3.new(0, -1, 0),
}
local function Fly(delta: number)
	local look = CFrame.Angles(0, turn, 0) * CFrame.Angles(tilt, 0, 0)
	local way = Vector3.zero
	local typing = UserInputService:GetFocusedTextBox() ~= nil or UserInputService:IsKeyDown(Enum.KeyCode.LeftControl)
	if not typing then
		for key, along in FLY do
			if UserInputService:IsKeyDown(key) then
				way += along
			end
		end
	end
	local fast = if UserInputService:IsKeyDown(Enum.KeyCode.LeftShift) then 60 else 20
	local wish = if way.Magnitude > 0 then look:VectorToWorldSpace(way.Unit) * fast else Vector3.zero
	-- It gathers speed and comes to rest, in about a tenth of a second.
	flown = flown:Lerp(wish, 1 - math.exp(-14 * delta))
	if flown.Magnitude < 0.01 then
		flown = Vector3.zero
	end
	eye += flown * delta
	eye = Vector3.new(math.clamp(eye.X, -700, 700), math.clamp(eye.Y, 0.4, 500), math.clamp(eye.Z, -700, 700))
	-- What one looks at is in the middle of what the panels leave free, not of the window.
	local size = Theme.Over().AbsoluteSize
	local pixel = Pixel()
	local down = math.atan((size.Y / 2 - (free.Y + free.H / 2)) * pixel)
	local aside = math.atan((size.X / 2 - (free.X + free.W / 2)) * pixel)
	camera.CFrame = CFrame.new(eye) * CFrame.Angles(0, turn - aside, 0) * CFrame.Angles(tilt - down, 0, 0)
end

-- `view` is where a picture wants the camera, which then stays there.
function Stage.Build(view: CFrame?, lens: number?)
	camera = Theme.Make("Camera", workspace, { Name = "Viewer", FieldOfView = lens or 58, FarPlaneZ = 2400, CameraType = Enum.CameraType.Scriptable })
	workspace.CurrentCamera = camera
	Stand(view or VIEWS[1])
	UserInputService.InputBegan:Connect(Press)
	local looking = false
	UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
		if input.UserInputType == Enum.UserInputType.MouseButton2 and not processed and Desk.Mode == "Fly" and Stage.Has(Theme.Pointer()) then
			looking = true
			UserInputService.MouseBehavior = Enum.MouseBehavior.LockCurrentPosition
		end
	end)
	UserInputService.InputEnded:Connect(function(input: InputObject)
		if input.UserInputType == Enum.UserInputType.MouseButton2 and looking then
			looking = false
			UserInputService.MouseBehavior = Enum.MouseBehavior.Default
		end
	end)
	UserInputService.InputChanged:Connect(function(input: InputObject, processed: boolean)
		if Desk.Mode ~= "Fly" then
			return
		end
		if input.UserInputType == Enum.UserInputType.MouseMovement then
			if looking then
				turn -= input.Delta.X * 0.0035
				tilt = math.clamp(tilt - input.Delta.Y * 0.0035, -1.5, 1.5)
			elseif not Theme.IsDragging() then
				local at = Theme.Pointer()
				local rack = if Stage.Has(at) then RackAt(at, 8) else nil
				Desk.Aim(if rack ~= nil then rack.Id else nil)
			end
		elseif input.UserInputType == Enum.UserInputType.MouseWheel and not processed and Stage.Has(Theme.Pointer()) then
			-- Towards what the pointer is at.
			local to = eye + Way(Theme.Pointer()) * input.Position.Z * 4
			eye = Vector3.new(to.X, math.max(to.Y, 0.4), to.Z)
		end
	end)
	-- After whatever walks has moved the camera.
	local from, space = CFrame.identity, Vector2.zero
	RunService.RenderStepped:Connect(function(delta: number)
		if Desk.Mode == "Fly" then
			Fly(math.min(delta, 0.1))
		end
		local seen = workspace.CurrentCamera :: Camera
		local size = Theme.Over().AbsoluteSize
		if named and (seen.CFrame ~= from or size ~= space) then
			PlaceSigns()
		end
		from, space = seen.CFrame, size
		local pixel = 2 * math.tan(math.rad(seen.FieldOfView / 2)) / math.max(Theme.Over().AbsoluteSize.Y, 1)
		Ghosts.Step(from.Position, pixel)
		Plan(from, pixel)
	end)
end

return Stage
