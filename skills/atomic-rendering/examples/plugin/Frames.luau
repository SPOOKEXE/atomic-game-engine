--!strict
-- Studio plugin only: lists the frames and the layers of the default one.

local Pipelines = game:GetService("RenderPipelineService")

for _, name in Pipelines:GetProfiles() do
	print(`frame {name}`)
end
local layers = Pipelines:GetLayers("Default PBR")
if layers then
	print(`Default PBR has {#layers} layers`)
end
