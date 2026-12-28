--!strict
-- The water that is thrown up all round Tuft as it bursts out of the stream with both hands: a thin wall with a torn edge
-- that rises, opens and falls in half a second. The shader sets it up from the shot's clock, so a moment can be shown again.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Crown = {}

-- The room the wall is built in, in metres, which holds all that the shader makes of it.
local WIDE, TALL = 1, 0.5

-- The first free row of a point is where it is round Tuft, as a cosine and a sine a little longer or shorter than one so
-- that the wall is not as round as a glass, how far up the wall it is and how tall
-- the wall gets there.
local SHADER = "TuftWoodsCrown"
local SOURCE = [[
#pragma parameter float age = -1 // seconds since the water broke
void Vertex(inout VertexInput v) {
	vec2 out_ = v.Attribute[0].xy;
	float up = v.Attribute[0].z, tall = v.Attribute[0].w;
	float t = clamp(age / 0.55, 0.0, 1.0);
	// Thrown up fast, it stands a moment and falls, and all the while it runs outwards, its edge ahead of its foot.
	float high = tall * 4.0 * t * (1.0 - t) * up;
	float wide = 0.31 + 0.42 * t * (1.4 - 0.4 * t) + 0.2 * t * up * up;
	vec3 rest = vec3(out_.x * WIDE, up * TALL, out_.y * WIDE);
	v.Position += vec3(out_.x * wide, high, out_.y * wide) - rest;
	v.Normal = normalize(vec3(out_.x, 0.35, out_.y));
}
float Dot(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Grain(vec2 p) {
	vec2 cell = floor(p), at = fract(p);
	at = at * at * (3.0 - 2.0 * at);
	return mix(mix(Dot(cell), Dot(cell + vec2(1, 0)), at.x), mix(Dot(cell + vec2(0, 1)), Dot(cell + vec2(1, 1)), at.x), at.y);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float t = age / 0.55, up = i.Attributes[0].z;
	if (t <= 0.0 || t >= 1.0) discard;
	// Strings run up the wall, and it tears between them the longer it stands and the higher up.
	float strings = 0.6 * Grain(vec2(i.MeshUV.x * 84.0, up * 6.0 - t * 3.0)) + 0.4 * Grain(vec2(i.MeshUV.x * 210.0, up * 13.0 - t * 5.0));
	float rip = 0.28 + 0.4 * t * (0.35 + 0.65 * up) + 0.08 * up;
	float torn = smoothstep(rip, rip + 0.12, strings);
	// White along the edges of the holes, clear between them.
	float foam = (1.0 - smoothstep(rip + 0.04, rip + 0.2, strings) * 0.8) * (0.4 + 0.6 * up);
	o.Albedo = vec3(0.6, 0.62, 0.6);
	o.Roughness = 0.5;
	o.Specular = 0.2;
	// The low sun stands behind it and comes through.
	o.Emissive = vec3(0.34, 0.27, 0.16) * foam;
	// It has no edge where it leaves the water.
	o.Alpha = clamp(smoothstep(0.0, 0.22, up) * torn * (0.12 + 0.5 * foam) * smoothstep(1.0, 0.86, up) * smoothstep(1.0, 0.6, t), 0.0, 0.7);
}
]]

local ROUND, UP = 240, 8

export type Crown = { Step: (seconds: number) -> () }

-- `middle` is where Tuft comes out of the water, and `breaks` the second of the shot at which it does.
function Crown.Build(middle: Vector3, breaks: number, frame: CFrame, parent: Instance): Crown
	local b = Shapes.New((ROUND + 1) * (UP + 1))
	for step = 0, ROUND do
		local turn = step / ROUND
		local angle = turn * 2 * math.pi
		local x, z = math.cos(angle), math.sin(angle)
		-- Fingers of unlike height. The noise is taken round a circle, so both ends meet.
		local finger = 0.45 + 0.7 * math.noise(x * 3.1, z * 3.1, 3.7) + 0.9 * math.noise(x * 9.3, z * 9.3, 8.1)
		local tall = 0.16 + 0.28 * math.clamp(finger, 0, 1)
		local uneven = 0.9 + 0.22 * math.noise(x * 2.3, z * 2.3, 5.9) + 0.12 * math.noise(x * 9.3, z * 9.3, 1.3)
		local wideX, wideZ = x * uneven, z * uneven
		for row = 0, UP do
			local up = row / UP
			Shapes.Point(b, middle + Vector3.new(wideX * WIDE, up * TALL, wideZ * WIDE), Vector3.new(x, 0, z), turn, up)
			Shapes.Row(b, 0, wideX, wideZ, up, tall)
		end
	end
	for step = 0, ROUND - 1 do
		for row = 0, UP - 1 do
			local a = step * (UP + 1) + row
			local c = a + UP + 1
			-- Seen from inside and from outside.
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = SHADER
	shader.Source = string.gsub(string.gsub(SOURCE, "WIDE", string.format("%.4f", WIDE)), "TALL", string.format("%.4f", TALL))
	shader.Parent = game:GetService("ReplicatedStorage")
	local material = Instance.new("Material")
	material.Name = SHADER
	material.Shader = SHADER
	material.Parent = game:GetService("ReplicatedStorage")
	local part = Shapes.Part("Crown", Shapes.Finish(b, "Crown"), material, frame, parent)
	part.CastShadow = false
	-- With any transparency it blends with what is behind it.
	part.Transparency = 0.02
	return {
		Step = function(seconds: number)
			part:SetMaterialParameter("age", seconds - breaks)
		end,
	}
end

return Crown
