#pragma once

// Works one view out before its first pass: the target, the draw list, the
// plan, the surface and portal budgets, the uploads and the device targets.
//
// This is the one writer of a `PreparedView`. The node families see the result
// through `ViewRecording::Prepared` and cannot reach this class's reference, so
// a header under `src/nodes/` has no reason to include this one.

#include "capture/ViewRecording.hpp"

#include <engine/core/types/AABB.hpp>

#include <glm/mat4x4.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <utility>

namespace engine::render {
	// Whether a view got as far as recording.
	enum class ViewStart : uint8_t {
		// The frame is set up and the graph may run.
		Recording,

		// Nothing to draw into, nothing allocatable, or a graph that is not
		// installed. The command buffer has already been dealt with and the
		// caller returns the result it holds.
		Abandoned,
	};

	struct TerrainFrame;

	class ViewPreparation {
	  public:
		using Impl = ViewRecording::Impl;

		// @param recording The view to prepare.
		// @param prepared  The storage `recording.Prepared` refers to.
		// @param input     The storage `recording.Input` refers to.
		ViewPreparation(ViewRecording &recording, PreparedView &prepared, ViewInput &input)
			: Recording(recording), Owner(recording.Owner), State(recording.State), Result(recording.Result),
			  Input(recording.Input), Prepared(prepared), Live(recording.Live), Given(input) {}

		// Runs every phase below, in order.
		//
		// @return Whether the graph may run. `Abandoned` has already ended the
		//         command buffer.
		ViewStart Begin();

	  private:
		// Signs everything the pixels depend on that the caller's damage cannot
		// see, and damages the whole view when it moved.
		void SignContent();

		// Takes the graph, the command buffer, and the colour and depth targets.
		// False has already ended the view.
		bool OpenTarget();

		// Moves the camera onto whole pixels where the frame asks for it. The size of the
		// picture decides the step, so this waits for the target.
		void SnapCamera();

		// This frame's projection, without the camera's place or a jitter.
		glm::mat4 Lens() const;

		// Sets `Prepared.CameraCut`. Opens the view's history when its pipeline keeps one, starting it over
		// after a cut, and damages a still scene while its picture is still being
		// built up.
		void OpenTemporalView();

		// Keeps the camera as it is for what is drawn after an `upscale` node, and
		// moves the one the scene is drawn with inside a pixel.
		void JitterCamera();

		// Gives back what the arrays below kept from a busier scene. Before anything of
		// this view points into them.
		void TrimViewRows();

		// Drops the rows whose mesh is not resident and those hidden by distance.
		void SelectRows();

		// Accepts the surface cameras, resolves the view's matrices and plans the
		// shared capture tree. False has already ended the view.
		bool AcceptSurfaces();

		// Runs the graph's entity nodes: culling, then the camera's draw order.
		// Culling follows the behaviour camera, so inspection can move the screen
		// camera without changing what the world submits.
		//
		// @return The bounds of every row, whatever survived.
		core::AABB RunEntityNodes();
		// The rows whose entities have a visibility row, ascending. Looked up again only for
		// a list that nobody promises to be the last one.
		std::span<const uint32_t> RowsObserved();
		// Takes the parts an impostor stands for out of the camera's order.
		void ChoosePartImpostors();
		void FitSunShadow(const core::AABB &worldBounds);
		// Sets `Prepared.GroundEye`.
		//
		// @return Where the middle ray meets the smooth ground, when the rays are parallel.
		std::optional<core::Vector3> AimAtGround();
		// Sets `Prepared.Focus`.
		//
		// @return How far around it the view sees when its rays are parallel, else zero.
		float AimFocus();
		// Widens a domain of the sun by the plants near a place.
		void FitFoliageShadow(core::AABB &bounds, const SunPlace &place);
		// And by the smooth ground near it.
		void FitTerrainShadow(core::AABB &bounds, const SunPlace &place);
		// Whether this frame is read back, as one picture that has to be whole.
		bool IsCaptured() const;

		// Splits the camera's order into its plain, mirror and blended runs.
		void PartitionCameraRows();

		// Gives the accepted surfaces their textures and signs what they show.
		void ScheduleSurfaces();
		// Picks which of them redraw. After the particles, the ribbons and the interface are
		// prepared, which are looked for only in a picture nothing else changed.
		void ChooseSurfaces();
		// Ends the signature of the mirrors with the maps of the sun, and takes up which rows
		// changed.
		void FollowSurfaceRows();
		// Notes how the shadows of this picture fall, for who asks later whether it stands.
		void NoteSunFall();
		// The maps of the sun beside the one every shadowed picture has, and whether each is live.
		std::array<std::pair<bool, const glm::mat4 *>, 4> FinerAndWiderSuns() const;

		// Copies and orders the rows the shadow and capture passes draw.
		void OrderWorldRows();
		// Puts last frame's order back when it still holds, with the blended rows sorted for
		// where the eye is now.
		//
		// @return `false` when the rows have to be ordered anew.
		bool KeepWorldOrder();
		void ChooseOverlayAndOcclusion();

		// Converts the frame's draw list into device rows and stages them. It
		// fills the mapped transfer buffer and builds the occlusion plan;
		// `ViewRecording::RecordUploads` records the copies.
		void PackInstances();
		void PackLights();
		void OpenTimings();
		void PrepareEffects();
		// Culls the view's plants for the camera and the sun's maps.
		void PrepareFoliage();
		// Moves the ground's work along and lists its chunks for the same eyes.
		void PrepareTerrain();
		// The same for the water painted beside it, on the frame its ground was prepared for.
		void PreparePaintedWater(const TerrainFrame &ground);
		void PrepareShadowsAndInterface();

		// Points the colour, window and depth targets at this view's textures and
		// sizes the material head's. False has already ended the view.
		bool OpenPassTargets();
		void FillUniforms();
		void GroupLenses();
		void BindSamplers();

		float CameraAspect() const {
			return static_cast<float>(Prepared.OutputWidth) / static_cast<float>(Prepared.OutputHeight);
		}

		// The box of each of `Prepared.Instances`, or nothing when no node bounded them.
		std::span<const core::AABB> RowBoxes;
		// What is known of the rows of the view, or null.
		const scene::RowFacts *Facts = nullptr;

		ViewRecording &Recording;
		Renderer &Owner;
		Impl *State;
		FrameResult &Result;
		const ViewInput &Input;
		PreparedView &Prepared;
		RecordingState &Live;
		// What `Input` reads, for `SnapCamera`.
		ViewInput &Given;

		// Whether the graph records mirror pictures, and how many mirrors one path
		// may cross; `AcceptSurfaces` decides both.
		bool CaptureSurfaces = false;
		uint32_t MirrorDepth = 0;
		// The frame's `graph::RecursionSettings` for the captures of this view.
		float CaptureScale = 1.0f;
		uint64_t CapturePixels = 0;
	};
}
