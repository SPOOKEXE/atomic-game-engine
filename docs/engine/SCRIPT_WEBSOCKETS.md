# WebSockets in scripts

`WebSocketService` connects a game to a WebSocket server and lets a game be one,
in Luau and in JavaScript.

**Only server scripts have it**: on the `server` program, and in Studio on the
server side of Run and Play. `Connect` and `Listen` raise in a `LocalScript`, in
the client program even when it plays a game alone, in Studio plugins and the
command bar, and in data-factory hosts. A client that needs something from outside
asks its server with a RemoteEvent.

## Allowing it

A script opens nothing until the person running the program allows it:

```sh
server --game game.agame \
  --websocket-connect bots.example.com:9001 --websocket-listen 8080
```

[RUNNING.md](../../RUNNING.md#let-game-scripts-reach-other-machines) has every option
and the settings-file names. A script and a game file cannot read or change
the list. A call the list does not allow raises, and
the message names the option that would allow it.

- `bots.example.com` alone allows `ws://` on port 80 and `wss://` on port 443.
  `localhost` alone allows every port of this machine, and `localhost`, `127.0.0.1`
  and `[::1]` are the same host.
- A script must write any other host as the list has it. Letter case does not matter.
- `localhost` is not looked up. Another name is looked up once for each connection,
  and is refused when it resolves to this machine, a link-local or multicast address,
  or a cloud's metadata service. This machine is loopback and every address it has on
  a network, so use `localhost` for a service beside the server. A private address of
  another machine, such as `10.0.0.5`, is allowed.
- A listening port is on `127.0.0.1` unless the option names another address.
- `--websocket-listen` allows a port to every world. Two worlds, or two host
  processes, that ask for the same port get it once, and the second call raises.
- A web page can reach a port on the machine of the person viewing it. A browser
  sends the page's origin, and a server refuses every origin that
  `--websocket-origin` does not name.
- `wss://` checks the server's certificate the way
  [`https://` does](SCRIPT_HTTP.md#certificates). Nothing turns that off. The port
  is 443 when the URL has none.
- A program that is not a browser sends any origin or none, so an origin says nothing
  about who connects. Ask each client for a secret in its first message.
- One machine may take every place a server has. Limit connections for each address in
  the proxy.
- `Listen` speaks plain `ws://`. For clients outside this machine, put a TLS proxy
  such as nginx or Caddy in front of the port and give them its `wss://` address.

## A server

```lua
local WebSocketService = game:GetService("WebSocketService")

local server = WebSocketService:Listen(8080, { MaximumClients = 32 })
print("listening on", server.Port)

server.ClientConnected:Connect(function(client)
	client.MessageReceived:Connect(function(data, binary)
		client:Send(data)
	end)
	client.Closed:Connect(function(code, reason, clean)
		print(client.RemoteAddress, "left", code, reason)
	end)
end)
```

```js
const WebSocketService = game.GetService("WebSocketService");

const server = WebSocketService.Listen(8080, { MaximumClients: 32 });
print("listening on", server.Port);

server.ClientConnected.Connect((client) => {
	client.MessageReceived.Connect((data, binary) => {
		client.Send(data);
	});
	client.Closed.Connect((code, reason, clean) => {
		print(client.RemoteAddress, "left", code, reason);
	});
});
```

## A client

```lua
local socket = WebSocketService:Connect("wss://bots.example.com:9001/game?id=7")

socket.Opened:Connect(function()
	socket:Send("hello")
	socket:Send(buffer.fromstring("raw bytes"))
end)
socket.MessageReceived:Connect(function(data, binary)
	if typeof(data) == "buffer" then
		print(buffer.len(data), "bytes")
	else
		print(data)
		socket:Close(1000, "done")
	end
end)
socket.Error:Connect(function(message)
	warn(message)
end)
socket.Closed:Connect(function(code, reason, clean)
	print("closed", code, reason, clean)
end)
```

```js
const socket = WebSocketService.Connect("wss://bots.example.com:9001/game?id=7");

socket.Opened.Connect(() => {
	socket.Send("hello");
	socket.Send(new Uint8Array([1, 2, 3]));
});
socket.MessageReceived.Connect((data, binary) => {
	if (data instanceof ArrayBuffer) {
		print(data.byteLength, "bytes");
	} else {
		print(data);
		socket.Close(1000, "done");
	}
});
socket.Error.Connect((message) => warn(message));
socket.Closed.Connect((code, reason, clean) => print("closed", code, reason, clean));
```

## Members

| Member | What it is |
|---|---|
| `WebSocketService:Connect(url, options?)` | A `WebSocket` that is connecting. Options: `ConnectTimeout` in seconds, `MaximumMessageBytes`. |
| `WebSocketService:Listen(port, options?)` | A `WebSocketServer` that is listening. Options: `MaximumClients`, `MaximumMessageBytes`. |
| `WebSocket:Send(data, binary?)` | Queues one message. A string goes as text and a buffer, or an `ArrayBuffer` or typed array, as binary. `binary` overrides that. Returns `false` when the socket is not open. Raises for text that is not UTF-8 and for a message over the limit. |
| `WebSocket:Close(code?, reason?)` | Starts closing. The code is 1000 or from 3000 to 4999. The reason is at most 123 bytes. |
| `WebSocket.State` | `Enum.WebSocketState`: `Connecting`, `Open`, `Closing` or `Closed`. |
| `WebSocket.Url` | The URL it connects to. On a server's client, the path the client asked for. |
| `WebSocket.RemoteAddress` | The address and port of the other end. |
| `WebSocket.Opened` | The connection is open. |
| `WebSocket.MessageReceived` | `(data, binary)`. Text is a string, binary is a buffer or an `ArrayBuffer`. |
| `WebSocket.Error` | `(message)`: why the connection failed. `Closed` always follows. |
| `WebSocket.Closed` | `(code, reason, clean)`, once. `clean` is whether both ends agreed to close. |
| `WebSocketServer.Port` | The port it listens on, or 0 after `Close`. |
| `WebSocketServer.ClientConnected` | `(client)`: a `WebSocket` that is already open. |
| `WebSocketServer:Close()` | Stops listening and closes every client with 1001. |

- Signals fire inside `Heartbeat`, in the order things happened. Nothing arrives
  while a world is paused.
- Connect the handlers in the step that made the socket, or inside
  `ClientConnected`. A message that arrives with no handler connected is dropped.
- After a script calls `Close`, it hears `Closed` and nothing else.
- A socket closes when the script that opened it stops, when it is destroyed, and
  when its world ends. Sockets are not saved, cloned or replicated.
- There are no custom request headers, subprotocols or compression.

## Limits

A script may ask for less than these, not for more.

| Limit | Value | At the limit |
|---|---|---|
| Connections of one world, clients included | 256 | `Connect` raises. A new client is closed with 1013. |
| Servers of one world | 4 | `Listen` raises. |
| One message, either way | 1 MiB | `Send` raises. A peer that sends more is closed with 1009. |
| Received and waiting for `Heartbeat` | 4 MiB a connection | The connection is closed with 1013. |
| The same, for the whole world | 16 MiB | Only a connection with nothing waiting is heard. A new client is closed with 1013. |
| One message that has not all arrived | 1 MiB a connection, beside the two above | A peer that sends more is closed with 1009. |
| Sent and not yet taken by the peer | 4 MiB a connection, 32 MiB a server | The connection is closed with 1013. |
| Time to connect, TLS included | 10 seconds | `Error`, then `Closed` with 1006. |
| Time for a peer to finish its handshake | 5 seconds | It is dropped. |
| Silence | 30 seconds | A ping. After 30 seconds more the connection is closed with 1006. |

## Recordings

What arrives on a socket is not in a recording. A replay opens no sockets, so
`Connect` and `Listen` raise as they do when nothing is allowed. A recording made
with sockets allowed holds no end state, because a replay cannot reach it. The
server's log says both.
