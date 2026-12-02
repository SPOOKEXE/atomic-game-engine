--!strict
-- The triangle mirror facets of a geodesic ico-sphere, shared by the scenes that
-- build them so every scene's facets are constructed identically.
--
-- `Build` makes one `MeshPart` cell per facet of an ico-sphere centred on the
-- origin: the outer triangle on the sphere, the same triangle pulled `Shell`
-- studs towards the centre, and three side walls. Neighbouring cells' side walls
-- lie on the same plane through the centre, so the cells tile a spherical shell
-- exactly. Each cell's frame has -Z pointing outward, because a `SurfaceCamera`
-- on the `Front` face reflects along -Z, and the outer triangle lies on the box's
-- front face. The mesh is centred on its own bounding box and the part is sized
-- to that box, so the renderer draws it at scale one.

local MirrorFacets = {}

export type Options = {
	Subdivisions: number,
	Radius: number,
	Shell: number,
	SurfaceSize: Vector3,
	Colour: Color3,
	-- Zero mirrors every facet; a positive count spreads that many cameras.
	MirrorLimit: number,
	Parent: Instance,
	MeshParent: Instance,
}

export type Facet = {
	Part: MeshPart,
	-- The part's placement with the sphere's centre at the origin.
	Local: CFrame,
	-- The outer triangle's corners, centroid and outward normal, in the same space.
	Corners: { Vector3 },
	Centroid: Vector3,
	Outward: Vector3,
}

type Point = { number }
type Face = { number }
type Shape = { Mesh: EditableMesh, Size: Vector3, Middle: Point }

-- Points are plain number triples, so every step runs in double precision and a
-- vertex shared by six facets is the same value for all of them.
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

-- The vertices on the unit sphere and the faces of an ico-sphere split
-- `subdivisions` times. Each split shares the midpoint of an edge between the
-- two faces on it, and puts it on the sphere, so a later level splits the
-- curved triangles rather than the flat ones.
local function icoSphere(subdivisions: number): ({ Point }, { Face })
	local phi = (1 + math.sqrt(5)) / 2
	local vertices: { Point } = {
		{ -1, phi, 0 },
		{ 1, phi, 0 },
		{ -1, -phi, 0 },
		{ 1, -phi, 0 },
		{ 0, -1, phi },
		{ 0, 1, phi },
		{ 0, -1, -phi },
		{ 0, 1, -phi },
		{ phi, 0, -1 },
		{ phi, 0, 1 },
		{ -phi, 0, -1 },
		{ -phi, 0, 1 },
	}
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
	for _ = 1, subdivisions do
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
			table.insert(split, { face[1], ab, ca })
			table.insert(split, { face[2], bc, ab })
			table.insert(split, { face[3], ca, bc })
			table.insert(split, { ab, bc, ca })
		end
		faces = split
	end
	return vertices, faces
end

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

-- Edge lengths in winding order from the first corner, as a key.
local function lengthKey(a: Point, b: Point, c: Point): string
	local function length(from: Point, to: Point): string
		local offset = sub(to, from)
		return string.format("%.6f", math.sqrt(dot(offset, offset)))
	end
	return `{length(a, b)}|{length(b, c)}|{length(c, a)}`
end

-- Builds the facets, parented to `options.Parent` and placed with the sphere's
-- centre at the origin, and returns them with how many got a camera.
--
-- Congruent facets share one mesh, keyed by their edge lengths in winding order
-- from the corner the key starts at. A mesh is built in its facet's own frame,
-- and every facet with the same key has the same corners in its frame, so one
-- mesh serves them all; a subdivided ico-sphere has a few dozen facet shapes.
function MirrorFacets.Build(options: Options): ({ Facet }, number)
	local vertices, faces = icoSphere(options.Subdivisions)
	for index, at in vertices do
		vertices[index] = scale(at, options.Radius)
	end

	local inner = (options.Radius - options.Shell) / options.Radius
	local wanted = if options.MirrorLimit <= 0 then #faces else math.min(options.MirrorLimit, #faces)
	local stride = math.max(math.floor(#faces / wanted), 1)
	local mirrored = 0

	local shapes: { [string]: Shape } = {}
	local facets: { Facet } = {}

	for index, face in faces do
		local a = vertices[face[1]]
		local b = vertices[face[2]]
		local c = vertices[face[3]]

		-- Wound counter-clockwise seen from outside.
		local outward = unit(cross(sub(b, a), sub(c, a)))
		if dot(outward, add(add(a, b), c)) < 0 then
			outward = scale(outward, -1)
			b, c = c, b
		end

		-- Start from the rotation of the winding whose key sorts first, so every
		-- facet of one shape picks the same corner.
		local key = lengthKey(a, b, c)
		for _ = 1, 2 do
			a, b, c = b, c, a
			local turned = lengthKey(a, b, c)
			if turned < key then
				key = turned
			end
		end
		while lengthKey(a, b, c) ~= key do
			a, b, c = b, c, a
		end

		-- X along an edge, Z inward, Y completing a right-handed frame.
		local axisX = unit(sub(b, a))
		local axisZ = scale(outward, -1)
		local axisY = cross(axisZ, axisX)

		local shape = shapes[key]
		if shape == nil then
			local corners = { a, b, c, scale(a, inner), scale(b, inner), scale(c, inner) }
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
			mesh.Parent = options.MeshParent

			local centred: { Point } = {}
			local inside = { 0, 0, 0 }
			for at, point in projected do
				centred[at] = sub(point, middle)
				inside = add(inside, scale(centred[at], 1 / 6))
			end
			addPolygon(mesh, { centred[1], centred[2], centred[3] }, inside)
			addPolygon(mesh, { centred[4], centred[5], centred[6] }, inside)
			for edge = 1, 3 do
				local next = edge % 3 + 1
				addPolygon(mesh, { centred[edge], centred[next], centred[next + 3], centred[edge + 3] }, inside)
			end

			shape = { Mesh = mesh, Size = vector(sub(most, least)), Middle = middle }
			shapes[key] = shape
		end
		local middle = shape.Middle

		local origin = add(a, add(add(scale(axisX, middle[1]), scale(axisY, middle[2])), scale(axisZ, middle[3])))
		local frame = CFrame.fromMatrix(vector(origin), vector(axisX), vector(axisY), vector(axisZ))

		local part = Instance.new("MeshPart")
		part.Name = `Facet_{index}`
		part.Anchored = true
		part.CanCollide = false
		part.CanQuery = false
		part.CanTouch = false
		part.Size = shape.Size
		part.CFrame = frame
		part.Color = options.Colour
		part.MeshId = shape.Mesh.ContentId
		part.Parent = options.Parent

		if (index - 1) % stride == 0 and mirrored < wanted then
			local eye = Instance.new("SurfaceCamera")
			eye.Name = `FacetCamera_{index}`
			eye.SurfaceSize = options.SurfaceSize
			eye.Face = Enum.NormalId.Front
			-- Only the outer face reflects: a closed shell is never seen from
			-- behind a facet, so a viewer there costs no capture.
			eye.DoubleSided = false
			eye.Parent = part
			mirrored += 1
		end

		table.insert(facets, {
			Part = part,
			Local = frame,
			Corners = { vector(a), vector(b), vector(c) },
			Centroid = vector(scale(add(add(a, b), c), 1 / 3)),
			Outward = vector(outward),
		})
	end

	return facets, mirrored
end

return MirrorFacets
