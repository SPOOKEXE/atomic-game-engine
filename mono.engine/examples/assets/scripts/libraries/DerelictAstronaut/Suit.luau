--!strict
-- What the astronaut is made of: one surface shader for the whole mesh, picked by the number each
-- vertex carries. Cloth, glove leather, rubber, anodised ring, painted shell and the gold visor.
--
-- Everything is worked out on the uncut cloth (Attribute1), so weave, stains and wear stay put when
-- the suit bends. Fine bumps go flat with distance, so a far figure does not shimmer.

local Suit = {}

Suit.NAME = "DerelictAstronautSuit"

-- The surface numbers. The shader below lists them in the same order.
Suit.Surfaces = {
	Cloth = 0,
	Orange = 1,
	Glove = 2,
	Rubber = 3,
	Blue = 4,
	Steel = 5,
	Shell = 6,
	Visor = 7,
	Plastic = 8,
	Screen = 9,
	Strap = 10,
	Lamp = 11,
	Copper = 12,
}

-- Added to the surface number of whatever belongs to an arm, from the shoulder to the glove.
Suit.ARM = 32

local SOURCE = [[
#include "engine/look"
#pragma parameter float torch = 0
#pragma parameter float page = 0
#pragma parameter float painted = 1
#pragma parameter float arms = 0
#pragma texture screen

const int CLOTH = 0, ORANGE = 1, GLOVE = 2, RUBBER = 3, BLUE = 4, STEEL = 5, SHELL = 6, VISOR = 7;
const int PLASTIC = 8, SCREEN = 9, STRAP = 10, LAMP = 11, COPPER = 12;

// Threads over and under, faded out once a pixel covers one. Height in metres.
float Weave(vec2 at, float pitch, float pixel) {
	float seen = 1.0 - smoothstep(pitch * 0.2, pitch * 0.55, pixel);
	if (seen <= 0.0) return 0.0;
	vec2 thread = at / pitch * 3.14159265;
	float over = sin(thread.x) * sin(thread.y);
	float round = abs(sin(thread.x)) * step(0.0, over) + abs(sin(thread.y)) * step(over, 0.0);
	return round * pitch * 0.16 * seen;
}

// Creases too fine for the mesh, a little sharper in the valley than on the ridge. A sharp valley
// would catch a low sun as thin white worms, so it is kept round.
float Crumple(vec3 p, float pixel) {
	float broad = LookNoise(p * vec3(31.0, 31.0, 44.0));
	float middle = LookNoise(p * vec3(58.0, 58.0, 83.0) + 7.7) * 2.0 - 1.0;
	float height = broad * 0.0019 + sqrt(middle * middle + 0.12) * 0.0008;
	// Only a close camera sees these, so only there are they paid for.
	if (pixel < 0.0016) {
		float fine = LookNoise(p * 171.0 + 3.1) * 2.0 - 1.0;
		height += sqrt(fine * fine + 0.03) * 0.00024 * (1.0 - smoothstep(0.0008, 0.0016, pixel));
	}
	return height;
}

// Drops of oil: at most one in each cell of a grid, kept off its walls. 1 in the middle of a drop.
float Drops(vec3 p, float ragged) {
	vec3 cell = floor(p);
	vec3 dice = LookHash3(cell);
	float wide = 0.05 + 0.12 * dice.y;
	return step(0.8, dice.x) * (1.0 - smoothstep(wide * 0.4, wide, length(p - cell - 0.3 - 0.4 * dice.yzx) + 0.08 * ragged));
}

float ClothHeight(vec3 p, vec3 flat_, int kind, float pixel) {
	float pitch = kind == GLOVE ? 0.0009 : kind == STRAP ? 0.0022 : 0.00125;
	vec2 at = flat_.x > max(flat_.y, flat_.z) ? p.zy : flat_.y > flat_.z ? p.xz : p.xy;
	float amount = kind == GLOVE ? 0.55 : kind == STRAP ? 0.08 : kind == ORANGE ? 0.6 : 1.0;
	return Weave(at, pitch, pixel) + Crumple(p, pixel) * amount;
}

float Scratches(vec3 p) {
	float n = LookNoise(p * vec3(900.0, 60.0, 900.0));
	float m = LookNoise(p * vec3(70.0, 800.0, 110.0) + 5.0);
	return smoothstep(0.80, 0.95, max(n, m)) * smoothstep(0.35, 0.7, LookNoise(p * 40.0));
}

// A room for the visor to mirror where no ray brings the real one: a dark floor, a soft horizon with
// shapes on it, and two broken rows of lamps on a ceiling. `way` is where the mirrored look goes.
float PaintedRoom(vec3 way) {
	float shapes = 0.7 + 0.6 * LookNoise(way * vec3(4.0, 1.5, 4.0) + 2.3);
	float floor_ = mix(0.10, 0.42, smoothstep(-0.8, -0.03, way.y));
	float above = mix(1.05, 0.20, smoothstep(0.0, 0.65, way.y));
	float room = mix(floor_, above * shapes, smoothstep(-0.07, 0.06, way.y));
	vec2 ceiling = way.xz / max(way.y, 0.12);
	float row = 1.0 - smoothstep(0.03, 0.17, abs(abs(ceiling.x + 0.22) - 0.75));
	float lit = smoothstep(0.10, 0.18, abs(fract(ceiling.y * 0.42 + 0.2) - 0.5));
	return room + 4.0 * row * lit * smoothstep(0.24, 0.46, way.y);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int told = int(i.Attributes[0].x + 0.5);
	int kind = told & 31;
	// For a lens in the helmet's place. Shadows and rays do not come here and keep the whole body.
	if (arms > 0.5 && told < 32) discard;
	float fold = i.Attributes[0].y, shade = i.Attributes[0].z, dirt = i.Attributes[0].w;
	vec3 p = i.Attributes[1].xyz;
	float seam = i.Attributes[1].w;

	// The turn from uncut cloth to the world, from how both change over the screen.
	vec3 clothX = dFdx(p), clothY = dFdy(p), worldX = dFdx(i.WorldPosition), worldY = dFdy(i.WorldPosition);
	vec3 clothOut = cross(clothX, clothY), worldOut = cross(worldX, worldY);
	float pixel = max(length(worldX), length(worldY));
	bool turned = dot(clothOut, clothOut) > 1e-24 && dot(worldOut, worldOut) > 1e-24;
	vec3 lay = turned ? normalize(clothOut) : vec3(0.0, 0.0, 1.0);
	vec3 along = turned ? normalize(clothX) : vec3(1.0, 0.0, 0.0);
	vec3 aside = cross(lay, along);
	vec3 worldAlong = normalize(worldX + vec3(1e-9, 0.0, 0.0));
	vec3 worldLay = turned ? normalize(worldOut) : i.Normal;
	vec3 worldAside = cross(worldLay, worldAlong);

	float broad = LookFbm(p * 6.0 + 4.0);
	float blot = LookFbm(p * 23.0 + 9.0);
	o.Occlusion = shade;
	o.Specular = 1.0;

	bool cloth = kind == CLOTH || kind == ORANGE || kind == GLOVE || kind == STRAP;
	if (cloth) {
		// A far figure has these bumps smaller than a pixel and goes without them.
		float height = 0.0014;
		vec2 slope = vec2(0.0);
		if (pixel < 0.012) {
			float reach = max(pixel * 0.7, 0.00022);
			height = ClothHeight(p, abs(lay), kind, pixel);
			slope.x = ClothHeight(p + along * reach, abs(lay), kind, pixel) - height;
			slope.y = ClothHeight(p + aside * reach, abs(lay), kind, pixel) - height;
			slope = clamp(slope / reach, -0.6, 0.6) * (1.0 - smoothstep(0.003, 0.012, pixel));
		}
		float stitches = 0.0;
		// A sewn seam: a groove, with a row of stitches beside it.
		if (seam < 0.02 && kind != STRAP) {
			float near = 1.0 - smoothstep(0.0, 0.0022, seam);
			o.Occlusion *= 1.0 - 0.55 * near;
			float row = 1.0 - smoothstep(0.0003, 0.0009, abs(seam - 0.0042));
			float run = p.z;
			stitches = row * step(0.35, fract(run / 0.0042)) * (1.0 - smoothstep(0.0012, 0.0025, pixel));
		}
		float valley = clamp(-fold, 0.0, 1.0);
		o.Normal = normalize(i.Normal - worldAlong * slope.x - worldAside * slope.y);

		vec3 colour = kind == ORANGE ? vec3(0.60, 0.085, 0.018) : kind == GLOVE ? vec3(0.56, 0.515, 0.425)
			: kind == STRAP ? vec3(0.19, 0.18, 0.155) : vec3(0.60, 0.565, 0.485);
		// Sun and scrubbing leave cloth uneven, and dirt settles into the folds.
		colour *= 0.86 + 0.26 * broad;
		colour = mix(colour, colour * vec3(1.05, 0.98, 0.86), smoothstep(0.45, 0.75, blot));
		float grime = clamp(dirt * (0.35 + 1.1 * blot) + valley * 0.34 + smoothstep(0.62, 0.8, broad) * 0.22, 0.0, 1.0);
		grime *= 0.55 + 0.75 * LookNoise(p * 260.0);
		colour = mix(colour, vec3(0.115, 0.095, 0.07), clamp(grime, 0.0, 1.0) * 0.62);
		// Small dark spots of oil.
		colour *= 1.0 - 0.45 * Drops(p * 17.0, blot);
		colour = mix(colour, colour * 0.45 + 0.02, stitches);
		float hollow = clamp((height - 0.0014) / 0.0009, -1.0, 1.0);
		colour *= 1.0 + 0.10 * hollow;
		o.Occlusion *= (1.0 - 0.42 * valley) * (0.94 + 0.06 * hollow);
		o.Albedo = colour;
		o.Roughness = clamp((kind == GLOVE ? 0.78 : 0.88) - 0.12 * blot + 0.1 * grime, 0.5, 1.0);
		o.Specular = 0.55;
	} else if (kind == VISOR) {
		// Gold on polycarbonate: a mirror with a few hair scratches and a trace of dust. The gold is
		// deeper than the metal's own, or a grey-blue room turns it olive.
		float hair = Scratches(p * 1.7);
		float dust = smoothstep(0.5, 0.8, blot) * 0.1 + dirt * 0.4;
		o.Albedo = mix(vec3(1.0, 0.53, 0.11), vec3(0.42, 0.33, 0.21), clamp(dust + hair * 0.5, 0.0, 1.0));
		o.Metalness = 1.0 - dust * 0.5;
		o.Roughness = 0.055 + dust * 0.45 + hair * 0.2;
		// The painted room takes the place of most of the plain ambient light, at the brightness of
		// the scene, so it never glows in the dark. The rim mirrors at a flat angle and goes pale.
		float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
		float rim = pow(1.0 - facing, 3.0);
		vec3 around = max(lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * 0.5 + lighting.Direct.rgb * 0.03, vec3(0.012));
		float room = PaintedRoom(reflect(-i.View, i.Normal)) * (1.0 - dust * 1.5) * mix(0.62, 1.0, rim);
		o.Emissive = around * mix(o.Albedo, vec3(1.0, 0.80, 0.50), rim) * (room + 1.4 * rim) * 2.5 * painted;
		o.Occlusion *= 1.0 - 0.75 * painted;
	} else if (kind == SHELL) {
		float worn = Scratches(p) + smoothstep(0.70, 0.78, LookFbm(p * 48.0)) * 0.8 * smoothstep(0.42, 0.62, broad + dirt * 0.3);
		float grime = clamp(dirt * (0.3 + blot) + smoothstep(0.55, 0.8, broad) * 0.35, 0.0, 1.0);
		vec3 paint = mix(vec3(0.62, 0.60, 0.54), vec3(0.20, 0.16, 0.115), grime * 0.55);
		o.Albedo = mix(paint, vec3(0.20, 0.20, 0.19), clamp(worn, 0.0, 1.0) * 0.8);
		o.Roughness = mix(0.42 + 0.2 * grime + 0.08 * blot, 0.5, clamp(worn, 0.0, 1.0));
		o.Normal = normalize(i.Normal + (LookHash3(floor(p * 1400.0)) - 0.5) * 0.02 * (1.0 - smoothstep(0.0004, 0.001, pixel)));
	} else if (kind == BLUE || kind == STEEL || kind == COPPER) {
		float worn = clamp(Scratches(p * 1.3) * 0.9 + smoothstep(0.62, 0.72, LookFbm(p * 70.0)) * 0.55 + dirt * 0.3, 0.0, 1.0);
		vec3 finish = kind == BLUE ? vec3(0.030, 0.105, 0.40) : kind == COPPER ? vec3(0.72, 0.35, 0.15) : vec3(0.44, 0.43, 0.41);
		o.Albedo = mix(finish, kind == BLUE ? vec3(0.42, 0.43, 0.45) : vec3(0.16, 0.14, 0.12), worn * 0.7);
		o.Metalness = 0.95;
		o.Roughness = (kind == BLUE ? 0.30 : 0.36) + 0.22 * blot + 0.1 * worn;
	} else if (kind == SCREEN) {
		// The chest pack asks two heights further down and always gets the first page.
		vec2 at = i.UV.y > 1.5 ? vec2(i.UV.x * 0.5, i.UV.y - 2.0) : vec2(clamp(i.UV.x, 0.002, 0.998) * 0.5 + 0.5 * page, i.UV.y);
		vec4 shown = texture(screen, at);
		float line = 0.93 + 0.07 * sin(i.MeshUV.y * 900.0);
		o.Albedo = vec3(0.012, 0.016, 0.018);
		o.Roughness = 0.16 + 0.12 * blot;
		o.Emissive = shown.rgb * 1.6 * line;
	} else if (kind == LAMP) {
		o.Albedo = vec3(0.7, 0.72, 0.75);
		o.Roughness = 0.12;
		o.Metalness = 0.4;
		o.Emissive = vec3(1.0, 0.93, 0.82) * torch;
	} else {
		// Rubber and black plastic, greyed by dust.
		float grain = LookNoise(p * 700.0) - 0.5;
		float dusty = clamp(smoothstep(0.4, 0.8, blot) * 0.5 + dirt * 0.5, 0.0, 1.0);
		o.Albedo = mix(kind == RUBBER ? vec3(0.062, 0.062, 0.064) : vec3(0.022, 0.023, 0.025), vec3(0.20, 0.18, 0.15), dusty * 0.4);
		o.Roughness = (kind == RUBBER ? 0.68 : 0.42) + 0.2 * dusty + grain * 0.08;
		o.Specular = 0.8;
	}
}
]]

-- Puts the shader in the world once and answers with a material that uses it.
function Suit.Material(part: BasePart): Material
	local home = game:GetService("ReplicatedStorage")
	if not home:FindFirstChild(Suit.NAME) then
		local shader = Instance.new("ShaderScript")
		shader.Name = Suit.NAME
		shader.Source = SOURCE
		shader.Parent = home
	end
	local material = Instance.new("Material")
	material.Name = "Suit"
	material.Shader = Suit.NAME
	material.Parent = part
	return material
end

return Suit
