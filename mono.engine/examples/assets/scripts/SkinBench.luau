--!strict
-- A bench for the post-skin deformation stage: plain stations on one floor,
-- each showing one effect and printing the measures that check it every few
-- seconds, so a headless run's log is the result.
--
--   sleeve      a skinned tube on a two-bone arm bending 0 to 120 degrees
--               every four seconds, with a WrinkleMesh (one split) and a
--               Tension drawn as debug colour (blue squashed, red stretched);
--               prints the crest count on the inner elbow against L / lambda,
--               the largest offset when straight, the deepest fine vertex
--               under the base, and how far crests moved since the last cycle
--   tension     a cloth swatch skinned to two edge bones pulled apart and
--               pushed together, drawn as Tension debug colour; prints the
--               middle's measured stretch and squash against the pull
--   press face  a sphere pushed sideways into a lathed head with a
--               SkinContact, held, slid up and down and pulled out every five
--               seconds; prints the deepest vertex inside the sphere, the
--               volume change against the dent's volume, the steepest turn
--               between neighbouring faces in the patch, and how long after
--               release every offset is under 1% of its peak
--   cushion     a box pressed into a slab whose SkinContact keeps a memory
--               channel (MemoryTime 20 s), then lifted; prints how the memory
--               decays against e^-t/20. The box presses as a DeformCollider
--               of the cushion's ColliderGroup, not as a part
--   stress ball a hand mesh pressing by a ContactField brick into a soft ball;
--               prints the ball's volume ratio and the bulge between fingers
--   extreme     (built only when VIEW is "extreme") a 30k-vertex head pressed
--               deep and fast and a sleeve bending twice a second with two
--               splits; prints the same measures. Run with
--               ENGINE_DEFORM_TIMING=1 for the stage's device time.
--
-- Run with `client --script examples/scripts/SkinBench.luau`. `VIEW` picks
-- the camera: "overview" or a station's name.

local VIEW = "overview"

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 2
Lighting.OutdoorAmbient = Color3.fromRGB(110, 115, 125)

local GREY = Color3.fromRGB(70, 72, 78)
local IRON = Color3.fromRGB(46, 48, 54)
local SKIN = Color3.fromRGB(226, 178, 150)

local SLEEVE = Vector3.new(-26, 3, 0)
local SWATCH = Vector3.new(-13, 2, 0)
local FACE = Vector3.new(0, 3, 0)
local CUSHION = Vector3.new(13, 1, 0)
local STRESS = Vector3.new(26, 2.5, 0)
local EXTREME = Vector3.new(0, 4, 18)

-- Cameras: the whole bench, or one station close up. Set first, because
-- building the meshes yields and the companion reads the frame when it starts.
local VIEWS = {
	overview = CFrame.lookAt(Vector3.new(0, 22, 34), Vector3.new(0, 2, 2)),
	sleeve = CFrame.lookAt(SLEEVE + Vector3.new(-2.4, 1.9, 2.4), SLEEVE + Vector3.new(-0.3, 0.35, 0)),
	tension = CFrame.lookAt(SWATCH + Vector3.new(0, 5, 3.5), SWATCH),
	["press face"] = CFrame.lookAt(FACE + Vector3.new(4.2, 1.0, 4.6), FACE + Vector3.new(1.3, 0, 0)),
	cushion = CFrame.lookAt(CUSHION + Vector3.new(0, 5, 6), CUSHION + Vector3.new(0, 0.3, 0)),
	["stress ball"] = CFrame.lookAt(STRESS + Vector3.new(0.6, 3.6, 3.6), STRESS + Vector3.new(0, 1.0, 0)),
	extreme = CFrame.lookAt(EXTREME + Vector3.new(3.4, 0.8, 3.4), EXTREME + Vector3.new(1.0, 0, 0)),
}
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "SkinBenchCamera")
eye:SetAttribute("FieldOfView", 50)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)


local function Block(name: string, position: Vector3, size: Vector3, color: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	return part
end

Block("Floor", Vector3.new(0, -0.5, 6), Vector3.new(80, 1, 40), GREY)

-- Shaders -------------------------------------------------------------------

-- Tension as debug colour: blue where squashed, red where stretched.
local tensionShader = Instance.new("ShaderScript")
tensionShader.Name = "SkinBenchTension"
tensionShader.Source = [[
#include "engine/wrinkle"
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Albedo = TensionDebugColour(i.Attributes[0], 0.25) * 0.85;
	o.Roughness = 0.55;
}
]]
tensionShader.Parent = workspace

-- Skin that blanches under pressure (channel 2 x) and reddens with memory (2 y).
local skinShader = Instance.new("ShaderScript")
skinShader.Name = "SkinBenchSkin"
skinShader.Source = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float pressure = clamp(i.Attributes[2].x, 0.0, 1.0);
	float memory = clamp(i.Attributes[2].y, 0.0, 1.0);
	o.Albedo = mix(o.Albedo, vec3(0.93, 0.86, 0.80), pressure * 0.7);
	o.Albedo = mix(o.Albedo, vec3(0.78, 0.28, 0.25), memory * 0.6);
	o.Roughness = 0.45;
}
]]
skinShader.Parent = workspace

-- A cushion cover whose memory channel (1 x) shows as a darker print.
local cushionShader = Instance.new("ShaderScript")
cushionShader.Name = "SkinBenchCushion"
cushionShader.Source = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Albedo = mix(o.Albedo, o.Albedo * vec3(0.35, 0.3, 0.55), clamp(i.Attributes[1].x, 0.0, 1.0));
	o.Roughness = 0.8;
}
]]
cushionShader.Parent = workspace

local function Shade(part: BasePart, shader: ShaderScript)
	local material = Instance.new("Material")
	material.Name = part.Name .. "Material"
	material.Shader = shader.Name
	material.Parent = part
end

-- Mesh helpers --------------------------------------------------------------

type Vertex = { Position: Vector3, Normal: Vector3, UV: Vector2, Joints: { number }?, Weights: { number }? }
type Shape = { Vertices: { Vertex }, Indices: { number } }

local function EditableOf(shape: Shape): EditableMesh
	local mesh = Instance.new("EditableMesh")
	assert(mesh:SetGeometry(shape.Vertices :: any, shape.Indices), "SetGeometry refused a bench mesh")
	return mesh
end

-- A grid of `columns` x `rows` quads; `at(u, v)` gives a point and its normal.
local function Sheet(columns: number, rows: number, at: (number, number) -> (Vector3, Vector3)): Shape
	local shape: Shape = { Vertices = {}, Indices = {} }
	for r = 0, rows do
		for c = 0, columns do
			local u, v = c / columns, r / rows
			local position, normal = at(u, v)
			table.insert(shape.Vertices, { Position = position, Normal = normal, UV = Vector2.new(u, v) })
		end
	end
	local function index(c: number, r: number): number
		return r * (columns + 1) + c
	end
	for r = 0, rows - 1 do
		for c = 0, columns - 1 do
			local a, b, d, e = index(c, r), index(c + 1, r), index(c, r + 1), index(c + 1, r + 1)
			for _, i in { a, d, b, b, d, e } do
				table.insert(shape.Indices, i)
			end
		end
	end
	return shape
end

-- An ellipsoid of radii (rx, ry, rz) about +Y, poles at -ry and +ry, its
-- triangles counter-clockwise from outside.
local function Ellipsoid(rx: number, ry: number, rz: number, sides: number, rings: number): Shape
	return Sheet(sides, rings, function(u, v)
		local turn, polar = u * 2 * math.pi, v * math.pi
		local direction = Vector3.new(math.sin(polar) * math.cos(turn), -math.cos(polar), math.sin(polar) * math.sin(turn))
		local position = Vector3.new(direction.X * rx, direction.Y * ry, direction.Z * rz)
		local normal = Vector3.new(direction.X / rx, direction.Y / ry, direction.Z / rz).Unit
		return position, normal
	end)
end

-- A tube of `radius` along X from -length/2 to +length/2.
local function TubeAlongX(radius: number, length: number, sides: number, rings: number): Shape
	return Sheet(sides, rings, function(u, v)
		local turn = u * 2 * math.pi
		local normal = Vector3.new(0, math.cos(turn), -math.sin(turn))
		return Vector3.new(-length / 2 + v * length, 0, 0) + normal * radius, normal
	end)
end

local function Volume(points: { Vector3 }, indices: { number }): number
	local total = 0
	for t = 1, #indices, 3 do
		local a, b, c = points[indices[t] + 1], points[indices[t + 1] + 1], points[indices[t + 2] + 1]
		total += a:Dot(b:Cross(c))
	end
	return total / 6
end

local function Posed(part: BasePart, shape: Shape): { Vector3 }
	local out = {}
	for i, vertex in shape.Vertices do
		out[i] = part.CFrame:PointToWorldSpace(vertex.Position)
	end
	return out
end

-- Vertex areas (a third of each triangle) at rest, for dent volumes.
local function Areas(points: { Vector3 }, indices: { number }): { number }
	local areas = table.create(#points, 0)
	for t = 1, #indices, 3 do
		local i, j, k = indices[t] + 1, indices[t + 1] + 1, indices[t + 2] + 1
		local third = (points[j] - points[i]):Cross(points[k] - points[i]).Magnitude / 6
		areas[i] += third
		areas[j] += third
		areas[k] += third
	end
	return areas
end

-- The steepest turn (degrees) between faces sharing an edge where any corner
-- passes `inside(point)`.
local function SteepestTurn(points: { Vector3 }, indices: { number }, inside: (Vector3) -> boolean): (number, Vector3)
	local faces: { [string]: Vector3 } = {}
	local steepest = 0
	local where = Vector3.zero
	for t = 1, #indices, 3 do
		local i, j, k = indices[t], indices[t + 1], indices[t + 2]
		local a, b, c = points[i + 1], points[j + 1], points[k + 1]
		if inside(a) or inside(b) or inside(c) then
			local cross = (b - a):Cross(c - a)
			if cross.Magnitude > 1e-9 then
				local normal = cross.Unit
				for _, edge in { { i, j }, { j, k }, { k, i } } do
					local key = `{math.min(edge[1], edge[2])}:{math.max(edge[1], edge[2])}`
					local other = faces[key]
					if other then
						local turn = math.deg(math.acos(math.clamp(normal:Dot(other), -1, 1)))
						if turn > steepest then
							steepest = turn
							where = (points[edge[1] + 1] + points[edge[2] + 1]) / 2
						end
					else
						faces[key] = normal
					end
				end
			end
		end
	end
	return steepest, where
end

local function Ball(name: string, position: Vector3, diameter: number, color: Color3): MeshPart
	local ball = Instance.new("MeshPart")
	ball.Name = name
	ball.MeshId = "engine.Sphere"
	ball.CollisionShape = Enum.ShapeKind.Sphere
	ball.Anchored = true
	ball.Size = Vector3.new(diameter, diameter, diameter)
	ball.Position = position
	ball.Color = color
	ball.Parent = workspace
	return ball
end

local function Fmt(value: number): string
	return string.format("%.4f", value)
end

-- Sleeve ---------------------------------------------------------------------

local SLEEVE_RADIUS = 0.6
local SLEEVE_LENGTH = 6
local WAVELENGTH = 0.2

-- A skinned tube on an upper arm and a forearm meeting at x = 0; the blend
-- spans the elbow so the inner side squashes smoothly.
local function Sleeve(name: string, at: Vector3, sides: number, rings: number, subdivision: number, wrinkles: boolean)
	local shape = TubeAlongX(SLEEVE_RADIUS, SLEEVE_LENGTH, sides, rings)
	for _, vertex in shape.Vertices do
		local f = math.clamp((vertex.Position.X + 1) / 2, 0, 1)
		vertex.Joints = { 0, 1 }
		vertex.Weights = { 1 - f, f }
	end
	local mesh = EditableOf(shape)
	local sleeve = Instance.new("SkinnedMeshPart")
	sleeve.Name = name
	sleeve.Anchored = true
	sleeve.CanCollide = false
	sleeve.MeshId = mesh.ContentId
	sleeve.JointCount = 2
	sleeve.Size = Vector3.new(SLEEVE_LENGTH, SLEEVE_RADIUS * 2, SLEEVE_RADIUS * 2)
	sleeve.CFrame = CFrame.new(at)
	sleeve.Color = Color3.fromRGB(235, 235, 240)
	sleeve.Parent = workspace
	mesh.Parent = sleeve
	local upper = Instance.new("Bone")
	upper.Name = name .. "Upper"
	upper.RestCFrame = CFrame.new(-SLEEVE_LENGTH / 2, 0, 0)
	upper.InverseBindCFrame = CFrame.new(-SLEEVE_LENGTH / 2, 0, 0):Inverse()
	upper.Parent = sleeve
	local fore = Instance.new("Bone")
	fore.Name = name .. "Fore"
	fore.RestCFrame = CFrame.new(SLEEVE_LENGTH / 2, 0, 0)
	fore.InverseBindCFrame = CFrame.new()
	fore.Parent = upper
	sleeve:SetBones({ upper, fore })
	if wrinkles then
		local tension = Instance.new("Tension")
		tension.OutputAttribute = 0
		tension.Parent = sleeve
		local wrinkle = Instance.new("WrinkleMesh")
		wrinkle.Subdivision = subdivision
		wrinkle.Radius = 0.07
		wrinkle.Wavelength = WAVELENGTH
		wrinkle.PreStretch = 0.92
		wrinkle.Bending = 0.4
		wrinkle.Iterations = 16
		wrinkle.Sharpness = 1.5
		wrinkle.Parent = sleeve
		Shade(sleeve, tensionShader)
	else
		sleeve.Transparency = 1
	end
	return sleeve, shape, fore
end

local sleeve, sleeveShape, sleeveFore = Sleeve("Sleeve", SLEEVE, 48, 75, 1, true)
-- The base the folds sit on: the same skin with no deformer, evaluated on the CPU.
local base, _, baseFore = Sleeve("SleeveBase", SLEEVE, 48, 75, 1, false)
Block("Shoulder", SLEEVE - Vector3.new(SLEEVE_LENGTH / 2 + 0.3, 0, 0), Vector3.new(0.6, 1.6, 1.6), IRON)

local function Bend(elapsed: number, period: number): number
	local t = elapsed % period
	local ramp = period * 0.375
	local hold = period * 0.125
	if t < ramp then
		return 120 * t / ramp
	elseif t < ramp + hold then
		return 120
	elseif t < 2 * ramp + hold then
		return 120 * (1 - (t - ramp - hold) / ramp)
	end
	return 0
end

local sleeveRest: { { X: number, Angle: number, Local: Vector3 } }? = nil
local lastCrests: { number }? = nil

local function TriangleBuffers(points: { Vector3 }, indices: { number }): (buffer, buffer)
	local positions = buffer.create(#points * 12)
	for i, p in points do
		buffer.writef32(positions, (i - 1) * 12, p.X)
		buffer.writef32(positions, (i - 1) * 12 + 4, p.Y)
		buffer.writef32(positions, (i - 1) * 12 + 8, p.Z)
	end
	local triangles = buffer.create(#indices * 4)
	for i, index in indices do
		buffer.writeu32(triangles, (i - 1) * 4, index)
	end
	return positions, triangles
end

local function MeasureSleeve(bent: boolean)
	local positions = sleeve:GetDeformedPositionsAsync()
	if sleeve:GetDeformedReadTime() < 0 or #positions == 0 then
		return
	end
	local frame = sleeve.CFrame
	if not bent then
		-- Straight: every fine vertex sits on the tube; its rest place is kept to
		-- name the inner elbow line later.
		local rest = {}
		local largest = 0
		for i, p in positions do
			local l = frame:PointToObjectSpace(p)
			local radial = math.sqrt(l.Y * l.Y + l.Z * l.Z)
			largest = math.max(largest, math.abs(radial - SLEEVE_RADIUS))
			rest[i] = { X = l.X, Angle = math.deg(math.atan2(-l.Z, l.Y)), Local = l }
		end
		sleeveRest = rest
		print(`sleeve: straight, {#positions} fine vertices, largest offset {Fmt(largest)} studs (plan: under 0.02)`)
		return
	end
	local rest = sleeveRest
	if rest == nil or #rest ~= #positions then
		return
	end
	-- The base surface (the skin alone) as a tree, for heights above it.
	local basePoints = base:GetDeformedPositionsAsync()
	local positionBuffer, triangleBuffer = TriangleBuffers(basePoints, sleeveShape.Indices)
	local tree = Triangle.BuildTree(positionBuffer, triangleBuffer, #sleeveShape.Indices // 3)
	if tree == nil then
		return
	end
	local deepest = 0
	local bins: { [number]: number } = {}
	local compression = sleeve:GetDeformedAttributesAsync(0)
	local squashedLow, squashedHigh = math.huge, -math.huge
	for i, p in positions do
		local hit = Triangle.NearestInTree(tree, p, 0.3)
		local height = nil
		if hit then
			local t = hit.Triangle * 3
			local a = basePoints[sleeveShape.Indices[t + 1] + 1]
			local b = basePoints[sleeveShape.Indices[t + 2] + 1]
			local c = basePoints[sleeveShape.Indices[t + 3] + 1]
			local normal = Triangle.Normal(a, b, c)
			height = (p - hit.Position):Dot(normal)
			-- Under the nearest base triangle, when that triangle is one this
			-- vertex rests on (at the inner elbow the other half of the skin
			-- presses close, and a fold may lean into it: that is the skin
			-- meeting itself, not a fold under its own base).
			local restCentre = (sleeveShape.Vertices[sleeveShape.Indices[t + 1] + 1].Position
				+ sleeveShape.Vertices[sleeveShape.Indices[t + 2] + 1].Position
				+ sleeveShape.Vertices[sleeveShape.Indices[t + 3] + 1].Position) / 3
			if (restCentre - rest[i].Local).Magnitude < 0.12 then
				deepest = math.max(deepest, -height)
			end
		end
		local place = rest[i]
		if height and math.abs(place.Angle) < 10 and math.abs(place.X) < 2 then
			local bin = math.floor(place.X / 0.01 + 0.5)
			bins[bin] = math.max(bins[bin] or -1, height)
			if compression[(i - 1) * 4 + 1] > 0.08 then
				squashedLow = math.min(squashedLow, place.X)
				squashedHigh = math.max(squashedHigh, place.X)
			end
		end
	end
	-- Crests: local maxima of the inner line's height above a third of the highest.
	local keys = {}
	local highest = 0
	for bin, height in bins do
		table.insert(keys, bin)
		highest = math.max(highest, height)
	end
	table.sort(keys)
	local crests = {}
	for index = 2, #keys - 1 do
		local h = bins[keys[index]]
		if h > highest / 3 and h >= bins[keys[index - 1]] and h >= bins[keys[index + 1]] then
			local x = keys[index] * 0.01
			if #crests == 0 or x - crests[#crests] > WAVELENGTH / 2 then
				table.insert(crests, x)
			end
		end
	end
	local squashedLength = math.max(0, squashedHigh - squashedLow)
	local moved = 0
	local previous = lastCrests
	if previous and #previous > 0 then
		for _, x in crests do
			local nearest = math.huge
			for _, y in previous do
				nearest = math.min(nearest, math.abs(x - y))
			end
			moved = math.max(moved, nearest)
		end
	end
	lastCrests = crests
	print(
		`sleeve: bent 120, {#crests} crests on the inner elbow over a squashed length {Fmt(squashedLength)}`
			.. ` (L / lambda = {Fmt(squashedLength / WAVELENGTH)}), highest fold {Fmt(highest)},`
			.. ` deepest under base {Fmt(deepest)} studs, crests moved {Fmt(moved)} since last cycle`
			.. ` (plan: under {Fmt(0.1 * WAVELENGTH)}); crests at {table.concat(crests, " ")}`
	)
end

-- Tension swatch -------------------------------------------------------------

local SWATCH_WIDTH, SWATCH_HEIGHT = 4, 3
local swatchShape = Sheet(40, 30, function(u, v)
	return Vector3.new((u - 0.5) * SWATCH_WIDTH, 0, (v - 0.5) * SWATCH_HEIGHT), Vector3.new(0, 1, 0)
end)
for _, vertex in swatchShape.Vertices do
	local f = math.clamp((vertex.Position.X + 1) / 2, 0, 1)
	vertex.Joints = { 0, 1 }
	vertex.Weights = { 1 - f, f }
end
local swatchMesh = EditableOf(swatchShape)
local swatch = Instance.new("SkinnedMeshPart")
swatch.Name = "Swatch"
swatch.Anchored = true
swatch.CanCollide = false
swatch.MeshId = swatchMesh.ContentId
swatch.JointCount = 2
swatch.Size = Vector3.new(SWATCH_WIDTH, 1, SWATCH_HEIGHT)
swatch.CFrame = CFrame.new(SWATCH)
swatch.Parent = workspace
swatchMesh.Parent = swatch
local swatchLeft = Instance.new("Bone")
swatchLeft.Name = "SwatchLeft"
swatchLeft.RestCFrame = CFrame.new(-1, 0, 0)
swatchLeft.InverseBindCFrame = CFrame.new(-1, 0, 0):Inverse()
swatchLeft.Parent = swatch
local swatchRight = Instance.new("Bone")
swatchRight.Name = "SwatchRight"
swatchRight.RestCFrame = CFrame.new(1, 0, 0)
swatchRight.InverseBindCFrame = CFrame.new(1, 0, 0):Inverse()
swatchRight.Parent = swatch
swatch:SetBones({ swatchLeft, swatchRight })
local swatchTension = Instance.new("Tension")
swatchTension.OutputAttribute = 0
swatchTension.Parent = swatch
Shade(swatch, tensionShader)
Block("SwatchStand", SWATCH - Vector3.new(0, 1.1, 0), Vector3.new(0.4, 2, 0.4), IRON)

local SWATCH_PULL = 0.3
local function SwatchPull(elapsed: number): number
	return SWATCH_PULL * math.sin(elapsed * math.pi / 2)
end

local function MeasureSwatch(pull: number)
	local channel = swatch:GetDeformedAttributesAsync(0)
	if swatch:GetDeformedReadTime() < 0 or #channel == 0 then
		return
	end
	-- The middle column's vertices, away from the edges.
	local squash, stretch, axis, count = 0, 0, 0, 0
	for i, vertex in swatchShape.Vertices do
		if math.abs(vertex.Position.X) < 0.3 and math.abs(vertex.Position.Z) < 1 then
			local at = (i - 1) * 4
			squash += channel[at + 1]
			stretch += channel[at + 2]
			axis += channel[at + 3]
			count += 1
		end
	end
	local expected = (2 + 2 * pull) / 2
	print(
		`tension: pull {Fmt(pull)}, middle squash {Fmt(squash / count)} stretch {Fmt(stretch / count)}`
			.. ` cos 2phi {Fmt(axis / count)}; expected {if expected >= 1 then "stretch" else "squash"}`
			.. ` {Fmt(math.abs(expected - 1))}`
	)
end

-- Press face -----------------------------------------------------------------

local HEAD_RX, HEAD_RY, HEAD_RZ = 1.5, 1.9, 1.5
local CONTACT_RADIUS = 0.5
local PRESS_DEPTH = 0.2

local function Head(name: string, at: Vector3, sides: number, rings: number): (MeshPart, Shape, SkinContact)
	local shape = Ellipsoid(HEAD_RX, HEAD_RY, HEAD_RZ, sides, rings)
	local mesh = EditableOf(shape)
	local head = Instance.new("MeshPart")
	head.Name = name
	head.Anchored = true
	head.CanCollide = false
	head.MeshId = mesh.ContentId
	head.Size = Vector3.new(HEAD_RX * 2, HEAD_RY * 2, HEAD_RZ * 2)
	head.Position = at
	head.Color = SKIN
	head.Parent = workspace
	mesh.Parent = head
	local contact = Instance.new("SkinContact")
	contact.Softness = 1
	contact.Bulge = 1
	contact.Falloff = 2.5
	contact.Recovery = 0.08
	contact.PressureAttribute = "@attribute2.x"
	contact.MemoryAttribute = "@attribute2.y"
	contact.MemoryTime = 3
	contact.Parent = head
	Shade(head, skinShader)
	Block(name .. "Neck", at - Vector3.new(0, HEAD_RY + 0.8, 0), Vector3.new(0.9, 1.4, 0.9), IRON)
	return head, shape, contact
end

local head, headShape, headContact = Head("Head", FACE, 96, 72)
local presser = Ball("Presser", FACE + Vector3.new(4, 0, 0), CONTACT_RADIUS * 2, Color3.fromRGB(210, 215, 235))
local headRest = Posed(head, headShape)
local headAreas = Areas(headRest, headShape.Indices)
local headVolume = Volume(headRest, headShape.Indices)
local touches = 0
headContact.Touched:Connect(function()
	touches += 1
end)

-- The press: in along X, held, slid up and down, pulled out, rested.
local PRESS_PERIOD = 5
local function PressPlace(elapsed: number): (Vector3, string)
	local t = elapsed % PRESS_PERIOD
	local touching = FACE.X + HEAD_RX + CONTACT_RADIUS - PRESS_DEPTH
	local far = FACE.X + HEAD_RX + CONTACT_RADIUS + 1.5
	if t < 0.5 then
		return Vector3.new(far + (touching - far) * t / 0.5, FACE.Y, FACE.Z), "in"
	elseif t < 1.2 then
		return Vector3.new(touching, FACE.Y, FACE.Z), "hold"
	elseif t < 3.2 then
		local s = (t - 1.2) / 2
		return Vector3.new(touching, FACE.Y + 0.6 * math.sin(s * 2 * math.pi), FACE.Z), "slide"
	end
	return Vector3.new(far, FACE.Y, FACE.Z), "out"
end

local pressPeak = 0
local releasedAt = -1
local recovered = false
local function Offsets(positions: { Vector3 }, rest: { Vector3 }): number
	local largest = 0
	for i, p in positions do
		largest = math.max(largest, (p - rest[i]).Magnitude)
	end
	return largest
end

-- Where each pressing ball was, by world time, so a readback a few frames old
-- is measured against the ball as that frame drew it.
local ballTrails: { [BasePart]: { { Time: number, Position: Vector3 } } } = {}
local function Trail(ball: BasePart, now: number)
	local trail = ballTrails[ball] or {}
	ballTrails[ball] = trail
	table.insert(trail, { Time = now, Position = ball.Position })
	while #trail > 120 do
		table.remove(trail, 1)
	end
end
local function BallAt(ball: BasePart, at: number): Vector3
	local trail = ballTrails[ball]
	if trail == nil then
		return ball.Position
	end
	local best = ball.Position
	for _, sample in trail do
		if sample.Time <= at + 1e-6 then
			best = sample.Position
		end
	end
	return best
end

local function MeasureHold(part: MeshPart, shape: Shape, rest: { Vector3 }, areas: { number }, restVolume: number, ball: BasePart, radius: number, label: string)
	local positions = part:GetDeformedPositionsAsync()
	local readAt = part:GetDeformedReadTime()
	if readAt < 0 or #positions ~= #rest then
		return 0
	end
	local centre = BallAt(ball, readAt)
	local inside, dent, rim = 0, 0, 0
	for i, p in positions do
		inside = math.max(inside, radius - (p - centre).Magnitude)
		local normal = (rest[i] - part.Position)
		local along = (p - rest[i]):Dot(normal.Unit)
		if along < 0 then
			dent += -along * areas[i]
		else
			rim += along * areas[i]
		end
	end
	local volume = Volume(positions, shape.Indices)
	local reach = radius + 2.5 * PRESS_DEPTH
	local turn, turnAt = SteepestTurn(positions, shape.Indices, function(p)
		return (p - centre).Magnitude < reach
	end)
	local turnLocal = part.CFrame:PointToObjectSpace(turnAt)
	local contacts = part:FindFirstChildOfClass("SkinContact")
	local reports = if contacts then (contacts :: any):GetContacts() else {}
	local depth = if #reports > 0 then reports[1].Depth else 0
	print(
		`{label}: held, deepest inside the sphere {Fmt(inside)} studs (plan: under 0.01), volume change`
			.. ` {Fmt(volume - restVolume)} against a dent of {Fmt(dent)} (ratio {Fmt(math.abs(volume - restVolume) / math.max(dent, 1e-9))},`
			.. ` plan: under 0.2), rim {Fmt(rim)}, steepest turn between faces in the patch {Fmt(turn)} degrees`
			.. ` (plan: under 35) at {Fmt(turnLocal.X)}, {Fmt(turnLocal.Y)}, {Fmt(turnLocal.Z)}, reported depth {Fmt(depth)}, touches {touches}`
	)
	return Offsets(positions, rest)
end

-- Cushion --------------------------------------------------------------------

local CUSHION_SIZE = 6
local cushionShape = Sheet(60, 60, function(u, v)
	local x, z = (u - 0.5) * CUSHION_SIZE, (v - 0.5) * CUSHION_SIZE
	local swell = 0.3 * (1 - (2 * u - 1) ^ 4) * (1 - (2 * v - 1) ^ 4)
	return Vector3.new(x, swell, z), Vector3.new(0, 1, 0)
end)
local cushionMesh = EditableOf(cushionShape)
local cushion = Instance.new("MeshPart")
cushion.Name = "Cushion"
cushion.Anchored = true
cushion.CanCollide = false
cushion.MeshId = cushionMesh.ContentId
cushion.Size = Vector3.new(CUSHION_SIZE, 0.3, CUSHION_SIZE)
cushion.Position = CUSHION + Vector3.new(0, 0.15, 0)
cushion.Color = Color3.fromRGB(120, 140, 200)
-- One model, so the box's DeformCollider and the cushion's SkinContact meet.
local cushionStation = Instance.new("Model")
cushionStation.Name = "CushionStation"
cushionStation.Parent = workspace
cushion.Parent = cushionStation
cushionMesh.Parent = cushion
local cushionContact = Instance.new("SkinContact")
cushionContact.Softness = 0.1
cushionContact.Bulge = 0.5
cushionContact.Recovery = 3
cushionContact.MemoryTime = 20
cushionContact.MemoryAttribute = "@attribute1.x"
cushionContact.CollideWithParts = false
cushionContact.ColliderGroup = "CushionPress"
cushionContact.Parent = cushion
Shade(cushion, cushionShader)
local cushionBase =
	Block("CushionBase", CUSHION - Vector3.new(0, 0.5, 0), Vector3.new(CUSHION_SIZE, 1, CUSHION_SIZE), Color3.fromRGB(80, 90, 120))
cushionBase.Parent = cushionStation
local cushionTop = cushion.Position.Y + 0.15
local box = Block("CushionBox", CUSHION + Vector3.new(0, 4, 0), Vector3.new(1.6, 1, 1.6), IRON)
box.Parent = cushionStation
local boxCollider = Instance.new("DeformCollider")
boxCollider.Shape = Enum.DeformColliderShape.Box
boxCollider.Size = box.Size
boxCollider.Group = "CushionPress"
boxCollider.Parent = box
local CUSHION_PRESS = 3
local CUSHION_PERIOD = 30
local cushionCentre = 0
for i, vertex in cushionShape.Vertices do
	if math.abs(vertex.Position.X) < 1e-6 and math.abs(vertex.Position.Z) < 1e-6 then
		cushionCentre = i
	end
end
local memoryStart: { Time: number, Value: number }? = nil
local memoryLogged = 0

-- Stress ball ----------------------------------------------------------------

local BALL_RADIUS = 1.2
local stressShape = Ellipsoid(BALL_RADIUS, BALL_RADIUS, BALL_RADIUS, 72, 54)
local stressMesh = EditableOf(stressShape)
local stress = Instance.new("MeshPart")
stress.Name = "StressBall"
stress.Anchored = true
stress.CanCollide = false
stress.MeshId = stressMesh.ContentId
stress.Size = Vector3.new(BALL_RADIUS * 2, BALL_RADIUS * 2, BALL_RADIUS * 2)
stress.Position = STRESS
stress.Color = Color3.fromRGB(230, 120, 60)
stress.Parent = workspace
stressMesh.Parent = stress
local stressContact = Instance.new("SkinContact")
stressContact.Softness = 0.3
stressContact.Bulge = 1
stressContact.Falloff = 2
stressContact.Recovery = 0.15
stressContact.Parent = stress
local stressRest = Posed(stress, stressShape)
local stressAreas = Areas(stressRest, stressShape.Indices)
local stressVolume = Volume(stressRest, stressShape.Indices)

-- The hand: four fingers pointing down from a palm bar, one mesh pressing by
-- its baked contact field.
local function Capsule(centre: Vector3, radius: number, halfLength: number, sides: number, rings: number): Shape
	return Sheet(sides, rings, function(u, v)
		local turn, polar = u * 2 * math.pi, v * math.pi
		local direction = Vector3.new(math.sin(polar) * math.cos(turn), -math.cos(polar), math.sin(polar) * math.sin(turn))
		local lift = if direction.Y >= 0 then halfLength else -halfLength
		return centre + direction * radius + Vector3.new(0, lift, 0), direction
	end)
end
local handShape: Shape = { Vertices = {}, Indices = {} }
local function Append(part: Shape)
	local base0 = #handShape.Vertices
	for _, vertex in part.Vertices do
		table.insert(handShape.Vertices, vertex)
	end
	for _, index in part.Indices do
		table.insert(handShape.Indices, index + base0)
	end
end
local FINGER_RADIUS, FINGER_HALF = 0.2, 0.45
for f = 0, 3 do
	Append(Capsule(Vector3.new(-0.72 + f * 0.48, -0.1, 0), FINGER_RADIUS, FINGER_HALF, 20, 16))
end
-- The palm: a box over the fingers' roots, one quad grid per face. A sheet's
-- triangles face `up x across`.
local function Face(origin: Vector3, across: Vector3, up: Vector3)
	Append(Sheet(4, 4, function(u, v)
		return origin + across * u + up * v, up:Cross(across).Unit
	end))
end
local PALM_LOW, PALM_HIGH = Vector3.new(-1.0, 0.3, -0.3), Vector3.new(1.0, 0.8, 0.3)
local size = PALM_HIGH - PALM_LOW
local X, Y, Z = Vector3.new(size.X, 0, 0), Vector3.new(0, size.Y, 0), Vector3.new(0, 0, size.Z)
Face(PALM_LOW, X, Y) -- front (-Z)
Face(PALM_LOW + Z, Y, X) -- back (+Z)
Face(PALM_LOW, Y, Z) -- left (-X)
Face(PALM_LOW + X, Z, Y) -- right (+X)
Face(PALM_LOW, Z, X) -- bottom (-Y)
Face(PALM_LOW + Y, X, Z) -- top (+Y)
-- The part's box is the mesh's box, so the brick and the drawn mesh agree.
local handLow, handHigh = Vector3.one * math.huge, -Vector3.one * math.huge
for _, vertex in handShape.Vertices do
	handLow = handLow:Min(vertex.Position)
	handHigh = handHigh:Max(vertex.Position)
end
local handMesh = EditableOf(handShape)
local hand = Instance.new("MeshPart")
hand.Name = "Hand"
hand.Anchored = true
hand.CanCollide = true
hand.MeshId = handMesh.ContentId
hand.Size = handHigh - handLow
hand.Position = STRESS + Vector3.new(0, 3, 0)
hand.Color = SKIN
hand.ContactField = 48
hand.Parent = workspace
handMesh.Parent = hand
-- From the part's centre (the mesh box's centre) down to the fingertips.
local FINGERTIP_DROP = (handHigh.Y - handLow.Y) / 2
local HAND_PRESS = 0.3
local function HandPlace(elapsed: number): (Vector3, boolean)
	local t = elapsed % 4
	local touching = STRESS.Y + BALL_RADIUS + FINGERTIP_DROP - HAND_PRESS
	local far = touching + 1.2
	if t < 1 then
		return Vector3.new(STRESS.X, far + (touching - far) * t, STRESS.Z), false
	elseif t < 2.5 then
		return Vector3.new(STRESS.X, touching, STRESS.Z), true
	elseif t < 3.5 then
		return Vector3.new(STRESS.X, touching + (far - touching) * (t - 2.5), STRESS.Z), false
	end
	return Vector3.new(STRESS.X, far, STRESS.Z), false
end

local function MeasureStress()
	local positions = stress:GetDeformedPositionsAsync()
	if stress:GetDeformedReadTime() < 0 or #positions ~= #stressRest then
		return
	end
	local dent, bulge = 0, 0
	for i, p in positions do
		local normal = (stressRest[i] - STRESS).Unit
		local along = (p - stressRest[i]):Dot(normal)
		if along < 0 then
			dent += -along * stressAreas[i]
		elseif normal.Y > 0.5 then
			bulge = math.max(bulge, along)
		end
	end
	local volume = Volume(positions, stressShape.Indices)
	print(
		`stress ball: held, volume ratio {Fmt(volume / stressVolume)} (plan: within 0.03 of 1), dent {Fmt(dent)},`
			.. ` largest bulge between fingers {Fmt(bulge)} studs`
	)
end

-- Extreme --------------------------------------------------------------------

local extremeHead: MeshPart? = nil
local extremeShape: Shape? = nil
local extremeRest: { Vector3 }? = nil
local extremeAreas: { number }? = nil
local extremeVolume = 0
local extremeBall: MeshPart? = nil
local extremeSleeve: SkinnedMeshPart? = nil
local extremeFore: Bone? = nil
if VIEW == "extreme" then
	local part, shape = Head("ExtremeHead", EXTREME, 192, 160)
	extremeHead, extremeShape = part, shape
	local rest = Posed(part, shape)
	extremeRest, extremeAreas, extremeVolume = rest, Areas(rest, shape.Indices), Volume(rest, shape.Indices)
	extremeBall = Ball("ExtremePresser", EXTREME + Vector3.new(4, 0, 0), 1.4, Color3.fromRGB(240, 200, 120))
	local sleevePart, _, fore = Sleeve("ExtremeSleeve", EXTREME + Vector3.new(-6, 0, 0), 96, 150, 2, true)
	extremeSleeve, extremeFore = sleevePart :: any, fore
end

-- Heartbeat ------------------------------------------------------------------

local start = time()
local nextSleeve, nextSwatch, nextFace = 0, 0, 0
local lastPhase = ""
local stressHeld = false
RunService.Heartbeat:Connect(function()
	local elapsed = time() - start
	local now = time()

	-- Sleeve: the forearm bends about Z at the elbow.
	local angle = Bend(elapsed, 4)
	sleeveFore.Transform = CFrame.Angles(0, 0, math.rad(angle))
	baseFore.Transform = sleeveFore.Transform
	local phase = elapsed % 4
	if phase > 1.85 and phase < 2.0 and elapsed > nextSleeve then
		nextSleeve = elapsed + 1
		MeasureSleeve(true)
	elseif phase > 3.85 and elapsed > nextSleeve then
		nextSleeve = elapsed + 1
		MeasureSleeve(false)
	elseif (phase > 1.5 and phase < 2.0) or phase > 3.5 then
		-- Keep the readback going through the holds.
		sleeve:GetDeformedReadTime()
		base:GetDeformedReadTime()
	end

	-- Tension swatch.
	local pull = SwatchPull(elapsed)
	swatchLeft.Transform = CFrame.new(-pull, 0, 0)
	swatchRight.Transform = CFrame.new(pull, 0, 0)
	local swatchPhase = elapsed % 4
	if (math.abs(swatchPhase - 1) < 0.05 or math.abs(swatchPhase - 3) < 0.05) and elapsed > nextSwatch then
		nextSwatch = elapsed + 1
		MeasureSwatch(pull)
	elseif swatchPhase > 0.5 then
		swatch:GetDeformedReadTime()
	end

	-- Press face.
	local place, stage = PressPlace(elapsed)
	presser.Position = place
	Trail(presser, now)
	if stage == "hold" then
		releasedAt = -1
		recovered = false
		head:GetDeformedReadTime()
		if elapsed % PRESS_PERIOD > 1.1 and elapsed > nextFace then
			nextFace = elapsed + 2
			pressPeak = MeasureHold(head, headShape, headRest, headAreas, headVolume, presser, CONTACT_RADIUS, "press face")
		end
	elseif stage == "slide" then
		head:GetDeformedReadTime()
	elseif stage == "out" and pressPeak > 0 then
		if releasedAt < 0 then
			releasedAt = now
		end
		if not recovered then
			local positions = head:GetDeformedPositionsAsync()
			local readAt = head:GetDeformedReadTime()
			if readAt >= releasedAt and #positions == #headRest then
				local largest = Offsets(positions, headRest)
				if largest < 0.01 * pressPeak then
					recovered = true
					print(
						`press face: released, every offset under 1% of the peak {Fmt(pressPeak)} after`
							.. ` {Fmt(readAt - releasedAt)} s (plan: within 3 x Recovery = {Fmt(3 * headContact.Recovery)} s)`
					)
					pressPeak = 0
				elseif readAt - releasedAt > 1 then
					recovered = true
					print(`press face: released, largest offset still {Fmt(largest)} after 1 s (peak {Fmt(pressPeak)})`)
					pressPeak = 0
				end
			end
		end
	end
	if stage ~= lastPhase then
		lastPhase = stage
	end

	-- Cushion: pressed for three seconds, then its memory fades for the rest.
	local cushionPhase = elapsed % CUSHION_PERIOD
	local boxBottom = if cushionPhase < CUSHION_PRESS then cushionTop - 0.35 else cushionTop + 3
	box.Position = Vector3.new(CUSHION.X, boxBottom + 0.5, CUSHION.Z)
	local readAt = cushion:GetDeformedReadTime()
	if cushionPhase > CUSHION_PRESS + 0.5 then
		local started = memoryStart
		if readAt >= 0 and (started == nil or (readAt - started.Time >= 20 and memoryLogged ~= started.Time)) then
			local channel = cushion:GetDeformedAttributesAsync(1)
			if #channel >= cushionCentre * 4 then
				local value = channel[(cushionCentre - 1) * 4 + 1]
				if started == nil then
					memoryStart = { Time = readAt, Value = value }
				else
					memoryLogged = started.Time
					local measured = value / math.max(started.Value, 1e-9)
					local expected = math.exp(-(readAt - started.Time) / 20)
					print(
						`cushion: memory {Fmt(started.Value)} fell to {Fmt(value)} over {Fmt(readAt - started.Time)} s,`
							.. ` ratio {Fmt(measured)} against e^-t/20 = {Fmt(expected)} (error {Fmt(math.abs(measured / expected - 1) * 100)}%,`
							.. ` plan: within 5%)`
					)
				end
			end
		end
	else
		memoryStart = nil
	end

	-- Stress ball.
	local handAt, held = HandPlace(elapsed)
	hand.Position = handAt
	if held then
		stress:GetDeformedReadTime()
		if not stressHeld and elapsed % 4 > 2.2 then
			stressHeld = true
			MeasureStress()
		end
	else
		stressHeld = false
	end

	-- Extreme: a deep fast press and a fast bend.
	local deepHead, deepBall = extremeHead, extremeBall
	if deepHead and deepBall and extremeShape and extremeRest and extremeAreas and extremeVolume then
		local t = elapsed % 2
		local touching = EXTREME.X + HEAD_RX + 0.7 - 0.9
		deepBall.Position = Vector3.new(touching, EXTREME.Y + 0.8 * math.sin(t * math.pi * 2), EXTREME.Z)
		Trail(deepBall, now)
		if t > 1.9 and elapsed > nextFace then
			nextFace = elapsed + 1
			MeasureHold(deepHead, extremeShape, extremeRest, extremeAreas, extremeVolume, deepBall, 0.7, "extreme head")
		else
			deepHead:GetDeformedReadTime()
		end
	end
	local fastFore = extremeFore
	if fastFore then
		fastFore.Transform = CFrame.Angles(0, 0, math.rad(Bend(elapsed, 0.5)))
	end
end)
