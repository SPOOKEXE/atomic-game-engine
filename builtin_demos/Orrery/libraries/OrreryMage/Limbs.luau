--!strict
--!native
-- Arms and legs that reach for a place. A limb bone points along its own -Y, and a turn by +X closes the joint under it.

local Limbs = {}

-- The frame of a bone at `at` that runs along `way`, with its joint closing toward `bend`.
local function Bone(at: Vector3, way: Vector3, bend: Vector3): CFrame
	local y = -way
	local z = -(bend - way * bend:Dot(way)).Unit
	return CFrame.fromMatrix(at, y:Cross(z), y, z)
end

-- Both bones of a limb from `root` to `goal`. `pole` is the side the elbow or knee goes to. A goal out of reach is
-- taken as far as the limb goes; the third answer is where it ends.
function Limbs.Reach(root: Vector3, goal: Vector3, pole: Vector3, upper: number, lower: number): (CFrame, CFrame, Vector3)
	local off = goal - root
	local far = math.clamp(off.Magnitude, math.abs(upper - lower) + 0.02, (upper + lower) * 0.998)
	local way = if off.Magnitude > 1e-4 then off.Unit else Vector3.new(0, -1, 0)
	local aside = pole - way * pole:Dot(way)
	aside = if aside.Magnitude > 1e-3 then aside.Unit else way:Cross(Vector3.xAxis).Unit
	local along = (upper * upper - lower * lower + far * far) / (2 * far)
	local out = math.sqrt(math.max(upper * upper - along * along, 0))
	local joint = root + way * along + aside * out
	local finish = root + way * far
	return Bone(root, (joint - root).Unit, -aside), Bone(joint, (finish - joint).Unit, -aside), finish
end

-- A hand's frame from where its fingers point and its palm looks.
function Limbs.Hand(at: Vector3, fingers: Vector3, palm: Vector3): CFrame
	local y = -fingers.Unit
	local z = -(palm - y * palm:Dot(y)).Unit
	return CFrame.fromMatrix(at, y:Cross(z), y, z)
end

-- How far `to` is turned round the Y axis of `from`, in radians.
function Limbs.Twist(from: CFrame, to: CFrame): number
	local x = from:VectorToObjectSpace(to.RightVector)
	return math.atan2(-x.Z, x.X)
end

return Limbs
