--!strict
-- A room whose light comes from outside the picture or from a second bounce, where a pass that
-- only sees the screen has nothing to read:
-- - the mirror on the back wall shows a blue ball that stands behind the camera
-- - the stripe of shadow on the red wall is cast by a post behind the camera, in
--   the beam of a lamp behind that
-- - the white blocks and floor take the red and green of the walls beside them
--
-- Nothing moves, so the reference path tracer can gather it over many frames until it settles.
-- `MirrorRoom.pipeline` is that frame. It draws one world and shows no panel:
--
--     client --script Lighting.luau --flag demo.attributes=Scene=MirrorRoom
--         --render-pipeline MirrorRoom.pipeline
local Lighting = game:GetService("Lighting")

local LightingStage = require(script.Parent.Parent.LightingStage)

local v = Vector3.new
local WHITE = Color3.fromRGB(225, 225, 225)

local function build(stage: LightingStage.Stage)
	Lighting.Ambient = Color3.new(0, 0, 0)
	Lighting.OutdoorAmbient = Color3.new(0, 0, 0)
	Lighting.Brightness = 0
	Lighting.RaytraceProfile = Enum.RaytraceProfile.PathTraced

	-- Dusk outside, the only light besides the panel and the lamp.
	local sky = Instance.new("SkyboxCompute")
	sky.Name = "DuskSky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(10, 14, 30)
	sky.HorizonColor = Color3.fromRGB(40, 34, 44)
	sky.SunSize = 0
	stage:Light(sky)

	-- The room: 12 wide, 8 high and 12 deep, open towards the camera.
	stage:Part("Floor", v(60, 1, 60), CFrame.new(0, -0.5, 10), WHITE)
	stage:Part("Ceiling", v(14, 1, 13), CFrame.new(0, 8.5, -0.5), WHITE)
	stage:Part("BackWall", v(14, 8, 1), CFrame.new(0, 4, -6.5), WHITE)
	stage:Part("RedWall", v(1, 8, 12), CFrame.new(-6.5, 4, 0), Color3.fromRGB(200, 26, 20))
	stage:Part("GreenWall", v(1, 8, 12), CFrame.new(6.5, 4, 0), Color3.fromRGB(36, 160, 44))

	stage:Part("TallBlock", v(2.6, 5, 2.6), CFrame.new(-3.4, 2.5, -2.6) * CFrame.Angles(0, math.rad(18), 0), WHITE)
	stage:Part("LowBlock", v(2.4, 2.4, 2.4), CFrame.new(3.6, 1.2, 0.6) * CFrame.Angles(0, math.rad(-20), 0), WHITE)

	-- An area light: any part that glows is one.
	local panel = stage:Part("CeilingPanel", v(3.4, 0.1, 3.4), CFrame.new(0, 7.94, -0.5), WHITE)
	panel.EmissiveTint = Color3.fromRGB(255, 226, 190)
	stage:Lamp(panel, "EmissiveStrength", 5)

	-- Polished metal.
	local mirror = Instance.new("MeshPart")
	mirror.Name = "Mirror"
	mirror.MeshId = "engine.Cube"
	mirror.Size = v(4.6, 4.2, 0.2)
	mirror.Position = v(2, 4.3, -5.9)
	mirror.Color = Color3.fromRGB(245, 245, 245)
	mirror.Anchored = true
	mirror.MaterialInstance = stage:Finish("Mirror", 0, 255)
	mirror.Parent = stage.World

	-- Behind the camera, out of every frame: the ball the mirror shows, the lamp, and
	-- the post in its beam.
	local ball = stage:Part("HiddenBall", v(5, 5, 5), CFrame.new(6.6, 5, 21), Color3.fromRGB(40, 90, 235))
	ball.Shape = Enum.PartType.Ball
	stage:Part("HiddenPost", v(0.6, 12, 0.6), CFrame.new(1.5, 6, 17.5), WHITE)
	local aim = CFrame.lookAt(v(6, 6, 28), v(-6, 4, 1))
	local lamp = stage:Part("HiddenLamp", v(0.4, 0.4, 0.4), aim, WHITE)
	lamp.Visible = false
	local beam = Instance.new("SpotLight")
	beam.Name = "HiddenBeam"
	beam.Face = Enum.NormalId.Front
	beam.Angle = 20
	beam.Range = 90
	beam.Shadows = true
	beam.Color = Color3.fromRGB(255, 236, 210)
	beam.Parent = lamp
	stage:Lamp(beam, "Brightness", 420)
end

return {
	Name = "MirrorRoom",
	Label = "Mirror room",
	Hint = "The mirror shows a ball that stands behind you.",
	View = {
		Camera = "RoomCamera",
		Eye = CFrame.lookAt(v(0, 4, 16), v(0, 4, 0)),
		FieldOfView = 42,
		Far = 200,
		Stand = v(-14, 0, 24),
	},
	Build = build,
}
