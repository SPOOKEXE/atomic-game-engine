--!strict
-- Confetti off the edge of a panel: clockwise angles, 0 up, Y down, pixels.
-- A click handler belongs in a LocalScript; this bursts on its own.

local Players = game:GetService("Players")
local player = Players.LocalPlayer
assert(player, "needs a client")

local screen = Instance.new("ScreenGui")
screen.Parent = player:WaitForChild("PlayerGui", 10) :: Instance

local card = Instance.new("Frame")
card.Name = "Card"
card.Size = UDim2.new(0, 200, 0, 40)
card.Position = UDim2.new(0.5, -100, 0.5, -20)
card.Parent = screen

local paper = Instance.new("ParticleEmitter2D")
paper.Shape = Enum.ParticleEmitter2DShape.Border
paper.EmissionMode = Enum.ParticleEmitter2DMode.Outward
paper.Speed = NumberRange.new(80, 220)
paper.Acceleration = Vector2.new(0, 400)
paper.Color = ColorSequence.new(Color3.fromRGB(255, 220, 140), Color3.fromRGB(255, 90, 30))
paper.BlendMode = Enum.ParticleBlendMode.Additive
paper.SoftParticles = false
paper.Rate = 0
paper.Parent = card

task.wait(0.2)
paper:Emit(60)
print(`burst 60 on {paper.Parent and paper.Parent.Name}, rate {paper.Rate}`)
