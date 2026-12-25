--!strict
-- The evening sky over the sea of shot 8. The engine's clouds are even from end to end and bleach to one cream
-- against the low sun. This pass deepens the sky away from the sun, lays two bands of cloud over it and closes the
-- strip between the sea's far end and the horizon. It paints only where nothing else was drawn, and runs only in
-- that shot. The film says where the eye is, in `workspace.TuftEye`.

local Lighting = game:GetService("Lighting")

local Evening = {}

local SOURCE = [[
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec3 sun = 0, 1, 0
#pragma parameter float clock = 0
#pragma parameter vec3 sea = 0.1, 0.1, 0.1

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
// How thick a band is that lies `at` high, `wide` to each side: flat below and heaped above.
float Band(vec2 p, float at, float wide, float seed) {
	float heap = 0.6 * Noise(vec2(p.x * 9.0 + seed, seed)) + 0.4 * Noise(vec2(p.x * 26.0 + seed, p.y * 40.0));
	float off = p.y - at - (Noise(vec2(p.x * 4.0 + seed, 7.0)) - 0.5) * 0.014;
	float reach = off > 0.0 ? wide * (0.35 + 1.5 * heap) : wide * 0.5;
	float torn = 0.6 * Noise(vec2(p.x * 16.0 + seed, p.y * 70.0)) + 0.4 * Noise(vec2(p.x * 48.0, p.y * 170.0 + seed));
	return exp(-off * off / (reach * reach)) * (0.55 + 0.9 * torn);
}
vec3 Evening(vec3 sky, vec3 ray) {
	// The sea ends a little under the horizon, in the colour of the haze that lies on it.
	if (ray.y < 0.0) return sea;
	float near = max(dot(ray, sun), 0.0);
	// Gold lies low over the sea and widest under the sun; higher up it cools to a dusky rose.
	float light = dot(sky, vec3(0.3, 0.55, 0.15));
	vec3 tint = mix(vec3(1.12, 0.62, 0.2), vec3(0.62, 0.47, 0.47), smoothstep(0.03, 0.36, ray.y - 0.1 * pow(near, 12.0)));
	vec3 colour = mix(light * tint, sky, pow(near, 260.0));
	vec2 p = vec2(ray.x / max(-ray.z, 0.2) + clock * 0.0006, ray.y);
	// Each band thins out here and there, never both at one place.
	float rest = Noise(vec2(p.x * 3.0, 31.0));
	float thick = max(Band(p, 0.05, 0.015, 3.0) * mix(0.75, 1.15, rest), Band(p, 0.122, 0.03, 17.0) * mix(1.15, 0.75, rest));
	// Thin cloud glows, thick cloud is in its own shade.
	float glow = pow(near, 90.0);
	vec3 cloud = mix(vec3(1.0, 0.7, 0.45) * (0.8 + 0.6 * glow), vec3(0.27, 0.2, 0.2) * (1.0 + 0.8 * glow), smoothstep(0.35, 0.85, thick));
	return mix(colour, cloud, smoothstep(0.2, 0.6, thick) * 0.94);
}
vec4 Pass(PassInput i) {
	if (i.Depth < lighting.View.z * 0.999) return vec4(0.0);
	vec2 at = (i.UV - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 seen = normalize(vec3(at.x, -at.y, -1.0));
	vec3 q = vec3(turn.x, turn.y, turn.z);
	vec3 ray = seen + 2.0 * cross(q, cross(q, seen) + turn.w * seen);
	return vec4(Evening(Colour(i.UV).rgb, ray), 1.0);
}
]]

local pass: any = nil

-- Makes the pass. `sun` is where the look has the sun, `haze` the colour of the fog on the sea, and `shot` the
-- number of the shot it is for.
function Evening.Build(sun: Vector3, haze: Color3, shot: number)
	local shader = Instance.new("ShaderScript")
	shader.Name = "TuftWoodsEvening"
	shader.Source = SOURCE
	shader.Parent = Lighting
	local made: any = Instance.new("RenderPass")
	made.Name = "TuftWoodsEveningPass"
	made.Shader = "TuftWoodsEvening"
	made.Stage = Enum.PassStage.Transparent
	made.Order = 9
	made.Enabled = false
	made.Parent = Lighting
	made:SetMaterialParameter("sun", sun.Unit)
	-- The shader counts in light and not in the numbers of a screen.
	made:SetMaterialParameter("sea", Vector3.new(haze.R ^ 2.2, haze.G ^ 2.2, haze.B ^ 2.2))
	pass = made
	local function here()
		made.Enabled = workspace:GetAttribute("TuftShot") == shot
	end
	workspace:GetAttributeChangedSignal("TuftShot"):Connect(here)
	here()
end

local watched = false

function Evening.Step(seconds: number)
	local now = pass
	if now == nil then
		return
	end
	now:SetMaterialParameter("clock", seconds)
	if watched then
		return
	end
	-- The film makes the eye after the sets are built.
	local eye = workspace:FindFirstChild("TuftEye")
	if eye == nil then
		return
	end
	watched = true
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

return Evening
