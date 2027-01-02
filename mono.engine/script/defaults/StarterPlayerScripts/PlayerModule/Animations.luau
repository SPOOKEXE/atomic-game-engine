--!strict
-- The default R6 clips, built procedurally the first time a world asks for
-- them and shared by every character in that world.
--
--   local Animations = require(PlayerModule.Animations)
--   local clips = Animations.Get()      -- { [name]: Animation }
--   Animations.Set("Walk", myAnimation) -- swap one clip for this world
--
-- Clips: Idle (breathing and arm sway, looped), Walk, Run, WalkBackward,
-- StrafeLeft and StrafeRight (looped, one stride per cycle, "Footstep"
-- markers at a quarter and three quarters), Jump (arms up, held), Fall (arms
-- up and out, looped), Land (an impact dip, "Footstep" at the start), Climb
-- (alternating reach, looped, "Footstep" at a quarter and three quarters), Sit
-- (thighs level, hands forward, held), SwimIdle (treading water, looped), and Swim, SwimDown
-- and SwimUp (a crawl lying level, down and up by 45 degrees, looped, one stroke of each arm
-- per cycle).
-- The locomotion clips share one phase layout, so a sync group keeps their
-- feet together. Two action examples: Reload (upper body, both hands down to
-- the hip and back, "Grab" and "Release" markers) and Stun (full body, a
-- recoil and slow recovery).
--
-- Each clip is an AnimationBuffer under an Animation with RigId "R6", kept in
-- ReplicatedStorage.DefaultAnimations so clients that sample the tracks can
-- read the same buffers. Keys are joint rotations relative to the rest pose,
-- by palette slot in the engine's R6 order below.
local Animations = {}

-- Bumped by `Set`, so `Animate` knows to recompile its graph.
Animations.Revision = 0

-- Palette slots of the engine's R6 rig (`scene::R6_BONE_NAMES`).
local ROOT, TORSO, HEAD, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_HIP, RIGHT_HIP = 0, 1, 2, 3, 4, 5, 6
local JOINTS = { ROOT, TORSO, HEAD, LEFT_SHOULDER, RIGHT_SHOULDER, LEFT_HIP, RIGHT_HIP }

local RIG = "R6"
local FOLDER = "DefaultAnimations"
local TAU = 2 * math.pi

-- Joint rotations as XYZ Euler angles (CFrame.Angles order), in radians. Three more numbers
-- move the joint, in metres in its parent's frame.
type Angles = { number }
type Pose = { [number]: Angles }

type ClipDefinition = {
	Name: string,
	Duration: number,
	Keys: number,
	Pose: (phase: number, progress: number) -> Pose,
	Markers: { { Name: string, Time: number } },
}

-- Quaternion of CFrame.Angles(x, y, z), as x, y, z, w.
local function quaternion(angles: Angles): (number, number, number, number)
	local sx, cx = math.sin(angles[1] * 0.5), math.cos(angles[1] * 0.5)
	local sy, cy = math.sin(angles[2] * 0.5), math.cos(angles[2] * 0.5)
	local sz, cz = math.sin(angles[3] * 0.5), math.cos(angles[3] * 0.5)
	-- (qx * qy) * qz
	local x, y, z, w = sx * cy, cx * sy, sx * sy, cx * cy
	return x * cz + y * sz, y * cz - x * sz, w * sz + z * cz, w * cz - z * sz
end

local function smooth(t: number): number
	t = math.clamp(t, 0, 1)
	return t * t * (3 - 2 * t)
end

-- One sidestep cycle toward `side` (1 right, -1 left): the leading leg opens
-- on the first half and the trailing leg closes on the second, the body
-- leaning into the step. Footfalls at a quarter and three quarters.
local function sidestep(phase: number, side: number): Pose
	local open = math.sin(phase)
	local lead = 0.35 * math.max(open, 0)
	local trail = 0.25 * math.max(-open, 0)
	local leading, trailing = if side > 0 then RIGHT_HIP else LEFT_HIP, if side > 0 then LEFT_HIP else RIGHT_HIP
	return {
		[TORSO] = { 0, 0, -0.06 * side },
		[HEAD] = { 0.02 * math.cos(phase * 2), 0, 0.04 * side },
		[LEFT_SHOULDER] = { 0.1 * open, 0, -0.1 - 0.08 * open * side },
		[RIGHT_SHOULDER] = { -0.1 * open, 0, 0.1 - 0.08 * open * side },
		[leading] = { 0.1 * open, 0, side * lead },
		[trailing] = { -0.1 * open, 0, side * trail },
	}
end

-- One cycle of a crawl with the body tipped forward by `tip` radians from standing. Each arm goes
-- down in front of the chest and comes back over the water. The body lies where the chest of one
-- that stands is, which is just under the surface it floats at.
local function crawl(phase: number, tip: number): Pose
	local kick = 0.28 * math.sin(phase * 3)
	return {
		[TORSO] = { -tip, 0.22 * math.sin(phase), 0, 0, 0.15, 0 },
		[HEAD] = { math.min(tip, 1.1) * 0.8, -0.18 * math.sin(phase), 0 },
		[LEFT_SHOULDER] = { math.pi - phase, 0, -0.12 },
		[RIGHT_SHOULDER] = { -phase, 0, 0.12 },
		[LEFT_HIP] = { kick - 0.05, 0, 0 },
		[RIGHT_HIP] = { -kick - 0.05, 0, 0 },
	}
end

local DEFINITIONS: { ClipDefinition } = {
	{
		Name = "Idle",
		Duration = 4,
		Keys = 17,
		Markers = {},
		Pose = function(phase)
			local breath = math.sin(phase)
			local sway = 0.05 + 0.025 * math.sin(phase + 0.6)
			return {
				[TORSO] = { 0.02 * breath, 0, 0.012 * math.sin(phase * 2) },
				[HEAD] = { -0.035 * breath, 0.04 * math.sin(phase), 0 },
				[LEFT_SHOULDER] = { 0.03 * breath, 0, -sway },
				[RIGHT_SHOULDER] = { 0.03 * breath, 0, sway },
			}
		end,
	},
	{
		Name = "Walk",
		Duration = 1,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.25 }, { Name = "Footstep", Time = 0.75 } },
		Pose = function(phase)
			local stride = math.sin(phase)
			return {
				[TORSO] = { 0, 0.06 * stride, 0 },
				[HEAD] = { 0.03 * math.cos(phase * 2), -0.05 * stride, 0 },
				[LEFT_SHOULDER] = { 0.45 * stride, 0, -0.04 },
				[RIGHT_SHOULDER] = { -0.45 * stride, 0, 0.04 },
				[LEFT_HIP] = { -0.55 * stride, 0, 0 },
				[RIGHT_HIP] = { 0.55 * stride, 0, 0 },
			}
		end,
	},
	{
		Name = "Run",
		Duration = 0.7,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.175 }, { Name = "Footstep", Time = 0.525 } },
		Pose = function(phase)
			local stride = math.sin(phase)
			return {
				[TORSO] = { -0.16, 0.1 * stride, 0 },
				[HEAD] = { 0.12 + 0.04 * math.cos(phase * 2), -0.08 * stride, 0 },
				[LEFT_SHOULDER] = { 0.85 * stride, 0, -0.12 },
				[RIGHT_SHOULDER] = { -0.85 * stride, 0, 0.12 },
				[LEFT_HIP] = { -0.9 * stride, 0, 0 },
				[RIGHT_HIP] = { 0.9 * stride, 0, 0 },
			}
		end,
	},
	{
		Name = "WalkBackward",
		Duration = 1,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.25 }, { Name = "Footstep", Time = 0.75 } },
		Pose = function(phase)
			-- Walk run in reverse, leaning back with a shorter arm swing.
			local stride = -math.sin(phase)
			return {
				[TORSO] = { 0.08, 0.04 * stride, 0 },
				[HEAD] = { -0.05 + 0.02 * math.cos(phase * 2), -0.04 * stride, 0 },
				[LEFT_SHOULDER] = { 0.25 * stride, 0, -0.06 },
				[RIGHT_SHOULDER] = { -0.25 * stride, 0, 0.06 },
				[LEFT_HIP] = { -0.45 * stride, 0, 0 },
				[RIGHT_HIP] = { 0.45 * stride, 0, 0 },
			}
		end,
	},
	{
		Name = "StrafeLeft",
		Duration = 1,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.25 }, { Name = "Footstep", Time = 0.75 } },
		Pose = function(phase)
			return sidestep(phase, -1)
		end,
	},
	{
		Name = "StrafeRight",
		Duration = 1,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.25 }, { Name = "Footstep", Time = 0.75 } },
		Pose = function(phase)
			return sidestep(phase, 1)
		end,
	},
	{
		Name = "Jump",
		Duration = 0.35,
		Keys = 8,
		Markers = {},
		Pose = function(_, progress)
			local lift = smooth(progress)
			return {
				[TORSO] = { 0.05 * lift, 0, 0 },
				[HEAD] = { 0.1 * lift, 0, 0 },
				[LEFT_SHOULDER] = { 2.9 * lift, 0, -0.15 * lift },
				[RIGHT_SHOULDER] = { 2.9 * lift, 0, 0.15 * lift },
				[LEFT_HIP] = { -0.1 * lift, 0, 0 },
				[RIGHT_HIP] = { 0.3 * lift, 0, 0 },
			}
		end,
	},
	{
		Name = "Fall",
		Duration = 1,
		Keys = 17,
		Markers = {},
		Pose = function(phase)
			local flutter = 0.12 * math.sin(phase * 2)
			local kick = 0.22 * math.sin(phase)
			return {
				[HEAD] = { 0.12, 0, 0 },
				[LEFT_SHOULDER] = { 2.5, 0, -0.6 - flutter },
				[RIGHT_SHOULDER] = { 2.5, 0, 0.6 + flutter },
				[LEFT_HIP] = { kick, 0, -0.08 },
				[RIGHT_HIP] = { -kick, 0, 0.08 },
			}
		end,
	},
	{
		Name = "Land",
		Duration = 0.3,
		Keys = 9,
		Markers = { { Name = "Footstep", Time = 0 } },
		Pose = function(_, progress)
			local dip = math.sin(math.pi * progress)
			return {
				[TORSO] = { -0.25 * dip, 0, 0 },
				[HEAD] = { 0.15 * dip, 0, 0 },
				[LEFT_SHOULDER] = { 0.4 * dip, 0, -0.35 * dip },
				[RIGHT_SHOULDER] = { 0.4 * dip, 0, 0.35 * dip },
				[LEFT_HIP] = { 0.3 * dip, 0, 0 },
				[RIGHT_HIP] = { 0.3 * dip, 0, 0 },
			}
		end,
	},
	{
		Name = "Climb",
		Duration = 1,
		Keys = 17,
		Markers = { { Name = "Footstep", Time = 0.25 }, { Name = "Footstep", Time = 0.75 } },
		Pose = function(phase)
			local reach = math.sin(phase)
			return {
				[HEAD] = { 0.1, 0, 0 },
				[LEFT_SHOULDER] = { 2.4 - 0.6 * reach, 0, 0 },
				[RIGHT_SHOULDER] = { 2.4 + 0.6 * reach, 0, 0 },
				[LEFT_HIP] = { 0.5 * math.max(reach, 0), 0, 0 },
				[RIGHT_HIP] = { 0.5 * math.max(-reach, 0), 0, 0 },
			}
		end,
	},
	{
		Name = "SwimIdle",
		Duration = 2,
		Keys = 25,
		Markers = {},
		Pose = function(phase)
			local sweep = math.sin(phase)
			local kick = 0.35 * math.sin(phase * 2)
			return {
				[TORSO] = { -0.12, 0, 0.03 * sweep },
				[HEAD] = { 0.12, 0, 0 },
				[LEFT_SHOULDER] = { 0.6 + 0.25 * math.cos(phase), 0, -0.9 - 0.3 * sweep },
				[RIGHT_SHOULDER] = { 0.6 + 0.25 * math.cos(phase), 0, 0.9 + 0.3 * sweep },
				[LEFT_HIP] = { 0.25 + kick, 0, -0.12 },
				[RIGHT_HIP] = { 0.25 - kick, 0, 0.12 },
			}
		end,
	},
	{
		Name = "Swim",
		Duration = 1.4,
		Keys = 33,
		Markers = {},
		Pose = function(phase)
			return crawl(phase, 1.35)
		end,
	},
	{
		Name = "SwimDown",
		Duration = 1.4,
		Keys = 33,
		Markers = {},
		Pose = function(phase)
			return crawl(phase, 1.35 + 0.25 * math.pi)
		end,
	},
	{
		Name = "SwimUp",
		Duration = 1.4,
		Keys = 33,
		Markers = {},
		Pose = function(phase)
			return crawl(phase, 1.35 - 0.25 * math.pi)
		end,
	},
	{
		Name = "Sit",
		Duration = 1,
		Keys = 2,
		Markers = {},
		Pose = function()
			return {
				[LEFT_SHOULDER] = { 1.1, 0, 0.1 },
				[RIGHT_SHOULDER] = { 1.1, 0, -0.1 },
				[LEFT_HIP] = { 0.5 * math.pi, 0, 0 },
				[RIGHT_HIP] = { 0.5 * math.pi, 0, 0 },
			}
		end,
	},
	{
		Name = "Reload",
		Duration = 1.4,
		Keys = 15,
		Markers = { { Name = "Grab", Time = 0.5 }, { Name = "Release", Time = 1.05 } },
		Pose = function(_, progress)
			-- Arms raised to hold, the left hand dropping to the hip and back.
			local hold = smooth(progress / 0.15) * (1 - smooth((progress - 0.85) / 0.15))
			local reach = math.sin(math.pi * math.clamp((progress - 0.2) / 0.55, 0, 1))
			return {
				[TORSO] = { -0.05 * hold, 0.1 * hold, 0 },
				[HEAD] = { -0.25 * hold - 0.15 * reach, 0, 0 },
				[LEFT_SHOULDER] = { 1.2 * hold - 1.1 * reach, 0, 0.3 * hold },
				[RIGHT_SHOULDER] = { 1.4 * hold, 0, -0.25 * hold },
			}
		end,
	},
	{
		Name = "Stun",
		Duration = 1.2,
		Keys = 13,
		Markers = {},
		Pose = function(_, progress)
			-- A sharp recoil, then a slow recovery to rest.
			local hit = smooth(progress / 0.12) * (1 - smooth((progress - 0.35) / 0.65))
			local wobble = 0.08 * math.sin(progress * 6 * math.pi) * hit
			return {
				[TORSO] = { 0.3 * hit, 0, wobble },
				[HEAD] = { 0.35 * hit, 0.1 * wobble, 0 },
				[LEFT_SHOULDER] = { 0.6 * hit, 0, -0.9 * hit },
				[RIGHT_SHOULDER] = { 0.6 * hit, 0, 0.9 * hit },
				[LEFT_HIP] = { 0.25 * hit, 0, -0.1 * hit },
				[RIGHT_HIP] = { -0.15 * hit, 0, 0.1 * hit },
			}
		end,
	},
}

-- Builds one clip's AnimationBuffer under a new Animation.
local function build(definition: ClipDefinition): Instance
	local animation = Instance.new("Animation")
	animation.Name = definition.Name
	animation.RigId = RIG
	local clip = Instance.new("AnimationBuffer")
	clip.Name = definition.Name
	local size = clip.KeyframeBytes
	local frames = buffer.create(size * definition.Keys * #JOINTS)
	local offset = 0
	for key = 0, definition.Keys - 1 do
		local progress = key / (definition.Keys - 1)
		local time = definition.Duration * progress
		local pose = definition.Pose(TAU * progress, progress)
		for _, joint in JOINTS do
			-- A new buffer is all zeros, which is already the row's place and,
			-- but for w, the turn of a joint the pose leaves alone.
			buffer.writeu16(frames, offset, joint)
			buffer.writef32(frames, offset + 4, time)
			local angles = pose[joint]
			if angles ~= nil then
				if angles[4] ~= nil then
					buffer.writef32(frames, offset + 8, angles[4])
					buffer.writef32(frames, offset + 12, angles[5])
					buffer.writef32(frames, offset + 16, angles[6])
				end
				local x, y, z, w = quaternion(angles)
				buffer.writef32(frames, offset + 20, x)
				buffer.writef32(frames, offset + 24, y)
				buffer.writef32(frames, offset + 28, z)
				buffer.writef32(frames, offset + 32, w)
			else
				buffer.writef32(frames, offset + 32, 1)
			end
			offset += size
		end
	end
	assert(clip:BakeAnimation(definition.Duration, frames), `Animations: {definition.Name} did not bake`)
	if #definition.Markers > 0 then
		assert(clip:SetMarkers(definition.Markers), `Animations: {definition.Name} markers were refused`)
	end
	clip.Parent = animation
	animation.AnimationBuffer = clip
	return animation
end

local cache: { [string]: Instance }? = nil

-- The world's default clips by name, built once and reused. A world that
-- already holds ReplicatedStorage.DefaultAnimations (built earlier, or
-- authored by the game) uses the Animations found there.
function Animations.Get(): { [string]: Instance }
	local found = cache
	if found ~= nil then
		return found
	end
	local storage = game:GetService("ReplicatedStorage")
	local folder = storage:FindFirstChild(FOLDER)
	if folder == nil then
		local made = Instance.new("Folder")
		made.Name = FOLDER
		made.Parent = storage
		folder = made
	end
	assert(folder ~= nil)
	local clips: { [string]: Instance } = {}
	for _, definition in DEFINITIONS do
		local animation = folder:FindFirstChild(definition.Name)
		if animation == nil then
			local built = build(definition)
			built.Parent = folder
			animation = built
		end
		assert(animation ~= nil)
		clips[definition.Name] = animation
	end
	cache = clips
	return clips
end

-- Whether an Animation can be played. On a busy link the instance reaches a client
-- some ticks before its values do, and LoadAnimation refuses it until then.
local function arrived(animation: Instance): boolean
	return (pcall(function()
		return (animation :: any).RigId
	end))
end

-- Whether `Get` can answer without building anything: the clips are cached,
-- or ReplicatedStorage.DefaultAnimations holds every one. A predicting client
-- waits for the authority's folder rather than building clips of its own.
function Animations.Ready(): boolean
	if cache ~= nil then
		return true
	end
	local folder = game:GetService("ReplicatedStorage"):FindFirstChild(FOLDER)
	if folder == nil then
		return false
	end
	for _, definition in DEFINITIONS do
		local animation = folder:FindFirstChild(definition.Name)
		if animation == nil or not arrived(animation) then
			return false
		end
	end
	return true
end

-- Replaces one clip for this world. `Animate` picks the change up on its
-- next call.
function Animations.Set(name: string, animation: Instance)
	local clips = Animations.Get()
	clips[name] = animation
	Animations.Revision += 1
end

-- The clip names this module builds.
function Animations.Names(): { string }
	local names = {}
	for _, definition in DEFINITIONS do
		table.insert(names, definition.Name)
	end
	return names
end

return Animations
