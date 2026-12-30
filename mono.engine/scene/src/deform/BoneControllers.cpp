// See `engine/scene/deform/BoneControllers.hpp`.
//
// A bone's world frame is parent * Rest * Transform (`ResolveBone`), so a
// wanted world frame W gives Transform = Rest^-1 * parent^-1 * W, with parent
// recovered as world * (Rest * Transform)^-1.

#include "../PropertyTags.hpp"
#include "../characters/BakedBytes.hpp"
#include "ChainFrames.hpp"
#include "EnumField.hpp"
#include "SpringBones.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Kinematics.hpp>
#include <engine/core/math/Segments.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/FootLock.hpp>
#include <engine/scene/deform/InertiaShaping.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>

namespace engine::scene {

	namespace {
		namespace kin = core::math::kinematics;
		using core::CFrame;
		using core::Vector3;

		// Each controller's last solve, as a world resource that is never saved.
		struct BoneSolves {
			struct Solve {
				// How far the chain's tip ended from its target.
				float Error = 0.0f;
				std::vector<BoneInterpolation> Bones;
			};
			std::map<uint64_t, Solve> Controllers;
		};

		// The world's `T`, set empty the first time it is asked for.
		template <class T> T &StateOf(ecs::Store &store) {
			if (!store.HasResource<T>()) store.SetResource(T{});
			return *store.ResourceMutable<T>();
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

	namespace {
		// Whether a controller's bones are of a rig that is shown. One kept in
		// storage is not, wherever its controller sits, and is left as it is.
		bool DrawnChain(const ecs::Store &store, ecs::Entity controller) {
			ecs::Entity bone = ecs::NULL_ENTITY;
			if (const IKHierarchyChain *hierarchy = store.Get<IKHierarchyChain>(controller))
				bone = hierarchy->RootBone;
			else if (const IKCustomChain *custom = store.Get<IKCustomChain>(controller);
					 custom && custom->Count)
				bone = custom->Bones[0];
			return bone != ecs::NULL_ENTITY && store.Alive(bone) && IsPresented(store, bone);
		}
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
		ChainFrames frames(store, chain, nullptr);
		for (size_t i = 0; i < chain.size(); ++i) {
			worlds.push_back(frames.World(i));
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
			// Asked again, because the bones above this one have just turned.
			const CFrame parent = frames.Parent(i);
			const CFrame wanted = frames.Rest(i).Inverse() * parent.Inverse() * solved[i];
			const CFrame before = frames.Pose(i);
			const CFrame after = Blend(before, wanted, settings->Weight);
			frames.SetPose(i, after);
			store.GetMutable<Bone>(chain[i])->Transform = after;
			record.push_back({chain[i], before, after});
		}
		const float error =
			std::sqrt((frames.World(chain.size() - 1).Position - target->Position).MagnitudeSquared());
		auto &solves = StateOf<BoneSolves>(store).Controllers;
		// A new controller sweeps out the destroyed ones, so a world that keeps
		// making and destroying them holds no more than live at once.
		if (!solves.contains(controller.Id))
			std::erase_if(solves, [&](const auto &entry) { return !store.Alive(ecs::Entity{entry.first}); });
		solves[controller.Id] = {error, std::move(record)};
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

		// A spring chain's simulated joints, its clock, and the animated pose it
		// last started from and wrote.
		struct SpringState {
			std::vector<Vector3> Position, Previous;
			// The joints one substep before Position, and where the animation
			// put them at each of those two substeps. What is drawn is the
			// animated pose now plus the joints' offset from theirs, taken
			// between the two substeps.
			std::vector<Vector3> Before, BeforeTarget, LastTarget;
			// The root bone's frame at those two substeps.
			CFrame BeforeFrame, LastFrame;
			// Each joint's animated place, the root bone's frame and each
			// DeformCollider's frame (by entity) at the last substep, which the
			// next step's substeps move from.
			std::vector<Vector3> LastAnimated;
			CFrame LastReference;
			std::map<uint64_t, CFrame> LastColliders;
			// Seconds the clock has run past its last substep, which is when
			// the three above are from.
			float Clock = 0.0f;
			std::vector<CFrame> Base, Written;
			// The SkinMesh part, its shape captured before any write, and
			// whether that shape has been written over and a fit box added.
			ecs::Entity Skin = ecs::NULL_ENTITY;
			RestPose Captured;
			bool SkinWritten = false, AddedFit = false;
			// The world's presented clock when `scene.ik` last ran, the same in
			// every chain it has met.
			std::optional<double> PresentedAt;
		};

		// Each spring controller's state, as a world resource that is never saved.
		struct SpringBones {
			std::map<uint64_t, SpringState> Controllers;
		};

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

		// The spring clock: 60 steps a second, each `Substeps` substeps.
		constexpr float SPRING_RATE = 60.0f;
		// Steps one frame may run before the rest of a long frame is dropped,
		// so a hitch does not stall the next frame on a backlog.
		constexpr int SPRING_MOST_STEPS = 8;
		// Rounds of pushing a joint out of what it touches and putting its bone's
		// length back.
		constexpr int SPRING_MOST_PUSHES = 8;

		// A share `S` of a 60th of a second, over a substep of `h` seconds.
		float ShareOver(float share, float h) {
			return 1.0f - std::pow(1.0f - std::clamp(share, 0.0f, 1.0f), SPRING_RATE * h);
		}

		// A DeformCollider a chain meets, where it was at the last step and is now.
		struct ChainCollider {
			DeformCollider Row;
			CFrame From, To;
		};

		// Pushes a joint's sphere of `radius` out of a collider at `frame`.
		void PushJoint(Vector3 &joint, const DeformCollider &row, const CFrame &frame, float radius) {
			Vector3 normal;
			const float depth = DeformColliderDepth(row, frame, joint, normal);
			if (depth + radius > 0.0f) joint = joint + normal * (depth + radius);
		}

		// Turns the bone from `anchor` to `joint` about its anchor until its
		// capsule of `radius` clears a sphere's centre or a capsule's core.
		// Where the bone touches only at its anchor, the joint before holds it.
		void PushBone(
			const Vector3 &anchor,
			Vector3 &joint,
			const DeformCollider &row,
			const CFrame &frame,
			float radius
		) {
			if (row.Shape != DeformColliderShape::Sphere && row.Shape != DeformColliderShape::Capsule) return;
			const float half = row.Shape == DeformColliderShape::Capsule ? row.Length * 0.5f : 0.0f;
			const Vector3 top = frame.PointToWorldSpace(Vector3(0, half, 0));
			const Vector3 bottom = frame.PointToWorldSpace(Vector3(0, -half, 0));
			const auto [along, onCore] = core::math::segments::ClosestBetween({anchor, joint}, {bottom, top});
			if (along < 0.05f) return;
			const Vector3 offset = anchor.Lerp(joint, along) - bottom.Lerp(top, onCore);
			const float distance = offset.Magnitude();
			const float reach = row.Radius + radius;
			if (distance >= reach || distance < 1e-6f) return;
			// The joint moves by the gap over the lever, so the closest point
			// moves by the gap.
			joint = joint + offset * ((reach - distance) / (distance * along));
		}
	}

	size_t StepSpringBones(ecs::Store &store, float dt) {
		ENGINE_PROFILE_CAT("step spring bones", core::ProfileCategory::Bones);
		std::vector<ecs::Entity> controllers;
		store.Query<const SpringBoneChain>().Each([&](ecs::Entity e, const SpringBoneChain &row) {
			if (row.Enabled && DrawnChain(store, e)) controllers.push_back(e);
		});
		std::sort(controllers.begin(), controllers.end(), [](ecs::Entity a, ecs::Entity b) {
			return a.Id < b.Id;
		});
		// A destroyed controller's state goes, and a destroyed, disabled or
		// unskinned one gives its SkinMesh back its shape.
		if (SpringBones *springs = store.ResourceMutable<SpringBones>())
			std::erase_if(springs->Controllers, [&](auto &entry) {
				const ecs::Entity controller{entry.first};
				const SpringBoneChain *row =
					store.Alive(controller) ? store.Get<SpringBoneChain>(controller) : nullptr;
				const bool gone = row == nullptr;
				if (gone || !row->Enabled || row->SkinMesh == ecs::NULL_ENTITY)
					RestoreSkin(store, entry.second);
				return gone;
			});
		if (controllers.empty()) return 0;
		if (!(dt > 0.0f)) dt = 0.0f;
		auto &springs = StateOf<SpringBones>(store).Controllers;
		size_t stepped = 0;
		for (const ecs::Entity controller : controllers) {
			const SpringBoneChain row = *store.Get<SpringBoneChain>(controller);
			const std::vector<ecs::Entity> chain = BoneChainOf(store, controller);
			if (chain.size() < 2) continue;
			SpringState *state = &springs[controller.Id];
			const size_t n = chain.size();
			const bool fresh = state->Base.size() != n;
			if (fresh) {
				state->Base.assign(n, CFrame());
				state->Written.assign(n, CFrame());
			}
			// Fetched per chain, as the last chain's skinning changed the store.
			AnimationPreview *preview = store.ResourceMutable<AnimationPreview>();
			ChainFrames frames(store, chain, preview);
			// The animated pose: what animation wrote this tick, or the base
			// this chain started from when nothing rewrote the bone.
			for (size_t i = 0; i < n; ++i) {
				const CFrame pose = frames.Pose(i);
				if (fresh || !Same(pose, state->Written[i])) state->Base[i] = pose;
				if (Same(pose, state->Base[i])) continue;
				frames.SetPose(i, state->Base[i]);
				SetPose(store, preview, chain[i], state->Base[i]);
			}
			std::vector<CFrame> worlds(n);
			std::vector<Vector3> animated(n);
			for (size_t i = 0; i < n; ++i) {
				worlds[i] = frames.World(i);
				animated[i] = worlds[i].Position;
			}

			const CFrame reference = worlds[0];
			if (fresh || state->Position.size() != n) {
				state->Position = state->Previous = state->Before = state->LastAnimated = animated;
				state->BeforeTarget = state->LastTarget = animated;
				state->LastReference = state->BeforeFrame = state->LastFrame = reference;
				state->LastColliders.clear();
				state->Clock = 0.0f;
			}
			std::vector<Vector3> &p = state->Position, &prev = state->Previous;

			// The substeps due, and how far each ends through `span`, the time
			// since the last one that ran. A frame shorter than a substep often
			// runs none, and then only draws.
			const int substeps = std::clamp(row.Substeps, 1, 16);
			const float h = 1.0f / (SPRING_RATE * float(substeps));
			const int most = SPRING_MOST_STEPS * substeps;
			const float span = state->Clock + dt;
			// Held to a number an int can hold before it is made one.
			int count = int(std::floor(std::min(span / h, float(most) + 1.0f) + 1e-3f));
			const bool dropped = count > most;
			count = std::min(count, most);
			const auto ending = [&](int j) {
				return dropped ? float(j) / float(count) : std::clamp(float(j) * h / span, 0.0f, 1.0f);
			};
			state->Clock = dropped ? 0.0f : std::max(0.0f, span - float(count) * h);

			if (count > 0) {
				const DeformColliderGroup *group = store.Get<DeformColliderGroup>(controller);
				std::vector<ChainCollider> colliders;
				std::vector<uint64_t> met;
				for (const DeformColliderPlacement &placed :
					 DeformCollidersOf(store, controller, group ? group->Group : core::Name())) {
					const auto was = state->LastColliders.find(placed.Entity.Id);
					colliders.push_back(
						{placed.Row,
						 was == state->LastColliders.end() ? placed.Frame : was->second,
						 placed.Frame}
					);
					met.push_back(placed.Entity.Id);
				}

				const DeformInertia *inertiaRow = store.Get<DeformInertia>(controller);
				const DeformInertia inertia = inertiaRow ? *inertiaRow : DeformInertia{};
				InertiaMotion motion = ShapeInertia(inertia, state->LastReference, reference, span);
				if (motion.Teleported && inertia.TeleportMode != DeformTeleportMode::None) {
					// Carried through the jump with its shape, or put back on its
					// animated pose; either way nothing is swept across it.
					for (size_t i = 0; i < n; ++i) {
						if (inertia.TeleportMode == DeformTeleportMode::Keep) {
							p[i] = motion.Delta.PointToWorldSpace(p[i]);
							prev[i] = motion.Delta.PointToWorldSpace(prev[i]);
							for (std::vector<Vector3> *kept :
								 {&state->Before,
								  &state->BeforeTarget,
								  &state->LastTarget,
								  &state->LastAnimated})
								(*kept)[i] = motion.Delta.PointToWorldSpace((*kept)[i]);
						} else {
							p[i] = prev[i] = state->Before[i] = state->LastAnimated[i] = animated[i];
							state->BeforeTarget[i] = state->LastTarget[i] = animated[i];
						}
					}
					for (ChainCollider &collider : colliders)
						collider.From = collider.To;
					if (inertia.TeleportMode == DeformTeleportMode::Keep) {
						state->BeforeFrame = motion.Delta * state->BeforeFrame;
						state->LastFrame = motion.Delta * state->LastFrame;
					} else {
						state->BeforeFrame = state->LastFrame = reference;
					}
					state->LastReference = reference;
					motion = ShapeInertia(inertia, reference, reference, span);
				}

				const float keep = 1.0f - ShareOver(row.Damping, h);
				const float pull = ShareOver(row.Stiffness, h);
				const Vector3 falling =
					TurnedGravity(store, WorldGravityOf(store), controller, p[0], row.Gravity);
				const float limit = row.AngleLimit > 0.0f ? row.AngleLimit * 3.14159265f / 180.0f : 0.0f;
				const float radius = std::max(0.0f, row.Radius);
				const float local = 1.0f - std::clamp(inertia.LocalInertia, 0.0f, 1.0f);
				std::vector<Vector3> target(n), targetFrom(n);
				for (int j = 1; j <= count; ++j) {
					const float from = ending(j - 1), to = ending(j);
					state->Before = p;
					const CFrame frameFrom = state->LastReference.Lerp(reference, from);
					const CFrame frameTo = state->LastReference.Lerp(reference, to);
					state->BeforeTarget = state->LastTarget;
					state->BeforeFrame = state->LastFrame;
					state->LastFrame = frameTo;
					// Part way between two poses, each bone at its length: a straight
					// line between two places of a joint cuts across the turn its bone
					// makes, and would shorten it.
					const auto between = [&](float at, std::vector<Vector3> &pose) {
						for (size_t i = 0; i < n; ++i) {
							pose[i] = state->LastAnimated[i].Lerp(animated[i], at);
							if (i == 0) continue;
							const Vector3 link = pose[i] - pose[i - 1];
							const float length = std::lerp(
								(state->LastAnimated[i] - state->LastAnimated[i - 1]).Magnitude(),
								(animated[i] - animated[i - 1]).Magnitude(),
								at
							);
							if (link.Magnitude() > 1e-6f) pose[i] = pose[i - 1] + Unit(link) * length;
						}
					};
					if (local > 0.0f) between(from, targetFrom);
					between(to, target);
					state->LastTarget = target;
					// The root's motion carried, and each joint's animated motion
					// relative to the root by its LocalInertia share.
					for (size_t i = 1; i < n; ++i) {
						p[i] = CarryPoint(motion, p[i], from, to);
						prev[i] = CarryPoint(motion, prev[i], from, to);
						if (local > 0.0f) {
							const Vector3 was = targetFrom[i];
							const Vector3 moved =
								(target[i] - frameTo.PointToWorldSpace(frameFrom.PointToObjectSpace(was))) *
								local;
							p[i] = p[i] + moved;
							prev[i] = prev[i] + moved;
						}
					}
					std::vector<CFrame> shapes(colliders.size());
					for (size_t c = 0; c < colliders.size(); ++c)
						shapes[c] = colliders[c].From.Lerp(colliders[c].To, to);

					p[0] = prev[0] = target[0];
					for (size_t i = 1; i < n; ++i) {
						const Vector3 velocity = (p[i] - prev[i]) * keep;
						prev[i] = p[i];
						Vector3 next =
							p[i] + velocity + (falling + CentrifugalAt(motion, p[i], to)) * (h * h);
						next = next + (target[i] - next) * pull;
						// Its bone's length from the joint before it, and its turn
						// from the animated direction limited.
						const float length = std::sqrt((target[i] - target[i - 1]).MagnitudeSquared());
						Vector3 direction = Unit(next - p[i - 1]);
						if (limit > 0.0f) {
							const Vector3 rest = Unit(target[i] - target[i - 1]);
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
						if (!colliders.empty()) {
							// Out of each shape as a sphere and as a bone, at its
							// length again, until both hold, and a last push so no
							// joint ends inside. A joint clear of everything takes
							// one round.
							for (int pass = 0; pass < SPRING_MOST_PUSHES; ++pass) {
								const Vector3 clear = p[i];
								for (size_t c = 0; c < colliders.size(); ++c) {
									PushJoint(p[i], colliders[c].Row, shapes[c], radius);
									PushBone(p[i - 1], p[i], colliders[c].Row, shapes[c], radius);
								}
								p[i] = p[i - 1] + Unit(p[i] - p[i - 1]) * length;
								if ((p[i] - clear).MagnitudeSquared() < 1e-10f) break;
							}
							for (size_t c = 0; c < colliders.size(); ++c)
								PushJoint(p[i], colliders[c].Row, shapes[c], radius);
						}
						LimitParticleSpeed(p[i], prev[i], inertia.ParticleSpeedLimit, h);
					}
				}
				// What is left past the last substep is the next step's to sweep.
				state->LastAnimated = state->LastTarget;
				state->LastReference = state->LastFrame;
				state->LastColliders.clear();
				for (size_t c = 0; c < colliders.size(); ++c)
					state->LastColliders[met[c]] = colliders[c].From.Lerp(colliders[c].To, ending(count));
			}

			// Drawn on the animated pose now, each joint off its animated place
			// by its offset between the clock's last two substeps. An offset turns
			// with the root from when it was taken until now, so a joint resting
			// on the body is not drawn inside it as the body turns.
			const float alpha = std::clamp(state->Clock / h, 0.0f, 1.0f);
			const auto sinceThen = [&](const CFrame &frame, const Vector3 &offset) {
				return reference.VectorToWorldSpace(frame.VectorToObjectSpace(offset));
			};
			std::vector<Vector3> drawn(n);
			for (size_t i = 0; i < n; ++i) {
				const Vector3 before =
					sinceThen(state->BeforeFrame, state->Before[i] - state->BeforeTarget[i]);
				const Vector3 after = sinceThen(state->LastFrame, p[i] - state->LastTarget[i]);
				drawn[i] = animated[i] + before.Lerp(after, alpha);
				if (i == 0) continue;
				// A bone that whips round between two substeps would be drawn
				// across the arc, and short. It keeps the length the solve gave it.
				const float length = std::lerp(
					(state->Before[i] - state->Before[i - 1]).Magnitude(),
					(p[i] - p[i - 1]).Magnitude(),
					alpha
				);
				const Vector3 link = drawn[i] - drawn[i - 1];
				if (link.Magnitude() > 1e-6f) drawn[i] = drawn[i - 1] + Unit(link) * length;
			}

			// The bones turned onto the drawn joints, blended by Weight.
			const std::vector<CFrame> solved = kin::Aim(worlds, drawn);
			for (size_t i = 0; i < n; ++i) {
				const CFrame wanted = frames.Rest(i).Inverse() * frames.Parent(i).Inverse() * solved[i];
				state->Written[i] = Blend(state->Base[i], wanted, row.Weight);
				frames.SetPose(i, state->Written[i]);
				if (!Same(state->Written[i], state->Base[i]))
					SetPose(store, preview, chain[i], state->Written[i]);
			}
			if (row.SkinMesh != ecs::NULL_ENTITY) SkinOnChain(store, preview, row.SkinMesh, chain, *state);
			++stepped;
		}
		ENGINE_DELTA("scene.bones.springs.step");
		return stepped;
	}

	void MoveSpringBones(ecs::Store &store, const Vector3 &delta) {
		SpringBones *springs = store.ResourceMutable<SpringBones>();
		if (springs == nullptr) return;
		for (auto &[controller, state] : springs->Controllers) {
			if (HasOwnSpace(store, ecs::Entity{controller})) continue;
			for (std::vector<Vector3> *joints :
				 {&state.Position,
				  &state.Previous,
				  &state.Before,
				  &state.BeforeTarget,
				  &state.LastTarget,
				  &state.LastAnimated})
				for (Vector3 &joint : *joints)
					joint = joint + delta;
			state.LastReference.Position = state.LastReference.Position + delta;
			for (auto &[collider, frame] : state.LastColliders)
				frame.Position = frame.Position + delta;
		}
	}

	size_t SolveBoneControllers(ecs::Store &store) {
		ENGINE_PROFILE_CAT("solve IK", core::ProfileCategory::Bones);
		std::vector<ecs::Entity> controllers;
		store.Query<const IKBoneController>().Each([&](ecs::Entity e, const IKBoneController &settings) {
			if (settings.AutoTick && settings.Enabled && DrawnChain(store, e)) controllers.push_back(e);
		});
		size_t solved = 0;
		for (const ecs::Entity controller : controllers)
			solved += SolveBoneController(store, controller) ? 1 : 0;
		core::FrameGraph::Count(
			"IK chains solved", core::ProfileCategory::Bones, static_cast<double>(solved)
		);
		if (!controllers.empty()) ENGINE_DELTA("scene.bones.reach.solve");
		return solved;
	}

	namespace {
		// A rig a character wears is placed by `character.pose`, after this
		// system. What is solved in the world needs its place now, or feet and
		// springs answer to where the body was a frame ago.
		void PlaceWornRigs(ecs::Store &store) {
			store.Query<const CharacterLimb, const Skeleton, Transform>().Without<Unpresented>().Each(
				[&](ecs::Entity, const CharacterLimb &limb, const Skeleton &, Transform &placement) {
					if (const Transform *root = std::as_const(store).Get<Transform>(limb.Root))
						placement.Frame = root->Frame * CharacterLimbFrame(store, limb);
				}
			);
		}
	}

	namespace {
		// Steps the springs by how far the presented clock, ticks and the part
		// of one under way, has moved since the last frame. Where it stands
		// still, as in a world open for editing, by the frame's own length, so
		// chains hang there too.
		void SwingSprings(ecs::Store &store) {
			const ecs::WorldTime time = store.Time();
			const double now = time.Elapsed + double(time.Alpha) * double(time.Delta);
			std::optional<double> last;
			if (const SpringBones *springs = store.Resource<SpringBones>();
				springs && !springs->Controllers.empty())
				last = springs->Controllers.begin()->second.PresentedAt;
			const double moved = last ? now - *last : double(time.Delta);
			(void)StepSpringBones(store, moved > 1e-7 ? float(moved) : time.FrameDelta);
			if (SpringBones *springs = store.ResourceMutable<SpringBones>())
				for (auto &[controller, state] : springs->Controllers)
					state.PresentedAt = now;
		}
	}

	void RegisterBoneControllerSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("scene.ik", ecs::Phase::PreRender)) return;
		scheduler.Add(
			"scene.ik",
			ecs::Phase::PreRender,
			[](ecs::Store &store) {
				PlaceWornRigs(store);
				// Feet first: a script's own controllers see the legs as drawn,
				// and springs hang from where everything ended.
				(void)SolveFootLocks(store);
				(void)SolveBoneControllers(store);
				SwingSprings(store);
			},
			ecs::SystemOrder{{}, {}, {"resolve-bones"}, {"evaluate-animations"}}
		);
		scheduler.SetCategory("scene.ik", core::ProfileCategory::Bones);
	}

	std::vector<BoneInterpolation> BoneInterpolations(const ecs::Store &store, ecs::Entity controller) {
		const BoneSolves *solves = store.Resource<BoneSolves>();
		if (solves == nullptr) return {};
		const auto found = solves->Controllers.find(controller.Id);
		return found == solves->Controllers.end() ? std::vector<BoneInterpolation>{} : found->second.Bones;
	}

	void RegisterBoneControllerComponents() {
		ecs::Components::Register<IKBoneController>("scene.IKBoneController");
		ecs::Components::Register<IKHierarchyChain>("scene.IKHierarchyChain");
		ecs::Components::Register<IKCustomChain>("scene.IKCustomChain");
		ecs::Components::Register<SpringBoneChain>("scene.SpringBoneChain");
		detail::RegisterUnsavedRow<BoneSolves>("scene.BoneSolves");
		detail::RegisterUnsavedRow<SpringBones>("scene.SpringBones");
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
		ecs::Classes::ClampedProperty<&SpringBoneChain::Radius, 0.0f, 100000.0f>(spring, "Radius");
		ecs::Classes::Property<&SpringBoneChain::Substeps>(spring, "Substeps");
		RegisterColliderGroupProperty(spring);
		RegisterInertiaProperties(spring);
		TagDeclaredProperties(spring, core::Name("Animation"));

		constexpr ecs::PropertyDoc SPRING_PROPERTY_DOCS[] = {
			{"Gravity",
			 "Acceleration the joints sag under, in metres per second squared, in world space. Where up is "
			 "not +Y, on a planet or under a GravityController, it is turned with it."},
			{"Stiffness", "How hard each joint is pulled to its animated place, 0 to 1."},
			{"Damping", "Share of a joint's velocity lost each tick, 0 to 1."},
			{"AngleLimit", "Degrees a bone may turn from its animated direction; 0 is no limit."},
			{"Weight", "Blend from the animated pose, 0, to the full swing, 1."},
			{"Enabled", "Whether the chain swings."},
			{"SkinMesh",
			 "A MeshPart drawing an EditableMesh skinned to these bones, rewritten each step so it follows "
			 "the swing."},
			{"Radius", "Radius of each joint's sphere and each bone's capsule against colliders, in metres."},
			{"Substeps", "Substeps of each of the chain's 60 steps a second, 1 to 16."},
		};
		ecs::Classes::Document(spring, HIERARCHY_PROPERTY_DOCS);
		ecs::Classes::Document(spring, SPRING_PROPERTY_DOCS);
	}

	std::optional<float> BoneControllerError(const ecs::Store &store, ecs::Entity controller) {
		const BoneSolves *solves = store.Resource<BoneSolves>();
		if (solves == nullptr) return std::nullopt;
		const auto found = solves->Controllers.find(controller.Id);
		if (found == solves->Controllers.end()) return std::nullopt;
		return found->second.Error;
	}
}
