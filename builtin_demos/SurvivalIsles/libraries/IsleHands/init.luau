--!strict
-- What a survivor holds before their eyes: an axe on the right once they have one, and a lantern on the left while it
-- burns. Only their own machine makes these, so nobody else sees them.
--
--   local hands = IsleHands.New(IsleKit, player)
--   hands.Swing()                    -- the blow; false while the last one still goes
--   hands.Light()                    -- the lantern out or away, and whether it burns now
--   hands.Follow(camera, seconds, speed)   -- once a frame, or `nil` for a camera to put both away
local IsleHands = {}

-- Seconds of a blow, and the share of it that lifts the axe.
local BLOW, LIFT = 0.55, 0.38
local AXE = CFrame.new(0.34, -0.46, -0.6) * CFrame.Angles(math.rad(-34), math.rad(16), math.rad(16))
local RAISED = CFrame.new(0.36, -0.2, -0.46) * CFrame.Angles(math.rad(38), math.rad(-34), math.rad(-30))
local STRUCK = CFrame.new(0.02, -0.3, -0.86) * CFrame.Angles(math.rad(-78), math.rad(24), math.rad(28))
local LANTERN = Vector3.new(-0.34, -0.2, -0.62)

export type Hands = {
	Swing: () -> boolean,
	Light: () -> boolean,
	Follow: (camera: Camera?, seconds: number, speed: number) -> (),
}

local function ease(share: number): number
	return share * share * (3 - 2 * share)
end

function IsleHands.New(kit: any, player: Player): Hands
	-- The engine draws no shade of things this near to the eye well, and nobody misses it.
	local function hold(name: string): Model
		local made: Model = kit.Tool(name, nil)
		for _, part in made:GetDescendants() do
			if part:IsA("BasePart") then
				(part :: BasePart).CastShadow = false;
				(part :: BasePart).CanQuery = false
			end
		end
		return made
	end
	local axe, lantern = hold("Axe"), hold("Lantern")
	local flame = lantern:FindFirstChildWhichIsA("PointLight", true) :: PointLight?
	if flame ~= nil then
		-- Enough to find a way by. Its own cage would stand in the light.
		flame.Range, flame.Brightness, flame.Shadows = 17, 6, false
	end
	local since, burns, clock = BLOW, false, 0
	local way, sway, shown = 0, Vector3.zero, 0
	local before: Vector3? = nil

	local function axeAt(): CFrame
		if since >= BLOW then
			return AXE
		end
		local share = since / BLOW
		if share < LIFT then
			return AXE:Lerp(RAISED, ease(share / LIFT))
		elseif share < 0.62 then
			-- Down much faster than up.
			return RAISED:Lerp(STRUCK, ((share - LIFT) / (0.62 - LIFT)) ^ 1.7)
		end
		return STRUCK:Lerp(AXE, ease((share - 0.62) / 0.38))
	end

	return {
		Swing = function(): boolean
			if since < BLOW then
				return false
			end
			since = 0
			return true
		end,
		Light = function(): boolean
			burns = not burns
			return burns
		end,
		Follow = function(camera: Camera?, seconds: number, speed: number)
			since += seconds
			clock += seconds
			local hasAxe = camera ~= nil and ((player:GetAttribute("Axe") :: number?) or 0) > 0
			axe.Parent = (if hasAxe then workspace else nil) :: any
			lantern.Parent = (if camera ~= nil and burns then workspace else nil) :: any
			if camera == nil then
				before = nil
				return
			end
			local eye = camera.CFrame
			way += speed * seconds
			local pace = math.min(speed / 3, 1)
			local step = Vector3.new(math.sin(way * 2.2) * 0.012, -math.abs(math.cos(way * 2.2)) * 0.016, 0) * pace
			-- Hands come a little after the head.
			local look = eye.LookVector
			if before ~= nil then
				sway += eye:VectorToObjectSpace(before - look) * 0.35
			end
			before = look
			sway *= math.exp(-9 * seconds)
			sway = if sway.Magnitude > 0.09 then sway.Unit * 0.09 else sway
			shown += ((if hasAxe then 1 else 0) - shown) * (1 - math.exp(-8 * seconds))
			if hasAxe then
				axe:PivotTo(eye * CFrame.new(step + sway + Vector3.new(0, -0.5 * (1 - shown), 0)) * axeAt())
			end
			if burns then
				-- It hangs from the hand, upright however one looks.
				local at = eye:PointToWorldSpace(LANTERN + step + sway)
				local facing = math.atan2(-look.X, -look.Z)
				lantern:PivotTo(CFrame.new(at) * CFrame.Angles(math.sin(way * 2.2) * 0.07 * pace, facing, sway.X * 2.5))
				if flame ~= nil then
					flame.Brightness = 6 + 0.5 * math.noise(clock * 4, 5.1)
				end
			end
		end,
	}
end

return IsleHands
