# Tracebacks in scripts

`debug.traceback` takes Roblox's arguments: an optional thread, a message and a
level. It returns a `Traceback` object. JavaScript has the message and the level
only, because every script of a runtime shares one stack.

## As text

`tostring`, `..`, `print`, `warn`, string interpolation, `#` and the functions of
the `string` library read a `Traceback` as the text that Roblox returns. So do
`String()`, `+`, a template and the string methods in JavaScript. A string
property, an attribute, a remote, a message, a data store and JSON take the text.

These places see an object and need `tostring` first:

- `type(trace)` is `"userdata"`, and `typeof(trace)` is `"Traceback"`.
- `trace == "text"` is false.
- `table.concat` refuses one.

`error(trace)` raises the object itself, without the position that `error` puts
before a string. `pcall` gives the same object back.

## As an object

- `Message` is the message, or nil.
- `Steps` is a read only copy of the steps, innermost first. A loop over the
  traceback walks the same list.

| Field of a step | Holds |
|---|---|
| `Kind` | `"Frame"`, `"Label"`, `"Start"`, `"Stop"` or `"Gap"` |
| `Source`, `Line` | The script path and the line. The line is 0 when it is not known |
| `Name` | The function, the label or the title of the inserted block |
| `Thread` | `tostring` of the thread. Always `"main"` in JavaScript |
| `Depth` | The number of inserted blocks around the step |

## Join two tracebacks

`traceback.insert(target, other, at, start, stop)` copies `other` into `target`
and returns `target`. `target:insert(other, at, start, stop)` is the same call.

- Without `at`, the block goes below the frame of the function that calls
  `insert`. If `target` does not hold that frame, the block goes at the end.
- `at` is the name of a label in `target`, or a step number from 1. The block goes
  below that step.
- `start` and `stop` are labels in `other`. Only the steps between them are
  copied. Give one of them to leave the other end open.

A label that is not there raises an error. The copy is a snapshot: a later change
to `other` does not reach `target`, and a traceback can go into itself.

This joins the trace of a spawned thread to the trace of the code that spawned it:

```lua
local function load(spawner)
	debug.addlabel("loading")
	local trace = debug.traceback("load failed")
	trace:insert(spawner)
	warn(trace)
end

local function start()
	task.spawn(load, debug.traceback("spawned by"))
end

start()
```

```text
load failed
Loader.luau [server]:3 function load
--- start spawned by
  Loader.luau [server]:9 function start
  Loader.luau [server]:12
--- stop spawned by
Loader.luau [server]:2 label loading
```

## Labels

`debug.addlabel(name)` marks the current line of the function that calls it. Each
later `debug.traceback` of that thread shows the mark below the function's frame.
In Luau, the trace of an uncaught error shows it too. `Error.stack` in JavaScript
does not.

- A label lasts until the call returns or the thread ends. It stays through a wait.
- The same name in the same call moves the label to the new line.
- A call keeps its 32 newest labels, and a name keeps 120 bytes.
- A label is not a profile label. `debug.profilebegin` and `debug.profileend` do
  not see it.

## Limits

A trace keeps the 400 innermost and the 100 outermost frames, with one `"Gap"`
step between them. A traceback holds at most 2000 steps and 16 nested blocks. A
runtime holds at most 16 MB of them, and then `debug.traceback` raises an error.
