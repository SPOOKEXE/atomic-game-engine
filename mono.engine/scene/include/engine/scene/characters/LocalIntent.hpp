#pragma once

// What the local player asks of their own character, before it becomes intent.
//
// A client's control script calls `Player:Move`, `Player:SetFacingDirection` and
// sets `Humanoid.Jump` on its active character. On a client those writes land in
// `LocalMoveIntent`, a resource that never leaves the machine. The host then
// turns it into intent: a networked client sends it as `game::MoveInput`, and an
// authority-hosted client with a `LocalPlayer` writes `CharacterIntent` through
// the player's lease with `ApplyLocalIntent`.
//
// `RenderPose` is the other half of a client's view of its own character: the
// pose the character is drawn at this frame, which on a predicting client is not
// the row's. A camera script reads it through `BasePart:GetRenderCFrame()`.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The local player's requested movement. A resource on a world with a
	// `LocalPlayer`; client-local, never replicated.
	//
	// Widest first with explicit padding: the object representation is what a
	// snapshot writes.
	//
	// @since v0.26
	struct LocalMoveIntent {
		// The humanoid the edits below are for, and the input tick that first
		// carried them to the authority, zero until one has.
		//@{
		ecs::Entity EditedHumanoid;
		uint64_t EditTick = 0;
		//@}

		// The active root's cumulative portal map when `Direction` was set, so a
		// host can turn a direction read before a crossing it has not seen yet.
		core::CFrame TransitFrame;

		// Desired world-space direction, length at most one.
		core::Vector3 Direction;

		// Desired facing, zero when the body faces its walk.
		core::Vector3 Facing;

		// The active root's `PortalTransit::Serial` when `Direction` was set.
		uint32_t TransitSerial = 0;

		// The `Humanoid.HipHeight` this client's script set, while
		// `EditsHipHeight`.
		float HipHeight = 0.0f;

		// Whether the root carried a `PortalTransit` when `Direction` was set.
		bool HasTransit = false;

		// Whether `Humanoid.Jump` is held true.
		bool JumpHeld = false;

		// Whether a jump went true since a tick last took it. Kept until taken,
		// so a tap between two ticks still reaches one.
		bool JumpPending = false;

		// What a script here set on its own humanoid and the authority has not
		// answered yet: sent with every move until it does.
		//@{
		bool EditsHipHeight = false;
		bool EditsPlatformStand = false;
		bool PlatformStand = false;
		//@}

		// Explicit padding.
		uint8_t Reserved[6] = {};
	};

	// The pose one root is drawn at this frame, when that is not its row. A
	// predicting client writes it for its own character before the frame's
	// scripts run. Client-local, never replicated.
	//
	// @since v0.26
	struct RenderPose {
		// The root drawn away from its row, or null for none.
		ecs::Entity Root;

		// Where it is drawn.
		core::CFrame Frame;

		// The root's `PortalTransit` as drawn: the row's, with the crossings
		// the prediction made that the row does not hold yet composed on.
		// Meaningful when `PredictedTransits` is not zero.
		core::CFrame TransitFrame;
		float TransitScale = 1.0f;
		uint32_t TransitSerial = 0;

		// How many crossings the drawn pose is ahead of the row.
		uint32_t PredictedTransits = 0;

		// Explicit padding.
		uint32_t Reserved = 0;
	};

	struct PortalTransit;

	// A part's `PortalTransit` as it is drawn: the `RenderPose` one for the
	// drawn root while it is ahead of its row, else the row's. What a camera
	// script turns by and what a move is stamped against, so both follow the
	// body the player sees.
	//
	// @return False for a part that never crossed.
	bool DrawnTransitOf(const ecs::Store &store, ecs::Entity part, PortalTransit &out);

	// The active character's humanoid of the world's `LocalPlayer`, or null.
	ecs::Entity LocalActiveHumanoid(const ecs::Store &store);

	// Records the local player's move. The direction is clamped to unit length,
	// and `relativeToCamera` turns it by `CameraRelative` first.
	//
	// @return `false` with nothing written for non-finite numbers or a world
	//         with no `LocalPlayer`.
	bool SetLocalMove(ecs::Store &store, const core::Vector3 &direction, bool relativeToCamera);

	// Records the local player's facing; zero clears it.
	//
	// @return `false` for non-finite numbers or a world with no `LocalPlayer`.
	bool SetLocalFacing(ecs::Store &store, const core::Vector3 &direction);

	// Records `Humanoid.Jump` for the local active character: `true` holds it
	// and latches one pending jump, `false` releases the hold only.
	//
	// @return `false` for a world with no `LocalPlayer`.
	bool SetLocalJump(ecs::Store &store, bool held);

	// Whether a tick should send a jump: held, or pending since the last take.
	bool LocalJumpWanted(const ecs::Store &store);

	// Clears the pending jump once a tick has sent or applied it.
	void ConsumeLocalJump(ecs::Store &store);

	// Records `Humanoid.HipHeight` or `Humanoid.PlatformStand` set by a script of
	// this replica on its own character. The row stays the authority's; the edit
	// goes with the next moves and the prediction follows it at once.
	//
	// @return `false` when `humanoid` is not the local active character's.
	//@{
	bool SetLocalHipHeight(ecs::Store &store, ecs::Entity humanoid, float height);
	bool SetLocalPlatformStand(ecs::Store &store, ecs::Entity humanoid, bool standing);
	//@}

	// `LocalMoveIntent` while it holds an edit of `humanoid`, otherwise null.
	const LocalMoveIntent *LocalEditsOf(const ecs::Store &store, ecs::Entity humanoid);

	// What the two properties read as here: the pending edit, else the row.
	//@{
	float HipHeightOf(const ecs::Store &store, ecs::Entity humanoid);
	bool PlatformStandOf(const ecs::Store &store, ecs::Entity humanoid);
	//@}

	// Notes that the move of input `tick` carried the pending edits.
	void NoteLocalEditsSent(ecs::Store &store, uint64_t tick);

	// Drops the edits once the authority has answered an input that carried them.
	//
	// @param oldestPending The oldest input it has not answered, or zero for none.
	void SettleLocalEdits(ecs::Store &store, uint64_t oldestPending);

	// Turns a camera-space direction (X right, Z back, as Roblox's
	// `relativeToCamera`) into world space by the active camera's yaw about the
	// local character's up axis (world up without one). Unchanged when the world
	// has no active camera. A character that swims goes along the camera's whole
	// look, up and down too.
	core::Vector3 CameraRelative(const ecs::Store &store, const core::Vector3 &direction);

	// Writes `LocalMoveIntent` into the local active character's
	// `CharacterIntent` through the player's lease, taking the jump. The
	// authority-hosted client's half of input: a networked client sends a
	// `game::MoveInput` instead.
	//
	// @return `true` when an intent was written.
	bool ApplyLocalIntent(ecs::Store &store);

	// The frame `part` is drawn at this frame: the `RenderPose` for that root
	// (or a limb hanging off it), otherwise its row blended from
	// `PreviousTransform` by the frame's alpha, otherwise its row. In a replica
	// that is always the row, also for a body that is drawn from smoothed ticks.
	//
	// @return `false` when the part has no `Transform`.
	bool RenderFrameOf(const ecs::Store &store, ecs::Entity part, core::CFrame &frame);
}
