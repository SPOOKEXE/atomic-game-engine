# HTTP requests in scripts

`HttpService` sends HTTP and HTTPS requests to other servers, in Luau and in
JavaScript.

**Only server scripts have it**: on the `server` program, and in Studio on the
server side of Run and Play. A request raises in a `LocalScript`, in the client
program even when it plays a game alone, in Studio plugins and the command bar, and
in data-factory hosts. A client that needs something from outside asks its server
with a RemoteFunction.

## Allowing it

A script reaches nothing until the person running the program allows it:

```sh
server --game game.agame --http-request api.example.com
```

[RUNNING.md](../../RUNNING.md#let-game-scripts-reach-other-machines) has every
option and the settings-file names. A script and a game file cannot read or change
the list. A request the list does not allow raises, and the message names the option
that would allow it.

- `api.example.com` allows `http://` on port 80 and `https://` on port 443. Write
  `api.example.com:8080` for another port, and `api.example.com:*` for any port.
- `localhost` allows every port of this machine, for `http://` and `https://`.
  `localhost:3000` allows one. `localhost`, `127.0.0.1` and `[::1]` are the same
  host, on the list and in a script. A service that listens on only one of IPv4 and
  IPv6 is reached through the name `localhost`, which tries both.
- `https://localhost` needs a certificate for `localhost` from an authority that
  `--tls-ca` names, or use `http://`.
- A script must write any other host as the list has it. Letter case does not matter.
- `localhost` is not looked up. Another name is looked up once for each request, and
  is refused when it resolves to this machine, a link-local or multicast address, or a
  cloud's metadata service. This machine is loopback and every address it has on a
  network, so use `localhost` for a service beside the server. A private address of
  another machine, such as `10.0.0.5`, is allowed.
- `--http-request` and `--websocket-connect` are two lists. Neither allows the other.

## A request

```lua
local HttpService = game:GetService("HttpService")

local ok, response = pcall(function()
	return HttpService:RequestAsync({
		Url = "https://api.example.com/scores",
		Method = "POST",
		Headers = { ["Content-Type"] = "application/json" },
		Body = HttpService:JSONEncode({ player = 7, score = 1200 }),
	})
end)

if not ok then
	warn("no response:", response)
elseif response.Success then
	print(HttpService:JSONDecode(response.Body).rank)
else
	warn("the server said", response.StatusCode, response.StatusMessage)
end
```

```js
const HttpService = game.GetService("HttpService");

async function send() {
	const response = await HttpService.RequestAsync({
		Url: "https://api.example.com/scores",
		Method: "POST",
		Headers: { "Content-Type": "application/json" },
		Body: HttpService.JSONEncode({ player: 7, score: 1200 }),
	});
	if (response.Success) {
		print(HttpService.JSONDecode(response.Body).rank);
	} else {
		warn("the server said", response.StatusCode, response.StatusMessage);
	}
}
send().catch((error) => warn("no response:", error.message));
```

The script waits. In Luau the call yields. In JavaScript it returns a promise, and
`await` needs an `async` function around it.
Scripts continue inside `Heartbeat`, in the order their requests ended. Nothing
arrives while a world is paused.

| Option | What it is |
|---|---|
| `Url` | `http://` or `https://`. Required. No user name, password or `#fragment`. |
| `Method` | `GET`, the default, or `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE` or `OPTIONS`. |
| `Headers` | Strings by name. |
| `Body` | A string, or a buffer in Luau and an `ArrayBuffer` or typed array in JavaScript. `GET` and `HEAD` take none. |
| `Binary` | `true` gives the response's body as a buffer or an `ArrayBuffer`. |
| `Timeout` | Seconds for the whole request. The host's limit is the most it can be. |

| Response | What it is |
|---|---|
| `Success` | Whether the status is from 200 to 299. |
| `StatusCode`, `StatusMessage` | Such as 404 and `Not Found`. The message can be empty. |
| `Headers` | Strings by name, in lower case. A repeated name is joined with `, `, and `set-cookie` with a line break. |
| `Body` | A string. A Luau string holds any bytes. A JavaScript one is decoded as UTF-8, so ask for `Binary` when the body is not text. |

- A status such as 404 is a response. The call raises when there is none: the
  address is not allowed or not found, the certificate is wrong, the time is over,
  or the server's answer is broken or cut short.
- An option with another name raises.
- **A redirect is not followed.** The response is the 3xx, and `Headers.location` is
  where it leads. A request to there is checked against the list like any other.
- The connection sets `Host`, `Content-Length`, `Transfer-Encoding`, `Connection`,
  `Accept-Encoding` and the like. Naming one of those raises, and so does a line
  break in a header. `User-Agent` is `atomic-game-engine` unless the script sets it.
- A request ends when the script that waits for it stops and when its world ends.

## Short forms

```lua
local body = HttpService:GetAsync("https://api.example.com/news")
local reply = HttpService:PostAsync("https://api.example.com/log", "text", "text/plain")
```

```js
async function short() {
	const body = await HttpService.GetAsync("https://api.example.com/news");
	const reply = await HttpService.PostAsync("https://api.example.com/log", "text", "text/plain");
}
```

Both give the body as a string, and raise for a status outside 200 to 299. The
content type of `PostAsync` is `application/json` when it is left out.

## Certificates

`https://` checks the server's certificate every time: that an authority this
machine trusts signed it, that it is for the host in the URL, and that it is valid
today. It needs TLS 1.2 or later. No option turns this off.

The authorities are the operating system's. For a private service with an authority
of its own, the person running the program adds it:

```sh
server --game game.agame --http-request store.internal --tls-ca our-authority.pem
```

- The host has to be one of the certificate's subject alternative names. A common name
  alone does not count, so make a private certificate with
  `subjectAltName=DNS:store.internal`.
- An authority that is limited to some names (a name constraint) is refused, because
  the limit cannot be checked.

When the machine has no authorities, `https://` raises and says so. Revoked
certificates are not looked up.

## Limits

| Limit | Value | At the limit |
|---|---|---|
| Requests of one world at once | 32 | The next ones wait. |
| Requests waiting | 256 | The call raises. |
| Request headers | 32 KiB | The call raises. |
| Request body | 4 MiB | The call raises. |
| Response headers | 64 KiB, 200 fields | The call raises. |
| Response body | 8 MiB | The call raises. |
| Bodies held for one world, both ways | 32 MiB | The call raises. |
| Time to connect, TLS included | 10 seconds | The call raises. |
| Time for the whole request, waiting included | 60 seconds | The call raises. |

Compressed responses are not supported, and the request says so to the server.

## Recordings

A response is not in a recording. A replay sends no requests, so every call raises
as it does when nothing is allowed. A recording made with requests allowed holds no
end state, because a replay cannot reach it. The server's log says both.

The log can hold the address of a request and its status. It never holds a path, a
header or a body.
