--!strict
-- Long joint and weld chains pushed past the physics joint cap.
--
-- Physics solves at most 4,096 joint rows a tick (`JointInstance`,
-- `WeldConstraint` and every `Constraint` counted together). Past the cap the
-- lowest entity ids are solved and the rest sit out as if disabled, so the
-- world keeps running instead of faulting. Joints are created in order, so the
-- last ones built are the ones left out: their links drop to the ground, and
-- deleting joints lets them back in on the next tick.
--
-- What it builds, in creation order:
--   bridge     a hinged plank deck between two posts
--   chains     two rows of 40-link chains hanging from anchored hooks, cycling
--              through four kinds: ball sockets, hinges, a welded rope
--              (`WeldConstraint`) on a ball socket, and a legacy `Weld` rope on a
--              hinge. Every chain starts horizontal and swings down.
--
-- The total joint count comes from `workspace:GetAttribute("JointChainCount")`
-- when it is set before the script runs, and defaults to 4,200 so 104 joints
-- sit past the cap. Active and inactive counts, read from each joint's `Active`
-- property, are printed when they change, shown on screen, and published as
-- the `JointChainActive` and `JointChainInactive` workspace attributes.
--
-- Run it:
--
--     client --script JointChainStress.luau
--     just joint-chain-stress

local RunService = game:GetService("RunService")
local StarterGui = game:GetService("StarterGui")
local Players = game:GetService("Players")

local CAP = 4096
local authored = workspace:GetAttribute("JointChainCount")
local TOTAL = if typeof(authored) == "number" and authored >= 0 then math.floor(authored) else 4200

local LINKS = 40
local CHAINS_PER_ROW = 53
local CHAIN_SPACING = 2.5
local ROW_SPACING = 45
local HOOK_HEIGHT = 46
-- Centre to centre along a chain. The links are shorter than this, so a
-- straight chain starts with every neighbour apart.
local PITCH = 1.0
local LINK_SIZE = Vector3.new(0.5, 0.5, 0.6)
local BRIDGE_PLANKS = 30

local joints: { Instance } = {}

local function part(name: string, size: Vector3, frame: CFrame, colour: Color3, anchored: boolean): Part
	local object = Instance.new("Part")
	object.Name = name
	object.Size = size
	object.CFrame = frame
	object.Color = colour
	object.Anchored = anchored
	object.Parent = workspace
	return object
end

local function attach(owner: Part, frame: CFrame): Attachment
	local attachment = Instance.new("Attachment")
	attachment.CFrame = frame
	attachment.Parent = owner
	return attachment
end

-- Joins two parts with a constraint class through attachments at the given
-- local frames. Returns false once the requested total is reached.
type ConstraintKind = "HingeConstraint" | "BallSocketConstraint"
local function constrain(kind: ConstraintKind, first: Part, firstAt: CFrame, second: Part, secondAt: CFrame): boolean
	if #joints >= TOTAL then
		return false
	end
	local joint: Constraint = Instance.new(kind)
	joint.Attachment0 = attach(first, firstAt)
	joint.Attachment1 = attach(second, secondAt)
	joint.Parent = second
	table.insert(joints, joint)
	return true
end

local function weld(first: Part, second: Part): boolean
	if #joints >= TOTAL then
		return false
	end
	local joint = Instance.new("WeldConstraint")
	joint.Part0 = first
	joint.Part1 = second
	joint.Parent = second
	table.insert(joints, joint)
	return true
end

local function legacyWeld(first: Part, second: Part): boolean
	if #joints >= TOTAL then
		return false
	end
	local joint = Instance.new("Weld")
	joint.Part0 = first
	joint.Part1 = second
	joint.C0 = CFrame.new(0, 0, PITCH)
	joint.Parent = second
	table.insert(joints, joint)
	return true
end

part("Baseplate", Vector3.new(220, 1, 160), CFrame.new(0, -0.5, 40), Color3.fromRGB(70, 74, 70), true)

-- --- bridge --------------------------------------------------------------------
--
-- Planks run along X between two posts. A hinge's free axis is its attachment's
-- X axis, turned here to point along Z so the deck sags under gravity.

local ALONG_Z = CFrame.Angles(0, -math.pi / 2, 0)
local bridgeStart = -BRIDGE_PLANKS * PITCH / 2
local westPost = part(
	"Bridge West Post",
	Vector3.new(1, 12, 4),
	CFrame.new(bridgeStart - 0.5, 6, -12),
	Color3.fromRGB(90, 70, 50),
	true
)
local eastPost = part(
	"Bridge East Post",
	Vector3.new(1, 12, 4),
	CFrame.new(bridgeStart + BRIDGE_PLANKS * PITCH + 0.5, 6, -12),
	Color3.fromRGB(90, 70, 50),
	true
)
local previous: Part = westPost
local previousEnd = CFrame.new(0.5, 5.8, 0) * ALONG_Z
for index = 1, BRIDGE_PLANKS do
	local plank = part(
		"Bridge Plank",
		Vector3.new(0.9, 0.3, 4),
		CFrame.new(bridgeStart + (index - 0.5) * PITCH, 11.8, -12),
		Color3.fromRGB(150, 110, 70),
		false
	)
	constrain("HingeConstraint", previous, previousEnd, plank, CFrame.new(-PITCH / 2, 0, 0) * ALONG_Z)
	previous = plank
	previousEnd = CFrame.new(PITCH / 2, 0, 0) * ALONG_Z
end
constrain("HingeConstraint", previous, previousEnd, eastPost, CFrame.new(-0.5, 5.8, 0) * ALONG_Z)

-- --- chains --------------------------------------------------------------------

local KINDS = { "ball socket", "hinge", "welded rope", "legacy weld rope" }
local COLOURS = {
	Color3.fromRGB(200, 90, 70),
	Color3.fromRGB(80, 150, 210),
	Color3.fromRGB(210, 180, 70),
	Color3.fromRGB(120, 190, 110),
}
local HALF = CFrame.new(0, 0, PITCH / 2)
local BACK = CFrame.new(0, 0, -PITCH / 2)

local chain = 0
while #joints < TOTAL do
	local row = chain // CHAINS_PER_ROW
	local column = chain % CHAINS_PER_ROW
	local kind = chain % #KINDS + 1
	local x = (column - (CHAINS_PER_ROW - 1) / 2) * CHAIN_SPACING
	local hookAt = Vector3.new(x, HOOK_HEIGHT, row * ROW_SPACING)
	local hook = part("Hook", Vector3.new(1, 1, 1), CFrame.new(hookAt), Color3.fromRGB(60, 60, 66), true)

	previous = hook
	for link = 1, LINKS do
		local body = part(
			KINDS[kind],
			LINK_SIZE,
			CFrame.new(hookAt + Vector3.new(0, 0, link * PITCH)),
			COLOURS[kind],
			false
		)
		local joined
		if link == 1 or kind <= 2 then
			-- Hinges in this chain turn about X, so it swings in the YZ plane.
			local class: ConstraintKind = if kind == 2 or kind == 4 then "HingeConstraint" else "BallSocketConstraint"
			joined = constrain(class, previous, HALF, body, BACK)
		elseif kind == 3 then
			joined = weld(previous, body)
		else
			joined = legacyWeld(previous, body)
		end
		if not joined then
			body:Destroy()
			break
		end
		previous = body
	end
	chain += 1
end

-- --- counts --------------------------------------------------------------------

local screen = Instance.new("ScreenGui")
screen.Name = "Joint Chain Counts"
local localPlayer = Players.LocalPlayer
local playerGui = if localPlayer then localPlayer:FindFirstChild("PlayerGui") else nil
screen.Parent = if playerGui then playerGui else StarterGui

local label = Instance.new("TextLabel")
label.Name = "Counts"
label.BackgroundColor3 = Color3.new(0, 0, 0)
label.BackgroundTransparency = 0
label.Position = UDim2.new(0, 12, 0, 12)
label.Size = UDim2.new(0, 360, 0, 24)
label.TextColor3 = Color3.new(1, 1, 1)
label.TextSize = 14
label.Parent = screen

local shownActive = -1
local function show(active: number)
	local inactive = #joints - active
	workspace:SetAttribute("JointChainActive", active)
	workspace:SetAttribute("JointChainInactive", inactive)
	label.Text = `joints {#joints}  active {active}  inactive {inactive}  cap {CAP}`
	if active ~= shownActive then
		shownActive = active
		print(`joint chains: {#joints} joints, {active} active, {inactive} inactive past the {CAP} cap`)
	end
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local eye = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if eye then
	eye:SetAttribute("Name", "JointChainCamera")
	eye:SetAttribute("FieldOfView", 60)
	eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 55, -95), Vector3.new(0, 20, 30)))
end

print(`joint chains: {chain} chains and a {BRIDGE_PLANKS} plank bridge, {#joints} joints against the {CAP} cap`)

-- Reading every joint in one beat would stall that beat, so a count is spread
-- over a few of them. The first starts after half a second, once physics has
-- counted the cap, and then one starts every second.
local COUNT_BEATS = 12
local perBeat = math.max(1, math.ceil(#joints / COUNT_BEATS))
local sinceCount = 0.5
local nextJoint = 0
local counted = 0
RunService.Heartbeat:Connect(function(delta: number)
	sinceCount += delta
	if nextJoint == 0 then
		if sinceCount < 1 then
			return
		end
		sinceCount = 0
		nextJoint = 1
		counted = 0
	end
	local last = math.min(nextJoint + perBeat - 1, #joints)
	for index = nextJoint, last do
		if (joints[index] :: any).Active then
			counted += 1
		end
	end
	if last < #joints then
		nextJoint = last + 1
	else
		nextJoint = 0
		show(counted)
	end
end)
