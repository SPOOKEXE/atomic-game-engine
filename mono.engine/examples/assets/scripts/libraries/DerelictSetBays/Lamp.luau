--!strict
-- A light of the set: an unseen part with one lamp in it, which it answers. A spot shines along the
-- -Z of `at`.
export type Options = { Angle: number?, Shadows: boolean? }

return function(parent: Instance, at: CFrame, kind: "PointLight" | "SpotLight", colour: Color3, brightness: number, range: number, options: Options?): BasePart
	local part = Instance.new("Part")
	part.Name = "Light"
	part.Size = Vector3.one * 0.05
	part.CFrame = at
	part.Transparency = 1
	part.Anchored = true
	part.CanCollide = false
	part.CastShadow = false
	local light = Instance.new(kind) :: any
	light.Color = colour
	light.Brightness = brightness
	light.Range = range
	light.Shadows = options ~= nil and options.Shadows == true
	if kind == "SpotLight" then
		light.Face = Enum.NormalId.Front
		light.Angle = (options and options.Angle) or 60
	end
	light.Parent = part
	part.Parent = parent
	return part
end
