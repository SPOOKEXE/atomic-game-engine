--!strict
-- The smear of his hand on its way to the handbrake and back. The shutter of the weather lane smears what the eye goes past and
-- leaves the car alone, so a hand that flies through the cabin would stand in it sharp as in a studio. This pass smears the
-- flying hand and forearm along their own way: `Smear.new()`, then `Draw` once a frame after the camera.
--
-- It knows the arm as a line over three places, hand, wrist and elbow, and where each was when the shutter opened. A pass can
-- not read what the bones wrote for the upscaler.

local Lighting = game:GetService("Lighting")

local Smear = {}
Smear.__index = Smear

-- Seconds the shutter is open: half as long as the seat's in RallyWeather/Weather.luau, or the hand is a blot and no hand.
local OPEN = 1 / 80
-- Metres the hand must go in that time before the pass is worth its cost, and the most it can go: more is a cut.
local LEAST, MOST = 0.004, 0.25

local SOURCE = [[
// Hand, wrist and elbow in the camera's own directions, metres, and how far the first two went while the shutter was open.
// A pass has room for four times four numbers, so the elbow's stand one by one in the gaps.
#pragma parameter vec3 hand = 0, 0, -1
#pragma parameter float elbowX = 0
#pragma parameter vec3 wrist = 0, 0, -1
#pragma parameter float elbowY = 0
#pragma parameter vec3 handWent = 0, 0, 0
#pragma parameter float elbowZ = -1
#pragma parameter vec3 wristWent = 0, 0, 0
#define elbow vec3(elbowX, elbowY, elbowZ)

// The elbow goes about so much less than the wrist. There is no room left to say it.
const float SLOWER = 0.45;
// How thick the arm is taken round its line at those places, metres, cloth included. Wheel and lever lie outside of it as soon
// as the hand is under way.
const vec3 THICK = vec3(0.108, 0.060, 0.082);
// Pixels from tap to tap, the most taps, and the longest smear as a share of the picture's height.
const float APART = 1.5, LONGEST = 0.038;
const int MOST_TAPS = 28;

vec2 OnScreen(vec3 at) {
	return vec2(0.5 + at.x / -at.z * lighting.View.y * lighting.Target.z, 0.5 - at.y / -at.z * lighting.View.y * lighting.Target.w);
}
// Where along the line `at` is, 0 at the hand, 1 at the wrist, 2 at the elbow, and how far off it is.
float Along(vec2 at, vec2 a, vec2 b, vec2 c, out float off) {
	vec2 ab = b - a, bc = c - b;
	float t = clamp(dot(at - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0), s = clamp(dot(at - b, bc) / max(dot(bc, bc), 1e-6), 0.0, 1.0);
	float first = length(at - a - ab * t), second = length(at - b - bc * s);
	off = min(first, second);
	return first <= second ? t : 1.0 + s;
}
float Between(vec3 three, float t) { return t < 1.0 ? mix(three.x, three.y, t) : mix(three.y, three.z, t - 1.0); }
vec3 Between3(vec3 a, vec3 b, vec3 c, float t) { return t < 1.0 ? mix(a, b, t) : mix(b, c, t - 1.0); }

// Whether the arm is what this pixel shows.
bool IsArm(vec2 uv) {
	float depth = Depth((floor(uv * lighting.Target.xy) + 0.5) * lighting.Target.zw);
	vec3 at = vec3(vec2(uv.x - 0.5, 0.5 - uv.y) * lighting.Target.xy / lighting.View.y, -1.0) * depth;
	vec3 ab = wrist - hand, bc = elbow - wrist;
	float t = clamp(dot(at - hand, ab) / dot(ab, ab), 0.0, 1.0), s = clamp(dot(at - wrist, bc) / dot(bc, bc), 0.0, 1.0);
	return length(at - hand - ab * t) < mix(THICK.x, THICK.y, t) || length(at - wrist - bc * s) < mix(THICK.y, THICK.z, s);
}

// The same for a pixel or its neighbours `beside` the way: at the outline depth and colour can be a pixel apart, and what is
// left out there stands as a row of bright dots round the hand.
bool Shows(vec2 uv, vec2 beside) { return IsArm(uv) || IsArm(uv + beside) || IsArm(uv - beside); }

vec4 Pass(PassInput i) {
	// All in pixels, so that a length is one.
	vec2 size = lighting.Target.xy, here = i.UV * size;
	vec2 a = OnScreen(hand) * size, b = OnScreen(wrist) * size, c = OnScreen(elbow) * size;
	float off, t = Along(here, a, b, c, off);
	vec3 place = Between3(hand, wrist, elbow, t), went = Between3(handWent, wristWent, wristWent * SLOWER, t);
	float reach = Between(THICK, t) / max(-place.z, 0.1) * lighting.View.y, most = LONGEST * size.y;
	if (place.z > -0.08 || off > reach + 0.5 * most) return vec4(0.0);
	vec2 way = (OnScreen(place) - OnScreen(place - went)) * size;
	float long_ = length(way);
	way *= min(1.0, most / max(long_, 1e-3));
	long_ = min(long_, most);
	if (long_ < 0.8) return vec4(0.0);

	vec2 beside = vec2(-way.y, way.x) / long_ * 1.25 / size;
	int taps = clamp(int(long_ / APART), 6, MOST_TAPS);
	vec3 arm = vec3(0.0), behind = vec3(0.0);
	float covered = 0.0, bare = 0.0;
	for (int k = 0; k < taps; ++k) {
		float share = (float(k) + 0.5) / float(taps) - 0.5;
		// The shutter takes its time to open and to close, so the smear has no hard ends.
		float open = 1.0 - smoothstep(0.28, 0.5, abs(share));
		vec2 uv = clamp((here + way * share) / size, vec2(0.001), vec2(0.999));
		vec3 colour = Colour(uv).rgb;
		if (Shows(uv, beside)) { arm += colour * open; covered += open; }
		else { behind += colour * open; bare += open; }
	}
	if (covered <= 0.0) return vec4(0.0);
	// What the arm uncovers beside itself stands still and is sharp. Under the arm it can only be guessed from what is next to it.
	vec3 still = Shows(i.UV, beside) ? (bare > 0.0 ? behind / bare : arm / covered) : Colour(i.UV).rgb;
	float share = covered / (covered + bare);
	return vec4(mix(still, arm / covered, share), smoothstep(0.8, 2.0, long_));
}
]]

type Glimpse = { At: number, Hand: Vector3, Wrist: Vector3 }
type Fields = {
	Pass: RenderPass,
	Seen: { Glimpse }, -- where the arm was in the car, oldest first, back to the last that is older than the shutter
}
export type Smear = typeof(setmetatable({} :: Fields, Smear))

local made: RenderPass? = nil
-- Puts the pass in the world once, whoever asks, switched off.
function Smear.Install(): RenderPass
	local pass = made
	if pass == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "RallyHandSmearShader"
		shader.Source = SOURCE
		shader.Parent = Lighting
		local fresh = Instance.new("RenderPass")
		fresh.Name = "RallyHandSmear"
		fresh.Shader = shader.Name
		fresh.Stage = Enum.PassStage.Transparent
		-- After the world's own smear and the air, before the water on the glass.
		fresh.Order = 6
		fresh.Enabled = false
		fresh.Parent = Lighting
		made, pass = fresh, fresh
	end
	return pass :: RenderPass
end

function Smear.new(): Smear
	return setmetatable({ Pass = Smear.Install(), Seen = {} } :: Fields, Smear)
end

function Smear.Off(self: Smear)
	table.clear(self.Seen)
	if self.Pass.Enabled then
		self.Pass.Enabled = false
	end
end

-- One drawn frame. `car` is where the engine draws the car, the three places are in the car, `moves` says whether the hand is
-- under way at all.
function Smear.Draw(self: Smear, car: CFrame, moves: boolean, hand: Vector3, wrist: Vector3, elbow: Vector3, dt: number)
	local camera = workspace.CurrentCamera :: Camera?
	if camera == nil or not moves then
		self:Off()
		return
	end
	if dt <= 0 then
		return
	end
	local seen = self.Seen
	local last = seen[#seen]
	local now = if last then last.At + dt else 0
	table.insert(seen, { At = now, Hand = hand, Wrist = wrist })
	while #seen > 2 and seen[2].At <= now - OPEN do
		table.remove(seen, 1)
	end
	-- The pictures are further apart than the shutter is open, or closer: the way is measured over what is there.
	local first = seen[1]
	local share = if now > first.At then OPEN / (now - first.At) else 0
	local function Went(from: Vector3, to: Vector3): Vector3
		local way = (to - from) * share
		return if way.Magnitude > MOST then Vector3.zero else way
	end
	local handWent, wristWent = Went(first.Hand, hand), Went(first.Wrist, wrist)
	local pass = self.Pass
	local shows = math.max(handWent.Magnitude, wristWent.Magnitude) > LEAST
	if pass.Enabled ~= shows then
		pass.Enabled = shows
	end
	if not shows then
		return
	end
	local toEye = camera.CFrame:Inverse() * car
	pass:SetMaterialParameter("hand", toEye:PointToWorldSpace(hand))
	pass:SetMaterialParameter("wrist", toEye:PointToWorldSpace(wrist))
	local bent = toEye:PointToWorldSpace(elbow)
	pass:SetMaterialParameter("elbowX", bent.X)
	pass:SetMaterialParameter("elbowY", bent.Y)
	pass:SetMaterialParameter("elbowZ", bent.Z)
	pass:SetMaterialParameter("handWent", toEye:VectorToWorldSpace(handWent))
	pass:SetMaterialParameter("wristWent", toEye:VectorToWorldSpace(wristWent))
end

return Smear
