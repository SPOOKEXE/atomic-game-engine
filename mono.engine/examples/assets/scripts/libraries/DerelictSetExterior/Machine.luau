--!strict
-- The painted machinery: spine, hub, streets, the port and its tunnel, the frame of the tug.
--
-- Three things here are not in the kit's paint. What faces the planet gets some of its blue, as
-- ambient light alone leaves the hub a hole in its ring. A low sun behind the station draws a
-- warm line on what turns away from the lens, as on the white plating. And the tunnel of the port
-- glows a little from its own lamps' light, which goes from wall to wall and which lamps without
-- bounces do not give. No picture is read: each grain is lost to its mean before it can sparkle.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local SOURCE = [[
// A material holds sixteen numbers, and none of these may lie across two of its fours: that is
// why each vec3 has a float beside it.
// How much of a knocked edge is bare, and the colour of what shows there.
#pragma parameter float worn = 0.3
#pragma parameter vec3 bare = 0.36, 0.35, 0.33
// The planet's light, and cells of the grain to a metre: flakes are as big as a finger nail near
// by and a hand far off.
#pragma parameter vec3 sky = 0, 0, 0
#pragma parameter float grain = 60
// The way to a low sun, and how strong the light is that the walls of the port throw at each other.
#pragma parameter vec3 dawn = 0, 0, 0
#pragma parameter float bounce = 0
// The mouth of the port.
#pragma parameter vec3 port = 0, 0, 0

float Dice(vec2 cell) {
	uvec2 q = uvec2(ivec2(cell) + 65536) * uvec2(1597334677u, 3812015801u);
	uint n = (q.x ^ q.y) * 1597334677u;
	n = (n ^ (n >> 15)) * 2246822519u;
	return float((n ^ (n >> 13)) & 0xffffffu) / 16777215.0;
}
// Smooth noise with one cell to a unit; its mean once a pixel is as wide as a cell.
float Grain(vec2 p, float wide) {
	if (wide >= 1.0) return 0.5;
	vec2 cell = floor(p), t = p - cell;
	t = t * t * (3.0 - 2.0 * t);
	float n = mix(mix(Dice(cell), Dice(cell + vec2(1.0, 0.0)), t.x), mix(Dice(cell + vec2(0.0, 1.0)), Dice(cell + vec2(1.0, 1.0)), t.x), t.y);
	return mix(n, 0.5, smoothstep(0.3, 1.0, wide));
}

void Surface(SurfaceInput i, inout SurfaceOutput s) {
	vec4 piece = i.Attributes[0];
	vec2 metres = i.MeshUV * 2.0 + piece.x * vec2(7.31, 3.77);
	float wide = max(fwidth(metres.x), fwidth(metres.y));
	float broad = Grain(metres * 1.7, wide * 1.7);
	float fine = 0.6 * Grain(metres * grain, wide * grain) + 0.4 * Grain(metres * grain * 3.1, wide * grain * 3.1);

	vec3 albedo = inColour.rgb * (0.82 + 0.36 * piece.x) * (0.8 + 0.4 * broad) * (1.0 - 0.4 * piece.z);
	float reach = worn * (0.45 + 1.1 * broad);
	float gone = smoothstep(1.0 - reach, 1.1 - reach, piece.y * (0.2 + 0.85 * fine));
	albedo = mix(albedo, bare * (0.7 + 0.6 * fine), gone);

	vec3 light = sky * (0.55 - 0.45 * i.Normal.y);
	vec3 deep = i.WorldPosition - port;
	if (bounce > 0.0 && deep.z < 0.2 && deep.z > -42.0 && dot(deep.xy, deep.xy) < 81.0) {
		// White at the mouth, amber at the lock, and more on what looks at the middle of the way.
		float inner = smoothstep(6.0, 36.0, -deep.z);
		vec3 middle = normalize(vec3(-deep.xy, 2.0));
		light = bounce * mix(vec3(0.5, 0.48, 0.46), vec3(1.0, 0.56, 0.24), inner) * (0.45 + 0.55 * max(dot(i.Normal, middle), 0.0));
	}
	light *= 1.0 - 0.6 * piece.z;

	vec3 edge = vec3(0.0);
	float power = length(dawn);
	if (power > 0.0) {
		vec3 to = dawn / power;
		float turned = 1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0);
		edge = vec3(1.0, 0.52, 0.22) * power * turned * turned * turned * smoothstep(0.3, 0.95, dot(-i.View, to)) * smoothstep(-0.45, 0.1, dot(i.Normal, to));
	}
	s.Albedo = albedo;
	s.Emissive = albedo * light + edge;
	s.Roughness = mix(0.62 + 0.2 * (broad - 0.5), 0.4, gone);
	s.Metalness = 0.0;
	s.Occlusion = 1.0 - 0.6 * piece.z;
}
]]

local Machine = {}

local made: { [string]: Material } = {}

local function material(name: string): Material
	local ready = made[name]
	if ready ~= nil then
		return ready
	end
	if next(made) == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "DerelictMachine"
		shader.Source = SOURCE
		shader.Parent = ReplicatedStorage
	end
	local new = Instance.new("Material")
	new.Name = name
	new.Shader = "DerelictMachine"
	new.Parent = ReplicatedStorage
	made[name] = new
	return new
end

-- Paints a part of the kit's meshes. `near` is for what stands an arm's length from the lens:
-- more of its edges are knocked bare, and no light of the planet or the port is on it.
function Machine.Paint(part: MeshPart, tint: Color3, near: boolean)
	part.MaterialInstance = material(if near then "DerelictMachineNear" else "DerelictMachine")
	part.Color = tint
end

-- Where the port's mouth is, and how strongly the walls behind it light each other.
function Machine.Port(at: Vector3, bounce: number)
	local far = material("DerelictMachine")
	far:SetMaterialParameter("port", at)
	far:SetMaterialParameter("bounce", bounce)
	local near = material("DerelictMachineNear")
	near:SetMaterialParameter("worn", 0.21)
	near:SetMaterialParameter("grain", 170)
	near:SetMaterialParameter("bare", Vector3.new(0.19, 0.185, 0.175))
end

-- The light of a shot: what the planet gives to a face that looks down at it, and the way to a
-- sun behind the station, as long as the line it draws is bright; zero for none.
function Machine.Light(sky: Vector3, dawn: Vector3)
	local far = material("DerelictMachine")
	far:SetMaterialParameter("sky", sky)
	far:SetMaterialParameter("dawn", dawn)
end

return Machine
