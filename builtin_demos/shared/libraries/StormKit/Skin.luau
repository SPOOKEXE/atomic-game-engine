--!strict
-- What the buildings and the road are painted with: one surface shader with a pattern for each
-- building material, worked out in the part's own metres, so a board is as wide on a long wall as on
-- a broken piece of one. All of them get wet and carry snow together, by `Skin.SetWeather`.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Skin = {}

export type Kind =
	"Paint"
	| "Siding"
	| "Shingle"
	| "Brick"
	| "Plank"
	| "Tin"
	| "Road"
	| "Glass"
	| "Concrete"
	| "Timber"

-- The number the shader knows a pattern by.
local KINDS: { [string]: number } = {
	Paint = 0,
	Siding = 1,
	Shingle = 2,
	Brick = 3,
	Plank = 4,
	Tin = 5,
	Road = 6,
	Glass = 7,
	Concrete = 8,
	Timber = 9,
}

local SOURCE = [[
// The storm town's building materials.
#include "engine/look"
#pragma parameter float kind = 0
#pragma parameter float wet = 0
#pragma parameter float snow = 0
#pragma parameter float rain = 0
#pragma parameter float lamps = 0

void Vertex(inout VertexInput v) { PassObjectSpace(v); }

// 1 on a line at every whole number, `half_` wide to either side. Fades out where it is under a pixel.
float Seam(float at, float half_) {
	float wide = max(fwidth(at), 1e-5);
	float away = abs(fract(at + 0.5) - 0.5);
	return (1.0 - smoothstep(half_, half_ + wide, away)) * clamp(half_ * 3.0 / wide, 0.0, 1.0);
}

// How much of a pattern `metres` wide is left to see at this distance.
float Near(float metres, float pixel) { return 1.0 - smoothstep(0.2, 0.7, pixel / metres); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	Look k = ReadLook(i, 1.0);
	int what = int(kind + 0.5);
	vec3 a = abs(k.N);
	// Along the face and up it, whichever way the face looks.
	vec2 uv = a.y > a.x && a.y > a.z ? k.P.xz : a.x > a.z ? vec2(k.P.z, k.P.y) : vec2(k.P.x, k.P.y);
	vec3 across = a.y > a.x && a.y > a.z ? vec3(1, 0, 0) : a.x > a.z ? vec3(0, 0, 1) : vec3(1, 0, 0);
	vec3 up = a.y > a.x && a.y > a.z ? vec3(0, 0, 1) : vec3(0, 1, 0);
	float pixel = length(fwidth(i.WorldPosition));
	vec3 tint = i.Tint.rgb;
	float broad = LookFbm(i.WorldPosition * 0.35);
	float fine = mix(0.5, LookFbm(k.P * 6.0), Near(0.12, pixel));
	vec3 colour = tint * (0.84 + 0.2 * broad + 0.16 * fine);
	float rough = 0.82, metal = 0.0, shade = 1.0;
	vec3 lean = vec3(0.0);
	vec3 glow = vec3(0.0);
	float soak = 1.0;

	if (what == 1) {
		// Boards that lap over each other, each with its own tone and a shadow under its edge.
		float row = uv.y / 0.42;
		float within = fract(row);
		float seen = Near(0.42, pixel);
		float board = floor(row);
		colour *= mix(1.0, 0.95 + 0.08 * LookHash(vec3(board, 7.0, 2.0)), seen);
		shade = mix(0.9, mix(1.0, 0.4, smoothstep(0.8, 0.9, within) * (1.0 - smoothstep(0.96, 1.0, within))), seen);
		lean = up * -0.16 * seen;
		rough = 0.62;
	} else if (what == 2) {
		float row = uv.y / 0.62;
		float line = floor(row);
		float slot = uv.x / 0.95 + 0.5 * mod(line, 2.0) + 0.3 * LookHash(vec3(line, 1.0, 5.0));
		float tab = floor(slot);
		float seen = Near(0.62, pixel);
		colour *= mix(0.95, 0.66 + 0.62 * LookHash(vec3(tab, line, 9.0)), seen);
		colour *= mix(1.0, 0.8 + 0.4 * LookHash(floor(vec3(uv * 40.0, 1.0))), Near(0.03, pixel));
		shade = mix(0.9, mix(1.0, 0.35, smoothstep(0.9, 1.0, fract(row))), seen) * (1.0 - 0.6 * Seam(slot, 0.02));
		rough = 0.94;
	} else if (what == 3) {
		vec2 size = vec2(0.62, 0.21);
		float row = uv.y / size.y;
		float line = floor(row);
		float slot = uv.x / size.x + 0.5 * mod(line, 2.0);
		float mortar = max(Seam(row, 0.07), Seam(slot, 0.025));
		float seen = Near(0.21, pixel);
		colour *= mix(1.0, 0.7 + 0.55 * LookHash(vec3(floor(slot), line, 2.0)), seen);
		colour = mix(colour, vec3(0.42, 0.4, 0.37), mix(0.2, mortar, seen));
		shade = 1.0 - 0.25 * mortar;
		rough = 0.92;
	} else if (what == 4) {
		// Upright boards, weathered, with nails.
		float slot = uv.x / 0.52;
		float board = floor(slot);
		float grain = LookNoise(vec3(uv.x * 26.0, uv.y * 1.3 + board * 7.0, board));
		float seen = Near(0.52, pixel);
		colour *= mix(1.0, 0.72 + 0.5 * LookHash(vec3(board, 4.0, 4.0)), seen);
		colour *= mix(1.0, 0.72 + 0.5 * grain, Near(0.06, pixel));
		colour = mix(colour, vec3(0.24, 0.22, 0.2), 0.45 * smoothstep(0.45, 0.8, LookFbm(vec3(uv.x * 1.5, uv.y * 0.35, board))));
		shade = 1.0 - 0.75 * Seam(slot, 0.035);
		rough = 0.9;
	} else if (what == 5) {
		float wave = uv.x / 0.36 * 6.2831853;
		float seen = Near(0.36, pixel);
		lean = across * cos(wave) * 0.55 * seen;
		float rust = smoothstep(0.52, 0.78, LookFbm(vec3(uv * vec2(1.4, 0.4), 3.0)) * 0.75 + 0.3 * broad);
		colour = mix(colour, vec3(0.2, 0.075, 0.03) * (0.6 + fine), rust);
		shade = mix(0.92, 0.8 + 0.2 * sin(wave), seen) * (1.0 - 0.4 * Seam(uv.y / 6.0, 0.004));
		metal = 0.75 * (1.0 - rust);
		rough = mix(0.42, 0.9, rust);
	} else if (what == 6) {
		// Asphalt with a worn middle line and edge lines. The road runs along its own X.
		float grit = LookHash(floor(vec3(uv * 26.0, 2.0)));
		float side = abs(uv.y);
		float dirt = smoothstep(8.6, 10.6, side + (broad - 0.5) * 3.0);
		colour = tint * (0.75 + 0.35 * broad) * mix(1.0, 0.72 + 0.56 * grit, Near(0.05, pixel));
		float crack = 1.0 - smoothstep(0.0, 0.03, abs(LookFbm(vec3(uv * 0.35, 4.0)) - 0.5));
		colour *= 1.0 - 0.55 * crack * Near(0.1, pixel);
		float worn = smoothstep(0.25, 0.6, LookFbm(vec3(uv * 2.2, 8.0)));
		float middle = (1.0 - smoothstep(0.16, 0.2, side)) * step(fract(uv.x / 14.0), 0.5);
		float edge = 1.0 - smoothstep(0.13, 0.17, abs(side - 8.4));
		colour = mix(colour, vec3(0.62, 0.42, 0.06), middle * worn * 0.9);
		colour = mix(colour, vec3(0.6), edge * worn * 0.8);
		colour = mix(colour, vec3(0.2, 0.16, 0.12) * (0.7 + 0.6 * grit), dirt);
		rough = 0.93;
	} else if (what == 7) {
		// A pane that mirrors the sky, with a room behind it.
		float inside = LookNoise(vec3(uv * 0.6, 4.0));
		colour = vec3(0.012, 0.016, 0.02) * (0.6 + inside);
		rough = 0.06;
		float curtain = smoothstep(0.1, 0.5, LookNoise(vec3(uv.x * 3.0, 0.5, floor(i.WorldPosition.x * 0.1))));
		glow = vec3(1.0, 0.55, 0.2) * lamps * (0.35 + 0.65 * curtain) * 1.6;
		soak = 0.0;
	} else if (what == 8) {
		colour *= mix(1.0, 0.8 + 0.4 * LookFbm(k.P * 2.2), Near(0.4, pixel));
		colour *= 1.0 - 0.3 * Seam(uv.x / 6.0, 0.004);
		rough = 0.93;
	} else if (what == 9) {
		float grain = LookNoise(vec3(uv.x * 2.0, uv.y * 2.0, 1.0) + vec3(LookNoise(k.P * 1.5)) * 2.0);
		colour *= mix(1.0, 0.75 + 0.5 * grain, Near(0.3, pixel));
		rough = 0.88;
	} else {
		rough = 0.55;
	}

	// Rain: darker, and a film that shines where water can lie.
	float level = clamp(i.Normal.y, 0.0, 1.0);
	float pool = what == 6 ? smoothstep(0.5, 0.62, LookFbm(i.WorldPosition * vec3(0.16, 0.0, 0.16) + 3.0) + (wet - 1.0) * 0.45) : 0.0;
	float film = wet * soak;
	colour *= mix(1.0, what == 5 ? 0.85 : 0.58, film * (1.0 - metal * 0.5));
	rough = mix(rough, mix(0.45, 0.28, level), film * 0.85);
	if (pool > 0.0 && film > 0.0) {
		float deep = pool * film;
		rough = mix(rough, 0.03, deep);
		colour *= 1.0 - 0.45 * deep;
		shade = mix(shade, 1.0, deep);
		// Rings where drops land.
		float seen = Near(0.5, pixel) * deep * rain;
		if (seen > 0.01) {
			for (int ring = 0; ring < 3; ring++) {
				vec2 at = i.WorldPosition.xz * (1.1 + 0.37 * float(ring)) + float(ring) * 4.7;
				vec2 cell = floor(at);
				float beat = i.Time * (1.3 + 0.2 * float(ring)) + LookHash(vec3(cell, float(ring)));
				vec2 from = fract(at) - 0.25 - 0.5 * LookHash3(vec3(cell, floor(beat) + float(ring) * 9.0)).xy;
				float reach = length(from), age = fract(beat);
				float wave = sin((reach - age * 0.5) * 60.0) * exp(-abs(reach - age * 0.5) * 22.0) * (1.0 - age);
				lean += vec3(from.x, 0.0, from.y) / max(reach, 0.02) * wave * 0.35 * seen;
			}
		}
	}

	vec3 normal = normalize(k.N + lean * (1.0 - pool * wet) + lean * pool * wet * 0.6);
	// Snow lies on what looks up, first in patches.
	if (snow > 0.0 && what != 7 || snow > 0.6) {
		float lies = smoothstep(0.25, 0.75, level) * smoothstep(1.0 - snow * 1.15, 1.25 - snow * 1.15, 0.65 * LookFbm(i.WorldPosition * 0.9) + 0.35);
		colour = mix(colour, vec3(0.8, 0.84, 0.9), lies);
		rough = mix(rough, 0.75, lies);
		metal *= 1.0 - lies;
		shade = mix(shade, 1.0, lies);
		normal = normalize(mix(normal, k.N, lies));
	}
	o.Albedo = colour * shade;
	o.Normal = LookToWorld(k, normal);
	o.Roughness = clamp(rough, 0.03, 1.0);
	o.Metalness = metal;
	o.Occlusion *= mix(1.0, shade, 0.5);
	o.Emissive = glow;
}
]]

local made: { [string]: Material } = {}
local weather: { [string]: number } = { wet = 0, snow = 0, rain = 0, lamps = 0 }

local function shaderNamed(): string
	local name = "StormTown"
	if ReplicatedStorage:FindFirstChild(name) == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = name
		shader.Source = SOURCE
		shader.Parent = ReplicatedStorage
	end
	return name
end

-- The shared Material of a kind, made when it is first asked for.
function Skin.Of(kind: Kind): Material
	local known = made[kind]
	if known ~= nil then
		return known
	end
	local material = Instance.new("Material")
	material.Name = `Storm {kind}`
	material.Shader = shaderNamed()
	material.Parent = ReplicatedStorage
	material:SetMaterialParameter("kind", KINDS[kind])
	for name, value in weather do
		material:SetMaterialParameter(name, value)
	end
	made[kind] = material
	return material
end

-- How wet the town is, how much snow lies on it, how hard it rains and whether the windows are
-- lit, each 0 to 1.
function Skin.SetWeather(wet: number, snow: number, rain: number, lamps: number)
	local now: { [string]: number } = { wet = wet, snow = snow, rain = rain, lamps = lamps }
	for name, value in now do
		if math.abs(value - weather[name]) > 0.004 or (value ~= weather[name] and (value == 0 or value == 1)) then
			weather[name] = value
			for _, material in made do
				material:SetMaterialParameter(name, value)
			end
		end
	end
end

return Skin
