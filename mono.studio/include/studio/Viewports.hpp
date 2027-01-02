#pragma once

// arch-waiver public-header: forward studio API. Editor integrations use this
// complete multi-viewport contract.

// Which panel shows a world, when somebody asks to see one.
//
// **The half of "View" that can be silently wrong, in a header for
// `studio/Presentation.hpp`'s reason**: `Editor` needs a window, a device and a
// universe to construct, so a decision made inside it is one no test can reach.
// This one has three ways to be wrong and none of them looks like a fault:
//
// - **Opening a second panel on a world already on screen.** `PresentWorld`
//   round-robins one panel per frame, so two views of one world halve the rate
//   of both. The picture is correct and half as smooth, which reads as the
//   editor being slow rather than as a panel too many.
// - **Taking a panel somebody has pointed at another scene.** That is the editor
//   rearranging a layout on its owner's behalf, and the scene they were watching
//   is simply gone.
// - **Minting a panel when a free one exists.** Every panel is a
//   `render::SceneTarget` and a turn in the rotation, kept for the session.
//
// @tier L13 · client

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/world/World.hpp>

#include <array>
#include <client/ClientLocale.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <studio/DeviceEmulator.hpp>
#include <studio/Projection.hpp>
#include <unordered_map>

namespace engine::scene {
	struct WorldLighting;
}

namespace engine::ecs {
	class Store;
}

namespace studio {

	// Viewer-only interaction state supplied to GUI compilation.
	enum class GuiPreviewState : uint8_t { None, Hovered, Pressed };
	// Editor-only device, scale, locale, and interaction settings for one
	// viewport panel. The device is the emulator's: it shapes the picture and
	// the interface canvas in Edit, and the played world's devices in Play.
	struct GuiPreviewSettings {
		// The emulated device that determines the canvas.
		DeviceEmulation Device;
		// Scale applied to interface geometry.
		float InterfaceScale = 1.0f;
		// Scale applied to interface text.
		float TextScale = 1.0f;
		// The locale the interface is shown in, as a canonical tag. Viewer state,
		// so switching it never edits the world being inspected. A played client
		// is told, and a script of its own may change it back here.
		std::string Locale{engine::scene::DEFAULT_LOCALE};
		// Keeps `Locale` and a played client's `LocalizationService` the same.
		client::LocaleFollower Follower;
		// Whether text with no translation in `Locale` is marked.
		bool MarkMissing = true;
		// Viewer-only interaction state for the selected GUI instance. This is
		// fed into CompileRequest and never changes authored interaction state.
		GuiPreviewState State = GuiPreviewState::None;
	};
	// Resolves the GUI canvas visible within a viewport panel: the panel itself,
	// or the emulated device's logical canvas and safe area.
	engine::gui::Screen
	ResolveGuiPreviewScreen(GuiPreviewSettings settings, float panelWidth, float panelHeight);

	// No panel. Also what `ChooseViewportFor` says when one has to be made.
	//
	// **Not zero, because zero is the main viewport** - the one index in this
	// program that is a real panel and reads as "none" to anybody who has met a
	// null handle first.
	//
	// @since v0.14
	inline constexpr size_t NO_VIEWPORT = static_cast<size_t>(-1);

	// One extra viewport panel, as this decision sees it.
	//
	// @since v0.14
	struct PanelView {
		// The world it is pinned to, or an invalid id when it follows the
		// active scene.
		engine::world::WorldId World;

		// Whether the panel exists on screen.
		bool Open = false;
	};

	// Screen-space layout shared by the direction gizmo and its view toggles.
	//
	// @since v0.25
	struct ViewportDirectionControls {
		// Direction-gizmo circle and its interaction padding.
		//@{
		float CentreX = 0.0f;
		float CentreY = 0.0f;
		float Radius = 0.0f;
		float GimbalPadding = 0.0f;
		//@}

		// Wireframe button bounds in display coordinates.
		//@{
		float WireframeLeft = 0.0f;
		float WireframeTop = 0.0f;
		float WireframeRight = 0.0f;
		float WireframeBottom = 0.0f;
		//@}

		// The button under it, of the same size, that turns the view flat and back.
		float FlatTop = 0.0f;

		// Tests whether a display-space point is inside the wireframe button.
		//
		// @param x Display-space horizontal coordinate.
		// @param y Display-space vertical coordinate.
		// @return True for points on or inside the button bounds.
		bool WireframeContains(float x, float y) const;
		// The same for the flat view button.
		bool FlatContains(float x, float y) const;
		// The same for the direction gizmo with its padding.
		bool GimbalContains(float x, float y) const;
	};

	// Why a view control is greyed, wherever it is shown.
	//@{
	inline constexpr const char *GRID_REFUSAL =
		"A player's view shows no grid. It is drawn in Edit and in the server's view.";
	inline constexpr const char *ORBIT_REFUSAL = "Show the 3D cursor first. The camera turns around it.";
	//@}

	// Places the view toggles immediately below the top-right direction gizmo.
	//
	// @param panelX        Viewport panel left edge in display coordinates.
	// @param panelY        Viewport panel top edge in display coordinates.
	// @param panelWidth    Viewport panel width in display pixels.
	// @param interfaceScale Studio interface scale.
	// @return The direction gizmo and wireframe-button display-space layout.
	// @since v0.25
	ViewportDirectionControls
	ResolveViewportDirectionControls(float panelX, float panelY, float panelWidth, float interfaceScale);

	// The logical canvas and pointer coordinates a game interface receives from
	// one viewport panel. GPU targets may be block-rounded or high-DPI; neither
	// changes authored ScreenGui layout.
	//
	// @since v0.15
	struct ViewportCanvas {
		// The canvas the game interface believes it is laid out on. See the note
		// above: this is the authored size and not the render target's, which
		// may be rounded or scaled.
		//@{
		float Width = 0.0f;
		float Height = 0.0f;
		//@}

		// Where the pointer is on that same canvas, so a hit test inside the
		// panel agrees with the layout the panel drew.
		//@{
		float PointerX = 0.0f;
		float PointerY = 0.0f;
		//@}
	};

	// Which game-interface tree one Studio viewport may draw and route.
	//
	// A server viewport has no local player and therefore no client interface.
	// Keeping that as an explicit source rather than relying on an empty viewer
	// prevents a future generic compiler request from exposing every player's UI.
	//
	// @since v0.23
	enum class ViewportGuiSource : uint8_t {
		StarterGui,
		PlayerGui,
		None,
	};

	// The pixel extent one viewport asks the renderer to allocate.
	//
	// @since v0.23
	struct ViewportTargetSize {
		// Target width in pixels.
		uint32_t Width = 1;
		// Target height in pixels.
		uint32_t Height = 1;
	};

	// Resolves one panel's render extent without changing its aspect ratio.
	// Camera ceilings scale both axes together; clamping them independently
	// makes a wide or tall panel render through a different-shaped lens and the
	// resulting image stretches when it fills the panel. A complete explicit
	// image pair replaces the panel size but follows the same ceiling rule.
	//
	// @param panelWidth    Panel width in display pixels.
	// @param panelHeight   Panel height in display pixels.
	// @param imageWidth    Explicit camera image width, or zero for the panel.
	// @param imageHeight   Explicit camera image height, or zero for the panel.
	// @param maximumWidth  Camera width ceiling, or zero for no ceiling.
	// @param maximumHeight Camera height ceiling, or zero for no ceiling.
	// @return A positive pixel extent with the selected source aspect preserved.
	// @since v0.23
	ViewportTargetSize ResolveViewportTargetSize(
		uint32_t panelWidth,
		uint32_t panelHeight,
		uint32_t imageWidth,
		uint32_t imageHeight,
		uint32_t maximumWidth,
		uint32_t maximumHeight
	);

	// The editor-owned pose of one viewport camera.
	//
	// @since v0.19
	struct ViewportCameraPose {
		// World frame and the editor's decomposed orbit angles.
		//@{
		engine::core::CFrame Frame;
		float Yaw = 0.0f;
		float Pitch = 0.0f;
		//@}
	};

	// The sides a flat view can look from. Named as the faces of a part are, so `Front`
	// shows the `-Z` side.
	//
	// @since v0.28
	enum class ViewportSide : uint8_t { Top, Bottom, Front, Back, Left, Right, Isometric };

	// How one viewport flattens the world, whichever camera it looks through: its own, a
	// followed one or a playing client's. Those cameras keep their pose and lens.
	//
	// While `Flat`, the panel's pose is the point in the middle of the picture rather
	// than an eye, so turning turns around what is being looked at. The camera that
	// draws it stands `reach` metres back and sees as far past it, so nothing near the
	// point is cut away.
	//
	// @since v0.28
	struct ViewportFlatness {
		// Whether things keep their size at any distance.
		bool Flat = false;
		// How many metres the picture's height covers while flat.
		float Height = 20.0f;
		// Whether `Height` is what a client's own camera covers at its player, so the
		// game's zoom sets it and the panel's wheel does not.
		bool SizedByPlayer = false;

		// Where the camera that draws `pose` stands.
		engine::core::CFrame Eye(const engine::core::CFrame &pose, float reach) const;
		// Gives `lens` the flat projection, or leaves it alone.
		void Apply(engine::scene::Camera &lens, float reach) const;
		// Starts the fog where a camera with a vanishing point would stand for a picture of
		// this height. The flat one stands `reach` behind that, and its picture would be all fog.
		void ClearFog(engine::scene::WorldLighting &lighting, float reach) const;

		// Turns flat or back, keeping the point `distance` metres ahead in place and at
		// its size. Leaving works the distance out again from `Height`.
		//
		// @param pose                The panel's pose, moved between eye and point.
		// @param distance            Metres from the eye to that point, read on entering.
		// @param fieldOfViewRadians  The perspective lens on the other side of the change.
		//@{
		void Enter(engine::core::CFrame &pose, float distance, float fieldOfViewRadians);
		void Leave(engine::core::CFrame &pose, float fieldOfViewRadians);
		//@}

		// One notch of zoom about the middle of the picture. Positive goes nearer.
		void Zoom(float notches);
	};

	// The pose that looks at `centre` from a side, with the world upright.
	ViewportCameraPose FaceSide(const engine::core::Vector3 &centre, ViewportSide side);

	// The default eye for a world a viewport has not visited before.
	//
	// @since v0.19
	ViewportCameraPose DefaultViewportCamera();

	// Creates this Studio run's local Camera and makes it the world camera.
	// Its reserved local identity is neither saved nor replicated.
	//
	// @param store The running server world.
	// @param pose  The initial runtime camera placement.
	// @return The new camera, or `NULL_ENTITY` when the world has no workspace.
	// @since v0.25
	engine::ecs::Entity CreateRuntimeCamera(engine::ecs::Store &store, const ViewportCameraPose &pose);

	// Finds this world's usable current camera. Each runtime world owns a
	// separate `ActiveCamera`; a viewport only reads the one belonging to the
	// world it is presenting.
	//
	// @param store The world to inspect.
	// @return Its active camera when it has a camera and transform, otherwise
	//         `NULL_ENTITY`.
	// @since v0.25
	engine::ecs::Entity RuntimeCameraOf(const engine::ecs::Store &store);

	// Combines fly-camera input in the camera's own basis. Q and E belong to
	// the same basis as WASD, so pitching the camera also pitches its vertical
	// movement instead of leaving it tied to the world's Y axis.
	//
	// @param rotation Camera rotation without translation.
	// @param forward  Signed W/S input.
	// @param right    Signed D/A input.
	// @param up       Signed E/Q input.
	// @return The unnormalised movement vector.
	// @since v0.20
	engine::core::Vector3
	CameraRelativeMovement(const engine::core::CFrame &rotation, float forward, float right, float up);

	// Snaps a viewport camera to a signed world axis. Selecting the axis it is
	// already looking along reverses the view while retaining its screen-up
	// direction, which makes the coincident positive and negative gizmo handles
	// act as a toggle.
	//
	// @param frame     Current camera frame.
	// @param direction Unit signed world axis selected by the gizmo.
	// @return The snapped frame at the same position.
	// @since v0.23
	engine::core::CFrame
	SnapViewportCameraDirection(const engine::core::CFrame &frame, const engine::core::Vector3 &direction);

	// Per-panel, per-world camera memory. This is editor session state only and
	// never enters a world document, snapshot or replication stream.
	//
	// @since v0.19
	class ViewportCameraMemory {
	  public:
		// Saves the current world's pose and restores the destination's. The
		// first world adopts the pose the panel was initialised with.
		void Use(engine::world::WorldId world, ViewportCameraPose &pose);

		// Starts this panel on an explicit pose, used when another viewport asks
		// for a sibling view of what it is already showing.
		void Place(engine::world::WorldId world, const ViewportCameraPose &pose);

		// Forgets a retired world so a reused slot starts with the default pose.
		void Forget(engine::world::WorldId world);

	  private:
		engine::world::WorldId Current;
		std::unordered_map<uint32_t, ViewportCameraPose> Remembered;
		// Distinguishes a fresh viewport from one whose last world retired.
		bool Initialised = false;
	};

	// Resolves panel-local game UI coordinates without involving render-target
	// allocation dimensions.
	//
	// @since v0.15
	ViewportCanvas CanvasForViewport(
		float panelX, float panelY, float panelWidth, float panelHeight, float pointerX, float pointerY
	);

	// Selects the interface source for one viewport. Edit views author the
	// StarterGui template, client replicas see only their own PlayerGui, and a
	// running authority has no interface to render or receive input.
	//
	// @param running Whether this is the authority world of a live run.
	// @param clientView Whether this viewport shows a client replica.
	// @return The only game-interface source this viewport may use.
	// @since v0.23
	ViewportGuiSource ViewportGuiSourceFor(bool running, bool clientView);

	// Which panel should show a world.
	//
	// **A panel already showing it wins over everything**, including a free one:
	// somebody pressing View on a row they are already looking at is asking
	// where it is, not for a second copy.
	//
	// **The main panel is offered only when it would show this world anyway.** It
	// follows the active scene and cannot be pinned, so handing it back for some
	// other world would be a panel that shows the wrong thing the moment anybody
	// clicks a scene.
	//
	// @param world     The world wanted. An invalid id has no panel.
	// @param mainWorld What the main panel draws - the active scene.
	// @param mainOpen  Whether the main panel is on screen.
	// @param panels    The extras, in index order. Index `i` here is panel
	//                  `i + 1`, which is the numbering `Editor::ExtraAt` uses.
	// @return The panel index, or `NO_VIEWPORT` when a new one has to be made.
	// @since v0.14
	size_t ChooseViewportFor(
		engine::world::WorldId world,
		engine::world::WorldId mainWorld,
		bool mainOpen,
		std::span<const PanelView> panels
	);
}
