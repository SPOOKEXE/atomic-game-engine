# datastore - module invariants

L12, shared. Host-side persistence providers, above `world` and `net`.

- **Providers adapt copies.** The live DataStore is in `world`. This module
  takes and returns complete images through `world::DataStoreAdapter`, and keeps
  no key/value table and no ECS state of its own.
- **Never call a provider inside a world tick.** A load or save completes before
  it returns and may pump a transport. A host calls it at startup, at shutdown or
  at a barrier outside simulation, and never from a system or a script callback.
- **Remote operations are bounded.** Each request has a finite pump budget, and a
  response is bounded before it is decoded. A failed or malformed load leaves the
  caller's entries unchanged.
- **A save is one complete image.** The endpoint must replace the named object
  atomically, because nothing here repairs a partial write.
- **A provider is how an image travels and a backend is the local file format.**
  Keep `Provider` (`File`, `Http`) and `Backend` (`Binary`, `SQLite`) apart.
- **HTTP is plain HTTP.** Do not label that transport HTTPS or name it after a
  hosted database. Such a name needs the real TLS, authentication and protocol.
- SQLite is a private `VENDOR`: keep its types out of public headers.
