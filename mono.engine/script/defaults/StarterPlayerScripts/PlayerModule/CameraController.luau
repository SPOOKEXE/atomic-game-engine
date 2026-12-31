--!strict
-- The default camera policy. It runs on the local player's client, bound at
-- `Enum.RenderPriority.Camera`, and places `workspace.CurrentCamera` around its
-- subject. Disabled, it leaves the camera to the game.
--
-- Modes, by `Camera.CameraType`:
--   Custom, Follow   orbit the subject: right-drag, a locked pointer, a
--                    one-finger drag on a touch screen or the `Look` action
--                    turns; the `ZoomStep` and `Zoom` actions and a pinch zoom
--                    between the player's CameraMinZoomDistance and
--                    CameraMaxZoomDistance. Zoomed to the minimum, or with
--                    Player.CameraMode = LockFirstPerson, the eye sits at the
--                    head (first person). `ShiftLock` toggles shift lock when
--                    Player.DevEnableMouseLock allows it.
--   anything else    hands off: a script owns the pose.
-- A finger is the camera's when it lands on no GUI and the thumbstick did not
-- take it, so one thumb walks while the other looks or two others zoom.
-- First person and shift lock lock the pointer and send the camera's heading as
-- the body's facing (`Player:SetFacingDirection`), so the authority turns it.
--
-- The subject is `CurrentCamera.CameraSubject`; while CameraSubjectAutomatic is
-- true the module keeps it on the local player's active character. Its root is
-- read where it is drawn (`GetRenderCFrame`), which on a predicting client is the
-- prediction. A portal crossing (`GetPortalTransit`) turns the orbit with the
-- body. On a planet and under a `GravityController` the orbit turns with the way up
-- (`BasePart:GetGravityUp`), by the shortest way, so it knows no poles. Walls
-- between the head and the eye pull the eye in and fade the first one; the pull
-- eases back out when they clear. An eye turned low goes along the ground a hand over it, or
-- the near plane would cut the ground open. An eye pulled in against the subject's character
-- fades its body, held tools apart. An arm that enters a wormhole mouth is cast in
-- two pieces (`workspace:GetWormholeArm`): up to the mouth, then on from the far
-- mouth, which is where the engine carries the eye. A wall behind the near mouth is
-- not in the way and one past the far mouth is, also in another world, where the
-- engine casts that piece (`FarDistance`).
--
--   local cameras = require(Players.LocalPlayer.PlayerScripts.PlayerModule):GetCameras()
--   cameras:SetMode("ShiftLock")
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local InputActionService = game:GetService("InputActionService")

local ControlModule = require(script.Parent.ControlModule)

local CameraController = {}

-- Where above the root the focus sits, in metres before portal scale.
local HEAD_HEIGHT = 1.5
-- How far right of the head a shift-locked eye sits.
local SHOULDER_OFFSET = 1.75
-- How far back the camera starts.
local DEFAULT_DISTANCE = 12
-- How far a carried camera is adopted from at its first subject; further than this
-- is a fresh view rather than a continuation.
local ADOPT_DISTANCE = 60
-- Distance above the minimum that counts as first person.
local FIRST_PERSON_TOLERANCE = 0.01
-- Just short of straight up and down, so the look never runs along the up axis.
local PITCH_LIMIT = math.pi / 2 - 0.01
-- Radians per pixel of pointer motion at MouseDeltaSensitivity 1.
local RADIANS_PER_PIXEL = 0.0035
-- Radians per second at full stick.
local STICK_TURN_SPEED = 2.5
-- Metres per second the `Zoom` action moves the eye while held.
local KEY_ZOOM_SPEED = 8
-- How far one wheel notch zooms: this fraction of the distance, at least the floor.
local WHEEL_ZOOM_FRACTION = 0.15
local WHEEL_ZOOM_FLOOR = 2
-- How far short of a blocker the eye stops.
local OCCLUSION_MARGIN = 0.15
-- How far over the ground under it the eye stays, and the steepest that ground may be: the
-- cosine of its lean. More is a wall, which the arm has stopped at.
local GROUND_MARGIN = 0.25
local STEEPEST_GROUND = 0.3
-- How fast a pulled-in arm eases back out, per second.
local OCCLUSION_RECOVERY = 8
-- How see-through the blocker between head and eye becomes.
local OCCLUSION_FADE = 0.6
-- The eye's distance from the head, before portal scale, at which the body
-- starts to fade and at which it is gone.
local BODY_FADE_START = 2
local BODY_FADE_END = 0.5
-- Casts per frame before the arm stops looking past ignorable parts.
local OCCLUSION_CASTS = 16
-- The tag a part wears to be looked straight through.
local IGNORE_TAG = "IgnorePoppercam"
-- From this much Transparency on, a part hides nothing and the arm passes it.
local SEE_THROUGH = 0.25
-- Radians per pixel of a one-finger touch drag.
local TOUCH_RADIANS_PER_PIXEL = 0.006

-- How fast the orbit follows the way up, in radians per second: a share of what is
-- left each second, between a slowest and a fastest. As fast as the body turns.
local RIGHTING_SHARE = 8
local LEAST_RIGHTING = 0.5
local MOST_RIGHTING = 7
-- A tilt smaller than this, in radians, is none.
local LEAST_TILT = 1e-4

type Mode = "Classic" | "FirstPerson" | "ShiftLock"

local enabled = false
local shiftLock = false
-- Orbit angles in radians, relative to `basis`.
local yaw = 0
local pitch = -0.3
-- The player's zoom, in metres before portal scale.
local distance = DEFAULT_DISTANCE
-- The arm actually used, after occlusion, before portal scale.
local arm = DEFAULT_DISTANCE
-- The axes the orbit turns about, carried by portals and by the way up; rotation only.
local basis = CFrame.identity
-- Whether `basis` stands along the subject's way up. In a level world it keeps what the
-- last portal gave it.
local followsUp = false
local subjectRoot: BasePart? = nil
-- The humanoid `followLocalCharacter` last made the subject, and whether any
-- subject has been followed yet. The first character this module picks itself
-- starts behind it; a subject the camera arrived with (a `CameraContinuation`)
-- continues from the camera's pose, and later ones keep its heading and zoom.
local autoSubject: Instance? = nil
local followedBefore = false
local seenSerial = 0
local seenFrame = CFrame.identity
local scale = 1
local fadedPart: BasePart? = nil
-- The parts of the subject's own body faded for an eye close to it, and by how much.
local fadedBody: { BasePart } = {}
local bodyFade = 0
local lockedPointer = false
local sentFacing = false
-- The fingers that landed on no GUI, in the order they did: one of them turns
-- the camera and two zoom it. And the turn made since the last frame.
local touches: { InputObject } = {}
local touchTurn = Vector2.new()
-- The zoom distance and the gap between the two fingers when the current pinch
-- began, or nil when none is.
local pinchFrom: number? = nil
local pinchGap = 0

local function localPlayer(): Player?
	return Players.LocalPlayer :: Player?
end

local function settings(): (number, number, boolean, boolean)
	local player = localPlayer()
	if player == nil then
		return 0.5, 400, false, true
	end
	local low = math.max(player.CameraMinZoomDistance, 0)
	local high = math.max(player.CameraMaxZoomDistance, low)
	return low, high, player.CameraMode == Enum.CameraMode.LockFirstPerson, player.DevEnableMouseLock
end

local function currentCamera(): Camera?
	return workspace.CurrentCamera :: Camera?
end

-- Keeps an automatic camera on the local player's active character.
local function followLocalCharacter(camera: Camera)
	if not camera.CameraSubjectAutomatic then
		return
	end
	local player = localPlayer()
	local character = if player then player.Character else nil
	local humanoid = if character then character:FindFirstChildOfClass("Humanoid") else nil
	if camera.CameraSubject ~= humanoid then
		camera.CameraSubject = humanoid
		autoSubject = humanoid
		-- Writing the subject marks it explicit; this module is the automatic rule.
		camera.CameraSubjectAutomatic = true
	end
end

local function rootOf(subject: Instance?): BasePart?
	if subject == nil then
		return nil
	end
	if subject:IsA("Humanoid") then
		return (subject :: Humanoid).RootPart :: BasePart?
	end
	if subject:IsA("BasePart") then
		return subject :: BasePart
	end
	return nil
end

local function clearFade()
	if fadedPart ~= nil then
		-- The part may have been destroyed since it was faded.
		local part = fadedPart
		pcall(function()
			part:SetLocalTransparency(0)
		end)
		fadedPart = nil
	end
end

-- Fades `character`'s parts by `amount`, and whatever was faded before back in.
local function fadeBody(character: Instance?, amount: number)
	if amount == 0 and bodyFade == 0 then
		return
	end
	for _, part in fadedBody do
		if amount == 0 or character == nil or not part:IsDescendantOf(character) then
			-- The part may have been destroyed since it was faded.
			pcall(function()
				part:SetLocalTransparency(0)
			end)
		end
	end
	table.clear(fadedBody)
	bodyFade = if character == nil then 0 else amount
	if character == nil or amount == 0 then
		return
	end
	for _, child in character:GetChildren() do
		if child:IsA("Tool") then
			continue
		end
		if child:IsA("BasePart") then
			(child :: BasePart):SetLocalTransparency(amount)
			table.insert(fadedBody, child :: BasePart)
		end
		for _, part in child:GetDescendants() do
			if part:IsA("BasePart") then
				(part :: BasePart):SetLocalTransparency(amount)
				table.insert(fadedBody, part :: BasePart)
			end
		end
	end
end

local function setPointerLocked(locked: boolean)
	if locked then
		UserInputService.MouseBehavior = Enum.MouseBehavior.LockCenter
		lockedPointer = true
	elseif lockedPointer then
		UserInputService.MouseBehavior = Enum.MouseBehavior.Default
		lockedPointer = false
	end
end

local function setFacing(direction: Vector3)
	local player = localPlayer()
	if player == nil then
		return
	end
	if direction.Magnitude > 0 then
		player:SetFacingDirection(direction)
		sentFacing = true
	elseif sentFacing then
		player:SetFacingDirection(Vector3.zero)
		sentFacing = false
	end
end

-- Turns the orbit on towards the way up of `root`, all of it when `delta` is nil.
local function followUp(root: BasePart, delta: number?)
	local up = root:GetGravityUp()
	if not followsUp and up == Vector3.yAxis then
		return
	end
	followsUp = true
	local own = basis.UpVector
	local across = own:Cross(up)
	local side = across.Magnitude
	local angle = math.atan2(side, own:Dot(up))
	if angle > LEAST_TILT then
		-- Upside down there is no shortest way: the picture rolls and looks on.
		local axis = if side > 1e-3 then across.Unit else (basis * CFrame.Angles(0, yaw, 0)).LookVector
		local most = if delta == nil
			then angle
			else math.clamp(RIGHTING_SHARE * angle, LEAST_RIGHTING, MOST_RIGHTING) * delta
		basis = (CFrame.fromAxisAngle(axis, math.min(angle, most)) * basis).Rotation
	elseif up == Vector3.yAxis then
		-- Level again: what is left of `basis` is a heading.
		local ahead = basis.LookVector
		yaw += math.atan2(-ahead.X, -ahead.Z)
		basis = CFrame.identity
		followsUp = false
	end
end

-- Starts following a new root, looking the way the camera looks now. A camera
-- carried in from another world takes its zoom from its pose; after the first
-- subject the zoom is the player's own, since a respawn can be any distance
-- from where the last body fell. A `fresh` start, or a carried camera too far
-- away, starts behind the root instead.
local function adopt(camera: Camera, root: BasePart, focus: Vector3, fresh: boolean)
	subjectRoot = root
	local serial, frame, crossed = root:GetPortalTransit()
	seenSerial = serial
	seenFrame = frame.Rotation
	scale = crossed
	basis = CFrame.identity
	followsUp = false
	followUp(root, nil)
	clearFade()
	local low, high = settings()
	local offset = camera.CFrame.Position - focus
	if followedBefore or (not fresh and offset.Magnitude <= ADOPT_DISTANCE * scale) then
		local look = basis:VectorToObjectSpace(camera.CFrame.LookVector)
		yaw = math.atan2(-look.X, -look.Z)
		pitch = math.clamp(math.asin(math.clamp(look.Y, -1, 1)), -PITCH_LIMIT, PITCH_LIMIT)
		distance = math.clamp(if followedBefore then distance else offset.Magnitude / scale, low, high)
	else
		local look = basis:VectorToObjectSpace(root.CFrame.LookVector)
		yaw = math.atan2(-look.X, -look.Z)
		pitch = -0.3
		distance = math.clamp(DEFAULT_DISTANCE, low, high)
	end
	arm = distance
end

-- Turns the orbit by any portal crossings the root made since the last frame.
local function followTransit(root: BasePart)
	local serial, frame, crossed = root:GetPortalTransit()
	if serial == seenSerial then
		return
	end
	local through = frame.Rotation * seenFrame:Inverse()
	basis = (through * basis).Rotation
	seenSerial = serial
	seenFrame = frame.Rotation
	scale = crossed
end

-- What looks for blockers and for the ground goes through the subject itself. Stepping out of each
-- of its parts instead would begin a cast below the ground, where a foot is a little in it.
local passSubject = RaycastParams.new()
local passed: Instance? = nil

local function past(character: Instance?): RaycastParams
	if character ~= passed then
		passed = character
		passSubject.FilterDescendantsInstances = if character ~= nil then { character } else {}
	end
	return passSubject
end

-- Whether the arm looks through `part`: the subject, any player's character,
-- anything tagged IgnorePoppercam, and what is see-through or does not collide.
local function isIgnored(part: Instance, character: Instance?): boolean
	if character ~= nil and part:IsDescendantOf(character) then
		return true
	end
	if part:HasTag(IGNORE_TAG) then
		return true
	end
	if part:IsA("BasePart") then
		local base = part :: BasePart
		if not base.CanCollide or base.Transparency >= SEE_THROUGH then
			return true
		end
	end
	for _, player in Players:GetPlayers() do
		local other = (player :: Player).Character
		if other ~= nil and part:IsDescendantOf(other) then
			return true
		end
	end
	return false
end

-- How far along a unit `direction` from `at` the ray leaves `part`'s box. A
-- cast that starts inside a part hits it at once, so stepping past an ignored
-- part means stepping out of it.
local function exitAlong(part: BasePart, at: Vector3, direction: Vector3): number
	local origin = part.CFrame:PointToObjectSpace(at)
	local along = part.CFrame:VectorToObjectSpace(direction)
	local half = part.Size / 2
	local function slab(o: number, d: number, h: number): number
		if d > 1e-6 then
			return (h - o) / d
		elseif d < -1e-6 then
			return (-h - o) / d
		end
		return math.huge
	end
	local exit = math.min(slab(origin.X, along.X, half.X), slab(origin.Y, along.Y, half.Y), slab(origin.Z, along.Z, half.Z))
	return math.max(exit, 0)
end

-- How far along a unit `direction` from `from` the arm may reach, at most
-- `length`, and the first blocker. Parts `isIgnored` names are looked through.
local function clearReach(from: Vector3, direction: Vector3, length: number, character: Instance?): (number, BasePart?)
	local travelled = 0
	for _ = 1, OCCLUSION_CASTS do
		local remaining = length - travelled
		if remaining <= 0 then
			return length, nil
		end
		local origin = from + direction * travelled
		local hit = workspace:Raycast(origin, direction * remaining, past(character))
		if hit == nil then
			return length, nil
		end
		local reached = travelled + hit.Distance
		local part = if hit.Instance:IsA("BasePart") then hit.Instance :: BasePart else nil
		if not isIgnored(hit.Instance, character) then
			return math.max(reached - OCCLUSION_MARGIN * scale, 0), part
		end
		if part == nil then
			return length, nil
		end
		travelled = reached + exitAlong(part, from + direction * reached, direction) + 0.01
	end
	return length, nil
end

-- How far along `direction` from `from` the arm may reach, at most `length`,
-- and the first blocker, following the arm through a wormhole mouth: the near
-- piece is cast to the mouth, and the far piece on from the far mouth, in the
-- far world when the mouth leads to another one. The reach counts the throat,
-- so it is the arm length that puts the eye there.
local function armReach(from: Vector3, direction: Vector3, length: number, character: Instance?): (number, BasePart?)
	local arm = workspace:GetWormholeArm(from, direction * length)
	if arm == nil then
		return clearReach(from, direction, length, character)
	end
	local near, nearBlocker = clearReach(from, direction, arm.EntryDistance, character)
	if nearBlocker ~= nil then
		return near, nearBlocker
	end
	local exitPosition, exitDirection, exitLength = arm.ExitPosition, arm.ExitDirection, arm.ExitLength
	if not arm.Exits or exitPosition == nil or exitDirection == nil or exitLength == nil then
		-- The arm ends inside the throat, where nothing collides.
		return length, nil
	end
	local throat = math.max(length - arm.EntryDistance - exitLength, 0)
	if arm.ExitWorld ~= nil then
		-- The far piece is in another world. The host casts it there a frame
		-- behind; nothing there can be faded from here.
		local farDistance = arm.FarDistance
		if farDistance == nil then
			return length, nil
		end
		return arm.EntryDistance + throat + math.max(farDistance - OCCLUSION_MARGIN * scale, 0), nil
	end
	local far, farBlocker = clearReach(exitPosition, exitDirection, exitLength, character)
	if farBlocker == nil then
		return length, nil
	end
	return arm.EntryDistance + throat + far, farBlocker
end

-- `eye` lifted off the ground it is close over. An arm that comes in flat stops with its eye
-- hardly over the ground, so its own margin does not do that.
local function overGround(eye: Vector3, up: Vector3, character: Instance?): Vector3
	local margin = GROUND_MARGIN * scale
<<<<<<< /home/declan/.cache/planets/lanes/eye/src/mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CameraController.luau
	local hit = workspace:Raycast(eye, up * (-margin / STEEPEST_GROUND), past(character))
=======
	local hit = workspace:Raycast(eye, up * (-margin / STEEPEST_GROUND))
>>>>>>> /home/declan/.cache/planets/lanes/eye/tmp/theirs
	if hit == nil or isIgnored(hit.Instance, character) then
		return eye
	end
	local level = hit.Normal:Dot(up)
	if level < STEEPEST_GROUND then
		return eye
	end
	return eye + up * math.max(margin / level - hit.Distance, 0)
end

local function pointerTurn(): Vector2
	local turning = UserInputService.MouseBehavior ~= Enum.MouseBehavior.Default
		or UserInputService:IsMouseButtonPressed(Enum.UserInputType.MouseButton2)
	if not turning then
		return Vector2.new()
	end
	return (InputActionService:GetActionValue("PointerLook") :: Vector2) * UserInputService.MouseDeltaSensitivity
end

local function step(delta: number)
	local camera = currentCamera()
	if camera == nil then
		return
	end
	local cameraType = camera.CameraType
	if cameraType ~= Enum.CameraType.Custom and cameraType ~= Enum.CameraType.Follow then
		setPointerLocked(false)
		setFacing(Vector3.zero)
		clearFade()
		fadeBody(nil, 0)
		return
	end

	followLocalCharacter(camera)
	local subject = camera.CameraSubject
	local root = rootOf(subject)
	if root == nil then
		setFacing(Vector3.zero)
		clearFade()
		fadeBody(nil, 0)
		return
	end
	local drawn = root:GetRenderCFrame()
	if root ~= subjectRoot then
		local _, _, crossed = root:GetPortalTransit()
		local fresh = not followedBefore and subject == autoSubject
		adopt(camera, root, drawn.Position + drawn.UpVector * HEAD_HEIGHT * crossed, fresh)
		followedBefore = true
	else
		followTransit(root)
		followUp(root, delta)
	end

	local low, high, lockFirstPerson, mouseLockAllowed = settings()
	if not mouseLockAllowed then
		shiftLock = false
	end

	-- Turning.
	local turn = pointerTurn()
	yaw -= turn.X * RADIANS_PER_PIXEL
	pitch -= turn.Y * RADIANS_PER_PIXEL
	yaw -= touchTurn.X * TOUCH_RADIANS_PER_PIXEL
	pitch -= touchTurn.Y * TOUCH_RADIANS_PER_PIXEL
	touchTurn = Vector2.new()
	local steer = InputActionService:GetActionValue("Look") :: Vector2
	yaw -= steer.X * STICK_TURN_SPEED * delta
	pitch += steer.Y * STICK_TURN_SPEED * delta
	pitch = math.clamp(pitch, -PITCH_LIMIT, PITCH_LIMIT)

	-- Zoom.
	local notches = InputActionService:GetActionValue("ZoomStep") :: number
	if notches ~= 0 then
		distance -= notches * math.max(distance * WHEEL_ZOOM_FRACTION, WHEEL_ZOOM_FLOOR)
	end
	distance -= (InputActionService:GetActionValue("Zoom") :: number) * KEY_ZOOM_SPEED * delta
	distance = math.clamp(distance, low, high)
	local firstPerson = lockFirstPerson or distance <= low + FIRST_PERSON_TOLERANCE

	local orientation = basis * CFrame.Angles(0, yaw, 0) * CFrame.Angles(pitch, 0, 0)
	local look = orientation.LookVector
	local up = basis.UpVector
	local focus = drawn.Position + drawn.UpVector * HEAD_HEIGHT * scale

	local eye: Vector3 = focus
	if firstPerson then
		arm = 0
		clearFade()
		fadeBody(nil, 0)
	else
		local wanted = distance * scale
		local character: Instance? = if subject ~= nil and subject:IsA("Humanoid") then subject.Parent else root
		local reach, blocker = armReach(focus, -look, wanted, character)
		if reach < arm * scale then
			arm = reach / scale
		else
			arm += (reach / scale - arm) * (1 - math.exp(-OCCLUSION_RECOVERY * delta))
		end
		if blocker ~= fadedPart then
			clearFade()
			if blocker ~= nil then
				blocker:SetLocalTransparency(OCCLUSION_FADE)
				fadedPart = blocker
			end
		end
		eye = focus - look * arm * scale
		if shiftLock then
			eye += orientation.RightVector * SHOULDER_OFFSET * scale
		end
		eye = overGround(eye, up, character)
		if character ~= nil and character ~= root :: Instance then
			local near = (eye - focus).Magnitude / scale
			fadeBody(character, math.clamp((BODY_FADE_START - near) / (BODY_FADE_START - BODY_FADE_END), 0, 1))
		end
	end

	camera.CFrame = CFrame.new(eye) * orientation.Rotation

	local turnsBody = firstPerson or shiftLock
	setPointerLocked(turnsBody)
	if turnsBody then
		local flat = look - up * look:Dot(up)
		setFacing(if flat.Magnitude > 1e-4 then flat.Unit else Vector3.zero)
	else
		setFacing(Vector3.zero)
	end
end

local connections: { RBXScriptConnection } = {}

local function onShiftLock()
	local _, _, _, allowed = settings()
	if allowed then
		shiftLock = not shiftLock
	end
end

-- The camera's fingers: the free ones the controls did not take.
local function cameraTouches(): { InputObject }
	local free = {}
	for _, touch in touches do
		if not ControlModule:OwnsTouch(touch) then
			table.insert(free, touch)
		end
	end
	return free
end

local function touchGap(first: InputObject, second: InputObject): number
	local apart = first.Position - second.Position
	return Vector2.new(apart.X, apart.Y).Magnitude
end

local function onTouchStarted(input: InputObject, processed: boolean)
	if not processed then
		table.insert(touches, input)
		pinchFrom = nil
	end
end

-- One finger turns. Two spreading zoom in, and pinching zooms out.
local function onTouchMoved(input: InputObject, _processed: boolean)
	local free = cameraTouches()
	if input ~= free[1] and input ~= free[2] then
		return
	end
	if #free == 1 then
		touchTurn += Vector2.new(input.Delta.X, input.Delta.Y)
		return
	end
	local gap = touchGap(free[1], free[2])
	if pinchFrom == nil then
		-- The gap before this motion, so the first move zooms as well.
		local other = if input == free[1] then free[2] else free[1]
		local before = input.Position - input.Delta - other.Position
		pinchGap = math.max(Vector2.new(before.X, before.Y).Magnitude, 1)
		pinchFrom = distance
	end
	if gap >= 1 then
		local low, high = settings()
		distance = math.clamp((pinchFrom :: number) * pinchGap / gap, low, high)
	end
end

local function onTouchEnded(input: InputObject, _processed: boolean)
	local at = table.find(touches, input)
	if at ~= nil then
		table.remove(touches, at)
		pinchFrom = nil
	end
end

-- Starts placing the camera.
function CameraController:Enable()
	if enabled then
		return
	end
	enabled = true
	subjectRoot = nil
	RunService:BindToRenderStep("CameraController", Enum.RenderPriority.Camera, step)
	table.insert(connections, InputActionService:GetActionSignal("ShiftLock", "Performed"):Connect(onShiftLock))
	table.insert(connections, UserInputService.TouchStarted:Connect(onTouchStarted))
	table.insert(connections, UserInputService.TouchMoved:Connect(onTouchMoved))
	table.insert(connections, UserInputService.TouchEnded:Connect(onTouchEnded))
end

-- Stops placing the camera and leaves it where it is.
function CameraController:Disable()
	if not enabled then
		return
	end
	enabled = false
	RunService:UnbindFromRenderStep("CameraController")
	for _, connection in connections do
		connection:Disconnect()
	end
	table.clear(connections)
	table.clear(touches)
	touchTurn = Vector2.new()
	pinchFrom = nil
	setPointerLocked(false)
	setFacing(Vector3.zero)
	clearFade()
	fadeBody(nil, 0)
end

-- `Enable` or `Disable` by flag.
function CameraController:SetEnabled(on: boolean)
	if on then
		CameraController:Enable()
	else
		CameraController:Disable()
	end
end

-- Whether the module is placing the camera.
function CameraController:IsEnabled(): boolean
	return enabled
end

-- "FirstPerson", "ShiftLock" or "Classic", by what the camera is doing.
function CameraController:GetMode(): Mode
	local low, _, lockFirstPerson = settings()
	if lockFirstPerson or distance <= low + FIRST_PERSON_TOLERANCE then
		return "FirstPerson"
	end
	return if shiftLock then "ShiftLock" else "Classic"
end

-- Switches mode: "FirstPerson" zooms to the minimum, "ShiftLock" turns shift lock
-- on (when the player allows it), "Classic" turns it off and zooms out of first
-- person.
function CameraController:SetMode(mode: Mode)
	local low, high, _, allowed = settings()
	if mode == "FirstPerson" then
		distance = low
	elseif mode == "ShiftLock" then
		shiftLock = allowed
		if distance <= low + FIRST_PERSON_TOLERANCE then
			distance = math.clamp(DEFAULT_DISTANCE, low, high)
		end
	else
		shiftLock = false
		if distance <= low + FIRST_PERSON_TOLERANCE then
			distance = math.clamp(DEFAULT_DISTANCE, low, high)
		end
	end
end

-- The zoom limits in force, from the local player.
function CameraController:GetZoomLimits(): (number, number)
	local low, high = settings()
	return low, high
end

return CameraController
