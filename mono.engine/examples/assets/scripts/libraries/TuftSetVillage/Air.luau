--!strict
-- The sun in the haze of shots 3, 4 and 6: single shafts that come down between the crowns, and haze that lies only
-- far back, brighter the nearer it is to the sun. The village itself stands in clear air.
--
-- The engine's own rays need open sky round the sun in the picture, and here crowns cover it. So the shafts are
-- made in the space itself: the crowns are a pattern across the sun's way, and a walk from the eye adds up how
-- much of the haze it lights. The shafts add light and hide nothing.

local Actor = require(script.Parent.Parent.TuftShow.Actor)
local Director = require(script.Parent.Parent.TuftShow.Director)
local Murk = require(script.Parent.Parent.TuftSetCave.Murk)
local Types = require(script.Parent.Parent.TuftShow.Types)

local Film = require(script.Parent.Film)
local Layout = require(script.Parent.Layout)
local Looks = require(script.Parent.Looks)

local Air = {}

-- For each shot: how thick the far haze is to a metre, how strong the shafts and the glow of the haze are, and from
-- how many metres on it lies.
local MOODS: { [number]: Rect } = {
	[3] = Rect.new(0.03, 1.1, 1.2, 26),
	[4] = Rect.new(0.035, 1.1, 1.3, 11),
	[6] = Rect.new(0.04, 1.6, 1.7, 15),
}
-- How golden the haze is, 0 to 1, and how bright a single wide shaft is, which comes down behind the trunk of the caps.
local GOLD: { [number]: number } = { [3] = 0.25, [4] = 0.6, [6] = 1 }
local BEAM: { [number]: number } = { [4] = 0.07 }
local BEHIND = Layout.On(Layout.CapTrunk.X + 5.5, Layout.CapTrunk.Y - 3, 4).Position

local MARCH = [[
vec4 Pass(PassInput i) {
	if (mood.x <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
	vec3 way = Way(i.UV);
	float stretch = length(way);
	way /= stretch;
	float far = min(i.Depth * stretch, 84.0);
	const int STEPS = 24;
	float start = Start(i.UV), before = 0.0, clear = 1.0;
	// Haze throws light on mostly the way it came: brightest where one looks towards the sun.
	float toward = dot(way, SUN) * 0.5 + 0.5;
	float throws = 0.3 + 1.7 * pow(toward, 4.0);
	vec3 round_ = mix(GLOW, GOLDEN, more.x) * (0.35 + 1.4 * pow(toward, 5.0)) * mood.z;
	vec3 light = vec3(0.0);
	for (int step = 0; step < STEPS; ++step) {
		float along = (float(step) + start) / float(STEPS), ends = float(step + 1) / float(STEPS);
		vec3 p = eye.xyz + way * far * along * (0.35 + 0.65 * along);
		float next = far * ends * (0.35 + 0.65 * ends);
		// Where the crowns let the sun through, wide gaps with ragged edges. They hardly move.
		vec2 across = vec2(dot(p, ACROSS), dot(p, UP));
		float gap = Noise(vec3(across * 0.34, eye.w * 0.05)) * 0.7 + Noise(vec3(across * 1.3 + 9.0, eye.w * 0.09)) * 0.3;
		float beam = smoothstep(0.56, 0.72, gap);
		float cloud = Noise(p * 0.17 + vec3(eye.w * 0.06, 0.0, eye.w * 0.03));
		float away = distance(p, eye.xyz);
		float haze = mood.x * (0.55 + 0.9 * cloud) * smoothstep(mood.w, mood.w * 1.9, away);
		float lost = 1.0 - exp(-haze * (next - before));
		float shaft = beam * throws * mood.y * (0.0045 * (0.4 + cloud) * smoothstep(5.0, 16.0, away) * (next - before) + 0.45 * lost);
		vec2 off = across - more.yz;
		shaft += more.w * exp(-dot(off, off) / 1.9) * (0.5 + cloud) * (next - before);
		light += clear * (lost * round_ + SUNLIGHT * shaft);
		clear *= 1.0 - lost;
		before = next;
	}
	return vec4(light, clear);
}
]]

local OVER = [[
vec4 Pass(PassInput i) {
	if (mood.x <= 0.0) return vec4(0.0);
	vec4 murk = Gathered(i);
	return vec4(Colour(i.UV).rgb * murk.a + murk.rgb, 1.0);
}
]]

local function vec3(value: Vector3): string
	return string.format("vec3(%.4f, %.4f, %.4f)", value.X, value.Y, value.Z)
end

-- Answers what shows the air of a shot at a second of it, and hides it in the shots without.
function Air.Build(origin: CFrame): (shot: number, seconds: number) -> ()
	-- The passes work in the set's own space, and sets stand unturned, so the sun is the same there.
	local sun = Looks.VillageLeap.Sun
	local across = sun:Cross(Vector3.yAxis).Unit
	local up = across:Cross(sun).Unit
	local head = table.concat({
		`const vec3 SUN = {vec3(sun)}, ACROSS = {vec3(across)}, UP = {vec3(up)};`,
		"const vec3 SUNLIGHT = vec3(1.15, 1.02, 0.72), GLOW = vec3(0.15, 0.165, 0.135), GOLDEN = vec3(0.36, 0.255, 0.115);",
		"",
	}, "\n")
	local air = Murk.new("Village", "VillageAir", head .. MARCH, OVER)
	local scenes: { [number]: Director.Scene } = {}
	for _, shot in Film.Shots do
		if MOODS[shot.Id] ~= nil then
			scenes[shot.Id] = { Set = nil :: any, Shot = shot, Origin = origin, Score = Actor.Read(shot, origin) }
		end
	end
	return function(shot, seconds)
		local scene = scenes[shot]
		if scene == nil then
			air.Hide()
			return
		end
		air.Step(origin:ToObjectSpace((Director.Eye(scene, seconds))), seconds + 20, MOODS[shot], Rect.new(GOLD[shot] or 0, BEHIND:Dot(across), BEHIND:Dot(up), BEAM[shot] or 0))
	end
end

return Air
