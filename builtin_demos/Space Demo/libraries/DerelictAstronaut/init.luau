--!strict
-- The astronaut of the Derelict film: one skinned figure in a worn pressure suit, 1.9 m tall in its
-- boots, built in Luau, with a clip for each shot it is in.
--
--	local figure = Astronaut.new(workspace)
--	figure:Pose("PullModule", seconds, hips)   -- one exact moment; the same call gives the same pose
--	figure:Hold("Photo", photoPart)            -- a part in the right hand; "LeftPhoto" in the left
--
--	figure:Finish(breathe)                     -- before a clip in `figure.Unfinished`, see there
--
-- THE FRAME IS WHERE THE HIPS ARE. The figure looks along its -Z and the floor is 0.97 under it. A
-- cue that walks or glides moves the frame; the clip moves only the body about it.
--
-- WHERE HANDS GO. A clip that touches something has a place for it, below in the frame of the hips
-- (right, up, back). Build to those, or say where the thing stands in your set, once, in the world:
--
--	Astronaut.Places("PullModule", { Handle = handle.CFrame })
--
-- For a thing that moves by itself, give a function that says where it is at a second of the clip:
--
--	Astronaut.Places("GuideCrate", { Crate = function(seconds) return ... end })
--
-- The hand then stays on that place while the hips move. Shoulders are at (+-0.2, 0.43, 0) and an
-- arm reaches 0.56 from there. A bar place is the middle of the grip: X along the bar, +Y out of the
-- back of the hand, -Z where the knuckles point. A flat place has +Y out of the back of the hand and
-- -Z where the fingers point. Rails and handles are 40 to 48 mm thick, sticks 38 mm.
--
-- clip        length  stands, moves and touches
-- Stand         any   both feet down, nothing to do
-- Float         any   adrift, turns a little, arms and legs loose
-- Tether        5 s   adrift; right hand on a line. Line (0.13, 0.20, -0.45), a bar along the line.
--                     The line is tied at `figure:At("Tether")`. Pulls at 1.1 s, comes after to 3 s.
-- Scout         5 s   adrift; the left fist holds the own safety line by the hip, at
--                     `figure:At("Line")`, X along it. Lead a line from "Tether" through there. The
--                     right hand shades the visor from 1.2 s, and points ahead from 3.8 s.
-- Signal       10 s   the same line; the right arm goes up by 1.3 s, waves twice and is half down
--                     and still from 5 s on.
--                     In both the lamps on helmet and pack burn.
-- GripRail      5 s   feet down; the right hand takes Rail (0.40, 0.10, -0.44), a bar across, by
--                     1.0 s; from 2.2 s the head goes up to about 25 degrees.
-- Fly           5 s   seated, seat under the hips, boots 0.5 under and 0.5 ahead of them; LeftStick
--                     and RightStick (+-0.37, 0.25, -0.53), upright grips. `Astronaut.Stick(clip,
--                     side, seconds)` is the tilt of a stick about a foot 0.12 under the grip.
-- FlyLean       5 s   the same, and leans to the glass from 0.5 to 2.6 s.
-- CatchPhoto    5 s   adrift; Photo (0.10, 0.47, -0.62) is the middle of the picture as it hangs in
--                     the air, 0.2 wide and 0.14 high, one side on +Z. Taken by a corner at
--                     1.95 s from below, thumb on the side away from the astronaut. At
--                     3.0 s it is held off to the right and turned to the left, so that the eyes and a
--                     lens before the left shoulder both see that side; turned over by 4.4 s. The hips glide 0.25 ahead and 0.1 down to
--                     it. Hold it as "Photo" from the start: the clip moves it all the way.
-- PushOff      3.3 s  adrift; left palm on Wall (-0.40, 0.12, 0.05), a flat place. Push from 0.6 s;
--                     move the frame 3 to 5 m from there on.
-- PullModule   6.7 s  feet down; right hand on Handle (0.10, 0.30, -0.56), a bar across whose +Z is
--                     the way out, in a fist from above; left palm on Brace (-0.29, 0.47, -0.59), flat on
--                     the wall until 2.0 s. From 2.95 s on it holds the upper edge of the box's front,
--                     0.235 to the left of the handle's middle and 0.17 over it, and stays there. The
--                     handle is `Astronaut.Pulled(seconds)` metres out: 0.02 at 1.9 s, 0.13 by 3.3 s,
--                     0.34 at 4.9 s.
-- TorchWalk    6.7 s  walks at 0.54 m/s; the torch in the right hand lights Pod (1.5, 0.15, -2.4) from
--                     0.7 to 3.8 s and then Door (0.1, 0.35, -7). Torch and light are the figure's own.
-- GuideCrate    5 s   feet down; left hand on Rail (-0.36, 0.10, -0.20), a bar along, held
--                     0.08 further back with the thumb ahead; right palm on the end of a crate 1.2
--                     long, from 0.9 to 3.35 s. Crate (0.12, 0.33, -1.10) is the middle of the
--                     crate, -Z the way it is pushed, and `Astronaut.Crate(seconds)` how it goes on
--                     from there. Give the place as a function if yours goes another way.
-- SteadyCrate   5 s   feet down, at the end of a hanging crate 1.2 long and 0.84 wide. Crate
--                     (0, 0.43, -1.12) is its middle with that end on +Z, given as a function if it
--                     drifts. Leans on that end with both palms, the left from the start and the
--                     right from 0.9 s, and the left foot 0.42 behind the hips. It goes along with the
--                     end in sidesteps, so it may drift up to 0.4 to either side and must stay as far
--                     ahead.
-- RailWalk      5 s   walks in magnet boots at 0.72 m/s, turned to what lies on the right; the right
--                     hand runs along Rail (0.37, 0.06), a bar along the way at any point of it.
-- FitChip      6.6 s  stands at a bench; Slot (0.03, 0.17, -0.47) is where the chip ends, in the head
--                     of a robot; left hand on Steady (-0.17, 0.13, -0.45), flat on the robot's side with
--                     the fingers turned 35 degrees to the right of its -Z.
--                     The chip is 36 mm wide between finger and thumb, in at 2.65 s, pressed and let
--                     go at 4.0 s; hands are back at 5.9 s. Hold it as "Chip" from the start.
-- ReadWrist     5 s   feet down; the left forearm comes up before the visor by 1.4 s with its glass
--                     square to the eyes. The right index comes up from below at 1.9 s, presses the
--                     red key at 2.5 s, the page changes and the hand clears it.
--
-- Times past the length are fine: the figure stays alive in its last pose. Walks go on for ever. A
-- walk whose frame goes at another pace than the one given here slides on its feet.

local Clips = require(script.Clips)
local Figure = require(script.Figure)
local Gear = require(script.Gear)
local Rig = require(script.Rig)
local Screen = require(script.Screen)
local Suit = require(script.Suit)

local Lighting = game:GetService("Lighting")

local Astronaut = {}
Astronaut.__index = Astronaut

type Held = { Part: BasePart, Side: Rig.Side }
type State = {
	Model: Model,
	-- Metres the worst hand or boot fell short of its place in the last pose. For whoever builds a
	-- set to print: over 0.01 a place is out of reach, and nothing else says so.
	Missed: number,
	-- The clips a lens comes so close in that they want a finer left sleeve. `Finish` makes it, and is
	-- some ticks of work; until then these clips play with the plain one.
	Unfinished: { [string]: boolean },
	-- The figure, and once it is made the one with the fine left sleeve. One of them is shown.
	_bodies: { Body },
	-- What the shader of the suit was told, for a body that comes later.
	_told: { [string]: any },
	_close: boolean,
	_torch: MeshPart,
	_glass: Material,
	_lights: { SpotLight },
	_solved: Rig.Solved,
	_held: { [string]: Held },
	_frame: CFrame,
	_page: number,
	_lit: number,
	_lamps: number,
	_painted: number,
	_room: Clips.Mirrored?,
	_near: number,
}
export type Astronaut = typeof(setmetatable({} :: State, Astronaut))

type Body = { Part: SkinnedMeshPart, Suit: Material, Bones: { Bone } }

local placed: { [string]: Clips.Places } = {}
local screen: string? = nil

local function Find(clip: string): Clips.Clip
	local found = Clips.All[clip]
	if not found then
		error(`the astronaut has no clip "{clip}"`, 3)
	end
	return found
end

-- Tells a clip where things stand in the world, for every astronaut and from now on. Names left out
-- keep their place on the body; nil for `places` forgets them all.
function Astronaut.Places(clip: string, places: Clips.Places?)
	local known = Find(clip).Places
	for name in places or {} do
		assert(known[name], `the clip "{clip}" has no place "{name}"`)
	end
	placed[clip] = places or {}
end

-- The tilt of a flight stick, for `Fly` and `FlyLean`.
Astronaut.Stick = Clips.Stick
-- Metres the handle of `PullModule` has come out.
Astronaut.Pulled = Clips.Pulled
-- Metres the crate of `GuideCrate` has gone on, and how it stands from its place at rest.
Astronaut.Pushed = Clips.Pushed
Astronaut.Crate = Clips.Crate

local function Still(part: BasePart)
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.CastShadow = true
end

-- Begins what `new` would wait for longest. Call it well before.
Astronaut.Ready = Suit.Ready

-- A skinned figure of this mesh under `model`, unseen.
local function Dressed(model: Model, name: string, mesh: EditableMesh): Body
	local part = Instance.new("SkinnedMeshPart")
	part.Name = name
	Still(part)
	part.Size = Vector3.one * 2 * Figure.HALF
	part.MeshId = mesh.ContentId
	-- What cannot be seen through at all is not drawn, and costs nothing.
	part.Transparency = 1
	part.Parent = model
	local suit = Suit.Material(part)
	local picture = screen or Screen.Draw()
	screen = picture;
	(suit :: any):SetMaterialTexture("screen", picture)
	return { Part = part, Suit = suit, Bones = Rig.Bones(part) }
end

-- Makes an astronaut under `parent`. The first one builds the mesh; more share it.
function Astronaut.new(parent: Instance): Astronaut
	local meshes = Figure.Meshes()
	local model = Instance.new("Model")
	model.Name = "Astronaut"

	local body = Dressed(model, "Suit", meshes.Body)
	body.Part.Transparency = 0
	local unfinished: { [string]: boolean } = {}
	for name, clip in Clips.All do
		if clip.Close then
			unfinished[name] = true
		end
	end

	local torch = Instance.new("MeshPart")
	torch.Name = "Torch"
	Still(torch)
	torch.Size = Vector3.one * 2 * Figure.TORCH_HALF
	torch.MeshId = meshes.Torch.ContentId
	torch.Transparency = 1
	torch.Parent = model
	local glass = Suit.Material(torch)
	-- A cone of the engine ends in a narrow edge, so the beam is a hot core in a wide weak one. Only
	-- the core casts shadows. Two and no more: a frame takes 16 lamps.
	local lights: { SpotLight } = {}
	for _, cone in { { Name = "Core", Angle = 25, Brightness = 5.5 }, { Name = "Rim", Angle = 42, Brightness = 2.8 } } do
		local light = Instance.new("SpotLight")
		light.Name = cone.Name
		light.Face = Enum.NormalId.Front
		light.Angle = cone.Angle
		light.Range = 26
		light.Brightness = cone.Brightness
		light.Color = Color3.fromRGB(255, 241, 219)
		light.Shadows = cone.Name == "Core"
		light.Enabled = false
		light.Parent = torch
		table.insert(lights, light)
	end

	local self = setmetatable(
		{
			Model = model,
			Missed = 0,
			Unfinished = unfinished,
			_bodies = { body },
			_told = {},
			_close = false,
			_torch = torch,
			_glass = glass,
			_lights = lights,
			_solved = { Frames = {}, Flex = {}, Missed = 0 },
			_held = {},
			_frame = CFrame.identity,
			_page = -1,
			_lit = -1,
			_lamps = -1,
			_painted = -1,
			_room = nil,
			_near = 0,
		} :: State,
		Astronaut
	)
	model.Parent = parent
	self:Pose("Stand", 0, CFrame.identity)
	return self
end

-- Makes what the clips in `Unfinished` want. It calls `breathe` with the points of its work, a vertex
-- of the kit each, and that may wait for the next tick, as `Pose` goes on meanwhile.
function Astronaut.Finish(self: Astronaut, breathe: (points: number) -> ())
	if self._bodies[2] == nil then
		local body = Dressed(self.Model, "NearSuit", Figure.NearMesh(breathe))
		for name, value in self._told do
			(body.Suit :: any):SetMaterialParameter(name, value)
		end
		self._bodies[2] = body
	end
	self.Unfinished = {}
end

-- Where the middle of a held part goes for a hand of the last pose, in the space of the hips.
local function InHand(solved: Rig.Solved, side: Rig.Side, pinched: boolean): CFrame
	local hand = solved.Frames[Rig.Index[side .. "Hand"]]
	if pinched then
		return hand * (if side == "Right" then Rig.PINCHED else Rig.Mirrored(Rig.PINCHED))
	end
	return hand * CFrame.new(Rig.GRIP)
end

-- Sets a parameter of the suit's shader, on all its figures.
function Astronaut._Tell(self: Astronaut, name: string, value: any)
	self._told[name] = value
	for _, body in self._bodies do
		(body.Suit :: any):SetMaterialParameter(name, value)
	end
end

-- Tells the shader what the visor mirrors. `thing` is what the right hand holds, from the hips.
function Astronaut._Mirror(self: Astronaut, room: Clips.Room?, frame: CFrame, thing: CFrame?)
	local was = self._room
	local seen = Clips.Mirrored(room, frame, self._solved.Frames[Rig.Index.Head], thing)
	-- A picture on a small curved glass: a turn of half a degree is not seen.
	if not was or was.Kind ~= seen.Kind or was.X:Dot(seen.X) < 0.99996 or was.Z:Dot(seen.Z) < 0.99996 then
		self:_Tell("roomKind", seen.Kind)
		self:_Tell("roomX", seen.X)
		self:_Tell("roomZ", seen.Z)
		self._room = seen
	end
	if seen.Half > 0 or self._near > 0 then
		self._near = seen.Half
		self:_Tell("heldAhead", Rect.new(seen.Way.X, seen.Way.Y, seen.Way.Z, seen.Half))
	end
end

-- Stands the figure at one second of a clip with its hips at `frame`.
function Astronaut.Pose(self: Astronaut, clip: string, seconds: number, frame: CFrame)
	local found = Find(clip)
	local known = placed[clip]
	local shown = found.Act(seconds, function(name: string, when: number?): CFrame
		local place = known and known[name]
		return if place then frame:ToObjectSpace(Clips.Where(place, when or seconds)) else Clips.Where(found.Places[name], when or seconds)
	end)
	local solved = Rig.Solve(shown.Body, self._solved)
	self.Missed = solved.Missed
	self._frame = frame
	local close = found.Close == true and self._bodies[2] ~= nil
	if close ~= self._close then
		self._close = close
		for index, body in self._bodies do
			body.Part.Transparency = if (index == 2) == close then 0 else 1
		end
	end
	local body = self._bodies[if close then 2 else 1]
	body.Part.CFrame = frame
	Rig.Write(body.Bones, solved)
	for _, joint in { "LeftElbow", "RightElbow", "LeftKnee", "RightKnee" } do
		(body.Part :: any):SetMorphWeight(joint, math.clamp(solved.Flex[joint] / Figure.FULL_BEND, 0, 1))
	end

	local lit = shown.Torch or 0
	if lit > 0 then
		-- The torch lies along the fist's X, its glass on the little finger's side.
		self._torch.CFrame = frame * InHand(solved, "Right", false) * CFrame.Angles(0, -math.pi / 2, 0)
	end
	if lit ~= self._lit then
		self._lit = lit
		self._torch.Transparency = if lit > 0 then 0 else 1
		for _, light in self._lights do
			light.Enabled = lit > 0
		end;
		(self._glass :: any):SetMaterialParameter("torch", 14 * lit)
	end
	local lamps = shown.Lamps or 0
	if lamps ~= self._lamps then
		self._lamps = lamps
		self:_Tell("torch", 9 * lamps)
	end
	local page = shown.Page or 0
	if page ~= self._page then
		self._page = page
		self:_Tell("page", page)
	end

	-- Traced mirrors show the real room; a trace of the painted one covers their first moments.
	-- The profile is nil until a script sets one.
	local profile = Lighting.RenderingProfile :: string?
	local painted = if profile and profile:find("Traced", 1, true) then 0.3 else 1
	if painted ~= self._painted then
		self._painted = painted
		self:_Tell("painted", painted)
	end

	self:_Mirror(found.Room, frame, if shown.Pinch then shown.Lies or InHand(solved, "Right", true) * shown.Pinch else nil)

	for _, held in self._held do
		local place = InHand(solved, held.Side, false)
		if held.Side == "Right" then
			if shown.Lies then
				place = shown.Lies
			elseif shown.Pinch then
				place = InHand(solved, "Right", true) * shown.Pinch
			end
		end
		held.Part.CFrame = frame * place
	end
end

-- Puts a part in a hand: the right one, or the left when the name has "Left" in it. In a fist the
-- part's X lies along the bar the hand is closed on. With nil the hand lets it go where it is.
function Astronaut.Hold(self: Astronaut, name: string, part: BasePart?)
	if part then
		Still(part)
		self._held[name] = { Part = part, Side = if name:find("Left") then "Left" else "Right" }
	else
		self._held[name] = nil
	end
end

-- The world frame of a joint by its name in `Rig.luau`, or of "Tether" (where the line is tied to
-- the belt), "Line" (the middle of the left fist, X along what it holds), "Visor" (the middle of the
-- glass) and "WristUnit" (its screen, +Y out of the glass).
-- For cameras that follow a hand or a face.
function Astronaut.At(self: Astronaut, name: string): CFrame
	local frames, index = self._solved.Frames, Rig.Index
	local frame = if name == "Tether"
		then frames[index.Hips] * CFrame.new(Gear.TETHER)
		elseif name == "Line" then InHand(self._solved, "Left", false)
		elseif name == "Visor" then frames[index.Head] * CFrame.new(0, 0.12, -0.17)
		elseif name == "WristUnit" then frames[index.LeftForearmB] * Gear.GLASS
		else frames[index[name] or error(`the astronaut has no joint "{name}"`, 2)]
	return self._frame * frame
end

return Astronaut
