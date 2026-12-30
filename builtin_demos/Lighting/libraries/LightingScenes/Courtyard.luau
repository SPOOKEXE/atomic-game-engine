--!strict
-- A sunlit courtyard with a deep arcade. What rays change here, against raster:
-- - the arcade is dark at the back and light at its mouth, from the light that
--   comes off the paving outside
-- - the red and blue banners colour the wall behind them
-- - the pool and the polished ball show the yard above and behind the camera
-- - the turning arms throw a shadow with a soft far edge
local Lighting = game:GetService("Lighting")

local LightingStage = require(script.Parent.Parent.LightingStage)

local v = Vector3.new
local STONE = Color3.fromRGB(168, 158, 140)
local PAVING = Color3.fromRGB(150, 142, 128)
local PLASTER = Color3.fromRGB(196, 188, 174)

local function build(stage: LightingStage.Stage)
	Lighting.Ambient = Color3.fromRGB(70, 76, 90)
	Lighting.OutdoorAmbient = Color3.fromRGB(70, 76, 90)
	Lighting.Brightness = 1.9
	Lighting.ClockTime = 14.6
	Lighting.RenderingProfile = Enum.RenderingProfile.RayTracedQuality

	local sky = Instance.new("SkyboxCompute")
	sky.Name = "YardSky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.fromRGB(64, 112, 196)
	sky.HorizonColor = Color3.fromRGB(188, 206, 226)
	sky.SunSize = 0
	stage:Light(sky)

	local function metal(part: Part, roughness: number)
		part.MaterialInstance = stage:Finish(`{part.Name}Metal`, roughness, 255)
	end

	-- The yard: 24 metres across, open above and behind the camera.
	stage:Part("Paving", v(60, 1, 60), CFrame.new(0, -0.5, 0), PAVING)
	stage:Part("LeftWall", v(1, 9, 26), CFrame.new(-12.5, 4.5, 0), PLASTER)
	stage:Part("RightWall", v(1, 9, 26), CFrame.new(12.5, 4.5, 0), PLASTER)

	-- The arcade along the back: a deep room behind five arches.
	stage:Part("ArcadeBack", v(26, 5, 0.6), CFrame.new(0, 2.5, -14.8), PLASTER)
	stage:Part("ArcadeRoof", v(26, 0.6, 8), CFrame.new(0, 5.3, -11.2), STONE)
	stage:Part("UpperWall", v(26, 4, 0.8), CFrame.new(0, 7.4, -7.6), PLASTER)
	for index = 0, 5 do
		stage:Part(`Pillar{index + 1}`, v(0.9, 5, 0.9), CFrame.new(-12 + 4.8 * index, 2.5, -7.6), STONE)
	end

	-- Banners on the left wall, side on to the sun.
	for index, colour in { Color3.fromRGB(196, 34, 26), Color3.fromRGB(34, 74, 190), Color3.fromRGB(214, 160, 30) } do
		stage:Part(`Banner{index}`, v(1.6, 5, 0.08), CFrame.new(-11.1, 4, -5 + 4.4 * (index - 1)), colour)
	end

	-- A lamp in the arcade, the only light at its far end.
	local lamp = stage:Part("ArcadeLamp", v(0.5, 0.5, 0.5), CFrame.new(9.2, 3.6, -12.4), PLASTER)
	lamp.EmissiveTint = Color3.fromRGB(255, 190, 110)
	stage:Lamp(lamp, "EmissiveStrength", 30)

	-- A pool with polished edges, and two metal shapes beside it.
	metal(stage:Part("Pool", v(7, 0.1, 4), CFrame.new(3.4, 0.03, -1.6), Color3.fromRGB(170, 196, 206)), 6)
	for _, side in { -1, 1 } do
		stage:Part(`PoolRim{if side < 0 then "Near" else "Far"}`, v(7.8, 0.3, 0.4), CFrame.new(3.4, 0.15, -1.6 + 2.2 * side), STONE)
		stage:Part(`PoolEnd{if side < 0 then "Left" else "Right"}`, v(0.4, 0.3, 4), CFrame.new(3.4 + 3.7 * side, 0.15, -1.6), STONE)
	end
	local ball = stage:Part("PolishedBall", v(2.6, 2.6, 2.6), CFrame.new(-4.6, 1.3, -1.2), Color3.fromRGB(236, 232, 224))
	ball.Shape = Enum.PartType.Ball
	metal(ball, 12)
	metal(
		stage:Part(
			"BrushedBlock",
			v(1.6, 1.6, 1.6),
			CFrame.new(-1.6, 0.8, 1.4) * CFrame.Angles(0, math.rad(24), 0),
			Color3.fromRGB(214, 140, 84)
		),
		92
	)

	-- The arms that turn, on a post by the pool.
	stage:Part("Post", v(0.3, 4, 0.3), CFrame.new(8.6, 2, 1.6), STONE)
	local hub = CFrame.new(8.6, 4.1, 1.6)
	local arms = {
		stage:Part("ArmLong", v(5.4, 0.22, 0.5), hub, Color3.fromRGB(60, 120, 92)),
		stage:Part("ArmShort", v(0.5, 0.22, 5.4), hub, Color3.fromRGB(60, 120, 92)),
	}
	local turn = 0
	stage:Every(function(step: number)
		turn = (turn + step * 0.7) % (2 * math.pi)
		for _, arm in arms do
			arm.CFrame = hub * CFrame.Angles(0, turn, 0)
		end
	end)
end

return {
	Name = "Courtyard",
	Label = "Courtyard",
	Hint = "The arcade is lit by what comes off the paving.",
	View = {
		Camera = "YardCamera",
		Eye = CFrame.lookAt(v(1.5, 3.4, 12), v(0, 2.2, -4)),
		FieldOfView = 62,
		Far = 400,
		Stand = v(-6, 0, 18),
	},
	Build = build,
}
