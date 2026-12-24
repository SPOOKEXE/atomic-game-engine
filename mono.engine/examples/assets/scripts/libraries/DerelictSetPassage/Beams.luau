--!strict
-- Sunlight in dusty air, as one pass over the lit picture.
--
-- A point in the air is lit where the way from it to the sun goes through a window. Thrown
-- along that way onto the wall, a line of sight stays a straight line, so what each pane
-- lights of it is one stretch that is found exactly: no steps through the air, no noise.
-- The astronaut keeps the sun off the air behind, as a few balls do.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local Plan = require(script.Parent.Plan)

local SOURCE = [==[
// The engine takes 64 bytes of parameters and these fill them.
#pragma parameter vec4 turn = 0, 0, 0, 1 // the camera's rotation in the set
#pragma parameter vec3 eye = 0, 0, 0
#pragma parameter float dust = 0.15
#pragma parameter vec4 ball0 = 0, 0, 0, 0 // what stands in the light: middle and radius
#pragma parameter vec4 ball1 = 0, 0, 0, 0

const vec3 SUN = vec3(@SUN);
const float WALL = @WALL, DEEP = @DEEP, BAY = @BAY;
const vec2 MIDDLE = vec2(@MIDDLE), SIDES = vec2(@SIDES); // height, and along the wall
const int PANES = @PANES, WINDOWS = @WINDOWS, SKINS = 5;
const vec3 END = vec3(@END); // the light at the far end, in front of the bright room

vec3 Spun(vec4 by, vec3 v) { return v + 2.0 * cross(by.xyz, cross(by.xyz, v) + by.w * v); }

float Hash(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.x + p.y) * p.z);
}
float Cloud(vec3 p) {
	vec3 cell = floor(p), f = p - cell;
	f = f * f * (3.0 - 2.0 * f);
	vec2 o = vec2(0.0, 1.0);
	vec4 low = vec4(Hash(cell), Hash(cell + o.yxx), Hash(cell + o.xyx), Hash(cell + o.yyx));
	vec4 high = vec4(Hash(cell + o.xxy), Hash(cell + o.yxy), Hash(cell + o.xyy), Hash(cell + o.yyy));
	vec4 mid = mix(low, high, f.z);
	return mix(mix(mid.x, mid.y, f.x), mix(mid.z, mid.w, f.x), f.y);
}

// Where a line of sight is between two walls that a value `from + speed * t` crosses.
vec2 Between(float from, float speed, float low, float high) {
	float over = 1.0 / (abs(speed) < 1e-5 ? 1e-5 : speed);
	vec2 at = (vec2(low, high) - from) * over;
	return vec2(min(at.x, at.y), max(at.x, at.y));
}

// The stretch of a line of sight in the shade of a ball.
vec2 Shade(vec4 ball, vec3 way) {
	vec3 from = eye - ball.xyz;
	vec3 a = way - SUN * dot(way, SUN), b = from - SUN * dot(from, SUN);
	float aa = dot(a, a), ab = dot(a, b), c = dot(b, b) - ball.w * ball.w;
	float inside = ab * ab - aa * c;
	if (inside <= 0.0 || aa < 1e-6) return vec2(1e6);
	float root = sqrt(inside);
	vec2 at = (vec2(-root, root) - ab) / aa;
	// Only what is further from the sun than the ball.
	float speed = dot(way, SUN), start = dot(from, SUN);
	float cross0 = -start / (abs(speed) < 1e-5 ? 1e-5 : speed);
	return speed > 0.0 ? vec2(at.x, min(at.y, cross0)) : vec2(max(at.x, cross0), at.y);
}

float Overlap(vec2 a, vec2 b) { return max(min(a.y, b.y) - max(a.x, b.x), 0.0); }

// What stands outside, 4 m off and out of focus: a girder of the station with its lattice,
// dark against sunlit haze. 1 is open, 0 is girder.
float Outside(vec3 way) {
	vec2 at = eye.yz + way.yz / way.x * (WALL + 4.0 - eye.x);
	float up = (at.x - 1.72) / 0.72; // 0 at the lower boom and 1 at the upper
	float zigzag = abs(fract(at.y / 1.5) * 2.0 - 1.0);
	float away = min(abs(at.x - 1.72), abs(at.x - 2.44)) - 0.045;
	if (up > 0.0 && up < 1.0) away = min(away, min(abs(up - zigzag) * 0.52 - 0.02, abs(fract(at.y / 1.5) - 0.5) * 1.5 - 0.03));
	return smoothstep(-0.015, 0.05, away);
}

// The old glass at the outer end of a slot, and the glare about it.
vec3 Glass(vec3 way, float metres, float depth) {
	if (way.x <= 0.0) return vec3(0.0);
	float t = (WALL + DEEP - eye.x) / way.x;
	// The wall round a slot is nearer than the glass by the depth of the slot.
	if (t - (DEEP + 0.12) / way.x > depth) return vec3(0.0);
	vec3 at = eye + way * t;
	if (at.z < MIDDLE.y - BAY * (float(WINDOWS) - 0.5)) return vec3(0.0); // the far room has none
	float along = mod(at.z - MIDDLE.y + 0.5 * BAY, BAY) - 0.5 * BAY;
	// How far in from the seal, whose corners are round.
	const float ROUND = 0.055;
	vec2 past = abs(vec2(at.y - MIDDLE.x, along)) - SIDES;
	vec2 bend = past + ROUND;
	float rim = ROUND - length(max(bend, vec2(0.0))) - min(max(bend.x, bend.y), 0.0);
	vec3 warm = vec3(1.0, 0.96, 0.88);
	if (rim < 0.0 || t > depth * 1.01) return warm * 0.13 * exp(-length(max(past, vec2(0.0))) * 13.0);
	// Dirt gathers along the seal, and a cloth has left arcs in the rest.
	float dirt = 0.12 * Cloud(at * 9.0) + 0.1 * Cloud(at * 31.0 + 4.0) + 0.3 * exp(-rim * 38.0);
	dirt += 0.1 * smoothstep(0.62, 0.9, Cloud(vec3(length(at.yz - vec2(MIDDLE.x - 0.5, floor(at.z))) * 70.0, along * 2.0, 1.0)));
	float ahead = max(dot(way / metres, SUN), 0.0);
	// Haze outside is brightest towards the sun; what the dirt throws lies over the girder too.
	float haze = 0.75 + 0.5 * smoothstep(-0.25, 0.3, way.y / way.x) + 1.6 * pow(ahead, 6.0);
	// The seal stands before the glass by its thickness and shades its edge. Without that the
	// bright pane ends at the outline of the frame in one step, and shows each pixel of it.
	return warm * mix(0.13, haze * mix(0.16, 1.0, Outside(way)) + dirt, smoothstep(0.0, 0.03, rim));
}

// What the dust throws on from the light at the far end, over the first `end` of a line of
// sight. It falls with the square of the way from the light, and that adds up to a difference
// of two angles. The haze hangs in the last bay and beyond, so all before it stays clear.
vec3 FarLight(vec3 way, float metres, float end) {
	float begin = way.z < 0.0 ? max((END.z + 2.6 - eye.z) / way.z, 0.0) : 1e6;
	if (begin >= end) return vec3(0.0);
	vec3 to = END - eye;
	float nearest = dot(to, way) / metres;
	// The light is as wide as a doorway and not a point.
	float beside = sqrt(max(dot(to, to) - nearest * nearest, 0.0) + 0.2);
	float sum = (atan((end * metres - nearest) / beside) - atan((begin * metres - nearest) / beside)) / beside;
	return vec3(0.74, 0.88, 1.0) * sum * 0.02;
}

vec4 Pass(PassInput i) {
	vec3 seen = vec3((i.UV - 0.5) * lighting.Target.xy * vec2(1.0, -1.0) / lighting.View.y, -1.0);
	vec3 way = Spun(turn, seen);
	float metres = length(way);
	float end = min(i.Depth, 60.0);
	if (way.x > 0.0) end = min(end, (WALL - eye.x) / way.x);

	// Height and place along the wall where the sun's way from a point meets the wall.
	vec2 rise = SUN.yz / SUN.x;
	vec2 from = eye.yz + rise * (WALL - eye.x), speed = way.yz - rise * way.x;
	// The middle of what gets through the glass, seen on the wall, and half its size.
	vec2 middle = MIDDLE - rise * DEEP * 0.5, half_ = SIDES - 0.02;
	vec2 dark0 = ball0.w > 0.0 ? Shade(ball0, way) : vec2(1e6), dark1 = ball1.w > 0.0 ? Shade(ball1, way) : vec2(1e6);

	// One window lights the air: the second one ahead of the camera, past the next doorway. That
	// shaft is seen from its side against the dark. The nearer ones cross close to the lens, where
	// a beam has no edge in the picture and is only a grey veil, and behind the shaft a third and
	// a fourth would fill the dark beside it.
	bool first = eye.z > 1.0;
	middle.y -= BAY * (first ? 1.0 : 2.0);
	// The blind over a third of the window that shot 6 sees.
	if (first) { middle.y += SIDES.y / float(PANES); half_.y -= SIDES.y / float(PANES); }
	float light = 0.0;
	// The sun is no point and the glass is dirty, so a shaft has no edge: it is drawn as shafts
	// inside one another, from the core to the last of its light.
	for (int skin = 0; skin < SKINS; ++skin) {
		float grown = mix(-0.13, 0.11, float(skin) / float(SKINS - 1));
		vec2 tall = Between(from.x, speed.x, middle.x - half_.x - grown, middle.x + half_.x + grown);
		vec2 lit = Between(from.y, speed.y, middle.y - half_.y - grown * 1.6, middle.y + half_.y + grown * 1.6);
		lit = vec2(max(max(lit.x, tall.x), 0.0), min(min(lit.y, tall.y), end));
		float length_ = lit.y - lit.x;
		if (length_ <= 0.0) continue;
		length_ -= max(Overlap(lit, dark0), Overlap(lit, dark1));
		vec3 at = eye + way * mix(lit.x, lit.y, 0.5);
		// Dust hangs in slow clouds with holes between them, and dirt on the glass draws a few
		// faint lines through the whole shaft.
		vec2 pierced = from + speed * 0.5 * (lit.x + lit.y);
		float cloud = 0.6 * Cloud(at * vec3(2.6, 4.2, 4.2) + 7.0) + 0.4 * Cloud(at * vec3(7.0, 10.0, 10.0));
		cloud = (0.3 + 2.4 * cloud * cloud) * (0.75 + 0.5 * Cloud(vec3(pierced * 11.0, 3.0)));
		// Further from the window more has been lost to the dust on the way.
		float across = clamp((WALL - at.x) / (2.0 * WALL), 0.0, 1.0);
		// Never a veil on the lens, should a camera come to the shaft.
		float clear = smoothstep(1.0, 2.5, 0.5 * (lit.x + lit.y) * metres);
		light += max(length_, 0.0) * cloud * 1.5 * exp(-1.7 * across) * clear / float(SKINS);
	}
	// Dust throws light on along its way more than back.
	float ahead = dot(way / metres, SUN);
	float phase = 0.75 + 0.6 * max(ahead, 0.0) * max(ahead, 0.0);
	vec3 air = vec3(1.0, 0.95, 0.86) * light * metres * phase * dust;
	air += FarLight(way, metres, end);
	return vec4(Colour(i.UV).rgb + air + Glass(way, metres, i.Depth), 1.0);
}
]==]

local Beams = {}

local pass: RenderPass? = nil
local home = CFrame.identity

local function numbers(...: number): string
	local texts = {}
	for _, value in { ... } do
		table.insert(texts, string.format("%.5f", value))
	end
	return table.concat(texts, ", ")
end

local function quaternion(frame: CFrame): Rect
	local axis, angle = frame:ToAxisAngle()
	local s = math.sin(angle / 2)
	return Rect.new(axis.X * s, axis.Y * s, axis.Z * s, math.cos(angle / 2))
end

-- Stands the pass up for a set at `origin`. It follows the film's camera and is off
-- wherever that is not in the passage.
function Beams.Build(parent: Instance, origin: CFrame)
	home = origin
	local values = {
		SUN = numbers(Plan.Sun.X, Plan.Sun.Y, Plan.Sun.Z),
		WALL = numbers(Plan.Half),
		DEEP = numbers(Plan.WindowDeep),
		BAY = numbers(Plan.Bay),
		MIDDLE = numbers(Plan.WindowY, Plan.Middle(0)),
		SIDES = numbers(Plan.WindowHigh / 2, Plan.WindowWide / 2),
		PANES = tostring(Plan.Panes),
		WINDOWS = tostring(Plan.Doors),
		END = numbers(0, 1.25, -Plan.Bay * (Plan.Doors - 1) - 0.6),
	}
	local shader = Instance.new("ShaderScript")
	shader.Name = "DerelictBeams"
	shader.Source = string.gsub(SOURCE, "@(%u+)", values)
	shader.Parent = parent
	local drawn = Instance.new("RenderPass")
	drawn.Name = "DerelictBeams"
	drawn.Shader = shader.Name
	drawn.Stage = Enum.PassStage.Transparent
	drawn.Order = 10
	drawn.Enabled = false
	drawn.Parent = Lighting
	pass = drawn

	-- The film writes its view in a Heartbeat of its own. A changed signal is heard a tick later,
	-- which at a cut shows the panes and the shaft of the shot before for one tick, so the view is
	-- read each tick. Handlers run in the order they were connected, and the film connects its own
	-- in the tick it ends `Warm`: this one steps behind it then.
	local film = ReplicatedStorage:FindFirstChild("DerelictFilm")
	if film ~= nil then
		local last: CFrame? = nil
		local function follow()
			local view = film:GetAttribute("View")
			if typeof(view) == "CFrame" and view ~= last then
				last = view
				Beams.See(view)
			end
		end
		local beat = RunService.Heartbeat:Connect(follow)
		film:GetAttributeChangedSignal("Warm"):Connect(function()
			beat:Disconnect()
			beat = RunService.Heartbeat:Connect(follow)
		end)
	end
end

-- Tells the pass where the camera is in the world.
function Beams.See(view: CFrame)
	local drawn = pass
	if drawn == nil then
		return
	end
	local seen = home:ToObjectSpace(view)
	local at = seen.Position
	local inside = math.abs(at.X) < 4 and math.abs(at.Y) < 6 and at.Z < 10 and at.Z > -40
	drawn.Enabled = inside
	if inside then
		drawn:SetMaterialParameter("turn", quaternion(seen))
		drawn:SetMaterialParameter("eye", at)
	end
end

-- Puts two balls in the light, in set space, for the shade of the astronaut in the air.
function Beams.Block(first: Vector3, firstRadius: number, second: Vector3, secondRadius: number)
	if pass ~= nil then
		pass:SetMaterialParameter("ball0", Rect.new(first.X, first.Y, first.Z, firstRadius))
		pass:SetMaterialParameter("ball1", Rect.new(second.X, second.Y, second.Z, secondRadius))
	end
end

return Beams
