--!strict
-- A camera on a mast, its own green pass, and its picture on a part.

local ball = Instance.new("Part")
ball.Shape = Enum.PartType.Ball
ball.Anchored = true
ball.Position = Vector3.new(0, 2, -10)
ball.Parent = workspace

local camera = Instance.new("RenderCamera")
camera.CFrame = CFrame.lookAt(Vector3.new(8, 8, 0), ball.Position)
camera.ImageWidth = 256
camera.ImageHeight = 256
camera.AutoRender = false
camera.Parent = workspace

local look = Instance.new("ShaderScript")
look.Name = "NightVision"
look.Source = [[
vec4 Pass(PassInput i) {
	float light = dot(Colour(i.UV).rgb, vec3(0.3, 0.6, 0.1));
	return vec4(vec3(0.1, 1.0, 0.2) * light, 1.0);
}
]]
look.Parent = camera

local pass = Instance.new("RenderPass")
pass.Shader = "NightVision"
pass.Stage = Enum.PassStage.Transparent
pass.Parent = camera

local screen = Instance.new("Part")
screen.Anchored = true
screen.Size = Vector3.new(6, 6, 0.2)
screen.Position = Vector3.new(-6, 3, -10)
screen.Parent = workspace

local decal = Instance.new("Decal")
decal.Face = Enum.NormalId.Back
decal.Texture = camera.ContentId
decal.Parent = screen

camera:Render()
print(`picture {camera.ContentId}, pass {pass.Shader} at {pass.Stage.Name}`)
