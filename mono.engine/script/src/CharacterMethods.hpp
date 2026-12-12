#pragma once

// The character methods: `Move`, the `Player` roster and facing, and the
// `CharacterService` factory, outfits and driver leases. Each is a thin door
// onto `scene/characters/` (`Characters.hpp` for the roster and factory,
// `Intent.hpp` for leases, `LocalIntent.hpp` for the local player's own
// requests), so Luau and JavaScript share one body per method through the
// `ScriptMethods.cpp` table.
//
// Every method that writes authority state refuses on a client with an error
// naming the authority; the local player's own requests are the client's, and
// the readers answer anywhere.
namespace engine::script {
	class ScriptCall;

	// `Move(direction: Vector3, relativeToCamera: boolean?)`, one row for two
	// classes. On a `Humanoid` it writes the humanoid's intent through the
	// implicit script lease, taken when nobody drives it, and is the
	// authority's. On the client's own `Player` it records the local move the
	// host sends; on another `Player` (the authority) it steers the active
	// character through the player's lease when the player possesses it, and
	// as `Humanoid:Move` otherwise. `relativeToCamera` turns the direction by the
	// active camera's yaw, and does nothing where there is no camera.
	void Move(ScriptCall &call);

	// `player:SetFacingDirection(direction: Vector3)`. The local player's facing
	// request, sent with its moves; zero faces the walk. Client only.
	void PlayerSetFacingDirection(ScriptCall &call);

	// `player:GetCharacters()` -> { Model }, the roster oldest first.
	void PlayerGetCharacters(ScriptCall &call);

	// `player:AddCharacter(model)` -> boolean. False when the model is in
	// another roster, has no humanoid, or the roster is full.
	void PlayerAddCharacter(ScriptCall &call);

	// `player:RemoveCharacter(model)` -> boolean. Removing the active one
	// deactivates it.
	void PlayerRemoveCharacter(ScriptCall &call);

	// `player:SetActiveCharacter(model?)` -> boolean. The model must already be
	// in the roster; nil possesses nothing.
	void PlayerSetActiveCharacter(ScriptCall &call);

	// `CharacterService:CreateCharacter(options?)` -> Model. Options: `Name`,
	// `CFrame` (the feet), `Outfit` (a preset name) and `Parent` (default
	// `Workspace`). Player-free: nobody drives the result until a lease is taken.
	void CharacterServiceCreateCharacter(ScriptCall &call);

	// `CharacterService:GetOutfits()` -> { string }, the built-in preset names.
	void CharacterServiceGetOutfits(ScriptCall &call);

	// `CharacterService:AcquireDriver(character, kind: "Script" | "Bot" |
	// "Replay")` -> number?. The token, or nil when another driver holds it.
	void CharacterServiceAcquireDriver(ScriptCall &call);

	// `CharacterService:SetIntent(character, token, move: Vector3, jump:
	// boolean, facing: Vector3?)` -> boolean. False for a stale token.
	void CharacterServiceSetIntent(ScriptCall &call);

	// `CharacterService:ReleaseDriver(character, token)`. Writes neutral intent;
	// a stale token does nothing.
	void CharacterServiceReleaseDriver(ScriptCall &call);

	// `humanoid:GetState()` -> string, the committed `CharacterState` name.
	void HumanoidGetState(ScriptCall &call);

	// `humanoid:ChangeState(name)` -> boolean. Queues a request the state
	// policy reads on the next step; false when the queue is full or already
	// holds it. The authority's.
	void HumanoidChangeState(ScriptCall &call);

	// `humanoid:SetStateEnabled(name, enabled)`. The policy skips a disabled
	// state. The authority's.
	void HumanoidSetStateEnabled(ScriptCall &call);

	// `humanoid:GetStateEnabled(name)` -> boolean.
	void HumanoidGetStateEnabled(ScriptCall &call);

	// `CharacterService:GetDriver(character)` -> string, the lease kind's name.
	// "None" on a client, which never holds the intent row.
	void CharacterServiceGetDriver(ScriptCall &call);

	// `CharacterService:SetImportant(character, important)`: holds the
	// character at Full while set. The authority's.
	void CharacterServiceSetImportant(ScriptCall &call);

	// `CharacterService:Promote(character, seconds)`: holds the character at
	// Full for `seconds` from this tick. The authority's.
	void CharacterServicePromote(ScriptCall &call);

	// `CharacterService:GetFidelity(character)` -> `{Tier, Reason, Interval}`.
	// A character not yet tiered (or any on a client) reads Full, Unobserved, 1.
	void CharacterServiceGetFidelity(ScriptCall &call);

	// `CharacterService:SetFidelitySettings(settings)`: any of
	// `ReducedDistance`, `CoarseDistance`, `DormantDistance`, `Hysteresis`,
	// `PromotionSeconds` (non-negative numbers, distances ascending) and
	// `Enabled`. The authority's.
	void CharacterServiceSetFidelitySettings(ScriptCall &call);

	// `CharacterService:GetFidelitySettings()` -> the same fields.
	void CharacterServiceGetFidelitySettings(ScriptCall &call);

	// `CharacterService:GetStatistics()` -> `{Stepped, StepMicroseconds, Full,
	// Reduced, Coarse, Dormant}` from the `character.*` metrics gauges: the
	// last `character.step` and `character.tier` of whichever world ran last
	// in this process. Wall time, for display only.
	void CharacterServiceGetStatistics(ScriptCall &call);
}
