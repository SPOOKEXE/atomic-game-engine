--!strict
-- What every set needs besides geometry: jobs that run side by side, lights without a body,
-- and copies of parts that share their mesh. DerelictKit's header lists the calls.

local RunService = game:GetService("RunService")

local Parts = {}

-- Seconds before a job counts as lost. A whole set on a busy machine takes some thirty.
local PATIENCE = 120

-- Seconds of a tick that building may take, and no limit at 0.
local share = 0
-- The tick that is on, the one that building was last seen in, and when its share is used up.
local tick, begun, till = 0, -1, 0
local beat: RBXScriptConnection? = nil

-- Building takes no more than so many seconds of a tick from now on, for a film that plays
-- meanwhile. 0 takes the limit away.
function Parts.Pace(seconds: number)
	share = seconds
	if beat ~= nil then
		beat:Disconnect()
		beat = nil
	end
	if seconds > 0 then
		beat = RunService.Heartbeat:Connect(function()
			tick += 1
		end)
	end
end

-- Waits for the next tick once the share of this one is used up, which all that builds has
-- together. All of it calls this between two pieces, so no thread may be here that has to go
-- on in the same tick, such as the step of a shot.
function Parts.Breathe()
	while share > 0 do
		if tick ~= begun then
			begun, till = tick, os.clock() + share
		end
		if os.clock() < till then
			return
		end
		task.wait()
	end
end

-- Runs the jobs side by side and returns when all are done. The engine takes a mesh over some
-- two ticks after it is asked, however small it is, so jobs one after another add up to
-- seconds. The first fault is raised here, and so is a job that never ends: a film that waits
-- for a lost mesh would stay black without a word.
function Parts.Together(jobs: { () -> () }, patience: number?)
	local open, fault = #jobs, nil :: string?
	for _, job in jobs do
		Parts.Breathe()
		task.spawn(function()
			local fine, why = pcall(job)
			if not fine then
				fault = fault or tostring(why)
			end
			open -= 1
		end)
	end
	local limit = patience or PATIENCE
	local start = os.clock()
	while open > 0 do
		if os.clock() - start > limit then
			error(fault or `{open} of {#jobs} jobs did not end in {limit} seconds`, 0)
		end
		-- The engine ends a scene script that yields with nothing of its own set to wake it.
		task.wait()
	end
	if fault ~= nil then
		error(fault, 0)
	end
end

export type LampOptions = {
	-- Degrees of a cone along the look of `at`. A lamp without it shines all round.
	Angle: number?,
	-- Off unless asked for: a cone that throws shadows draws all casters in its range twice
	-- more, a lamp all round twelve times.
	Shadows: boolean?,
	Name: string?,
}

-- A light with an unseen holder at `at`. Move the holder, `light.Parent`, to move the light.
function Parts.Lamp(parent: Instance, at: CFrame, colour: Color3, brightness: number, range: number, options: LampOptions?): PointLight | SpotLight
	local choice: LampOptions = options or {}
	local holder = Instance.new("Part")
	holder.Name = choice.Name or "Lamp"
	holder.Anchored = true
	holder.CanCollide, holder.CanQuery, holder.CanTouch = false, false, false
	holder.CastShadow = false
	holder.Transparency = 1
	holder.Size = Vector3.one * 0.02
	holder.CFrame = at
	local light: PointLight | SpotLight
	if choice.Angle ~= nil then
		local cone = Instance.new("SpotLight")
		cone.Face = Enum.NormalId.Front
		cone.Angle = choice.Angle
		light = cone
	else
		light = Instance.new("PointLight")
	end
	light.Color = colour
	light.Brightness = brightness
	light.Range = range
	light.Shadows = choice.Shadows == true
	light.Parent = holder
	holder.Parent = parent
	return light
end

-- Stands parts that Place made for `from` a second time at `to`. The copies share mesh and
-- material, so they cost no load and are drawn together with the first.
function Parts.Copy(parts: { [string]: MeshPart }, parent: Instance, from: CFrame, to: CFrame, scale: number?): { [string]: MeshPart }
	local times = scale or 1
	local copies: { [string]: MeshPart } = {}
	for surface, part in parts do
		Parts.Breathe()
		-- Not Clone, which would also copy the mesh that lives below the part.
		local copy = Instance.new("MeshPart")
		copy.Name = part.Name
		copy.Anchored = part.Anchored
		copy.CanCollide, copy.CanQuery, copy.CanTouch = part.CanCollide, part.CanQuery, part.CanTouch
		copy.CastShadow = part.CastShadow
		copy.LODHideDistance = part.LODHideDistance
		copy.MeshId = part.MeshId
		copy.MaterialInstance = part.MaterialInstance
		copy.Color = part.Color
		copy.Transparency = part.Transparency
		copy.EmissiveTint = part.EmissiveTint
		copy.EmissiveStrength = part.EmissiveStrength
		local offset = from:ToObjectSpace(part.CFrame)
		copy.Size = part.Size * times
		copy.CFrame = to * (offset.Rotation + offset.Position * times)
		copy.Parent = parent
		copies[surface] = copy
	end
	return copies
end

return Parts
