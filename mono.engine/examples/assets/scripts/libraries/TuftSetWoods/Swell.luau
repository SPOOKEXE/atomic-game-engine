--!strict
-- The rings that run outwards over the stream from where Tuft bursts out of it. The engine's water knows nothing of who
-- stands in it. The lens is a hand above the stream, so what is seen of a ring is its slope: the side towards us throws
-- back the dark wood and not the bright sky, and a thread of foam runs on the first crest.

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Swell = {}

-- How far out they are built, in metres, and how steeply they rise inwards there: a mesh without any height would leave
-- the shader none to give.
local WIDE, TALL = 2.4, 0.2

-- The first free row of a point is where it is, as a cosine and a sine, and how many metres it is behind the first ring.
local SHADER = "TuftWoodsSwell"
local SOURCE = [[
#pragma parameter float age = -1 // seconds since the water broke
void Vertex(inout VertexInput v) {
	vec2 way = v.Attribute[0].xy;
	float behind = v.Attribute[0].z, built = v.Attribute[0].w;
	float out_ = max(0.36 + 1.35 * max(age, 0.0) - behind, 0.2);
	// How strong the rings are so far behind the first one, the same as below: the two halves share no functions.
	float strong = smoothstep(0.0, 0.07, behind) * smoothstep(0.62, 0.1, behind) * smoothstep(1.1, 0.35, age) * smoothstep(0.0, 0.08, age);
	float high = 0.032 * strong * (0.6 - cos(behind * 31.4));
	float steep = -0.032 * strong * 31.4 * sin(behind * 31.4);
	vec3 rest = vec3(way.x * built, behind * TALL, way.y * built);
	v.Position += vec3(way.x * out_, high, way.y * out_) - rest;
	v.Normal = normalize(vec3(-way.x * steep, 1.0, -way.y * steep));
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
	if (age <= 0.0 || age >= 1.1) discard;
	float behind = i.Attributes[0].z;
	float strong = smoothstep(0.0, 0.07, behind) * smoothstep(0.62, 0.1, behind) * smoothstep(1.1, 0.35, age) * smoothstep(0.0, 0.08, age);
	float shreds = Grain(vec2(i.MeshUV.x * 90.0, behind * 24.0)) * 0.6 + Grain(vec2(i.MeshUV.x * 260.0, behind * 60.0)) * 0.4;
	float foam = smoothstep(0.05, 0.1, behind) * smoothstep(0.17, 0.11, behind) * smoothstep(0.42, 0.62, shreds) * smoothstep(0.8, 0.2, age);
	o.Albedo = mix(vec3(0.03, 0.032, 0.024), vec3(0.62, 0.62, 0.58), foam);
	o.Roughness = mix(0.12, 0.8, foam);
	o.Emissive = vec3(0.2, 0.17, 0.12) * foam;
	o.Alpha = clamp(max(0.52 * strong, 0.7 * foam * strong), 0.0, 0.7);
}
]]

local ROUND, DEEP = 96, 32
local LONG = 0.62

export type Swell = { Step: (seconds: number) -> () }

-- `middle` is where Tuft comes out of the water, on the water, and `breaks` the second of the shot at which it does.
function Swell.Build(middle: Vector3, breaks: number, frame: CFrame, parent: Instance): Swell
	local b = Shapes.New((ROUND + 1) * (DEEP + 1))
	for step = 0, ROUND do
		local turn = step / ROUND
		local angle = turn * 2 * math.pi
		local x, z = math.cos(angle), math.sin(angle)
		for row = 0, DEEP do
			local behind = row / DEEP * LONG
			local built = WIDE - behind
			Shapes.Point(b, middle + Vector3.new(x * built, behind * TALL, z * built), Vector3.yAxis, turn, behind)
			Shapes.Row(b, 0, x, z, behind, built)
		end
	end
	for step = 0, ROUND - 1 do
		for row = 0, DEEP - 1 do
			local a = step * (DEEP + 1) + row
			local c = a + DEEP + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = SHADER
	shader.Source = string.gsub(SOURCE, "TALL", string.format("%.4f", TALL))
	shader.Parent = game:GetService("ReplicatedStorage")
	local material = Instance.new("Material")
	material.Name = SHADER
	material.Shader = SHADER
	material.Parent = game:GetService("ReplicatedStorage")
	local part = Shapes.Part("Swell", Shapes.Finish(b, "Swell"), material, frame, parent)
	part.CastShadow = false
	-- With any transparency it blends with the water under it.
	part.Transparency = 0.02
	return {
		Step = function(seconds: number)
			part:SetMaterialParameter("age", seconds - breaks)
		end,
	}
end

return Swell
