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
// The mouth of the port; near the lens the middle of the tug's screen, whose way out is `dawn` then.
#pragma parameter vec3 port = 0, 0, 0
// 1 for what stands an arm's length from the lens. On the far paint a part of it: how strongly the
// lamps of the port wash the hub beside it, for the shot that flies past.
#pragma parameter float near = 0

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

// Paint that hands have used for years: `m` is metres on it.
void Used(vec2 m, float wide, vec4 piece, SurfaceInput i, inout SurfaceOutput s) {
	float broad = Grain(m * 5.0, wide * 5.0), hand = Grain(m * 23.0, wide * 23.0);
	float fine = 0.6 * Grain(m * grain, wide * grain) + 0.4 * Grain(m * grain * 3.1, wide * grain * 3.1);
	vec3 albedo = inColour.rgb * (0.56 + 0.34 * piece.x) * (0.78 + 0.44 * broad);
	float rough = 0.58 + 0.2 * (hand - 0.5);
	// Where palms and sleeves rub, the paint is dark and shines.
	float oily = smoothstep(0.56, 0.78, broad * 0.7 + hand * 0.3);
	albedo *= 1.0 - 0.35 * oily;
	rough = mix(rough, 0.33, oily);
	// Large faces are sheets with a dark joint now and then, and rivets beside it.
	vec2 sheet = vec2(0.41, 0.29), at = m / sheet, cell = floor(at), in_ = (at - cell) * sheet;
	float joint = 0.0, rivet = 0.0;
	if (Dice(vec2(cell.x, 7.0)) < 0.6) {
		joint = 1.0 - smoothstep(0.0012, 0.0012 + wide, in_.x);
		rivet = 1.0 - smoothstep(0.0032, 0.0032 + wide, length(vec2(in_.x - 0.013, mod(m.y, 0.05) - 0.025)));
	}
	if (Dice(vec2(cell.y, 19.0)) < 0.6) joint = max(joint, 1.0 - smoothstep(0.0012, 0.0012 + wide, in_.y));
	// Fine scratches in two ways, in patches.
	float line = max(Grain(vec2(m.x * 5.0 + m.y, m.y * 330.0 - m.x * 70.0), wide * 330.0), Grain(vec2(m.y * 7.0, m.x * 290.0 + m.y * 110.0), wide * 290.0));
	float scratch = smoothstep(0.86, 0.96, line) * smoothstep(0.45, 0.7, hand) * 0.7;
	// An edge is rubbed bare where hands and boots reach it, a hand's breadth here and there.
	float rubbed = smoothstep(0.86, 1.0, piece.y) * smoothstep(0.56, 0.74, 0.55 * hand + 0.45 * Grain(m * 9.0 + 40.0, wide * 9.0)) * (0.35 + 0.65 * fine);
	float reach = worn * (0.45 + 1.1 * broad);
	float chip = smoothstep(1.0 - reach, 1.1 - reach, piece.y * (0.2 + 0.85 * fine));
	float gone = clamp(max(rubbed * 0.45, chip * 0.4) + scratch + rivet * 0.3, 0.0, 1.0);
	// Dust lies on what looks up, dirt in the corners.
	float dust = smoothstep(0.35, 0.95, i.Normal.y) * (0.25 + 0.75 * hand) * 0.5;
	albedo = mix(albedo, vec3(0.095, 0.09, 0.082), dust);
	albedo *= (1.0 - 0.6 * piece.z) * (1.0 - 0.75 * joint);
	albedo = mix(albedo, bare * (0.75 + 0.5 * fine), gone);
	s.Albedo = albedo;
	s.Roughness = mix(mix(rough, 0.85, dust), 0.3, gone);
	// The screen is a soft lamp on all that stands round it.
	vec3 to = port - i.WorldPosition;
	float far2 = dot(to, to);
	to /= sqrt(far2 + 1e-6);
	s.Emissive = albedo * vec3(0.05, 1.0, 0.42) * bounce * (0.3 + 0.7 * max(dot(i.Normal, to), 0.0)) * (0.35 + 0.65 * max(-dot(to, dawn), 0.0)) / (far2 + 0.05);
	// The light of the keys and the box goes round the cabin from plate to plate: most of it falls on
	// what looks down at the desk, or the roof and the ribs of the window are holes.
	vec3 mid_ = port + dawn * 0.4 + vec3(0.0, 0.4, 0.0) - i.WorldPosition;
	float round_ = mix(1.1, 25.0, pow(clamp(0.5 - 0.5 * i.Normal.y, 0.0, 1.0), 1.5)) * (0.5 + 0.5 * max(dot(i.Normal, normalize(mid_)), 0.0));
	s.Emissive += albedo * vec3(1.0, 0.8, 0.56) * bounce * round_ / (dot(mid_, mid_) + 1.5);
	s.Metalness = 0.0;
	s.Occlusion = 1.0 - 0.6 * piece.z;
}

void Surface(SurfaceInput i, inout SurfaceOutput s) {
	vec4 piece = i.Attributes[0];
	vec2 metres = i.MeshUV * 2.0 + piece.x * vec2(7.31, 3.77);
	float wide = max(fwidth(metres.x), fwidth(metres.y));
	if (near > 0.5) {
		Used(metres, wide, piece, i, s);
		return;
	}
	float broad = Grain(metres * 1.7, wide * 1.7), slow = Grain(metres * 0.27, wide * 0.27);
	float fine = 0.6 * Grain(metres * grain, wide * grain) + 0.4 * Grain(metres * grain * 3.1, wide * grain * 3.1);

	vec3 paint = inColour.rgb;
	// Every face is built of smaller plates than its mesh has: two sizes of them, each with its own
	// tone and a dark joint, and some of the small ones are vents. Triangles as fine as this would
	// be millions. What is thinner than a pixel covers its share of it, or goes to its mean.
	vec2 big = metres / vec2(1.25, 0.8);
	big.x += Dice(vec2(floor(big.y), 3.0));
	vec2 cell = floor(big), in_ = big - cell;
	float joint = min(min(in_.x, 1.0 - in_.x) * 1.25, min(in_.y, 1.0 - in_.y) * 0.8);
	float lines = clamp((0.016 - joint) / wide + 0.5, 0.0, min(1.0, 0.032 / wide));
	float shade = mix(mix(0.62, 1.2, Dice(cell + 31.0)), 0.91, smoothstep(0.3, 1.0, wide));
	if (Dice(cell + 57.0) < 0.55) {
		vec2 small = in_ * vec2(4.0, 3.0), cell2 = floor(small), at = (small - cell2) * vec2(0.3125, 0.2667);
		float share = 1.0 - smoothstep(0.09, 0.28, wide);
		float edge = min(min(at.x, 0.3125 - at.x), min(at.y, 0.2667 - at.y));
		float kind2 = Dice(cell * 7.0 + cell2 + 83.0);
		lines = max(lines, clamp((0.009 - edge) / wide + 0.5, 0.0, min(1.0, 0.018 / wide)) * share);
		shade *= mix(1.0, 0.7 + 0.5 * kind2, share);
		if (kind2 > 0.8 && edge > 0.035) shade *= mix(1.0, 0.45 + 0.4 * step(0.5, fract(at.y * 26.0)), 1.0 - smoothstep(0.01, 0.03, wide));
	}
	paint *= shade * (1.0 - 0.8 * lines);
	vec3 deep = i.WorldPosition - port;
	bool inside = bounce > 0.0 && deep.z < 0.2 && deep.z > -42.0 && dot(deep.xy, deep.xy) < 81.0;
	// Along the spine each piece was made in another yard and burnt in another year. The streets of
	// the rings stay one dark mass: beside it the white of the hull is white.
	if (!inside && i.WorldPosition.x < 150.0 && i.WorldPosition.y * i.WorldPosition.y + i.WorldPosition.z * i.WorldPosition.z < 520.0) {
		float kind = fract(piece.x * 17.0 + 0.37);
		if (kind < 0.13) paint = vec3(0.40, 0.375, 0.325);
		else if (kind < 0.20) paint = vec3(0.21, 0.135, 0.065);
		else if (kind < 0.29) paint = vec3(0.05, 0.034, 0.025);
		else if (kind < 0.47) paint *= 0.36;
		else if (kind < 0.58) paint *= vec3(1.65, 1.75, 1.85);
		paint *= mix(0.62, 1.2, smoothstep(0.25, 0.7, slow));
	}
	// Forty years of thrusters blew into the port: its lining is dull and sooty, in patches.
	// The rim round it is what ships knock against: soot in streaks from the middle, and patches where
	// the paint is off.
	float wide2 = dot(deep.xy, deep.xy), bared = 0.0;
	if (bounce > 0.0 && deep.z > -0.7 && deep.z < 1.4 && wide2 > 44.0 && wide2 < 123.0) {
		float reach2 = sqrt(wide2);
		vec2 round2 = vec2(atan(deep.y, deep.x) * 9.0, reach2);
		paint *= mix(0.42, 1.12, Grain(round2 * vec2(2.6, 0.35), wide * 2.6)) * mix(0.6, 1.0, smoothstep(6.8, 7.6, reach2));
		bared = smoothstep(0.69, 0.73, 0.5 * Grain(round2 * 2.3 + 9.0, wide * 2.3) + 0.3 * Grain(round2 * 7.1, wide * 7.1) + 0.2 * Grain(round2 * 23.0, wide * 23.0));
	}
	float soot = inside ? 0.3 + 0.7 * smoothstep(0.3, 0.72, 0.65 * slow + 0.35 * fract(piece.x * 23.0)) : 1.0;
	paint *= soot;
	vec3 albedo = paint * (0.82 + 0.36 * piece.x) * (0.8 + 0.4 * broad) * (1.0 - 0.4 * piece.z);
	float reach = worn * (0.45 + 1.1 * broad);
	float gone = smoothstep(1.0 - reach, 1.1 - reach, piece.y * (0.2 + 0.85 * fine));
	if (inside) gone *= 0.45 * soot;
	gone = max(gone, bared * 0.55);
	albedo = mix(albedo, bare * (0.7 + 0.6 * fine), gone);

	vec3 light = sky * (0.55 - 0.45 * i.Normal.y);
	if (inside) {
		// White at the mouth, amber at the lock, and more on what looks at the middle of the way.
		float inner = smoothstep(6.0, 36.0, -deep.z);
		vec3 middle = normalize(vec3(-deep.xy, 2.0));
		light = bounce * mix(vec3(0.5, 0.48, 0.46), vec3(1.0, 0.56, 0.24), inner) * (0.45 + 0.55 * max(dot(i.Normal, middle), 0.0));
	}
	light *= 1.0 - 0.6 * piece.z;
	// From fifty metres the hub in the shade is a heap of loose blocks with white slivers of sun. The
	// wash falls on it as on a plain drum, and what the sun picks out keeps a fifth of its white.
	vec3 hub = vec3(i.WorldPosition.x - port.x + 43.0, i.WorldPosition.yz);
	if (near > 0.0 && abs(hub.x) < 15.0 && dot(hub.yz, hub.yz) < 520.0) {
		vec3 out_ = normalize(vec3(0.0, hub.yz) + vec3(0.0, 1e-4, 0.0)), from = vec3(24.0, 25.0, 24.0) - hub;
		vec3 round_ = normalize(mix(i.Normal, out_, dot(hub.yz, hub.yz) < 230.0 ? 0.7 : 0.25));
		float turned2 = max(dot(round_, normalize(from)), 0.0);
		vec3 grey = vec3(0.2, 0.2, 0.205) * (1.0 - 0.6 * lines);
		light += near * vec3(1.0, 0.93, 0.82) * turned2 * turned2 * 2400.0 / (dot(from, from) + 200.0);
		vec3 even = mix(albedo, grey, 0.65);
		light *= even / max(albedo * 0.2, vec3(1e-3));
		albedo *= 0.2;
	}

	vec3 edge = vec3(0.0);
	float power = length(dawn);
	if (power > 0.0) {
		vec3 to = dawn / power;
		float turned = 1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0);
		edge = vec3(1.0, 0.52, 0.22) * power * turned * turned * turned * smoothstep(0.3, 0.95, dot(-i.View, to)) * smoothstep(-0.45, 0.1, dot(i.Normal, to));
	}
	s.Albedo = albedo;
	s.Emissive = albedo * light + edge;
	s.Roughness = mix((inside ? 0.8 : 0.62) + 0.2 * (broad - 0.5), 0.4, gone);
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
	near:SetMaterialParameter("bare", Vector3.new(0.2, 0.193, 0.18))
	near:SetMaterialParameter("near", 1)
end

-- Where the middle of the tug's screen is and which way it looks, in the world: it is a soft green
-- lamp on the desk round it, and costs no light. `strength` is what reaches a face a metre off.
function Machine.Screen(at: CFrame, strength: number)
	local near = material("DerelictMachineNear")
	near:SetMaterialParameter("port", at.Position)
	near:SetMaterialParameter("dawn", at.ZVector)
	near:SetMaterialParameter("bounce", strength)
end

-- The light of a shot: what the planet gives to a face that looks down at it, and the way to a
-- sun behind the station, as long as the line it draws is bright; zero for none. `wash` is what the
-- lamps of the port throw at the hub beside it, below a half.
function Machine.Light(sky: Vector3, dawn: Vector3, wash: number)
	local far = material("DerelictMachine")
	far:SetMaterialParameter("sky", sky)
	far:SetMaterialParameter("dawn", dawn)
	far:SetMaterialParameter("near", wash)
end

return Machine
