--!strict
-- The outside of the KESTREL R4: shell, glass of the doors and the tail, lamps, wheels and what hangs below.
--
--     local body = Body.new(workspace)
--     body:Step(state, seconds) -- each tick, in the same beat as the car
--     body:Draw(state, seconds) -- each frame
--
-- The windscreen is an open hole: `Shape.Windscreen` and `Shape.WindscreenOpening` say where.

local Build = require(script.Parent.Build)
local Mesher = require(script.Parent.Mesher)
local Contact = require(script.Parent.Contact)
local Fittings = require(script.Parent.Fittings)
local Lens = require(script.Parent.Lens)
local Paint = require(script.Parent.Paint)
local Shape = require(script.Parent.Shape)
local Track = require(script.Parent.Parent.RallyTrack.Track)
local Types = require(script.Parent.Parent.RallyShared.Types)
local WheelMeshes = require(script.Parent.Wheel)
local Woods = require(script.Parent.Woods)
local Ask = require(script.Parent.Parent.RallyShared.Ask)

local Body = {}
Body.__index = Body

type Piece = { Part: MeshPart, Offset: CFrame }
type Corner = {
	Turning: { Piece },
	Steering: { Piece },
	Side: number,
	Tyre: MeshPart,
	Rings: { MeshPart }, -- what gives way to rings, or shows them, while the wheel turns fast
	Caked: number, -- how much mud the tyre carries, 0 to 1
}
export type Body = typeof(setmetatable(
	{} :: {
		Model: Model,
		Pieces: { Piece },
		Corners: { Corner },
		Wetted: { MeshPart }, -- parts whose water moves
		Spokes: { { MeshPart } },
		Lit: { MeshPart },
		Head: { SpotLight },
		Aerial: MeshPart,
		Thick: number, -- how many times thicker than it is the aerial is drawn
		Stop: PointLight,
		Reverse: PointLight,
		Flow: number,
		Brake: number,
		Resets: number,
		Contact: Contact.Contact, -- shadow and pressed ground
		Dirt: number,
		Woods: Woods.Woods?, -- what the paint mirrors
		Lens: Lens.Lens,
		Told: { [string]: number }, -- the last value each shader number was given
	},
	Body
))

-- How long the eye, or a camera, gathers light for one picture. It decides from which speed spokes are a blur.
local SHUTTER = 1 / 80

local STRIDE = 84

-- How far the wheels sink onto their flattened tyres. 0 leaves them round.
local SQUASH = WheelMeshes.Squash

-- What marks the road leaves parts with this tag alone.
local TAG = "RallyCar"

-- What traced light takes for the colour of the parts whose shader is told new numbers while the car drives: the mean
-- over the part's six sides, livery and dirt included, in linear light. The engine finds a shader's mean itself by
-- drawing the whole mesh six times, but does so again for every new number. As a solid cutout the part shows its own
-- colour to the rays instead, and the picture stays the shader's. The glass must not have this: rays would take a pane
-- that is nearly solid for a wall and the cabin would go dark. It is a small mesh of its own, so its means are cheap.
local MEAN: { [string]: Color3 } = {
	Paint = Color3.new(0.44, 0.37, 0.33),
	Bright = Color3.new(0.18, 0.15, 0.14),
	Rim = Color3.new(0.32, 0.21, 0.07),
	Blur = Color3.new(0.32, 0.21, 0.07),
	Tyre = Color3.new(0.03, 0.028, 0.026),
	Tread = Color3.new(0.03, 0.028, 0.026),
}

-- Dirt at the start, and what a run through the verge brings it to. Rain takes that off again in about a minute.
local DIRT, FILTHY = 0.7, 1.05

-- A finished mesh as a part. Its box is the part's size, so nothing is stretched, and the offset puts it back.
local function Publish(model: Model, name: string, mesh: Mesher.Mesher, shader: string): Piece
	local count = #mesh.Positions
	local low, high = mesh.Positions[1], mesh.Positions[1]
	local vertices = buffer.create(count * STRIDE)
	local write = buffer.writef32
	local free = mesh.Free
	for index = 1, count do
		local at, normal, finish = mesh.Positions[index], mesh.Normals[index], mesh.Finishes[index]
		low = vector.min(low, at) :: any
		high = vector.max(high, at) :: any
		local base = (index - 1) * STRIDE
		local colour = finish.Colour
		write(vertices, base, at.x)
		write(vertices, base + 4, at.y)
		write(vertices, base + 8, at.z)
		write(vertices, base + 12, normal.x)
		write(vertices, base + 16, normal.y)
		write(vertices, base + 20, normal.z)
		write(vertices, base + 24, colour.R)
		write(vertices, base + 28, colour.G)
		write(vertices, base + 32, colour.B)
		write(vertices, base + 36, finish.Kind or 0)
		write(vertices, base + 40, finish.Roughness or 0.6)
		write(vertices, base + 44, finish.Metalness or 0)
		write(vertices, base + 48, finish.Mud or 0)
		write(vertices, base + 52, math.min(finish.Occlusion or 1, if free then free[index] else 1))
		write(vertices, base + 56, at.x)
		write(vertices, base + 60, at.y)
		write(vertices, base + 64, at.z)
		write(vertices, base + 68, normal.x)
		write(vertices, base + 72, normal.y)
		write(vertices, base + 76, normal.z)
	end
	local indices = buffer.create(#mesh.Triangles * 4)
	for index, vertex in mesh.Triangles do
		buffer.writeu32(indices, (index - 1) * 4, vertex)
	end
	local shape = Instance.new("EditableMesh")
	shape.Name = name .. "Mesh"
	shape.Parent = model
	assert(
		shape:SetGeometryFromBuffer({
			VertexCount = count,
			Stride = STRIDE,
			IndexFormat = "u32",
			Position = 0,
			Normal = 12,
			Attribute0 = 24,
			Attribute1 = 40,
			Attribute2 = 56,
			Attribute3 = 68,
		}, vertices, indices),
		name .. ": the geometry was refused"
	)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.AutoLodEnabled = false
	part:AddTag(TAG)
	part.MeshId = shape.ContentId
	part.Size = high - low
	part.Color = MEAN[name] or Color3.new(1, 1, 1)
	if MEAN[name] then
		part.AlphaMode = Enum.AlphaMode.Transparency
	end
	local material = Instance.new("Material")
	material.Shader = shader
	material.Parent = part
	part.Parent = model
	local middle = (low + high) / 2
	return { Part = part, Offset = CFrame.new(middle.x, middle.y, middle.z) }
end

-- Runs jobs side by side and returns when all are through. The engine takes every mesh handed in during one tick
-- together, so nine meshes cost one wait and not nine, and while a world loads a tick is long.
local function Together(jobs: { () -> () })
	local left = #jobs
	local failure: string? = nil
	for _, job in jobs do
		task.spawn(function()
			local fine, why = pcall(job)
			if not fine then
				failure = failure or tostring(why)
			end
			left -= 1
		end)
	end
	while left > 0 do
		task.wait()
	end
	if failure then
		error(failure, 0)
	end
end

local function Shader(parent: Instance, name: string, source: string)
	if parent:FindFirstChild(name) ~= nil then
		return
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = source
	shader.Parent = parent
	Ask(parent, name)
end

-- Puts the car's shaders under `parent`, once. Called ahead of `new`, they are compiled with those of the other libraries.
function Body.Warm(parent: Instance)
	Shader(parent, Paint.Solid, Paint.SolidSource)
	Shader(parent, Paint.Glass, Paint.GlassSource)
	Lens.Install()
end

function Body.new(parent: Instance): Body
	local model = Instance.new("Model")
	model.Name = "KestrelR4"
	Body.Warm(parent)
	model.Parent = parent

	local pieces: { Piece } = {}
	local wetted: { MeshPart } = {}
	local lit: { MeshPart } = {}
	local parts: { [string]: Piece } = {}
	local shell, wheels = Build.Meshes(), WheelMeshes.Meshes()
	local jobs: { () -> () } = {}
	for _, meshes in { shell :: { [string]: Mesher.Mesher }, wheels :: any } do
		for name, mesh in meshes do
			table.insert(jobs, function()
				parts[name] = Publish(model, name, mesh, if name == "Glass" then Paint.Glass else Paint.Solid)
			end)
		end
	end
	local rod, foot, way = Fittings.Aerial()
	table.insert(jobs, function()
		parts.Aerial = Publish(model, "Aerial", rod, Paint.Solid)
	end)
	Together(jobs)
	local aerial = parts.Aerial
	aerial.Part.CastShadow = false
	aerial.Offset = CFrame.new(foot.x, foot.y, foot.z) * CFrame.Angles(math.atan2(way.z, way.y), 0, 0) * aerial.Offset
	table.insert(pieces, aerial)

	for name in shell do
		local glass = name == "Glass"
		local piece = parts[name]
		if glass then
			piece.Part.Transparency = 0.02
			piece.Part.CastShadow = false
		end
		if name ~= "Trim" then
			table.insert(wetted, piece.Part)
		end
		if name == "Bright" then
			table.insert(lit, piece.Part)
		end
		table.insert(pieces, piece)
	end

	local corners: { Corner } = {}
	local spokes: { { MeshPart } } = {}
	for index = 1, 4 do
		local corner: any = { Turning = {}, Steering = {}, Side = if index % 2 == 0 then 1 else -1, Caked = 0, Rings = {} }
		for name in wheels do
			-- The four wheels are the same meshes: the first takes the parts as made, the rest wear copies.
			local piece = parts[name]
			if index > 1 then
				local copy = parts[name].Part:Clone() :: MeshPart
				copy.Parent = model
				piece = { Part = copy, Offset = parts[name].Offset }
			end
			table.insert(if name == "Brake" or name == "Tread" then corner.Steering else corner.Turning, piece)
			if name == "Rim" or name == "Blur" then
				local list = spokes[index] or {}
				spokes[index] = list
				table.insert(list, piece.Part)
			end
			if name == "Tyre" or name == "Tread" or name == "Hub" then
				table.insert(corner.Rings, piece.Part)
			end
			if name == "Blur" or name == "Tread" then
				piece.Part.CastShadow = false
			elseif name == "Tyre" then
				corner.Tyre = piece.Part
			end
		end
		corners[index] = corner
	end

	-- An invisible point of the car that carries a light or a mark.
	local function Mount(name: string, at: CFrame): Part
		local mount = Instance.new("Part")
		mount.Name = name
		mount.Anchored = true
		mount.CanCollide = false
		mount.CanQuery = false
		mount.CanTouch = false
		mount.CastShadow = false
		mount.Transparency = 1
		mount.Size = Vector3.new(0.05, 0.05, 0.05)
		mount.Parent = model
		table.insert(pieces, { Part = mount :: any, Offset = at })
		return mount
	end
	local head: { SpotLight } = {}
	-- The engine fades a cone only at its very rim, so one alone cuts a sign in two with a hard line. A narrow and a wide
	-- one share the brightness of each lamp: `Angle` in degrees, `Brightness` together 5.
	local beams = { { Angle = 36, Brightness = 3.25 }, { Angle = 140, Brightness = 1.75 } }
	for _, side in { -1, 1 } do
		local mount = Mount("HeadLamp", CFrame.new(side * 0.42, 0.66, -2.12) * CFrame.Angles(math.rad(-5), 0, 0))
		for _, beam in beams do
			local light = Instance.new("SpotLight")
			light.Face = Enum.NormalId.Front
			light.Angle = beam.Angle
			light.Range = 34
			light.Brightness = beam.Brightness
			light.Color = Color3.fromRGB(255, 236, 206)
			light.Shadows = false
			light.Parent = mount
			table.insert(head, light)
		end
	end
	-- So far behind the tail that it lights the road and the rain there, and the panel only faintly and evenly.
	local rear = Mount("RearLamp", CFrame.new(0, 0.7, 2.9))
	local stop = Instance.new("PointLight")
	stop.Color = Color3.fromRGB(255, 40, 24)
	stop.Range = 6
	stop.Brightness = 0
	stop.Shadows = false
	stop.Parent = rear
	local reverse = Instance.new("PointLight")
	reverse.Color = Color3.fromRGB(255, 244, 226)
	reverse.Range = 7
	reverse.Brightness = 0
	reverse.Shadows = false
	reverse.Parent = rear

	local holder = Mount("Under", CFrame.identity)

	return setmetatable({
		Model = model,
		Pieces = pieces,
		Corners = corners,
		Wetted = wetted,
		Spokes = spokes,
		Lit = lit,
		Head = head,
		Aerial = aerial.Part,
		Thick = 1,
		Stop = stop,
		Reverse = reverse,
		Flow = 0,
		Brake = 0,
		Resets = -1,
		Contact = Contact.new(model, holder, TAG),
		Dirt = DIRT,
		Woods = nil :: Woods.Woods?,
		Lens = Lens.new(),
		Told = {},
	}, Body)
end

-- Tells the paint and the panes what wood stands round the car. The places are linear in the world, so the mirrored trees go
-- by smoothly between two ticks too.
local function Mirrored(self: Body, state: Types.CarState, dt: number)
	local woods = Woods.Look(state, if state.Resets == self.Resets then self.Woods else nil, dt)
	self.Woods = woods
	for _, part in self.Wetted do
		part:SetMaterialParameter("woodBack", woods.Back)
		part:SetMaterialParameter("woodFore", woods.Fore)
		part:SetMaterialParameter("woodPlace", woods.Place)
	end
end

-- Gives some parts' shader a number, but only when it has changed enough to be seen.
local function Tell(self: Body, key: string, parts: { MeshPart }, name: string, value: number, enough: number)
	local last = self.Told[key]
	if last ~= nil and math.abs(last - value) < enough then
		return
	end
	self.Told[key] = value
	for _, part in parts do
		part:SetMaterialParameter(name, value)
	end
end

-- Mud on tyres and body, and what the car does to the ground under it.
local function Ground(self: Body, state: Types.CarState, dt: number)
	local fresh = state.Resets ~= self.Resets
	local soft, sinks = 0, {}
	for index, corner in self.Corners do
		local wheel = state.Wheels[index]
		local sink = if not wheel.Grounded or wheel.Surface == "Asphalt" then 0 elseif wheel.Surface == "Grass" then 1 else 0.45
		soft += sink / 4
		sinks[index] = sink
		-- Half a turn is enough to cover a tyre. On the tar it is thrown off within some seconds of driving.
		local rolls = math.min(math.abs(wheel.SpinSpeed) / 20, 1)
		local rate = if sink > 0 then 2.5 * rolls else 0.22 * rolls
		corner.Caked = if fresh then 0 else corner.Caked + (sink - corner.Caked) * (1 - math.exp(-dt * rate))
		Tell(self, "caked" .. index, corner.Rings, "caked", math.round(corner.Caked * 8) / 8, 0.01)
	end
	self.Contact:Step(state, sinks)

	local driven = math.min(math.abs(state.Speed) / 15, 1)
	if fresh then
		self.Dirt = DIRT
	elseif soft > 0 then
		self.Dirt += (FILTHY - self.Dirt) * (1 - math.exp(-dt * 0.35 * soft * driven))
	else
		self.Dirt += (DIRT - self.Dirt) * (1 - math.exp(-dt / 40))
	end
	Tell(self, "dirt", self.Wetted, "dirt", math.round(self.Dirt * 25) / 25, 0.01)
end

function Body.Step(self: Body, state: Types.CarState, dt: number)
	local frame = state.Frame
	Ground(self, state, dt)
	Mirrored(self, state, dt)
	for _, piece in self.Pieces do
		piece.Part.CFrame = frame * piece.Offset
	end
	for index, corner in self.Corners do
		local wheel = state.Wheels[index]
		-- The meshes face right; a left wheel is the same one turned about, so it rolls the other way in its own frame.
		local hub = if corner.Side > 0 then wheel.Frame else wheel.Frame * CFrame.Angles(0, math.pi, 0)
		if wheel.Grounded and wheel.Surface == "Asphalt" then
			hub -= Vector3.new(0, SQUASH, 0)
		end
		for _, piece in corner.Steering do
			piece.Part.CFrame = hub * piece.Offset
		end
		local turned = hub * CFrame.Angles(-wheel.Spin * corner.Side, 0, 0)
		for _, piece in corner.Turning do
			piece.Part.CFrame = turned * piece.Offset
		end
		Tell(self, "turning" .. index, self.Spokes[index], "turning", math.min(math.abs(wheel.SpinSpeed) * SHUTTER, 2), 0.01)
		Tell(self, "rings" .. index, corner.Rings, "turning", math.min(math.abs(wheel.SpinSpeed) * SHUTTER, 0.6), 0.01)
	end

	-- Air drags the water back over the body; gravity alone does it when the car stands.
	local wind = Shape.Smooth(3, 26, math.abs(state.Speed))
	self.Flow = (self.Flow + (0.012 + 0.5 * wind) * dt) % 64
	Tell(self, "flow", self.Wetted, "flow", self.Flow, 0)
	Tell(self, "wind", self.Wetted, "wind", wind, 0.004)

	-- A bulb warms and cools in a tenth of a second.
	local braking = if state.Brake > 0.02 or state.Handbrake then 1 else 0
	self.Brake = if state.Resets ~= self.Resets then braking else self.Brake + (braking - self.Brake) * (1 - math.exp(-dt * 16))
	self.Resets = state.Resets
	Tell(self, "brake", self.Lit, "brake", self.Brake, 0.01)
	local backing = if state.Gear < 0 then 1 else 0
	Tell(self, "reverse", self.Lit, "reverse", backing, 0.01)
	-- By day a lamp hardly lights what is round it.
	local glow = math.round(self.Brake * 20) / 20 * 0.25
	if self.Stop.Brightness ~= glow then
		self.Stop.Brightness = glow
	end
	if self.Reverse.Brightness ~= backing * 2 then
		self.Reverse.Brightness = backing * 2
	end
end

-- A rod thinner than a pixel breaks into dashes. So it is drawn at least this many pixels of the window thick at its foot, and
-- paler by as much. The upscaled frame is drawn at two thirds of the window, and the tip is a fifth thinner than the foot.
local ROD_PIXELS = 2

local function Thicken(self: Body, camera: Camera)
	local high = camera.ViewportSize.Y
	if high < 1 then
		return
	end
	local far = (camera.CFrame.Position - self.Aerial.Position).Magnitude
	local pixel = 2 * far * math.tan(math.rad(camera.FieldOfView) / 2) / high
	local thick = math.clamp(ROD_PIXELS * pixel / (2 * Fittings.AerialRadius), 1, 8)
	if math.abs(thick - self.Thick) > 0.04 * self.Thick then
		local size = self.Aerial.Size
		self.Aerial.Size = Vector3.new(size.X / self.Thick * thick, size.Y, size.Z / self.Thick * thick)
		self.Aerial.Color = Color3.new(1 / thick, 1, 1)
		self.Thick = thick
	end
end

-- Each frame: tells the road where the car is drawn, which lies between its last two ticks, for the tail's mirror in it, and
-- keeps the aerial in sight.
function Body.Draw(self: Body, state: Types.CarState, seconds: number)
	local shell = self.Pieces[1]
	local frame = shell.Part:GetRenderCFrame() * shell.Offset:Inverse()
	Track.Tail(frame, self.Brake)
	self.Lens:Draw(state, frame, seconds)
	local camera = workspace.CurrentCamera :: Camera?
	if camera ~= nil then
		Thicken(self, camera)
	end
end

return Body
