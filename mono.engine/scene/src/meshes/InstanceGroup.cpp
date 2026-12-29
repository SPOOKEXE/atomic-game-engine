// See `engine/scene/meshes/InstanceGroup.hpp`.

#include "../PropertyTags.hpp"
#include "../editable/SavedBlob.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>

namespace engine::scene {
	namespace {
		// The reach of a point from its group, in metres, and its largest scale.
		constexpr float MAXIMUM_POINT_REACH = 1'000'000.0f, MAXIMUM_POINT_SCALE = 100'000.0f;

		// Marks the packed form of a group, so a later layout can tell.
		constexpr uint32_t GROUP_FORMAT = 0x31475049; // "IPG1"
		constexpr std::string_view RAW_POINTS = "atomic-points-raw-1:";
		constexpr std::string_view PACKED_POINTS = "atomic-points-1:";
		constexpr uint32_t MAXIMUM_GROUP_BYTES = 64 + uint32_t(MAX_INSTANCE_POINTS * INSTANCE_POINT_BYTES);

		// The bytes go into files and messages as they lie, which is little end first.
		static_assert(std::endian::native == std::endian::little);
		static_assert(std::is_trivially_copyable_v<InstancePoint>);

		// False for a value that is not a number, too.
		bool PointWithin(const core::Vector3 &value, float most) {
			return std::abs(value.X) <= most && std::abs(value.Y) <= most && std::abs(value.Z) <= most;
		}

		bool PointValid(const InstancePoint &point) {
			return PointWithin(point.Position, MAXIMUM_POINT_REACH) &&
				   PointWithin(point.Scale, MAXIMUM_POINT_SCALE) && point.Turn.Dot(point.Turn) <= 1.001f &&
				   std::isfinite(point.Value);
		}

		float LargestScaleOf(const InstancePoint &point) {
			const float most =
				std::max({std::abs(point.Scale.X), std::abs(point.Scale.Y), std::abs(point.Scale.Z)});
			return most == 0.0f ? 1.0f : most;
		}

		uint64_t KeyOfPoints(std::span<const InstancePoint> points) {
			uint64_t key = points.size();
			std::array<uint64_t, INSTANCE_POINT_BYTES / sizeof(uint64_t)> words;
			for (const InstancePoint &point : points) {
				std::memcpy(words.data(), &point, sizeof(point));
				for (const uint64_t word : words)
					key = std::rotl((key ^ word) * 0x9E3779B97F4A7C15ull, 29);
			}
			return NonzeroSignature(key);
		}

		InstanceBlock MakeInstanceBlock(std::vector<InstancePoint> points) {
			InstanceBlock block;
			block.Key = KeyOfPoints(points);
			block.Minimum = block.Maximum = points.front().Position;
			for (const InstancePoint &point : points) {
				const core::Vector3 &at = point.Position;
				block.Minimum = {
					std::min(block.Minimum.X, at.X),
					std::min(block.Minimum.Y, at.Y),
					std::min(block.Minimum.Z, at.Z)
				};
				block.Maximum = {
					std::max(block.Maximum.X, at.X),
					std::max(block.Maximum.Y, at.Y),
					std::max(block.Maximum.Z, at.Z)
				};
				block.LargestScale = std::max(block.LargestScale, LargestScaleOf(point));
			}
			block.Points = std::make_shared<const std::vector<InstancePoint>>(std::move(points));
			return block;
		}

		std::vector<InstanceBlock> BlocksOf(std::span<const InstancePoint> points) {
			std::vector<InstanceBlock> blocks;
			blocks.reserve((points.size() + INSTANCE_BLOCK_POINTS - 1) / INSTANCE_BLOCK_POINTS);
			for (; !points.empty(); points = points.subspan(std::min(points.size(), INSTANCE_BLOCK_POINTS))) {
				const auto own = points.first(std::min(points.size(), INSTANCE_BLOCK_POINTS));
				blocks.push_back(MakeInstanceBlock({own.begin(), own.end()}));
			}
			return blocks;
		}

		// Only an author's own instance is written: a replica is told what it holds.
		bool GroupMutable(const ecs::Store &store, ecs::Entity group) {
			return store.Get<InstanceGroup>(group) != nullptr &&
				   (!store.AdoptOnly() ||
					(ecs::Store::IsPredicted(group) && ecs::IsClientLocalInstance(store, group)));
		}

		void WritePoints(core::ByteWriter &writer, const InstanceGroup &group) {
			writer.WriteUInt32(static_cast<uint32_t>(InstancePointCount(group)));
			for (const InstanceBlock &block : group.Blocks)
				writer.WriteRaw(block.Points->data(), block.Points->size() * INSTANCE_POINT_BYTES);
		}

		// Reads whole or not at all. Boxes and keys are made again, so a file cannot
		// state a box its points are not in.
		bool ReadPoints(core::ByteReader &reader, std::vector<InstanceBlock> &blocks) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAX_INSTANCE_POINTS ||
				count > reader.Remaining() / INSTANCE_POINT_BYTES)
				return false;
			std::vector<InstancePoint> points(count);
			if (count != 0) (void)reader.ReadRaw(points.data(), count * INSTANCE_POINT_BYTES);
			if (reader.Failed() || !std::ranges::all_of(points, PointValid)) return false;
			blocks = BlocksOf(points);
			return true;
		}

		void WriteGroups(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *groups = static_cast<const InstanceGroup *>(source);
			for (size_t row = 0; row < count; ++row) {
				writer.WriteUInt32(GROUP_FORMAT);
				writer.WriteBool(groups[row].Enabled);
				writer.WriteUInt32(groups[row].Seed);
				writer.WriteFloat(groups[row].CullDistance);
				WritePoints(writer, groups[row]);
			}
		}

		void ReadGroups(core::ByteReader &reader, void *destination, size_t count) {
			auto *groups = static_cast<InstanceGroup *>(destination);
			for (size_t row = 0; row < count; ++row) {
				InstanceGroup group;
				if (reader.ReadUInt32() != GROUP_FORMAT) {
					reader.Fail();
					return;
				}
				group.Enabled = reader.ReadBool();
				group.Seed = reader.ReadUInt32();
				group.CullDistance = reader.ReadFloatWithin(0.0f, MAXIMUM_POINT_REACH, 0.0f);
				if (reader.Failed() || !ReadPoints(reader, group.Blocks)) {
					reader.Fail();
					return;
				}
				groups[row] = std::move(group);
			}
		}

		// Moves whenever the bytes above would, without walking the points.
		uint64_t GroupRevision(const void *value) {
			const auto &group = *static_cast<const InstanceGroup *>(value);
			uint64_t key = MixSignature(group.Enabled ? 1 : 2, group.Seed);
			key = MixSignature(key, std::bit_cast<uint32_t>(group.CullDistance));
			for (const InstanceBlock &block : group.Blocks)
				key = MixSignature(key, block.Key);
			return key;
		}

		// The points as text, for an authored world's file.
		ecs::PropertyDescriptor PointsProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Points");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = ecs::PropertyKind::Computed;
			property.Scriptable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<InstanceGroup>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *group = store.Get<InstanceGroup>(instance);
				if (group == nullptr) return false;
				auto &text = *static_cast<std::string *>(out);
				text.clear();
				if (group->Blocks.empty()) return true;
				core::ByteWriter writer;
				WritePoints(writer, *group);
				text = detail::EncodeSavedBlob(PACKED_POINTS, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const std::string &text = *static_cast<const std::string *>(value);
				std::vector<InstanceBlock> blocks;
				if (!text.empty()) {
					std::vector<std::byte> bytes;
					if (!detail::DecodeSavedBlob(text, RAW_POINTS, PACKED_POINTS, MAXIMUM_GROUP_BYTES, bytes))
						return false;
					core::ByteReader reader(bytes);
					if (!ReadPoints(reader, blocks) || reader.Remaining() != 0) return false;
				}
				if (!GroupMutable(store, instance)) return false;
				store.GetMutable<InstanceGroup>(instance)->Blocks = std::move(blocks);
				return true;
			};
			return property;
		}

		ecs::PropertyDescriptor SeedProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Seed");
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<InstanceGroup>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *group = store.Get<InstanceGroup>(instance);
				if (group == nullptr) return false;
				*static_cast<int32_t *>(out) = static_cast<int32_t>(group->Seed);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				auto *group = store.GetMutable<InstanceGroup>(instance);
				if (group == nullptr) return false;
				group->Seed = static_cast<uint32_t>(*static_cast<const int32_t *>(value));
				return true;
			};
			return property;
		}
	}

	InstancePoint MakeInstancePoint(
		const core::CFrame &frame,
		const core::Vector3 &scale,
		const core::Color3 &colour,
		uint32_t mesh,
		float value
	) {
		glm::quat turn = glm::normalize(frame.Rotation());
		if (turn.w < 0.0f) turn = -turn;
		const auto channel = [](float share) {
			return static_cast<uint32_t>(std::lround(std::clamp(share, 0.0f, 1.0f) * 255.0f));
		};
		return {
			.Position = frame.Position,
			.Turn = {turn.x, turn.y, turn.z},
			.Scale = scale,
			.Colour = channel(colour.R) | channel(colour.G) << 8 | channel(colour.B) << 16 | 0xFF000000u,
			.Mesh = mesh,
			.Value = value
		};
	}

	core::CFrame InstancePointFrame(const InstancePoint &point) {
		core::CFrame frame(point.Position);
		frame.QuaternionX = point.Turn.X;
		frame.QuaternionY = point.Turn.Y;
		frame.QuaternionZ = point.Turn.Z;
		frame.QuaternionW = std::sqrt(std::max(1.0f - point.Turn.Dot(point.Turn), 0.0f));
		return frame;
	}

	void ShareInstanceMeshes(std::span<const float> weights, std::span<InstanceChoice> choices) {
		float total = 0.0f;
		for (const float weight : weights)
			total += std::max(weight, 0.0f);
		float sum = 0.0f;
		size_t last = choices.size();
		for (size_t at = 0; at < choices.size(); ++at) {
			sum += std::max(weights[at], 0.0f);
			choices[at].Ends = total > 0.0f ? sum / total : 0.0f;
			if (weights[at] > 0.0f) last = at;
		}
		// Rounding must not leave a gap before 1 that no mesh owns.
		for (size_t at = last; at < choices.size(); ++at)
			choices[at].Ends = 1.0f;
	}

	size_t PickInstanceMesh(
		const InstancePoint &point, uint32_t at, uint32_t seed, std::span<const InstanceChoice> choices
	) {
		if (point.Mesh == HIDDEN_INSTANCE_POINT) return choices.size();
		if (point.Mesh != 0) {
			for (size_t index = 0; index < choices.size(); ++index)
				if (choices[index].Index == point.Mesh) return index;
			return choices.size();
		}
		const float share = InstanceShare(InstanceRandom(at, seed, InstanceChance::Mesh));
		for (size_t index = 0; index < choices.size(); ++index)
			if (share < choices[index].Ends) return index;
		return choices.size();
	}

	bool SetInstancePoints(ecs::Store &store, ecs::Entity group, std::span<const InstancePoint> points) {
		if (!GroupMutable(store, group) || points.size() > MAX_INSTANCE_POINTS ||
			!std::ranges::all_of(points, PointValid))
			return false;
		std::vector<InstanceBlock> blocks = BlocksOf(points);
		store.GetMutable<InstanceGroup>(group)->Blocks = std::move(blocks);
		return true;
	}

	bool WriteInstancePoints(
		ecs::Store &store, ecs::Entity group, size_t first, std::span<const InstancePoint> points
	) {
		if (!GroupMutable(store, group)) return false;
		const size_t held = InstancePointCount(*store.Get<InstanceGroup>(group));
		if (first > held || points.size() > MAX_INSTANCE_POINTS - first ||
			!std::ranges::all_of(points, PointValid))
			return false;
		if (points.empty()) return true;
		std::vector<InstanceBlock> &blocks = store.GetMutable<InstanceGroup>(group)->Blocks;
		size_t written = 0;
		while (written < points.size()) {
			const size_t block = (first + written) / INSTANCE_BLOCK_POINTS;
			const size_t from = (first + written) % INSTANCE_BLOCK_POINTS;
			const size_t count = std::min(points.size() - written, INSTANCE_BLOCK_POINTS - from);
			std::vector<InstancePoint> whole;
			if (block < blocks.size() && (from != 0 || count < blocks[block].Count()))
				whole = *blocks[block].Points;
			whole.resize(std::max(whole.size(), from + count));
			std::ranges::copy(points.subspan(written, count), whole.begin() + ptrdiff_t(from));
			if (block == blocks.size()) blocks.emplace_back();
			blocks[block] = MakeInstanceBlock(std::move(whole));
			written += count;
		}
		return true;
	}

	size_t InstancePointCount(const InstanceGroup &group) {
		return group.Blocks.empty()
				   ? 0
				   : (group.Blocks.size() - 1) * INSTANCE_BLOCK_POINTS + group.Blocks.back().Count();
	}

	std::vector<InstancePoint> InstancePointsOf(const InstanceGroup &group) {
		std::vector<InstancePoint> points;
		points.reserve(InstancePointCount(group));
		for (const InstanceBlock &block : group.Blocks)
			points.insert(points.end(), block.Points->begin(), block.Points->end());
		return points;
	}

	bool ReadInstancePoints(std::span<const std::byte> bytes, std::vector<InstancePoint> &points) {
		if (bytes.size() % INSTANCE_POINT_BYTES != 0) return false;
		points.resize(bytes.size() / INSTANCE_POINT_BYTES);
		if (!bytes.empty()) std::memcpy(points.data(), bytes.data(), bytes.size());
		return true;
	}

	std::vector<InstanceMesh> InstanceMeshesOf(const ecs::Store &store, ecs::Entity group) {
		std::vector<InstanceMesh> meshes;
		store.EachChild(group, [&](ecs::Entity child) {
			const auto *mesh = store.Get<InstanceMesh>(child);
			if (mesh != nullptr && mesh->Template != ecs::NULL_ENTITY && store.Alive(mesh->Template))
				meshes.push_back(*mesh);
		});
		std::ranges::stable_sort(meshes, {}, &InstanceMesh::Index);
		if (meshes.size() > MAX_INSTANCE_MESHES) meshes.resize(MAX_INSTANCE_MESHES);
		return meshes;
	}

	void RegisterInstanceGroupComponents() {
		ecs::Components::Register<InstanceGroup>(
			"scene.InstanceGroup", WriteGroups, ReadGroups, MAXIMUM_GROUP_BYTES, GroupRevision
		);
		ecs::Components::Register<InstanceMesh>("scene.InstanceMesh");
	}

	void RegisterInstanceGroupClasses(ecs::ClassId instance, ecs::ClassId pvInstance) {
		const ecs::ClassId group = ecs::Classes::Register(
			"InstanceGroup", pvInstance, std::array{ecs::Components::Of<InstanceGroup>()}
		);
		ecs::Classes::Property<&InstanceGroup::Enabled>(group, "Enabled");
		ecs::Classes::Computed(group, SeedProperty());
		ecs::Classes::ClampedProperty<&InstanceGroup::CullDistance, 0.0f, 1000000.0f>(group, "CullDistance");
		ecs::Classes::Computed(group, PointsProperty());
		TagDeclaredProperties(group, core::Name("Rendering"));
		TagProperty(group, "Enabled", "Behavior");
		constexpr ecs::PropertyDoc GROUP_DOCS[] = {
			{"Enabled", "Whether the group's points are drawn."},
			{"Seed", "Chooses the mesh, size and shade of the points that leave them to chance."},
			{"CullDistance", "Metres from the eye past which a point is not drawn; 0 never hides one."},
			{"Points", "The points, packed as text for a saved file."},
		};
		ecs::Classes::Document(group, GROUP_DOCS);

		const ecs::ClassId mesh = ecs::Classes::Register(
			"InstanceMesh", instance, std::array{ecs::Components::Of<InstanceMesh>()}
		);
		ecs::Classes::Property<&InstanceMesh::Template>(mesh, "Template");
		ecs::Classes::Property<&InstanceMesh::Index>(mesh, "Index");
		ecs::Classes::ClampedProperty<&InstanceMesh::Weight, 0.0f, 1000000.0f>(mesh, "Weight");
		ecs::Classes::ClampedProperty<&InstanceMesh::MinimumScale, 0.0f, 1000.0f>(mesh, "MinimumScale");
		ecs::Classes::ClampedProperty<&InstanceMesh::MaximumScale, 0.0f, 1000.0f>(mesh, "MaximumScale");
		ecs::Classes::ClampedProperty<&InstanceMesh::ColourVariation, 0.0f, 1.0f>(mesh, "ColorVariation");
		TagDeclaredProperties(mesh, core::Name("Rendering"));
		constexpr ecs::PropertyDoc MESH_DOCS[] = {
			{"Template",
			 "The part that stands at the points: its mesh, size, colour, material, shader and shadow. It "
			 "may be kept in ReplicatedStorage, where it is not drawn itself."},
			{"Index", "The number a point's mesh field calls it by; 0 is reached by chance alone."},
			{"Weight", "Its share of the points that name no mesh, against the other meshes' weights."},
			{"MinimumScale", "Least size by chance, multiplied into the point's own."},
			{"MaximumScale", "Greatest size by chance, multiplied into the point's own."},
			{"ColorVariation", "How far each point's colour strays darker by chance, 0 to 1."},
		};
		ecs::Classes::Document(mesh, MESH_DOCS);
	}
}
