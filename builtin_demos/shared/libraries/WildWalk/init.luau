--!strict
-- Walks a camera over the land at true size: eyes 1.7 m up, a body that fits through a door, legs that step over a
-- stone and swim where the water is deep. For the client script of a demo:
--
--   local walk = WildWalk.Start({ At = Vector3.new(0, 0, 0), Facing = 90 })
--   walk.Feet()        -- where the feet are, and whether they stand on something
--   walk.Stop()
--
-- W A S D or the left stick walk, the mouse or the right stick looks, Shift runs, C crouches, Space jumps. Escape lets
-- the mouse go and a click takes it again.
--
-- The engine's own character is five metres tall and made of blocks, which is right for its games and wrong beside a
-- real door. This one is only a camera and two casts a frame: one for the ground and one or two for walls. Nobody else
-- on a server sees it.
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local VegetationService = game:GetService("VegetationService")
local WorldStreamingService = game:GetService("WorldStreamingService")

local WildWalk = {}

export type Options = {
	-- Where the feet start. Its height is taken from what stands there, ground or floor.
	At: Vector3,
	-- Degrees from -Z towards +X.
	Facing: number?,
	Camera: Camera?,
	-- Moved instead of a person: a direction and a speed, for tests and films.
	Drive: ((seconds: number) -> (Vector3, number))?,
	-- Plants of layers with `TrailSeconds` lie down where it goes. True without it.
	Trail: boolean?,
	-- Boxes that carry and stop a body although no cast finds them, such as hulls that this machine alone rocks on its waves:
	-- where one program is server and player, physics leaves out what the player's scripts made.
	Boxes: (() -> { BasePart })?,
}
export type Walk = {
	Camera: Camera,
	Feet: () -> (Vector3, boolean),
	-- Metres a second over the ground.
	Speed: () -> number,
	-- Whether a person has the mouse on the world, and not on a panel.
	Looking: () -> boolean,
	Put: (at: Vector3, facing: number?) -> (),
	Look: (turn: number, tilt: number) -> (),
	Release: () -> (),
	Stop: () -> (),
}

local RADIUS, TALL, EYE, CROUCHED = 0.3, 1.78, 1.68, 1.05
-- What a foot steps on without a jump, and how steep a slope still carries, as the height of its normal.
local STEP, STEEP = 0.48, 0.62
local WALK, RUN, CREEP, SWIM = 2.4, 5.6, 1.2, 1.5
local GRAVITY, JUMP = 9.81, 3.6
-- Seconds walked at once.
local LONGEST = 1 / 30
-- Water this deep lifts the feet off the ground.
local FLOATS = 1.35

local TURN = 0.0024

function WildWalk.Start(options: Options): Walk
	local given = options.Camera
	local camera = if given ~= nil then given else Instance.new("Camera")
	if given == nil then
		camera.Name = "Walker"
		camera.FieldOfView = 68
		camera.NearPlaneZ = 0.06
		camera.FarPlaneZ = 60000
		camera.Parent = workspace
	end
	camera.CameraType = Enum.CameraType.Scriptable
	workspace.CurrentCamera = camera

	local terrain = workspace.Terrain
	local params = RaycastParams.new()
	params.Triggers = "Exclude"
	params.Purpose = "Movement"

	local feet, fall, onGround = options.At, 0, false
	-- What the feet stand on, and where it was: a boat takes along who stands in it.
	local footing, stood = nil :: BasePart?, CFrame.identity
	local carried = Vector3.zero
	local turn, tilt = math.rad(options.Facing or 0), 0
	local eyes, bob, way, dip = EYE, 0, 0, 0
	local held = options.Drive == nil
	local trails, trod = options.Trail ~= false, Vector3.zero
	local connections: { RBXScriptConnection } = {}

	local boxes = options.Boxes or function(): { BasePart }
		return {}
	end

	-- How high the top of a box is over or under a place, or nil beside it. `wider` is metres it counts as wider.
	local function top(box: BasePart, at: Vector3, wider: number): number?
		local frame, half = box.CFrame, box.Size / 2
		local up = frame.UpVector
		if up.Y < 0.5 then
			return nil
		end
		local lid = frame:PointToWorldSpace(Vector3.new(0, half.Y, 0))
		local height = lid.Y - (up.X * (at.X - lid.X) + up.Z * (at.Z - lid.Z)) / up.Y
		local own = frame:PointToObjectSpace(Vector3.new(at.X, height, at.Z))
		return if math.abs(own.X) <= half.X + wider and math.abs(own.Z) <= half.Z + wider then height else nil
	end
	-- Out of the boxes that reach higher than a foot steps, by the shortest way.
	local function clear(at: Vector3, tall: number): Vector3
		for _, box in boxes() do
			local height = top(box, at, RADIUS)
			if height == nil or height <= at.Y + STEP or height - box.Size.Y >= at.Y + tall then
				continue
			end
			local frame, half = box.CFrame, box.Size / 2
			local own = frame:PointToObjectSpace(at)
			local x, z = half.X + RADIUS - math.abs(own.X), half.Z + RADIUS - math.abs(own.Z)
			local out = if x < z then frame.RightVector * (x * math.sign(own.X)) else -frame.LookVector * (z * math.sign(own.Z))
			at += Vector3.new(out.X, 0, out.Z)
		end
		return at
	end

	-- What the feet stand on between `above` and `below` metres from them: its height, which way it faces, and the part it
	-- is, or nil for the ground.
	local function under(at: Vector3, above: number, below: number): (number?, Vector3, BasePart?)
		local from = at + Vector3.new(0, above, 0)
		local down = Vector3.new(0, -(above + below), 0)
		local floor = workspace:Spherecast(from + Vector3.new(0, RADIUS * 0.7, 0), RADIUS * 0.7, down, params)
		local height, normal, part = nil :: number?, Vector3.yAxis, nil :: BasePart?
		if floor ~= nil and floor.Distance <= 0 then
			-- It begins in the side of something the body leans on, so the middle alone is asked.
			floor = workspace:Raycast(from, down, params)
		end
		if floor ~= nil and floor.Distance > 0 then
			height, normal, part = floor.Position.Y, floor.Normal, floor.Instance :: any
		end
		local ground = terrain:FindGround(from, down)
		if ground ~= nil and (height == nil or ground.Y > height) then
			height, part = ground.Y, nil
			local e = terrain:FindGround(from + Vector3.new(0.35, 0.5, 0), down - Vector3.new(0, 1, 0))
			local s = terrain:FindGround(from + Vector3.new(0, 0.5, 0.35), down - Vector3.new(0, 1, 0))
			if e ~= nil and s ~= nil then
				normal = (s - ground):Cross(e - ground).Unit
			end
		end
		for _, box in boxes() do
			local lid = top(box, at, 0)
			if lid ~= nil and lid <= at.Y + above and lid >= at.Y - below and (height == nil or lid > height) then
				height, normal, part = lid, box.CFrame.UpVector, box
			end
		end
		return height, normal, part
	end

	-- Goes as far as walls let it and slides along them.
	local function slide(at: Vector3, move: Vector3, tall: number): Vector3
		for _ = 1, 3 do
			local far = move.Magnitude
			if far < 1e-4 then
				break
			end
			-- From above what a foot steps over.
			local middle = CFrame.new(at + Vector3.new(0, STEP + (tall - STEP) / 2, 0))
			local met = workspace:Capsulecast(middle, RADIUS, math.max(tall - STEP - 2 * RADIUS, 0.05), move, params)
			if met == nil then
				return at + move
			end
			local clear = math.max(met.Distance - 0.02, 0)
			at += move.Unit * clear
			local rest = move * (1 - clear / far)
			local out = Vector3.new(met.Normal.X, 0, met.Normal.Z)
			if out.Magnitude < 0.05 then
				break
			end
			out = out.Unit
			move = rest - out * math.min(rest:Dot(out), 0)
		end
		return at
	end

	local function put(at: Vector3, facing: number?)
		-- The floor just under it, so that one can be put into a house, or else what is found from the sky.
		local height = under(at, STEP, 2.5) or under(at, 400, 800)
		feet = Vector3.new(at.X, height or at.Y, at.Z)
		fall, carried, footing = 0, Vector3.zero, nil
		if facing ~= nil then
			turn, tilt = math.rad(facing), 0
		end
	end
	put(options.At, options.Facing)

	local function take(on: boolean)
		held = on
		UserInputService.MouseBehavior = if on then Enum.MouseBehavior.LockCenter else Enum.MouseBehavior.Default
	end
	if options.Drive == nil then
		take(true)
		table.insert(connections, UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
			if input.KeyCode == Enum.KeyCode.Escape then
				take(false)
			elseif not processed and input.UserInputType == Enum.UserInputType.MouseButton1 and not held then
				take(true)
			end
		end))
		table.insert(connections, UserInputService.InputChanged:Connect(function(input: InputObject)
			if held and input.UserInputType == Enum.UserInputType.MouseMovement then
				turn += input.Delta.X * TURN
				tilt = math.clamp(tilt - input.Delta.Y * TURN, -1.45, 1.45)
			end
		end))
	end
	table.insert(connections, WorldStreamingService.OriginMoved:Connect(function(moved: Vector3)
		feet += moved
		footing = nil
	end))

	local function down(...: Enum.KeyCode): boolean
		for _, key in { ... } do
			if UserInputService:IsKeyDown(key) then
				return true
			end
		end
		return false
	end

	-- What a person asks for: a direction in the plane, as long as the stick is pushed, and how fast.
	local function asked(): (Vector3, number, boolean, boolean)
		local ahead = Vector3.new(math.sin(turn), 0, -math.cos(turn))
		local aside = Vector3.new(math.cos(turn), 0, math.sin(turn))
		local push = Vector3.zero
		if held then
			push += ahead * ((if down(Enum.KeyCode.W, Enum.KeyCode.Up) then 1 else 0) - (if down(Enum.KeyCode.S, Enum.KeyCode.Down) then 1 else 0))
			push += aside * ((if down(Enum.KeyCode.D, Enum.KeyCode.Right) then 1 else 0) - (if down(Enum.KeyCode.A, Enum.KeyCode.Left) then 1 else 0))
		end
		local run, jump = held and down(Enum.KeyCode.LeftShift), held and down(Enum.KeyCode.Space)
		for _, input in UserInputService:GetGamepadState(Enum.UserInputType.Gamepad1) do
			local stick = input.Position
			if input.KeyCode == Enum.KeyCode.Thumbstick1 and stick.Magnitude > 0.18 then
				push += ahead * stick.Y + aside * stick.X
			elseif input.KeyCode == Enum.KeyCode.Thumbstick2 and stick.Magnitude > 0.18 then
				turn += stick.X * 0.045
				tilt = math.clamp(tilt + stick.Y * 0.03, -1.45, 1.45)
			elseif input.UserInputState == Enum.UserInputState.Begin then
				run = run or input.KeyCode == Enum.KeyCode.ButtonL3
				jump = jump or input.KeyCode == Enum.KeyCode.ButtonA
			end
		end
		if push.Magnitude > 1 then
			push = push.Unit
		end
		return push, if run then RUN else WALK, jump, held and down(Enum.KeyCode.C, Enum.KeyCode.LeftControl)
	end

	table.insert(connections, RunService.RenderStepped:Connect(function(passed: number)
		local seconds = math.min(passed, 0.1)
		local push, speed, jump, crouch = asked()
		if options.Drive ~= nil then
			push, speed = options.Drive(seconds)
			if push.Magnitude > 0.01 then
				turn = math.atan2(push.X, -push.Z)
			end
		end
		local water = workspace:GetWaterAt(feet + Vector3.new(0, 1, 0))
		local deep = if water ~= nil then water.Height - feet.Y else 0
		local swims = deep > FLOATS
		if swims then
			speed = SWIM * (if speed > WALK then 1.5 else 1)
		elseif crouch then
			speed = CREEP
		end
		speed *= 1 - 0.45 * math.clamp(deep / FLOATS, 0, 1)
		local tall = if crouch then CROUCHED + 0.1 else TALL

		-- A long frame is walked in short steps, or a runner would go into a slope deeper than a foot steps up, and fall
		-- through it.
		local from, was = feet, feet
		local steps = math.max(math.ceil(seconds / LONGEST), 1)
		local short = seconds / steps
		for _ = 1, steps do
			-- Legs push hard on the ground and hardly in the air.
			local grip = if onGround or swims then 11 else 1.6
			carried = carried:Lerp(push * speed, 1 - math.exp(-grip * short))
			local carrier = footing
			if carrier ~= nil and carrier.Parent ~= nil and onGround then
				local now = carrier.CFrame
				if now ~= stood then
					feet = now:PointToWorldSpace(stood:PointToObjectSpace(feet))
				end
			end
			footing = nil
			was = feet
			feet = clear(slide(feet, carried * short, tall), tall)

			if swims and water ~= nil then
				fall += (water.Height - FLOATS - feet.Y) * 14 * short
				fall *= math.exp(-5 * short)
				feet += Vector3.new(0, fall * short, 0)
				onGround = false
				local bed = under(feet, STEP, 0.02)
				if bed ~= nil and bed > feet.Y then
					feet = Vector3.new(feet.X, bed, feet.Z)
				end
			else
				fall -= GRAVITY * short
				if onGround and jump then
					fall, onGround = JUMP, false
				end
				local drop = -fall * short
				-- On the ground the feet follow it down a stair or a bank.
				local reach = if onGround then STEP else math.max(drop, 0)
				local height, normal, part = under(feet, STEP, reach + 0.02)
				if height ~= nil and fall <= 0 and height >= feet.Y - reach - 0.02 then
					if normal.Y < STEEP and height > was.Y + 0.004 then
						-- Too steep to climb: back, and down along it.
						feet = Vector3.new(was.X, feet.Y, was.Z)
						local out = Vector3.new(normal.X, 0, normal.Z)
						carried = if out.Magnitude > 0.01 then out.Unit * 1.2 else Vector3.zero
					else
						if not onGround then
							dip = math.min(-fall * 0.045, 0.35)
						end
						feet = Vector3.new(feet.X, height, feet.Z)
						if part ~= nil then
							footing, stood = part, part.CFrame
						end
					end
					fall, onGround = 0, true
				else
					onGround = false
					if fall > 0 then
						local lid = workspace:Spherecast(feet + Vector3.new(0, tall - RADIUS, 0), RADIUS * 0.8, Vector3.new(0, fall * short + 0.05, 0), params)
						if lid ~= nil then
							fall = 0
						end
					end
					feet += Vector3.new(0, fall * short, 0)
				end
			end
		end

		-- The eyes: steps rock them, a landing dips them, and a stair does not jolt them.
		local went = Vector3.new(feet.X - from.X, 0, feet.Z - from.Z).Magnitude
		way += went
		-- A camera has no body that plants would give way to, so its steps are pressed one by one.
		if trails and onGround and (feet - trod).Magnitude > 0.4 then
			trod = feet
			VegetationService:Trample(feet, 0.42, if crouch then 0.5 else 0.85)
		end
		local pace = went / math.max(seconds, 1e-3)
		bob += ((if onGround then math.min(pace / RUN, 1) else 0) - bob) * (1 - math.exp(-8 * seconds))
		dip *= math.exp(-7 * seconds)
		eyes += ((if crouch then CROUCHED else EYE) - (feet.Y - from.Y) * 0.85 - eyes) * (1 - math.exp(-12 * seconds))
		local stride = way * math.pi / (0.75 + 0.4 * math.min(pace / RUN, 1))
		local up = eyes - dip + math.sin(stride * 2) * 0.028 * bob
		local rock = CFrame.new(math.sin(stride) * 0.022 * bob, 0, 0) * CFrame.Angles(0, 0, math.sin(stride) * 0.0035 * bob)
		camera.CFrame = CFrame.new(feet + Vector3.new(0, up, 0)) * CFrame.Angles(0, -turn, 0) * CFrame.Angles(tilt, 0, 0) * rock
	end))

	return {
		Camera = camera,
		Feet = function()
			return feet, onGround
		end,
		Speed = function()
			return Vector3.new(carried.X, 0, carried.Z).Magnitude
		end,
		Looking = function()
			return held
		end,
		Put = put,
		Look = function(toTurn: number, toTilt: number)
			turn, tilt = math.rad(toTurn), math.rad(toTilt)
		end,
		Release = function()
			take(false)
		end,
		Stop = function()
			for _, connection in connections do
				connection:Disconnect()
			end
			table.clear(connections)
			take(false)
		end,
	}
end

return WildWalk
