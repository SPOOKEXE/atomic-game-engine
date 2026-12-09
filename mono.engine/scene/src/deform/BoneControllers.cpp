// See `engine/scene/deform/BoneControllers.hpp`.
//
// A bone's world frame is parent * Rest * Transform (`ResolveBone`), so a
// wanted world frame W gives Transform = Rest^-1 * parent^-1 * W, with parent
// recovered as world * (Rest * Transform)^-1.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/core/Kinematics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>

namespace engine::scene {

	namespace {
		namespace kin = core::kinematics;
		using core::CFrame;
		using core::Vector3;

		std::mutex &Lock() {
			static std::mutex lock;
			return lock;
		}

		// How far each controller's tip ended from its target, by (world,
		// controller).
		std::map<std::pair<uint64_t, uint64_t>, float> &Errors() {
			static std::map<std::pair<uint64_t, uint64_t>, float> errors;
			return errors;
		}

		// Last solve per (world, controller).
		std::map<std::pair<uint64_t, uint64_t>, std::vector<BoneInterpolation>> &Solves() {
			static std::map<std::pair<uint64_t, uint64_t>, std::vector<BoneInterpolation>> solves;
			return solves;
		}

		bool Finite(const Vector3 &point) {
			return std::isfinite(point.X) && std::isfinite(point.Y) && std::isfinite(point.Z);
		}

		CFrame Blend(const CFrame &from, const CFrame &to, float weight) {
			const float w = std::clamp(weight, 0.0f, 1.0f);
			return CFrame(
				from.Position + (to.Position - from.Position) * w,
				glm::slerp(from.Rotation(), to.Rotation(), w)
			);
		}
	}

	const core::Name &IKSolverEnum() {
		static const core::Name name("IKSolver");
		return name;
	}

	ecs::ClassId IKHierarchyBoneControllerClass() {
		return ecs::Classes::Find(core::Name("IKHierarchyBoneController"));
	}

	ecs::ClassId SpringBoneControllerClass() {
		return ecs::Classes::Find(core::Name("SpringBoneController"));
	}

	ecs::ClassId IKCustomBoneControllerClass() {
		return ecs::Classes::Find(core::Name("IKCustomBoneController"));
	}

	std::optional<CFrame> TargetFrameOf(const ecs::Store &store, ecs::Entity target) {
		if (target == ecs::NULL_ENTITY || !store.Alive(target)) return std::nullopt;
		if (store.Get<TrackedVertex>(target) || store.Get<TrackedTriangle>(target)) {
			const std::optional<MeshPoint> point = EvaluateTracked(store, target);
			if (!point) return std::nullopt;
			return point->Frame();
		}
		if (store.Get<Bone>(target)) return ResolveBone(store, target);
		if (const Attachment *attachment = store.Get<Attachment>(target)) return attachment->WorldFrame;
		if (const Transform *transform = store.Get<Transform>(target)) return transform->Frame;
		return std::nullopt;
	}

	std::vector<ecs::Entity> BoneChainOf(const ecs::Store &store, ecs::Entity controller) {
		std::vector<ecs::Entity> chain;
		if (const IKHierarchyChain *hierarchy = store.Get<IKHierarchyChain>(controller)) {
			ecs::Entity bone = hierarchy->RootBone;
			const size_t limit = hierarchy->ChainLength > 0 ? size_t(hierarchy->ChainLength) : 256;
			while (bone != ecs::NULL_ENTITY && store.Alive(bone) && store.Get<Bone>(bone) &&
				   chain.size() < limit) {
				chain.push_back(bone);
				ecs::Entity next = ecs::NULL_ENTITY;
				store.EachChild(bone, [&](ecs::Entity child) {
					if (next == ecs::NULL_ENTITY && store.Get<Bone>(child)) next = child;
				});
				bone = next;
			}
		} else if (const IKCustomChain *custom = store.Get<IKCustomChain>(controller)) {
			for (uint32_t i = 0; i < std::min<uint32_t>(custom->Count, IK_CUSTOM_CAPACITY); ++i)
				if (store.Alive(custom->Bones[i]) && store.Get<Bone>(custom->Bones[i]))
					chain.push_back(custom->Bones[i]);
		}
		return chain;
	}

	bool SetBoneChain(ecs::Store &store, ecs::Entity controller, std::span<const ecs::Entity> bones) {
		IKCustomChain *custom = store.GetMutable<IKCustomChain>(controller);
		if (custom == nullptr || bones.size() > IK_CUSTOM_CAPACITY) return false;
		for (const ecs::Entity bone : bones)
			if (!store.Alive(bone) || store.Get<Bone>(bone) == nullptr) return false;
		*custom = IKCustomChain{};
		custom->Count = uint32_t(bones.size());
		std::copy(bones.begin(), bones.end(), custom->Bones);
		return true;
	}

	bool SolveBoneController(ecs::Store &store, ecs::Entity controller) {
		const IKBoneController *settings = store.Get<IKBoneController>(controller);
		if (settings == nullptr || !settings->Enabled) return false;
		const std::vector<ecs::Entity> chain = BoneChainOf(store, controller);
		const std::optional<CFrame> target = TargetFrameOf(store, settings->Target);
		if (chain.size() < 2 || !target) return false;

		std::vector<CFrame> worlds;
		std::vector<Vector3> joints;
		for (const ecs::Entity bone : chain) {
			worlds.push_back(ResolveBone(store, bone));
			joints.push_back(worlds.back().Position);
		}
		std::optional<CFrame> pole = TargetFrameOf(store, settings->Pole);
		// A non-finite target would solve every bone to NaN, and a bone
		// nothing animates would keep that pose. A non-finite pole is ignored.
		if (!Finite(target->Position) ||
			!std::ranges::all_of(joints, [](const Vector3 &joint) { return Finite(joint); }))
			return false;
		if (pole && !Finite(pole->Position)) pole.reset();
		kin::ChainOptions options;
		options.Iterations = std::clamp(settings->Iterations, 1, 1000);
		options.Tolerance = settings->Tolerance;
		if (pole) options.Pole = pole->Position;

		std::vector<CFrame> solved;
		if (settings->Solver == IKSolver::Ccd) {
			const std::vector<CFrame> locals = kin::ToLocal(CFrame(), worlds);
			const kin::CcdResult result = kin::Ccd(CFrame(), locals, target->Position, options);
			solved = kin::Forward(CFrame(), result.Locals);
		} else if (settings->Solver == IKSolver::TwoBone && joints.size() == 3) {
			const kin::TwoBoneResult result = kin::TwoBone(
				joints[0],
				joints[1],
				joints[2],
				target->Position,
				pole ? std::optional(pole->Position) : std::nullopt
			);
			solved = kin::Aim(worlds, std::vector<Vector3>{joints[0], result.Mid, result.Tip});
		} else {
			const kin::FabrikResult result = kin::Fabrik(joints, target->Position, options);
			solved = kin::Aim(worlds, result.Joints);
		}

		std::vector<BoneInterpolation> record;
		for (size_t i = 0; i < chain.size(); ++i) {
			Bone *bone = store.GetMutable<Bone>(chain[i]);
			const CFrame local = bone->Rest * bone->Transform;
			// Re-resolved, because the bones above this one have just turned.
			const CFrame parent = ResolveBone(store, chain[i]) * local.Inverse();
			const CFrame wanted = bone->Rest.Inverse() * parent.Inverse() * solved[i];
			const CFrame before = bone->Transform;
			bone->Transform = Blend(before, wanted, settings->Weight);
			record.push_back({chain[i], before, bone->Transform});
		}
		const float error =
			std::sqrt((ResolveBone(store, chain.back()).Position - target->Position).MagnitudeSquared());
		std::lock_guard guard(Lock());
		Solves()[{store.Identity(), controller.Id}] = std::move(record);
		Errors()[{store.Identity(), controller.Id}] = error;
		return true;
	}

	namespace {
		// An editor's `AnimationPreview` poses rigs that do not tick: their
		// `Bone::Transform` rows stay authored and the pose the palette skins
		// is in `Poses`. A spring reads and writes a bone's pose through these,
		// so it hangs from, and swings, what is drawn, and never moves a row
		// while a preview poses it.
		const CFrame &PoseOf(const ecs::Store &store, const AnimationPreview *preview, ecs::Entity bone) {
			if (preview != nullptr) {
				const auto posed = preview->Poses.find(bone);
				if (posed != preview->Poses.end()) return posed->second;
			}
			return store.Get<Bone>(bone)->Transform;
		}

		void SetPose(ecs::Store &store, AnimationPreview *preview, ecs::Entity bone, const CFrame &pose) {
			if (preview != nullptr) {
				const auto posed = preview->Poses.find(bone);
				if (posed != preview->Poses.end()) {
					posed->second = pose;
					return;
				}
			}
			store.GetMutable<Bone>(bone)->Transform = pose;
		}

		// `ResolveBone` with each pose read through `PoseOf`, so a previewed rig
		// resolves as `ResolveBones` composes it for the palette.
		CFrame PosedWorld(const ecs::Store &store, const AnimationPreview *preview, ecs::Entity bone) {
			if (preview == nullptr || preview->Poses.empty()) return ResolveBone(store, bone);
			const Bone *row = store.Get<Bone>(bone);
			if (row == nullptr) return CFrame();
			CFrame frame = row->Rest * PoseOf(store, preview, bone);
			for (ecs::Entity walk = store.ParentOf(bone); walk != ecs::NULL_ENTITY;
				 walk = store.ParentOf(walk)) {
				if (const Bone *parent = store.Get<Bone>(walk)) {
					frame = parent->Rest * PoseOf(store, preview, walk) * frame;
					continue;
				}
				if (store.Get<Skeleton>(walk) != nullptr) {
					const Transform *placement = store.Get<Transform>(walk);
					return (placement ? placement->Frame : CFrame()) * frame;
				}
			}
			return frame;
		}

		// A spring chain's simulated joints, and the animated pose it last
		// started from and wrote, by (world, controller).
		struct SpringState {
			std::vector<Vector3> Position, Previous;
			std::vector<CFrame> Base, Written;
			// The SkinMesh part, its shape captured before any write, and
			// whether that shape has been written over and a fit box added.
			ecs::Entity Skin = ecs::NULL_ENTITY;
			RestPose Captured;
			bool SkinWritten = false, AddedFit = false;
		};

		std::map<std::pair<uint64_t, uint64_t>, SpringState> &Springs() {
			static std::map<std::pair<uint64_t, uint64_t>, SpringState> springs;
			return springs;
		}

		bool Same(const CFrame &a, const CFrame &b) {
			return a.Position == b.Position && a.QuaternionW == b.QuaternionW &&
				   a.QuaternionX == b.QuaternionX && a.QuaternionY == b.QuaternionY &&
				   a.QuaternionZ == b.QuaternionZ;
		}

		Vector3 Unit(const Vector3 &v) {
			const float l = std::sqrt(v.MagnitudeSquared());
			return l > 1e-9f ? v / l : Vector3(0, -1, 0);
		}

		// Writes the captured shape back over a skinned mesh and drops the
		// fit box the skinning added, then forgets the mesh.
		void RestoreSkin(ecs::Store &store, SpringState &state) {
			const ecs::Entity editable = state.Captured.Editable;
			if (state.SkinWritten && store.Alive(editable)) {
				const EditableMesh *mesh = store.Get<EditableMesh>(editable);
				if (mesh && mesh->Positions.size() == state.Captured.Local.size())
					(void)SetEditableVertexStream(
						store,
						editable,
						EditableVertexStream::Position,
						std::as_bytes(std::span(state.Captured.Local))
					);
				if (state.AddedFit) store.Remove<EditableMeshFit>(editable);
			}
			state.SkinWritten = state.AddedFit = false;
			state.Skin = ecs::NULL_ENTITY;
			state.Captured = RestPose{};
		}

		// A unit dual quaternion: rotation Real, translation folded into Dual.
		struct DualQuat {
			glm::quat Real{0, 0, 0, 0}, Dual{0, 0, 0, 0};
		};

		DualQuat ToDual(const CFrame &frame) {
			const glm::quat q = glm::normalize(frame.Rotation());
			const glm::quat t(0.0f, frame.Position.X, frame.Position.Y, frame.Position.Z);
			return {q, (t * q) * 0.5f};
		}

		// One palette slot: the frame the renderer would build, and it as a
		// dual quaternion, for a chain bone or another bone of the skeleton.
		struct SkinJoint {
			CFrame Frame;
			DualQuat Dual;
			bool Chain = false;
		};

		// Skins the SkinMesh's captured shape onto the current bones. Each
		// joint's skin transform is the palette entry the renderer would
		// build: the part's frame inverted, times the bone's posed world frame
		// and InverseBind, its position divided by the skeleton's PoseScale. A
		// vertex any chain bone moves is dual-quaternion skinned (Kavan et al.
		// 2007), so a folded soft part keeps its volume; one only the
		// skeleton's other bones move is linear-blend skinned exactly as the
		// renderer skins the rig (`ApplySkin` in instance.glsl), so a seam
		// shared with the rig's own mesh stays closed.
		void SkinOnChain(
			ecs::Store &store,
			const AnimationPreview *preview,
			ecs::Entity skin,
			const std::vector<ecs::Entity> &chain,
			SpringState &state
		) {
			if (state.Skin != skin) RestoreSkin(store, state);
			const bool live = skin != ecs::NULL_ENTITY && store.Alive(skin) && MeshIsEditable(store, skin);
			if (!live) {
				RestoreSkin(store, state);
				return;
			}
			const ecs::Entity known = state.Captured.Editable;
			const EditableMesh *mesh =
				known != ecs::NULL_ENTITY && store.Alive(known) ? store.Get<EditableMesh>(known) : nullptr;
			if (state.Skin != skin || mesh == nullptr ||
				mesh->Positions.size() != state.Captured.Local.size()) {
				// A new vertex count is a new shape: nothing to write back, but
				// the fit box goes so the new rest box replaces it.
				if (state.AddedFit && store.Alive(known)) store.Remove<EditableMeshFit>(known);
				state.SkinWritten = state.AddedFit = false;
				if (!CaptureRestPose(store, skin, state.Captured) ||
					state.Captured.Editable == ecs::NULL_ENTITY) {
					state.Captured = RestPose{};
					return;
				}
				state.Skin = skin;
				mesh = store.Get<EditableMesh>(state.Captured.Editable);
			}
			const ecs::Entity editable = state.Captured.Editable;
			const size_t n = state.Captured.Local.size();
			if (mesh == nullptr || mesh->Positions.size() != n) return;

			float poseScale = 1.0f;
			ecs::Entity skeleton = ecs::NULL_ENTITY;
			if (const Skeleton *own = store.Get<Skeleton>(skin)) {
				poseScale = own->PoseScale;
			} else {
				for (ecs::Entity e = store.ParentOf(chain[0]); e != ecs::NULL_ENTITY; e = store.ParentOf(e))
					if (const Skeleton *rig = store.Get<Skeleton>(e)) {
						poseScale = rig->PoseScale;
						skeleton = e;
						break;
					}
			}
			const Transform *transform = store.Get<Transform>(skin);
			const CFrame partInverse = (transform ? transform->Frame : CFrame()).Inverse();
			std::map<uint16_t, SkinJoint> palette;
			auto place = [&](ecs::Entity e, bool onChain) {
				const Bone *bone = store.Get<Bone>(e);
				CFrame frame = partInverse * (PosedWorld(store, preview, e) * bone->InverseBind);
				frame.Position = frame.Position * (1.0f / std::max(poseScale, 1e-6f));
				palette[bone->Joint] = {frame, ToDual(frame), onChain};
			};
			for (const ecs::Entity e : chain)
				place(e, true);
			// The skeleton's other bones too, so a vertex weighted to the body
			// bone the chain hangs from (its seam) follows the body.
			if (skeleton != ecs::NULL_ENTITY)
				store.EachDescendant(skeleton, [&](ecs::Entity e) {
					const Bone *bone = store.Get<Bone>(e);
					if (bone != nullptr && !palette.contains(bone->Joint)) place(e, false);
				});

			if (!state.SkinWritten && store.Get<EditableMeshFit>(editable) == nullptr) {
				// Fit by the rest box while written, so moving vertices do not
				// move the whole mesh.
				Vector3 low = n ? state.Captured.Local[0] : Vector3(), high = low;
				for (const Vector3 &p : state.Captured.Local) {
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				store.Set(editable, EditableMeshFit{low, high});
				state.AddedFit = true;
				// Adding a component can move the mesh's row.
				mesh = store.Get<EditableMesh>(editable);
			}
			const bool skinned = mesh->Joints.size() == n && mesh->Weights.size() == n;
			const DualQuat identity{glm::quat(1, 0, 0, 0), glm::quat(0, 0, 0, 0)};
			std::vector<Vector3> posed(state.Captured.Local);
			for (size_t v = 0; v < n && skinned; ++v) {
				const EditableJoints &joints = mesh->Joints[v];
				const EditableWeights &weights = mesh->Weights[v];
				const Vector3 &p = state.Captured.Local[v];
				bool onChain = false;
				for (size_t k = 0; k < 4; ++k) {
					const auto found = weights[k] > 0.0f ? palette.find(joints[k]) : palette.end();
					onChain = onChain || (found != palette.end() && found->second.Chain);
				}
				if (!onChain) {
					// The renderer's linear blend, term for term: the weighted
					// sum over positive weights divided by the weights' sum.
					const float sum = weights[0] + weights[1] + weights[2] + weights[3];
					if (!(sum > 0.0f)) continue;
					Vector3 blended;
					for (size_t k = 0; k < 4; ++k) {
						if (!(weights[k] > 0.0f)) continue;
						const auto found = palette.find(joints[k]);
						blended = blended +
								  (found == palette.end() ? p : found->second.Frame.PointToWorldSpace(p)) *
									  weights[k];
					}
					posed[v] = blended / sum;
					continue;
				}
				float total = 0.0f;
				for (const float w : weights)
					total += std::max(w, 0.0f);
				if (!(total > 0.0f)) continue;
				const float norm = total > 1.0f ? 1.0f / total : 1.0f;
				DualQuat sum;
				bool first = true;
				glm::quat pivot;
				auto add = [&](const DualQuat &dq, float w) {
					if (first) {
						pivot = dq.Real;
						first = false;
					}
					// Same hemisphere as the first, so the blend takes the short way.
					const float sign = glm::dot(pivot, dq.Real) < 0.0f ? -w : w;
					sum.Real = sum.Real + dq.Real * sign;
					sum.Dual = sum.Dual + dq.Dual * sign;
				};
				float used = 0.0f;
				for (size_t k = 0; k < 4; ++k) {
					const float w = std::max(weights[k], 0.0f) * norm;
					if (w <= 0.0f) continue;
					const auto found = palette.find(joints[k]);
					add(found == palette.end() ? identity : found->second.Dual, w);
					used += w;
				}
				if (used < 1.0f) add(identity, 1.0f - used);
				const float length = glm::length(sum.Real);
				if (!(length > 1e-9f)) continue;
				const glm::quat real = sum.Real / length, dual = sum.Dual / length;
				const glm::quat t = (dual * 2.0f) * glm::conjugate(real);
				const glm::vec3 turned = real * glm::vec3(p.X, p.Y, p.Z);
				posed[v] = Vector3(turned.x + t.x, turned.y + t.y, turned.z + t.z);
			}
			(void)SetEditableVertexStream(
				store, editable, EditableVertexStream::Position, std::as_bytes(std::span(posed))
			);
			state.SkinWritten = true;
		}
	}

	size_t StepSpringBones(ecs::Store &store, float dt) {
		std::vector<ecs::Entity> controllers;
		std::map<uint64_t, bool> present;
		store.Query<const SpringBoneChain>().Each([&](ecs::Entity e, const SpringBoneChain &row) {
			present[e.Id] = row.Enabled && row.SkinMesh != ecs::NULL_ENTITY;
			if (row.Enabled) controllers.push_back(e);
		});
		std::sort(controllers.begin(), controllers.end(), [](ecs::Entity a, ecs::Entity b) {
			return a.Id < b.Id;
		});
		{
			// A destroyed controller's state goes, and a destroyed, disabled or
			// unskinned one gives its SkinMesh back its shape.
			std::lock_guard guard(Lock());
			auto &springs = Springs();
			for (auto it = springs.lower_bound({store.Identity(), 0});
				 it != springs.end() && it->first.first == store.Identity();) {
				const auto found = present.find(it->first.second);
				if (found == present.end() || !found->second) RestoreSkin(store, it->second);
				it = found == present.end() ? springs.erase(it) : std::next(it);
			}
		}
		if (!(dt > 0.0f)) return 0;
		size_t stepped = 0;
		for (const ecs::Entity controller : controllers) {
			const SpringBoneChain row = *store.Get<SpringBoneChain>(controller);
			const std::vector<ecs::Entity> chain = BoneChainOf(store, controller);
			if (chain.size() < 2) continue;
			SpringState *state = nullptr;
			{
				std::lock_guard guard(Lock());
				state = &Springs()[{store.Identity(), controller.Id}];
			}
			const size_t n = chain.size();
			const bool fresh = state->Base.size() != n;
			if (fresh) {
				state->Base.assign(n, CFrame());
				state->Written.assign(n, CFrame());
			}
			// Fetched per chain, as the last chain's skinning changed the store.
			AnimationPreview *preview = store.ResourceMutable<AnimationPreview>();
			// The animated pose: what animation wrote this tick, or the base
			// this chain started from when nothing rewrote the bone.
			for (size_t i = 0; i < n; ++i) {
				const CFrame &pose = PoseOf(store, preview, chain[i]);
				if (fresh || !Same(pose, state->Written[i])) state->Base[i] = pose;
				SetPose(store, preview, chain[i], state->Base[i]);
			}
			std::vector<CFrame> worlds(n);
			std::vector<Vector3> animated(n);
			for (size_t i = 0; i < n; ++i) {
				worlds[i] = PosedWorld(store, preview, chain[i]);
				animated[i] = worlds[i].Position;
			}
			if (fresh || state->Position.size() != n) {
				state->Position = animated;
				state->Previous = animated;
			}

			std::vector<Vector3> &p = state->Position, &prev = state->Previous;
			p[0] = prev[0] = animated[0];
			const float keep = 1.0f - std::clamp(row.Damping, 0.0f, 1.0f);
			const float pull = std::clamp(row.Stiffness, 0.0f, 1.0f);
			const float limit = row.AngleLimit > 0.0f ? row.AngleLimit * 3.14159265f / 180.0f : 0.0f;
			for (size_t i = 1; i < n; ++i) {
				const Vector3 velocity = (p[i] - prev[i]) * keep;
				prev[i] = p[i];
				Vector3 next = p[i] + velocity + row.Gravity * (dt * dt);
				next = next + (animated[i] - next) * pull;
				// Its bone's length from the joint before it, and its turn
				// from the animated direction limited.
				const float length = std::sqrt((animated[i] - animated[i - 1]).MagnitudeSquared());
				Vector3 direction = Unit(next - p[i - 1]);
				if (limit > 0.0f) {
					const Vector3 rest = Unit(animated[i] - animated[i - 1]);
					const float angle = std::acos(std::clamp(direction.Dot(rest), -1.0f, 1.0f));
					if (angle > limit) {
						// Back along the arc toward the animated direction.
						const Vector3 axis = rest.Cross(direction);
						const float axisLength = std::sqrt(axis.MagnitudeSquared());
						if (axisLength > 1e-6f) {
							const Vector3 a = axis / axisLength;
							direction = rest * std::cos(limit) + a.Cross(rest) * std::sin(limit);
						} else {
							direction = rest;
						}
					}
				}
				p[i] = p[i - 1] + direction * length;
			}

			// The bones turned onto the simulated joints, blended by Weight.
			const std::vector<CFrame> solved = kin::Aim(worlds, p);
			for (size_t i = 0; i < n; ++i) {
				const CFrame rest = store.Get<Bone>(chain[i])->Rest;
				const CFrame pose = PoseOf(store, preview, chain[i]);
				const CFrame parent = PosedWorld(store, preview, chain[i]) * (rest * pose).Inverse();
				const CFrame wanted = rest.Inverse() * parent.Inverse() * solved[i];
				state->Written[i] = Blend(pose, wanted, row.Weight);
				SetPose(store, preview, chain[i], state->Written[i]);
			}
			if (row.SkinMesh != ecs::NULL_ENTITY) SkinOnChain(store, preview, row.SkinMesh, chain, *state);
			++stepped;
		}
		return stepped;
	}

	size_t SolveBoneControllers(ecs::Store &store) {
		std::vector<ecs::Entity> controllers;
		store.Query<const IKBoneController>().Each([&](ecs::Entity e, const IKBoneController &settings) {
			if (settings.AutoTick && settings.Enabled) controllers.push_back(e);
		});
		std::sort(controllers.begin(), controllers.end(), [](ecs::Entity a, ecs::Entity b) {
			return a.Id < b.Id;
		});
		size_t solved = 0;
		for (const ecs::Entity controller : controllers)
			solved += SolveBoneController(store, controller) ? 1 : 0;
		return solved;
	}

	void RegisterBoneControllerSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("scene.ik", ecs::Phase::PreRender)) return;
		scheduler.Add(
			"scene.ik",
			ecs::Phase::PreRender,
			[](ecs::Store &store) {
				(void)SolveBoneControllers(store);
				(void)StepSpringBones(store, store.Time().Delta);
			},
			ecs::SystemOrder{{}, {}, {"resolve-bones"}, {"evaluate-animations"}}
		);
	}

	std::vector<BoneInterpolation> BoneInterpolations(const ecs::Store &store, ecs::Entity controller) {
		std::lock_guard guard(Lock());
		const auto found = Solves().find({store.Identity(), controller.Id});
		return found == Solves().end() ? std::vector<BoneInterpolation>{} : found->second;
	}

	void RegisterBoneControllerComponents() {
		ecs::Components::Register<IKBoneController>("scene.IKBoneController");
		ecs::Components::Register<IKHierarchyChain>("scene.IKHierarchyChain");
		ecs::Components::Register<IKCustomChain>("scene.IKCustomChain");
		ecs::Components::Register<SpringBoneChain>("scene.SpringBoneChain");
	}

	void RegisterBoneControllerClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(
			IKSolverEnum().Text(), std::array<std::string_view, 3>{"TwoBone", "Fabrik", "Ccd"}
		);

		auto settings = [](ecs::ClassId owner) {
			ecs::Classes::Property<&IKBoneController::Target>(owner, "Target");
			ecs::Classes::Property<&IKBoneController::Pole>(owner, "Pole");
			ecs::Classes::ClampedProperty<&IKBoneController::Weight, 0.0f, 1.0f>(owner, "Weight");
			ecs::Classes::ClampedProperty<&IKBoneController::Tolerance, 0.0f, 1000.0f>(owner, "Tolerance");
			ecs::Classes::Property<&IKBoneController::Iterations>(owner, "Iterations");
			ecs::Classes::Computed(
				owner,
				deform_detail::EnumField<IKBoneController, &IKBoneController::Solver, IKSolverEnum>("Solver")
			);
			ecs::Classes::Property<&IKBoneController::AutoTick>(owner, "AutoTick");
			ecs::Classes::Property<&IKBoneController::Enabled>(owner, "Enabled");
		};

		const ecs::ClassId hierarchy = ecs::Classes::Register(
			"IKHierarchyBoneController",
			instance,
			std::array{ecs::Components::Of<IKBoneController>(), ecs::Components::Of<IKHierarchyChain>()}
		);
		settings(hierarchy);
		ecs::Classes::Property<&IKHierarchyChain::RootBone>(hierarchy, "RootBone");
		ecs::Classes::Property<&IKHierarchyChain::ChainLength>(hierarchy, "ChainLength");
		TagDeclaredProperties(hierarchy, core::Name("Animation"));

		constexpr ecs::PropertyDoc IK_PROPERTY_DOCS[] = {
			{"Target", "What the chain's tip reaches for: a part, attachment, bone or tracked mesh point."},
			{"Pole", "What the chain's middle bends toward."},
			{"Weight", "Blend from the animated pose, 0, to the full solve, 1."},
			{"Tolerance", "Distance from the tip to Target, in metres, at which Fabrik and Ccd stop early."},
			{"Iterations", "Most solver passes per solve for Fabrik and Ccd."},
			{"Solver", "TwoBone for a chain of exactly three joints, or Fabrik or Ccd for any length."},
			{"AutoTick", "Solve every presented frame; off solves only when a script calls Solve."},
			{"Enabled", "Whether the controller solves at all, by AutoTick or by Solve."},
		};
		constexpr ecs::PropertyDoc HIERARCHY_PROPERTY_DOCS[] = {
			{"RootBone",
			 "The first Bone of the chain; each next bone is the previous one's first Bone child."},
			{"ChainLength", "Bones in the chain; 0 runs until a bone has no Bone child."},
		};
		ecs::Classes::Document(hierarchy, IK_PROPERTY_DOCS);
		ecs::Classes::Document(hierarchy, HIERARCHY_PROPERTY_DOCS);

		const ecs::ClassId custom = ecs::Classes::Register(
			"IKCustomBoneController",
			instance,
			std::array{ecs::Components::Of<IKBoneController>(), ecs::Components::Of<IKCustomChain>()}
		);
		settings(custom);
		TagDeclaredProperties(custom, core::Name("Animation"));
		ecs::Classes::Document(custom, IK_PROPERTY_DOCS);

		const ecs::ClassId spring = ecs::Classes::Register(
			"SpringBoneController",
			instance,
			std::array{
				ecs::Components::Of<SpringBoneChain>(),
				ecs::Components::Of<IKHierarchyChain>(),
				ecs::Components::Of<DeformColliderGroup>(),
				ecs::Components::Of<DeformInertia>()
			}
		);
		ecs::Classes::Property<&IKHierarchyChain::RootBone>(spring, "RootBone");
		ecs::Classes::Property<&IKHierarchyChain::ChainLength>(spring, "ChainLength");
		ecs::Classes::Property<&SpringBoneChain::Gravity>(spring, "Gravity");
		ecs::Classes::ClampedProperty<&SpringBoneChain::Stiffness, 0.0f, 1.0f>(spring, "Stiffness");
		ecs::Classes::ClampedProperty<&SpringBoneChain::Damping, 0.0f, 1.0f>(spring, "Damping");
		ecs::Classes::ClampedProperty<&SpringBoneChain::AngleLimit, 0.0f, 180.0f>(spring, "AngleLimit");
		ecs::Classes::ClampedProperty<&SpringBoneChain::Weight, 0.0f, 1.0f>(spring, "Weight");
		ecs::Classes::Property<&SpringBoneChain::Enabled>(spring, "Enabled");
		ecs::Classes::Property<&SpringBoneChain::SkinMesh>(spring, "SkinMesh");
		RegisterColliderGroupProperty(spring);
		RegisterInertiaProperties(spring);
		TagDeclaredProperties(spring, core::Name("Animation"));

		constexpr ecs::PropertyDoc SPRING_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration the joints sag under, in metres per second squared, in world space."},
			{"Stiffness", "How hard each joint is pulled to its animated place, 0 to 1."},
			{"Damping", "Share of a joint's velocity lost each tick, 0 to 1."},
			{"AngleLimit", "Degrees a bone may turn from its animated direction; 0 is no limit."},
			{"Weight", "Blend from the animated pose, 0, to the full swing, 1."},
			{"Enabled", "Whether the chain swings."},
			{"SkinMesh",
			 "A MeshPart drawing an EditableMesh skinned to these bones, rewritten each step so it follows "
			 "the swing."},
		};
		ecs::Classes::Document(spring, HIERARCHY_PROPERTY_DOCS);
		ecs::Classes::Document(spring, SPRING_PROPERTY_DOCS);
	}

	std::optional<float> BoneControllerError(const ecs::Store &store, ecs::Entity controller) {
		std::lock_guard guard(Lock());
		const auto found = Errors().find({store.Identity(), controller.Id});
		if (found == Errors().end()) return std::nullopt;
		return found->second;
	}
}
