--!strict
-- Shade where things touch or nearly do, as one pass over the lit picture.
--
-- The engine's own occlusion only takes from ambient light, and the near shots have next to
-- none: a lamp without shadows lights a crease as it lights a knee. This takes a little from
-- all light in creases, under hands and behind straps. The way a surface looks is read from
-- the depth of its neighbours, so the pass needs to know nothing of the camera.
local Lighting = game:GetService("Lighting")

export type Look = {
	-- Metres from which something shades a place, and how much of its light it can take.
	Radius: number,
	Strength: number,
}

local SOURCE = [[
#pragma parameter float radius = 0.15
#pragma parameter float strength = 0

vec3 Place(vec2 uv) {
	return vec3((uv - 0.5) * lighting.Target.xy * vec2(1.0, -1.0) / lighting.View.y, -1.0) * Depth(uv);
}

// The nearer of two neighbours lies on the same surface.
vec3 Along(vec3 here, vec3 ahead, vec3 behind) {
	vec3 a = ahead - here, b = here - behind;
	return abs(a.z) < abs(b.z) ? a : b;
}

vec4 Pass(PassInput i) {
	vec3 colour = Colour(i.UV).rgb;
	// Pixels the radius covers, and no more than a share of the picture right before the lens.
	float reach = min(radius * i.PixelsPerUnit, 0.09 * lighting.Target.y);
	if (strength <= 0.0 || reach < 1.5 || IsSky(i.UV)) return vec4(colour, 1.0);
	vec3 here = Place(i.UV);
	vec2 x = vec2(i.Texel.x, 0.0), y = vec2(0.0, i.Texel.y);
	vec3 normal = normalize(cross(
		Along(here, Place(i.UV + x), Place(i.UV - x)),
		Along(here, Place(i.UV - y), Place(i.UV + y))) + vec3(0.0, 0.0, 1e-9));
	const int SAMPLES = 16;
	vec2 pixel = floor(i.UV * lighting.Target.xy);
	float turn = 6.2831853 * fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
	float blocked = 0.0;
	for (int index = 0; index < SAMPLES; ++index) {
		float angle = turn + float(index) * 2.399963;
		float out_ = reach * sqrt((float(index) + 0.5) / float(SAMPLES));
		vec3 way = Place(clamp(i.UV + vec2(cos(angle), sin(angle)) * out_ * i.Texel, 0.5 * i.Texel, 1.0 - 0.5 * i.Texel)) - here;
		float away = max(length(way), 1e-6);
		blocked += max(dot(normal, way) / away - 0.12, 0.0) * smoothstep(1.0, 0.0, away / radius);
	}
	float open = 1.0 - strength * min(blocked * 4.0 / float(SAMPLES), 1.0);
	// What shines by itself is not shaded.
	float light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	return vec4(colour * mix(open, 1.0, smoothstep(1.5, 4.0, light)), 1.0);
}
]]

local Contact = {}

local pass: RenderPass? = nil

-- Makes the pass, once. Without it `Set` does nothing.
function Contact.Build()
	local source = Instance.new("ShaderScript")
	source.Name = "DerelictContact"
	source.Source = SOURCE
	source.Parent = workspace
	local made = Instance.new("RenderPass")
	made.Name = "DerelictContact"
	made.Shader = source.Name
	made.Stage = Enum.PassStage.Transparent
	-- After space, and before sunbeams and the grade, which lie over what is shaded.
	made.Order = 5
	made.Parent = Lighting
	pass = made
end

-- The shade of a look, or none. The pass stays on, as nothing may be made at a cut.
function Contact.Set(look: Look?)
	local made = pass
	if made == nil then
		return
	end
	made:SetMaterialParameter("radius", if look ~= nil then look.Radius else 0.15)
	made:SetMaterialParameter("strength", if look ~= nil then look.Strength else 0)
end

return Contact
