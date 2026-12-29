--!strict
-- One block baked into welded bricks, then its bottom row knocked out.

local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

PhysicsService:SetDestructionLimits({ PiecesPerTick = 64, FallenPieces = 200 })

local ground = Instance.new("Part")
ground.Anchored = true
ground.Size = Vector3.new(30, 1, 30)
ground.Position = Vector3.new(0, -0.5, 0)
ground.Parent = workspace

local wall = Instance.new("BreakGroup")
wall.DebrisLifetime = 5
wall.MaximumDebris = 50
wall.Parent = workspace

local block = Instance.new("Part")
block.Anchored = true
block.Size = Vector3.new(6, 4, 1)
block.Position = Vector3.new(0, 2, 0)
block.BreakImpulse = 20
block.Parent = workspace

-- The block is replaced by pieces under the group, welded to each other and the ground.
print(`baked {wall:BakePieces(block, Vector3.new(6, 4, 1), ground)} bricks`)

local frame = 0
RunService.Heartbeat:Connect(function()
	frame += 1
	if frame == 5 then
		local fell = 0
		for _, piece in wall:GetChildren() do
			if piece:IsA("BasePart") and (piece :: Part).Position.Y < 1 then
				fell += wall:BreakPiece(piece)
			end
		end
		print(`let go {fell} bricks, the unsupported ones included`)
	end
end)
