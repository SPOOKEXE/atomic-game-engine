#pragma once

// The character methods: `Humanoid:Move`, the `Player` roster, and the
// `CharacterService` factory, outfits and driver leases. Each is a thin door
// onto `scene/characters/` (`Characters.hpp` for the roster and factory,
// `Intent.hpp` for leases), so Luau and JavaScript share one body per method
// through the `ScriptMethods.cpp` table.
//
// Every method that writes refuses on a client with an error naming the
// authority; the readers answer anywhere.
namespace engine::script {
	class ScriptCall;

	// `humanoid:Move(direction: Vector3, relativeToCamera: boolean?)`. Writes the
	// humanoid's intent through the implicit script lease, taken when nobody
	// drives it; does nothing while another driver holds it. `relativeToCamera`
	// turns the direction by the world's camera heading when the world has a
	// camera controller, and is ignored on a dedicated server, which has none.
	void HumanoidMove(ScriptCall &call);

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

	// `CharacterService:GetDriver(character)` -> string, the lease kind's name.
	// "None" on a client, which never holds the intent row.
	void CharacterServiceGetDriver(ScriptCall &call);
}
