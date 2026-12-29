--!strict
-- The scenes of the suite in the order the panel lists them. Each file builds one and says where
-- it is seen from. `Hint` is what to look for in it.
local LightingStage = require(script.Parent.LightingStage)

export type Scene = {
	Name: string,
	Label: string,
	Hint: string,
	View: LightingStage.View,
	Build: (stage: LightingStage.Stage) -> (),
}

local files = script :: any
local LightingScenes: { Scene } = {
	require(files.ColourRoom),
	require(files.MirrorRoom),
	require(files.Courtyard),
	require(files.NeonHall),
	require(files.Causeway),
	require(files.LampField),
}

return LightingScenes
