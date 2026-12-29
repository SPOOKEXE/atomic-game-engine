--!strict
-- The kit's worn surfaces. Each is an image graph that the card draws when a part first
-- wears it, and one shader that all of them share.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Paint = require(script.Parent.Paint)
local Parts = require(script.Parent.Parts)
local RECIPES = require(script.Parent.Recipes)

type Sheet = Paint.Sheet

local Surfaces = {}
local store = Instance.new("Folder")
store.Name = "DerelictKit"
store.Parent = ReplicatedStorage
-- Everything the kit makes that is not in the scene lies here.
Surfaces.Store = store

-- The shader --------------------------------------------------------------

-- Grime shared by every surface, read in metres: red broad stains, green fine wear,
-- blue threads that run down, alpha is not used.
local GRIME = 1024
local function GrimeMap(): string
	local s = Paint.New(GRIME)
	local stains = Paint.Levels(s, Paint.Noise(s, 4, 7, 71, 0.55), 0.3, 0.7)
	local wear = Paint.Levels(s, Paint.Noise(s, 24, 6, 72, 0.7), 0.28, 0.72)
	local threads = Paint.Levels(s, Paint.Noise(s, 60, 5, 73, 0.6, Paint.Stretched(s, 10)), 0.35, 0.75)
	s.Graph:SetOutput("grime", Paint.Pick(s, "0.r 1.r 2.r one", stains, wear, threads), { Space = "linear" })
	return Surfaces.Commit(s, "DerelictGrime"):GetImage("grime")
end

local WORN = [[
#define SOFTEST 2.0
#pragma texture far
#pragma texture grime
#pragma parameter vec3 bare = 0.3, 0.3, 0.3
#pragma parameter float span = 16
#pragma parameter float pixels = 2048
#pragma parameter float chip = 0.4
#pragma parameter float dirt = 0.6
#pragma parameter float roam = 0

// The grime over `size` metres, for a pixel that covers `wide` of them. The map has one level
// too, so each channel settles to its mean when its own grain is finer than the pixel: else
// every far pixel picks paint or bare metal by chance, and the hull sparkles.
vec3 Grime(vec2 at, float size, float wide) {
	float texels = wide / size * 1024.0;
	vec3 lost = smoothstep(vec3(48.0, 8.0, 3.0), vec3(256.0, 48.0, 18.0), vec3(texels));
	vec3 mean = vec3(0.5, 0.5, 0.38);
	return lost.r < 1.0 ? mix(textureLod(grime, at, 0.0).rgb, mean, lost) : mean;
}

// How bright a room is that way, about 1 in the mean: light from above, a long lamp at a slant,
// dark at the feet. `blur` is how wide a rough surface spreads it.
float Room(vec3 way, float blur) {
	float above = smoothstep(-0.45 - blur, 0.75 + blur, way.y);
	float off = (way.y - 0.42) / (0.09 + blur * 0.55);
	float lamp = exp(-off * off) * (0.45 + 0.55 * abs(way.x)) / (0.7 + blur * 2.6);
	return 0.56 + 0.72 * above + 1.8 * lamp;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 piece = i.Attributes[0];
	// Each piece takes its own part of a picture that has no pattern to keep, or every plate of a wall
	// would have the same chip in the same corner.
	vec2 uv = i.MeshUV + roam * fract(piece.x * vec2(17.13, 41.71));
	vec2 metres = i.MeshUV * span;

	// The maps have one level, so far off the small map takes over and the relief goes flat.
	vec2 slope = fwidth(i.MeshUV) * pixels;
	float footprint = max(slope.x, slope.y);
	vec2 across = dFdx(i.MeshUV) * 0.25, down = dFdy(i.MeshUV) * 0.25;
	float away = smoothstep(1.2, 5.0, footprint);
	// Each picture is read only where it shows, so a far pixel costs no more than a near one.
	vec4 colour = away < 1.0 ? textureLod(colourMap, uv, 0.0) : vec4(0.5);
	vec3 packed = vec3(PackedPbrValue(uv, 0.0), PackedPbrValue(uv, 1.0), PackedPbrValue(uv, 2.0));
	vec3 relief = footprint < 14.0 ? textureLod(normalMap, uv, 0.0).xyz : vec3(0.5, 0.5, 1.0);
	if (footprint > 1.2 && footprint < 14.0) {
		// Four places inside the pixel, so creases and seams last three times as far.
		relief = 0.25 * (textureLod(normalMap, uv + across + down, 0.0).xyz + textureLod(normalMap, uv + across - down, 0.0).xyz +
						 textureLod(normalMap, uv - across + down, 0.0).xyz + textureLod(normalMap, uv - across - down, 0.0).xyz);
	}
	vec4 small = away > 0.0 ? textureLod(far, uv, 0.0) : vec4(0.5);
	if (footprint > 8.0) {
		// Farther still the small map is too fine as well: the mean of four places, spread in the
		// end over two pixels, so that plates smaller than a pixel do not sparkle.
		float spread = 1.0 + smoothstep(8.0, 32.0, footprint);
		vec2 right = across * spread, below = down * spread;
		small = 0.25 * (textureLod(far, uv + right + below, 0.0) + textureLod(far, uv + right - below, 0.0) +
						textureLod(far, uv - right + below, 0.0) + textureLod(far, uv - right - below, 0.0));
	}
	HOLES
	vec3 albedo = mix(colour.rgb, small.rgb, away);
	float rough = mix(packed.r, small.a, away);
	float metal = packed.g;
	float open = mix(packed.b, 0.9, away);
	relief = mix(relief, vec3(0.5, 0.5, 1.0), smoothstep(4.0, 14.0, footprint));
	// Creases too small to see still scatter the light: slopes that cancel out make it rougher.
	rough = clamp(rough + (1.0 - length(relief * 2.0 - 1.0)) * 0.9, 0.05, 1.0);

	// Two sizes of stain that never line up with the picture's own repeat.
	vec2 shift = piece.x * vec2(7.31, 3.77);
	float wide = footprint * span / pixels;
	vec3 broad = Grime(metres / 37.0 + shift, 37.0, wide);
	vec3 close = Grime(metres / 5.3 + shift.yx, 5.3, wide);
	float stain = smoothstep(0.35, 0.9, broad.r * 0.65 + close.r * 0.35 + piece.z * 0.5);
	albedo *= mix(vec3(1.0), vec3(0.62, 0.56, 0.48), stain * dirt);
	albedo *= 1.0 - 0.3 * dirt * smoothstep(0.55, 1.0, broad.b) * (0.5 + close.g * 0.5);
	albedo *= 0.94 + 0.12 * piece.x;
	rough = clamp(rough + (close.g - 0.5) * 0.18 + stain * dirt * 0.14, 0.05, 1.0);

	// No sheet that was used is equally dull all over. Where hands and boots pass it is polished, in a
	// few places oil crept over it, what looks up has dust, and dirt stays at the feet of things. The
	// first two are ends of one noise, so they never meet. They differ in gloss far more than in colour:
	// brown patches on every sheet look painted on.
	vec3 used = Grime(metres / 1.9 + shift.yx, 1.9, wide);
	vec3 fleck = Grime(metres / 0.9 + shift, 0.9, wide);
	float near = 1.0 - smoothstep(0.012, 0.05, wide);
	if (near > 0.0) {
		float much = min(dirt * 1.8, 1.0) * near;
		float touched = used.r * 0.45 + fleck.r * 0.35 + close.r * 0.2 + (used.g - 0.5) * 0.2;
		float oily = smoothstep(0.36, 0.22, touched) * much;
		float polished = smoothstep(0.52, 0.68, touched) * near;
		albedo *= mix(vec3(1.0), vec3(0.72, 0.69, 0.64), oily);
		rough = mix(rough, rough * 0.5, oily * 0.8);
		rough = mix(rough, rough * 0.62, polished);
		float dust = smoothstep(0.35, 0.9, i.Normal.y) * (0.35 + 0.65 * smoothstep(0.3, 0.7, fleck.g * 0.4 + touched * 0.6)) * much;
		albedo = mix(albedo, vec3(0.20, 0.18, 0.15), dust * 0.3);
		rough = mix(rough, 0.92, dust * 0.8);
		float soil = smoothstep(0.25, 0.95, piece.z * (0.55 + 0.6 * fleck.g) + (0.45 - touched) * 0.5) * much;
		albedo = mix(albedo, albedo * vec3(0.42, 0.39, 0.35), soil * 0.7);
		rough = mix(rough, 0.88, soil);
	}

	// Paint leaves an edge only where the piece was knocked or is gripped: about a fifth of its length, in
	// stretches that differ in width and in how far they went. The rest of the edge keeps its paint.
	float flake = fleck.g * 0.7 + close.g * 0.3;
	float knocked = smoothstep(0.57, 0.72, used.r + (fleck.r - 0.5) * 0.25);
	float gone = smoothstep(0.0, 0.1, piece.y * (0.1 + flake * 0.95) - 1.0 + chip * 0.5 * knocked);
	// Beside those only the bevel itself, an edge of 1, is rubbed thin here and there.
	float rubbed = smoothstep(0.95, 1.0, piece.y) * smoothstep(0.48, 0.6, flake * 0.55 + used.r * 0.45);
	gone = max(gone * near, rubbed * 0.8 * smoothstep(0.32, 0.5, chip) * (1.0 - smoothstep(0.004, 0.012, wide)));
	// Bare steel is told by its gloss. Its colour is no more than a step from that of the paint, or a
	// worn box looks outlined in chalk.
	albedo = mix(albedo, mix(albedo, bare * (0.45 + 0.6 * flake), 0.8), gone);
	metal = mix(metal, 0.45, gone);
	rough = mix(rough, 0.24 + 0.22 * flake, gone);

	// A lamp is a point to the engine, and a point in a smooth sheet is a burnt dot. So the lobe of each
	// surface is widened as a lamp of some size would, and more the more it reflects: in the middle of its
	// highlight nothing sends back over SOFTEST times what white paper would. Rough places hardly change,
	// so no finish loses its variation. Foil for the sun needs its sparks and keeps them.
	float mirrors = mix(0.04, max(albedo.r, max(albedo.g, albedo.b)), metal) * (1.0 - smoothstep(0.75, 0.95, metal));
	rough = sqrt(sqrt(rough * rough * rough * rough + mirrors * 0.25 / SOFTEST));

	// A room is more than its lamps, and what has nothing to mirror is as flat as clay. Metal and gloss get
	// the soft picture of a room, laid on their colour: it moves with the eye, and is dark where no light
	// falls. Metal has it whole and paint only as far as it is smooth, so enamel, plastic, rubber and
	// cloth differ also under lamps that give no highlight. Foil for the sun is all metal and has the
	// sun's own.
	vec3 normal = ApplyNormalMap(i.Normal, uv, relief);
	float gloss = 1.0 - smoothstep(0.2, 0.6, rough);
	float mirror = max(smoothstep(0.1, 0.4, metal), gloss * 0.45) * (1.0 - smoothstep(0.75, 0.95, metal));
	if (mirror > 0.0) albedo = min(albedo * mix(1.0, Room(reflect(-i.View, normal), rough), mirror), vec3(0.95));

	o.Albedo = albedo * inColour.rgb;
	o.Roughness = rough;
	o.Metalness = metal;
	o.Occlusion = open * (1.0 - 0.6 * piece.z);
	o.Normal = normal;
}
]]

-- Paint of letters and marks: flakes and thin places, or the letters look printed on. A letter of
-- less than 40 pixels stays whole, since a flake there takes a stroke away.
local INK = [[
#pragma texture grime
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 shift = i.Attributes[0].x * vec2(7.31, 3.77);
	float fine = texture(grime, i.MeshUV / 0.45 + shift).g;
	float slow = texture(grime, i.MeshUV / 4.1 + shift).r;
	float footprint = max(fwidth(i.MeshUV.x), fwidth(i.MeshUV.y)) * 2200.0;
	// The grain is lost to its mean before it can sparkle.
	fine = mix(fine, 0.5, smoothstep(8.0, 48.0, footprint));
	slow = mix(slow, 0.5, smoothstep(400.0, 2300.0, footprint));
	float loss = fine * 0.62 + slow * 0.45;
	float tall = i.Attributes[0].y * 2200.0 / max(footprint, 1e-4);
	if (tall > 40.0 && loss > 0.94) discard;
	o.Albedo = inColour.rgb * (1.0 - 0.35 * smoothstep(0.45, 0.94, loss) * smoothstep(20.0, 60.0, tall));
	o.Roughness = 0.5 + 0.35 * fine;
	o.Metalness = 0.0;
}
]]

-- A lamp's face: a ribbed lens, brightest in its middle row.
local LAMP = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float near = 1.0 - smoothstep(0.2, 0.8, fwidth(i.MeshUV.x) * 160.0);
	float rib = 0.5 + 0.5 * cos(i.MeshUV.x * 160.0 * 6.2832);
	float facing = max(dot(i.Normal, i.View), 0.0);
	o.Albedo = inColour.rgb * 0.4;
	o.Roughness = 0.25;
	o.Metalness = 0.0;
	o.Emissive *= mix(1.0, 0.7 + 0.45 * rib, near) * (0.55 + 0.45 * facing);
}
]]

-- Glass: what lies on it is what makes it seen.
local GLASS = [[
#pragma texture grime
#pragma parameter float dirt = 0.1
#pragma parameter float body = 0.1
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 shift = i.Attributes[0].x * vec2(7.31, 3.77);
	vec3 broad = texture(grime, i.MeshUV / 2.3 + shift).rgb;
	vec3 fine = texture(grime, i.MeshUV / 0.5 + shift).rgb;
	float smear = clamp(smoothstep(0.35, 0.95, broad.r) * 0.6 + smoothstep(0.55, 1.0, broad.b) * 0.5 + fine.g * 0.25, 0.0, 1.0) * dirt;
	float rim = pow(1.0 - clamp(abs(dot(i.Normal, i.View)), 0.0, 1.0), 5.0);
	o.Albedo = mix(inColour.rgb, vec3(0.30, 0.27, 0.22), smear);
	// A lamp is a point to the engine, and in a clear pane that is a white dot. As a soft patch it would
	// fog half the window at full strength, so the pane reflects less as well.
	o.Roughness = mix(0.17, 0.65, smear);
	o.Specular *= 0.3;
	o.Metalness = 0.0;
	o.Alpha = clamp(body + smear * 0.85 + rim * 0.7, 0.0, 0.98);
}
]]

type Special = {
	Shader: string,
	Color: Color3,
	Glow: number?,
	Transparency: number?,
	Values: { [string]: number }?,
}
-- Surfaces without a painted picture.
local SPECIAL: { [string]: Special } = {
	-- As light, not as a picker shows it: fromRGB does not convert, and 30 of 255 would be a mid grey.
	InkBlack = { Shader = "DerelictInk", Color = Color3.new(0.022, 0.021, 0.02) },
	InkWhite = { Shader = "DerelictInk", Color = Color3.fromRGB(214, 210, 200) },
	InkYellow = { Shader = "DerelictInk", Color = Color3.fromRGB(222, 160, 28) },
	InkOrange = { Shader = "DerelictInk", Color = Color3.fromRGB(206, 122, 24) },
	InkRed = { Shader = "DerelictInk", Color = Color3.fromRGB(158, 40, 28) },
	LampAmber = { Shader = "DerelictLamp", Color = Color3.fromRGB(255, 158, 42), Glow = 6 },
	LampWhite = { Shader = "DerelictLamp", Color = Color3.fromRGB(255, 236, 208), Glow = 7 },
	LampCold = { Shader = "DerelictLamp", Color = Color3.fromRGB(196, 226, 255), Glow = 7 },
	LampGreen = { Shader = "DerelictLamp", Color = Color3.fromRGB(70, 255, 150), Glow = 4 },
	LampRed = { Shader = "DerelictLamp", Color = Color3.fromRGB(255, 40, 22), Glow = 6 },
	LampOff = { Shader = "DerelictLamp", Color = Color3.fromRGB(150, 146, 136), Glow = 0 },
	Glass = { Shader = "DerelictGlass", Color = Color3.fromRGB(18, 24, 26), Transparency = 0.5, Values = { dirt = 0.12, body = 0.1 } },
}
local SOURCES: { [string]: string } = { DerelictInk = INK, DerelictLamp = LAMP, DerelictGlass = GLASS }

-- Puts a painted graph in the world under a name of its own.
function Surfaces.Commit(s: Sheet, key: string): ImageGraph
	local graph = Instance.new("ImageGraph")
	graph.Name = key
	graph.InstanceKey = key
	graph.Parent = store
	s.Graph:CommitTo(graph)
	return graph
end

local grime = ""
local shaders: { [string]: boolean } = {}
local materials: { [string]: Material } = {}

-- Makes a shader on first use.
local function Shader(name: string, source: string): string
	if not shaders[name] then
		local made = Instance.new("ShaderScript")
		made.Name = name
		made.Source = source
		made.Parent = store
		shaders[name] = true
	end
	return name
end

function Surfaces.Grime(): string
	if grime == "" then
		grime = GrimeMap()
	end
	return grime
end

local function SpecialMaterial(name: string, look: Special): Material
	local source = SOURCES[look.Shader]
	local material = Instance.new("Material")
	material.Name = `Derelict{name}`
	material.Shader = Shader(look.Shader, source)
	if string.find(source, "#pragma texture grime", 1, true) ~= nil then
		material:SetMaterialTexture("grime", Surfaces.Grime())
	end
	for key, value in look.Values or {} do
		material:SetMaterialParameter(key, value)
	end
	material.Parent = store
	materials[name] = material
	return material
end

-- The shader of what is painted. Holes cannot reject hidden pixels early, so only surfaces that have
-- them pay for it.
local function Worn(holes: boolean): string
	return if holes
		then Shader("DerelictWornCut", (string.gsub(WORN, "HOLES", "if (footprint < 3.0 && colour.a < 0.5) discard;")))
		else Shader("DerelictWorn", (string.gsub(WORN, "HOLES", "")))
end

-- Puts all shaders of the kit into the world, on materials nothing wears, and paints nothing. The
-- engine makes those ready behind the picture, and one that a part wears first it waits for.
function Surfaces.Ready()
	local names = { Worn(false), Worn(true) }
	for name, source in SOURCES do
		table.insert(names, Shader(name, source))
	end
	for _, name in names do
		local material = Instance.new("Material")
		material.Name = `Unworn{name}`
		material.Shader = name
		material.Parent = store
	end
end

-- The Material of a surface, painted on first use.
function Surfaces.Material(name: string): Material
	local ready = materials[name]
	if ready ~= nil then
		return ready
	end
	local look = SPECIAL[name]
	if look ~= nil then
		return SpecialMaterial(name, look)
	end
	local recipe = assert(RECIPES[name], `DerelictKit has no surface "{name}"`)

	local s = Paint.New(recipe.Size)
	local painted = recipe.Paint(s)
	local packed = Paint.Pick(
		s,
		"0.r 1.r 2.r one",
		painted.Roughness,
		painted.Metalness,
		painted.Open or Paint.Grey(s, 1)
	)
	s.Graph:SetOutput("colour", painted.Colour, { Space = "srgb" })
	s.Graph:SetOutput("normal", Paint.Normal(s, painted.Height, painted.Depth), { Space = "linear" })
	s.Graph:SetOutput("packed", packed, { Space = "linear" })
	-- Sixteen times smaller, with the roughness in its alpha.
	local rough = painted.Roughness
	if painted.Wide ~= nil then
		rough = Paint.Math(s, "add", rough, Paint.Grey(s, painted.Wide))
	end
	local small = Paint.Pick(s, "0.r 0.g 0.b 1.r", Paint.Reduce(s, painted.Colour, 3, "colour"), Paint.Reduce(s, rough, 3, "data"))
	s.Graph:SetOutput("far", small, { Space = "srgb" })
	local graph = Surfaces.Commit(s, `Derelict{name}`)

	local material = Instance.new("Material")
	material.Name = `Derelict{name}`
	material.ColorMap = graph:GetImage("colour")
	material.NormalMap = graph:GetImage("normal")
	-- Also right without the shader, and for the rays.
	material.PackedPbrMap = graph:GetImage("packed")
	material.PackedRoughnessChannel = 0
	material.PackedMetalnessChannel = 1
	material.PackedOcclusionChannel = 2
	material.Shader = Worn(recipe.Cut == true)
	material:SetMaterialTexture("far", graph:GetImage("far"))
	material:SetMaterialTexture("grime", Surfaces.Grime())
	material:SetMaterialParameter("span", recipe.Span)
	material:SetMaterialParameter("pixels", recipe.Size)
	material:SetMaterialParameter("chip", recipe.Chip or 0.4)
	material:SetMaterialParameter("dirt", recipe.Grime or 0.5)
	material:SetMaterialParameter("roam", if recipe.Roams then 1 else 0)
	material:SetMaterialParameter("bare", recipe.Bare or Vector3.new(0.3, 0.3, 0.3))
	material.Parent = store
	materials[name] = material
	return material
end

-- Metres one picture of the surface covers.
function Surfaces.Span(name: string): number
	if SPECIAL[name] ~= nil then
		return 1
	end
	return (assert(RECIPES[name], `DerelictKit has no surface "{name}"`)).Span
end

-- Every surface name, sorted.
function Surfaces.Names(): { string }
	local names: { string } = {}
	for name in RECIPES do
		table.insert(names, name)
	end
	for name in SPECIAL do
		table.insert(names, name)
	end
	table.sort(names)
	return names
end

export type WearOptions = {
	-- Multiplies the surface's colour; for a lamp or an ink it is the colour itself.
	Tint: Color3?,
	-- Brightness of a lamp; each has its own unless said.
	Glow: number?,
}

-- What the first painting of a surface is worth in points: all that `Pace` gives a tick, so no two
-- fall into one.
local PAINTING = 6000

-- Dresses a part of the kit's own meshes. While building is paced, a surface nobody wore yet waits
-- for its turn to be painted.
function Surfaces.Wear(part: BasePart, name: string, options: WearOptions?)
	local choice: WearOptions = options or {}
	local look = SPECIAL[name]
	part.Color = choice.Tint or (if look ~= nil then look.Color else Color3.new(1, 1, 1))
	if look == nil and materials[name] == nil then
		Parts.Breathe(PAINTING)
	end
	part.MaterialInstance = Surfaces.Material(name)
	if look ~= nil then
		part.Transparency = look.Transparency or 0
		if look.Glow ~= nil then
			part.EmissiveTint = part.Color
			part.EmissiveStrength = choice.Glow or look.Glow
		end
	end
end

return Surfaces
