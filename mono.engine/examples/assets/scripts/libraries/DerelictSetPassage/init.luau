--!strict
-- The passage of the station: shots 6 and 7 of the Derelict film.
--
-- A corridor without weight. The sun comes through slots on the right and is nearly all the
-- light there is: the rest of the picture is lit by what the patches on the lockers throw
-- back, which takes the traced frame. `Plan.luau` has the measures and the sun's direction,
-- `Shell.luau` what the corridor is made of, `Fittings.luau` the left side, `Adrift.luau`
-- what floats, and `Beams.luau` the light in the air.
local Kit = require(script.Parent.DerelictKit) :: any
local Types = require(script.Parent.DerelictShow.Types)

local Adrift = require(script.Adrift)
local Beams = require(script.Beams)
local Fittings = require(script.Fittings)
local Forms = require(script.Forms)
local Plan = require(script.Plan)
local Shell = require(script.Shell)

local v = Vector3.new

-- The last bay the camera comes near to; those after it are made coarser.
local NEAR = 2
-- Where the left hand pushes off, and the hips above it.
local PUSH = CFrame.new(-0.76, 1.08, -1.85)

-- Hips of the astronaut in shot 6, who looks back past the camera.
local CATCH = CFrame.lookAlong(v(0.62, 1.0, 1.7), v(-0.9, 0, 0.43))
-- The picture hangs before the dark of the corridor, turned half to the camera and half to
-- the astronaut.
local PICTURE = CFrame.new(-0.02, 1.46, 1.93) * CFrame.Angles(math.rad(6), math.rad(130), math.rad(-9))

-- One push: the glide gains speed while the arm is on the wall and then keeps it.
local function glide(): { Types.Cue }
	local from, turn = PUSH, CFrame.Angles(0, 0, math.rad(-12))
	local cues: { Types.Cue } = { { At = 0, Clip = "PushOff", From = from } }
	local function gone(seconds: number): CFrame
		local since = math.max(seconds - 0.6, 0)
		local metres = 1.95 * (since - 0.6 * (1 - math.exp(-since / 0.6)))
		return CFrame.new(v(0.17, 0.02, -1).Unit * metres) * from * CFrame.identity:Lerp(turn, math.clamp(metres / 3, 0, 1))
	end
	local at = 0.6
	while at < 3.3 do
		local after = if at < 2.35 then at + 0.1 else 3.3
		table.insert(cues, { At = at, Clip = "PushOff", From = gone(at), To = gone(after) })
		at = after
	end
	return cues
end

local beacon: Part? = nil
local home = CFrame.identity

-- An unseen part at `at` that carries a light.
local function holder(parent: Instance, name: string, at: Vector3, light: Light): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = Vector3.one * 0.02
	part.CFrame = home * CFrame.new(at)
	part.Transparency = 1
	part.Anchored = true
	part.CanCollide, part.CastShadow = false, false
	part.Parent = parent
	light.Parent = part
	return part
end

local function lamp(parent: Instance, name: string, at: Vector3, colour: Color3, brightness: number, range: number)
	local light = Instance.new("PointLight")
	light.Color = colour
	light.Brightness = brightness
	light.Range = range
	light.Shadows = false
	holder(parent, name, at, light)
end

local function build(parent: Instance, origin: CFrame)
	home = origin
	-- What is made is placed in one go at the end, which waits once for all of it.
	local work: { any } = {}
	local after: { ({ [string]: MeshPart }) -> () } = {}
	local function put(batch: any, name: string, shift: Vector3, then_: (({ [string]: MeshPart }) -> ())?)
		table.insert(work, { Batch = batch, Parent = parent, Origin = origin * CFrame.new(shift), Options = { Name = name } })
		after[#work] = then_ or function() end
	end
	local function bays(first: number, last: number, detail: number, name: string)
		local batch, straps = Kit.Batch(detail, 60 + first), Kit.Batch(detail, 70 + first)
		for bay = first, last do
			Shell.Bay(batch, straps, bay)
			Fittings.Bay(batch, parent, origin, bay)
			if bay <= NEAR + 2 then
				Shell.Numbers(batch, bay)
			end
		end
		if first == 0 then
			Shell.Back(batch)
			for _, at in Fittings.RedLamps(batch, { 1, 2 }) do
				lamp(parent, "RedLamp", at, Color3.fromRGB(255, 34, 20), 0.55, 1.5)
			end
		end
		put(batch, name, Vector3.zero)
		put(straps, name .. "Straps", Vector3.zero, function(parts)
			Kit.Apply(parts.Cloth, "Cloth", { Tint = Color3.fromRGB(190, 58, 26) })
		end)
		task.wait()
	end
	-- Doorways from `first` to `last`, one made and the rest copied.
	local function doors(first: number, last: number, detail: number, name: string)
		local batch = Kit.Batch(detail, 80 + first)
		Shell.Door(batch)
		put(batch, name, v(0, 0, -Plan.Bay * first), function(parts)
			for door = first + 1, last do
				Shell.Again(parts, parent, v(0, 0, -Plan.Bay * (door - first)))
			end
		end)
	end

	bays(0, NEAR, 1, "Near")
	bays(NEAR + 1, Plan.Doors - 1, 0.5, "Far")
	doors(0, NEAR, 1, "Door")
	doors(NEAR + 1, Plan.Doors - 1, 0.5, "FarDoor")
	local room = Kit.Batch(0.25, 90)
	Shell.Room(room)
	put(room, "Room", Vector3.zero)
	Adrift.Build(parent, origin)
	for index, parts in Kit.PlaceAll(work) do
		after[index](parts)
	end

	-- A pool of warm light under each doorway, and one lamp over the camera of shot 6, out of
	-- its picture, that keeps suit, drawing and hatch readable in the shade.
	for door = 0, Plan.Doors - 2 do
		lamp(parent, "Strip", v(0, 2.02, -Plan.Bay * door + 0.46), Color3.fromRGB(255, 208, 150), 0.8, 3.6)
	end
	lamp(parent, "Fill", v(-0.5, 2.15, 3.5), Color3.fromRGB(255, 226, 192), 1, 4.5)
	local far = -Plan.Bay * (Plan.Doors - 1)
	lamp(parent, "RoomCold", v(-0.7, 1.9, far - 1.5), Color3.fromRGB(186, 218, 255), 12, 7)
	lamp(parent, "RoomWarm", v(1.4, 1.2, far - 2), Color3.fromRGB(255, 196, 124), 4, 4)

	-- The lamp that turns, on the bulkhead of the first doorway.
	local spot = Instance.new("SpotLight")
	spot.Color = Color3.fromRGB(255, 34, 20)
	spot.Angle = 80
	spot.Range = 6
	spot.Brightness = 5
	spot.Shadows = true
	spot.Face = Enum.NormalId.Front
	beacon = holder(parent, "Beacon", v(-1.24, 1.98, -Plan.Bay + 0.33), spot)

	-- Without the astronaut, or with a broken one, the passage stands all the same.
	local astronaut = script.Parent:FindFirstChild("DerelictAstronaut")
	if astronaut ~= nil then
		local fine, problem = pcall(function()
			local places = (require(astronaut :: any) :: any).Places
			-- The palm lies on the third locker, fingers up and ahead.
			local palm = CFrame.fromMatrix(v(-1.146, PUSH.Y + 0.12, PUSH.Z + 0.05), v(0, 0.42, 0.9).Unit, Vector3.xAxis)
			places("PushOff", { Wall = origin * palm })
			places("CatchPhoto", { Photo = origin * PICTURE })
		end)
		if not fine then
			warn(`Derelict: the passage has no astronaut to place: {problem}`)
		end
	end

	Forms.Ready()
	-- Last, because the pass lives in Lighting: it must not outlive a build that failed.
	Beams.Build(parent, origin)
end

local function step(shot: number, seconds: number)
	Adrift.Step(shot, seconds)
	if beacon ~= nil then
		-- Level, one turn in 1.6 seconds, and from the wall it only ever shows one half of it.
		beacon.CFrame = home * CFrame.new(-1.24, 1.98, -Plan.Bay + 0.36) * CFrame.Angles(0, -math.rad(seconds * 225 + shot * 40), 0) * CFrame.Angles(math.rad(-8), 0, 0)
	end
end

local SET: Types.SetModule = {
	Name = "Passage",
	Build = build,
	Step = step,
	Held = function(shot: number): { [string]: BasePart }
		local photo = Adrift.Photo()
		return if shot == 6 and photo ~= nil then { Photo = photo :: BasePart } else {}
	end,
	Follow = function(_shot: number, _seconds: number, figure: Types.Figure)
		local visor = home:ToObjectSpace(figure:At("Visor"))
		-- The helmet, and the chest and pack below it.
		local head = visor:PointToWorldSpace(v(0, 0, 0.16))
		Beams.Block(head, 0.18, head - visor.YVector * 0.42 + visor.ZVector * 0.06, 0.27)
	end,
	Shots = {
		{
			Id = 6, Seconds = 5, Look = "PassageSun",
			Keys = {
				{ At = 0, Eye = v(-0.36, 1.6, 3.02), Aim = v(-0.05, 1.42, 1.3), Fov = 52, Roll = 6, Focus = 1.1 },
				{ At = 0.45, Eye = v(-0.32, 1.57, 2.88), Aim = v(-0.01, 1.42, 1.2), Fov = 52, Roll = 4, Focus = 0.95 },
				{ At = 1, Eye = v(-0.27, 1.55, 2.76), Aim = v(0.05, 1.45, 1.1), Fov = 52, Roll = 2, Focus = 1 },
			},
			Cues = {
				{ At = 0, Clip = "CatchPhoto", From = CATCH + v(0.16, -0.05, 0.02), To = CATCH + v(0.1, -0.03, 0.0) },
				{ At = 1.5, Clip = "CatchPhoto", From = CATCH + v(0.1, -0.03, 0.0), To = CATCH },
			},
		},
		{
			Id = 7, Seconds = 3.3, Look = "PassageSun",
			Keys = {
				{ At = 0, Eye = v(-0.3, 1.5, -0.26), Aim = v(-0.78, 1.28, -2.2), Fov = 56, Roll = -5, Focus = 1.6 },
				{ At = 0.4, Eye = v(-0.24, 1.47, -0.7), Aim = v(-0.5, 1.26, -3.4), Fov = 56, Roll = -2, Focus = 2 },
				{ At = 1, Eye = v(-0.02, 1.42, -1.9), Aim = v(-0.05, 1.26, -6.4), Fov = 56, Roll = 3, Focus = 3.4 },
			},
			Cues = glide(),
		},
	},
}

return SET
