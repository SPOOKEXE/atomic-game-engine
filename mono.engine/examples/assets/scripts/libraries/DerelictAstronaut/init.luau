--!strict
-- The astronaut of the Derelict film: one skinned figure in a worn pressure suit, 1.9 m tall in its
-- boots, built in Luau, with a clip for each shot it is in.
--
--	local figure = Astronaut.new(workspace)
--	figure:Pose("PullModule", seconds, hips)   -- one exact moment; the same call gives the same pose
--	figure:Play("Float", hips)                 -- runs on by the world's clock
--	figure:Hold("Photo", photoPart)            -- a part in the right hand; "LeftPhoto" in the left
--
-- THE FRAME IS WHERE THE HIPS ARE. The figure looks along its -Z and the floor is 0.97 under it. A
-- cue that walks or glides moves the frame; the clip moves only the body about it.
--
-- WHERE HANDS GO. A clip that touches something has a place for it, below in the frame of the hips
-- (right, up, back). Build to those, or say where the thing stands in your set, once, in the world:
--
--	Astronaut.Places("PullModule", { Handle = handle.CFrame })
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
-- GripRail      5 s   feet down; the right hand takes Rail (0.20, 0.10, -0.44), a bar across, by
--                     1.0 s; from 2.2 s the head goes up to about 25 degrees.
-- Fly           5 s   seated, seat under the hips, boots 0.5 under and 0.5 ahead of them; LeftStick
--                     and RightStick (+-0.25, 0.11, -0.42), upright grips. `Astronaut.Stick(clip,
--                     side, seconds)` is the tilt of a stick about a foot 0.12 under the grip.
-- FlyLean       5 s   the same, and leans to the glass from 0.5 to 2.6 s.
-- CatchPhoto    5 s   adrift; Photo (0.10, 0.47, -0.62) is the middle of the picture as it hangs in
--                     the air, face on +Z. Taken at 1.95 s, before the visor at 3.3 s, turned by
--                     4.4 s. Hold it as "Photo" from the start: the clip moves it all the way.
-- PushOff      3.3 s  adrift; left palm on Wall (-0.40, 0.12, 0.05), a flat place. Push from 0.6 s;
--                     move the frame 3 to 5 m from there on.
-- PullModule   6.7 s  feet down; right hand on Handle (0.10, 0.30, -0.56), a bar across whose +Z is
--                     the way out; left palm on Brace (-0.29, 0.47, -0.59), flat on the wall, off it by 3.5 s. The
--                     handle is `Astronaut.Pulled(seconds)` metres out: 0.02 at 1.9 s, 0.13 by 3.3 s,
--                     0.34 at 4.9 s.
-- TorchWalk    6.7 s  walks at 0.54 m/s; the torch in the right hand lights Pod (1.5, 0.15, -2.4) from
--                     0.7 to 3.8 s and then Door (0.1, 0.35, -7). Torch and light are the figure's own.
-- GuideCrate    5 s   feet down; left hand on Rail (-0.36, 0.10, -0.20), a bar along; right palm on
--                     Crate (0.26, 0.40, -0.50), a flat place whose -Y is the way it is pushed. The
--                     crate is `Astronaut.Pushed(seconds)` metres on: 0 to 1.2 s, 0.17 at 3.6 s.
-- RailWalk      5 s   walks in magnet boots at 0.72 m/s; right hand on Rail (0.37, 0.06), a bar along
--                     the way at any point of it.
-- FitChip      6.6 s  stands at a bench; Slot (0.03, 0.17, -0.47) is where the chip ends, in the head
--                     of a robot; left hand on Steady (-0.17, 0.13, -0.45), flat on the robot's side.
--                     The chip is in at 2.65 s and let go at 3.15 s, hands are back at 5.7 s. Hold it
--                     as "Chip" from the start.
-- ReadWrist     5 s   feet down; the left forearm comes up before the visor by 1.4 s with its glass
--                     square to the eyes. The right index comes in from the right at 2.5 s, taps the
--                     corner of the unit at 3.05 s, the page changes and the hand clears it.
--
-- Times past the length are fine: the figure stays alive in its last pose. Walks go on for ever. A
-- walk whose frame goes at another pace than `Astronaut.Pace(clip)` slides on its feet, so give the
-- cue the way that pace covers.

local Clips = require(script.Clips)
local Figure = require(script.Figure)
local Gear = require(script.Gear)
local Rig = require(script.Rig)
local Screen = require(script.Screen)
local Suit = require(script.Suit)

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local Astronaut = {}
Astronaut.__index = Astronaut

type Held = { Part: BasePart, Side: Rig.Side }
type State = {
	Model: Model,
	-- Metres the worst hand or boot fell short of its place in the last pose. Over 0.01 a set asks
	-- for a place out of reach.
	Missed: number,
	_part: SkinnedMeshPart,
	_suit: Material,
	_torch: MeshPart,
	_glass: Material,
	_lights: { SpotLight },
	_bones: { Bone },
	_solved: Rig.Solved,
	_held: { [string]: Held },
	_frame: CFrame,
	_page: number,
	_lit: number,
	_painted: number,
	_playing: { Disconnect: (any) -> () }?,
}
export type Astronaut = typeof(setmetatable({} :: State, Astronaut))

local placed: { [string]: { [string]: CFrame } } = {}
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
function Astronaut.Places(clip: string, places: { [string]: CFrame }?)
	local known = Find(clip).Places
	for name in places or {} do
		assert(known[name], `the clip "{clip}" has no place "{name}"`)
	end
	placed[clip] = places or {}
end

-- The seconds a clip's action takes.
function Astronaut.Length(clip: string): number
	return Find(clip).Seconds
end

-- Metres a second that a walk covers, 0 for a clip that stands.
function Astronaut.Pace(clip: string): number
	return Find(clip).Pace or 0
end

-- The tilt of a flight stick, for `Fly` and `FlyLean`.
Astronaut.Stick = Clips.Stick
-- Metres the handle of `PullModule` has come out.
Astronaut.Pulled = Clips.Pulled
-- Metres the crate of `GuideCrate` has gone on.
Astronaut.Pushed = Clips.Pushed

local function Still(part: BasePart)
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.CastShadow = true
end

-- Makes an astronaut under `parent`. The first one builds the mesh; more share it.
function Astronaut.new(parent: Instance): Astronaut
	local bodyMesh, torchMesh = Figure.Meshes()
	local model = Instance.new("Model")
	model.Name = "Astronaut"

	local part = Instance.new("SkinnedMeshPart")
	part.Name = "Suit"
	Still(part)
	part.Size = Vector3.one * 2 * Figure.HALF
	part.MeshId = bodyMesh.ContentId
	part.Parent = model
	local suit = Suit.Material(part)
	screen = screen or Screen.Draw();
	(suit :: any):SetMaterialTexture("screen", screen)

	local torch = Instance.new("MeshPart")
	torch.Name = "Torch"
	Still(torch)
	torch.Size = Vector3.one * 2 * Figure.TORCH_HALF
	torch.MeshId = torchMesh.ContentId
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
			_part = part,
			_suit = suit,
			_torch = torch,
			_glass = glass,
			_lights = lights,
			_bones = Rig.Bones(part),
			_solved = { Frames = {}, Flex = {}, Missed = 0 },
			_held = {},
			_frame = CFrame.identity,
			_page = -1,
			_lit = -1,
			_painted = -1,
			_playing = nil,
		} :: State,
		Astronaut
	)
	model.Parent = parent
	self:_Show("Stand", 0, CFrame.identity)
	return self
end

-- Where the middle of a held part goes for a hand of the last pose, in the space of the hips.
local function InHand(solved: Rig.Solved, side: Rig.Side, pinched: boolean): CFrame
	local hand = solved.Frames[Rig.Index[side .. "Hand"]]
	if pinched then
		return hand * (if side == "Right" then Rig.PINCHED else Rig.Mirrored(Rig.PINCHED))
	end
	return hand * CFrame.new(Rig.GRIP)
end

function Astronaut._Show(self: Astronaut, clip: string, seconds: number, frame: CFrame)
	local found = Find(clip)
	local known = placed[clip]
	local shown = found.Act(seconds, function(name: string): CFrame
		local place = known and known[name]
		return if place then frame:ToObjectSpace(place) else found.Places[name]
	end)
	local solved = Rig.Solve(shown.Body, self._solved)
	self.Missed = solved.Missed
	self._frame = frame
	self._part.CFrame = frame
	Rig.Write(self._bones, solved)
	for _, joint in { "LeftElbow", "RightElbow", "LeftKnee", "RightKnee" } do
		(self._part :: any):SetMorphWeight(joint, math.clamp(solved.Flex[joint] / Figure.FULL_BEND, 0, 1))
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
	local page = shown.Page or 0
	if page ~= self._page then
		self._page = page;
		(self._suit :: any):SetMaterialParameter("page", page)
	end

	-- Traced mirrors show the real room; a trace of the painted one covers their first moments.
	-- The profile is nil until a script sets one.
	local profile = Lighting.RenderingProfile :: string?
	local painted = if profile and profile:find("Traced", 1, true) then 0.3 else 1
	if painted ~= self._painted then
		self._painted = painted;
		(self._suit :: any):SetMaterialParameter("painted", painted)
	end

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

-- Stands the figure at one second of a clip with its hips at `frame`. Stops `Play`.
function Astronaut.Pose(self: Astronaut, clip: string, seconds: number, frame: CFrame)
	self:Stop()
	self:_Show(clip, seconds, frame)
end

-- Runs a clip by the world's clock from `seconds` on, at `frame` or where the figure stands.
function Astronaut.Play(self: Astronaut, clip: string, frame: CFrame?, seconds: number?)
	self:Stop()
	local time = seconds or 0
	local at = frame or self._frame
	self:_Show(clip, time, at)
	self._playing = RunService.Heartbeat:Connect(function(step: number)
		time += step
		self:_Show(clip, time, at)
	end)
end

function Astronaut.Stop(self: Astronaut)
	if self._playing then
		self._playing:Disconnect()
		self._playing = nil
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
-- the belt), "Visor" (the middle of the glass) and "WristUnit" (its screen, +Y out of the glass).
-- For cameras that follow a hand or a face.
function Astronaut.At(self: Astronaut, name: string): CFrame
	local frames, index = self._solved.Frames, Rig.Index
	local frame = if name == "Tether"
		then frames[index.Hips] * CFrame.new(Gear.TETHER)
		elseif name == "Visor" then frames[index.Head] * CFrame.new(0, 0.12, -0.17)
		elseif name == "WristUnit" then frames[index.LeftForearmB] * Gear.GLASS
		else frames[index[name] or error(`the astronaut has no joint "{name}"`, 2)]
	return self._frame * frame
end

function Astronaut.Destroy(self: Astronaut)
	self:Stop()
	self.Model:Destroy()
end

return Astronaut
