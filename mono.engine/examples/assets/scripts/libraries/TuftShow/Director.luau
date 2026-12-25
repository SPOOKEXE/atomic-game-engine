--!strict
-- Plays the film: one clock, one shot after the other with nothing between them, round and round.
--
-- Everything is moved on the simulation's tick and drawn between two ticks, camera and Tuft alike, so
-- they never shiver against each other. What jumps would be drawn half way for a few frames, so at a cut
-- nothing jumps: there are two Tufts and two cameras, and the one that was not in use takes its place in
-- the next shot.
--
-- Who draws the eye hears of it a tick late: the cameras' script listens to the tick before the film does, and a
-- changed attribute is told on the next one. So the film says where the eye will be a tick before it moves Tuft
-- there, and the cut, the camera, the skies and Tuft fall on one and the same tick.

local RunService = game:GetService("RunService")

local Actor = require(script.Parent.Actor)
local Looks = require(script.Parent.Looks)
local Stage = require(script.Parent.Stage)
local Title = require(script.Parent.Title)
local Types = require(script.Parent.Types)

local Director = {}

export type Scene = { Set: Types.SetModule, Shot: Types.Shot, Origin: CFrame, Score: Actor.Score }
-- A shot's place in the film. It has no scene as long as its set is not ready.
export type Place = { Id: number, Set: string, Scene: Scene? }
type Player = { Critter: Types.Critter, Bones: { Bone }, Worn: { [string]: boolean } }
export type Settings = {
	Start: number,
	At: number,
	Hold: boolean,
	-- Whether everything the first shot shows is made. The film stays black until then.
	Ready: () -> boolean,
	-- Called when the black goes and the film runs.
	Opened: () -> (),
}

local function smoothAlong(keys: { Types.CameraKey }, at: number, read: (Types.CameraKey) -> any): any
	local count = #keys
	local index = 1
	while index < count - 1 and keys[index + 1].At < at do
		index += 1
	end
	local a, b = keys[index], keys[index + 1]
	if b == nil then
		return read(a)
	end
	local span = math.max(b.At - a.At, 1e-4)
	local t = math.clamp((at - a.At) / span, 0, 1)
	local from, to = read(a), read(b)
	local slope = (to - from) / span
	-- Through each inner key at the mean pace of its two sides; the ends keep the pace they have.
	local function pace(near: Types.CameraKey?, key: Types.CameraKey, far: Types.CameraKey?): any
		if near == nil or far == nil then
			return slope
		end
		return (read(far) - read(near)) / math.max(far.At - near.At, 1e-4)
	end
	local leave, arrive = pace(keys[index - 1], a, b) * span, pace(a, b, keys[index + 2]) * span
	local t2 = t * t
	local t3 = t2 * t
	return from * (2 * t3 - 3 * t2 + 1) + leave * (t3 - 2 * t2 + t) + to * (3 * t2 - 2 * t3) + arrive * (t3 - t2)
end

-- What the hand that holds a camera does: slow, small, and never the same twice in one shot.
local function hand(shot: number, seconds: number): (Vector3, Vector3)
	local phase = shot * 12.9898
	local function sway(rate: number, offset: number): number
		return math.sin(seconds * rate + phase + offset) * 0.6 + math.sin(seconds * rate * 2.3 + phase * 1.7 + offset) * 0.4
	end
	return Vector3.new(sway(1.7, 0), sway(1.3, 2), sway(1.1, 4)) * 0.012, Vector3.new(sway(1.9, 1), sway(1.5, 3), sway(1.2, 5)) * math.rad(0.22)
end

local FOLLOW_WINDOW = 0.22

-- How far Tuft is from where the shot began, evened out over a moment so the camera does not hop with
-- every step and jump. That moment reaches over the ends of the shot, and there Tuft goes on in a straight line as
-- fast as it is at the end: standing still, the camera would lose speed just before every cut.
local END_PACE = 1 / 30
local function ride(score: Actor.Score, seconds: number, last: number): Vector3
	local start = Actor.Feet(score, 0)
	if start == nil then
		return Vector3.zero
	end
	local function place(at: number): Vector3
		return (Actor.Feet(score, at) :: CFrame).Position
	end
	-- A shot that is held stands at its end.
	local now = math.clamp(seconds, 0, last)
	local sum = Vector3.zero
	for step = -2, 2 do
		local at = now + step * FOLLOW_WINDOW / 2
		local edge = math.clamp(at, 0, last)
		sum += place(edge)
		if at ~= edge then
			local inside = if at < 0 then END_PACE else last - END_PACE
			sum += (place(edge) - place(inside)) * (math.abs(at - edge) / END_PACE)
		end
	end
	return sum / 5 - start.Position
end

-- The one field of view of a shot, half way between its narrowest and its widest key. The engine starts a
-- picture that is made from the frames before it over whenever the field of view changes, so a lens that zooms
-- would never have a calm one.
local function lensOf(keys: { Types.CameraKey }): number
	local low: number, high: number = keys[1].Fov, keys[1].Fov
	for _, key in keys do
		low = math.min(low, key.Fov)
		high = math.max(high, key.Fov)
	end
	return (low + high) / 2
end

-- The camera of a shot at a moment: where it is, its field of view and what is sharp. Where the keys zoom, the eye
-- goes nearer or farther instead, by as much as leaves what it looks at the same size.
function Director.Eye(scene: Scene, seconds: number): (CFrame, number, number?)
	local shot = scene.Shot
	local keys = shot.Keys
	local at = math.clamp(seconds / shot.Seconds, 0, 1)
	local eye: Vector3 = smoothAlong(keys, at, function(key) return key.Eye end)
	local aim: Vector3 = smoothAlong(keys, at, function(key) return key.Aim end)
	local wanted: number = smoothAlong(keys, at, function(key) return key.Fov end)
	local fov = lensOf(keys)
	local nearer = math.tan(math.rad(wanted) / 2) / math.tan(math.rad(fov) / 2)
	local farther = (eye - aim).Magnitude * (nearer - 1)
	eye = aim + (eye - aim) * nearer
	local roll: number = smoothAlong(keys, at, function(key) return key.Roll or 0 end)
	local focus: number? = nil
	if keys[1].Focus ~= nil then
		local sharp: number = smoothAlong(keys, at, function(key) return key.Focus or keys[1].Focus end)
		focus = sharp + farther
	end
	local follow = shot.Follow or 0
	if follow > 0 then
		local along = ride(scene.Score, seconds, shot.Seconds) * follow
		eye += along
		aim += along
	end
	local drift, turn = hand(shot.Id, seconds)
	local steady = shot.Handheld or 1
	local forward = aim - eye
	-- Looking straight down leaves no up to keep; the top of the picture is then ahead of the set.
	local up = if math.abs(forward.Unit.Y) > 0.999 then -Vector3.zAxis else Vector3.yAxis
	local frame = CFrame.lookAt(eye, aim, up)
		* CFrame.new(drift * steady)
		* CFrame.Angles(turn.X * steady, turn.Y * steady, turn.Z * steady - math.rad(roll))
	return scene.Origin * frame, fov, focus
end

-- The shots with the blur of speed, and for how many seconds the shutter is open in them. No camera of 60
-- pictures a second has one open so long: speed is meant to be seen.
local SHUTTER: { [number]: number } = { [11] = 0.045, [12] = 0.007, [13] = 0.03 }
-- What nothing blurs in, round Tuft: how far to each side of the middle, up and down, and how high the middle is
-- over the feet. Alone it hugs the body, or a round patch of ground would stand still with it.
local WITH_WING, ALONE = { 2.7, 2.7, 1.2 }, { 0.42, 0.5, 0.55 }

-- Sets the blur of a shot at a moment, for the eye that `Director.Eye` gives there.
function Director.Speed(scene: Scene, seconds: number, frame: CFrame)
	local shutter = SHUTTER[scene.Shot.Id]
	if shutter == nil then
		Looks.Speed(nil)
		return
	end
	-- From the shot's own line and not from the last frame, so the first frame after a cut has its blur too.
	local step = 1 / 60
	local from = math.clamp(seconds, 0, scene.Shot.Seconds - step)
	local before, after = Director.Eye(scene, from), Director.Eye(scene, from + step)
	-- How a thing that stands still moves before the lens.
	local moved = after:ToObjectSpace(before)
	local axis, angle = moved:ToAxisAngle()
	local share = shutter / step
	local travel = CFrame.fromAxisAngle(axis, angle * share) + moved.Position * share
	local feet = Actor.Feet(scene.Score, seconds)
	local wing = table.find(scene.Shot.Wear or {}, "Glider") ~= nil
	local kept: Looks.Kept? = nil
	if feet ~= nil then
		local egg = if wing then WITH_WING else ALONE
		kept = {
			At = frame:PointToObjectSpace((scene.Origin * feet).Position + Vector3.yAxis * egg[3]),
			Up = frame:VectorToObjectSpace(Vector3.yAxis),
			Radius = egg[1],
			Height = egg[2],
		}
	end
	Looks.Speed(travel, kept)
end

-- The film begins and ends in the dark: the lights come up on its first shot and go down under the title.
-- They belong to those two shots and not to the ends of the list, so a set that plays alone cuts hard.
local OPENING = 1
local LIGHTS_UP, LIGHTS_DOWN, DARK = 0.2, 1.5, 0.35

-- Ticks before the clock starts: at least, once all is ready, and at most.
local SETTLE, PATIENCE = 45, 1800

-- How much of the light is there, 0 to 1. The last of the title's shot is held in the dark, or the film would
-- begin again on the very frame that turned black.
local function lights(shot: Types.Shot, seconds: number): number
	if shot.Title ~= nil then
		return math.clamp((shot.Seconds - DARK - seconds) / LIGHTS_DOWN, 0, 1)
	elseif shot.Id == OPENING then
		return math.clamp(seconds / LIGHTS_UP, 0, 1)
	end
	return 1
end

local function dress(player: Player, wear: { string }?)
	local wanted: { [string]: boolean } = {}
	for _, item in wear or {} do
		wanted[item] = true
	end
	for item in player.Worn do
		if not wanted[item] then
			player.Critter.Wear(item, false)
		end
	end
	for item in wanted do
		if not player.Worn[item] then
			player.Critter.Wear(item, true)
		end
	end
	player.Worn = wanted
end

-- Starts the film. `film` is in the order of the shots and may change while it plays: sets become ready, or
-- turn out to be broken and lose their places. The shot it starts with must have its scene. `makeCritter` is
-- called twice, and `sets` has the set of every scene.
function Director.Play(
	film: { Place },
	makeCritter: (Instance) -> Types.Critter,
	sets: Stage.Stage,
	settings: Settings
)
	assert(#film > 0, "Tuft: there is no shot to play")

	-- Where the eye is, for `client/DemoCameras/Tuft.client.luau`: cameras belong to whoever looks.
	local eye = Instance.new("Configuration")
	eye.Name = "TuftEye"
	eye.Parent = workspace
	local cuts = 0
	local title = Title.new(workspace)

	local set = Instance.new("Folder")
	set.Name = "Tuft"
	set.Parent = workspace
	local wings = Instance.new("Folder")
	wings.Name = "TuftWaiting"
	wings.Parent = game:GetService("ReplicatedStorage")

	local players: { Player } = {}
	for index = 1, 2 do
		local critter = makeCritter(set)
		local bones: { Bone } = {}
		for _, part in critter.Model:GetDescendants() do
			if part:IsA("Bone") then
				table.insert(bones, part :: Bone)
			end
		end
		players[index] = { Critter = critter, Bones = bones, Worn = {} }
	end

	local place = film[1]
	for _, one in film do
		if one.Id <= settings.Start then
			place = one
		end
	end
	local scene = assert(place.Scene, `Tuft: the film cannot start with shot {place.Id}, its set is not there`)
	local clock = math.clamp(settings.At, 0, scene.Shot.Seconds)

	-- What comes after this shot, as far as is known now.
	local function following(): Place
		for _, one in film do
			if one.Id > place.Id then
				return one
			end
		end
		return film[1]
	end
	-- The set that was told to come in, if it was there to be told.
	local coming: string? = nil
	local function call(after: Place): string?
		coming = if settings.Hold then scene.Set.Name elseif after.Scene ~= nil then after.Set else nil
		return coming
	end
	local side = 1

	-- What `aim` said and `act` has not shown yet.
	type Picture = { Seconds: number, Cut: boolean, Frame: CFrame, Fov: number, Focus: number? }
	local ahead: Picture? = nil

	-- Says where the eye is in the next picture, and in which shot. `alive` goes on when the shot is held at its
	-- end, so that the hand with the camera never stands still.
	local function aim(seconds: number, alive: number, cut: boolean): Picture
		local shot = scene.Shot
		local frame, fov, focus = Director.Eye(scene, alive)
		eye:SetAttribute("Frame", frame)
		eye:SetAttribute("Fov", fov)
		if cut then
			local look = Looks.All[shot.Look]
			cuts += 1
			eye:SetAttribute("Near", look.Near or 0.1)
			eye:SetAttribute("Far", look.Far or 2000)
			eye:SetAttribute("Cut", cuts)
			-- For sets, tests and tools: how many shots a round has, and which one this is.
			workspace:SetAttribute("TuftShots", #film)
			workspace:SetAttribute("TuftShot", shot.Id)
			workspace:SetAttribute("TuftSet", scene.Set.Name)
		end
		return { Seconds = seconds, Cut = cut, Frame = frame, Fov = fov, Focus = focus }
	end

	-- Makes everything but the camera look as in that picture.
	local function act(picture: Picture)
		local shot, player = scene.Shot, players[side]
		local look = Looks.All[shot.Look]
		local seconds, frame, fov, focus = picture.Seconds, picture.Frame, picture.Fov, picture.Focus
		if picture.Cut then
			dress(player, shot.Wear)
			player.Critter.Model.Parent = if #shot.Cues > 0 then set else wings
			players[3 - side].Critter.Model.Parent = wings
			Looks.Wear(look)
			sets.Cut(scene.Set.Name, call(following()), shot.Seconds - seconds)
			print(`Tuft: shot {shot.Id}, {scene.Set.Name}`)
		end
		if scene.Set.Step ~= nil then
			scene.Set.Step(shot.Id, seconds)
		end
		local lens = player.Critter.Lens
		if lens ~= nil then
			lens(fov)
		end
		Actor.Play(scene.Score, player.Critter, player.Bones, seconds, frame.Position)
		Looks.See(look, frame)
		Looks.Focus(look, focus)
		Director.Speed(scene, seconds, frame)
		Looks.Fade(lights(shot, seconds))
		if shot.Title ~= nil then
			title.Show(frame, fov, seconds - shot.Title)
		else
			title.Hide()
		end
	end

	-- Both at once, while the film stands still.
	local function show(seconds: number, alive: number, cut: boolean)
		act(aim(seconds, alive, cut))
	end

	show(clock, clock, true)
	-- While things are being made the eye looks into the empty sky: a picture nobody sees should cost nothing.
	local function away()
		cuts += 1
		eye:SetAttribute("Frame", CFrame.new(0, 3000, 0) * CFrame.Angles(math.pi / 2, 0, 0))
		eye:SetAttribute("Cut", cuts)
	end
	local gone = not settings.Hold and not settings.Ready()
	if gone then
		away()
	end
	-- The first pictures come while shaders, meshes and surfaces are still being made, and each of those holds
	-- up a frame. The screen is black meanwhile: the viewer's script waits for `Open`. A film that is held for
	-- one picture shows what there is.
	local waited, settled, held = 0, 0, 0
	local open = settings.Hold
	eye:SetAttribute("Open", open)
	RunService.Heartbeat:Connect(function(delta: number)
		if settings.Hold then
			return
		end
		if not open then
			waited += 1
			local ready = settings.Ready()
			settled = if ready then settled + 1 else 0
			if gone and (ready or waited > PATIENCE - SETTLE) then
				-- Back to the first shot, still behind the black, for the shaders and shadows it needs.
				gone = false
				show(clock, clock, false)
				cuts += 1
				eye:SetAttribute("Cut", cuts)
			end
			if waited > PATIENCE then
				warn("Tuft: the film begins though not everything is made yet")
			elseif settled < SETTLE then
				return
			end
			open = true
			eye:SetAttribute("Open", true)
			settings.Opened()
			return
		end
		if ahead ~= nil then
			act(ahead)
		end
		sets.Step(delta)
		local after = following()
		local rest = scene.Shot.Seconds - clock
		if after.Scene ~= nil and coming ~= after.Set then
			-- Its set became ready while this shot plays, or is waited for: then it still takes a second to come in.
			sets.Next(scene.Set.Name, call(after) :: string, math.max(rest, 1))
		end
		clock += delta
		if clock < scene.Shot.Seconds then
			ahead = aim(clock, clock, false)
			return
		end
		local there = after.Scene ~= nil and (after.Set == scene.Set.Name or (coming == after.Set and sets.Stood() >= Stage.Warm))
		if not there then
			-- Rather a longer shot than a set that is half there.
			if held == 0 then
				print(`Tuft: shot {place.Id} waits for {after.Set}`)
			end
			held += delta
			ahead = aim(scene.Shot.Seconds, clock, false)
			return
		end
		if held > 0 then
			print(string.format("Tuft: shot %g was held for %.1f s", place.Id, held))
		end
		-- What is over belongs to the next shot, unless this one stood still.
		clock = if held > 0 then 0 else clock - scene.Shot.Seconds
		held = 0
		place, scene = after, after.Scene :: Scene
		side = 3 - side
		ahead = aim(clock, clock, true)
	end)
end

return Director
