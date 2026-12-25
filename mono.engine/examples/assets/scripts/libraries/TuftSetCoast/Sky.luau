--!strict
-- The storm's bank of cloud. The engine's clouds are even from end to end, and this sky wants great dark heaps with
-- torn edges, a little sun on the side towards it and a paler strip over the sea. It is painted behind everything in
-- one pass, which runs only while the coast is on the screen. The film says where the eye is, in `workspace.TuftEye`.

local Lighting = game:GetService("Lighting")

local Sky = {}

local SOURCE = [[
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec3 sun = 0, 1, 0
#pragma parameter float clock = 0
#pragma parameter vec3 veil = 0.2, 0.2, 0.2

float Hash(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Noise(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(mix(Hash(cell), Hash(cell + vec2(1.0, 0.0)), t.x), mix(Hash(cell + vec2(0.0, 1.0)), Hash(cell + vec2(1.0, 1.0)), t.x), t.y);
}
// Each octave is turned, and drifts a little against the one before.
float Thick(vec2 p, int octaves) {
	float sum = 0.34 * (Noise(p * 0.41 + 5.0) - 0.5), share = 0.5;
	for (int k = 0; k < octaves; ++k) {
		sum += share * Noise(p);
		p = vec2(p.x * 1.62 - p.y * 1.2, p.x * 1.2 + p.y * 1.62) + vec2(3.1 + clock * 0.02, 7.7);
		share *= 0.5;
	}
	return sum - 0.36;
}
vec4 Pass(PassInput i) {
	if (i.Depth < lighting.View.z * 0.999) return vec4(0.0);
	vec2 at = (i.UV - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 seen = normalize(vec3(at.x, -at.y, -1.0));
	vec3 q = vec3(turn.x, turn.y, turn.z);
	vec3 ray = seen + 2.0 * cross(q, cross(q, seen) + turn.w * seen);
	// The sea ends a little under the horizon, in the colour of the fog that lies on it.
	if (ray.y < 0.0) return vec4(veil, 1.0);
	// The banks draw together towards the horizon.
	vec2 p = vec2(ray.x, ray.z) / (ray.y + 0.16) * vec2(1.1, 1.5) + vec2(clock * 0.008, 4.0);
	p += (vec2(Noise(p * 3.1), Noise(p * 3.1 + 40.0)) - 0.5) * 0.2;
	vec2 way = normalize(vec2(sun.x, sun.z));
	float here = Thick(p, 6);
	float beside = max(Thick(p + way * 0.16, 4), 0.0);
	float deep = max(here, 0.0);
	// Thin cloud lets light through, and the side towards the sun has some on it.
	float light = clamp(exp(-deep * 8.0) * 0.5 + exp(-beside * 7.0) * 0.6 - 0.12, 0.0, 1.0);
	vec3 colour = mix(vec3(0.085, 0.094, 0.125), vec3(0.62, 0.61, 0.62), pow(light, 1.6));
	// The dark of the bank is not one grey: heaps hang down from it with a paler side.
	float heap = Noise(p * 1.9 + 3.0) * 0.6 + Noise(p * 4.3 + 8.0) * 0.4;
	float side_ = heap - Noise((p + way * 0.12) * 1.9 + 3.0) * 0.6 - Noise((p + way * 0.12) * 4.3 + 8.0) * 0.4;
	colour *= clamp(0.55 + heap * 0.8 + side_ * 1.6, 0.45, 1.9);
	vec3 gap = mix(vec3(0.27, 0.31, 0.4), vec3(0.14, 0.18, 0.28), smoothstep(0.0, 0.45, ray.y));
	colour = mix(gap, colour, smoothstep(-0.17, 0.2, here));
	// Under the bank a strip of evening light, here and there behind the thin cloud.
	float low = exp(-pow((ray.y - 0.075) / 0.045, 2.0)) * (0.35 + 0.65 * Noise(vec2(ray.x * 4.0 + 9.0, ray.y * 9.0)));
	colour = mix(colour, vec3(0.66, 0.54, 0.38), low * 0.62 * (1.0 - 0.6 * smoothstep(0.0, 0.3, here)));
	// Rain and distance over the sea.
	colour = mix(veil, colour, smoothstep(0.0, 0.07, ray.y));
	return vec4(colour, 1.0);
}
]]

local pass: any = nil

-- A screen's colour as the light it stands for.
local function linear(share: number): number
	return if share <= 0.04045 then share / 12.92 else ((share + 0.055) / 1.055) ^ 2.4
end

-- `mist` is the colour of the fog that lies on the sea.
function Sky.Build(sun: Vector3, mist: Color3)
	local shader = Instance.new("ShaderScript")
	shader.Name = "TuftCoastSky"
	shader.Source = SOURCE
	shader.Parent = Lighting
	local made: any = Instance.new("RenderPass")
	made.Name = "TuftCoastSkyPass"
	made.Shader = "TuftCoastSky"
	made.Stage = Enum.PassStage.Transparent
	made.Order = 9
	made.Enabled = false
	made.Parent = Lighting
	made:SetMaterialParameter("sun", sun)
	made:SetMaterialParameter("veil", Vector3.new(linear(mist.R), linear(mist.G), linear(mist.B)))
	pass = made
	local function here()
		made.Enabled = workspace:GetAttribute("TuftSet") == "Coast"
	end
	workspace:GetAttributeChangedSignal("TuftSet"):Connect(here)
	here()
end

local watched: Instance? = nil

function Sky.Step(seconds: number)
	local now = pass
	if now == nil then
		return
	end
	now:SetMaterialParameter("clock", seconds)
	-- The film makes the eye after the sets are built.
	if watched == nil then
		local eye = workspace:FindFirstChild("TuftEye")
		if eye ~= nil then
			watched = eye
			local function see()
				local frame = eye:GetAttribute("Frame")
				if typeof(frame) == "CFrame" then
					local axis, angle = frame:ToAxisAngle()
					local half = axis * math.sin(angle / 2)
					now:SetMaterialParameter("turn", Rect.new(half.X, half.Y, half.Z, math.cos(angle / 2)))
				end
			end
			eye:GetAttributeChangedSignal("Frame"):Connect(see)
			see()
		end
	end
end

return Sky
