--!strict
-- Runes that wake in a wave. The runes the rooms are built with wear one look, all lit alike; on this screen some of
-- them get a look of their own, where light runs out from a place as a front and leaves them awake behind it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Wake = {}
Wake.__index = Wake

export type Wake = typeof(setmetatable({} :: { _material: Material, _front: number, _awake: number, _crest: number, _asleep: number, Count: number }, Wake))

local SHADER = "IceThroneRuneWake"
local SOURCE = [[
#include "IceThroneCommon"
#pragma parameter vec4 origin = 0, 0, 0, 1  // where the wave starts, and the units of a metre
#pragma parameter vec4 wave = 0, 1, 0, 0.3  // how far it is, how lit it leaves things, its crest, how lit they sleep

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition / origin.w;
	float swell = 0.5 + 0.5 * sin(i.Time * 6.2831853 * 0.18 - dot(p, vec3(0.31, 0.22, 0.47)));
	float veil = LookNoise(p * 2.2 + vec3(0.0, i.Time * 0.12, 0.0));
	float facing = abs(dot(i.Normal, i.View));
	// Each sign takes the light a little sooner or later than its neighbour.
	float behind = wave.x - distance(p, origin.xyz) - 0.55 * LookNoise(p * 3.1);
	float reached = smoothstep(0.0, 0.5, behind);
	float crest = reached * exp(-1.1 * max(behind, 0.0)) * wave.z;
	float power = mix(wave.w, wave.y, reached) * (0.72 + 0.28 * swell * (0.55 + 0.9 * veil)) + crest * (0.7 + 0.6 * veil);
	float top = max(o.Emissive.r, max(o.Emissive.g, o.Emissive.b));
	float white = clamp(0.14 * facing * facing + 0.45 * crest, 0.0, 0.75);
	o.Emissive = mix(o.Emissive, vec3(top), white) * power * (0.55 + 0.45 * facing);
	o.Albedo *= 0.25;
	o.Roughness = 0.25;
}
]]

-- A wave out of `origin`, a place in the world. `asleep` is how lit the runes are before it, against 1 where it has been.
function Wake.new(name: string, origin: Vector3, scale: number, asleep: number): Wake
	if ReplicatedStorage:FindFirstChild(SHADER) == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = SHADER
		shader.Source = SOURCE
		shader.Parent = ReplicatedStorage
	end
	local material = Instance.new("Material")
	material.Name = name
	material.Shader = SHADER
	material.Parent = ReplicatedStorage
	local place = origin / scale
	material:SetMaterialParameter("origin", Rect.new(place.X, place.Y, place.Z, scale))
	local self = setmetatable({ _material = material, _front = -1, _awake = -1, _crest = -1, _asleep = -1, Count = 0 }, Wake)
	self:Set(0, 1, 0, asleep)
	return self
end

-- Gives this look to every rune under `root`, now or when it arrives. A client may not dress a part of the server's
-- anew, but it may stop seeing it: each gets a stand-in on this screen, in the same place.
function Wake.Wear(self: Wake, root: Instance, parent: Instance)
	local function dress(found: Instance)
		if found:IsA("MeshPart") and found.Name == "Rune" then
			local rune = found :: MeshPart
			local copy = Instance.new("MeshPart")
			copy.Name = "WakingRune"
			copy.MeshId = rune.MeshId
			copy.Size = rune.Size
			copy.CFrame = rune.CFrame
			copy.Color = rune.Color
			copy.EmissiveStrength = rune.EmissiveStrength
			copy.EmissiveTint = rune.EmissiveTint
			copy.MaterialInstance = self._material
			copy.Anchored, copy.CanCollide, copy.CanQuery, copy.CanTouch, copy.CastShadow = true, false, false, false, false
			copy.Parent = parent
			rune:SetLocalTransparency(1)
			self.Count += 1
		end
	end
	for _, found in root:GetDescendants() do
		dress(found)
	end
	root.DescendantAdded:Connect(dress)
end

-- The front is `front` metres out, runes behind it shine `awake`, those before it `asleep`, and its crest that much more.
function Wake.Set(self: Wake, front: number, awake: number, crest: number, asleep: number)
	local off = math.max(math.abs(front - self._front), math.abs(awake - self._awake), math.abs(crest - self._crest), math.abs(asleep - self._asleep))
	if off < 0.004 then
		return
	end
	self._front, self._awake, self._crest, self._asleep = front, awake, crest, asleep
	self._material:SetMaterialParameter("wave", Rect.new(front, awake, crest, asleep))
end

return Wake
