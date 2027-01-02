#pragma once

// The blocky thing a player drives, and how it is put together.
//
// **One body and five passengers.** A character looks like six parts and is
// simulated as one: `HumanoidRootPart` is the whole capsule - an upright
// capsule the full height of the character - and the head, torso, arms and legs are anchored
// parts carried along by `PoseCharacters`. Roblox welds six colliders together
// with `Motor6D`s and lets the solver hold them in formation; that needs joints,
// a constraint solver that respects them, and a mass distribution nobody
// authored. None of it changes what a player feels, and all of it is a way for
// a character to fall apart on a slope.
//
// So the limbs are `CharacterLimb` rows: a root, an optional bone and an offset,
// resolved in one flat pass. The root part carries the R6 `Skeleton` (`Root >
// Torso > Head, LeftShoulder, RightShoulder, LeftHip, RightHip`), an `Animator`
// under the `Humanoid` poses it, and each limb hangs off its joint: its world
// frame is the root's, times the bone's frame in the root, times the offset.
// The chain is at most three bones deep, so the pass stays flat.
//
// **The pass runs wherever the character is drawn, not only where it is
// simulated.** A client receives the root's transform through interpolation and
// poses its own limbs from it; limbs that arrived over the wire on their own
// would each interpolate separately and the character would come apart at speed
// for one frame every time a delta was split. `client::InstallControls` and the
// server's simulation both install it.
//
// **A character is content, so it is built from the class table.** `MakeCharacter`
// goes through `CreateInstance` and `MakePart` like everything else, which means
// a character round-trips through a game file, appears in the explorer, and is
// replicated by the ordinary `scene.` prefix rule with nothing added.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What a character is, held on its `Model`.
	//
	// **On the model rather than on the root part**, because the model is what
	// a script is handed - `Player.Character` is a model in Roblox and the
	// engine has no reason to disagree. The two entities it names are how the
	// rest of the engine reaches the parts without walking children by name; a
	// name lookup per frame is how `FindFirstChild("Humanoid")` becomes a
	// profile entry.
	//
	// It names no player. Which player keeps a character is the `Player`'s
	// `PlayerCharacters` roster, and `PlayerOf` is the one answer.
	//
	// @since v0.14
	struct Character {
		// The one part physics moves. Everything else follows it.
		ecs::Entity Root;

		// The `Humanoid` instance steering it.
		ecs::Entity Humanoid;

		// A cloned character is its own rig. See `ecs::TypeDescriptor::Relink`.
		void Relink(const std::function<ecs::Entity(ecs::Entity)> &replace) {
			Root = replace(Root);
			Humanoid = replace(Humanoid);
		}
	};

	// How many characters one player's roster holds.
	inline constexpr uint32_t MAXIMUM_ROSTER_CHARACTERS = 8;

	// The characters a player keeps, and the one they possess. Held on the `Player`.
	//
	// The `Players` relation: an ordered, bounded roster and the active entry,
	// changed only through `AddRosterCharacter`, `RemoveRosterCharacter` and
	// `SetActiveCharacter`. Replicated, so a client stamps its moves with
	// `Revision` and follows `Active` with its camera.
	//
	// @since v0.26
	struct PlayerCharacters {
		// The possessed `Model`, or null between a death and a respawn.
		ecs::Entity Active;

		// The roster, oldest first. Entries past `Count` are null.
		ecs::Entity Roster[MAXIMUM_ROSTER_CHARACTERS] = {};

		// Moves on every change of `Active`. A move input carrying another
		// revision is refused.
		uint32_t Revision = 0;

		// How many entries of `Roster` are in use.
		uint32_t Count = 0;
	};

	// Marks a character's root part: the bound controller's step moves it
	// through `physics::MoveCharacter` and commits its transform, so
	// `physics::IntegrateMotion` leaves it alone. The root stays a kinematic
	// body with a `Motion`, so the solver pushes what it walks into and sees
	// its velocity. `MakeCharacter` adds it, and the step adds it to any other
	// root it moves.
	//
	// @since v0.26
	struct CharacterRoot {};

	// Marks a model some player's roster holds, so `ReclaimOrphanedCharacters`
	// can tell a character whose player left from an NPC that never had one.
	// Says nothing about which player: that is `PlayerOf`.
	//
	// @since v0.26
	struct RosterMember {};

	// A part carried by a character's root, optionally through one of its bones.
	//
	// **The character's own `Model` carries one too, with an identity offset.**
	// A model's `Transform` is what `PivotTo` and a camera subject read, so a
	// model left where it spawned would be a character whose handle stayed
	// behind - and giving it a limb row rather than a special case in the pass
	// is one rule instead of two.
	//
	// `CharacterLimbFrame` is the one reading of the row: the bone's frame in
	// the root times `Offset`, or `Offset` alone when `Bone` is null or gone.
	//
	// @since v0.14
	struct CharacterLimb {
		// The root part this hangs off.
		//
		// **Widest first, and it was not until v0.15.** An `ecs::Entity` is
		// eight-byte aligned and a `core::CFrame` is twenty-eight bytes, so with
		// the frame first this struct had a four-byte hole after it *and* four
		// bytes of tail padding - eight bytes `Reserved` was named to prevent
		// and did not, because it was put after the member that caused them.
		// The object representation is what a snapshot writes, so those eight
		// bytes reached every save file and every wire delta uninitialised.
		// Found by comparing a restored row against a recomputed one and
		// watching two byte-identical limbs disagree.
		ecs::Entity Root;

		// The `Bone` under the root's `Skeleton` this follows, or null to hang
		// off the root directly.
		ecs::Entity Bone{};

		// The rest pose, in the bone's frame, or in the root's when there is no
		// bone.
		core::CFrame Offset;

		// Explicit padding, so the object representation a snapshot writes
		// holds no uninitialised bytes. The reason every other `Reserved` here
		// gives - and see `Root` for why the order of these three is the part
		// that makes it true.
		uint32_t Reserved = 0;

		// A cloned limb follows the cloned root. See `ecs::TypeDescriptor::Relink`.
		void Relink(const std::function<ecs::Entity(ecs::Entity)> &replace) {
			Root = replace(Root);
			Bone = replace(Bone);
		}
	};

	// Everything that decides what one character looks like.
	//
	// @since v0.14
	struct CharacterDesc {
		// Where the character stands. **The feet, not the centre** - an author
		// placing a character places it on a floor, and asking them to add half
		// its height is the conversion that is wrong in one direction forever.
		core::CFrame Frame;

		// What to call the model.
		std::string_view Name = "Character";

		// The shirt.
		core::Color3 TorsoColour{0.13f, 0.33f, 0.60f};

		// The trousers.
		core::Color3 LegColour{0.11f, 0.18f, 0.30f};

		// The skin.
		core::Color3 SkinColour{0.96f, 0.80f, 0.19f};

		// A preset from `CharacterOutfits.hpp`, which replaces the three colours
		// above and may add an accessory. Empty builds with the colours as given.
		std::string_view Outfit{};
	};

	// The R6 root capsule's radius, in metres: `Collider::Extent.X`.
	inline constexpr float R6_CAPSULE_RADIUS = 1.0f;

	// Half the distance between the R6 capsule's hemisphere centres, in metres:
	// `Collider::Extent.Y`.
	inline constexpr float R6_CAPSULE_HALF_SEGMENT = 1.5f;

	// How tall a character is, in metres, from its feet to the top of its head:
	// the capsule's full height. The rig's parts add up to it, and the root
	// part's `Size` is the capsule's bounds.
	inline constexpr float CHARACTER_HEIGHT = 2.0f * (R6_CAPSULE_RADIUS + R6_CAPSULE_HALF_SEGMENT);

	// What the limb a character holds things with is called.
	//
	// **Stated once here because two files spell it.** `MakeCharacter` names the
	// limb and `scene::ToolGrip` finds it again to work out where a handle sits,
	// and a rename on one side without the other would put every tool at a
	// character's feet with nothing saying why. Roblox's spelling, space
	// included, so a script written against `character["Right Arm"]` resolves.
	//
	// @since v0.15
	inline constexpr std::string_view RIGHT_ARM_NAME = "Right Arm";

	// What the default rig's skeleton is called, and therefore the `RigId` the
	// default clips are authored against.
	//
	// @since v0.26
	inline constexpr std::string_view R6_RIG_NAME = "R6";

	// The default rig's bones in palette order. A clip's joint index is the
	// position in this list, so the order is part of the clip format.
	//
	// @since v0.26
	inline constexpr std::string_view R6_BONE_NAMES[] = {
		"Root",
		"Torso",
		"Head",
		"LeftShoulder",
		"RightShoulder",
		"LeftHip",
		"RightHip",
	};

	// The attachments on each arm where a hand holds things. `ToolGrip` reads
	// the right one; both follow their arm, so a game can hang anything off
	// either hand.
	//
	// @since v0.26
	inline constexpr std::string_view RIGHT_GRIP_NAME = "RightGripAttachment";
	inline constexpr std::string_view LEFT_GRIP_NAME = "LeftGripAttachment";

	// What a `CharacterChange` records.
	//
	// @since v0.26
	enum class CharacterChangeKind : uint8_t {
		// The player's active character became `Character`.
		Added = 0,
		// `Character` stopped being the player's active character.
		Removing = 1,
		// The player's roster gained or lost `Character`.
		Roster = 2,
	};

	// One player gaining or losing a body.
	//
	// **Recorded rather than dispatched, because `scene` is L7 and signals are
	// L9.** `Player.CharacterAdded` and `CharacterRemoving` are script-facing
	// facts and this module cannot fire a signal; what it can do is write down
	// what happened, in order, and let whoever owns a scripting layer drain it -
	// which is the same split `gui::Router` uses for input and
	// `ecs::Store::TakeTreeChanges` for the tree.
	//
	// @since v0.17
	struct CharacterChange {
		// Who gained or lost it.
		ecs::Entity Player;

		// The `Model`. **For a removal this may already be destroyed**, and that
		// is inherent rather than an oversight: the record is written where the
		// *link* is broken, which is after the destroy in every path but a
		// script's own `player.Character = nil`. Dying is no longer the same
		// thing as being destroyed - see `UpdateRespawns` - but a respawn still
		// destroys the body it replaces, so this is unchanged.
		// Roblox's guarantee that the handler runs
		// while the body is still there needs a synchronous fire from inside a
		// store write, which `script/Changes.hpp` refuses for every signal but
		// `DescendantRemoving`. `docs/retired/DEFERRED.md` D00120 carries what closing it
		// would take.
		ecs::Entity Character;

		// Which change this is.
		CharacterChangeKind Kind = CharacterChangeKind::Added;

		// Explicit padding, so the object representation a snapshot writes holds
		// no uninitialised bytes.
		uint8_t Reserved[7] = {};
	};

	// The latest character arrivals and departures.
	//
	// **A resource rather than a component, because there is one of it** -
	// `ecs/AGENTS.md`'s rule - and because the order two players respawning on
	// one tick are reported in is a fact a recording depends on.
	//
	// @since v0.17
	struct CharacterChanges {
		// The most kept. Nothing guarantees a reader, and a hundred and
		// twenty-eight is far past what one barrier interval records, so the
		// oldest go first.
		static constexpr size_t MAXIMUM_LOG = 128;

		// What happened, oldest first, in the order the ticks produced it. The
		// last one has sequence `NextSequence - 1`.
		std::vector<CharacterChange> Log;

		// The sequence the next change gets.
		uint64_t NextSequence = 1;

		// What a replica last saw each player holding.
		struct Seen {
			ecs::Entity Player;
			PlayerCharacters Held;
		};

		// A replica adopts `PlayerCharacters` rather than changing it through
		// the calls that record, so reading compares against this instead.
		// Empty in an authority.
		std::vector<Seen> Known;
	};

	// The sequence the next change will have, where a reader that only wants
	// what happens from now on starts.
	uint64_t CharacterChangeCursor(const ecs::Store &store);

	// Copies out the changes with a sequence at or after `cursor`, which then
	// moves past the newest.
	//
	// **Each reader keeps its own cursor**, because a world can hold several
	// script runtimes and all of them are told. The copy also means a respawn a
	// handler causes belongs to the next read instead of the list being walked.
	//
	// In a replica the changes are what moved in the adopted rows since the last
	// read by anyone. A player first seen already holding a character reports
	// nothing: whoever meets that player reads `Character`.
	//
	// @param store  The world.
	// @param cursor Where this reader had got to. One past the newest, which a
	//               replaced world leaves behind, starts over.
	// @param out    Filled with what happened, in order. Cleared first.
	// @since v0.17
	void TakeCharacterChanges(ecs::Store &store, uint64_t &cursor, std::vector<CharacterChange> &out);

	// Subtracts life, and is the only door damage comes through.
	//
	// **The authority's call, refused in a replica rather than documented as
	// one.** `LoadCharacter` says it is the authority's and relies on nobody
	// calling it elsewhere; damage cannot afford that, because the machine most
	// likely to want to write its own health is the one that loses it.
	// `ecs::Store::SetProperty` already refuses a property write in a replica -
	// that is where this engine answers "who owns a row" - and this makes the
	// same refusal for the C++ door, so a hosted client and a hosted script get
	// one answer instead of two.
	//
	// **It kills once.** A humanoid already at zero takes nothing and reports
	// `false`, so the second hit of a burst that arrived in the same tick is not
	// a second death - which is what a `Died` signal would otherwise need a flag
	// on the row to promise. That is also why the return value is "this call
	// killed it" rather than the health left: a caller wanting the number reads
	// it, and a caller wanting the *transition* cannot derive it from a number.
	//
	// What happens at zero is `UpdateRespawns`', not this function's: the body
	// stays where it fell, the state policy holds it in `Dead`, and the respawn
	// clock starts. Destroying it here would be the old rule - a character dying
	// by being destroyed - wearing a new name.
	//
	// @param store    The world. Must be the authority's.
	// @param humanoid The `Humanoid` instance, which is the row `Health` is on.
	// @param amount   How much to take, in health. Zero or less does nothing.
	// @return `true` when this call is what reduced it to zero.
	// @since v0.15
	bool TakeDamage(ecs::Store &store, ecs::Entity humanoid, float amount);

	// Gives back a body to everybody who has lost one and waited long enough.
	//
	// **The respawn loop, and the engine had none.** A character was built once
	// at admission and never again: a player whose body was destroyed stood in
	// `Players` for the rest of the session with nothing to drive, and the only
	// way back was a script calling `LoadCharacter` on a timer of its own.
	//
	// The rule, which is Roblox's:
	//
	//   1. A player with a live character *whose humanoid still has health* is
	//      not waiting, so any deadline they were carrying is dropped.
	//   2. A player whose character is dead or gone, with
	//      `Players.CharacterAutoLoads` set, gets a deadline of
	//      `Player.RespawnTime` seconds from the tick they were first seen that
	//      way.
	//   3. On that tick they are handed a new character through `LoadCharacter`,
	//      which is the same door a script's `player:LoadCharacter()` goes
	//      through and therefore runs the whole spawn pipeline - including
	//      destroying whatever body they were still standing in.
	//
	// **A tick number rather than a countdown of seconds**, which is
	// `DebrisQueue`'s rule: `ceil(seconds / delta)` against the fixed tick delta
	// means five seconds is three hundred ticks at sixty hertz on every machine,
	// where a float accumulated per tick would drift and `just replay-check`
	// would fail a long way from the cause.
	//
	// **Death is `Humanoid::Health` reaching zero, and a destroyed model is the
	// second trigger rather than the only one.** Until v0.15 it was the only one:
	// the clock started from the tick a player was first seen with no body, which
	// is Roblox's delay with Roblox's trigger missing. Both now schedule the same
	// deadline, and both had to, because a game that destroys a character
	// outright - a teleport, a script tidying up, a host dropping a client - is
	// not a game that failed to set health to zero first.
	//
	// **So the corpse stays for the delay and is then replaced**, which is the
	// visible half of the change and the whole of what Roblox does: a body at
	// zero health is left where it fell, the state policy holds it in `Dead`, and
	// `LoadCharacter` destroys it at the deadline on its way to building the next
	// one. Nothing had to be added to do the destroying - that function has
	// removed the old body since v0.14.
	//
	// **The interface half is not here and cannot be.** `StarterGui` is copied
	// into a player's `PlayerGui` on every spawn and `scene` may not link `gui`,
	// so a caller loops over `spawned` calling `gui::ResetPlayerGui` - the same
	// split that function's own header states.
	//
	// @param store   The world.
	// @param spawned Filled with every player handed a new character. Cleared
	//        first.
	// @return How many were spawned.
	// @since v0.17
	size_t UpdateRespawns(ecs::Store &store, std::vector<ecs::Entity> &spawned);

	// Builds a character and parents it to the world's `Workspace`.
	//
	// The model holds a `HumanoidRootPart`, a `Humanoid`, and six limbs named
	// as Roblox names them, so a script written against `Head` or
	// `HumanoidRootPart` finds them. The root carries the R6 `Skeleton` and its
	// `Bone`s (`R6_BONE_NAMES`, pivots at the neck, shoulders and hips), the
	// humanoid an `Animator` whose `Rig` is the root, each limb follows its bone,
	// and each arm carries a grip attachment at the hand.
	//
	// **Player-free.** It takes no player, names nothing after one and applies
	// no respawn policy: `LoadCharacter` is the player spawn policy on top of it,
	// and `CharacterService:CreateCharacter`, bot spawners and tests call it
	// directly. A character it builds has no driver until something acquires one.
	//
	// @param store The world.
	// @param desc  What it looks like and where it stands.
	// @return The `Model` instance, or `ecs::NULL_ENTITY` when the world has no
	//         `Workspace` to put it in or `desc.Outfit` names no preset.
	ecs::Entity MakeCharacter(ecs::Store &store, const CharacterDesc &desc);

	// Gives a player a new active character, destroying the one they possessed.
	//
	// **Roblox's `Player:LoadCharacter()`, and the player spawn policy on top of
	// `MakeCharacter`.** The steps, in order:
	//
	//   1. The possessed body, if any, is destroyed. Other roster entries stay.
	//   2. The rig is built from `StarterPlayer.CharacterOutfit` (the `Default`
	//      preset when that names nothing), named after the player.
	//   3. It joins the player's roster and becomes active, which is the
	//      possession transaction: the `Player` lease and the `CharacterAdded`
	//      this drain will report.
	//   4. Every child of `StarterPlayer.StarterCharacterScripts` is cloned into
	//      the model. **Every spawn**, because what it holds is a script about a
	//      body and the body is new each time - the opposite of
	//      `StarterPlayerScripts`, which `AddPlayer` copies once.
	//   5. `Player.Backpack` is emptied and refilled from `Player.StarterGear`.
	//      That direction is the whole reason there are two containers: gear a
	//      game grants by adding to `StarterGear` survives a death, and gear
	//      dropped straight into `Backpack` does not.
	//
	// **The interface is deliberately not a sixth step.** `StarterGui` is copied
	// into `PlayerGui` on every spawn too, and `scene` may not link `gui` - so
	// `gui::ResetPlayerGui` is the caller's to run, which its own header states
	// from the other side.
	//
	// **This is the authority's call and never a replica's.** A client learns it
	// has a character by receiving `PlayerCharacters`; running the pipeline there
	// would have a client clearing a `Backpack` whose contents are replicated
	// into it.
	//
	// @param store  The world.
	// @param player The `Player` instance.
	// @param frame  Where to stand them, feet first. Defaults to whatever
	//        `FindSpawn` offers.
	// @return The new `Model`, or `ecs::NULL_ENTITY` when `player` is not a
	//         live `Player`, the world has no `Workspace` or the roster is full.
	ecs::Entity LoadCharacter(ecs::Store &store, ecs::Entity player, const core::CFrame &frame);

	// The same, standing them wherever `FindSpawn` says for *them*.
	//
	// In a split world the home shard makes it. In any other shard this takes the
	// body the player has, sends them there and is null. See
	// `streaming/ShardBirths.hpp`.
	//
	// **The player is handed to `FindSpawn`, so a side decides where they
	// appear** - see the two-argument overload of that function.
	//
	// @param store  The world.
	// @param player The `Player` instance.
	// @return The new `Model`, or `ecs::NULL_ENTITY`.
	ecs::Entity LoadCharacter(ecs::Store &store, ecs::Entity player);

	// Destroys a player's active character, if they have one.
	//
	// @param store  The world.
	// @param player The `Player` instance.
	// @return `true` when there was one to remove.
	bool RemoveCharacter(ecs::Store &store, ecs::Entity player);

	// Puts `model` in `player`'s roster without possessing it.
	//
	// Validates before writing: an authority world, a live `Player`, a live
	// model with a humanoid in it (the rig is resolved and written back as
	// `SetActiveCharacter` needs it), not in another player's roster, and room
	// in this one. Already in this roster is success with nothing changed.
	// Records a `Roster` change.
	//
	// @return `false` when any check fails, with nothing written.
	// @since v0.26
	bool AddRosterCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model);

	// Takes `model` out of `player`'s roster. Removing the active one
	// deactivates first and picks no replacement. The body stays where it is
	// and returns to the server's ownership.
	//
	// @return `false` when it was not in the roster or this is a replica.
	// @since v0.26
	bool RemoveRosterCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model);

	// The possession transaction: makes `model` the player's active character.
	//
	// In order: validate (authority, live `Player`, `model` null or a live
	// roster entry); revoke the old character's `Player` lease, which writes
	// neutral intent, and record its `CharacterRemoving`; set `Active` and move
	// `Revision`; grant the `Player` lease on the new one, hand its root to the
	// player and record `CharacterAdded`. Choosing the active one again changes
	// nothing.
	//
	// @param model The roster entry to possess, or null to possess nothing.
	// @return `false` when validation fails, with nothing written.
	// @since v0.26
	bool SetActiveCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model);

	// `Player.Character = model`: adds `model` to the roster when it is not in
	// it and possesses it, or deactivates for null. One transaction, so it fails
	// whole when either half would.
	//
	// **The rig is resolved from the model rather than supplied**, so a character
	// a *script* built works exactly as one `MakeCharacter` built. The humanoid
	// is the model itself when it carries one, and otherwise the first descendant
	// that does; the root is `Humanoid::RootPart`, or a descendant named
	// `HumanoidRootPart`, or the model.
	//
	// @param store  The world.
	// @param player The `Player` instance.
	// @param model  The `Model` to drive, or `ecs::NULL_ENTITY` to release.
	// @return `false` when `player` is not a live `Player`, when `model` is
	//         neither null nor a live model with a humanoid in it, or when it
	//         belongs to another roster.
	bool SetPlayerCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model);

	// The live characters in `player`'s roster, oldest first.
	//
	// @since v0.26
	std::vector<ecs::Entity> RosterOf(const ecs::Store &store, ecs::Entity player);

	// The possession revision a move from `player` must carry, zero when they
	// have never possessed anything.
	//
	// @since v0.26
	uint32_t PossessionRevisionOf(const ecs::Store &store, ecs::Entity player);

	// Keeps every roster in step with the models it names.
	//
	// On the authority a destroyed roster entry is dropped, and a destroyed
	// active one is deactivated first, so a corpse that is gone stops being
	// anybody's. Everywhere a live active model without a `Character` row (one a
	// replica received before its rig, or one a script rebuilt) gets its rig
	// resolved again. Cheap on a settled world: one component read per player.
	//
	// @param store The world.
	// @return How many players were changed.
	size_t LinkPlayerCharacters(ecs::Store &store);

	// Destroys characters whose player is no longer alive.
	//
	// **The other direction of `LinkPlayerCharacters`.** That function handles
	// a model destroyed under a player; this is a player destroyed under a
	// model - and a character is not a child of the `Player`, it is a `Model`
	// under Workspace, so nothing takes it along. Every way a player can stop
	// existing (a script's `player:Destroy()`, an explorer delete, a dropped
	// client) is caught here rather than at each caller.
	//
	// The test is a `RosterMember` model that no live roster holds; an NPC never
	// carries the tag and is never collected.
	//
	// @param store The world.
	// @return How many characters were destroyed.
	size_t ReclaimOrphanedCharacters(ecs::Store &store);

	// The model a player possesses, or a null entity.
	//
	// @param store  The world.
	// @param player The `Player` instance.
	// @return The `Model`, or `ecs::NULL_ENTITY`.
	ecs::Entity CharacterOf(const ecs::Store &store, ecs::Entity player);

	// How far `entity` is from `player`'s character root, for ordering what a
	// joining client receives first. Measured from the origin while the player
	// has no character. Infinity for an entity with no `Transform`, but for the edited
	// ground of a planet, which has a place of its own.
	float DistanceFromPlayer(const ecs::Store &store, ecs::Entity player, ecs::Entity entity);

	// How many of the nearest entities a host puts in front of a joining
	// client's world snapshot. About 2 MB of parts: a few seconds at the
	// default chunk rate, where a 100,000 part world takes about 90.
	inline constexpr size_t JOIN_NEARBY_ENTITIES = 4096;

	// The player whose roster holds a model, or a null entity.
	//
	// **A scan of the rosters**, because the roster on the `Player` is the one
	// record of who keeps what and a back-reference on the model would be a
	// second one to disagree with it. Bounded by the player count.
	//
	// **Null for an NPC, and that is the ordinary case rather than a failure.**
	// `Players:GetPlayerFromCharacter` returns nil there, which is Roblox's
	// answer too.
	//
	// @param store     The world.
	// @param character The `Model`.
	// @return The `Player` instance, or `ecs::NULL_ENTITY`.
	// @since v0.15
	ecs::Entity PlayerOf(const ecs::Store &store, ecs::Entity character);

	// The `Humanoid` steering a character model: its `Character` row's, else
	// the model itself when it carries one, else the first descendant that
	// does. Null when there is none.
	//
	// @since v0.26
	ecs::Entity HumanoidOfCharacter(const ecs::Store &store, ecs::Entity model);

	// The player whose active character a model is, or a null entity. Narrower
	// than `PlayerOf`: an idle roster entry has a keeper and no possessor.
	//
	// @since v0.26
	ecs::Entity PossessorOf(const ecs::Store &store, ecs::Entity character);

	// Where a character should be put when nobody has said.
	//
	// **The first neutral `SpawnLocation` under `Workspace`, and otherwise the
	// top of the highest solid part under a character's footprint at the world
	// origin**, or the origin itself when nothing solid is there. This used to say that a spawn was a part
	// *named* `SpawnLocation` and that inventing the class before teams existed would have been a class with
	// a footnote. Teams exist - `Teams.hpp` - so the class does too, and the name still resolves: a plain
	// `Part` wearing it is read as an enabled, neutral spawn, which is what keeps every scene in
	// `mono.engine/examples` spawning people with nothing edited.
	//
	// The frame returned is *feet* height - the top face of the spawn part, so
	// a character put there stands on it rather than in it.
	//
	// @param store The world.
	// @return Where to stand the next character.
	core::CFrame FindSpawn(const ecs::Store &store);

	// The same, for somebody who may be on a side.
	//
	// **A team's own pad beats a neutral one, and another team's is never
	// used.** A `SpawnLocation` is taken when it is `Enabled` and either its
	// `TeamColor` matches the player's team or it is `Neutral` - Roblox's rule
	// - and of everything that qualifies this takes the player's own colour
	// first. That preference is what turns a team from a coloured name into a
	// place you appear, which is `docs/DEFERRED.md` D00119's own test of
	// whether the class was worth adding.
	//
	// **The first in tree order rather than a random one**, which is where this
	// departs from Roblox on purpose: a respawn drawn from a random number is a
	// recording that does not replay, and `just replay-check` would fail a long
	// way from here.
	//
	// A player on no side - including `ecs::NULL_ENTITY`, which is what the
	// overload above passes - takes the first neutral pad and never a
	// team-locked one.
	//
	// @param store  The world.
	// @param player The `Player` about to be spawned, or a null entity for
	//        nobody in particular.
	// @return Where to stand them.
	// @since v0.15
	core::CFrame FindSpawn(const ecs::Store &store, ecs::Entity player);

	// Where a player stands on the first enabled spawn called `name`, whichever
	// side owns it, or nothing when there is none. For
	// `TeleportService:TeleportToSpawnByName`; the caller falls back to
	// `FindSpawn`.
	std::optional<core::CFrame> FindSpawnNamed(const ecs::Store &store, std::string_view name);

	// The spawn `FindSpawn` would stand somebody on, by the same rules.
	//
	// For a caller asking whether the world has a spawn at all, which a frame
	// cannot answer: with no pad, `FindSpawn` still returns somewhere to stand. In
	// a shard it knows the pads that are here, and `FindSpawn` those of all.
	//
	// @param store  The world.
	// @param player The `Player` about to be spawned, or a null entity.
	// @return The chosen `SpawnLocation`, or a null entity when there is none.
	// @since v0.26
	ecs::Entity SpawnFor(const ecs::Store &store, ecs::Entity player);

	// Where a limb sits in its root's frame: the bone's current frame in the
	// root (`Rest * Transform` up the bone chain) times `Offset`, or `Offset`
	// alone when the row names no live bone.
	//
	// Every place that places a limb from a root frame calls this, so the pose
	// pass, interpolation and a client's drawn frame cannot disagree. Reads only,
	// so it is safe on workers.
	//
	// @param store The world.
	// @param limb  The limb row.
	// @return The limb's frame relative to `limb.Root`.
	// @since v0.26
	core::CFrame CharacterLimbFrame(const ecs::Store &store, const CharacterLimb &limb);

	// Puts every limb where its root and bone say it should be.
	//
	// **One flat pass over one component type**, for `ResolveAttachments`'
	// reason: a limb's root is a part whose transform is already world space, so
	// this is a product and a short bone walk and never a tree walk. Bones are
	// read as their rows hold them, so a server that never samples a clip poses
	// the rest pose and a client poses whatever its sampler wrote this frame;
	// hosts that sample order this pass after it. A limb whose root is gone is left
	// alone rather than moved to the origin - a dead root is a character being
	// torn down, and a pile of limbs at the origin is a worse picture than a
	// pile where it died.
	//
	// **It decides which handles are limbs before it places them**, by calling
	// `scene::UpdateToolGrips`. An equipped `Tool`'s handle is carried by the
	// same rest-offset row a forearm is - `Tools.hpp` carries the whole argument
	// - and what makes a handle one is where its tool is parented, which is a
	// fact a script or a wire delta can change without calling anything. So the
	// pass that hangs limbs off a root is where that is worked out: one call,
	// one phase, and every host that draws a character already runs this one.
	//
	// @param store The world.
	// @return How many limbs were placed.
	size_t PoseCharacters(ecs::Store &store);

	// Resource: the ticks captured since the limbs were last posed. Absent where nobody
	// poses them.
	struct TicksSincePose {
		uint32_t Count = 0;
	};

	// `CapturePreviousTransforms` for limbs, which it calls before it captures the roots.
	//
	// Limbs are posed once a frame and a frame may hold several ticks, so a limb's own
	// `Transform` can be older than its root's. From the second tick after a pose on, one
	// whose root moved is therefore reckoned from the root, or it would hop against its body.
	//
	// @param store The world.
	void CapturePreviousLimbs(ecs::Store &store);

	// The `Model` class id, registering the scene tree on first call.
	//
	// **A `Model` is a `PVInstance` and not a `BasePart`.** It has a place in
	// the world - that is what makes `PivotTo` on a character mean something -
	// and it is not drawn, bounded or collided. Roblox's arrangement, for the
	// reason `MeshPart` gives: a class tree that differs from the one scripts
	// expect is a migration nobody asked for.
	//
	// @return The class id.
	ecs::ClassId ModelClass();
}
