--!strict
-- The set "Breach" of the Derelict film, shots 10 to 13: a torn hull over the night side,
-- and sixty metres beside it a small workshop. Neither sees the other.
--
-- Each place has a frame of its own that leans against the world. Nothing hangs or falls
-- here, so nobody can tell, and it lifts the edge of the planet, which is 20 degrees below
-- level, into the picture of a camera that looks straight along the floor.
local Crate = require(script.Crate)
local Drone = require(script.Drone)
local Forms = require(script.Forms)
local Hull = require(script.Hull)
local Kit = require(script.Parent.DerelictKit)
local Robot = require(script.Robot)
local Shop = require(script.Shop)
local Types = require(script.Parent.DerelictShow.Types)

local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local rad = math.rad

local HULL = turned(rad(-10), 0, 0)
-- Leans the way the cameras of the workshop look, through the porthole in its end wall.
local SHOP = at(60, 0, 0) * turned(0, 0, rad(-21.5))

-- Shot 10: the astronaut stands at the end of the ledge and looks out to +X.
local GUIDE = at(1.62, 0.97, -1.92) * turned(0, rad(-90), 0)
-- Shot 11: at the end of the crate, turned to it and a little to the camera.
local STEADY = at(0.40, 0.97, -3.33) * turned(0, rad(98), 0)
local GUIDE_SECONDS = 5
-- Round a boot, seen from above with the toes up, from under the ankle.
local SOLE = { Vector2.new(-0.045, -0.1), Vector2.new(0.045, -0.1), Vector2.new(0.06, 0.12), Vector2.new(0.045, 0.23), Vector2.new(-0.045, 0.23), Vector2.new(-0.06, 0.12) }
-- Shots 12 and 13: at the bench.
local FIT = at(0, 0.97, 0)
-- In shot 13 only the arms are seen. The body stands where the arm falls between eye, robot and
-- porthole, with its shoulder in the wall and its feet in the floor.
local READ = at(-1.2, 0.87, -0.83) * turned(0, rad(-92), 0)

-- Second of shot 12 at which the robot wakes: just after the hand has let go of the chip at 4.0.
local WAKES = 4.15

-- A camera key in the frame of one of the places, with the roll that keeps its floor level.
local function key(place: CFrame, moment: number, eye: Vector3, aim: Vector3, fov: number, roll: number?, focus: number?): Types.CameraKey
	local from, to = place:PointToWorldSpace(eye), place:PointToWorldSpace(aim)
	local plain = CFrame.lookAt(from, to)
	local up = place.YVector
	local lean = math.deg(math.atan2(up:Dot(plain.RightVector), up:Dot(plain.UpVector)))
	return { At = moment, Eye = from, Aim = to, Fov = fov, Roll = lean + (roll or 0), Focus = focus }
end

local origin = CFrame.identity
local lamps: Hull.Lamps? = nil
local shop: Shop.Shop? = nil
-- One crate with its cable for each of shots 10 and 11. The engine blends a part between two
-- ticks, so one that jumped at the cut would streak across the first frame.
type Load = { Shot: number, Parts: { [BasePart]: CFrame }, Cable: BasePart, Drone: Drone.Drone, Hoist: CFrame }
local loads: { Load } = {}
-- The dark round the palm that lies on the crate of shot 10.
local veils: { Forms.Veil } = {}
-- The dark under each boot of shots 10 and 11, by the joint it goes with. Each shot has its own pair,
-- and `Start` is where the ankle is as the shot begins: a pair that jumped at the cut would streak.
type Sole = { Shot: number, Joint: string, Veils: { Forms.Veil }, Start: CFrame }
local soles: { Sole } = {}
-- What throws a shadow, and in which shots.
type Caster = { Part: BasePart, First: number, Last: number }
local casters: { Caster } = {}
-- The first of each place and each load: they tell whether the rest stand right.
local witnesses: { Caster } = {}
-- The shot everything is lit and shown for.
local dressed: number? = nil
local drifting: { { Part: BasePart, From: CFrame, Way: Vector3, Spin: Vector3 } } = {}
-- What the suit's library says, or a push of the same size without it.
local pushed: (seconds: number) -> number = function(seconds)
	return 0.17 * math.clamp((seconds - 1.2) / 2.4, 0, 1)
end

-- The middle of the crate before it is pushed. The palm is 0.5 ahead of the hips.
local CRATE_AT = GUIDE * at(0.12, 0.33, -0.5 - Crate.SIZE.X / 2)

local function crateAt(shot: number, seconds: number): CFrame
	if shot == 11 then
		return at(-0.72, 1.4, -3.3) * at(0, math.sin(seconds * 0.6) * 0.03, -seconds * 0.05) * turned(0.04, 0.12 + seconds * 0.03, 0.03)
	end
	-- It turns slowly about its cable, and goes on after the hand has let go of it.
	local on = pushed(seconds) + math.max(0, seconds - 3.6) * 0.07
	local turn = 0.1 * math.max(0, seconds - 0.8)
	-- The palm is below the hook, so the bottom goes first while it pushes. Let go, the crate swings
	-- back through its rest, slowly, as what is heavy does.
	local lean = 0.035 * math.sin(math.pi * math.clamp((seconds - 1.2) / 2.4, 0, 1)) * math.clamp((seconds - 1.2) / 0.6, 0, 1)
	if seconds > 3.6 then
		lean = -0.035 * math.sin((seconds - 3.6) * 1.31) * math.exp(-0.25 * (seconds - 3.6))
	end
	return CRATE_AT * at(0, 0.02 * math.sin(seconds * 1.1), -on) * turned(0, rad(90) + 0.12 + turn, 0)
		* at(Crate.RING) * turned(0.02 * math.sin(seconds * 0.9), 0, 0.025 * math.sin(seconds * 0.7 + 1) + lean) * at(-Crate.RING)
end

-- Small wreckage adrift beyond the tear, never where it would cross a face or a lamp.
local function debris(parent: Instance)
	local random = Random.new(1406)
	local model = Instance.new("Model")
	model.Name = "Debris"
	model.Parent = parent
	local jobs: { () -> () } = {}
	for index = 1, 28 do
		local batch = Kit.Batch(0.6, 900 + index)
		local near = index <= 12
		local size = random:NextNumber(0.03, if near then 0.12 else 0.42)
		if index == 15 or index == 25 then
			Forms.Blanket(batch, CFrame.identity, size + 0.35, size + 0.5)
		else
			Forms.Shard(batch, if index % 3 == 0 then "Burnt" else "White", if index % 3 == 0 then "Burnt" else "White", CFrame.identity, size, size * random:NextNumber(0.3, 0.8), 0.006)
		end
		local place: Vector3 = if near
			then v(random:NextNumber(2.7, 5), random:NextNumber(0, 3.2), random:NextNumber(-6, 0))
			else v(random:NextNumber(4, 11), random:NextNumber(-3, 5), random:NextNumber(-22, -5))
		local from = HULL * at(place) * turned(random:NextNumber(0, 6), random:NextNumber(0, 6), 0)
		local way, spin = Forms.Anywhere(random) * random:NextNumber(0.01, 0.05), Forms.Anywhere(random) * random:NextNumber(0.05, 0.4)
		table.insert(jobs, function()
			for _, part in Forms.Put(batch, model, origin * from, { Shadow = false, Name = "Debris", Tints = Hull.Worn.Rags }) do
				table.insert(drifting, {
					Part = part,
					From = from * (origin * from):ToObjectSpace(part.CFrame),
					Way = way,
					Spin = spin,
				})
			end
		end)
	end
	-- A length of hull with its frames, far out over the planet: the size of what broke.
	table.insert(jobs, function()
		local batch = Kit.Batch(0.45, 940)
		local from = HULL * at(15.2, 3.9, -8.6) * turned(0.35, -0.75, 0.9)
		Hull.Torn(batch, from:PointToObjectSpace(HULL:PointToWorldSpace(Hull.Lens)))
		for _, part in Forms.Put(batch, model, origin * from, { Shadow = false, Name = "Debris", Tints = Hull.Worn.Rags }) do
			table.insert(drifting, {
				Part = part,
				From = from * (origin * from):ToObjectSpace(part.CFrame),
				Way = v(0.03, 0.01, -0.02),
				Spin = v(0.006, 0.01, 0.004),
			})
		end
	end)
	Kit.Together(jobs)
end

-- Tells the astronaut's clips where the things they touch stand, when that library is there
-- and loads. Without it a grey figure plays, which touches nothing.
local function touch(robot: Robot.Robot)
	local module = script.Parent:FindFirstChild("DerelictAstronaut")
	if module == nil then
		return
	end
	local loaded, astronaut = pcall(require, module :: any)
	if not loaded then
		warn(`DerelictSetBreach: no astronaut to reach for things: {astronaut}`)
		return
	end
	pushed = astronaut.Pushed
	local hull = origin * HULL
	local guide = hull * GUIDE
	astronaut.Places("GuideCrate", {
		-- The end that is pushed is on -X of the crate.
		Crate = function(seconds: number): CFrame
			return hull * crateAt(10, seconds) * turned(0, rad(-90), 0)
		end,
		-- The thick rail across the ledge, which runs the way the astronaut looks.
		Rail = guide * at(-0.36, 0.1, -0.2) * turned(0, rad(-90), 0),
	})
	astronaut.Places("SteadyCrate", {
		Crate = function(seconds: number): CFrame
			return hull * crateAt(11, seconds) * turned(0, rad(90), 0)
		end,
	})
	astronaut.Places("FitChip", {
		Slot = robot.Origin * Robot.SLOT,
		-- Flat on the corner of its deck that is next to the astronaut, fingers across the brow.
		Steady = CFrame.fromMatrix(robot.Origin:PointToWorldSpace(v(0.06, 0.262, 0.115)), (origin * SHOP):VectorToWorldSpace(v(0.8, 0, -0.6)), robot.Origin.YVector),
	})
end

-- Lays the dark under a boot whose ankle is at `foot`, both in the hull's own frame. It is as high as
-- the tread of the sole, so the stripes of the deck do not cut it, and thins out as the boot lifts.
local function tread(sole: { Forms.Veil }, foot: CFrame)
	local ahead = foot.LookVector
	local place = origin * HULL * at(foot.X, 0.0095, foot.Z) * turned(0, math.atan2(-ahead.X, -ahead.Z), 0) * turned(-math.pi / 2, 0, 0)
	for _, veil in sole do
		veil.Part.CFrame = place * veil.Rest
	end
	Forms.Darken(sole, 1 - math.clamp((foot.Y - 0.12) / 0.05, 0, 1))
end

local function build(parent: Instance, frame: CFrame)
	origin = frame
	local jobs: { () -> () } = {
		function()
			lamps = Hull.Build(parent, frame * HULL)
		end,
		function()
			debris(parent)
		end,
		function()
			for _, one in {
				{ Shot = 10, Joint = "LeftFoot", Start = GUIDE * at(-0.14, -0.85, -0.18) },
				{ Shot = 10, Joint = "RightFoot", Start = GUIDE * at(0.15, -0.85, 0.06) },
				{ Shot = 11, Joint = "LeftFoot", Start = STEADY * at(-0.17, -0.85, 0) },
				{ Shot = 11, Joint = "RightFoot", Start = STEADY * at(0.17, -0.85, 0) },
			} do
				local dark = Forms.Veils(parent, CFrame.identity, "Soles", SOLE, { { 0.002, 0.45 }, { 0.03, 0.62 }, { 0.075, 0.78 } })
				table.insert(soles, { Shot = one.Shot, Joint = one.Joint, Veils = dark, Start = one.Start })
				tread(dark, one.Start)
			end
		end,
		function()
			shop = Shop.Build(parent, frame * SHOP)
		end,
	}
	for shot, hoist in {
		[10] = at(3.0, 2.2, -2.25) * turned(0.06, -0.3, -0.05),
		[11] = at(-0.67, 2.45, -3.4) * turned(-0.03, -0.1, 0.04),
	} do
		table.insert(jobs, function()
			local place = frame * HULL * crateAt(shot, 0)
			local rests: { [BasePart]: CFrame } = {}
			for _, part in Crate.Build(parent, place, shot == 10) do
				rests[part] = place:ToObjectSpace(part.CFrame)
			end
			if shot == 10 then
				veils = Crate.Touch(parent, place)
				for _, veil in veils do
					rests[veil.Part] = place:ToObjectSpace(veil.Part.CFrame)
				end
			end
			-- The cable is a metre long, and the step stretches it from the crate to its hoist.
			local thread = Kit.Batch(1, 5)
			Kit.Shape.Pipe(thread, "Metal", { v(0, -0.5, 0), v(0, 0.5, 0) }, 0.005, { Sides = 8 })
			local cable: BasePart = Forms.Put(thread, parent, place, { Name = "Cable" }).Metal
			local world = frame * HULL
			local drone = Drone.Build(parent, world * hoist, {
				-- The load and whoever is at it, and the torn plates over and beyond them.
				world:PointToWorldSpace(if shot == 10 then v(2.3, 1.0, -1.7) else v(-0.72, 1.3, -3.3)),
				world:PointToWorldSpace(if shot == 10 then v(3.9, 1.2, -13) else v(2.2, 3, -9)),
			}, if shot == 10 then world:PointToWorldSpace(v(1.98, 2.5, -1.75)) else nil)
			table.insert(loads, { Shot = shot, Parts = rests, Cable = cable, Drone = drone, Hoist = hoist })
		end)
	end
	Kit.Together(jobs)
	touch(assert(shop).Robot)
	local function cast(part: Instance, first: number, last: number)
		if part:IsA("BasePart") and (part :: BasePart).CastShadow then
			local caster = { Part = part :: BasePart, First = first, Last = last }
			local before = casters[#casters]
			if before == nil or before.First ~= first or before.Last ~= last then
				table.insert(witnesses, caster)
			end
			table.insert(casters, caster)
		end
	end
	for _, part in assert(parent:FindFirstChild("Hull")):GetDescendants() do
		cast(part, 10, 11)
	end
	for _, part in assert(parent:FindFirstChild("Workshop")):GetDescendants() do
		cast(part, 12, 13)
	end
	for _, load in loads do
		cast(load.Cable, load.Shot, load.Shot)
		for _, parts in { load.Parts, load.Drone.Parts } do
			for part in parts do
				cast(part, load.Shot, load.Shot)
			end
		end
	end
	local total = 0
	local lines: { string } = {}
	for name, count in Forms.Tally do
		total += count
		table.insert(lines, `{name} {count}`)
	end
	table.sort(lines)
	print(`DerelictSetBreach: {total} triangles: {table.concat(lines, ", ")}`)
end

-- How bright the eyes are: they idle, and once the chip is in they catch twice, go out, and then
-- come up.
local IDLE = 0.35
local function waking(seconds: number): number
	local t = seconds - WAKES
	if t < 0 then
		return IDLE
	elseif t < 0.09 then
		return 0.55
	elseif t < 0.26 then
		return 0.02
	elseif t < 0.34 then
		return 0.8
	elseif t < 0.62 then
		return 0.05
	end
	return math.min(1, 0.25 + (t - 0.62) * 1.7) * (1 + 0.05 * math.sin(t * 31) * math.exp(-t))
end

-- Hangs a crate on its hauler as they are at a second of their shot.
local function hang(load: Load, seconds: number)
	local place = origin * HULL * crateAt(load.Shot, seconds)
	for part, rest in load.Parts do
		part.CFrame = place * rest
	end
	local low = place:PointToWorldSpace(Crate.RING + v(0, 0.1, 0))
	-- The hauler follows its load, a little late, and gives to it as it hovers.
	local gone = (crateAt(load.Shot, seconds).Position - crateAt(load.Shot, 0).Position) * 0.85
	local hoist = origin * HULL * at(gone) * load.Hoist * at(0.015 * math.sin(seconds * 0.8), 0.02 * math.sin(seconds * 1.1), 0) * turned(0, 0.03 * math.sin(seconds * 0.6), 0.02 * math.sin(seconds * 0.9))
	for part, rest in load.Drone.Parts do
		part.CFrame = hoist * rest
	end
	local high = hoist.Position
	load.Cable.CFrame = CFrame.lookAt((low + high) / 2, high, Vector3.xAxis) * turned(rad(-90), 0, 0)
	load.Cable.Size = v(0.016, (high - low).Magnitude, 0.016)
end

-- Shows and lights what a shot has, and puts out the rest. A load that is hidden waits where
-- its shot begins, so that it does not jump when the shot comes.
local function dress(shot: number, hull: Hull.Lamps, room: Shop.Shop)
	dressed = shot
	local outside = shot <= 11
	for _, lamp in hull.All do
		lamp.Light.Enabled = outside and (lamp.Shot == nil or lamp.Shot == shot)
	end
	for _, lamp in room.Lights do
		lamp.Enabled = not outside
	end
	-- It stands behind both cameras. In shot 12 it is what shows the robot's face as white paint, in
	-- shot 13 all that lights the near side of the arm.
	local behind = room.Lights[5]
	behind.Brightness = 1.1
	behind.Color = if shot == 13 then Color3.fromRGB(255, 222, 186) else Color3.fromRGB(190, 205, 215)
	-- Shot 12 lives by the work lamp on the hands, shot 13 looks past it at the arm.
	room.Lights[1].Brightness = if shot == 13 then 3.2 else 2.2
	-- The lamp of the wall behind, which the end wall mirrors into the lens of shot 13.
	room.Lights[2].Brightness = if shot == 13 then 0.4 else 1.3
	for _, part in hull.Near do
		part.Visible = shot == 11
	end
	-- Shot 10 lives by its warm lamps, and has half of it.
	for _, side in hull.Fill do
		side.Part.EmissiveStrength = if shot == 11 then side.Glow else side.Glow / 2
	end
	for _, sole in soles do
		for _, veil in sole.Veils do
			veil.Part.Visible = shot == sole.Shot
		end
		if shot ~= sole.Shot then
			tread(sole.Veils, sole.Start)
		end
	end
	for _, part in room.AirUnit do
		part.Visible = shot == 13
	end
	for _, eye in room.Robot.Eyes do
		eye.Beam.Enabled = not outside
	end
	room.Robot.Glow.Enabled = not outside
	for _, load in loads do
		local shown = load.Shot == shot
		load.Cable.Visible = shown
		for _, parts in { load.Parts, load.Drone.Parts } do
			for part in parts do
				part.Visible = shown
			end
		end
		for _, light in load.Drone.Lights do
			light.Enabled = shown
		end
		if not shown then
			hang(load, 0)
		end
	end
	if outside then
		-- Asleep, as shot 12 finds it.
		Robot.Look(room.Robot, nil, 0, IDLE, 0.12)
	end
	if shot == 13 then
		room.Robot.Chip.CFrame = room.Robot.Origin * Robot.SLOT
	end
end

-- A light with shadows draws all that casts them, however far off, so hull and workshop take
-- turns. The film turns every caster on when it comes back to this set, after the first step
-- for the new shot, so one part of each place is asked on every step.
local function shade(shot: number)
	local right = true
	for _, caster in witnesses do
		right = right and caster.Part.CastShadow == (shot >= caster.First and shot <= caster.Last)
	end
	if right then
		return
	end
	for _, caster in casters do
		caster.Part.CastShadow = shot >= caster.First and shot <= caster.Last
	end
end

local function step(shot: number, seconds: number)
	local hull, room = lamps, shop
	if hull == nil or room == nil then
		return
	end
	if dressed ~= shot then
		dress(shot, hull, room)
	end
	shade(shot)
	if shot <= 11 then
		-- One lamp of each shot is loose and dips now and then.
		local dip = math.max(0, math.sin(seconds * 2.3) * math.sin(seconds * 7.1) - 0.55) * 1.4
		for _, light in hull.Loose do
			light.Brightness = Hull.FootBright[shot] * (1 - dip)
		end
		for _, load in loads do
			if load.Shot == shot then
				hang(load, seconds)
			end
		end
		if shot == 10 then
			-- The dark round the palm comes as it nears the crate and goes as it lifts off.
			local near = math.clamp((seconds - 0.55) / 0.5, 0, 1) * math.clamp((3.75 - seconds) / 0.4, 0, 1)
			Forms.Darken(veils, near)
		end
		-- Scrap drifts on over the cut between the two shots.
		local since = if shot == 11 then GUIDE_SECONDS + seconds else seconds
		for _, piece in drifting do
			local spin = piece.Spin * since
			piece.Part.CFrame = origin * (piece.From + piece.Way * since) * turned(spin.X, spin.Y, spin.Z)
		end
	elseif shot == 12 then
		Robot.Look(room.Robot, nil, 0, waking(seconds), if seconds > WAKES - 0.15 then 1 else 0.12)
	end
end

-- What goes with the figure: the dark under its boots in shots 10 and 11, and in shot 13 the robot that
-- looks up at the visor, once the arm is up.
local function follow(shot: number, seconds: number, figure: Types.Figure)
	if shot <= 11 then
		for _, sole in soles do
			if sole.Shot == shot then
				tread(sole.Veils, (origin * HULL):ToObjectSpace(figure:At(sole.Joint)))
			end
		end
		return
	end
	local room = shop
	if shot ~= 13 or room == nil then
		return
	end
	local t = math.clamp((seconds - 1.0) / 0.7, 0, 1)
	Robot.Look(room.Robot, figure:At("Visor").Position, t * t * (3 - 2 * t), 1, 1)
end

local BREACH: Types.SetModule = {
	Name = "Breach",
	Build = build,
	Step = step,
	Follow = follow,
	Held = function(shot: number): { [string]: BasePart }
		local held: { [string]: BasePart } = {}
		if shot == 12 and shop ~= nil then
			held.Chip = shop.Robot.Chip
		end
		return held
	end,
	Shots = {
		{
			Id = 10, Seconds = GUIDE_SECONDS, Look = "BreachNight",
			Keys = {
				-- From above the deck and leaning, so that it fills the near half of the picture up to
				-- the torn edge, and no frame of 11 looks like it.
				key(HULL, 0, v(0.66, 1.97, 0.8), v(1.95, 0.95, -2.4), 56, -6, 3.4),
				key(HULL, 1, v(0.8, 1.95, 0.5), v(1.98, 0.95, -2.4), 56, -6, 3.1),
			},
			Cues = { { At = 0, Clip = "GuideCrate", From = HULL * GUIDE } },
		},
		{
			Id = 11, Seconds = 5, Look = "BreachNight",
			Keys = {
				-- From inside the hull: the crate on one side with the one who steadies it at its end, and
				-- the tear with the planet on the other.
				key(HULL, 0, v(-0.2, 1.6, 0.35), v(2.0, 1.0, -6), 56, 0, 3.2),
				key(HULL, 1, v(0.12, 1.57, -0.15), v(2.3, 1.0, -6.4), 56, 0, 5),
			},
			Cues = { { At = 0, Clip = "SteadyCrate", From = HULL * STEADY } },
		},
		{
			Id = 12, Seconds = 6.6, Look = "Workbench",
			Keys = {
				-- Down at the bench before the robot's face, with the hands and the open lid over it. It
				-- looks to the wall side, so that the one at work is arms and a shoulder at the edge.
				key(SHOP, 0, v(-0.98, 1.27, -0.5), v(-0.05, 1.095, -0.66), 46, 0, 0.86),
				key(SHOP, 1, v(-0.9, 1.25, -0.47), v(-0.05, 1.09, -0.655), 46, 0, 0.78),
			},
			Cues = { { At = 0, Clip = "FitChip", From = SHOP * FIT } },
		},
		{
			Id = 13, Seconds = 5, Look = "Workbench",
			Keys = {
				-- The eyes of the astronaut, just ahead of the visor, with the whole wrist unit in the
				-- picture. Sharp on the robot until the arm is up, then from the glass, 0.18 away, to the hand.
				key(SHOP, 0, READ:PointToWorldSpace(v(0.045, 0.6, -0.135)), READ:PointToWorldSpace(v(0.005, 0.506, -0.6)), 57, 0, 1.1),
				key(SHOP, 0.2, READ:PointToWorldSpace(v(0.045, 0.6, -0.138)), READ:PointToWorldSpace(v(0.005, 0.5054, -0.6)), 57, 0, 0.7),
				key(SHOP, 0.34, READ:PointToWorldSpace(v(0.045, 0.6, -0.14)), READ:PointToWorldSpace(v(0.005, 0.505, -0.6)), 57, 0, 0.25),
				key(SHOP, 0.5, READ:PointToWorldSpace(v(0.045, 0.6, -0.1425)), READ:PointToWorldSpace(v(0.005, 0.5045, -0.6)), 57, 0, 0.2),
				key(SHOP, 1, READ:PointToWorldSpace(v(0.045, 0.6, -0.15)), READ:PointToWorldSpace(v(0.005, 0.503, -0.6)), 57, 0, 0.2),
			},
			Cues = { { At = 0, Clip = "ReadWrist", From = SHOP * READ } },
		},
	},
}

return BREACH
