--!strict
-- State policy: which state a character is in after it moved.
-- `CharacterController.Step` calls `States.Step(ctx, jumped, climbing,
-- swimming)` after `Motor`, and the engine commits the one state it stages together with the
-- movement. `Humanoid.StateChanged` fires when it changes.
--
-- `States.List` is evaluated top to bottom and the first entry whose `Test`
-- passes wins; ties are list order. An entry may declare:
--   Residence  seconds the state is held once entered; only entries above it
--              may take over sooner.
--   Cooldown   seconds after leaving it before it may be entered again
--              (measured from when the state after it began).
-- A state disabled with `Humanoid:SetStateEnabled(name, false)` is skipped
-- (`Dead` excepted). `Humanoid:ChangeState(name)` queues a request the
-- `Request` entry accepts for an enabled state; every request is consumed by
-- the step that saw it.
--
-- Customising: insert, remove or reorder entries in `States.List` from this
-- file, or replace the module. Tests take `(ctx, jumped, climbing,
-- swimming)` and must be pure functions of them.
local States = {}

export type Entry = {
	Name: string,
	Test: (ctx: any, jumped: boolean, climbing: boolean, swimming: boolean) -> boolean,
	Residence: number?,
	Cooldown: number?,
}

-- Horizontal speed above which a grounded character is running.
States.RunningSpeed = 0.1

local function horizontalSpeed(ctx: any): number
	local velocity: Vector3 = ctx.Velocity
	return Vector3.new(velocity.X, 0, velocity.Z).Magnitude
end

-- The first queued request for a state that is enabled, or nil.
local function acceptedRequest(ctx: any): string?
	for _, name in ctx.Requests do
		if not ctx.Disabled[name] then
			return name
		end
	end
	return nil
end

-- The state a request entry would commit, read by `Step` when it wins.
local REQUEST = "*Request"

States.List = {
	{
		Name = "Dead",
		Test = function(ctx: any): boolean
			return ctx.Humanoid.Health <= 0
		end,
	},
	{
		Name = "Physics",
		Test = function(ctx: any): boolean
			if #ctx.Requests > 0 then
				return acceptedRequest(ctx) == "Physics"
			end
			return ctx.State == "Physics"
		end,
	},
	{
		Name = REQUEST,
		Test = function(ctx: any): boolean
			return acceptedRequest(ctx) ~= nil
		end,
	},
	{
		Name = "Climbing",
		Test = function(_ctx: any, _jumped: boolean, climbing: boolean): boolean
			return climbing
		end,
	},
	{
		Name = "Jumping",
		Test = function(_ctx: any, jumped: boolean): boolean
			return jumped
		end,
	},
	{
		-- What a crest or a step of the bed brings up or lets down is held for a moment.
		Name = "Swimming",
		Residence = 0.2,
		Test = function(_ctx: any, _jumped: boolean, _climbing: boolean, swimming: boolean): boolean
			return swimming
		end,
	},
	{
		Name = "Freefall",
		Test = function(ctx: any): boolean
			return not ctx.Grounded
		end,
	},
	{
		Name = "Landed",
		Test = function(ctx: any): boolean
			return ctx.State == "Freefall" or ctx.State == "Jumping" or ctx.State == "Climbing"
		end,
	},
	{
		Name = "Running",
		Test = function(ctx: any): boolean
			return horizontalSpeed(ctx) > States.RunningSpeed
		end,
	},
	{
		Name = "Idle",
		Test = function(): boolean
			return true
		end,
	},
} :: { Entry }

-- Stages one state for one character through `ctx:SetState`.
function States.Step(ctx: any, jumped: boolean, climbing: boolean, swimming: boolean?)
	local current: string = ctx.State
	local elapsed: number = ctx.StateElapsed
	local holding = false
	for _, entry in States.List do
		if entry.Name == current and entry.Residence ~= nil and elapsed < entry.Residence then
			holding = true
		end
	end
	for _, entry in States.List do
		local name = entry.Name
		if holding and name == current then
			ctx:SetState(current)
			return
		end
		local enabled = name == "Dead" or name == REQUEST or not ctx.Disabled[name]
		local cooled = entry.Cooldown == nil or ctx.Previous ~= name or elapsed >= entry.Cooldown
		if enabled and cooled and entry.Test(ctx, jumped, climbing, swimming == true) then
			if name == REQUEST then
				ctx:SetState(acceptedRequest(ctx) :: string)
			else
				ctx:SetState(name)
			end
			return
		end
	end
end

return States
