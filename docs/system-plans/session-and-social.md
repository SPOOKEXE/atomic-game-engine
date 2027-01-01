# Sessions, identity and social play: what is left

**Status: no version set. Finding and joining a server, teleports, reserved servers, redial, text channels and Discord
presence are built. Open: who a person is, tickets, refusal codes, a kept place after a lost link, and everything a
hosted service does. Checked against 5c03d76bb on 2027-01-02.**

How it works today: [teleports and reserved servers](../engine/TELEPORTS.md), [split worlds](../engine/SPLIT_WORLDS.md),
`skills/atomic-multiplayer/SKILL.md`, and `mono.network/AGENTS.md` for discovery.

## Who owns what

- Page links, the public list over HTTPS, one page build for a release, a sentence for each refusal:
  [Browser client](browser-client.md), S4.
- Identity, tickets, refusal codes, the trusted session registry, parties, queues, moderation: this plan.
- The engine menu, its script level and its settings: [Escape menu](escape-menu.md).
- What a player list, report or friends page in that menu shows and does: this plan.
- Hosts, shards, and where a world runs: [Distributed worlds](../engine/SPLIT_WORLDS.md).
- Player roster, possession and characters: the character plans in [characters](characters).

S4 reads the adverts of a rendezvous point and adds no accounts. It can read the registry once there is one. Its
sentences translate the refusal codes of P1. Block and report live in the engine menu so that a game can neither fake
nor hide them.

## Boundaries that do not move

1. Direct address, LAN, rendezvous, private keys and local play work without any hosted service.
2. Identity, permission, encryption and discovery are separate claims. Proof of one is not proof of another.
3. An advert is an untrusted hint. The rendezvous point never becomes the trusted registry.
4. The game server owns its world. The service may allow a person in. It never touches the ECS.
5. The service is one program first, split only when measured load asks for it. It is not the packet relay. There is
   no relay, by decision.
6. Engine libraries hold types, codecs and state rules. They open no database and name no provider.
7. No entity number, pointer or `Name::Id` leaves a process. What lasts is text.
8. Nothing in a tick waits for a service. An answer enters a world at its normal barrier.
9. Every write to the service has a request id. A timeout means "ask what happened", never "do it again".
10. Where a hosted feature is missing it says so. It never lets someone in quietly.
11. Game DataStores are not the account, ticket, chat or audit store.
12. Discord is for show and for invitations. It is never identity.

## Bad code to mend first

- **`UserId` is not a person.** `mono.server/src/Server.cpp:2470` adds a player with no id, so
  `mono.engine/scene/src/Services.cpp:2605` gives `NextUserId++`: the order of joining in this run.
  `mono.engine/scene/include/engine/scene/Services.hpp:314` calls it "the stable number a game keys saved data by".
  With `--datastore-root` the next run hands one person's saved data to whoever joins at the same turn. A teleport gives
  a new number too (`mono.engine/script/src/Teleport.cpp:248`). P0 mends it.
- **A refused join is an English sentence** (`PortalSessionMessage.Diagnostic`). A client cannot translate it or act on
  it. P1 mends it.
- **Discord join secrets lead nowhere.** `mono.discord` has `Activity::JoinSecret` and `Link::Joined`, and no program
  sets or reads either. P7 uses them, or they go.

## Identity

Three kinds: `HostedAccount` (proved by an issuer), `LocalProfile` (known to one host) and `Guest` (one visit). Each has
issuer, subject as text, display name and kind. Lasting records use issuer plus subject.

- `Player.UserId` is derived from that, stable and checked for clashes. It is never proof.
- A client's key proves that it holds the key, not an account. It is enough for a `LocalProfile`.
- Scripts never set identity.
- Rights are named capabilities, grouped in roles: join, invite, speak, mute, kick, ban, read reports, drain a server.
  A game cannot hand out a right that the host withheld.

## Joining

A client already sends a game admission message after the encrypted link stands. Missing is what it proves.

A **join ticket** is signed and short-lived. It holds: id, issuer and key id, subject, target universe, place and
session, build and protocol, times, a nonce, and where they apply party, match, role and transfer names. It holds no
password, session key or script data. The server checks it against cached issuer keys, without a request for each join.
It remembers used ids until they expire, within a cap. A host without a service issues its own tickets, so there is one
path for all.

Refusals are names, and the client owns the words: `SessionFull`, `SessionDraining`, `TicketExpired`, `TicketReplayed`,
`WrongBuild`, `Banned`, `IdentityRequired`, `ServerUnavailable`.

A viewer without a player is allowed on purpose, since wormholes need it. So admission guards the player and what only
players may see. Today a client that says nothing gets the world after 1 second (`PLAYER_WAIT_SECONDS`). Whether a host
can also refuse silent viewers has to be settled in P1.

## A lost link

Today the server removes the player at once (`OnDropped` in `mono.server/src/Server.cpp`), and a redial is a fresh join.

Planned: the player is suspended for a grace time. Its input stops at once, its place counts as taken, and the game
chooses what its character does: freeze, go on, or be steered by the game. The client returns with a token bound to
identity, session, key and a generation number. Each return raises the number, so an old link cannot drive the player.
If the server itself is gone, only what the game saved can follow. Nothing may suggest more.

A teleport should issue its ticket before the source lets go, so that a reserved place cannot be lost on the way.

## The hosted service

**Session record**: id, universe, place, build, state, lease epoch, access class, region, server key fingerprint, ways
to reach it, counts (playing, reserved, in grace), labels for matching, times, and the session that replaces it.

**States** only go forward: `Starting`, `Ready`, `Draining`, `Closed`, with `Failed` from the first two. A restart is a
new session. A heartbeat with an old epoch is ignored and counted, so a late process cannot revive itself. A server that
loses the service keeps its players and plays on. It stops taking hosted tickets after a set time.

**Draining** takes no new joins. It ends the round, moves people to the replacement, sends them to a lobby, or closes
with a reason. Shutdown never hangs on the service.

**Reserved codes** today last as long as the driver. Hosted ones outlive a server, are stored only as a digest, and can
expire, be revoked or be changed.

**Capacity** is counted apart for links, players, unspent tickets, grace and party places. A reservation is short and
spent once.

**Region** is chosen by health, room, the delay of all members, and the operator's list. Delay told by a client is a
hint. No finer place than a region is kept.

**Storage** has four classes: lasting (identities, blocks, actions, reserved codes), leased with an end (sessions,
presence, queues, invitations, places), append-only audit, and chat only as long as its rule allows. Every record has a
format version, and a reader takes the version before its own, so servers can be renewed one by one.

**Views.** A client shows snapshots. A command carries the revision it was based on, and a stale one gets the new state
back. Only local mute and draft text may show before the service agrees.

## Parties, lobbies and queues

- A **party** has a leader, members in join order, an invitation policy and a revision. It is not a `Team`. Leadership
  passes in that order after a grace time. It is placed whole unless a game asks otherwise.
- An **invitation** works once, expires, and names its guest where known. A shared link has a cap on uses.
- A **lobby** is a record with readiness, not a world. A game that wants a place to walk in uses an ordinary session.
- A **queue ticket** is for one player or one party, one at a time. Hard needs split the queue (universe, mode, build).
  Soft ones widen by a written schedule. Equal input gives an equal match. Start with a bounded sorted scan. Rules by
  game come after two real games need different ones.
- A **match** and its places are committed together. If placing fails, tickets go back with their age.
- **Backfill** is asked for by the server with open places and a last time. The server checks again on arrival.

## Chat and moderation

Channels, membership, mute by the server, a rate limit and checks exist. Missing:

- team and party channels that follow their group by themselves, and direct talks. Open: whether direct talks are in the
  first release
- a hosted filter. Raw text never reaches others while it waits. Without the service a hosted channel refuses with
  `ModerationUnavailable`. A private host picks a local policy, and players see that it is local
- mute by a listener (local at once, hosted across devices), and block, which covers invitations, direct talk, presence
  and joining, and never gameplay
- kick and ban with a reason code. No method does either today
- reports: who, whom, where, a reason, a short note, and references to what the service already holds. A client's own
  log is not evidence. Sending twice gives the same report
- actions with issuer, reason, scope, start, end and appeal state. A game's moderator cannot act on the whole platform

Each privileged act writes an audit record first. If that fails, the act is refused. Secrets, codes and private
messages never enter ordinary logs. Scripts see filtered text only.

## Presence and friends

One port, `SocialGraphPort`: relation and block state, a page of friends, presence of a bounded set of people, and
whether a friend can be joined. No provider is assumed, and offline it answers `Unsupported`. States are `Offline`,
`Online`, `InLobby`, `InGame`, `InStudio`. Place and joinability are shown only where privacy allows. Nobody can list
all accounts. Stale presence says stale, never offline.

## Scripts

Same names in Luau and JavaScript. `Teleport` and chat methods stay as they are.

```text
SessionService:    GetSessionInfo, SetJoinableAsync, RequestBackfillAsync, CancelBackfillAsync, BeginDrainAsync
MatchmakingService: queue, cancel and read a result, server only
PartyService:      the local player's party, invitations, requests
Players:           kick with a reason code, suspended and resumed signals, read-only identity
```

A game sees a bounded view, never endpoints, keys or epochs. A client cannot send a trusted skill value.

`LocalSessionControl` is the same service in memory for Studio and tests, with time passed in and seeded ids. It can
force a full server, a drain, a stale revision, a double answer and an outage.

## When something fails

- Only calls marked as safe are tried again, with growing waits and an end. The same id with other content is refused.
- No queue: tickets can still be read and cancelled later. No party service: a party in a game stays together.
- Limits hold for each address, identity, session and device key, and are checked before a stranger costs memory.

## Phases

- **P0**: A stable id for a `LocalProfile` from the client's key, and the same id after a teleport. Gate: Two runs
  with one DataStore give each person their own data, in any join order.
- **P1**: Local tickets, refusal codes, one admission path. Gate: Direct, LAN, rendezvous, full, wrong build, bad and
  used ticket, and anonymous joins, each with its code.
- **P2**: Registry, leases, drain, hosted tickets. Gate: A killed server expires, an old epoch cannot revive it,
  issuer keys change while servers run.
- **P3**: Suspension and return, replacement after a drain. Gate: Two links never drive one player. An expired token
  frees the place.
- **P4**: Parties, lobbies, queues, placement, backfill, teleport tickets ahead of leaving. Gate: Cancel races and
  failed placing lose nobody and no place.
- **P5**: Kick, ban, mute, block, report, hosted filter, audit. Gate: No raw text gets past a needed filter. Block
  holds on every route.
- **P6**: Presence and friends port. Gate: An outage shows nothing more than before.
- **P7**: Discord invitations. Gate: A Discord name is never taken as an account.
- **P8**: Operator tools, metrics, load and recovery drills, security and privacy review. Gate: Measured limits are
  written down before a public launch.

P0 and P1 need no service and no decision below.

## Open decisions

- First identity issuer, and how an account is recovered.
- Protocol and store of the service, after the first lease and ticket load is measured.
- Grace time, reservation time, drain time, and how long a server takes tickets without the service.
- Regions and where data may be kept.
- Text filter, languages, how long chat and evidence are kept, and appeals. Needs legal review.
- Where a session library sits in the target graph.
- Skill inputs, only when a real game names who supplies them.

## Not planned here

- Payments, economy, achievements, a store.
- Voice, pictures or files in chat.
- Moving a live world out of a dead process.
- Player-hosted authority for public hosted games.
- Hosted chat encrypted end to end, which would pass by a needed filter.
- A program for each module of the service before load proves the need.
