--!strict
-- The car as a lens draws it from outside: its outline runs over about a pixel and a half, and while the car shakes, dips or
-- swings in the picture it is smeared by as much as it moved while the shutter was open.
--
-- The world's own smear (`RallyWeather/Shutter`) leaves out all that lies in the car's box, and the upscaler sharpens what it
-- has built up, so without this the car has the hardest edges in the picture, with a thin dark line along them. The pass
-- waits for the upscaler: drawn before it, it would take the car's history away and leave steps.

local Lighting = game:GetService("Lighting")

local Types = require(script.Parent.Parent.RallyShared.Types)

local Lens = {}
Lens.__index = Lens

-- How long the shutter is open, in seconds, as for the world seen from behind the car.
local SHUTTER = 1 / 65
-- Seconds over which the smear follows a jolt, or one picture on a bump would be blurred and the next one sharp.
local SETTLE = 0.05
-- How many times further than it moved the car is smeared. Before the chase camera it goes one or two pixels a picture, which
-- nobody sees beside a road that goes thirty.
local SHAKES = 1.7
-- An eye or a car that goes faster past the other than this, metres and radians a second, was put elsewhere.
local CUT_PACE, CUT_TURN = 14, 7

local SOURCE = [[
#pragma parameter vec3 back = 0, 0, 0
#pragma parameter vec3 swing = 0, 0, 0
#pragma parameter vec3 seat = 0, 0, 0
#pragma parameter vec3 facing = 0, 0, 0

// How far light strays at the car's outline and within it, in pixels of a picture 1080 high.
const float OUTLINE = 1.05, WITHIN = 0.62;
// The longest smear in such pixels.
const float LONGEST = 7.0;
// The car's box from its origin on the ground, with its aerial, its mirrors and the foot of its tyres.
const vec3 LOW = vec3(-1.02, 0.03, -2.2), HIGH = vec3(1.02, 2.0, 2.22);
const int TAPS = 13, ROUND = 8;

vec3 Turned(vec3 v, vec3 q) {
	float w = sqrt(max(1.0 - dot(q, q), 0.0));
	vec3 twice = 2.0 * cross(q, v);
	return v + w * twice + cross(q, twice);
}

// Where a pixel looks, in the camera's own directions, one metre deep.
vec3 Ray(vec2 uv) {
	return vec3(vec2(uv.x - 0.5, 0.5 - uv.y) * lighting.Target.xy / lighting.View.y, -1.0);
}

// 1 where the picture shows the car. The depth is that of the smaller picture, and read between two of its pixels it would
// be that of a thing which stands nowhere.
float OfCar(vec2 uv, out vec3 place) {
	vec2 size = vec2(textureSize(passDepth, 0));
	place = Ray(uv) * max(Depth((floor(uv * size) + 0.5) / size), 0.05);
	vec3 at = seat + Turned(place, facing);
	return all(greaterThan(at, LOW)) && all(lessThan(at, HIGH)) ? 1.0 : 0.0;
}

vec4 Pass(PassInput i) {
	// Most pixels look past the car.
	vec3 ray = Ray(i.UV), along = Turned(ray, facing);
	vec3 one = (LOW - 0.06 - seat) / along, two = (HIGH + 0.06 - seat) / along;
	vec3 near = min(one, two), far = max(one, two);
	float enters = max(max(near.x, near.y), max(near.z, 0.1)), leaves = min(min(far.x, far.y), far.z);
	if (enters >= leaves) return vec4(0.0);

	float pixel = lighting.Target.y / 1080.0;
	vec3 place, other;
	float own = OfCar(i.UV, place);
	// Beside the outline what moves is the car, half way through its box.
	if (own < 0.5) place = ray * 0.5 * (enters + leaves);
	vec3 was = back + Turned(place, swing);
	vec2 went = (place.xy / -place.z - was.xy / max(-was.z, 0.25)) * vec2(1.0, -1.0) * lighting.View.y;
	went *= min(1.0, LONGEST * pixel / max(length(went), 1e-3));

	float car = own, all_ = 1.0;
	for (int k = 0; k < ROUND; ++k) {
		float turn = (float(k) + 0.5) * 6.2832 / float(ROUND);
		vec2 off = vec2(cos(turn), sin(turn)) * 2.1 * pixel + went * ((k & 1) == 0 ? 0.4 : -0.4);
		car += OfCar(i.UV + off * lighting.Target.zw, other);
		all_ += 1.0;
	}
	car /= all_;
	if (car <= 0.0) return vec4(0.0);

	// 1 on the outline, 0 away from it.
	float outline = min(4.0 * car * (1.0 - car), 1.0);
	float soft = mix(WITHIN, OUTLINE, outline) * pixel;
	vec3 sum = vec3(0.0);
	float whole = 0.0;
	for (int k = 0; k < TAPS; ++k) {
		// Even over a round spot, and in another order along the way.
		float out_ = sqrt((float(k) + 0.5) / float(TAPS)), turn = float(k) * 2.39996;
		float share = (float((k * 5) % TAPS) + 0.5) / float(TAPS) - 0.5;
		vec2 off = vec2(cos(turn), sin(turn)) * out_ * 1.7 * soft + went * share;
		float light = exp(-1.4 * out_ * out_) * (1.0 - smoothstep(0.28, 0.5, abs(share)) * min(length(went), 1.0));
		sum += Colour(i.UV + off * lighting.Target.zw).rgb * light;
		whole += light;
	}
	return vec4(sum / whole, smoothstep(0.0, 0.3, car));
}
]]

-- Where the car stood before the eye at a moment.
type Glimpse = { At: number, Stood: CFrame }
type Fields = {
	Pass: RenderPass,
	Seen: { Glimpse }, -- oldest first, back to the last that is older than the shutter
	Went: Vector3,
	Swung: Vector3,
	Resets: number,
}
export type Lens = typeof(setmetatable({} :: Fields, Lens))

local made: RenderPass? = nil
-- Puts the pass in the world once, whoever asks, switched off.
function Lens.Install(): RenderPass
	local pass = made
	if pass == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = "RallyCarLensShader"
		shader.Source = SOURCE
		shader.Parent = Lighting
		local fresh = Instance.new("RenderPass")
		fresh.Name = "RallyCarLens"
		fresh.Shader = shader.Name
		fresh.Stage = Enum.PassStage.Transparent
		fresh.Order = 9
		fresh.Enabled = false
		-- An engine from before this property draws it before the upscaler, which is softer still.
		pcall(function()
			(fresh :: any).ScreenFixed = true
		end)
		fresh.Parent = Lighting
		made, pass = fresh, fresh
	end
	return pass :: RenderPass
end

function Lens.new(): Lens
	return setmetatable({ Pass = Lens.Install(), Seen = {}, Went = Vector3.zero, Swung = Vector3.zero, Resets = -1 } :: Fields, Lens)
end

-- A turn as the three numbers a shader needs: the vector part of its quaternion, the real part never negative.
local function Turn(frame: CFrame): Vector3
	local axis, angle = frame:ToAxisAngle()
	local half = math.sin(angle / 2)
	return axis * (if math.cos(angle / 2) < 0 then -half else half)
end

local function Enable(pass: RenderPass, wanted: boolean)
	if pass.Enabled ~= wanted then
		pass.Enabled = wanted
	end
end

-- One drawn frame, after the camera. `car` is where the engine draws the car. From the seat and the bonnet the car is what the
-- eye sits in, and it stays sharp.
function Lens.Draw(self: Lens, state: Types.CarState, car: CFrame, dt: number)
	local camera, seen = workspace.CurrentCamera :: Camera?, self.Seen
	if camera == nil or state.View ~= "Chase" then
		table.clear(seen)
		Enable(self.Pass, false)
		return
	end
	local eye = camera.CFrame
	local stands = eye:ToObjectSpace(car)
	local pass = self.Pass
	if dt > 0 then
		local last = seen[#seen]
		if last ~= nil then
			local step = last.Stood:ToObjectSpace(stands)
			local _, turned = step:ToAxisAngle()
			if state.Resets ~= self.Resets or step.Position.Magnitude > CUT_PACE * dt + 0.05 or math.abs(turned) > CUT_TURN * dt + 0.02 then
				table.clear(seen)
				last = nil
			end
		end
		self.Resets = state.Resets
		local now = if last ~= nil then last.At + dt else 0
		table.insert(seen, { At = now, Stood = stands })
		local opened = now - SHUTTER
		while #seen > 2 and seen[2].At <= opened do
			table.remove(seen, 1)
		end
		local stood = seen[1].Stood
		if #seen > 1 and seen[1].At < opened then
			stood = stood:Lerp(seen[2].Stood, (opened - seen[1].At) / (seen[2].At - seen[1].At))
		end
		-- From a place before the eye now to where the same place of the car was before it then.
		local back = stood * stands:Inverse()
		local follow = if last ~= nil then 1 - math.exp(-dt / SETTLE) else 1
		self.Went = self.Went:Lerp(back.Position, follow)
		self.Swung = self.Swung:Lerp(Turn(back), follow)
	end
	Enable(pass, true)
	local seat = stands:Inverse()
	pass:SetMaterialParameter("back", self.Went * SHAKES)
	pass:SetMaterialParameter("swing", self.Swung * SHAKES)
	pass:SetMaterialParameter("seat", seat.Position)
	pass:SetMaterialParameter("facing", Turn(seat))
end

return Lens
