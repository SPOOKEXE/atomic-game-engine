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
local Papers = require(script.Papers)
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

-- Deep red as light. More green or blue in it turns white paint pink.
local RED = Color3.new(1, 0.018, 0.006)
-- The middle of the round that the beacon's light goes, before its lamp.
local BEACON = v(-1.25, Plan.RedLampY, -Plan.Bay + 0.42)

local beacon: PointLight? = nil
local home = CFrame.identity

local function build(parent: Instance, origin: CFrame)
	home = origin
	local function lamp(name: string, at: Vector3, colour: Color3, brightness: number, range: number)
		Kit.Lamp(parent, origin * CFrame.new(at), colour, brightness, range, { Name = name })
	end
	-- What waits for a mesh is a job, and all jobs run side by side at the end.
	local jobs: { () -> () } = {}
	local pins = { Parent = parent, Origin = origin, Jobs = jobs }
	local work: { any } = {}
	local after: { ({ [string]: MeshPart }) -> () } = {}
	local function put(batch: any, name: string, shift: Vector3, then_: (({ [string]: MeshPart }) -> ())?)
		table.insert(work, { Batch = batch, Parent = parent, Origin = origin * CFrame.new(shift), Options = { Name = name } })
		after[#work] = then_ or function() end
	end
	local function bays(first: number, last: number, detail: number, name: string)
		local batch, straps = Kit.Batch(detail, 60 + first), Kit.Batch(detail, 70 + first)
		for bay = first, last do
			-- Past ten metres a bevel is thinner than a pixel, and the kit leaves it out below 0.5.
			batch.Detail = if bay > NEAR + 1 then 0.4 else detail
			Shell.Bay(batch, straps, bay)
			Fittings.Bay(batch, pins, bay)
			if bay <= NEAR + 2 then
				Shell.Numbers(batch, bay)
			end
			task.wait()
		end
		if first == 0 then
			Shell.Back(batch)
			-- The first is the beacon, which has a light of its own.
			local places = Fittings.RedLamps(batch, { 1, 2 })
			lamp("RedLamp", places[2], RED, 0.42, 1.25)
		end
		put(batch, name, Vector3.zero)
		put(straps, name .. "Straps", Vector3.zero, function(parts)
			Kit.Apply(parts.Cloth, "Cloth", { Tint = Forms.Seen(206, 74, 44) })
		end)
		task.wait()
	end
	-- Doorways from `first` to `last`, one made and the rest copied.
	local function doors(first: number, last: number, detail: number, name: string)
		local batch = Kit.Batch(detail, 80 + first)
		Shell.Door(batch)
		put(batch, name, v(0, 0, -Plan.Bay * first), function(parts)
			for door = first + 1, last do
				Kit.Copy(parts, parent, origin, origin * CFrame.new(0, 0, -Plan.Bay * (door - first)))
			end
		end)
	end

	bays(0, NEAR, 1, "Near")
	bays(NEAR + 1, Plan.Doors - 1, 0.5, "Far")
	doors(0, NEAR, 1, "Door")
	doors(NEAR + 1, Plan.Doors - 1, 0.5, "FarDoor")
	task.wait()
	local room = Kit.Batch(0.25, 90)
	Shell.Room(room)
	put(room, "Room", Vector3.zero, function(parts)
		Kit.Apply(parts.LampCold, "LampCold", { Glow = 2.2 })
	end)
	task.wait()
	Adrift.Build(parent, origin, jobs)
	task.wait()
	table.insert(jobs, function()
		for index, parts in Kit.PlaceAll(work) do
			after[index](parts)
		end
	end)
	-- Before the jobs, as each paper would else begin a picture of its own.
	Papers.Material()
	Kit.Together(jobs)

	-- A pool of warm light under each doorway, and one lamp over the camera of shot 6, out of
	-- its picture, that keeps suit, drawing and hatch readable in the shade.
	for door = 0, Plan.Doors - 2 do
		lamp("Strip", v(0, 2.02, -Plan.Bay * door + 0.46), Color3.fromRGB(255, 208, 150), 0.8, 3.6)
	end
	lamp("Fill", v(-0.5, 2.15, 3.5), Color3.fromRGB(255, 226, 192), 0.45, 4.5)
	-- What the window of shot 6 throws on the astronaut and the bag. It hangs on the camera's side of
	-- them, or suit and bag turn only their dark side to the picture and look flat.
	Kit.Lamp(parent, origin * CFrame.lookAt(v(1.3, 1.95, 2.6), v(-0.5, 1.25, 1.5)), Color3.fromRGB(255, 246, 230), 4, 3.7, { Name = "Window", Angle = 90 })
	-- The same for shot 7: light on arm and pack as the glide passes the second window. The frame of
	-- the doorway hides where it comes from, and a wider cone would end in a hard line on the ceiling.
	Kit.Lamp(parent, origin * CFrame.lookAt(v(1.15, 2.12, -3.5), v(0, 1.37, -3.6)), Color3.fromRGB(255, 246, 230), 8, 2.4, { Name = "Glide", Angle = 80 })
	-- What the sunbeam of shot 7 leaves on the floor under it and on the frame of the doorway.
	lamp("Bounce", v(0, 0.9, -4), Color3.fromRGB(255, 246, 230), 0.8, 2.6)
	local far = -Plan.Bay * (Plan.Doors - 1)
	-- No more than this, or the wall of the room is one white patch in which nothing is seen.
	lamp("RoomCold", v(-0.7, 1.9, far - 1.5), Color3.fromRGB(186, 218, 255), 4, 7)
	lamp("RoomWarm", v(1.4, 1.2, far - 2), Color3.fromRGB(255, 196, 124), 2.4, 4)

	-- The lamp that turns, on the bulkhead of the first doorway. A cone of the engine ends in a
	-- hard rim, which on the wall beside the lamp is a disc, so this is a point that goes round.
	beacon = Kit.Lamp(parent, origin * CFrame.new(BEACON), RED, 1, 1.25, { Name = "Beacon" })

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

	-- Last, because the pass lives in Lighting: it must not outlive a build that failed.
	Beams.Build(parent, origin)
end

local function step(shot: number, seconds: number)
	Adrift.Step(shot, seconds)
	if beacon ~= nil then
		-- One turn in 1.6 seconds. Turned to the wall it is weak, and never quite out.
		local turn = math.rad(seconds * 225 + shot * 40)
		beacon.Brightness = 0.42 + 0.3 * math.cos(turn);
		(beacon.Parent :: BasePart).CFrame = home * CFrame.new(BEACON + v(math.sin(turn) * 0.1, 0, math.cos(turn) * 0.08))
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
	See = Beams.See,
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
				{ At = 0, Eye = v(-0.16, 1.48, -0.26), Aim = v(-0.7, 1.16, -2.2), Fov = 56, Roll = -5, Focus = 1.6 },
				{ At = 0.4, Eye = v(-0.04, 1.44, -0.62), Aim = v(-0.48, 1.12, -3.4), Fov = 56, Roll = -2, Focus = 2 },
				{ At = 1, Eye = v(0.18, 1.4, -1.8), Aim = v(-0.02, 1.16, -6.4), Fov = 56, Roll = 3, Focus = 3.4 },
			},
			Cues = glide(),
		},
	},
}

return SET
