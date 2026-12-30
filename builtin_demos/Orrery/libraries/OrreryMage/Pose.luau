--!strict
-- How she stands, as numbers that can be mixed: places in metres in her own space (+X her left, +Y up, +Z ahead), turns in
-- degrees, where +X nods and bends forward and +Y turns to her left.

export type Pose = {
	Hips: Vector3, -- moved from where they rest
	Turn: Vector3, -- of the hips
	Spine: Vector3,
	Chest: Vector3,
	Neck: Vector3,
	Head: Vector3,
	StaffAt: Vector3, -- where the right hand holds the staff
	StaffUp: Vector3, -- where the staff's head points
	StaffReach: Vector3, -- where the knuckles of that hand point
	Hold: number, -- 1 the staff is in her right hand, 0 the hand goes to RightAt
	RightAt: Vector3, -- the wrist
	RightFingers: Vector3,
	RightPalm: Vector3,
	RightElbow: Vector3, -- the side the elbow goes to
	RightCurl: number, -- 0 flat to 1 a fist
	LeftAt: Vector3,
	LeftFingers: Vector3,
	LeftPalm: Vector3,
	LeftElbow: Vector3,
	LeftCurl: number,
	LeftSpread: number, -- fingers apart, -1 to 1
	LeftPoint: number, -- 1 stretches the forefinger alone
	LeftFoot: Vector3, -- the ankle, and below its pitch and yaw
	LeftFootTurn: Vector3,
	RightFoot: Vector3,
	RightFootTurn: Vector3,
	Lids: number, -- 0 wide, 0.25 at ease, 1 shut
	Brow: number, -- -1 stern to 1 raised
	Jaw: number, -- degrees open
}

local v = Vector3.new

local Pose = {}

-- At ease, the staff planted beside her.
Pose.Rest = {
	Hips = v(0.012, -0.012, 0),
	Turn = v(0, 0, 0),
	Spine = v(1, 0, -1),
	Chest = v(-2, 0, 1),
	Neck = v(3, 0, 0),
	Head = v(1, 0, 0),
	StaffAt = v(-0.30, 1.07, 0.20),
	StaffUp = v(0.03, 1, -0.05),
	StaffReach = v(-0.35, 0.10, 1),
	Hold = 1,
	RightAt = v(-0.24, 0.96, 0.05),
	RightFingers = v(-0.1, -1, 0.15),
	RightPalm = v(1, 0, 0.1),
	RightElbow = v(-0.55, -0.6, -0.75),
	RightCurl = 0.86,
	LeftAt = v(0.255, 0.955, 0.03),
	LeftFingers = v(0.06, -1, 0.14),
	LeftPalm = v(-1, 0, 0.05),
	LeftElbow = v(0.5, -0.2, -0.9),
	LeftCurl = 0.28,
	LeftSpread = 0,
	LeftPoint = 0,
	LeftFoot = v(0.105, 0.085, 0.02),
	LeftFootTurn = v(0, 12, 0),
	RightFoot = v(-0.085, 0.085, -0.035),
	RightFootTurn = v(0, -14, 0),
	Lids = 0.22,
	Brow = 0,
	Jaw = 0,
} :: Pose

-- A pose that is another one but for what is named.
function Pose.With(from: Pose, changes: { [string]: Vector3 | number }): Pose
	local made: any = table.clone(from :: any)
	for key, value in changes do
		assert(made[key] ~= nil, `a pose has no {key}`)
		made[key] = value
	end
	return made
end

function Pose.Mix(a: Pose, b: Pose, share: number): Pose
	local made: any = {}
	for key, value in a :: any do
		local other = (b :: any)[key]
		made[key] = if type(value) == "number" then value + (other - value) * share else value:Lerp(other, share)
	end
	return made
end

return Pose
