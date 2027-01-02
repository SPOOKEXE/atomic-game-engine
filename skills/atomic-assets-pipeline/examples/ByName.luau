--!strict
-- A packaged demo mesh and sound, named by their content names. Nothing is published first.

local ContentService = game:GetService("ContentService")

local MESH = "demoassets/IceThrone/mesh/ice/boulder-a__Ice.amesh"

local rock = Instance.new("MeshPart")
rock.MeshId = MESH -- naming it is what loads it
rock.Anchored = true
rock.Position = Vector3.new(0, 3, -12)
rock.Parent = workspace

local burst = Instance.new("Sound")
burst.SoundId = "demoassets/Fireworks/audio/burst.wav"
burst.Parent = rock

task.delay(1, function()
	print(`{MESH}: {rock.TrianglesCount} triangles, authored size {ContentService:GetMeshSize(MESH)}`)
	print(`sound is {burst.TimeLength} s long`)
end)
