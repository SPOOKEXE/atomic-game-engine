# Remote events and the world

A `RemoteEvent` call from the server is heard after the world it was sent in. The
same holds for `RemoteFunction` questions and answers from the server, and for chat.

```luau
-- Server
local door = Instance.new("Part")
door.Parent = workspace
news:FireClient(player, door)

-- Client
news.OnClientEvent:Connect(function(door)
	print(door.Parent) -- Workspace, on every network
end)
```

No `task.wait` and no `WaitForChild` is needed for an instance that came with the
call.

## What you can rely on

When a client hears an event, it has everything the server had changed when it sent
that event:

- every instance made before it, with its class, name, properties, attributes and
  parent;
- every instance destroyed before it is gone;
- every property and attribute written before it.

Events reach a client once, in the order the server sent them.

## What you can not rely on

**The position and the velocity of something the client already has may be older than
the event.** They are sent every tick and a lost one is not sent again, because the
next one is newer. An event that waited for them would come late on every bad network.
If the position matters, send it with the event:

```luau
news:FireClient(player, ball, ball.Position)
```

**The world may be newer than the event.** The server went on while the event was on
its way. A property may have a later value, and an instance may be gone.

**In a split world, what a script in another shard sends may be a few ticks early.** It
can name an instance that shard has only just made, and the argument is then `nil`.
Events from the shard the player is in are never early.

**An instance argument is `nil`** when it was destroyed by then, when it is out of the
client's view, or when the client may not see it. Check it before you use it.

## References that arrive

An instance can come a moment after a property that names it, such as
`ObjectValue.Value` or `Player.Character`. The property reads as `nil` until the
instance is there with its parent. Then its changed signal fires, although nobody
wrote it again:

```luau
link.Changed:Connect(function()
	if link.Value then
		print("here", link.Value.Name)
	end
end)
```

## What it costs

An event waits only while the client lacks something from before it: not only the
instance it names, but everything the server had changed by then. On a good network
that is nearly always nothing. On one that loses much, the client can be seconds
behind, and its events are as well.

`just network-scenario events poor` measures the added wait on any
[network](NETWORK_SIMULATION.md). With 200 moving parts, ten new parts and ten events a
second, for a minute:

| Network | Middle wait | Longest wait | Events too early without the rule, of 600 |
| --- | --- | --- | --- |
| broadband | 0 ms | 0 ms | 0 |
| wifi | 0 ms | 100 ms | 20 |
| mobile | 0 ms | 200 ms | 54 |
| dropouts | 0 ms | 633 ms | 139 |
| satellite | 0 ms | 2650 ms | 176 |
| poor | 317 ms | 2167 ms | 422 |
| congested | 1600 ms | 4983 ms | 586 |
| extreme | 9767 ms | 15167 ms | 536 |

A client that is far behind may have 2048 events or 4 MiB of them on the way. The
server keeps the rest, in order, until the client catches up. It keeps 4096 for each
player and drops the oldest past that, with a warning in the log.

## What does not wait

Every event waits like this: there is no unreliable one. The position and velocity of a
part the client already has do not wait for anything, so use those for what must be
quick and may skip a step, such as a cursor or the place of an effect. Make one anchored
part for it, move that part on the server, and let the client draw at its position.

## A player that goes elsewhere

- **Over the border of a split world:** the world goes on, so events that still wait
  are heard once the client has the world from its new server, before anything that
  server sends.
- **To another place:** what was sent before the teleport is heard before the client
  leaves.
- **When the connection ends:** events that were still on their way go with it.
