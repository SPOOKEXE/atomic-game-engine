--!strict
-- The name of the film in four letters of white fur with moss in it, and Tuft's horns on the U.
--
-- A letter is a few thick soft strokes. Each is a tube, and thousands of tufts stand on it: real strips
-- of a few triangles, so the edge of a letter is fur and not a picture of it. All turn their flat side
-- to the front, for nobody sees the title from anywhere else.

local Title = {}

-- Strokes in a letter one metre high: the points a stroke goes through and how thick it is.
type Stroke = { Points: { Vector3 }, Radius: number, Horned: boolean? }
type Letter = { Width: number, Strokes: { Stroke } }

local at = Vector3.new
local LETTERS: { Letter } = {
	{
		Width = 0.86,
		Strokes = {
			{ Points = { at(0.08, 0.86, 0), at(0.42, 0.9, 0.02), at(0.8, 0.84, 0) }, Radius = 0.16 },
			{ Points = { at(0.44, 0.86, 0), at(0.42, 0.45, 0.02), at(0.45, 0.12, 0) }, Radius = 0.165 },
		},
	},
	{
		Width = 0.84,
		Strokes = {
			{
				Points = { at(0.12, 0.84, 0), at(0.1, 0.42, 0), at(0.2, 0.17, 0.02), at(0.42, 0.11, 0.03), at(0.64, 0.18, 0.02), at(0.73, 0.42, 0), at(0.72, 0.84, 0) },
				Radius = 0.16,
				Horned = true,
			},
		},
	},
	{
		-- The F is open below its arms, so the last letter moves in.
		Width = 0.69,
		Strokes = {
			{ Points = { at(0.14, 0.87, 0), at(0.12, 0.5, 0.02), at(0.15, 0.12, 0) }, Radius = 0.165 },
			{ Points = { at(0.16, 0.88, 0), at(0.42, 0.87, 0.02), at(0.66, 0.91, 0) }, Radius = 0.15 },
			{ Points = { at(0.16, 0.5, 0), at(0.36, 0.49, 0.03), at(0.55, 0.52, 0) }, Radius = 0.138 },
		},
	},
	{
		Width = 0.86,
		Strokes = {
			{ Points = { at(0.06, 0.88, 0), at(0.42, 0.86, 0.02), at(0.8, 0.9, 0) }, Radius = 0.16 },
			{ Points = { at(0.42, 0.86, 0), at(0.44, 0.45, 0.02), at(0.41, 0.12, 0) }, Radius = 0.165 },
		},
	},
}

local GAP = 0.15
-- Tufts for each square metre of stroke.
local TUFTS = 8600
local TUFT_LENGTH, TUFT_WIDTH = 0.052, 0.0125

-- What a vertex is made of, in the whole part of its U.
local FUR, HORN, MOSS = 0, 1, 2

local SHADER = [[
#pragma parameter float clock = 0
#pragma parameter vec3 key = 0.6, 0.5, 0.6
void Vertex(inout VertexInput v) {
	// The tips give way to the wind, the roots do not.
	float tip = v.UV.y * v.UV.y;
	v.Position += tip * 0.008 * vec3(sin(clock * 1.9 + v.Local.x * 5.0 + v.Local.y * 3.0),
		0.4 * sin(clock * 2.7 + v.Local.x * 9.0), 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float kind = floor(i.MeshUV.x);
	float tone = fract(i.MeshUV.x);
	float along = i.MeshUV.y;
	bool horned = kind > 0.5 && kind < 1.5;
	vec3 fur = mix(vec3(0.66, 0.6, 0.52), vec3(0.96, 0.92, 0.84), smoothstep(0.0, 0.7, along)) * (0.94 + 0.06 * tone);
	vec3 moss = mix(vec3(0.05, 0.08, 0.02), vec3(0.17, 0.21, 0.07), along) * (0.7 + 0.6 * tone);
	vec3 colour = horned ? vec3(0.02, 0.018, 0.02) : (kind < 0.5 ? fur : moss);
	// The letters have a light of their own, so they read the same before any sky: a warm sun from one side
	// that goes round the curve of a stroke, and a cool shade opposite. The light of the place adds a little.
	float facing = dot(i.Normal, normalize(key));
	float sunny = smoothstep(-0.25, 0.9, facing);
	vec3 lit = mix(vec3(0.24, 0.23, 0.33), vec3(1.34, 1.18, 0.94), sunny) * (0.7 + 0.3 * along);
	o.Albedo = colour * (horned ? 1.0 : 0.3);
	o.Roughness = horned ? 0.35 : 0.95;
	o.Specular = horned ? 0.5 : 0.1;
	o.Occlusion = horned ? 1.0 : 0.6 + 0.4 * along;
	o.Emissive = colour * lit;
}
]]

local STRIDE = 32

-- Grows a mesh in two buffers that double when they are full.
local function writer()
	local vertices, indices = buffer.create(STRIDE * 4096), buffer.create(4 * 8192)
	local count, used = 0, 0
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
	local self = {}
	function self.Vertex(place: Vector3, normal: Vector3, u: number, v: number): number
		local offset = count * STRIDE
		if offset + STRIDE > buffer.len(vertices) then
			local bigger = buffer.create(buffer.len(vertices) * 2)
			buffer.copy(bigger, 0, vertices)
			vertices = bigger
		end
		buffer.writef32(vertices, offset, place.X)
		buffer.writef32(vertices, offset + 4, place.Y)
		buffer.writef32(vertices, offset + 8, place.Z)
		buffer.writef32(vertices, offset + 12, normal.X)
		buffer.writef32(vertices, offset + 16, normal.Y)
		buffer.writef32(vertices, offset + 20, normal.Z)
		buffer.writef32(vertices, offset + 24, u)
		buffer.writef32(vertices, offset + 28, v)
		low, high = low:Min(place), high:Max(place)
		count += 1
		return count - 1
	end
	function self.Triangle(a: number, b: number, c: number)
		if used * 4 + 12 > buffer.len(indices) then
			local bigger = buffer.create(buffer.len(indices) * 2)
			buffer.copy(bigger, 0, indices)
			indices = bigger
		end
		buffer.writeu32(indices, used * 4, a)
		buffer.writeu32(indices, used * 4 + 4, b)
		buffer.writeu32(indices, used * 4 + 8, c)
		used += 3
	end
	function self.Finish(mesh: EditableMesh): (Vector3, Vector3)
		local exactVertices, exactIndices = buffer.create(count * STRIDE), buffer.create(used * 4)
		buffer.copy(exactVertices, 0, vertices, 0, count * STRIDE)
		buffer.copy(exactIndices, 0, indices, 0, used * 4)
		assert(
			mesh:SetGeometryFromBuffer(
				{ VertexCount = count, Stride = STRIDE, Position = 0, Normal = 12, UV = 24 },
				exactVertices,
				exactIndices
			),
			"Tuft: a letter of the title was refused as a mesh"
		)
		return low, high
	end
	return self
end

-- The tube of a stroke at `along` 0 to 1 and `round` in radians: a place on it and the way out.
-- Its ends are round, and its thickness is a little uneven, as something stuffed by hand.
local function surface(way: Spline, stroke: Stroke, along: number, round: number): (Vector3, Vector3)
	local radius = stroke.Radius
	local cap = radius / math.max(way.Length, 1e-3)
	local inside = math.clamp(along, cap * 0.5, 1 - cap * 0.5)
	local beyond = (along - inside) / (cap * 0.5)
	local middle = way:PositionAtDistance(inside * way.Length)
	local ahead = way:Tangent(way:ParameterAtDistance(inside * way.Length))
	local side = ahead:Cross(Vector3.zAxis).Unit
	local around = side * math.cos(round) + Vector3.zAxis * math.sin(round) * 0.82
	local lean = math.clamp(beyond, -1, 1)
	local normal = (around * math.sqrt(1 - lean * lean) + ahead * lean).Unit
	local uneven = 1 + 0.05 * math.sin(along * 9 + radius * 90) + 0.04 * math.sin(round * 2 + along * 14)
	return middle + normal * radius * uneven, normal
end

local AROUND, ALONG = 14, 26

local function buildLetter(letter: Letter, seed: number, mesh: EditableMesh): (Vector3, Vector3)
	local out = writer()
	local random = Random.new(seed)
	for _, stroke in letter.Strokes do
		local way = Spline.new(stroke.Points)
		local rows: { { number } } = {}
		for step = 0, ALONG do
			local row = {}
			for turn = 0, AROUND do
				-- The skin under the fur sits a little deep, so no bald patch shines through.
				local place, normal = surface(way, stroke, step / ALONG, turn / AROUND * math.pi * 2)
				row[turn] = out.Vertex(place - normal * 0.012, normal, FUR + 0.5, 0.25)
			end
			rows[step] = row
		end
		for step = 0, ALONG - 1 do
			for turn = 0, AROUND - 1 do
				local a, b, c, d = rows[step][turn], rows[step][turn + 1], rows[step + 1][turn], rows[step + 1][turn + 1]
				out.Triangle(a, b, c)
				out.Triangle(b, d, c)
				out.Triangle(a, c, b)
				out.Triangle(b, c, d)
			end
		end

		local tufts = math.floor(TUFTS * way.Length * stroke.Radius * math.pi * 2)
		for _ = 1, tufts do
			local along, round = random:NextNumber(), random:NextNumber() * math.pi * 2
			local root, normal = surface(way, stroke, along, round)
			if normal.Z < -0.35 then
				continue
			end
			-- Moss sits where rain would keep it wet: in patches, on what looks up.
			-- On the U that is its foot: in the bowl a green patch would look like a stain.
			local wet = if stroke.Horned then 0.62 - root.Y * 2.2 - math.max(normal.Y, 0) * 1.4 else normal.Y * 0.32
			local damp = math.noise(root.X * 4.2 + seed, root.Y * 4.2, 3.7) + wet
			local mossy = damp > 0.42
			-- Neighbours lean the same way, which is what makes tufts out of hairs.
			local clump = Vector3.new(
				math.noise(root.X * 13, root.Y * 13, seed + 0.3),
				math.noise(root.X * 13, root.Y * 13, seed + 7.3),
				0
			)
			local lean = normal * 0.62 + clump * 0.75 + at(0.05, -0.55, 0.1) + at(random:NextNumber() - 0.5, random:NextNumber() - 0.5, random:NextNumber() - 0.5) * 0.18
			local long = TUFT_LENGTH * (0.65 + 0.7 * random:NextNumber()) * (if mossy then 0.45 else 1)
			local tip = root + lean.Unit * long + at(0, -0.02, 0)
			local bend = root + (normal * 0.62 + lean.Unit * 0.38) * long * 0.5
			local across = (tip - root):Cross(Vector3.zAxis)
			if across.Magnitude < 1e-4 then
				continue
			end
			local half = across.Unit * TUFT_WIDTH * (if mossy then 0.8 else 0.5) * (0.7 + 0.6 * random:NextNumber())
			local shade = (normal * 0.8 + Vector3.zAxis * 0.35).Unit
			local u = (if mossy then MOSS else FUR) + random:NextNumber() * 0.98
			local a = out.Vertex(root - half, shade, u, 0)
			local b = out.Vertex(root + half, shade, u, 0)
			local c = out.Vertex(bend - half * 0.8, shade, u, 0.55)
			local d = out.Vertex(bend + half * 0.8, shade, u, 0.55)
			local e = out.Vertex(tip, shade, u, 1)
			for _, corners in { { a, b, c }, { b, d, c }, { c, d, e } } do
				out.Triangle(corners[1], corners[2], corners[3])
			end
		end

		if stroke.Horned then
			for _, side in { -1, 1 } do
				local foot = stroke.Points[if side < 0 then 1 else #stroke.Points] + at(0, stroke.Radius * 0.6, 0.02)
				local horn = Spline.new({ foot, foot + at(0.045 * side, 0.12, 0), foot + at(0.02 * side, 0.27, 0) })
				local before: { number }? = nil
				for step = 0, 10 do
					local along = step / 10
					local middle = horn:Position(along)
					local ring = {}
					for turn = 0, 10 do
						local angle = turn / 10 * math.pi * 2
						local normal = Vector3.new(math.cos(angle), 0.25, math.sin(angle)).Unit
						ring[turn] = out.Vertex(middle + normal * 0.052 * (1 - along) ^ 0.7, normal, HORN + 0.5, 0)
					end
					if before ~= nil then
						for turn = 0, 9 do
							out.Triangle(before[turn], ring[turn], before[turn + 1])
							out.Triangle(before[turn + 1], ring[turn], ring[turn + 1])
						end
					end
					before = ring
				end
			end
		end
	end
	return out.Finish(mesh)
end

type Piece = { Part: MeshPart, Material: Material, Size: Vector3, Middle: Vector3 }
export type Card = {
	-- Puts the title before the eye, `seconds` after it began to show.
	Show: (eye: CFrame, fieldOfView: number, seconds: number) -> (),
	Hide: () -> (),
}

-- Where the light of the letters comes from, as the eye sees it: from the right, above and a little before
-- them, so that the left of every stroke lies in its own shade.
local KEY = at(0.82, 0.48, 0.32)
-- Metres from the eye, seconds from one letter to the next, and seconds one takes to be there.
local AWAY, APART, ARRIVE = 3, 0.16, 0.9
-- The height of a letter, and how far the middle of the word is over the picture's and to its left, as parts of the
-- picture's height.
local HIGH, UP, LEFT = 0.2, 0.31, 0.1

-- How large a letter is, `along` 0 to 1 of its coming: it swells up like wool that was pressed flat, a little too far,
-- and settles. It is whole from the first picture on, for one that fades in would be a grid of dots.
local PUFF = 1.1
local function swell(along: number): number
	local left = along - 1
	return 1 + (PUFF + 1) * left ^ 3 + PUFF * left ^ 2
end

function Title.new(parent: Instance): Card
	local shader = Instance.new("ShaderScript")
	shader.Name = "TuftTitleFur"
	shader.Source = SHADER
	shader.Parent = workspace

	local wings = Instance.new("Folder")
	wings.Name = "TuftTitleWaiting"
	wings.Parent = game:GetService("ReplicatedStorage")
	local word = Instance.new("Model")
	word.Name = "TuftTitle"

	local function piece(name: string, from: Vector3, build: (EditableMesh) -> (Vector3, Vector3)): Piece
		local mesh = Instance.new("EditableMesh")
		mesh.Name = name
		mesh.Parent = word
		local low, high = build(mesh)
		local part = Instance.new("MeshPart")
		part.Name = name
		part.Anchored = true
		part.CanCollide = false
		part.CastShadow = false
		part.MeshId = mesh.ContentId
		part.Size = high - low
		local material = Instance.new("Material")
		material.Shader = shader.Name
		material.Parent = part
		part.Parent = word
		return { Part = part, Material = material, Size = high - low, Middle = (low + high) / 2 + from }
	end

	local pieces: { Piece } = {}
	local x = 0
	for index, letter in LETTERS do
		pieces[index] = piece(`Letter {index}`, at(x, -0.5, 0), function(mesh)
			return buildLetter(letter, index * 17, mesh)
		end)
		x += letter.Width + GAP
	end
	for _, one in pieces do
		one.Middle -= at((x - GAP) / 2, 0, 0)
	end
	word.Parent = wings
	local shown = false

	return {
		Show = function(eye: CFrame, fieldOfView: number, seconds: number)
			if not shown then
				shown = true
				word.Parent = parent
			end
			local tall = 2 * AWAY * math.tan(math.rad(fieldOfView) / 2)
			local scale = tall * HIGH
			for index, piece in pieces do
				local arrived = math.clamp((seconds - (index - 1) * APART) / ARRIVE, 0, 1)
				-- Each grows about its own middle, so the word stands where it will stay.
				piece.Part.CFrame = eye * CFrame.new(piece.Middle * scale + at(-tall * LEFT, tall * UP, -AWAY))
				-- Before its time it is there too small to see, so that its mesh is loaded when it grows.
				piece.Part.Size = piece.Size * scale * math.max(swell(arrived), 0.001)
				piece.Material:SetMaterialParameter("clock", seconds)
				piece.Material:SetMaterialParameter("key", eye:VectorToWorldSpace(KEY))
			end
		end,
		Hide = function()
			if shown then
				shown = false
				word.Parent = wings
			end
		end,
	}
end

return Title
