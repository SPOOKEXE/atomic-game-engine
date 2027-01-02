#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/render/portal/PortalDraws.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <string_view>

namespace engine::render {
	namespace {
		const world::Replica *ReplicaOf(ecs::Store &store) {
			// Plain scene stores need no mailbox types. Avoid registering a fallback
			// name here before world startup installs the replica snapshot codec.
			static const core::Name replicaName("world.Replica");
			if (!ecs::Components::Find(replicaName).IsValid()) return nullptr;
			return store.Resource<world::Replica>();
		}
		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}
		bool Rigid(const core::CFrame &frame) {
			const auto rotation = frame.Rotation();
			const float norm = glm::dot(rotation, rotation);
			return Finite(frame.Position) && std::isfinite(norm) && std::abs(norm - 1.0f) <= .001f;
		}
		bool Finite(const glm::mat4 &matrix) {
			for (int column = 0; column < 4; ++column) {
				for (int row = 0; row < 4; ++row) {
					if (!std::isfinite(matrix[column][row])) {
						return false;
					}
				}
			}
			return true;
		}
		void Sign(uint64_t &signature, float value) {
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value == 0 ? 0.0f : value));
		}
		void Sign(uint64_t &signature, const core::Vector3 &value) {
			Sign(signature, value.X);
			Sign(signature, value.Y);
			Sign(signature, value.Z);
		}
		void Sign(uint64_t &signature, const core::CFrame &value) {
			Sign(signature, value.Position);
			const auto rotation = value.Rotation();
			Sign(signature, rotation.x);
			Sign(signature, rotation.y);
			Sign(signature, rotation.z);
			Sign(signature, rotation.w);
		}
	}

	PortalDemandStatus BuildPortalEyeDemand(
		core::Name cameraKey,
		const View &eye,
		const PortalImageDemandSettings &settings,
		PortalImageDemand &demand
	) {
		const auto &camera = eye.Camera;
		const core::CFrame &cameraFrame = eye.VisibilityCameraFrame();
		if (!cameraKey.IsValid() || cameraKey.Text().size() > 256 ||
			cameraKey.Text().find('\0') != std::string_view::npos || !Rigid(cameraFrame) ||
			settings.Width == 0 || settings.Height == 0 || settings.MaximumExtent == 0 ||
			settings.MaximumExtent > MAX_PORTAL_IMAGE_EXTENT ||
			settings.RecursionDepth > MAX_PORTAL_IMAGE_RECURSION || settings.PixelBudget == 0 ||
			settings.PixelBudget > MAX_PORTAL_IMAGE_PIXELS || !std::isfinite(camera.NearPlane) ||
			camera.NearPlane <= 0 || !std::isfinite(camera.FarPlane) || camera.FarPlane <= camera.NearPlane ||
			!std::isfinite(camera.FieldOfViewRadians) || camera.FieldOfViewRadians <= 0 ||
			camera.FieldOfViewRadians >= 3.14159265358979323846f)
			return PortalDemandStatus::Invalid;
		const auto projection = eye.Projection.value_or(
			scene::ResolveCamera(cameraFrame, camera, float(settings.Width) / settings.Height).Projection
		);
		if (!Finite(projection) || projection[0][0] <= 0 || projection[1][1] <= 0)
			return PortalDemandStatus::Invalid;
		PortalImageRequest result;
		result.Projection = PortalImageProjection::Eye;
		if (eye.EyePlayer) result.EyePlayer = std::to_string(*eye.EyePlayer);
		result.ClipPlane = {};
		result.Key.PortalKey = cameraKey.Text();
		const auto &position = cameraFrame.Position;
		const auto rotation = cameraFrame.Rotation();
		result.Position = {position.X, position.Y, position.Z};
		result.Orientation = {rotation.x, rotation.y, rotation.z, rotation.w};
		const float near = camera.NearPlane;
		result.Frustum = {
			near * (projection[2][0] - 1) / projection[0][0],
			near * (projection[2][0] + 1) / projection[0][0],
			near * (projection[2][1] - 1) / projection[1][1],
			near * (projection[2][1] + 1) / projection[1][1],
			near,
			camera.FarPlane
		};
		scene::SurfaceLens lens;
		lens.Left = result.Frustum[0];
		lens.Right = result.Frustum[1];
		lens.Bottom = result.Frustum[2];
		lens.Top = result.Frustum[3];
		lens.NearPlane = near;
		lens.FarPlane = camera.FarPlane;
		const auto reconstructed = scene::SurfaceProjection(lens, cameraFrame);
		if (!Finite(reconstructed)) return PortalDemandStatus::Invalid;
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				if (std::abs(reconstructed[column][row] - projection[column][row]) > .00001f)
					return PortalDemandStatus::Unsupported;
		const uint32_t longest = std::max(settings.Width, settings.Height);
		const uint32_t extent = std::min(settings.MaximumExtent, longest);
		result.Width = std::max(1u, uint32_t(uint64_t(settings.Width) * extent / longest));
		result.Height = std::max(1u, uint32_t(uint64_t(settings.Height) * extent / longest));
		if (uint64_t(result.Width) * result.Height > settings.PixelBudget) return PortalDemandStatus::Invalid;
		result.PixelBudget = settings.PixelBudget;
		result.RecursionDepth = settings.RecursionDepth;
		Sign(result.Key.CameraRevision, cameraFrame);
		for (const unsigned char byte : result.EyePlayer)
			result.Key.CameraRevision = scene::MixSignature(result.Key.CameraRevision, byte);
		for (float value : result.Frustum)
			Sign(result.Key.CameraRevision, value);
		for (uint32_t value : {result.Width, result.Height, result.PixelBudget, result.RecursionDepth})
			result.Key.CameraRevision = scene::MixSignature(result.Key.CameraRevision, value);
		PortalImageDemand built;
		built.Request = std::move(result);
		built.Binding.World = eye.World;
		built.Binding.WorldName = eye.WorldName;
		built.Binding.ViewSlot = eye.Slot;
		built.Binding.Portal = cameraKey;
		built.Binding.Sampling = scene::ResolveSurfaceCamera(cameraFrame, reconstructed).ViewProjection;
		if (!Finite(built.Binding.Sampling)) return PortalDemandStatus::Invalid;
		demand = std::move(built);
		return PortalDemandStatus::Ready;
	}

	bool CollectPortalEyeGeometry(
		ecs::Store &store,
		core::Name destination,
		std::span<const scene::DrawInstance> instances,
		std::span<const core::CFrame> joints,
		std::vector<std::byte> &out,
		std::string &error
	) {
		ENGINE_PROFILE_CAT("collect eye geometry", core::ProfileCategory::Portals);
		ENGINE_DELTA("render.portals.eye.collect");
		if (!destination.IsValid()) {
			error = "invalid whole-eye geometry destination";
			return false;
		}
		const auto *replica = ReplicaOf(store);
		const auto ownWorld =
			replica && replica->Active && replica->Of.IsValid() ? replica->Of.Text() : store.Name();
		if (instances.empty()) {
			out.clear();
			error.clear();
			return true;
		}
		if (destination.Text() == ownWorld) {
			const auto *held = store.Resource<scene::CameraCharacterHold>();
			ecs::Entity root = held ? held->SourceRoot : ecs::NULL_ENTITY;
			if (!held) {
				const auto *local = store.Resource<scene::LocalPlayer>();
				const auto *character =
					local ? store.Get<scene::Character>(scene::CharacterOf(store, local->Instance)) : nullptr;
				if (character && store.Alive(character->Root)) root = character->Root;
			}
			std::vector<scene::DrawInstance> body;
			if (root != ecs::NULL_ENTITY) {
				for (const auto &row : instances) {
					if (row.Rig == root.Id && row.Variant == 0 && row.Surface < 0 &&
						(!row.SourceWorld.IsValid() || row.SourceWorld.Text() == store.Name())) {
						if (body.size() == MAX_PORTAL_GEOMETRY_ROWS) {
							error = "retained eye body exceeds row budget";
							return false;
						}
						body.push_back(row);
					}
				}
			}
			if (!body.empty()) return EncodePortalDraws(store, body, joints, out, error);
			out.clear();
			error.clear();
			return true;
		}
		out.clear();
		error.clear();
		return true;
	}
}
