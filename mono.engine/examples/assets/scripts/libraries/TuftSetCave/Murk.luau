--!strict
-- Air and water one can see: a set's own light in the space between the eye and things.
--
-- Two passes over the finished scene. They come after the engine's own sky, which would otherwise paint over the
-- haze wherever no thing stands. The first walks from the eye to
-- what each pixel shows and gathers light on the way, at half the size. The second lays that over the
-- picture. Both know where the camera is, in the set's own space, because `Step` tells them: the engine
-- does not tell a pass.
--
-- The cave and the sea under the arch both use it, each with a shader of its own.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local Murk = {}

-- What every murk shader starts with. `eye.w` is the shot's clock; `mood` and `more` are the shader's own.
local HEAD = [[
#pragma parameter vec4 eye = 0, 0, 0, 0
#pragma parameter vec4 turn = 0, 0, 0, 1
#pragma parameter vec4 mood = 0, 0, 0, 0
#pragma parameter vec4 more = 0, 0, 0, 0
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
// 0 to 1, smooth, about one hill a metre.
float Noise(vec3 p) {
	vec3 cell = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(
		mix(mix(Hash(cell), Hash(cell + vec3(1, 0, 0)), f.x), mix(Hash(cell + vec3(0, 1, 0)), Hash(cell + vec3(1, 1, 0)), f.x), f.y),
		mix(mix(Hash(cell + vec3(0, 0, 1)), Hash(cell + vec3(1, 0, 1)), f.x), mix(Hash(cell + vec3(0, 1, 1)), Hash(cell + vec3(1, 1, 1)), f.x), f.y),
		f.z
	);
}
// Where a walk starts, another place for each pixel of a square of four by four, which `Gathered` evens out.
float Start(vec2 uv) {
	ivec2 cell = ivec2(uv * lighting.Output.xy) & 3;
	return (float((cell.x * 5 + cell.y * 7 + cell.x * cell.y * 3) & 15) + 0.5) / 16.0;
}
// The place kept inside the picture, by half a texel of the first pass. Past the right and the lower edge lies a part of
// the image that nothing was drawn in.
vec2 Inside(vec2 uv, vec2 texel) { return clamp(uv, texel, 1.0 - texel); }
// What the first pass gathered here, from the pixels that show things about as far away.
vec4 Gathered(PassInput i) {
	vec4 sum = vec4(0.0);
	float whole = 0.0;
	for (int y = -1; y <= 1; y += 2) for (int x = -1; x <= 1; x += 2) {
		vec2 uv = Inside(i.UV + i.Texel * 2.0 * vec2(x, y), i.Texel);
		float share = 1.0 / (0.02 + abs(Depth(uv) - i.Depth) / max(i.Depth, 0.1));
		sum += Previous(uv) * share;
		whole += share;
	}
	return sum / whole;
}
]]

export type Air = {
	-- Shows it for an eye at `frame`, in the set's space, at a moment of the shot.
	Step: (frame: CFrame, seconds: number, mood: Rect, more: Rect) -> (),
	-- Takes it away, when another place of the same set is on the screen.
	Hide: () -> (),
}

-- Every murk there is. A shader is made ready in the first frame that draws it, which would be the frame of a cut, so
-- each is drawn for a moment as the film begins, one after the other. With `mood` at zero it changes nothing.
local WARM_TICKS = 4
local warming: { { Show: (shown: boolean) -> (), Used: () -> boolean } } = {}
local connection: RBXScriptConnection? = nil

local function warm()
	if connection ~= nil then
		return
	end
	local ticks = 0
	connection = RunService.Heartbeat:Connect(function()
		local index = ticks // WARM_TICKS + 1
		if ticks % WARM_TICKS == 0 then
			local last, now = warming[index - 1], warming[index]
			if last ~= nil and not last.Used() then
				last.Show(false)
			end
			if now ~= nil and not now.Used() then
				now.Show(true)
			elseif now == nil and connection ~= nil then
				connection:Disconnect()
			end
		end
		ticks += 1
	end)
end

-- `set` is the set's name in the film: the air goes away when another set is on the screen. `name` is the air's own.
-- `march` answers the light gathered and how much of the picture is left, `over` the finished pixel, or nothing at
-- all while `mood.x` is zero.
function Murk.new(set: string, name: string, march: string, over: string): Air
	local passes: { RenderPass } = {}
	for index, body in { march, over } do
		local shader = Instance.new("ShaderScript")
		shader.Name = `Tuft{name}Murk{index}`
		shader.Source = HEAD .. body
		shader.Parent = Lighting
		local pass = Instance.new("RenderPass")
		pass.Name = `Tuft{name}MurkPass{index}`
		pass.Shader = shader.Name
		pass.Stage = Enum.PassStage.Transparent
		pass.Composite = index == 2
		pass.Scale = if index == 1 then 0.5 else 1
		pass.Order = 10 + index
		pass.Enabled = false
		pass.Parent = Lighting
		passes[index] = pass
	end
	local used = false
	local function show(shown: boolean)
		for _, pass in passes do
			pass.Enabled = shown
		end
	end
	table.insert(warming, { Show = show, Used = function() return used end })
	warm()
	local function hide()
		if used then
			used = false
			show(false)
		end
	end
	local eye = assert(workspace:FindFirstChild("TuftEye"), "the film has no eye")
	eye:GetAttributeChangedSignal("Set"):Connect(function()
		if eye:GetAttribute("Set") ~= set then
			hide()
		end
	end)
	return {
		Hide = hide,
		Step = function(frame, seconds, mood, more)
			local axis, angle = frame:ToAxisAngle()
			local half = math.sin(angle / 2)
			local place = frame.Position
			for _, pass in passes do
				pass:SetMaterialParameter("eye", Rect.new(place.X, place.Y, place.Z, seconds))
				pass:SetMaterialParameter("turn", Rect.new(axis.X * half, axis.Y * half, axis.Z * half, math.cos(angle / 2)))
				pass:SetMaterialParameter("mood", mood)
				pass:SetMaterialParameter("more", more)
			end
			if not used then
				used = true
				show(true)
			end
		end,
	}
end

return Murk
