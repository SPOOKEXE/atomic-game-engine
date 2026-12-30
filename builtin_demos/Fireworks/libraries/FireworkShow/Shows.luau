--!strict
-- The shows the demo brings along. The first is the one it opens with.

local Document = require(script.Parent.Document)
local Parade = require(script.Parent.Parade)
local Score = require(script.Parent.Score)
local Starter = require(script.Parent.Starter)

export type Entry = { Id: string, Name: string, Make: (stock: Document.Stock, look: Score.Lookup) -> Document.Show }

local LIST: { Entry } = {
	{ Id = "Parade", Name = "Midnight Parade", Make = Parade.Show },
	{ Id = "NightField", Name = "Night Field", Make = function(stock: Document.Stock, look: Score.Lookup): Document.Show
		return Starter.Show(stock, look)
	end },
}

local Shows = {}
Shows.List = LIST

function Shows.Get(id: any): Entry?
	for _, entry in LIST do
		if entry.Id == id then
			return entry
		end
	end
	return nil
end

return Shows
