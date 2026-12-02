--!strict
-- A rotating glass ball of triangle mirrors over a disco floor.
--
-- The ball is a geodesic ico-sphere: every vertex lies exactly on the sphere and
-- every facet is one triangular mirror cell that shares its three edges with its
-- neighbours, so the shell is closed with no gaps and no overlaps. The floor is a
-- disc of 1x1-stud glowing tiles whose colours ripple outward, which gives every
-- facet a bright, moving picture to reflect.
--
-- Run with client --script StressMirrors.luau, or import it from Studio's example menu.
-- SUBDIVISIONS controls the facet count: 20, 80, 320, then 1,280. RADIUS scales the ball.

local SUBDIVISIONS = 2
local RADIUS = 12

-- Zero mirrors every facet. A positive count limits cameras for a smaller stress scene.
local MIRROR_LIMIT = 0

-- The largest texture each mirror renders into. The renderer sizes each capture to
-- the screen area its facet covers, so this is a ceiling rather than the usual size.
local SURFACE_SIZE = Vector3.new(512, 512, 0)

-- How deep each mirror cell reaches towards the centre, in studs.
local SHELL = 0.6

-- How high the ball hangs, measured to its centre, and how fast it turns.
local HEIGHT = RADIUS + 5
local SPIN = 0.35

-- The disco floor: a disc of 1x1-stud tiles centred under the ball.
local FLOOR_RADIUS = 22
local TILE_HEIGHT = 0.2
local BEAT = 0.5

local RunService = game:GetService("RunService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

-- One level of mirror-in-mirror. Every pane of a ball can see most of the others,
-- so the measured depth would climb at every level and the passes would multiply.
workspace.SurfaceBounces = 1

-- --- the ico-sphere ----------------------------------------------------------
--
-- Points are kept as plain number triples, so every step runs in double
-- precision and a vertex shared by six facets is the same value for all of them.
-- Only the final mesh positions and frames are rounded to `Vector3`.

type Point = { number }
type Face = { number }

local function add(a: Point, b: Point): Point
	return { a[1] + b[1], a[2] + b[2], a[3] + b[3] }
end

local function sub(a: Point, b: Point): Point
	return { a[1] - b[1], a[2] - b[2], a[3] - b[3] }
end

local function scale(a: Point, s: number): Point
	return { a[1] * s, a[2] * s, a[3] * s }
end

local function dot(a: Point, b: Point): number
	return a[1] * b[1] + a[2] * b[2] + a[3] * b[3]
end

local function cross(a: Point, b: Point): Point
	return { a[2] * b[3] - a[3] * b[2], a[3] * b[1] - a[1] * b[3], a[1] * b[2] - a[2] * b[1] }
end

local function unit(a: Point): Point
	return scale(a, 1 / math.sqrt(dot(a, a)))
end

local function vector(a: Point): Vector3
	return Vector3.new(a[1], a[2], a[3])
end

-- The golden ratio, which is what makes twelve points on a sphere regular.
local PHI = (1 + math.sqrt(5)) / 2

local vertices: { Point } = {
	{ -1, PHI, 0 },
	{ 1, PHI, 0 },
	{ -1, -PHI, 0 },
	{ 1, -PHI, 0 },
	{ 0, -1, PHI },
	{ 0, 1, PHI },
	{ 0, -1, -PHI },
	{ 0, 1, -PHI },
	{ PHI, 0, -1 },
	{ PHI, 0, 1 },
	{ -PHI, 0, -1 },
	{ -PHI, 0, 1 },
}

-- Every base vertex is put on the unit sphere before splitting, and every
-- midpoint is put on it as it is made, so a later level splits the curved
-- triangles rather than the flat ones.
for index, at in vertices do
	vertices[index] = unit(at)
end

local faces: { Face } = {
	{ 1, 12, 6 },
	{ 1, 6, 2 },
	{ 1, 2, 8 },
	{ 1, 8, 11 },
	{ 1, 11, 12 },
	{ 2, 6, 10 },
	{ 6, 12, 5 },
	{ 12, 11, 3 },
	{ 11, 8, 7 },
	{ 8, 2, 9 },
	{ 4, 10, 5 },
	{ 4, 5, 3 },
	{ 4, 3, 7 },
	{ 4, 7, 9 },
	{ 4, 9, 10 },
	{ 5, 10, 6 },
	{ 3, 5, 12 },
	{ 7, 3, 11 },
	{ 9, 7, 8 },
	{ 10, 9, 2 },
}

-- Each edge's midpoint is made once and shared by the two faces on that edge.
-- Without the cache the two faces would get separate vertices and the shell
-- would only meet where rounding happened to agree.
for _ = 1, SUBDIVISIONS do
	local split: { Face } = {}
	local shared: { [string]: number } = {}

	local function midpoint(a: number, b: number): number
		local key = if a < b then `{a}_{b}` else `{b}_{a}`
		local found = shared[key]
		if found ~= nil then
			return found
		end

		table.insert(vertices, unit(add(vertices[a], vertices[b])))
		shared[key] = #vertices
		return #vertices
	end

	for _, face in faces do
		local ab = midpoint(face[1], face[2])
		local bc = midpoint(face[2], face[3])
		local ca = midpoint(face[3], face[1])

		-- The corner triangles keep their parent's winding, and so does the
		-- middle one taken in the same order.
		table.insert(split, { face[1], ab, ca })
		table.insert(split, { face[2], bc, ab })
		table.insert(split, { face[3], ca, bc })
		table.insert(split, { ab, bc, ca })
	end

	faces = split
end

for index, at in vertices do
	vertices[index] = scale(at, RADIUS)
end

workspace.MaxSurfaces = #faces

-- --- the facets --------------------------------------------------------------
--
-- Each facet is one `MeshPart` cell: the outer triangle on the sphere, the same
-- triangle pulled `SHELL` studs towards the centre, and three side walls. The
-- side walls of neighbouring cells lie on the same plane through the centre, so
-- the cells tile a spherical shell exactly.
--
-- The cell's frame has -Z pointing outward, because a `SurfaceCamera` on the
-- `Front` face reflects along -Z. The outer triangle sits on the frame's z = 0
-- plane, which is the box's front face, so the reflecting plane and the
-- triangle are the same plane. The mesh is centred on its own bounding box and
-- the part is sized to that box, so the renderer draws it at scale one.

type Tile = { Body: MeshPart, Local: CFrame }

local tiles: { Tile } = {}

-- The two lists `BulkMoveTo` takes. The bodies never change; the placements are
-- overwritten in place every frame.
local bodies: { Instance } = {}
local placements: { CFrame } = {}

-- Which facets get a camera, spread rather than taken from the front of the
-- list, because subdivision emits a base triangle's children together.
local wanted = if MIRROR_LIMIT <= 0 then #faces else math.min(MIRROR_LIMIT, #faces)
local stride = math.max(math.floor(#faces / wanted), 1)
local mirrored = 0

local INNER = (RADIUS - SHELL) / RADIUS
local GLASS = Color3.new(0.88, 0.90, 0.94)

-- Adds one flat polygon (three or four corners in order) to `mesh`, wound so its
-- normal points away from `inside`. Each face gets its own vertices so the
-- normals stay flat rather than being averaged across the cell's edges.
local function addPolygon(mesh: EditableMesh, corners: { Point }, inside: Point)
	local normal = unit(cross(sub(corners[2], corners[1]), sub(corners[3], corners[1])))
	local middle = { 0, 0, 0 }
	for _, corner in corners do
		middle = add(middle, scale(corner, 1 / #corners))
	end
	if dot(normal, sub(middle, inside)) < 0 then
		local reversed: { Point } = {}
		for at = #corners, 1, -1 do
			table.insert(reversed, corners[at])
		end
		corners = reversed
		normal = scale(normal, -1)
	end

	local ids: { number } = {}
	for _, corner in corners do
		table.insert(ids, mesh:AddVertex(vector(corner), vector(normal)))
	end
	for at = 2, #ids - 1 do
		mesh:AddTriangle(ids[1], ids[at], ids[at + 1])
	end
end

for index, face in faces do
	local a = vertices[face[1]]
	local b = vertices[face[2]]
	local c = vertices[face[3]]

	local outward = unit(cross(sub(b, a), sub(c, a)))
	if dot(outward, add(add(a, b), c)) < 0 then
		outward = scale(outward, -1)
	end

	-- X along an edge, Z inward, Y completing a right-handed frame.
	local axisX = unit(sub(b, a))
	local axisZ = scale(outward, -1)
	local axisY = cross(axisZ, axisX)

	local corners = { a, b, c, scale(a, INNER), scale(b, INNER), scale(c, INNER) }

	-- Every corner in the frame's axes, measured from `a`.
	local projected: { Point } = {}
	local least = { math.huge, math.huge, math.huge }
	local most = { -math.huge, -math.huge, -math.huge }
	for _, corner in corners do
		local offset = sub(corner, a)
		local at = { dot(offset, axisX), dot(offset, axisY), dot(offset, axisZ) }
		table.insert(projected, at)
		for axis = 1, 3 do
			least[axis] = math.min(least[axis], at[axis])
			most[axis] = math.max(most[axis], at[axis])
		end
	end
	local middle = scale(add(least, most), 0.5)

	local mesh = Instance.new("EditableMesh")
	mesh.Name = `FacetMesh_{index}`
	mesh.Parent = ReplicatedStorage

	local centred: { Point } = {}
	for at, point in projected do
		centred[at] = sub(point, middle)
	end
	local inside = scale(add(add(centred[1], centred[2]), add(add(centred[3], centred[4]), add(centred[5], centred[6]))), 1 / 6)
	addPolygon(mesh, { centred[1], centred[2], centred[3] }, inside)
	addPolygon(mesh, { centred[4], centred[5], centred[6] }, inside)
	for edge = 1, 3 do
		local next = edge % 3 + 1
		addPolygon(mesh, { centred[edge], centred[next], centred[next + 3], centred[edge + 3] }, inside)
	end

	local origin = add(a, add(add(scale(axisX, middle[1]), scale(axisY, middle[2])), scale(axisZ, middle[3])))
	local frame = CFrame.fromMatrix(vector(origin), vector(axisX), vector(axisY), vector(axisZ))

	local tile = Instance.new("MeshPart")
	tile.Name = `Facet_{index}`
	tile.Anchored = true
	tile.Size = vector(sub(most, least))
	tile.CFrame = CFrame.new(Vector3.new(0, HEIGHT, 0)) * frame
	tile.Color = GLASS
	tile.MeshId = mesh.ContentId
	tile.Parent = workspace

	if (index - 1) % stride == 0 and mirrored < wanted then
		local eye = Instance.new("SurfaceCamera")
		eye.Name = `FacetCamera_{index}`
		eye.SurfaceSize = SURFACE_SIZE
		eye.Face = Enum.NormalId.Front
		eye.Parent = tile
		mirrored += 1
	end

	table.insert(tiles, { Body = tile, Local = frame })
	bodies[#tiles] = tile
	placements[#tiles] = tile.CFrame
end

-- --- the room ----------------------------------------------------------------
--
-- Coloured pillars in a ring and a glowing floor give each facet a recognisable
-- slice of the room, so a facet showing the wrong slice is visible by eye.

-- Clear of a baseplate's top face at y = 0, so the two never share a plane.
local GROUND_LIFT = 0.01

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(160, 1, 160)
floor.CFrame = CFrame.new(Vector3.new(0, -0.5 + GROUND_LIFT, 0))
floor.Color = Color3.new(0.16, 0.17, 0.20)
floor.Parent = workspace

local PILLARS = 10
for index = 1, PILLARS do
	local angle = (index / PILLARS) * math.pi * 2
	local pillar = Instance.new("Part")
	pillar.Name = `Pillar_{index}`
	pillar.Anchored = true
	pillar.Size = Vector3.new(3, 6 + index * 1.6, 3)
	pillar.CFrame = CFrame.new(Vector3.new(math.cos(angle) * 42, (6 + index * 1.6) / 2, math.sin(angle) * 42))
	pillar.Color = Color3.new(0.15 + index * 0.08, 0.85 - index * 0.06, 0.35 + index * 0.05)
	pillar.Parent = workspace
end

-- --- the disco floor ---------------------------------------------------------
--
-- Every tile shows the palette colour for its ring and the current beat, so the
-- colours ripple outward from under the ball. The tiles are kept nearest-first,
-- and each frame repaints the next slice of that list, so one beat's repaint is
-- spread over the beat instead of rewriting every tile on one frame.

local PALETTE = {
	Color3.fromRGB(255, 40, 120),
	Color3.fromRGB(255, 150, 20),
	Color3.fromRGB(250, 240, 40),
	Color3.fromRGB(40, 240, 90),
	Color3.fromRGB(30, 200, 255),
	Color3.fromRGB(120, 60, 255),
}

type DiscoTile = { Body: Part, Ring: number, Distance: number }

local disco: { DiscoTile } = {}
local floorTop = GROUND_LIFT
for x = -FLOOR_RADIUS, FLOOR_RADIUS - 1 do
	for z = -FLOOR_RADIUS, FLOOR_RADIUS - 1 do
		local centreX, centreZ = x + 0.5, z + 0.5
		local distance = math.sqrt(centreX * centreX + centreZ * centreZ)
		if distance <= FLOOR_RADIUS then
			local tile = Instance.new("Part")
			tile.Name = "DiscoTile"
			tile.Anchored = true
			tile.Size = Vector3.new(1, TILE_HEIGHT, 1)
			tile.CFrame = CFrame.new(Vector3.new(centreX, floorTop + TILE_HEIGHT / 2, centreZ))
			tile.EmissiveStrength = 0.35
			tile.Parent = workspace
			table.insert(disco, { Body = tile, Ring = math.floor(distance / 2), Distance = distance })
		end
	end
end

table.sort(disco, function(left: DiscoTile, right: DiscoTile): boolean
	return left.Distance < right.Distance
end)

-- The glow is tinted with the tile's colour; an untinted glow is white.
local function paint(tile: DiscoTile, beat: number)
	local colour = PALETTE[(tile.Ring - beat) % #PALETTE + 1]
	tile.Body.Color = colour
	tile.Body.EmissiveTint = colour
end

for _, tile in disco do
	paint(tile, 0)
end

print(
	string.format(
		"stressmirrors: %d facets at subdivision %d, %d of them mirrors, %d disco tiles",
		#faces,
		SUBDIVISIONS,
		mirrored,
		#disco
	)
)

-- --- the camera --------------------------------------------------------------
--
-- Inside the pillar ring and a little below the ball's middle, so most facets
-- in view face down far enough to show the disco floor.

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "Camera")
demoCamera:SetAttribute("FieldOfView", 60)
demoCamera:SetAttribute("FarPlaneZ", 600)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, HEIGHT - 3, 44), Vector3.new(0, HEIGHT - 4, 0)))

-- --- the turn ----------------------------------------------------------------
--
-- The ball turns so each facet sweeps through the whole room: a reflection
-- placed wrongly slides the wrong way, and a facet that is not reflecting stays
-- the same colour while its neighbours change.

local elapsed = 0
local painted = 0
local paintedBeat = 0

RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta

	local ball = CFrame.new(Vector3.new(0, HEIGHT, 0)) * CFrame.fromOrientation(0, elapsed * SPIN, elapsed * SPIN * 0.4)

	for at, tile in tiles do
		placements[at] = ball * tile.Local
	end

	-- One call moves every facet; a per-facet `CFrame =` crosses the language
	-- boundary once per facet.
	workspace:BulkMoveTo(bodies, placements)

	-- Repaint up to where this beat's ripple has reached, first finishing the
	-- previous beat's ripple if a new beat has started.
	local beat = math.floor(elapsed / BEAT)
	if beat ~= paintedBeat then
		for at = painted + 1, #disco do
			paint(disco[at], paintedBeat)
		end
		painted = 0
		paintedBeat = beat
	end
	local reached = math.floor((elapsed / BEAT - beat) * #disco)
	for at = painted + 1, reached do
		paint(disco[at], beat)
	end
	painted = math.max(painted, reached)
end)
