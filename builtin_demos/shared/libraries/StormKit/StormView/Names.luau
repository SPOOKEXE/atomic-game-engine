--!strict
-- What the two halves of a storm demo find each other by, in `ReplicatedStorage`.
return table.freeze({
	-- The folder whose attributes tell the panel and the sounds how things stand.
	STATE = "StormState",
	-- What a button asks for goes to the server, and each stroke of lightning to the players.
	CONTROL = "StormControl",
	STRIKE = "StormStrike",
})
