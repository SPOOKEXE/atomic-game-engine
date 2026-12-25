// The world queries a script asks `workspace`, and the filter they share.

#include "WaterMethods.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/WorldQueries.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace engine::script {
	namespace {
		using core::Vector3;
		using ecs::Entity;
		using physics::ColliderHit;
		using physics::QueryPurpose;
		using physics::QueryTriggers;

		constexpr std::array<std::string_view, 3> TRIGGER_NAMES{"Include", "Exclude", "Only"};
		constexpr std::array<std::string_view, 4> PURPOSE_NAMES{"Any", "Movement", "Camera", "Aim"};

		ScriptValue TextValue(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}

		// Finds a word among a member's choices. Empty on success.
		template <class Enum, size_t Count>
		std::string Choose(
			std::string_view field,
			const std::array<std::string_view, Count> &names,
			const ScriptValue &value,
			Enum &out
		) {
			std::string choices;
			for (size_t at = 0; at < Count; at++) {
				if (value.Tag == ValueTag::String && value.Text == names[at]) {
					out = static_cast<Enum>(at);
					return {};
				}
				choices += (at == 0 ? "'" : ", '") + std::string(names[at]) + "'";
			}
			return std::string(field) + " must be one of " + choices;
		}

		Vector3 VectorAt(ScriptCall &call, size_t index, const char *what) {
			Vector3 value;
			if (!call.ReadProperty(index, ecs::PropertyType::Vector3, core::Name{}, &value))
				call.Raise((std::string(what) + " must be a Vector3").c_str());
			return value;
		}

		// A script's filter made ready for `physics`. Holds the lists the
		// params point into, so it outlives the query.
		struct Asked {
			physics::PhysicsQueryParams Params;
			std::vector<Entity> Listed;
			std::vector<Entity> Passed;
			RaycastParams *Source = nullptr;

			// Reads the optional filter at `index`. `passing` is a part the
			// query goes through whatever the filter says.
			Asked(ScriptCall &call, size_t index, Entity passing = ecs::NULL_ENTITY) {
				const ecs::Store &store = call.World();
				Source = call.AsQueryParams(index);
				if (passing != ecs::NULL_ENTITY) Passed.push_back(passing);
				if (Source == nullptr) {
					Params.MaximumResults = RaycastParams{}.MaxParts;
				} else {
					Params.Group = Source->Group;
					Params.MaximumResults = Source->MaxParts;
					Params.Triggers = Source->Triggers;
					Params.Purpose = Source->Purpose;
					std::vector<Entity> &into = Source->Including ? Listed : Passed;
					for (const Entity instance : Source->Filtered) {
						if (!store.Alive(instance)) continue;
						if (store.Has<scene::Collider>(instance)) into.push_back(instance);
						store.EachDescendant(instance, [&](Entity under) {
							if (store.Has<scene::Collider>(under)) into.push_back(under);
						});
						if (into.size() > 2 * physics::MAXIMUM_QUERY_SET) break;
					}
				}
				for (std::vector<Entity> *set : {&Listed, &Passed}) {
					std::sort(set->begin(), set->end(), [](Entity a, Entity b) { return a.Id < b.Id; });
					set->erase(std::unique(set->begin(), set->end()), set->end());
				}
				Params.Ignore = Passed;
				if (Source != nullptr && Source->Including) Params.Only = std::span<const Entity>{Listed};
				const physics::QueryParamsStatus status = physics::ResolveQueryParams(store, Params);
				if (status != physics::QueryParamsStatus::Ok)
					call.Raise(std::string(Describe(status)).c_str());
			}

			Asked(const Asked &) = delete;
			Asked &operator=(const Asked &) = delete;

			void Truncate(bool truncated) const {
				if (Source != nullptr) Source->Truncated = truncated;
			}
		};

		// `Material` is the `Surface` name a contact reads its friction from,
		// not the visual material. Empty for a part nobody gave one.
		std::string_view MaterialOf(const ecs::Store &store, Entity part) {
			const auto *surface = store.Get<scene::Surface>(part);
			return surface == nullptr ? std::string_view{} : surface->Material.Text();
		}

		void AnswerOne(ScriptCall &call, const Asked &asked, const std::optional<ColliderHit> &hit) {
			asked.Truncate(false);
			call.ReturnHit(ReportedHit(call.World(), hit));
		}

		void AnswerAll(
			ScriptCall &call,
			const Asked &asked,
			std::span<const ColliderHit> hits,
			const spatial::QueryResult &result
		) {
			std::vector<ScriptHit> reported;
			reported.reserve(result.Written);
			for (const ColliderHit &hit : hits.first(result.Written))
				reported.push_back(ReportedHit(call.World(), hit));
			asked.Truncate(result.Overflowed);
			call.ReturnHits(reported);
		}

		// Room for results that grows to what the world holds rather than to
		// what the cap allows, so an unset cap costs nothing.
		template <class Row, class Ask>
		spatial::QueryResult AskGrowing(const Asked &asked, std::vector<Row> &rows, Ask &&ask) {
			rows.resize(std::min<size_t>(64, asked.Params.MaximumResults));
			for (;;) {
				const spatial::QueryResult result = ask(std::span<Row>{rows});
				if (!result.Overflowed || rows.size() >= asked.Params.MaximumResults) return result;
				rows.resize(std::min<size_t>(rows.size() * 8, asked.Params.MaximumResults));
			}
		}

		// Origin and travel split into the unit ray `physics` wants. The second
		// vector's length is how far to look. One of no length finds nothing,
		// which is a miss rather than a mistake.
		physics::RaycastRequest RayOf(const Vector3 &origin, const Vector3 &travel) {
			const float distance = travel.Magnitude();
			if (!(distance > 0.0f)) return {core::Ray{origin, Vector3{}}, 0.0f};
			return {core::Ray{origin, travel / distance}, distance};
		}

		scene::Collider BlockOf(const Vector3 &size) {
			scene::Collider collider;
			collider.Extent = size * 0.5f;
			return collider;
		}

		scene::Collider BallOf(float radius) {
			scene::Collider collider;
			collider.Shape = scene::ShapeKind::Sphere;
			collider.Extent = Vector3{radius, radius, radius};
			return collider;
		}

		// `height` counts both caps, as a capsule part's size does.
		scene::Collider CapsuleOf(float radius, float height) {
			scene::Collider collider;
			collider.Shape = scene::ShapeKind::Capsule;
			collider.Extent = Vector3{radius, std::max(height * 0.5f - radius, 0.0f), radius};
			return collider;
		}

		float LengthAt(ScriptCall &call, size_t index, const char *what) {
			const double value = call.AsNumber(index);
			if (!std::isfinite(value) || value < 0.0)
				call.Raise((std::string(what) + " must be a finite number, zero or more").c_str());
			return static_cast<float>(value);
		}

		// A part's own shape and place, for a query asked with it.
		struct PartShape {
			Entity Part;
			scene::Collider Collider;
			core::CFrame Frame;
		};

		PartShape ShapeAt(ScriptCall &call, size_t index) {
			const Entity part = call.AsInstance(index);
			const ecs::Store &store = call.World();
			const auto *collider = store.Get<scene::Collider>(part);
			const auto *placed = store.Get<scene::Transform>(part);
			if (collider == nullptr || placed == nullptr) call.Raise("the shape must be a part");
			if (collider->Shape == scene::ShapeKind::Mesh)
				call.Raise(
					"a part with an exact triangle collider has no inside to ask with; give it a hull"
				);
			return {part, *collider, placed->Frame};
		}

		// `workspace:Raycast(origin, direction, params)`: the first hit or nil.
		void Raycast(ScriptCall &call) {
			const auto ray = RayOf(VectorAt(call, 0, "the origin"), VectorAt(call, 1, "the direction"));
			const Asked asked(call, 2);
			AnswerOne(call, asked, physics::Raycast(call.World(), ray.Ray, ray.MaxDistance, asked.Params));
		}

		// `workspace:RaycastAll(origin, direction, params)`: every hit, nearest first.
		void RaycastAll(ScriptCall &call) {
			const auto ray = RayOf(VectorAt(call, 0, "the origin"), VectorAt(call, 1, "the direction"));
			const Asked asked(call, 2);
			std::vector<ColliderHit> hits;
			const auto result = AskGrowing(asked, hits, [&](std::span<ColliderHit> room) {
				return physics::RaycastAll(call.World(), ray.Ray, ray.MaxDistance, asked.Params, room);
			});
			AnswerAll(call, asked, hits, result);
		}

		void Cast(
			ScriptCall &call,
			const scene::Collider &shape,
			const core::CFrame &from,
			size_t motion,
			Entity self
		) {
			const Vector3 travel = VectorAt(call, motion, "the direction");
			const Asked asked(call, motion + 1, self);
			AnswerOne(call, asked, physics::ShapeCast(call.World(), shape, from, travel, asked.Params, self));
		}

		// `workspace:Blockcast(cframe, size, direction, params)`: where a moving
		// box first lands.
		void Blockcast(ScriptCall &call) {
			Cast(call, BlockOf(VectorAt(call, 1, "the size")), call.AsCFrame(0), 2, {});
		}

		// `workspace:Spherecast(position, radius, direction, params)`.
		void Spherecast(ScriptCall &call) {
			const core::CFrame from{VectorAt(call, 0, "the position")};
			Cast(call, BallOf(LengthAt(call, 1, "the radius")), from, 2, {});
		}

		// `workspace:Capsulecast(cframe, radius, height, direction, params)`.
		void Capsulecast(ScriptCall &call) {
			const float radius = LengthAt(call, 1, "the radius");
			Cast(call, CapsuleOf(radius, LengthAt(call, 2, "the height")), call.AsCFrame(0), 3, {});
		}

		// `workspace:Shapecast(part, direction, params)`: the part's own shape
		// from where it stands. It never hits itself.
		void Shapecast(ScriptCall &call) {
			const PartShape shape = ShapeAt(call, 0);
			Cast(call, shape.Collider, shape.Frame, 1, shape.Part);
		}

		void CastThrough(ScriptCall &call, const scene::Collider &shape, const core::CFrame &from) {
			const Vector3 travel = VectorAt(call, 2, "the motion");
			const Asked asked(call, 3);
			std::vector<ColliderHit> hits;
			const auto result = AskGrowing(asked, hits, [&](std::span<ColliderHit> room) {
				return physics::ShapeCastAll(call.World(), shape, from, travel, asked.Params, room);
			});
			std::vector<Entity> found;
			for (size_t at = 0; at < result.Written; at++)
				found.push_back(hits[at].Owner);
			asked.Truncate(result.Overflowed);
			call.ReturnInstances(found);
		}

		// `workspace:BlockCast(cframe, size, motion, params)`: every part on the
		// way, nearest first.
		void BlockCast(ScriptCall &call) {
			CastThrough(call, BlockOf(VectorAt(call, 1, "the size")), call.AsCFrame(0));
		}

		// `workspace:SphereCast(position, radius, motion, params)`.
		void SphereCast(ScriptCall &call) {
			const core::CFrame from{VectorAt(call, 0, "the position")};
			CastThrough(call, BallOf(LengthAt(call, 1, "the radius")), from);
		}

		void Overlap(
			ScriptCall &call,
			const scene::Collider &shape,
			const core::CFrame &frame,
			size_t params,
			Entity self = {}
		) {
			const Asked asked(call, params, self);
			std::vector<Entity> found;
			const auto result = AskGrowing(asked, found, [&](std::span<Entity> room) {
				return physics::OverlapShape(call.World(), shape, frame, asked.Params, room, self);
			});
			asked.Truncate(result.Overflowed);
			call.ReturnInstances(std::span<const Entity>{found}.first(result.Written));
		}

		// `workspace:OverlapBox(centre, size, params)`: an upright box. `size`
		// is the whole extent, as a part's is.
		void OverlapBox(ScriptCall &call) {
			const core::CFrame frame{VectorAt(call, 0, "the centre")};
			Overlap(call, BlockOf(VectorAt(call, 1, "the size")), frame, 2);
		}

		// `workspace:GetPartBoundsInBox(cframe, size, params)`: a turned box,
		// against exact shapes rather than bounds.
		void GetPartBoundsInBox(ScriptCall &call) {
			Overlap(call, BlockOf(VectorAt(call, 1, "the size")), call.AsCFrame(0), 2);
		}

		// `workspace:OverlapSphere(centre, radius, params)`.
		void OverlapSphere(ScriptCall &call) {
			const core::CFrame frame{VectorAt(call, 0, "the centre")};
			Overlap(call, BallOf(LengthAt(call, 1, "the radius")), frame, 2);
		}

		// `workspace:OverlapCapsule(cframe, radius, height, params)`.
		void OverlapCapsule(ScriptCall &call) {
			const float radius = LengthAt(call, 1, "the radius");
			Overlap(call, CapsuleOf(radius, LengthAt(call, 2, "the height")), call.AsCFrame(0), 3);
		}

		// `workspace:GetPartsInPart(part, params)`: what a part's own shape
		// touches, besides itself.
		void GetPartsInPart(ScriptCall &call) {
			const PartShape shape = ShapeAt(call, 0);
			Overlap(call, shape.Collider, shape.Frame, 1, shape.Part);
		}

		// `workspace:GetClosestPoint(position, radius, params)`: the nearest
		// surface within `radius`, with `Distance` negative inside it, or nil.
		void GetClosestPoint(ScriptCall &call) {
			const Vector3 point = VectorAt(call, 0, "the position");
			const float radius = LengthAt(call, 1, "the radius");
			const Asked asked(call, 2);
			const auto found = physics::ClosestSurface(call.World(), point, radius, asked.Params);
			std::optional<ColliderHit> hit;
			if (found) hit = ColliderHit{found->Owner, found->SignedDistance, found->Position, found->Normal};
			AnswerOne(call, asked, hit);
		}

		// `workspace:GetMaterialAt(position, params)`: the `Surface` name of what
		// is there, empty for a part without one, or nil for open air.
		void GetMaterialAt(ScriptCall &call) {
			const Vector3 point = VectorAt(call, 0, "the position");
			const Asked asked(call, 1);
			const auto found = physics::SurfaceAt(call.World(), point, asked.Params);
			asked.Truncate(false);
			if (found)
				call.ReturnString(MaterialOf(call.World(), found->Owner));
			else
				call.ReturnNil();
		}

		// Two lists of one length. Both are measured before either is read.
		size_t BatchSize(ScriptCall &call, size_t first, size_t second) {
			const size_t count = call.ListLength(first);
			if (count > MAXIMUM_SCRIPT_BATCH) call.Raise("a batch asks at most 4096 queries in one call");
			if (second != first && call.ListLength(second) != count)
				call.Raise("a batch's lists must be the same length");
			return count;
		}

		// Holds what was read to the count the results are sized by. Reading an
		// argument can run the script's own getters, which can resize the lists.
		void RequireBatch(
			ScriptCall &call,
			size_t count,
			const std::vector<Vector3> &first,
			const std::vector<Vector3> &second
		) {
			if (first.size() != count || second.size() != count)
				call.Raise("a batch's lists changed while they were read");
		}

		void
		AnswerBatch(ScriptCall &call, const Asked &asked, std::span<const std::optional<ColliderHit>> hits) {
			std::vector<ScriptHit> reported;
			reported.reserve(hits.size());
			for (const std::optional<ColliderHit> &hit : hits)
				reported.push_back(ReportedHit(call.World(), hit));
			asked.Truncate(false);
			call.ReturnHits(reported);
		}

		// `workspace:RaycastBatch(origins, directions, params)`: one answer per
		// ray, `false` for a miss. The same answers `Raycast` gives, spread over
		// the job pool.
		void RaycastBatch(ScriptCall &call) {
			const size_t count = BatchSize(call, 0, 1);
			const Asked asked(call, 2);
			std::vector<Vector3> origins, directions;
			call.ReadVectors(0, origins);
			call.ReadVectors(1, directions);
			RequireBatch(call, count, origins, directions);
			std::vector<physics::RaycastRequest> rays;
			rays.reserve(count);
			for (size_t at = 0; at < count; at++)
				rays.push_back(RayOf(origins[at], directions[at]));
			std::vector<std::optional<ColliderHit>> hits(count);
			physics::RaycastBatch(call.World(), rays, asked.Params, hits);
			AnswerBatch(call, asked, hits);
		}

		// `workspace:SpherecastBatch(positions, radius, directions, params)`.
		void SpherecastBatch(ScriptCall &call) {
			const size_t count = BatchSize(call, 0, 2);
			const scene::Collider ball = BallOf(LengthAt(call, 1, "the radius"));
			const Asked asked(call, 3);
			std::vector<Vector3> positions, directions;
			call.ReadVectors(0, positions);
			call.ReadVectors(2, directions);
			RequireBatch(call, count, positions, directions);
			std::vector<physics::ShapeCastRequest> casts;
			casts.reserve(count);
			for (size_t at = 0; at < count; at++)
				casts.push_back({ball, core::CFrame{positions[at]}, directions[at]});
			std::vector<std::optional<ColliderHit>> hits(count);
			physics::ShapeCastBatch(call.World(), casts, asked.Params, hits);
			AnswerBatch(call, asked, hits);
		}

		// `workspace:OverlapSphereBatch(centres, radius, params)`: one list of
		// parts per sphere. `params.MaxParts` caps each, and the caps together
		// must fit the call's budget.
		void OverlapSphereBatch(ScriptCall &call) {
			const size_t count = BatchSize(call, 0, 0);
			const scene::Collider ball = BallOf(LengthAt(call, 1, "the radius"));
			Asked asked(call, 2);
			if (asked.Source == nullptr)
				asked.Params.MaximumResults =
					static_cast<uint32_t>(MAXIMUM_SCRIPT_BATCH_PARTS / std::max<size_t>(count, 64));
			const size_t each = asked.Params.MaximumResults;
			if (count * each > MAXIMUM_SCRIPT_BATCH_PARTS)
				call.Raise("a batch of overlaps reports at most 65536 parts; lower params.MaxParts");
			std::vector<Vector3> centres;
			call.ReadVectors(0, centres);
			RequireBatch(call, count, centres, centres);
			std::vector<physics::OverlapRequest> volumes;
			volumes.reserve(count);
			for (const Vector3 &centre : centres)
				volumes.push_back({ball, core::CFrame{centre}});
			std::vector<Entity> found(count * each);
			std::vector<physics::QueryRange> ranges(count);
			physics::OverlapBatch(call.World(), volumes, asked.Params, found, ranges);
			std::vector<std::span<const Entity>> lists;
			lists.reserve(count);
			bool truncated = false;
			for (const physics::QueryRange &range : ranges) {
				lists.push_back(std::span<const Entity>{found}.subspan(range.Begin, range.Count));
				truncated = truncated || range.Overflowed;
			}
			asked.Truncate(truncated);
			call.ReturnInstanceLists(lists);
		}
	}

	ScriptValue ReadQueryField(const RaycastParams &params, std::string_view field) {
		ScriptValue value;
		if (field == "CollisionGroup")
			return TextValue(params.Group.IsValid() ? params.Group.Text() : "Default");
		if (field == "FilterType") return TextValue(params.Including ? "Include" : "Exclude");
		if (field == "Triggers") return TextValue(TRIGGER_NAMES[static_cast<size_t>(params.Triggers)]);
		if (field == "Purpose") return TextValue(PURPOSE_NAMES[static_cast<size_t>(params.Purpose)]);
		if (field == "MaxParts") {
			value.Tag = ValueTag::Number;
			value.Number = params.MaxParts;
		} else if (field == "Truncated") {
			value.Tag = params.Truncated ? ValueTag::True : ValueTag::False;
			value.Boolean = params.Truncated;
		}
		return value;
	}

	std::string WriteQueryField(
		const ecs::Store &store, RaycastParams &params, std::string_view field, const ScriptValue &value
	) {
		if (field == "CollisionGroup") {
			// Refused rather than defaulted: a typo that quietly widened a
			// filter is a ray that hits what it was told to pass.
			if (value.Tag != ValueTag::String || value.Text.size() > scene::MAXIMUM_COLLISION_GROUP_NAME ||
				scene::CollisionGroupsOf(store).IndexOf(core::Name(value.Text)) == spatial::NO_GROUP)
				return "'" + value.Text + "' is not a registered collision group";
			params.Group = core::Name(value.Text);
			return {};
		}
		if (field == "MaxParts") {
			if (value.Tag != ValueTag::Number || !(value.Number >= 1.0)) return "MaxParts must be at least 1";
			params.MaxParts = static_cast<uint32_t>(
				std::min(value.Number, static_cast<double>(physics::MAXIMUM_QUERY_RESULTS))
			);
			return {};
		}
		if (field == "FilterType") {
			constexpr std::array<std::string_view, 2> NAMES{"Exclude", "Include"};
			int chosen = params.Including ? 1 : 0;
			std::string refused = Choose(field, NAMES, value, chosen);
			params.Including = chosen == 1;
			return refused;
		}
		if (field == "Triggers") return Choose(field, TRIGGER_NAMES, value, params.Triggers);
		if (field == "Purpose") return Choose(field, PURPOSE_NAMES, value, params.Purpose);
		if (field == "Truncated") return "Truncated is read-only";
		return "RaycastParams has no member '" + std::string(field) + "'";
	}

	ScriptHit ReportedHit(const ecs::Store &store, const std::optional<physics::ColliderHit> &hit) {
		if (!hit) return ScriptHit{};
		return ScriptHit{
			hit->Owner,
			hit->Position,
			hit->Normal,
			hit->Distance,
			MaterialOf(store, hit->Owner),
			hit->StartsInside
		};
	}

	std::span<const ServiceMethod> WorkspaceQueryMethods() {
		static constexpr std::array<ServiceMethod, 21> METHODS{{
			{"Raycast", Raycast, true},
			// Kept for scripts written against planar portals, which the engine
			// no longer has: the same straight cast.
			{"RaycastThroughPortals", Raycast, true},
			{"RaycastAll", RaycastAll, true},
			{"RaycastBatch", RaycastBatch, true},
			{"Blockcast", Blockcast, true},
			{"Spherecast", Spherecast, true},
			{"SpherecastBatch", SpherecastBatch, true},
			{"Capsulecast", Capsulecast, true},
			{"Shapecast", Shapecast, true},
			{"BlockCast", BlockCast, true},
			{"SphereCast", SphereCast, true},
			{"OverlapBox", OverlapBox, true},
			{"OverlapSphere", OverlapSphere, true},
			{"OverlapSphereBatch", OverlapSphereBatch, true},
			{"OverlapCapsule", OverlapCapsule, true},
			{"GetPartBoundsInBox", GetPartBoundsInBox, true},
			{"GetPartBoundsInRadius", OverlapSphere, true},
			{"GetPartsInPart", GetPartsInPart, true},
			{"GetClosestPoint", GetClosestPoint, true},
			{"GetMaterialAt", GetMaterialAt, true},
			{"GetWaterAt", WorkspaceGetWaterAt, true},
		}};
		return METHODS;
	}
}
