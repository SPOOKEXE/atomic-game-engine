--!strict
-- A gloved right hand closed round the steering wheel's rim, in one skin with its gauntlet.
--
-- It is made in the rim's own frame: the rim runs along Y through the origin, X points out of the wheel and Z at the
-- driver. The left hand is this one in a mirror.

local Builder = require(script.Parent.Builder)
local Field = require(script.Parent.Field)

local Hand = {}

-- Which bone of a hand is which, counted from the hand's first.
Hand.Bones = { Palm = 0, Fingers = 1, Tips = 2, Index = 3, IndexTip = 4, Thumb = 5, Cuff = 6 }
Hand.Count = 7

-- Where the wrist bends, and which way the forearm leaves it when the car goes straight on: the glove is made bent so.
Hand.Wrist = Vector3.new(0.033, -0.031, 0.072)
Hand.Arm = Vector3.new(0.375, -0.783, 0.496).Unit
Hand.CuffLength = 0.120
-- What each moving bone turns about, all along the rim: the knuckles, the middle joints and the thumb's root.
Hand.Knuckles = Vector3.new(0.034, 0, -0.005)
Hand.Middles = Vector3.new(0.001, 0, -0.037)
Hand.ThumbRoot = Vector3.new(0.012, 0.004, 0.046)

local BONES = Hand.Bones
-- From the knuckles to the wrist, over the back of the hand.
local FOLDING = (Hand.Wrist - Hand.Knuckles).Unit

local function Around(degrees: number, reach: number, y: number): Vector3
	local angle = math.rad(degrees)
	return Vector3.new(math.cos(angle) * reach, y, -math.sin(angle) * reach)
end

-- Adds the hand under `builder.Place`. `first` is the bone of its palm.
function Hand.Build(builder: Builder.Builder, first: number, cell: number)
	local place = builder.Place
	builder.Place = CFrame.identity
	local cones: { Field.Cone } = {}
	-- `free` 1 tells the shader that it is the thumb, whose near side is hide and not grip.
	local function Add(from: Vector3, to: Vector3, start: number, finish: number, joint: number, melt: number?, free: number?)
		table.insert(cones, { From = place:PointToWorldSpace(from), To = place:PointToWorldSpace(to), Start = start, Finish = finish, Joint = first + joint, Melt = melt, Free = free })
	end

	local wrist, arm = Hand.Wrist, Hand.Arm
	-- Four fingers a hair apart, each three straight bones from its knuckle over the far side of the rim and back under
	-- the thumb, so that from inside the wheel their backs show and not their ends.
	local knuckles = { 0.0345, 0.0122, -0.0102, -0.0315 }
	local girth = { 0.0101, 0.0105, 0.0101, 0.0092 }
	for finger = 1, 4 do
		local y, thick = knuckles[finger], girth[finger]
		local index = finger == 1
		local short = if finger == 4 then 0.93 else 1
		local near, tips = if index then BONES.Index else BONES.Fingers, if index then BONES.IndexTip else BONES.Tips
		local off = 0.0168 + thick
		local root = Around(3 + finger, 0.0355, y)
		local middle = Around(83 * short + finger, off + 0.0105, y - 0.0010)
		local last = Around(141 * short + finger * 2, off + 0.0038, y - 0.0022)
		local tip = Around(190 * short + finger, off - 0.0004, y - 0.0032)
		Add(root, middle, thick * 1.10, thick * 1.04, near, 0.0012)
		Add(middle, last, thick * 1.05, thick * 0.98, tips, 0.0012)
		Add(last, tip, thick * 0.99, thick * 0.90, tips, 0.0012)
		-- The back of the hand, from this knuckle to the wrist.
		local spread = Vector3.new(0, (2.5 - finger) * 0.0085, 0)
		Add(root + Vector3.new(-0.0015, 0, 0.002), wrist + spread + Vector3.new(0.001, 0.004, -0.012), thick * 1.16, 0.0175, BONES.Palm, 0.008)
	end
	Add(Vector3.new(0.028, 0.016, 0.022), Vector3.new(0.026, -0.03, 0.036), 0.0155, 0.017, BONES.Palm, 0.01)
	-- The ball of the thumb, and the thumb across the near side of the rim, over the ends of the fingers.
	local root = Hand.ThumbRoot
	Add(wrist + Vector3.new(-0.006, 0.006, -0.01), root, 0.0205, 0.0165, BONES.Palm, 0.012, 1)
	local joint, tip = Vector3.new(-0.0040, 0.0205, 0.0345), Vector3.new(-0.0325, 0.0265, 0.0265)
	Add(root, joint, 0.0158, 0.0124, BONES.Thumb, 0.007, 1)
	Add(joint, tip, 0.0126, 0.0104, BONES.Thumb, 0.003, 1)
	-- The skin between the thumb and the first finger.
	Add(Vector3.new(0.014, 0.014, 0.036), Vector3.new(0.027, 0.03, 0.014), 0.0115, 0.011, BONES.Palm, 0.014, 1)

	-- Two cones side by side make the wrist and the gauntlet wider than they are thick.
	local across = (Vector3.yAxis - arm * arm.Y).Unit
	local finish = wrist + arm * Hand.CuffLength
	for _, side in { -1, 1 } do
		local off = across * side
		Add(wrist + off * 0.010 - arm * 0.012, wrist + off * 0.009 + arm * 0.022, 0.0205, 0.0235, BONES.Palm, 0.013)
		Add(wrist + off * 0.010 + arm * 0.020, finish + off * 0.008 + arm * 0.03, 0.0265, 0.0425, BONES.Cuff, 0.010)
	end
	local hollow: Field.Cone = {
		From = place:PointToWorldSpace(wrist + arm * 0.085),
		To = place:PointToWorldSpace(finish + arm * 0.03),
		Start = 0.026,
		Finish = 0.0385,
		Joint = 0,
	}

	local back = place:Inverse()
	Field.Mesh(builder, cones, {
		Cell = cell,
		Melt = 0.007,
		WeightReach = 0.0035,
		Crease = 0.007,
		-- Soft leather that bunches where the wrist bends, and a stiff gauntlet with shallow waves.
		Bumps = function(at: Vector3): number
			local own = back:PointToWorldSpace(at)
			local down = (own - wrist):Dot(arm)
			local side = own:Dot(across)
			local front = own:Dot(across:Cross(arm))
			local bunch = math.exp(-((down - 0.012) / 0.02) ^ 2)
			local rings = math.noise(down * 95 + side * 16, front * 28, side * 22)
			local hang = math.noise(side * 46 + down * 9, front * 46 - down * 7, down * 14)
			local loose = math.clamp((down - 0.01) / 0.05, 0, 1)
			local small = math.noise(own.X * 90, own.Y * 90, own.Z * 90)
			-- Loose hide on the back of the hand is pushed into folds across it, most behind the knuckles.
			local behind = (own - Hand.Knuckles):Dot(FOLDING)
			local over = math.clamp((own.X - 0.022) / 0.012, 0, 1) * math.clamp((0.010 - down) / 0.012, 0, 1)
			local ridge = 1 - math.abs(math.noise(behind * 62 + own.Y * 9, own.Y * 24 + 3, 5.5)) * 3.2
			local pushed = over * math.max(ridge, 0) ^ 2 * 0.0026
			return bunch * rings * 0.0042 + loose * hang * 0.0022 + small * 0.0005 + pushed
		end,
		Cut = function(at: Vector3): number
			local own = back:PointToWorldSpace(at)
			local past = (own - finish):Dot(arm)
			return if past > -0.045 then math.max(past, -Field.Distance(hollow, at)) else past
		end,
		Open = function(at: Vector3): number
			-- Skin against the rim is dark.
			local own = back:PointToWorldSpace(at)
			return math.clamp((Vector2.new(own.X, own.Z).Magnitude - 0.014) / 0.02, 0.1, 1)
		end,
	})
	-- A ball in the joint: where the wrist bends far, hide shows between palm and gauntlet and no dark slit.
	local joint = CFrame.fromMatrix(wrist, across, arm:Cross(across), across:Cross(arm:Cross(across)))
	builder.Place = place * joint
	builder.Joint = first + BONES.Palm
	builder:Grid(12, 18, function(u, v)
		local around, down = u * 2 * math.pi, (v - 0.5) * math.pi
		return Vector3.new(math.cos(around) * math.cos(down) * 0.0290, math.sin(around) * math.cos(down) * 0.0205, math.sin(down) * 0.026)
	end, { Wrap = true })
	builder.Place = place
end

return Hand
