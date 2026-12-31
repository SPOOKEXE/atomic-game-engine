--!strict
-- A rabbit that sits up before a photographer's paper, made after a portrait.
--
-- Its skin is a mesh of 12,000 triangles and all its hair is one `engine.Fur` coat: slices through a volume that the shader
-- fills with locks of lying hair. `source/rabbit.py` carves the mesh and paints the two pictures of the coat: the colour,
-- and how long the hair is and which way it lies at each place. The eyes are glossy balls and the whiskers are thin tubes.

local Measures = require(script.Measures)

local FurRabbit = {}

-- Metres for the height of the rabbit from the ground to the tips of its ears, or nearly.
local TALL = 1.6
local HOME = "demoassets/Fur/"

-- Fine hair in locks that lie the way the coat's picture says. docs/engine/SHELLS.md has every property.
local HAIR = {
	Drawn = Enum.StrandDrawing.Curves,
	Lying = true,
	Strands = 800,
	Tufts = 230,
	Clump = 0.5,
	Loose = 0.7,
	Comb = 2.6,
	Stray = 0.42,
	Uneven = 0.7,
	Scatter = 1,
	RootWidth = 1.1,
	MiddleWidth = 0.95,
	TipWidth = 0.1,
	MiddleAt = 0.6,
	Mixed = 0.5,
	Smooth = 0.3,
	BiomeSize = 0.18,
	BiomeClump = 0.3,
	BiomeLength = 0.25,
	RootColor = Color3.new(0.85, 0.8, 0.75),
	MiddleColor = Color3.new(1, 0.98, 0.96),
	TipColor = Color3.new(1.14, 1.14, 1.14),
	Shade = 0.6,
	StrandTint = 1,
	TuftTint = 0.45,
	Layers = 14,
	Accent = 0.2,
	AccentShare = 0.06,
}
-- What the lengths of the coat are shares of, in metres.
local SIZE = TALL / 2

-- A wet, nearly black eye, brown where light falls through it, that mirrors the photographer's window.
local EYE = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 n = normalize(i.Normal), back = reflect(-i.View, n);
	// Up to the camera's right, whichever way the eye looks.
	vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), i.View)), top = cross(i.View, side);
	vec2 at = vec2(dot(back, side), dot(back, top)) - vec2(0.42, 0.70);
	vec2 edge = abs(vec2(at.x * 0.88 + at.y * 0.47, at.y * 0.88 - at.x * 0.47)) - vec2(0.08, 0.18);
	float window = dot(back, i.View) > 0.0 ? 1.0 - smoothstep(-0.03, 0.03, max(edge.x, edge.y)) : 0.0;
	float low = smoothstep(0.2, 1.0, dot(n, normalize(i.View - side * 0.7 - top * 0.6)));
	o.Albedo = i.Tint.rgb * mix(0.1, 0.7, low * low);
	o.Emissive = vec3(1.7) * window + vec3(0.016, 0.017, 0.02) * smoothstep(-0.2, 1.0, back.y);
	o.Roughness = 0.35;
	o.Specular = 0.12;
}
]]

-- A sheet of paper in the light of large lamps: even, with a shade that is soft because the lamps are. No sun falls on it,
-- so the shade is that of a few balls in the place of the rabbit, each seen before a lamp as wide as a window.
local PAPER = [[
#pragma parameter vec3 middle = 0, 0, 0 // of the mesh, from the place under the rabbit
#pragma parameter float tall = 1
#pragma parameter vec3 paper = 0.60, 0.605, 0.70
void Vertex(inout VertexInput v) {
	v.Attribute[0] = vec4(v.Local, 0.0);
	v.Attribute[1] = vec4(v.RestNormal, 0.0);
}
const int BALLS = 7;
const vec4 BALL[BALLS] = vec4[](
	vec4(0.02, 0.15, -0.02, 0.165), vec4(-0.05, 0.33, 0.04, 0.15), vec4(-0.12, 0.50, 0.08, 0.12), vec4(-0.14, 0.68, 0.10, 0.10),
	vec4(0.10, 0.05, 0.05, 0.075), vec4(0.00, 0.035, 0.22, 0.045), vec4(-0.24, 0.035, 0.02, 0.045)
);
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = (i.Attributes[0].xyz + middle) / tall, n = normalize(i.Attributes[1].xyz), lamp = normalize(vec3(-0.62, 0.62, 0.42));
	float lit = 1.0, open_ = 1.0;
	for (int index = 0; index < BALLS; index++) {
		vec3 to = BALL[index].xyz - p;
		float r = BALL[index].w, along = dot(to, lamp), far = length(to);
		float beside = length(to - lamp * along) - r;
		// How much of the lamp is left beside the ball: the further off it is, the softer its edge.
		if (along > 0.0) lit *= mix(1.0, smoothstep(-0.65, 0.65, beside / (0.02 + along * 0.75)), smoothstep(0.0, r, along + r * 0.5) * 0.75);
		open_ *= 1.0 - 0.75 * clamp(dot(n, to / far) * 0.5 + 0.5, 0.0, 1.0) * min(r * r / (far * far), 1.0);
	}
	float near = smoothstep(-0.4, 1.2, p.z) - 0.35 * smoothstep(0.3, 1.6, p.y);
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Roughness = 1.0;
	o.Emissive = paper * (1.0 + 0.28 * near) * mix(0.30, 1.0, lit) * mix(0.25, 1.0, open_);
}
]]

local function Dress(name: string, parent: Instance, values: { [string]: any }): Material
	local material = Instance.new("Material")
	material.Name = name
	for key, value in values do
		(material :: any)[key] = value
	end
	material.Parent = parent
	return material
end

local function Shader(name: string, source: string, parent: Instance)
	local shader = Instance.new("ShaderScript")
	shader.Name = name
	shader.Source = source
	shader.Parent = parent
end

-- The paper: flat on the ground, then up in a bend behind the rabbit. Its places are metres from the rabbit's.
local function Paper(store: Instance): (EditableMesh, Vector3, Vector3)
	local WIDE, FRONT, BACK, BEND, HIGH, COLUMNS = 5.4, 2.6, -1.5, 1.3, 3.6, 24
	local path = { { Vector3.new(0, 0.012, FRONT), Vector3.yAxis } }
	for step = 0, 12 do
		local turn = step / 12 * math.pi / 2
		local out = Vector3.new(0, math.cos(turn), math.sin(turn))
		table.insert(path, { Vector3.new(0, 0.012 + BEND, BACK) - out * BEND, out })
	end
	table.insert(path, { Vector3.new(0, HIGH, BACK - BEND), Vector3.zAxis })
	local middle = Vector3.new(0, HIGH / 2 + 0.006, (FRONT + BACK - BEND) / 2)
	local vertices, indices = {}, {}
	for row, at in path do
		for column = 0, COLUMNS do
			local across = Vector3.new((column / COLUMNS - 0.5) * WIDE, 0, 0)
			table.insert(vertices, { Position = at[1] + across - middle, Normal = at[2], UV = Vector2.new(column / COLUMNS, row / #path) })
			if row < #path and column < COLUMNS then
				local a = (row - 1) * (COLUMNS + 1) + column
				for _, corner in { a, a + 1, a + COLUMNS + 1, a + 1, a + COLUMNS + 2, a + COLUMNS + 1 } do
					table.insert(indices, corner)
				end
			end
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "RabbitPaper"
	mesh.Parent = store
	assert(mesh:SetGeometry(vertices, indices), "the paper was refused")
	return mesh, Vector3.new(WIDE, HIGH - 0.012, FRONT - BACK + BEND), middle
end

-- Puts the rabbit at `frame`, whose look is the way a camera sees it in the portrait, and answers its parts in a model.
-- `store` keeps the materials.
function FurRabbit.Place(frame: CFrame, store: Instance): Model
	local model = Instance.new("Model")
	model.Name = "Rabbit"
	-- The portrait sees it from its front left.
	local home = frame * CFrame.Angles(0, math.rad(135), 0)

	local function Stand(part: BasePart, name: string, size: Vector3, middle: Vector3, material: Material?, colour: Color3)
		part.Name = name
		part.Anchored = true
		part.Size = size * TALL
		part.CFrame = home * CFrame.new(middle * TALL)
		part.Color = colour
		part.MaterialInstance = material
		part.Parent = model
	end

	-- Worn by all that the model holds and that has no material of its own, which is the skin.
	local coat = Instance.new("Fur")
	coat.Name = "RabbitCoat"
	coat.ColorMap = `{HOME}image/rabbit.atex`
	coat.CoatMap = `{HOME}image/rabbit-coat.atex`
	coat.Size = SIZE
	coat.Height = Measures.Hair * TALL / SIZE
	coat.Droop = 0.1
	coat.Wind = 0
	for property, value in HAIR :: { [string]: any } do
		(coat :: any)[property] = value
	end
	coat.Parent = model
	local skin = Instance.new("MeshPart")
	skin.MeshId = `{HOME}mesh/rabbit.amesh`
	Stand(skin, "RabbitSkin", Measures.Skin.Size, Measures.Skin.Middle, nil, Color3.new(1, 1, 1))

	local dull = Dress("RabbitWhiskers", store, {})
	local whiskers = Instance.new("MeshPart")
	whiskers.MeshId = `{HOME}mesh/whiskers.amesh`
	whiskers.CanCollide = false
	Stand(whiskers, "RabbitWhiskers", Measures.Whiskers.Size, Measures.Whiskers.Middle, dull, Color3.fromRGB(38, 30, 26))

	Shader("RabbitEye", EYE, store)
	local wet = Dress("RabbitEye", store, { Shader = "RabbitEye" })
	for _, side in { -1, 1 } do
		local eye = Instance.new("Part")
		eye.Shape = Enum.PartType.Ball
		eye.CanCollide = false
		local size = Vector3.one * Measures.EyeRadius * 2
		Stand(eye, `RabbitEye{side}`, size, Measures.Eye * Vector3.new(side, 1, 1), wet, Color3.fromRGB(13, 8, 6))
	end

	Shader("RabbitPaper", PAPER, store)
	local sheet, size, middle = Paper(store)
	local plain = Dress("RabbitPaper", store, { Shader = "RabbitPaper" })
	plain:SetMaterialParameter("middle", middle)
	plain:SetMaterialParameter("tall", TALL)
	local paper = Instance.new("MeshPart")
	paper.Name = "RabbitPaper"
	paper.MeshId = sheet.ContentId
	paper.Anchored = true
	paper.CanCollide = false
	paper.Size = size
	paper.CFrame = frame * CFrame.new(middle)
	paper.MaterialInstance = plain
	paper.Parent = model
	-- What the paper gives back from below, and the lamp at the camera's other side.
	for _, lamp in { { Vector3.new(-0.7, 0.25, 2.2), 2 }, { Vector3.new(2.6, 1.5, 2.4), 0.8 } } :: { any } do
		local place = Instance.new("Attachment")
		place.Name = "RabbitLamp"
		place.Parent = paper
		place.Position = paper.CFrame:PointToObjectSpace(frame:PointToWorldSpace(lamp[1]))
		local light = Instance.new("PointLight")
		light.Range = 6
		light.Brightness = lamp[2]
		light.Shadows = false
		light.Parent = place
	end
	model.Parent = workspace
	return model
end

-- Where the camera of the portrait stands for a rabbit at `frame`, and its field of view in degrees.
function FurRabbit.Portrait(frame: CFrame): (CFrame, number)
	local home = frame * CFrame.Angles(0, math.rad(135), 0)
	local eye = Measures.Portrait
	return CFrame.lookAt(home:PointToWorldSpace(eye.From * TALL), home:PointToWorldSpace(eye.To * TALL)), eye.FieldOfView
end

return FurRabbit
