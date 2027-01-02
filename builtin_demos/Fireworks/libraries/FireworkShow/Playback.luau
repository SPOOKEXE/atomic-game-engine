--!strict
-- Fires a show. It keeps the show's clock, sends up what is due and takes away what has burnt
-- out. Everybody sees the same, as the effects and the music are the server's.
--
-- The clock is told in three attributes of Workspace, which an editor reads every frame:
-- `ShowPlaying`, `ShowAt` (the second it stood at) and `ShowSince` (the server's time then).

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Document = require(script.Parent.Document)
local Tracks = require(script.Parent.Tracks)
type Show = Document.Show
type Cue = Document.Cue

-- More than this many shells at once are too many for the particles: the one nearest its end goes.
local MOST = 96

export type Work = { Id: string, Preset: any, Lift: number, Burn: number }
export type Kit = { Shell: any, Racks: any, Work: (id: string) -> Work? }
type Shot = { Effect: VisualEffect, BurstAt: number?, OverAt: number }
export type Playback = {
	Play: (at: number?) -> (),
	Pause: (at: number?) -> (),
	Clock: () -> number,
	Load: (show: Show) -> (),
	Fire: (cue: Cue, foot: CFrame, rack: string) -> (),
	Clear: () -> (),
	Lights: (on: boolean) -> (),
	Ready: (work: string) -> (),
	Step: () -> (),
	Playing: boolean,
}

local Playback = {}

function Playback.New(kit: Kit): Playback
	local self = {} :: Playback
	self.Playing = false
	local show: Show, line: { Cue } = Document.New(""), {}
	-- The next of `line` to fire, and where the clock stood when.
	local due, at, since = 1, 0, 0
	local lit, bursts = true, 0
	local shots: { Shot } = {}

	-- One of each is made here, out of the world, and what flies is a clone of it.
	local store = Instance.new("Folder")
	store.Name = "FireworkShells"
	store.Parent = ReplicatedStorage
	local templates: { [string]: VisualEffect } = {}
	local function Template(work: Work): VisualEffect
		local made = templates[work.Id]
		if made == nil then
			made = kit.Shell.Build(work.Preset) :: VisualEffect
			kit.Shell.Lights(made, lit)
			made.Parent = store
			templates[work.Id] = made
		end
		return made
	end

	local music = Instance.new("Sound")
	music.Name = "ShowMusic"
	music.Parent = workspace

	local function Tell()
		workspace:SetAttribute("ShowPlaying", self.Playing)
		workspace:SetAttribute("ShowAt", at)
		workspace:SetAttribute("ShowSince", since)
	end
	function self.Clock(): number
		return if self.Playing then at + workspace:GetServerTimeNow() - since else at
	end
	-- The first cue that is not over yet at a second.
	local function Find(time: number)
		due = #line + 1
		for index, cue in line do
			if cue.Time >= time then
				due = index
				break
			end
		end
	end
	local function Music()
		local track = Tracks.Get(show.Track)
		music.Volume = show.Volume
		local id = if track ~= nil then track.Sound else ""
		if music.SoundId ~= id then
			music.SoundId = id
		end
		local now = self.Clock()
		if track ~= nil and self.Playing and now < track.Seconds then
			music.TimePosition = now
			music:Play()
		else
			music:Stop()
		end
	end

	function self.Play(from: number?)
		at = math.clamp(from or self.Clock(), 0, show.Seconds)
		if at >= show.Seconds - 0.05 then
			at = 0
		end
		self.Clear()
		self.Playing, since = true, workspace:GetServerTimeNow()
		Find(at)
		Music()
		Tell()
	end
	function self.Pause(where: number?)
		at = math.clamp(where or self.Clock(), 0, show.Seconds)
		self.Playing, since = false, workspace:GetServerTimeNow()
		self.Clear()
		Music()
		Tell()
	end
	-- Fires what is due.
	local function Due(clock: number)
		while due <= #line and line[due].Time <= clock do
			local cue = line[due]
			due += 1
			local place = Document.Place(show, cue.Place)
			if place ~= nil then
				self.Fire(cue, Document.Foot(place), place.Rack)
			end
		end
	end
	function self.Load(new: Show)
		local old = show
		if self.Playing then
			-- What the last step has not come to yet is not lost to the edit.
			Due(self.Clock())
		end
		show = new
		if old.Cues ~= new.Cues then
			-- Nothing is fired twice, nor late, by an edit while it plays.
			line = Document.Sorted(new)
			Find(self.Clock())
		end
		if old.Track ~= new.Track then
			Music()
		else
			music.Volume = new.Volume
		end
	end

	function self.Clear()
		for _, shot in shots do
			shot.Effect:Destroy()
		end
		table.clear(shots)
		workspace:SetAttribute("FireworksShots", 0)
	end
	function self.Lights(on: boolean)
		lit = on
		for _, template in templates do
			kit.Shell.Lights(template, on)
		end
		for _, shot in shots do
			kit.Shell.Lights(shot.Effect, on)
		end
		workspace:SetAttribute("FireworksLights", on)
	end
	function self.Ready(id: string)
		local work = kit.Work(id)
		if work ~= nil then
			Template(work)
		end
	end

	function self.Fire(cue: Cue, foot: CFrame, rack: string)
		local work, kind = kit.Work(cue.Work), kit.Racks.Get(rack)
		if work == nil or kind == nil then
			return
		end
		if #shots >= MOST then
			local ends = 1
			for index, shot in shots do
				ends = if shot.OverAt < shots[ends].OverAt then index else ends
			end
			(table.remove(shots, ends) :: Shot).Effect:Destroy()
		end
		local effect = Template(work):Clone() :: VisualEffect
		effect.CFrame = kit.Racks.Mouth(kind, foot, cue.Lean, cue.Near, cue.Id)
		effect.Parent = workspace
		effect:Play()
		local now = workspace:GetServerTimeNow()
		local preset = work.Preset
		table.insert(shots, {
			Effect = effect,
			BurstAt = if #preset.Pops > 0 or preset.Mine ~= nil then now + preset.Launch.Time else nil,
			OverAt = now + kit.Shell.Length(preset),
		})
		workspace:SetAttribute("FireworksPreset", preset.Name)
		workspace:SetAttribute("FireworksShots", #shots)
	end

	function self.Step()
		local now = workspace:GetServerTimeNow()
		if self.Playing then
			local clock = self.Clock()
			Due(clock)
			if clock >= show.Seconds then
				-- What still burns goes on burning over the start of the next round.
				at, since = 0, now
				Find(0)
				Music()
				Tell()
			end
		end
		for index = #shots, 1, -1 do
			local shot = shots[index]
			if shot.BurstAt ~= nil and now >= shot.BurstAt then
				shot.BurstAt = nil
				bursts += 1
				workspace:SetAttribute("FireworksBursts", bursts)
			end
			if now >= shot.OverAt then
				shot.Effect:Destroy()
				table.remove(shots, index)
				workspace:SetAttribute("FireworksShots", #shots)
			end
		end
	end

	workspace:SetAttribute("FireworksShots", 0)
	workspace:SetAttribute("FireworksBursts", 0)
	workspace:SetAttribute("FireworksLights", lit)
	Tell()
	return self
end

return Playback
