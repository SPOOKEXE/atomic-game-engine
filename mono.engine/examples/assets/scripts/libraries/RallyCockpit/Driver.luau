--!strict
-- The driver: body in its overall, sleeves, helmet and collar, and how he moves.
--
-- His right side is built round x = 0 and mirrored, then `Pose` puts him behind the wheel. Hands are placed first, on
-- the rim, the paddle or the lever; arms are bent to reach them.

local Builder = require(script.Parent.Builder)
local Field = require(script.Parent.Field)
local Hand = require(script.Parent.Hand)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)
local Types = require(script.Parent.Parent.RallyShared.Types)

local K = Shaders.Materials
local Driver = {}

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

local function Soft(share: number): number
	share = math.clamp(share, 0, 1)
	return share * share * (3 - 2 * share)
end

local HAND_AT = CFrame.new(Slots.Aside, 0, 0)
-- The sleeve at rest: shoulder, elbow and wrist, bent about as far as driving bends it, so little is left to stretch.
local REST_BEND = math.rad(62)
local REST_SHOULDER = V(Slots.Aside + 0.35, 0, 0)
local REST_ELBOW = REST_SHOULDER + V(0, 0, -Slots.UpperLength)
local REST_WAY = V(0, math.sin(REST_BEND), -math.cos(REST_BEND))
local REST_WRIST = REST_ELBOW + REST_WAY * Slots.ForeLength
-- The elbow turns about X in both frames. -Z runs down the arm.
local REST_UPPER = CFrame.new(REST_SHOULDER)
local REST_FORE = CFrame.fromMatrix(REST_ELBOW, Vector3.xAxis, (-REST_WAY):Cross(Vector3.xAxis), -REST_WAY)

-- The crest of a crease where the noise goes through nothing, 1 there and flat between.
local function Fold(noise: number): number
	return math.max(1 - math.abs(noise) * 3.2, 0) ^ 1.6
end

local function Sleeve(builder: Builder.Builder)
	builder.Material = K.Cloth
	builder.Free = 1 -- tells the shader that its texture runs round and down a sleeve
	local straight: Builder.Path = {
		REST_SHOULDER + V(0, 0, 0.07),
		REST_SHOULDER,
		REST_SHOULDER:Lerp(REST_ELBOW, 0.5),
		REST_ELBOW + V(0, 0.004, 0.05),
		REST_ELBOW + REST_WAY * 0.05 + V(0, 0, 0.012),
		REST_ELBOW:Lerp(REST_WRIST, 0.42),
		-- It ends inside the gauntlet, clear of the wrist, which bends.
		REST_WRIST - REST_WAY * 0.066,
	}
	local path = Builder.Smooth(straight, 14)
	local lengths = { 0 }
	for index = 2, #path do
		lengths[index] = lengths[index - 1] + (path[index] - path[index - 1]).Magnitude
	end
	local total = lengths[#path]
	local elbow = 0.07 + Slots.UpperLength
	builder.Skin = function(at: Vector3): Builder.Weights
		-- Which side of the elbow's bisecting plane, over so short a way that the folds of both do not mingle.
		local along = (at - REST_ELBOW):Dot((REST_WAY + V(0, 0, -1)).Unit)
		local fore = math.clamp(along / 0.055 + 0.5, 0, 1)
		fore = fore * fore * (3 - 2 * fore)
		return { [Slots.UpperRight] = 1 - fore, [Slots.ForeRight] = fore }
	end
	builder:Tube(path, 1, 40, {
		Side = Vector3.xAxis,
		Radius = function(share)
			local down = share * total
			local past = down - elbow
			-- Full at the shoulder, narrow above the elbow, a little fuller over the forearm's muscle, then thin.
			local upper = 0.069 - 0.017 * Soft((down - 0.05) / 0.26)
			local fore = 0.050 + 0.004 * math.exp(-((past - 0.045) / 0.045) ^ 2) - 0.013 * Soft((past - 0.04) / 0.11)
			local wide = upper + (fore - upper) * Soft((past + 0.05) / 0.1)
			-- Loose cloth is pushed into a roll by the gauntlet's hem, and goes in under it.
			wide += 0.0045 * math.exp(-((past - 0.119) / 0.010) ^ 2)
			wide -= 0.006 * Soft((past - 0.126) / 0.012)
			-- Its open upper end closes inside the shoulder.
			return wide * (0.08 + 0.92 * math.sqrt(math.clamp((down - 0.02) / 0.10, 0, 1)))
		end,
		Bumps = function(share, angle)
			local down = share * total
			local past = down - elbow
			-- Up is the inside of the bend, where the cloth is squeezed into deep folds; outside it is drawn tight.
			local inside = 0.5 + 0.5 * math.sin(angle)
			local x, y = math.cos(angle), math.sin(angle)
			local free = 1 - Soft((past - 0.110) / 0.02)
			local squeeze = math.exp(-(past / 0.062) ^ 2) * (0.12 + 0.88 * inside)
			local deep = Fold(math.noise(past * 21 + 0.5 * x, x * 1.1 + 4, y * 0.7)) * 0.0125 * squeeze
			-- Creases that wind down the arm from the shoulder and the elbow, and some that ring the forearm.
			local wind = Fold(math.noise(x * 1.25 + down * 8, y * 1.25 - down * 6, down * 5 + 2)) * 0.0075
			local rings = Fold(math.noise(x * 0.8 + 7, y * 0.8, down * 27)) * 0.0050 * Soft((past - 0.02) / 0.05)
			return deep + (wind * (1 - 0.6 * squeeze) + rings) * free - 0.0025 * free
		end,
		Open = function(share, angle)
			local down = share * total
			return 1 - 0.5 * math.exp(-((down - elbow) / 0.05) ^ 2) * (0.5 + 0.5 * math.sin(angle))
		end,
		Around = 1,
	})
	builder.Skin = nil
	builder.Free = 0
end

local function Body(builder: Builder.Builder)
	builder.Material = K.Cloth
	local cones: { Field.Cone } = {}
	local function Add(from: Vector3, to: Vector3, start: number, finish: number, joint: number, melt: number?)
		table.insert(cones, { From = from, To = to, Start = start, Finish = finish, Joint = joint, Melt = melt })
	end
	local shoulder = Slots.Shoulder
	for _, side in { -1, 1 } do
		local flip = V(side, 1, 1)
		local joint = if side > 0 then Slots.ShoulderRight else Slots.ShoulderLeft
		-- Thin at its end, for the sleeve runs on over it up to the harness.
		Add(V(0.06, 0.868, 0.23) * flip, shoulder * flip, 0.060, 0.046, joint, 0.045)
		Add(V(0.075, 0.80, 0.19) * flip, V(0.06, 0.60, 0.19) * flip, 0.105, 0.10, Slots.Chest, 0.07)
		-- Lap and legs.
		Add(V(0.085, 0.47, 0.15) * flip, V(0.115, 0.575, -0.24) * flip, 0.098, 0.074, Slots.Lap, 0.05)
		Add(V(0.115, 0.575, -0.24) * flip, V(0.10, 0.36, -0.62) * flip, 0.072, 0.052, Slots.Lap, 0.03)
		Add(V(0.10, 0.36, -0.62) * flip, V(0.10, 0.36, -0.78) * flip, 0.046, 0.034, Slots.Lap, 0.02)
	end
	Add(V(0, 0.90, 0.235), V(0, 0.98, 0.235), 0.078, 0.066, Slots.Chest, 0.04)
	Add(V(0, 0.62, 0.20), V(0, 0.46, 0.18), 0.12, 0.12, Slots.Chest, 0.06)
	Field.Mesh(builder, cones, {
		Cell = 0.017,
		Melt = 0.05,
		WeightReach = 0.03,
		Crease = 0.04,
		Bumps = function(at: Vector3): number
			-- Loose cloth: wide waves, and sharper folds that run down from the shoulders.
			local ridge = 1 - math.abs(math.noise(math.abs(at.X) * 21 + at.Y * 6, at.Y * 7, at.Z * 19 - at.Y * 5)) * 2.6
			return math.noise(at.X * 13, at.Y * 17, at.Z * 13) * 0.010 + math.max(ridge, 0) ^ 3 * 0.0025 - 0.002
		end,
	})

	-- The harness lies over the shoulders and down the chest; under it the black yoke that holds the helmet.
	for _, side in { -1, 1 } do
		local flip = V(side, 1, 1)
		local over = Builder.Smooth({
			V(0.120, 0.945, 0.36) * flip,
			V(0.134, 0.984, 0.27) * flip,
			V(0.138, 0.980, 0.19) * flip,
			V(0.120, 0.930, 0.105) * flip,
			V(0.084, 0.80, 0.072) * flip,
			V(0.050, 0.66, 0.072) * flip,
			V(0.012, 0.57, 0.060) * flip,
		}, 7)
		builder.Joint = Slots.Chest
		builder.Material = K.Webbing
		builder:Tube(over, 0.0036, 12, { Flat = 11.5, Side = Vector3.xAxis })
		builder.Material = K.Rubber
		local under = Builder.Smooth({
			V(0.116, 0.932, 0.33) * flip,
			V(0.130, 0.970, 0.265) * flip,
			V(0.134, 0.966, 0.20) * flip,
			V(0.116, 0.918, 0.108) * flip,
			V(0.090, 0.835, 0.082) * flip,
		}, 6)
		builder:Tube(under, 0.0085, 12, { Flat = 4.9, Side = Vector3.xAxis, Caps = true })
	end
	builder.Material = K.Metal
	builder:Box(CFrame.new(0, 0.565, 0.055), V(0.07, 0.07, 0.022), 0.008, 2)
end

-- Helmet, visor and the collar under it, round the head's middle. In this frame the face looks along -Z.
Driver.HeadMiddle = V(0, 1.13, 0.22)
local HELMET_TOP, HELMET_FOOT = 0.150, -0.150
-- The shell at this angle from the face to the right and this high: an egg above, then a chin that stands forward.
local function Skull(across: number, y: number): Vector3
	local crown = math.sqrt(math.max(1 - (math.max(y, 0) / HELMET_TOP) ^ 2, 0)) ^ 0.92
	local under = math.clamp(-y / 0.150, 0, 1)
	local chin = under * under * (3 - 2 * under)
	local wide = 0.127 * crown - 0.014 * under ^ 3
	local ahead = 0.143 * crown + 0.034 * math.sin(math.min(chin * 1.25, 1) * math.pi / 2) - 0.010 * under ^ 5
	local behind = 0.150 * crown - 0.032 * under ^ 2
	local x, z = math.sin(across), -math.cos(across)
	-- A little squarer than an ellipse, as the pads inside want room at the temples.
	local round = (math.abs(x) ^ 2.25 + math.abs(z) ^ 2.25) ^ (-1 / 2.25)
	return V(x * round * wide, y, z * round * (if z < 0 then ahead else behind))
end
local function SkullNormal(across: number, y: number): Vector3
	local step = 0.004
	y = math.clamp(y, HELMET_FOOT + step, HELMET_TOP * 0.995)
	local round = Skull(across + 0.01, y) - Skull(across - 0.01, y)
	local up = Skull(across, math.min(y + step, HELMET_TOP * 0.9995)) - Skull(across, y - step)
	local out = up:Cross(round)
	return if out.Magnitude > 1e-9 then out.Unit else Vector3.yAxis
end
-- The opening for the face: its upper and lower edge at an angle; past its corners both are one line.
local FACE = math.rad(84)
local function Opening(across: number): (number, number)
	local share = math.clamp(math.abs(across) / FACE, 0, 1)
	local open = math.sqrt(1 - share ^ 3.4)
	return 0.004 + 0.058 * open, 0.004 - 0.068 * open
end

local function Head(builder: Builder.Builder)
	builder.Joint = Slots.Head
	local middle = CFrame.new(Driver.HeadMiddle)
	builder.Place = middle
	-- Shell, above and below the opening. More columns where its corners turn.
	local columns = 88
	local function Across(u: number): number
		local turn = u * 2 * math.pi - math.pi
		return turn - 0.16 * math.sin(2 * turn)
	end
	builder.Material = K.Helmet
	builder:Grid(26, columns, function(u, v)
		local across = Across(u)
		local top = Opening(across)
		-- Even steps along the egg and not in height.
		return Skull(across, top + (HELMET_TOP * 0.99999 - top) * math.cos(v * math.pi / 2))
	end, {
		Wrap = true,
		Normal = function(u, v)
			local across = Across(u)
			local top = Opening(across)
			return SkullNormal(across, top + (HELMET_TOP * 0.99999 - top) * math.cos(v * math.pi / 2))
		end,
	})
	builder:Grid(16, columns, function(u, v)
		local across = Across(u)
		local _, low = Opening(across)
		return Skull(across, low + (HELMET_FOOT - low) * v)
	end, {
		Wrap = true,
		Normal = function(u, v)
			local across = Across(u)
			local _, low = Opening(across)
			return SkullNormal(across, low + (HELMET_FOOT - low) * v)
		end,
	})
	-- Rubber round the opening, broad on the chin's rim, and along the lower hem.
	local lip: Builder.Path = {}
	for step = 0, 40 do
		local across = (step / 40 * 2 - 1) * FACE
		table.insert(lip, Skull(across, (Opening(across))))
	end
	for step = 39, 0, -1 do
		local across = (step / 40 * 2 - 1) * FACE
		local _, low = Opening(across)
		table.insert(lip, Skull(across, low))
	end
	builder.Material = K.Rubber
	builder:Tube(lip, 0.0052, 8, { Side = Vector3.yAxis })
	local hem: Builder.Path = {}
	for step = 0, 48 do
		table.insert(hem, Skull(step / 48 * 2 * math.pi, HELMET_FOOT))
	end
	builder:Tube(hem, 0.0055, 8, { Side = Vector3.yAxis })
	-- The pad on top of the chin's rim, which runs on into the masked face so that no daylight shows between them.
	builder.Material = K.Foam
	builder:Grid(4, 40, function(u, v)
		local across = (u * 2 - 1) * FACE
		local _, low = Opening(across)
		local rim = Skull(across, low)
		return V(rim.X * (1 - 0.50 * v), rim.Y + 0.004 * math.sin(v * math.pi) - 0.014 * v, rim.Z * (1 - 0.50 * v))
	end, { Flip = true })
	builder.Open = 0.35
	builder:Grid(14, 28, function(u, v)
		local across, up = (u * 2 - 1) * math.rad(100), (0.5 - v) * math.rad(150)
		local nose = 0.020 * math.exp(-(across / 0.16) ^ 2 - ((up + 0.18) / 0.22) ^ 2)
		return V(math.sin(across) * math.cos(up) * 0.092, math.sin(up) * 0.115 - 0.006, -math.cos(across) * math.cos(up) * (0.106 + nose))
	end, { Flip = false })
	builder.Open = 1

	-- The visor, pushed up a little so that he does not steam it: a clear bubble, a drop in outline, on a pivot at each
	-- temple.
	local pivot = V(0, 0.002, 0.004)
	local half = math.rad(95)
	local raised = CFrame.new(pivot) * CFrame.Angles(math.rad(17), 0, 0) * CFrame.new(-pivot)
	builder.Place = middle * raised
	local function Pane(u: number, v: number, off: number): Vector3
		local side = u * 2 - 1
		local across = side * half
		local open = math.sqrt(math.max(1 - math.abs(side) ^ 2.6, 0))
		local top, low = 0.004 + 0.020 + 0.048 * open, 0.004 - 0.022 - 0.040 * open
		-- The two ends are round.
		local close = 1 - math.clamp((math.abs(side) - 0.93) / 0.07, 0, 1) ^ 2 * 0.55
		local y = 0.004 + (top + (low - top) * v - 0.004) * close
		local at = Skull(across, y)
		local bulge = 0.013 * open + 0.012 * open * math.sin(v * math.pi)
		return at + V(at.X, 0, at.Z).Unit * (0.0095 + off + bulge)
	end
	builder.Material = K.Visor
	builder:Grid(16, 56, function(u, v)
		return Pane(u, v, 0)
	end, { Flip = false })
	-- Its inner face, which shows from below and behind.
	builder:Grid(8, 40, function(u, v)
		return Pane(u, v, -0.0024)
	end, { Flip = true })
	builder.Material = K.Knob
	local edge: Builder.Path = {}
	for step = 0, 48 do
		table.insert(edge, Pane(step / 48, 0, -0.001))
	end
	for step = 48, 0, -1 do
		table.insert(edge, Pane(step / 48, 1, -0.001))
	end
	table.insert(edge, edge[1])
	builder:Tube(edge, 0.0021, 6, { Side = Vector3.yAxis })
	builder.Place = middle

	-- A short peak above it, curled up at its end.
	builder.Material = K.Knob
	for _, under in { false, true } do
		builder:Grid(8, 24, function(u, v)
			local across = (u * 2 - 1) * math.rad(62)
			local root = Skull(across, 0.122)
			local far = 1 - math.abs(u * 2 - 1) ^ 3
			local way = V(root.X, 0, root.Z).Unit
			return root + way * (0.050 * v * far - 0.006) + V(0, 0.004 + 0.020 * v * v * far - (if under then 0.0045 * (1 - 0.6 * v) else 0), 0)
		end, { Flip = under })
	end

	local turned = CFrame.Angles(0, 0, math.rad(-90))
	for _, side in { -1, 1 } do
		-- What the visor turns on: a broad black screw.
		local place = CFrame.new(side * 0.132, pivot.Y, pivot.Z) * (if side > 0 then turned else turned:Inverse())
		builder.Material = K.Knob
		builder:Turn(place, { Vector2.new(0.0215, 0), Vector2.new(0.0215, 0.010), Vector2.new(0.0190, 0.0135), Vector2.new(0.0135, 0.0145), Vector2.new(0.0125, 0.0110), Vector2.new(0.0070, 0.0110), Vector2.new(0.0062, 0.0142), Vector2.new(0.0001, 0.0148) }, 28)
		-- The clip that ties the helmet to the yoke: plate, screw and strap.
		local at, out = Skull(side * math.rad(116), -0.058), SkullNormal(side * math.rad(116), -0.058)
		local clip = CFrame.lookAlong(at + out * 0.004, -out) * CFrame.Angles(0, 0, math.rad(12 * side))
		builder:Box(clip, V(0.052, 0.026, 0.014), 0.0035, 2)
		builder.Material = K.Metal
		builder:Turn(clip * CFrame.new(-0.010 * side, 0, 0.007) * CFrame.Angles(math.rad(90), 0, 0), { Vector2.new(0.0085, 0), Vector2.new(0.0080, 0.0028), Vector2.new(0.0045, 0.0040), Vector2.new(0.0040, 0.0024), Vector2.new(0.0001, 0.0024) }, 16)
	end

	-- The collar: one slim padded ring that closes the gap to the shoulders.
	builder.Material = K.Collar
	builder:Grid(10, 56, function(u, v)
		local angle = u * 2 * math.pi
		local top = Skull(angle, HELMET_FOOT)
		local out = V(top.X, 0, top.Z).Unit
		local pad = 0.008 * math.sin(v * math.pi) + 0.003 * math.noise(math.cos(angle) * 3, math.sin(angle) * 3, v * 3)
		return V(top.X * 0.93, top.Y + 0.004 - 0.040 * v, top.Z * 0.93) + out * (pad + 0.004 * v)
	end, { Wrap = true })
	builder.Place = CFrame.identity
end

-- The gloved hands made here stand in for those of Worn.luau where the pack is missing: they are half of the cab's building time.
function Driver.Hands(builder: Builder.Builder)
	builder.Open, builder.Wear, builder.Free = 1, 0, 0
	local vertex, corner = builder.Count, #builder.Corners
	builder.Place = HAND_AT
	builder.Material = K.Glove
	Hand.Build(builder, Slots.HandRight, 0.0029)
	builder.Place = CFrame.identity
	builder.Free = 0
	builder:Mirror(vertex, corner, Slots.Other)
	builder.Joint = Slots.Root
end

-- All else of the driver. The sleeves are needed with the pack too: behind the glass it is these that show from outside.
function Driver.Build(builder: Builder.Builder)
	builder.Open, builder.Wear, builder.Free = 1, 0, 0
	local vertex, corner = builder.Count, #builder.Corners
	Sleeve(builder)
	builder:Mirror(vertex, corner, Slots.Other)
	Body(builder)
	Head(builder)
	builder.Joint = Slots.Root
end

-- Where each bone lies at rest, for the skin.
function Driver.Rest(): { [number]: CFrame }
	local rest: { [number]: CFrame } = {}
	local function Mirrored(frame: CFrame): CFrame
		local x, y, z = frame.XVector, frame.YVector, frame.ZVector
		local flip = V(-1, 1, 1)
		return CFrame.fromMatrix(frame.Position * flip, -(x * flip), y * flip, z * flip)
	end
	local function Both(slot: number, frame: CFrame)
		rest[slot] = frame
		rest[Slots.Other(slot)] = Mirrored(frame)
	end
	local bones = Hand.Bones
	Both(Slots.HandRight + bones.Palm, HAND_AT)
	Both(Slots.HandRight + bones.Fingers, HAND_AT * CFrame.new(Hand.Knuckles))
	Both(Slots.HandRight + bones.Index, HAND_AT * CFrame.new(Hand.Knuckles))
	Both(Slots.HandRight + bones.Tips, HAND_AT * CFrame.new(Hand.Middles))
	Both(Slots.HandRight + bones.IndexTip, HAND_AT * CFrame.new(Hand.Middles))
	Both(Slots.HandRight + bones.Thumb, HAND_AT * CFrame.new(Hand.ThumbRoot))
	Both(Slots.HandRight + bones.Cuff, HAND_AT * CFrame.lookAlong(Hand.Wrist, Hand.Arm, Vector3.yAxis))
	Both(Slots.UpperRight, REST_UPPER)
	Both(Slots.ForeRight, REST_FORE)
	rest[Slots.Head] = CFrame.new(Slots.Neck)
	rest[Slots.Chest] = CFrame.new(Slots.Waist)
	rest[Slots.Lap] = CFrame.identity
	Both(Slots.ShoulderRight, CFrame.new(Slots.Shoulder))
	return rest
end

-- One hand's business beside holding the rim.
export type Grip = {
	Side: number, -- 1 right, -1 left
	Wants: number, -- 1 while it is asked to the handbrake, eased
	Lever: number, -- 0 on the wheel to 1 on the handbrake
	Haste: number, -- how fast that changes, a second
	Pull: number, -- the first finger on the paddle
	Hold: number, -- 0 fingers lying loose on the rim to 1 clasped as hard as it goes, sprung
	HoldHaste: number,
	Load: number, -- how far the palm is dragged along with the wheel, -1 to 1, sprung
	LoadHaste: number,
	Open: number, -- how far the fingers are off the rim, below 0 closed further than round it
	Tuck: number, -- how far the thumb lies up along the first finger
	Loose: number, -- 1 while the hand flies and holds nothing: the thumb falls beside the fingers
	Index: number, -- how far the first finger alone is off the rim
	Fingers: { number }, -- the same for each finger of the pack's glove, from the first to the little one, at its knuckle
	Tips: { number }, -- and at its two outer joints
	Thumb: number, -- how far the thumb is turned along the rim, radians
	-- How he holds the rim just now, sprung, and how he is about to: radians up the rim, round it and over it, then how far the
	-- first finger lies off it and the thumb's turn.
	Lies: { number },
	Hastes: { number },
	Next: { number },
	Due: number, -- seconds to the next change
	Count: number, -- how many there were
}
export type Driver = {
	Grips: { Grip },
	Lean: Vector3, -- smoothed pull of the bend and of throttle and brake, in g
	Push: Vector3, -- how fast it changes
	Nod: Vector3, -- the same for the head, which is freer and swings longer
	NodPush: Vector3,
	Look: number,
	Pull: Vector3, -- what the car did to him in the last tick, in g
	Last: Vector3?, -- where his neck was
	Pace: Vector3?, -- and how fast it went
	Resets: number,
}

-- Where each hand holds the rim, in radians from its own side of the wheel, up: a quarter to three. There they stay, for
-- what turns under a glove looks like slipping.
Driver.Held = { math.rad(4), math.rad(-15) }
-- And how far each palm is rolled round the rim: its back looks at him, and the last joints of the fingers still come past the rim's
-- inner edge.
local ROLLED = { 0.07, 0.06 }
-- Nobody holds a wheel for minutes in one way. Every few seconds, when the wheel asks little of it, a hand eases off, shifts by a
-- finger's breadth and closes again, each time a little otherwise: by so much at the most, in the order of `Grip.Lies`.
local SHIFTS = { 0.115, 0.08, 0.050, 0.26, 0.055 }
-- How briskly it does, and the least and the most seconds between two changes.
local SHIFTING, SOONEST, LATEST = 9, 1.1, 2.9

-- The `count`th way this hand holds the rim. Neighbours lie apart: every other one is on the other side of the middle.
local function Holds(side: number, count: number): { number }
	local holds = {}
	for index, most in SHIFTS do
		local own = math.noise(count * 0.73 + 0.31, index * 3.7 + 0.5, side * 5.3) * 1.7
		local away = if (count + index) % 2 == 0 then 1 else -1
		holds[index] = most * math.clamp(0.45 * away + own, -1, 1)
	end
	holds[4] = math.abs(holds[4])
	return holds
end

function Driver.new(): Driver
	local function Grip(side: number): Grip
		return { Side = side, Wants = 0, Lever = 0, Haste = 0, Pull = 0, Hold = 0.4, HoldHaste = 0, Load = 0, LoadHaste = 0, Open = 0, Tuck = 0,
			Loose = 0, Index = 0, Fingers = { 0, 0, 0, 0 }, Tips = { 0, 0, 0, 0 }, Thumb = 0, Lies = Holds(side, 0), Hastes = { 0, 0, 0, 0, 0 }, Next = Holds(side, 0), Due = 1.2 - 0.5 * side, Count = 0 }
	end
	return { Grips = { Grip(1), Grip(-1) }, Lean = Vector3.zero, Push = Vector3.zero, Nod = Vector3.zero, NodPush = Vector3.zero, Look = 0, Pull = Vector3.zero, Last = nil, Pace = nil, Resets = -1 }
end

-- How briskly the hand goes to the handbrake and back, and the seconds over which it makes up its mind. Together some half a
-- second and 3 m a second at most: an arm is heavy.
local REACH, DECIDE = 7.2, 0.05
-- How far the thumb is off the rim's round on the way, and how far it opens to get round a grip.
local SLACK, OPENED = 0.92, 1.08
-- Each finger on that way, from the first to the little one: how far it opens to get round the rim, between which places of the way
-- it does so, how far it is open in a hand that holds nothing (`Slack`), and what the lever's grip asks for, each at the knuckle and at the
-- outer joints. Round the rim it opens at the knuckle alone and stays hooked: a straight finger looks like a stick. The least that
-- keeps clear of the rim. On the way back the first finger closes first and the little one last, while the palm comes down on the
-- rim. Beyond `Loose` the hand is under way and holds nothing: there no finger is bent like the next one, or they look like a fork.
type Finger = { Round: Vector2, From: number, To: number, Loose: number, Slack: Vector2, Grab: Vector2 }
local FINGERS: { Finger } = {
	{ Round = Vector2.new(1.10, 0.30), From = 0.085, To = 0.215, Loose = 0.330, Slack = Vector2.new(0.62, 0.52), Grab = Vector2.new(0.62, 0.62) },
	{ Round = Vector2.new(1.42, 0.22), From = 0.090, To = 0.225, Loose = 0.335, Slack = Vector2.new(0.32, 0.30), Grab = Vector2.new(0.60, 0.60) },
	{ Round = Vector2.new(1.46, 0.28), From = 0.085, To = 0.222, Loose = 0.345, Slack = Vector2.new(0.20, 0.24), Grab = Vector2.new(0.58, 0.58) },
	{ Round = Vector2.new(1.46, 0.14), From = 0.080, To = 0.220, Loose = 0.360, Slack = Vector2.new(0.34, 0.06), Grab = Vector2.new(0.55, 0.55) },
}
-- Loose fingers trail behind a hand that is moved: by so much for a way a second.
local TRAIL = 0.035
-- And how far it is turned forward and tipped down then, in radians: the fingers point where it goes.
local AHEAD, DOWN = 0.55, 0.52
-- Held lower than this it would go through the lever. For every metre below it, it first slides so far up round the rim, in radians.
local CLEARS, SLIDE = 0.86, 8.3
-- How briskly each hand tightens and gives, right and left: no two muscles answer at once. Critically damped, so none swings.
local CLASPS = { 9.0, 6.5 }
-- How far loose fingers lie off the rim and how far a hand leans with the wheel's pull, in radians. A palm is not to slide along
-- the rim, only to roll on it.
local LOOSE, LEANS = 0.075, 0.075

-- 0 at `from`, 1 at `to`, smooth between.
local function Ramp(from: number, to: number, at: number): number
	return Soft((at - from) / (to - from))
end

-- Where the right hand is on its way from the rim, `held`, to the handbrake, `grab`, and how far its fingers are open. They let go
-- before the palm moves, it backs off and goes over the lever, they half close on the way and open again before the grip. Any shorter way
-- drags them through the rim: then they stand on it by themselves while the hand is beside it. The numbers come from a search
-- over all angles of the wheel for a way that keeps clear of rim and lever and is no faster than an arm.
local function Under(held: CFrame, grab: CFrame, wheel: CFrame, way: number, haste: number): (CFrame, number)
	-- On the way out it slides up the rim at once, loosely round it. On the way back it lands near its place.
	local low = math.max(CLEARS - held.Position.Y, 0)
	local leaves = Ramp(-1.2, 1.2, haste)
	local slides = Ramp(0.10 - 0.08 * leaves, 0.27 - 0.02 * leaves, way)
	local turned = SLIDE * low * slides
	held = wheel * CFrame.Angles(0, 0, turned) * wheel:Inverse() * held
	-- Off the rim the hand comes back in line with the arm.
	local level = wheel * CFrame.Angles(0, 0, -0.8 * turned * Ramp(0.15, 0.27, way)) * wheel:Inverse()
	local share = Ramp(0.158, 0.76, way)
	local off = held:VectorToWorldSpace(V(0.041, 0, 0.020)) * Ramp(0.08, 0.29, way) * Ramp(0.69, 0.29, way)
	local on = grab:VectorToWorldSpace(V(0.068, 0, -0.020)) * Ramp(0.22, 0.64, way) * Ramp(0.92, 0.72, way)
	local at = held.Position:Lerp(grab.Position, share) + off + on + V(0, 0.118, -0.045) * math.sin(share * math.pi)
	local closed = Ramp(0.35, 0.465, way) * Ramp(0.74, 0.59, way)
	local hand = CFrame.new(at) * (level.Rotation * held.Rotation):Lerp(grab.Rotation, share)
	-- It turns about the wrist, which the arm leads.
	local wrist = CFrame.new(hand:PointToWorldSpace(Hand.Wrist))
	local flies = Ramp(0.27, 0.47, way) * Ramp(0.80, 0.60, way)
	hand = wrist * CFrame.Angles(0, -AHEAD * flies, 0) * CFrame.Angles(-DOWN * flies, 0, 0) * wrist:Inverse() * hand
	return hand, OPENED * Ramp(0, 0.10, way) * Ramp(1, 0.90, way) * (1 - closed) + SLACK * closed
end

-- How far a finger is open there, at the knuckle and at the outer joints, when it lies `holds` off the rim's round in a hand that holds
-- the rim, and `haste` is how fast the way goes.
local function Opened(finger: Finger, holds: number, way: number, haste: number): (number, number)
	local slack = finger.Slack + Vector2.one * (TRAIL * haste)
	local open = finger.Round:Lerp(slack, Ramp(finger.Loose - 0.08, finger.Loose, way)):Lerp(finger.Grab, Ramp(0.62, 0.74, way))
	local all = Vector2.one * holds
	open = all + (open * Ramp(0.94, 0.82, way) - all) * Ramp(finger.From, finger.To, way)
	return open.X, open.Y
end

-- Bends an arm from `shoulder` to `wrist`. Returns the frames of the upper arm and the forearm, -Z down each and X
-- the hinge of the elbow.
local function Reach(shoulder: Vector3, wrist: Vector3, pole: Vector3): (CFrame, CFrame)
	local upper, fore = Slots.UpperLength, Slots.ForeLength
	local way = wrist - shoulder
	local far = way.Magnitude
	local ahead = way / math.max(far, 1e-4)
	-- An arm that is a little short is let out rather than torn off the wrist.
	local stretch = math.max(far / ((upper + fore) * 0.995), 1)
	upper *= stretch
	fore *= stretch
	local along = (upper * upper - fore * fore + far * far) / (2 * far)
	local out = math.sqrt(math.max(upper * upper - along * along, 0))
	local side = (pole - ahead * pole:Dot(ahead)).Unit
	local elbow = shoulder + ahead * along + side * out
	local hinge = side:Cross(ahead).Unit
	local function Frame(at: Vector3, to: Vector3): CFrame
		local back = (at - to).Unit
		local x = (hinge - back * hinge:Dot(back)).Unit
		return CFrame.fromMatrix(at, x, back:Cross(x), back)
	end
	return Frame(shoulder, elbow), Frame(elbow, wrist)
end

-- One tick: what the car does to him. It is read from the way his own place takes through the world, for the car leans and
-- bounces on springs that its velocity knows nothing of.
function Driver.Feel(self: Driver, state: Types.CarState, dt: number)
	if self.Resets ~= state.Resets then
		for name, value in Driver.new() :: any do
			(self :: any)[name] = value
		end
		self.Last, self.Pace, self.Resets = nil, nil, state.Resets
	end
	local at = state.Frame:PointToWorldSpace(Slots.Neck)
	local last = self.Last or at
	local pace = if dt > 0 then (at - last) / dt else Vector3.zero
	local before = self.Pace or pace
	local pull = if dt > 0 and self.Last ~= nil and (at - last).Magnitude < 5 then state.Frame:VectorToObjectSpace(pace - before) / (dt * 9.81) else Vector3.zero
	self.Last, self.Pace = at, pace
	self.Pull = V(math.clamp(pull.X, -1.4, 1.4), math.clamp(pull.Y, -2, 2), math.clamp(pull.Z, -1.4, 1.4))
end

-- One drawn frame of `dt` seconds: everything of the driver, by bone, in the car's frame. `clock` is the drive's in this frame.
-- All that moves here is sprung or eased, so that what comes in jumps from tick to tick shows none.
function Driver.Pose(self: Driver, state: Types.CarState, clock: number, turn: number, brake: CFrame, dt: number, frames: { [number]: CFrame })
	local pull = self.Pull
	-- He gives way, then comes back a little past.
	local steps = math.max(math.ceil(dt * 120), 1)
	for _ = 1, steps do
		local slice = dt / steps
		self.Push += ((pull - self.Lean) * 95 - self.Push * 13) * slice
		self.Lean += self.Push * slice
		self.NodPush += ((pull - self.Nod) * 150 - self.NodPush * 8) * slice
		self.Nod += self.NodPush * slice
	end
	local lean, nod = self.Lean, self.Nod
	local speed = math.clamp(math.abs(state.Speed) / 30, 0, 1)
	local rough = speed * (if math.abs(state.Aside) > 7 then 2.4 else 1)
	local jolt = V(math.noise(clock * 7.1, 1.5), math.noise(clock * 9.3, 4.5), math.noise(clock * 6.7, 8.5)) * rough

	-- He sits low, the helmet's crown under the cage.
	local moved = CFrame.new(Slots.DriverX - 0.024, -0.045, 0.018)
	-- The belts hold the chest; the head is free and heavy.
	local chest = moved
		* CFrame.new(Slots.Waist)
		* CFrame.new(-lean.X * 0.012, -lean.Y * 0.006, -lean.Z * 0.012)
		* CFrame.Angles(math.rad(lean.Z * 1.6), math.rad(turn * 2.2), math.rad(lean.X * 3.2))
	local toWorld = chest * CFrame.new(Slots.Waist):Inverse()
	frames[Slots.Chest] = chest
	frames[Slots.Lap] = moved

	local bend = math.clamp(-state.Steer * 0.40 + state.Drift * 0.4, -0.40, 0.40)
	self.Look += (bend - self.Look) * (1 - math.exp(-dt * 5))
	frames[Slots.Head] = toWorld
		-- He leans into it with his chin forward: from the seat's camera the helmet then fills the picture's left edge.
		* CFrame.new(Slots.Neck + V(-0.012, -0.010, -0.054))
		* CFrame.new(-nod.X * 0.018, jolt.Y * 0.002 - nod.Y * 0.012, -nod.Z * 0.018)
		* CFrame.Angles(math.rad(-3 + nod.Z * 8 - nod.Y * 4 + jolt.X * 0.9), self.Look, math.rad(-state.Steer * 4 + nod.X * 9 + jolt.Z * 0.8))

	-- The hands hum with the wheel.
	local flat = frames[Slots.Wheel] * CFrame.Angles(0, 0, -turn)
	for index, grip in self.Grips do
		local side = grip.Side
		local base = if side > 0 then Slots.HandRight else Slots.HandLeft
		local wants = if side > 0 and state.Handbrake then 1 else 0
		for _ = 1, steps do
			local slice = dt / steps
			grip.Wants += (wants - grip.Wants) * (1 - math.exp(-slice / DECIDE))
			grip.Haste += ((grip.Wants - grip.Lever) * REACH * REACH - grip.Haste * 2 * REACH) * slice
			grip.Lever = math.clamp(grip.Lever + grip.Haste * slice, 0, 1)
		end
		-- The right finger shifts up, the left one down; the box says only when.
		local shifting = state.SinceShift < 0.16 and (state.Gear >= 2) == (side > 0)
		grip.Pull += ((if shifting then 1 else 0) - grip.Pull) * (1 - math.exp(-dt * 22))

		-- He holds on harder the more the wheel is turned and the car throws him about, and lets the paddle's hand go for a moment.
		-- The hand that pulls the wheel down works more than the one that is pushed up.
		local works = math.clamp(turn * side * -0.9, -1, 1)
		local firm = math.clamp(0.22 + 0.45 * math.abs(works) + 0.20 * math.max(works, 0) + 0.45 * lean.Magnitude + 0.10 * rough, 0, 1)
		firm *= 1 - 0.85 * grip.Pull
		local brisk = CLASPS[index]
		for _ = 1, steps do
			local slice = dt / steps
			grip.HoldHaste += ((firm - grip.Hold) * brisk * brisk - grip.HoldHaste * 2 * brisk) * slice
			grip.Hold += grip.HoldHaste * slice
			grip.LoadHaste += ((works - grip.Load) * brisk * brisk * 0.36 - grip.LoadHaste * 1.2 * brisk) * slice
			grip.Load += grip.LoadHaste * slice
		end

		-- Off to another hold when the wheel lets him, and always while the hand is at the lever anyway.
		grip.Due -= dt
		if grip.Due <= 0 and ((math.abs(turn) < 0.6 and lean.Magnitude < 0.75 and wants == 0) or grip.Lever > 0.6) then
			grip.Count += 1
			grip.Next = Holds(side, grip.Count)
			grip.Due = SOONEST + (LATEST - SOONEST) * math.abs(math.noise(grip.Count * 0.61 + 0.2, side * 7.7)) * 2
		end
		for _ = 1, steps do
			local slice = dt / steps
			for each, goal in grip.Next do
				grip.Hastes[each] += ((goal - grip.Lies[each]) * SHIFTING * SHIFTING - grip.Hastes[each] * 2 * SHIFTING) * slice
				grip.Lies[each] += grip.Hastes[each] * slice
			end
		end
		local lies = grip.Lies
		-- The palm comes off the rim while it shifts: hide does not slide on hide.
		local eased = math.clamp(math.abs(grip.Hastes[1]) / 0.5, 0, 1)

		local up = (Driver.Held[index] + lies[1] + turn) * side
		local held = flat * CFrame.Angles(0, 0, up * side) * CFrame.new(side * Slots.RimRadius, 0, 0)
		-- The palm rolls round the rim towards the elbow as the hand goes over the top or under.
		held *= CFrame.Angles(0, -side * (ROLLED[index] + (if up > 0 then 0.48 else 0.20) * math.sin(math.clamp(up, -1.6, 1.6)) + LEANS * grip.Load + lies[2] + 0.05 * eased), 0)
		-- And it tips a little over the rim, knuckles first, when it clasps.
		held *= CFrame.Angles(0, 0, side * (0.030 * (grip.Hold - 0.4) + 0.022 * grip.Load + lies[3]))
		-- The road comes through the rim into a hand that holds it loosely.
		held *= CFrame.Angles(jolt.Y * 0.010 * (1.3 - grip.Hold), jolt.X * 0.012 * (1.3 - grip.Hold), 0)
		local open, tuck = LOOSE * (1 - math.clamp(grip.Hold, 0, 1)) + 0.07 * grip.Pull + 0.20 * eased, 0.5 * (math.clamp(grip.Hold, 0, 1) - 0.4)
		local first, loose = open + lies[4] * (1 - 0.6 * math.clamp(grip.Hold, 0, 1)) + 0.25 * grip.Pull, 0
		local fingers = grip.Fingers
		fingers[1], fingers[2] = first, open
		fingers[3] = open * (if open > 0 then 0.90 else 1)
		fingers[4] = fingers[3]
		local tips = grip.Tips
		for each, holds in fingers do
			tips[each] = holds
		end
		if grip.Lever > 0.005 then
			-- The last of the way is within the grip.
			local way = math.clamp((grip.Lever - 0.005) / 0.90, 0, 1)
			local gone = Soft(way / 0.06)
			local wanted
			held, wanted = Under(held, brake * CFrame.Angles(0, math.rad(-18), 0), frames[Slots.Wheel], way, grip.Haste)
			open += (wanted - open) * gone
			loose = Ramp(0.16, 0.36, way) * Ramp(0.80, 0.62, way)
			tuck += (0.4 * Ramp(0.05, 0.25, way) - tuck) * gone
			-- A hand that holds nothing is half closed, the first finger least.
			first += (open + 0.22 * loose - first) * gone
			for each, finger in FINGERS do
				fingers[each], tips[each] = Opened(finger, fingers[each], way, grip.Haste)
			end
		end

		local shoulder = toWorld * CFrame.new(Slots.Shoulder * V(side, 1, 1))
		-- A shoulder comes along when its hand reaches far. The right one drops as its hand goes over the top, and the elbow
		-- hangs: seen from the seat's camera that arm would lie across the hub.
		local over = math.clamp(math.sin(up), 0, 1)
		local reach = held.Position - shoulder.Position
		shoulder += reach.Unit * math.clamp((reach.Magnitude - 0.50) * 0.7, 0, 0.055) + V(0, (if side > 0 then -0.050 else 0.016) * over, 0)
		frames[if side > 0 then Slots.ShoulderRight else Slots.ShoulderLeft] = shoulder

		local wrist = held:PointToWorldSpace(Hand.Wrist * V(side, 1, 1))
		local pole = V(side * (0.62 + (if side > 0 then -0.10 else 0.25) * over), -1, 0.15)
		local upperFrame, foreFrame = Reach(shoulder.Position, wrist, pole)
		local slot = if side > 0 then Slots.UpperRight else Slots.UpperLeft
		frames[slot] = upperFrame
		-- The forearm's sleeve turns a little with the hand.
		local across = held:VectorToWorldSpace(Vector3.yAxis)
		local back = foreFrame.ZVector
		local handX = across:Cross(back)
		local twist = 0
		if handX.Magnitude > 0.2 then
			handX = handX.Unit * side
			twist = math.clamp(math.atan2(foreFrame.XVector:Cross(handX):Dot(back), foreFrame.XVector:Dot(handX)), -1.2, 1.2)
		end
		frames[slot + 1] = foreFrame * CFrame.Angles(0, 0, twist * 0.2)

		local bones = Hand.Bones
		frames[base + bones.Palm] = held
		-- The gauntlet leaves the wrist along the forearm, held back a little by the hand.
		local rest = held:VectorToWorldSpace(Hand.Arm * V(side, 1, 1))
		local along = (rest * 0.05 + back * 0.95).Unit
		frames[base + bones.Cuff] = CFrame.lookAlong(wrist, along, across)

		-- Fingers turn about the rim's own direction: open when the hand is under way, and a straight one to the paddle.
		local function Finger(root: Vector3, turned: number, slotOf: number, from: CFrame): CFrame
			local frame = from * CFrame.new(root * V(side, 1, 1)) * CFrame.Angles(0, side * turned, 0)
			frames[base + slotOf] = frame
			return frame * CFrame.new(-(root * V(side, 1, 1)))
		end
		grip.Open, grip.Tuck, grip.Loose, grip.Index = open, tuck, loose, first
		grip.Thumb = lies[5] * (1 - loose)
		local knuckles = Finger(Hand.Knuckles, -open * 0.8, bones.Fingers, held)
		Finger(Hand.Middles, -open * 1.1, bones.Tips, knuckles)
		local pulled = grip.Pull
		local indexFrame = Finger(Hand.Knuckles, if pulled > 0.01 then -math.max(open * 0.8, pulled * 0.75) else -open * 0.8, bones.Index, held)
		Finger(Hand.Middles, if pulled > 0.01 then -math.max(open * 1.1, pulled * 0.35) else -open * 1.1, bones.IndexTip, indexFrame)
		Finger(Hand.ThumbRoot, math.max(open, 0) * 0.7 - tuck * 0.35, bones.Thumb, held)
	end
end

return Driver
