--!strict
-- The air of the palace and the last word on its colours, on each player's own screen.
--
-- The first pass walks from the eye to what a pixel shows, at half the size, and gathers the light that hangs in the
-- air: mist that creeps over the floors, the moon's shafts behind the windows of the throne room, and a glow round
-- every lamp, which falls through the opened doors into the hall. The second lays that over the picture and grades it.
-- A pass does not know where the camera is, so what `Start` answers tells the first one.

local Lighting = game:GetService("Lighting")

local Layout = require(script.Parent.Layout)
local Lights = require(script.Parent.Lights)

local Air = {}

local EYE = [[
#pragma parameter vec4 eye = 0, 0, 0, 0
#pragma parameter vec4 turn = 0, 0, 0, 1
]]

local MARCH = [[
const int STEPS = 24;
// The way a pixel looks, as long as one metre straight ahead is there.
vec3 Way(vec2 uv) {
	vec2 at = (uv - 0.5) * vec2(lighting.Target.x * lighting.Target.w, 1.0) / (lighting.View.y * lighting.Target.w);
	vec3 way = vec3(at.x, -at.y, -1.0);
	vec3 twice = 2.0 * cross(turn.xyz, way);
	return way + turn.w * twice + cross(turn.xyz, twice);
}
float Hash(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.x + p.y) * p.z);
}
float Noise(vec3 p) {
	vec3 cell = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(
		mix(mix(Hash(cell), Hash(cell + vec3(1, 0, 0)), f.x), mix(Hash(cell + vec3(0, 1, 0)), Hash(cell + vec3(1, 1, 0)), f.x), f.y),
		mix(mix(Hash(cell + vec3(0, 0, 1)), Hash(cell + vec3(1, 0, 1)), f.x), mix(Hash(cell + vec3(0, 1, 1)), Hash(cell + vec3(1, 1, 1)), f.x), f.y),
		f.z
	);
}
// Where a walk starts, another place for each pixel of a square of four by four, which the second pass evens out.
float Start(vec2 uv) {
	ivec2 cell = ivec2(uv * lighting.Output.xy) & 3;
	return (float((cell.x * 5 + cell.y * 7 + cell.x * cell.y * 3) & 15) + 0.5) / 16.0;
}
float FloorAt(vec3 p) {
	if (p.z < DOOR_Z || length(p.xz - vec2(0.0, DOOR_Z + 1.0)) < LANDING) return 0.0;
	return length(p.xz - vec2(0.0, RING_Z)) < RING ? RING_Y : NAVE_Y;
}
// How much of the moon comes to `p` through the four windows on the east, with the shade of their lead in it.
float Moonlight(vec3 p) {
	if (p.z > DOOR_Z || p.x > WALL_X) return 0.0;
	vec3 q = p + MOON * ((WALL_X - p.x) / MOON.x);
	float along = (WINDOW_Z - q.z) / BAY;
	float index = floor(along + 0.5);
	if (index < 0.0 || index > 3.0) return 0.0;
	float across = abs(along - index) * BAY;
	float high = q.y - SILL;
	// The point of the arch.
	float wide = WINDOW_WIDE * 0.5 * (1.0 - smoothstep(0.55, 1.0, high / WINDOW_HIGH));
	float inside = smoothstep(0.0, 0.25, wide - across) * smoothstep(0.0, 0.2, high);
	float lead = 0.55 + 0.45 * smoothstep(0.05, 0.16, abs(fract((across + high * 0.6) * 0.9) - 0.5));
	return inside * lead;
}
// Whether a lamp in one room reaches a place in the other: only through the doors.
bool Sees(vec3 lamp, vec3 p) {
	if ((lamp.z - DOOR_Z) * (p.z - DOOR_Z) >= 0.0) return true;
	vec3 q = mix(p, lamp, (DOOR_Z - p.z) / (lamp.z - p.z));
	return abs(q.x) < DOOR_WIDE * (1.0 - smoothstep(5.0, 9.0, q.y)) && q.y > 0.0;
}
// The light that stands in the arch behind the throne: brightest at the height of her head, and gone before the stone.
vec3 Niche(vec3 way, float seen) {
	float at = (NICHE_Z - eye.z) / way.z;
	if (at <= 0.0 || at > seen) return vec3(0.0);
	vec2 q = (eye.xyz + way * at).xy;
	float high = clamp((q.y - DAIS_Y) / NICHE_HIGH, 0.0, 1.0);
	float wide = NICHE_WIDE * sqrt(1.0 - high * high * high);
	float inside = smoothstep(0.0, 0.9, wide - abs(q.x)) * smoothstep(-0.1, 0.4, q.y - DAIS_Y);
	vec2 off = (q - vec2(0.0, DAIS_Y + 4.4)) / vec2(2.6, 3.6);
	return vec3(0.13, 0.50, 0.86) * inside * (0.10 + 0.62 * exp(-dot(off, off)));
}
vec4 Pass(PassInput i) {
	vec3 way = Way(i.UV);
	float stretch = length(way);
	way /= stretch;
	float seen = i.Depth * stretch / SCALE, far = min(seen, 64.0);
	float start = Start(i.UV), before = 0.0, clear = 1.0;
	vec3 sum = vec3(0.0);
	for (int step = 0; step < STEPS; ++step) {
		float share = (float(step) + start) / float(STEPS), ends = float(step + 1) / float(STEPS);
		vec3 p = eye.xyz + way * far * share * (0.35 + 0.65 * share);
		float next = far * ends * (0.35 + 0.65 * ends);
		float above = max(p.y - FloorAt(p), 0.0);
		float roll = Noise(p * vec3(0.45, 0.9, 0.45) + vec3(eye.w * 0.06, 0.0, -eye.w * 0.045)) * 0.65
			+ Noise(p * vec3(1.3, 2.2, 1.3) - vec3(eye.w * 0.05, eye.w * 0.03, 0.0)) * 0.35;
		float mist = exp(-above / 0.5) * smoothstep(0.3, 0.8, roll) * 0.05;
		float density = 0.002 + mist;
		vec3 light = vec3(0.003, 0.010, 0.015);
		for (int lamp = 0; lamp < LAMPS; ++lamp) {
			vec3 off = LAMP_AT[lamp].xyz - p;
			float squared = dot(off, off), reach = LAMP_AT[lamp].w;
			if (squared > reach * reach || !Sees(LAMP_AT[lamp].xyz, p)) continue;
			float window = 1.0 - squared / (reach * reach);
			vec4 cone = LAMP_WAY[lamp];
			if (cone.w > -1.0) window *= smoothstep(cone.w, mix(cone.w, 1.0, 0.3), dot(-off, cone.xyz) / sqrt(max(squared, 1e-4)));
			light += LAMP_COLOUR[lamp] * window * window / (1.0 + squared);
		}
		vec3 lamp, near, side, from;
		Painted(p, lamp, near, side, from);
		light += near * 0.35 + side * 0.5;
		float moon = Moonlight(p);
		density += moon * 0.009;
		light += moon * vec3(0.55, 0.95, 1.25);
		float passed = exp(-density * (next - before));
		sum += clear * light * (1.0 - passed);
		clear *= passed;
		before = next;
	}
	return vec4(sum + clear * Niche(way, seen), clear);
}
]]

-- Dark teal in the shade and nearly white in the light, so the walls are ice and no indigo. A little
-- more contrast than the engine's own, and darker corners.
local GRADE = [[
vec4 Pass(PassInput i) {
	vec4 air = vec4(0.0);
	float whole = 0.0;
	for (int y = -1; y <= 1; y += 2) for (int x = -1; x <= 1; x += 2) {
		vec2 uv = i.UV + i.Texel * 2.0 * vec2(x, y);
		float share = 1.0 / (0.02 + abs(Depth(uv) - i.Depth) / max(i.Depth, 0.1));
		air += Previous(uv) * share;
		whole += share;
	}
	air /= whole;
	vec3 colour = max(Colour(i.UV).rgb, vec3(0.0)) * air.a + air.rgb;
	colour *= EXPOSURE;
	float light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour *= mix(vec3(0.88, 1.02, 1.06), vec3(1.0, 1.01, 1.03), smoothstep(0.03, 0.7, light));
	colour = pow(colour / 0.18, vec3(1.08)) * 0.18;
	light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour = max(mix(vec3(light), colour, mix(0.92, 1.0, smoothstep(0.02, 0.3, light))), vec3(0.0));
	colour *= 1.0 - 0.38 * smoothstep(0.35, 0.9, distance(i.UV, vec2(0.5)));
	return vec4(colour, 1.0);
}
]]

local EXPOSURE = 0.85

local function vec3(value: Vector3): string
	return string.format("vec3(%.4f, %.4f, %.4f)", value.X, value.Y, value.Z)
end

-- The palace's numbers for the first pass, so it and the rooms cannot disagree.
local function numbers(): string
	local throne, hall = Layout.Throne, Layout.Hall
	local lines: { string } = {}
	local function number(name: string, value: number)
		table.insert(lines, string.format("const float %s = %.4f;", name, value))
	end
	number("SCALE", Layout.SCALE)
	number("DOOR_Z", Layout.Doorway.Z)
	number("DOOR_WIDE", Layout.Doorway.HalfWide)
	number("LANDING", hall.LandingRadius)
	number("RING", hall.MedallionRadius)
	number("RING_Z", hall.MedallionZ)
	number("RING_Y", hall.Platform)
	number("NAVE_Y", hall.Nave)
	number("WALL_X", throne.East)
	number("DAIS_Y", throne.DaisHigh)
	number("NICHE_Z", throne.Niche.Z)
	number("NICHE_WIDE", throne.Niche.HalfWide)
	number("NICHE_HIGH", throne.Niche.High)
	number("WINDOW_Z", throne.Windows[1])
	number("BAY", throne.Bay)
	number("SILL", throne.WindowSill)
	number("WINDOW_WIDE", throne.WindowWide)
	number("WINDOW_HIGH", throne.WindowHigh)
	table.insert(lines, `const vec3 MOON = {vec3(Layout.Moon)};`)
	local places: { string }, colours: { string }, ways: { string } = {}, {}, {}
	for _, lamp in Lights.Lamps do
		table.insert(places, string.format("vec4(%.3f, %.3f, %.3f, %.3f)", lamp.At.X, lamp.At.Y, lamp.At.Z, lamp.Reach))
		-- A spot shines this way, as far off it as its cosine tells; -1 shines all round.
		local way = if lamp.To then (lamp.To - lamp.At).Unit else Vector3.zero
		local cosine = if lamp.To then math.cos(math.rad((lamp.Angle or 90) / 2)) else -1
		table.insert(ways, string.format("vec4(%.4f, %.4f, %.4f, %.4f)", way.X, way.Y, way.Z, cosine))
		table.insert(colours, vec3(Vector3.new(lamp.Color.R, lamp.Color.G, lamp.Color.B) * lamp.Power * (lamp.Glow or 1)))
	end
	table.insert(lines, `const int LAMPS = {#places};`)
	table.insert(lines, `const vec4 LAMP_AT[{#places}] = vec4[{#places}]({table.concat(places, ", ")});`)
	table.insert(lines, `const vec3 LAMP_COLOUR[{#places}] = vec3[{#places}]({table.concat(colours, ", ")});`)
	table.insert(lines, `const vec4 LAMP_WAY[{#places}] = vec4[{#places}]({table.concat(ways, ", ")});`)
	return table.concat(lines, "\n") .. "\n"
end

-- Hangs both passes into the world and answers what tells them where the eye is, once a frame.
function Air.Start(): (frame: CFrame, seconds: number) -> ()
	local passes: { RenderPass } = {}
	local sources = { EYE .. numbers() .. Lights.Painted() .. MARCH, string.format("const float EXPOSURE = %.3f;\n", EXPOSURE) .. GRADE }
	for index, source in sources do
		local shader = Instance.new("ShaderScript")
		shader.Name = `IceThroneAir{index}`
		shader.Source = source
		shader.Parent = Lighting
		local pass = Instance.new("RenderPass")
		pass.Name = `IceThroneAirPass{index}`
		pass.Shader = shader.Name
		pass.Stage = Enum.PassStage.Transparent
		pass.Composite = index == 2
		pass.Scale = if index == 1 then 0.5 else 1
		pass.Order = 90 + index
		pass.Parent = Lighting
		passes[index] = pass
	end
	return function(frame: CFrame, seconds: number)
		local axis, angle = frame:ToAxisAngle()
		local turn = axis * math.sin(angle / 2)
		local place = frame.Position / Layout.SCALE
		passes[1]:SetMaterialParameter("eye", Rect.new(place.X, place.Y, place.Z, seconds))
		passes[1]:SetMaterialParameter("turn", Rect.new(turn.X, turn.Y, turn.Z, math.cos(angle / 2)))
	end
end

return Air
