#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <studio/Viewports.hpp>

namespace studio {

	using engine::core::CFrame;
	using engine::core::Vector3;
	using engine::world::WorldId;

	engine::gui::Screen
	ResolveGuiPreviewScreen(GuiPreviewSettings settings, float panelWidth, float panelHeight) {
		return ResolveEmulatedDisplay(
				   settings.Device, panelWidth, panelHeight, settings.InterfaceScale, settings.TextScale
		)
			.Screen;
	}

	bool ViewportDirectionControls::WireframeContains(float x, float y) const {
		return x >= WireframeLeft && x <= WireframeRight && y >= WireframeTop && y <= WireframeBottom;
	}

	bool ViewportDirectionControls::FlatContains(float x, float y) const {
		return x >= WireframeLeft && x <= WireframeRight && y >= FlatTop &&
			   y <= FlatTop + WireframeBottom - WireframeTop;
	}

	bool ViewportDirectionControls::GimbalContains(float x, float y) const {
		const float reach = Radius + GimbalPadding;
		return std::abs(x - CentreX) <= reach && std::abs(y - CentreY) <= reach;
	}

	ViewportDirectionControls
	ResolveViewportDirectionControls(float panelX, float panelY, float panelWidth, float interfaceScale) {
		const float scale = std::max(interfaceScale, 0.01f);
		ViewportDirectionControls controls;
		controls.Radius = 28.0f * scale;
		controls.GimbalPadding = 18.0f * scale;
		controls.CentreX = panelX + panelWidth - controls.Radius - 20.0f * scale;
		controls.CentreY = panelY + controls.Radius + 20.0f * scale;

		const float buttonWidth = 88.0f * scale;
		const float buttonHeight = 24.0f * scale;
		controls.WireframeLeft = controls.CentreX - buttonWidth * 0.5f;
		controls.WireframeTop = controls.CentreY + controls.Radius + controls.GimbalPadding + 6.0f * scale;
		controls.WireframeRight = controls.WireframeLeft + buttonWidth;
		controls.WireframeBottom = controls.WireframeTop + buttonHeight;
		controls.FlatTop = controls.WireframeBottom + 4.0f * scale;
		return controls;
	}

	ViewportTargetSize ResolveViewportTargetSize(
		uint32_t panelWidth,
		uint32_t panelHeight,
		uint32_t imageWidth,
		uint32_t imageHeight,
		uint32_t maximumWidth,
		uint32_t maximumHeight
	) {
		const bool explicitImage = imageWidth > 0 && imageHeight > 0;
		const uint32_t sourceWidth = std::max(explicitImage ? imageWidth : panelWidth, 1u);
		const uint32_t sourceHeight = std::max(explicitImage ? imageHeight : panelHeight, 1u);

		double scale = 1.0;
		if (maximumWidth > 0) {
			scale = std::min(scale, static_cast<double>(maximumWidth) / static_cast<double>(sourceWidth));
		}
		if (maximumHeight > 0) {
			scale = std::min(scale, static_cast<double>(maximumHeight) / static_cast<double>(sourceHeight));
		}

		return ViewportTargetSize{
			std::max(static_cast<uint32_t>(std::llround(static_cast<double>(sourceWidth) * scale)), 1u),
			std::max(static_cast<uint32_t>(std::llround(static_cast<double>(sourceHeight) * scale)), 1u),
		};
	}

	CFrame ViewportFlatness::Eye(const CFrame &pose, float reach) const {
		if (!Flat) return pose;
		return CFrame(pose.Position - pose.LookVector() * reach, pose.Rotation());
	}

	void ViewportFlatness::Apply(engine::scene::Camera &lens, float reach) const {
		if (!Flat) return;
		lens.Projection = engine::scene::CameraProjection::Orthographic;
		lens.OrthographicSize = Height;
		lens.NearPlane = std::min(lens.NearPlane, reach);
		lens.FarPlane = reach * 2.0f;
	}

	void ViewportFlatness::ClearFog(engine::scene::WorldLighting &lighting, float reach) const {
		if (!Flat) return;
		const float near = Height * 0.5f / std::tan(engine::scene::Camera{}.FieldOfViewRadians * 0.5f);
		const float past = std::max(reach - near, 0.0f);
		lighting.FogStart += past;
		lighting.FogEnd += past;
	}

	void ViewportFlatness::Enter(CFrame &pose, float distance, float fieldOfViewRadians) {
		if (Flat) return;
		Flat = true;
		Height = 2.0f * distance * std::tan(fieldOfViewRadians * 0.5f);
		Zoom(0.0f);
		pose = CFrame(pose.Position + pose.LookVector() * distance, pose.Rotation());
	}

	void ViewportFlatness::Leave(CFrame &pose, float fieldOfViewRadians) {
		if (!Flat) return;
		Flat = false;
		const float distance = Height * 0.5f / std::tan(fieldOfViewRadians * 0.5f);
		pose = CFrame(pose.Position - pose.LookVector() * distance, pose.Rotation());
	}

	void ViewportFlatness::Zoom(float notches) {
		Height = std::clamp(Height * std::pow(0.88f, notches), 0.01f, 100000.0f);
	}

	ViewportCameraPose FaceSide(const Vector3 &centre, ViewportSide side) {
		constexpr float QUARTER = std::numbers::pi_v<float> * 0.5f;
		ViewportCameraPose pose;
		switch (side) {
		case ViewportSide::Top:
			pose.Pitch = -QUARTER;
			break;
		case ViewportSide::Bottom:
			pose.Pitch = QUARTER;
			break;
		case ViewportSide::Front:
			pose.Yaw = QUARTER * 2.0f;
			break;
		case ViewportSide::Back:
			break;
		case ViewportSide::Left:
			pose.Yaw = -QUARTER;
			break;
		case ViewportSide::Right:
			pose.Yaw = QUARTER;
			break;
		case ViewportSide::Isometric:
			// Down the long diagonal of a cube, where all three axes look the same length.
			pose.Yaw = QUARTER * 0.5f;
			pose.Pitch = -std::atan(std::sqrt(0.5f));
			break;
		}
		pose.Frame = CFrame(centre, CFrame::Angles(pose.Pitch, pose.Yaw, 0.0f).Rotation());
		return pose;
	}

	ViewportCameraPose DefaultViewportCamera() {
		ViewportCameraPose pose;
		pose.Frame = CFrame::LookAt(Vector3{0.0f, 30.0f, 30.0f}, Vector3::Zero);
		const Vector3 angles = pose.Frame.ToAngles();
		pose.Pitch = angles.X;
		pose.Yaw = angles.Y;
		return pose;
	}

	engine::ecs::Entity CreateRuntimeCamera(engine::ecs::Store &store, const ViewportCameraPose &pose) {
		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		if (workspace == engine::ecs::NULL_ENTITY) {
			return engine::ecs::NULL_ENTITY;
		}

		const engine::ecs::Entity camera =
			store.CreatePredictedInstance(engine::scene::CameraClass(), "Camera");
		if (camera == engine::ecs::NULL_ENTITY) {
			return camera;
		}

		store.SetParent(camera, workspace);
		store.Set(camera, engine::scene::TransientComponent{});
		store.Set(camera, engine::ecs::ClientLocal{});
		store.Set(camera, engine::scene::Transform{pose.Frame});

		engine::scene::ActiveCamera active;
		if (const auto *existing = store.Resource<engine::scene::ActiveCamera>(); existing != nullptr) {
			active = *existing;
		}
		active.Entity = camera;
		store.SetResource(active);
		return camera;
	}

	engine::ecs::Entity RuntimeCameraOf(const engine::ecs::Store &store) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		if (active == nullptr || active->Entity == engine::ecs::NULL_ENTITY || !store.Alive(active->Entity)) {
			return engine::ecs::NULL_ENTITY;
		}
		if (store.Get<engine::scene::Camera>(active->Entity) == nullptr ||
			store.Get<engine::scene::Transform>(active->Entity) == nullptr) {
			return engine::ecs::NULL_ENTITY;
		}
		return active->Entity;
	}

	Vector3
	CameraRelativeMovement(const CFrame &rotation, const float forward, const float right, const float up) {
		return rotation.LookVector() * forward + rotation.RightVector() * right + rotation.UpVector() * up;
	}

	CFrame SnapViewportCameraDirection(const CFrame &frame, const Vector3 &direction) {
		const float alignment = frame.LookVector().Dot(direction);
		constexpr float ALIGNED = 0.9999f;
		if (alignment > ALIGNED || alignment < -ALIGNED) {
			const Vector3 inverse = direction * (alignment > 0.0f ? -1.0f : 1.0f);
			return CFrame::LookAt(frame.Position, frame.Position + inverse, frame.UpVector());
		}

		return CFrame::LookAt(frame.Position, frame.Position + direction);
	}

	void ViewportCameraMemory::Use(WorldId world, ViewportCameraPose &pose) {
		if (world == Current) {
			return;
		}

		if (Current.IsValid()) {
			Remembered[Current.Index] = pose;
		}
		if (!world.IsValid()) {
			Current = {};
			return;
		}

		if (!Initialised) {
			Initialised = true;
			Current = world;
			Remembered[world.Index] = pose;
			return;
		}

		Current = world;
		const auto found = Remembered.find(world.Index);
		pose = found == Remembered.end() ? DefaultViewportCamera() : found->second;
		Remembered[world.Index] = pose;
	}

	void ViewportCameraMemory::Place(WorldId world, const ViewportCameraPose &pose) {
		Current = world;
		if (world.IsValid()) {
			Initialised = true;
			Remembered[world.Index] = pose;
		}
	}

	void ViewportCameraMemory::Forget(WorldId world) {
		if (!world.IsValid()) return;
		Remembered.erase(world.Index);
		if (Current == world) Current = {};
	}

	ViewportCanvas CanvasForViewport(
		float panelX, float panelY, float panelWidth, float panelHeight, float pointerX, float pointerY
	) {
		return ViewportCanvas{
			panelWidth,
			panelHeight,
			pointerX - panelX,
			pointerY - panelY,
		};
	}

	ViewportGuiSource ViewportGuiSourceFor(bool running, bool clientView) {
		if (clientView) {
			return ViewportGuiSource::PlayerGui;
		}
		return running ? ViewportGuiSource::None : ViewportGuiSource::StarterGui;
	}

	size_t
	ChooseViewportFor(WorldId world, WorldId mainWorld, bool mainOpen, std::span<const PanelView> panels) {
		if (!world.IsValid()) {
			return NO_VIEWPORT;
		}

		// Already on screen, main panel first - it is the one somebody means by
		// "the view" when the world is the scene they are editing.
		if (mainOpen && mainWorld == world) {
			return 0;
		}

		for (size_t index = 0; index < panels.size(); index++) {
			if (panels[index].Open && panels[index].World == world) {
				return index + 1;
			}
		}

		// **The main panel, reopened, when this world is what it draws.** A
		// server view shut from its title bar comes back here rather than as an
		// extra pinned over the top of the panel that should have shown it.
		if (!mainOpen && mainWorld == world) {
			return 0;
		}

		// A panel that is closed, or open and following the active scene rather
		// than pinned to one. Either is free: nobody has said it must show
		// something else.
		for (size_t index = 0; index < panels.size(); index++) {
			if (!panels[index].Open || !panels[index].World.IsValid()) {
				return index + 1;
			}
		}

		return NO_VIEWPORT;
	}
}
