--!strict
-- What floats: a red bag, sheets of paper, a pen, a glove, a roll of tape, the picture that is
-- caught, and dust. Each has a drift and a slow turn of its own, worked out from the seconds
-- of the shot alone. Two shots follow each other here with things in other places, and the
-- engine blends a part from where it was a tick ago, so each shot has things of its own.
local Kit = require(script.Parent.Parent.DerelictKit) :: any
local Forms = require(script.Parent.Forms)
local Papers = require(script.Parent.Papers)
local Plan = require(script.Parent.Plan)

local Shape, Greeble, Mark = Kit.Shape, Kit.Greeble, Kit.Mark
local v = Vector3.new

-- Where a thing is at second 0 of a shot, what it covers in a second, the axis it turns
-- about and the degrees a second.
type Drift = { At: CFrame, Go: Vector3, Axis: Vector3, Turn: number }
type Thing = { Shot: number, Parts: { [BasePart]: CFrame }, Drift: Drift }

local Adrift = {}

local things: { Thing } = {}
local home = CFrame.identity
local photo: MeshPart? = nil
local dust: Material? = nil
-- The shot whose things are shown.
local dressed: number? = nil

local function turned(x: number, y: number, z: number, pitch: number, yaw: number, roll: number): CFrame
	return CFrame.new(x, y, z) * CFrame.Angles(math.rad(pitch), math.rad(yaw), math.rad(roll))
end

local function add(parent: Instance, parts: { BasePart }, drifts: { [number]: Drift })
	local first = true
	for shot, drift in drifts do
		local own: { BasePart } = if first then parts else Kit.Copy(parts, parent, CFrame.identity, CFrame.identity)
		first = false
		local kept: { [BasePart]: CFrame } = {}
		for _, part in own do
			kept[part] = part.CFrame
			part.Parent = parent
		end
		table.insert(things, { Shot = shot, Parts = kept, Drift = drift })
	end
end

local function placed(parent: Instance, batch: any, name: string, tints: { [string]: Color3 }?): { BasePart }
	local list = {}
	for surface, part in Kit.Place(batch, parent, CFrame.identity, { Name = name }) do
		if tints ~= nil and tints[surface] ~= nil then
			Kit.Apply(part, surface, { Tint = tints[surface] })
		end
		table.insert(list, part)
	end
	return list
end

local function bag(parent: Instance): { BasePart }
	local body, trim = Kit.Batch(1, 31), Kit.Batch(1, 32)
	local radius, long = 0.15, 0.56
	local straps = { -0.13, 0.13 }
	Forms.Duffel(body, "Cloth", CFrame.identity, radius, long, straps)
	for _, x in straps do
		-- Webbing round the bag, up into two loops that meet in a handle.
		local ring: { Vector3 } = {}
		for step = 0, 28 do
			local angle = step / 28 * math.pi * 2
			table.insert(ring, v(x, math.sin(angle) * (radius - 0.012), math.cos(angle) * (radius - 0.012)))
		end
		for step = 1, 28 do
			local a, b = ring[step], ring[step + 1]
			local out = v(0, (a.Y + b.Y) / 2, (a.Z + b.Z) / 2).Unit
			local frame = CFrame.fromMatrix((a + b) / 2 + out * 0.002, Vector3.xAxis, out, Vector3.xAxis:Cross(out))
			Shape.Box(trim, "Cloth", frame, v(0.045, 0.006, (b - a).Magnitude * 1.12), 0.0015)
		end
		for side = -1, 1, 2 do
			local line = { v(x, radius * 0.86, side * 0.07), v(x * 0.9, radius + 0.045, side * 0.06), v(x * 0.62, radius + 0.085, side * 0.028), v(x * 0.35, radius + 0.098, side * 0.012) }
			Shape.Cable(trim, "Cloth", line, 0.008, 0)
		end
	end
	Shape.Cylinder(body, "Cloth", CFrame.new(0, radius + 0.1, 0) * CFrame.Angles(0, 0, math.pi / 2), 0.021, 0.14, { Bevel = 0.008 })
	-- The patch and its loop on the end that the camera sees.
	for _, x in { -1, 1 } do
		local face = Shape.FlatPatch(CFrame.fromMatrix(v(x * (long / 2 + 0.012), 0, 0), v(0, 0, -x), Vector3.yAxis, v(x, 0, 0)), 0.2, 0.2)
		Shape.Plate(trim, "Cloth", face, 0.03, 0.082, 0.17, 0.118, 0.007, 0.002)
	end
	local list = placed(parent, body, "Bag", { Cloth = Color3.fromRGB(186, 28, 34) })
	for _, part in placed(parent, trim, "BagTrim", { Cloth = Color3.fromRGB(44, 46, 48) }) do
		table.insert(list, part)
	end
	local marks = Kit.Batch(1, 33)
	local side = Shape.FlatPatch(CFrame.new(0, 0.02, radius + 0.004) * CFrame.Angles(math.rad(-6), 0, 0), 0.24, 0.14)
	Mark.Text(marks, side, 0.12, 0.07, "K-9", { Height = 0.05, Ink = "InkWhite" })
	for _, part in placed(parent, marks, "BagMark") do
		table.insert(list, part)
	end
	local tag = Papers.Sheet("Tag", 0.085, 0.004)
	tag.CFrame = turned(0.185, -0.03, radius + 0.012, -8, 6, -84)
	table.insert(list, tag)
	return list
end

local function pen(parent: Instance): { BasePart }
	local batch = Kit.Batch(1, 41)
	Kit.Piece(batch)
	Shape.Cylinder(batch, "Orange", CFrame.identity, 0.0042, 0.12, { Bevel = 0.0008, Sides = 8 })
	Shape.Cylinder(batch, "Black", CFrame.new(0, 0.066, 0), 0.0045, 0.014, { Bevel = 0.001, Sides = 10 })
	Shape.Cylinder(batch, "Aluminium", CFrame.new(0, -0.067, 0) * CFrame.Angles(math.pi, 0, 0), 0.0042, 0.015, { Top = 0.0008, Bevel = 0.0004, Sides = 10 })
	Shape.Box(batch, "Aluminium", CFrame.new(0.006, 0.045, 0), v(0.0018, 0.045, 0.004), 0.0005)
	return placed(parent, batch, "Pen")
end

local function tape(parent: Instance): { BasePart }
	local batch = Kit.Batch(1, 42)
	Kit.Piece(batch)
	Shape.Lathe(batch, "Rubber", CFrame.identity, Shape.BevelledOutline({
		Vector2.new(0.028, -0.012), Vector2.new(0.05, -0.012), Vector2.new(0.05, 0.012), Vector2.new(0.028, 0.012),
	}, 0.0015, true), 32)
	return placed(parent, batch, "TapeRoll")
end

-- An inner glove, empty and a little curled.
local function glove(parent: Instance): { BasePart }
	local batch = Kit.Batch(1, 43)
	Kit.Piece(batch)
	Shape.Box(batch, "Cloth", CFrame.new(0, 0, 0), v(0.09, 0.1, 0.032), 0.014)
	Shape.Cylinder(batch, "Rubber", CFrame.new(0, -0.085, 0), 0.038, 0.075, { Top = 0.034, Bevel = 0.006 })
	for finger = 0, 3 do
		local root = CFrame.new(-0.033 + finger * 0.022, 0.045, 0) * CFrame.Angles(math.rad(18 + finger * 9), 0, math.rad(7 - finger * 5))
		Shape.Tank(batch, "Cloth", root * CFrame.new(0, 0.02, 0), 0.0115, 0.052, 10)
		Shape.Tank(batch, "Cloth", root * CFrame.new(0, 0.038, 0) * CFrame.Angles(math.rad(34 + finger * 6), 0, 0) * CFrame.new(0, 0.018, 0), 0.0105, 0.046, 10)
	end
	Shape.Tank(batch, "Cloth", CFrame.new(-0.048, 0.0, 0.01) * CFrame.Angles(math.rad(20), 0, math.rad(46)) * CFrame.new(0, 0.022, 0), 0.0125, 0.066, 10)
	return placed(parent, batch, "InnerGlove", { Cloth = Color3.fromRGB(150, 152, 150) })
end

-- Dust ------------------------------------------------------------------------------------

local MOTES = [[
#pragma parameter float clock = 0
#pragma parameter vec3 home = 0, 0, 0
const vec3 SUN = vec3(@SUN);

void Vertex(inout VertexInput v) {
	vec4 seed = v.Attribute[0];
	vec3 way = (seed.xyz - 0.5) * 0.034;
	vec3 sway = sin(clock * (0.25 + seed.yzx * 0.6) + seed.zxy * 40.0) * 0.012;
	v.Position += way * clock + sway;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition - home;
	vec2 hit = p.yz + SUN.yz / SUN.x * (@WALL - p.x);
	float along = abs(mod(hit.y - @MIDDLE + 0.5 * @BAY, @BAY) - 0.5 * @BAY);
	float lit = step(abs(hit.x - @HIGH), @TALL) * step(along, @LONG);
	if (lit < 0.5) discard;
	o.Albedo = vec3(0.4);
	o.Roughness = 1.0;
	o.Emissive = vec3(1.0, 0.93, 0.8) * (1.2 + 7.0 * i.Attributes[0].w * i.Attributes[0].w);
}
]]

local function motes(parent: Instance, origin: CFrame)
	local random = Random.new(77)
	local count = 2600
	local low, high = v(-1.1, 0.1, -10), v(Plan.Half, 2.3, 3)
	local stride = 40
	-- Two vertices more than the motes have: the corners of the box, which no triangle uses, so
	-- that size and place of the part are known.
	local vertices, indices = buffer.create((count * 4 + 2) * stride), buffer.create(count * 12 * 4)
	for mote = 0, count - 1 do
		-- Most of them near the camera's path.
		local at = v(
			random:NextNumber(low.X, high.X),
			random:NextNumber(low.Y, high.Y),
			high.Z - (high.Z - low.Z) * random:NextNumber() ^ 1.6
		)
		local size = 0.0005 + 0.0011 * random:NextNumber() ^ 3
		local seed = { random:NextNumber(), random:NextNumber(), random:NextNumber(), random:NextNumber() }
		for corner = 0, 3 do
			local offset = (mote * 4 + corner) * stride
			local out = v(if corner % 2 == 0 then 1 else -1, if corner < 2 then 1 else -1, if corner == 0 or corner == 3 then 1 else -1)
			local place = at + out * size
			for index, value in { place.X, place.Y, place.Z, out.X * 0.577, out.Y * 0.577, out.Z * 0.577, seed[1], seed[2], seed[3], seed[4] } do
				buffer.writef32(vertices, offset + (index - 1) * 4, value)
			end
		end
		for index, corner in { 0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2 } do
			buffer.writeu32(indices, (mote * 12 + index - 1) * 4, mote * 4 + corner)
		end
	end
	for index, corner in { low, high } do
		for axis, value in { corner.X, corner.Y, corner.Z } do
			buffer.writef32(vertices, (count * 4 + index - 1) * stride + (axis - 1) * 4, value)
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "Dust"
	assert(mesh:SetGeometryFromBuffer({ VertexCount = count * 4 + 2, IndexFormat = "u32", Stride = stride, Position = 0, Normal = 12, Attribute0 = 24 }, vertices, indices), "Dust: the geometry was refused")
	local shader = Instance.new("ShaderScript")
	shader.Name = "DerelictMotes"
	local sun = Plan.Sun
	shader.Source = string.gsub(MOTES, "@(%u+)", {
		SUN = string.format("%.5f, %.5f, %.5f", sun.X, sun.Y, sun.Z),
		WALL = string.format("%.4f", Plan.Half),
		MIDDLE = string.format("%.4f", Plan.Middle(0)),
		BAY = string.format("%.4f", Plan.Bay),
		HIGH = string.format("%.4f", Plan.WindowY),
		TALL = string.format("%.4f", Plan.WindowHigh / 2 - 0.04),
		LONG = string.format("%.4f", Plan.WindowWide / 2 - 0.02),
	})
	shader.Parent = parent
	local material = Instance.new("Material")
	material.Name = "DerelictMotes"
	material.Shader = shader.Name
	material:SetMaterialParameter("home", origin.Position)
	material.Parent = parent
	dust = material
	local part = Instance.new("MeshPart")
	part.Name = "Dust"
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow = false, false, false, false
	part.MeshId = mesh.ContentId
	part.Size = high - low
	part.CFrame = origin * CFrame.new((high + low) / 2)
	part.EmissiveStrength = 1
	part.EmissiveTint = Color3.new(1, 1, 1)
	part.MaterialInstance = material
	mesh.Parent = part
	part.Parent = parent
end

-- -----------------------------------------------------------------------------------------

-- Adds the making of all that floats to `jobs`, which the caller runs side by side.
function Adrift.Build(parent: Instance, origin: CFrame, jobs: { () -> () })
	home = origin
	table.clear(things)
	dressed = nil
	local function thing(make: (Instance) -> { BasePart }, drifts: { [number]: Drift })
		table.insert(jobs, function()
			add(parent, make(parent), drifts)
		end)
	end
	thing(bag, {
		[6] = { At = turned(-0.74, 1.2, 1.5, -10, 24, 7), Go = v(0.012, 0.01, -0.012), Axis = v(0.5, 0.8, 0.2), Turn = 3.6 },
		[7] = { At = turned(0.55, 0.62, -7.4, 30, 60, 20), Go = v(-0.02, 0.01, 0.02), Axis = v(0.2, 0.9, 0.4), Turn = 7 },
	})
	thing(function()
		return { Papers.Sheet("Plan", 0.2, 0.02) }
	end, {
		[6] = { At = turned(-0.78, 1.82, 1.2, 12, 34, -14), Go = v(0.008, 0.012, 0.006), Axis = v(0.3, 0.2, 0.9), Turn = 3 },
		[7] = { At = turned(0.45, 1.05, -3.9, 24, -36, 30), Go = v(0.02, -0.012, 0.03), Axis = v(0.6, 0.6, 0.3), Turn = 14 },
	})
	thing(pen, {
		[6] = { At = turned(-0.44, 1.74, 1.62, 20, 10, 64), Go = v(0.014, -0.004, 0.01), Axis = v(0.3, 0.4, 0.9), Turn = 13 },
		[7] = { At = turned(-0.05, 1.62, -2.7, 60, 10, 30), Go = v(0.02, 0.01, 0.01), Axis = v(0.9, 0.1, 0.3), Turn = 26 },
	})
	thing(glove, {
		[6] = { At = turned(-0.12, 0.92, 0.5, 40, 30, 50), Go = v(0.012, 0.014, 0.02), Axis = v(0.7, 0.3, 0.5), Turn = 8 },
		[7] = { At = turned(0.35, 1.66, -4.7, 20, -40, 120), Go = v(-0.014, -0.02, 0.03), Axis = v(0.2, 0.8, 0.5), Turn = 18 },
	})
	thing(tape, {
		[6] = { At = turned(0.28, 1.78, -1.1, 50, 0, 24), Go = v(-0.02, -0.01, 0.03), Axis = v(0.4, 0.2, 0.9), Turn = 22 },
		[7] = { At = turned(0.5, 1.75, -2.4, 70, 0, 24), Go = v(-0.03, 0.01, 0.02), Axis = v(0.4, 0.2, 0.9), Turn = 34 },
	})
	for index, place in {
		turned(0.42, 0.5, -0.7, 60, 20, 30), turned(-0.3, 1.9, -2.3, 20, 60, 10), turned(0.3, 1.2, -4.4, 80, 20, 50),
	} do
		thing(function()
			return { Papers.Sheet(if index == 2 then "NoteA" else "NoteB", 0.13, 0.014) }
		end, {
			[6] = { At = place, Go = v(0.01, 0.015, 0.02) * (index - 1.6), Axis = v(0.4, index * 0.3, 0.6), Turn = 9 + index * 4 },
			[7] = { At = place * CFrame.new(0, 0, -1.6), Go = v(-0.01, 0.02, 0.03) * (index - 1.6), Axis = v(0.4, index * 0.3, 0.6), Turn = 16 + index * 5 },
		})
	end

	-- The drawing is on the side that looks away from the astronaut, so the film sees it first.
	table.insert(jobs, function()
		local picture = Papers.Sheet("PhotoBack", 0.2, 0.007, "Photo")
		picture.Name = "Photo"
		picture.Parent = parent
		photo = picture
	end)
	table.insert(jobs, function()
		motes(parent, origin)
	end)
end

function Adrift.Photo(): MeshPart?
	return photo
end

local function put(one: Thing, seconds: number)
	local drift = one.Drift
	local pose = home
		* CFrame.new(drift.Go * seconds)
		* drift.At
		* CFrame.fromAxisAngle(drift.Axis.Unit, math.rad(drift.Turn) * seconds)
	for part, frame in one.Parts do
		part.CFrame = pose * frame
	end
end

-- Shows what a shot has. The rest waits out of sight where its own shot begins.
local function dress(shot: number)
	dressed = shot
	for _, one in things do
		for part in one.Parts do
			part.Visible = one.Shot == shot
		end
		if one.Shot ~= shot then
			put(one, 0)
		end
	end
	if photo ~= nil then
		photo.Visible = shot == 6
	end
end

function Adrift.Step(shot: number, seconds: number)
	if dressed ~= shot then
		dress(shot)
	end
	for _, one in things do
		if one.Shot == shot then
			put(one, seconds)
		end
	end
	if dust ~= nil then
		dust:SetMaterialParameter("clock", seconds + shot * 11)
	end
end

return Adrift
