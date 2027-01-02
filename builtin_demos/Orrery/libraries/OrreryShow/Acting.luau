--!strict
-- What she does with her body when she casts. A film goes from one of these to the next, or to one that is a little other.

local Pose = require((script.Parent.Parent :: any).OrreryMage.Pose)

local v = Vector3.new

local Acting = {}

Acting.With = Pose.With
Acting.Rest = Pose.Rest

-- The staff upright before her, both hands on it, eyes shut.
Acting.Focus = Pose.With(Pose.Rest, {
	StaffAt = v(-0.02, 1.13, 0.33),
	StaffUp = v(0, 1, 0.03),
	StaffReach = v(0.75, 0.15, 0.7),
	RightElbow = v(-0.8, -0.7, -0.1),
	LeftAt = v(0.115, 1.27, 0.285),
	LeftFingers = v(-0.75, 0.1, 0.6),
	LeftPalm = v(-0.6, 0, -0.75),
	LeftElbow = v(0.8, -0.7, -0.1),
	LeftCurl = 0.8,
	Head = v(9, 0, 0),
	Neck = v(6, 0, 0),
	Lids = 1,
})

-- The staff as high as she can, the free hand low and open.
Acting.Raise = Pose.With(Pose.Rest, {
	StaffAt = v(-0.24, 1.72, 0.14),
	StaffUp = v(0.05, 1, 0.02),
	StaffReach = v(0.1, 0.9, 0.9),
	RightElbow = v(-0.9, -0.2, 0.2),
	LeftAt = v(0.44, 1.02, 0.10),
	LeftFingers = v(0.5, -0.75, 0.35),
	LeftPalm = v(-0.2, -0.25, 1),
	LeftElbow = v(0.3, 0.1, -1),
	LeftCurl = 0.12,
	LeftSpread = 0.8,
	Spine = v(-5, 0, 0),
	Chest = v(-7, 4, 0),
	Neck = v(-4, 0, 0),
	Head = v(-9, 0, 0),
	Lids = 0.08,
	Brow = 0.2,
})

-- Before a blow with the foot of the staff, and the blow.
Acting.Lift = Pose.With(Pose.Rest, {
	StaffAt = v(-0.22, 1.42, 0.30),
	StaffUp = v(0.02, 1, 0.04),
	Hips = v(0, 0.0, -0.02),
	Spine = v(-3, 0, 0),
	Chest = v(-4, 5, 0),
	LeftAt = v(0.34, 1.10, 0.16),
	LeftFingers = v(0.35, -0.6, 0.6),
	LeftPalm = v(-0.3, -0.7, 0.4),
	LeftSpread = 0.6,
	Brow = -0.5,
	Lids = 0.14,
})
Acting.Strike = Pose.With(Acting.Lift, {
	StaffAt = v(-0.20, 1.03, 0.36),
	StaffUp = v(0.02, 1, 0.10),
	Hips = v(0, -0.09, 0.03),
	Spine = v(9, 0, 0),
	Chest = v(7, 4, 0),
	Head = v(-8, 0, 0),
	LeftAt = v(0.42, 1.02, -0.05),
	LeftFingers = v(0.6, -0.7, -0.1),
	LeftPalm = v(-0.3, -0.7, 0.4),
	LeftFoot = v(0.16, 0.085, 0.16),
	RightFoot = v(-0.13, 0.085, -0.12),
	Brow = -0.9,
})

-- The staff drawn back over her side like a spear, then thrown forward at arm's length.
Acting.Draw = Pose.With(Pose.Rest, {
	StaffAt = v(-0.33, 1.20, -0.02),
	StaffUp = v(0.05, 0.75, 0.62),
	StaffReach = v(0.1, -0.5, 0.8),
	RightElbow = v(-0.6, -0.4, -0.8),
	Hips = v(0, -0.06, -0.06),
	Turn = v(0, -24, 0),
	Chest = v(-3, -16, 0),
	Neck = v(2, 18, 0),
	Head = v(0, 18, 0),
	LeftAt = v(0.10, 1.34, 0.47),
	LeftFingers = v(0, 0.85, 0.5),
	LeftPalm = v(0, -0.4, 1),
	LeftElbow = v(0.7, -0.7, 0),
	LeftCurl = 0.08,
	LeftSpread = 0.7,
	LeftFoot = v(0.12, 0.085, 0.24),
	RightFoot = v(-0.14, 0.085, -0.22),
	RightFootTurn = v(0, -42, 0),
	Brow = -0.7,
	Lids = 0.16,
})
Acting.Thrust = Pose.With(Acting.Draw, {
	StaffAt = v(-0.10, 1.30, 0.58),
	StaffUp = v(0.08, 0.52, 0.85),
	StaffReach = v(0, -0.7, 0.5),
	RightElbow = v(-0.8, -0.7, 0),
	Hips = v(0, -0.12, 0.12),
	Turn = v(0, 20, 0),
	Spine = v(8, 6, 0),
	Chest = v(5, 14, 0),
	Neck = v(-3, -16, 0),
	Head = v(-6, -18, 0),
	LeftAt = v(0.46, 1.08, -0.16),
	LeftFingers = v(0.7, -0.3, -0.5),
	LeftPalm = v(-0.2, -0.9, 0.2),
	LeftElbow = v(0.3, -0.2, -1),
	LeftFoot = v(0.13, 0.085, 0.36),
	RightFoot = v(-0.13, 0.10, -0.32),
	RightFootTurn = v(14, -34, 0),
	Brow = -1,
	Lids = 0.1,
	Jaw = 4,
})

-- The free hand held out flat, something rests over it.
Acting.Offer = Pose.With(Pose.Rest, {
	LeftAt = v(0.13, 1.17, 0.34),
	LeftFingers = v(-0.15, 0.12, 1),
	LeftPalm = v(0, 1, -0.1),
	LeftElbow = v(0.6, -0.8, -0.2),
	LeftCurl = 0.16,
	LeftSpread = 0.35,
	Neck = v(8, 6, 0),
	Head = v(9, 7, 0),
	Lids = 0.3,
})

-- The free hand pushed toward the target, palm first.
Acting.Push = Pose.With(Pose.Rest, {
	LeftAt = v(0.13, 1.37, 0.50),
	LeftFingers = v(-0.05, 1, 0.12),
	LeftPalm = v(0, -0.1, 1),
	LeftElbow = v(0.8, -0.6, 0),
	LeftCurl = 0.05,
	LeftSpread = 0.9,
	Turn = v(0, -12, 0),
	Chest = v(1, -14, 0),
	Neck = v(1, 12, 0),
	Head = v(0, 12, 0),
	LeftFoot = v(0.12, 0.085, 0.18),
	RightFoot = v(-0.12, 0.085, -0.14),
	Brow = -0.6,
	Lids = 0.14,
})

-- The free hand raised and shut to a fist.
Acting.Grip = Pose.With(Acting.Push, {
	LeftAt = v(0.20, 1.40, 0.36),
	LeftFingers = v(-0.1, 1, 0.05),
	LeftPalm = v(-0.3, 0, -1),
	LeftCurl = 1,
	LeftSpread = 0,
	Brow = -1,
})

-- Both arms wide, the staff out to her side, the face to the sky.
Acting.Open = Pose.With(Acting.Raise, {
	StaffAt = v(-0.56, 1.36, 0.10),
	StaffUp = v(-0.18, 1, 0.02),
	StaffReach = v(-0.7, 0.2, 0.6),
	RightElbow = v(-0.3, -0.9, -0.3),
	LeftAt = v(0.58, 1.40, 0.10),
	LeftFingers = v(0.8, 0.35, 0.3),
	LeftPalm = v(-0.2, 0.9, 0.4),
	LeftElbow = v(0.2, -1, -0.3),
	LeftCurl = 0.1,
	LeftSpread = 0.7,
	Chest = v(-9, 0, 0),
	Head = v(-13, 0, 0),
})

return Acting
