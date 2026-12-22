#include "WorldPartition.hpp"

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <unordered_set>

namespace engine::game {

	namespace {
		using assets::CellBundle;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using world::CellCoordinate;

		// What every cell of one bake reads.
		struct BakeSource {
			Store &World;
			std::string_view Name;
			const assets::Manifest *Catalogue;
			AuthoredNames Names;
			// Roots by home cell, in tree order.
			std::map<CellCoordinate, std::vector<Entity>> Roots;
			// Instances something outside their cell refers to.
			std::unordered_set<uint64_t> Anchors;
		};

		BakeSource ReadBakeSource(Store &store, std::string_view world, const assets::Manifest *catalogue) {
			BakeSource source{store, world, catalogue, AuthoredNames(store), {}, {}};
			std::vector<Entity> open;
			std::vector<Entity> children;
			store.EachRoot([&](Entity root) { open.push_back(root); });
			std::reverse(open.begin(), open.end());
			while (!open.empty()) {
				const Entity at = open.back();
				open.pop_back();
				if (const auto *member = store.Get<scene::CellMember>(at)) {
					source.Roots[member->Home].push_back(at);
					continue;
				}
				children.clear();
				store.EachChild(at, [&](Entity child) { children.push_back(child); });
				open.insert(open.end(), children.rbegin(), children.rend());
			}
			return source;
		}

		uint32_t
		SiblingOrder(const Store &store, Entity instance, std::unordered_map<uint64_t, uint32_t> &orders) {
			if (const auto found = orders.find(instance.Id); found != orders.end()) return found->second;
			uint32_t order = 0;
			const auto number = [&](Entity sibling) {
				if (!store.Has<scene::TransientComponent>(sibling) && !store.Has<ecs::ClientLocal>(sibling))
					orders.emplace(sibling.Id, order++);
			};
			const Entity parent = store.ParentOf(instance);
			if (parent == NULL_ENTITY)
				store.EachRoot(number);
			else
				store.EachChild(parent, number);
			return orders[instance.Id];
		}

		// Adds every published asset a subtree's properties name.
		void CollectDependencies(
			const BakeSource &source, Entity root, std::map<std::string, assets::CellDependencyClass> &out
		) {
			const bool scenery = scene::IsSceneryOnly(source.World, root);
			const auto visit = [&](Entity instance) {
				const ecs::ClassInfo &info = ecs::Classes::Describe(source.World.ClassOf(instance));
				for (const ecs::PropertyDescriptor &property : info.Properties) {
					if (property.Type != ecs::PropertyType::Name || !property.DocumentWritable) continue;
					PropertyValue value;
					if (!ReadProperty(source.World, instance, property, value) || !value.Name.IsValid())
						continue;
					const std::string_view text = value.Name.Text();
					const assets::AssetKind kind = assets::KindOfName(text);
					const bool known = source.Catalogue != nullptr ? source.Catalogue->Find(text) != nullptr
																   : kind != assets::AssetKind::Unknown;
					if (!known) continue;
					assets::CellDependencyClass wanted = assets::CellDependencyClass::Optional;
					if (kind == assets::AssetKind::Mesh)
						wanted = scenery ? assets::CellDependencyClass::FirstFrame
										 : assets::CellDependencyClass::Simulation;
					else if (kind == assets::AssetKind::Texture)
						wanted = assets::CellDependencyClass::FirstFrame;
					const auto [entry, fresh] = out.try_emplace(std::string(text), wanted);
					if (!fresh) entry->second = std::min(entry->second, wanted);
				}
			};
			visit(root);
			source.World.EachDescendant(root, visit);
		}

		bool EncodeCell(
			const BakeSource &source,
			Entity row,
			std::unordered_map<uint64_t, uint32_t> &orders,
			BakedCell &out,
			std::string &error
		) {
			Store &store = source.World;
			const auto &declared = *store.Get<scene::StreamingCellDeclaration>(row);
			const world::CellGrid grid = scene::StreamingGridOf(store);
			CellBundle bundle;
			bundle.Cell = world::CellNameOf(source.Name, declared.Coordinate);
			const auto refuse = [&](const std::string &why) {
				error = "cell '" +
						(bundle.Cell.empty() ? std::string(store.InstanceNameOf(row).Text()) : bundle.Cell) +
						"': " + why;
				return false;
			};
			if (bundle.Cell.empty()) return refuse("the world name is empty or too long to name a cell by");
			const auto found = source.Roots.find(declared.Coordinate);
			if (found == source.Roots.end()) return refuse("nothing is in it");
			const std::vector<Entity> &roots = found->second;

			std::vector<InstanceDocumentIdentity> written;
			std::vector<InstanceDocumentExternalReference> external;
			bundle.Document = WriteInstanceForestDocument(store, roots, &written, &external);
			if (bundle.Document.empty()) return refuse("its contents could not be written");
			bundle.DocumentVersion = FORMAT_VERSION;
			bundle.EntityCount = static_cast<uint32_t>(written.size());
			static_assert(world::GroupCell(1).X == CellBundle::GROUP_AXIS);
			bundle.Coordinate = {declared.Coordinate.X, declared.Coordinate.Y, declared.Coordinate.Z};
			bundle.CellSize = {grid.Size.X, grid.Size.Y, grid.Size.Z};
			bundle.Origin = grid.Origin;

			std::unordered_map<uint64_t, uint32_t> items;
			for (const InstanceDocumentIdentity &identity : written) {
				items.emplace(identity.Instance.Id, identity.LocalId);
				if (source.Anchors.contains(identity.Instance.Id))
					bundle.Anchors.push_back(
						{identity.LocalId, std::string(source.Names.Of(identity.Instance))}
					);
			}

			std::map<std::string, assets::CellDependencyClass> dependencies;
			for (const Entity root : roots) {
				if (declared.Policy == world::CellPolicy::PresentationOnly &&
					!scene::IsSceneryOnly(store, root))
					return refuse(
						"'" + std::string(source.Names.Of(root)) +
						"' collides, moves or runs a script, so it cannot be in a PresentationOnly cell"
					);
				const auto *coverage =
					world::IsGroup(declared.Coordinate) ? nullptr : store.Get<scene::CellCoverage>(root);
				const world::CellSpan span = coverage != nullptr
												 ? coverage->Span
												 : world::CellSpan{declared.Coordinate, declared.Coordinate};
				bundle.Roots.push_back(
					{items.at(root.Id),
					 std::string(source.Names.Of(root)),
					 std::string(source.Names.Of(store.ParentOf(root))),
					 SiblingOrder(store, root, orders),
					 {span.Minimum.X, span.Minimum.Y, span.Minimum.Z},
					 {span.Maximum.X, span.Maximum.Y, span.Maximum.Z}}
				);
				CollectDependencies(source, root, dependencies);
			}
			for (const auto &[name, wanted] : dependencies) {
				const assets::AssetEntry *entry =
					source.Catalogue != nullptr ? source.Catalogue->Find(name) : nullptr;
				bundle.Assets.push_back(
					{name, entry != nullptr ? entry->Root : assets::ContentHash{}, wanted}
				);
			}
			for (const InstanceDocumentExternalReference &reference : external) {
				const std::string_view target = source.Names.Of(reference.Target);
				// Something no document holds, which a save drops too.
				if (target.empty()) continue;
				bundle.References.push_back(
					{reference.Item,
					 std::string(reference.Property.Text()),
					 reference.Component.IsValid() ? std::string(reference.Component.Text()) : std::string(),
					 std::string(target)}
				);
			}
			if (declared.Policy == world::CellPolicy::PresentationOnly && !bundle.Anchors.empty())
				return refuse(
					"'" + bundle.Anchors.front().Name +
					"' is referred to from outside, so it cannot be in a PresentationOnly cell"
				);

			bundle.Sort();
			core::ByteWriter writer;
			if (!CellBundle::Write(writer, bundle))
				return refuse(std::string("the bundle is not valid: ") + assets::Describe(bundle.Validate()));
			out.Row = row;
			out.Coordinate = declared.Coordinate;
			out.Content = assets::CellBundleName(source.Name, bundle.Coordinate);
			const std::span<const std::byte> bytes = writer.Bytes();
			out.Bytes.assign(bytes.begin(), bytes.end());
			out.Root = assets::Hasher::Of(out.Bytes);
			out.Instances = bundle.EntityCount;
			return true;
		}

		void FindAnchors(BakeSource &source) {
			std::unordered_set<uint64_t> inCells;
			std::vector<InstanceDocumentExternalReference> external;
			const auto keep = [&] {
				for (const InstanceDocumentExternalReference &reference : external)
					if (scene::CellRootOf(source.World, reference.Target) != NULL_ENTITY)
						source.Anchors.insert(reference.Target.Id);
			};
			for (const auto &[cell, roots] : source.Roots) {
				for (const Entity root : roots)
					inCells.insert(root.Id);
				(void)WriteInstanceForestDocument(source.World, roots, nullptr, &external);
				keep();
			}
			external = ReferencesLeaving(source.World, inCells);
			keep();
		}
	}

	struct CellBaker::State {
		// Owns what `Source` views.
		std::string Name;
		std::optional<BakeSource> Source;
		std::unordered_map<uint64_t, uint32_t> Orders;
		// Every declared cell in canonical name order, and those that hold
		// something.
		std::vector<Entity> Rows;
		std::vector<Entity> Occupied;
		size_t Done = 0;
		CellBakeReport Report;
		std::string Refusal;
	};

	CellBaker::CellBaker(Store &store, std::string_view world, const assets::Manifest *catalogue)
		: Held(std::make_unique<State>()) {
		RegisterGameClasses();
		Held->Name = world;
		if (store.Resource<CellPartition>() != nullptr) {
			Held->Refusal = "the world's cells have not been loaded, so there is nothing to bake";
			return;
		}
		Held->Source.emplace(ReadBakeSource(store, Held->Name, catalogue));
		FindAnchors(*Held->Source);
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		if (index.Refused != 0) Held->Refusal = "two StreamingCell instances have the same Coordinate";
		for (size_t at = 0; at < index.Rows.size(); at++)
			if (Held->Source->Roots.contains(index.Cells[at].Coordinate))
				Held->Occupied.push_back(index.Rows[at]);
		Held->Rows = std::move(index.Rows);
	}

	CellBaker::~CellBaker() = default;

	const std::string &CellBaker::Refusal() const {
		return Held->Refusal;
	}

	size_t CellBaker::Total() const {
		return Held->Occupied.size();
	}

	size_t CellBaker::Done() const {
		return Held->Done;
	}

	const CellBakeReport &CellBaker::Report() const {
		return Held->Report;
	}

	bool CellBaker::Encode(Store &store, Entity row, BakedCell &out, std::string &error) {
		if (!Held->Source) {
			error = Held->Refusal;
			return false;
		}
		if (!store.Alive(row) || !store.Has<scene::StreamingCellDeclaration>(row)) {
			error = "that is not a StreamingCell";
			return false;
		}
		const auto &declared = *store.Get<scene::StreamingCellDeclaration>(row);
		if (const auto found = Held->Source->Roots.find(declared.Coordinate);
			found != Held->Source->Roots.end())
			for (const Entity root : found->second)
				if (!store.Alive(root)) {
					error = "the world changed while it was baked";
					return false;
				}
		out.Before.Digest = declared.Root;
		return EncodeCell(*Held->Source, row, Held->Orders, out, error);
	}

	void CellBaker::Advance(Store &store, size_t cells) {
		ENGINE_PROFILE_CAT("game.BakeCells", core::ProfileCategory::ECS);
		if (!Held->Refusal.empty()) return;
		CellBakeReport &report = Held->Report;
		for (; cells > 0 && Held->Done < Held->Occupied.size(); cells--) {
			const Entity row = Held->Occupied[Held->Done++];
			BakedCell cell;
			std::string why;
			if (!Encode(store, row, cell, why)) {
				const auto *declared =
					store.Alive(row) ? store.Get<scene::StreamingCellDeclaration>(row) : nullptr;
				report.Refused.push_back(
					{row, declared != nullptr ? declared->Coordinate : CellCoordinate{}, std::move(why)}
				);
				continue;
			}
			report.Instances += cell.Instances;
			report.Bytes += cell.Bytes.size();
			report.Cells.push_back(std::move(cell));
		}
	}

	bool CellBaker::Complete(const Store &store, std::string &error) const {
		if (!Held->Refusal.empty()) {
			error = Held->Refusal;
			return false;
		}
		if (!Held->Report.Refused.empty()) {
			error = Held->Report.Refused.front().Why;
			return false;
		}
		if (Held->Done != Held->Occupied.size()) {
			error = "the bake has not finished";
			return false;
		}
		const bool stands = std::all_of(Held->Rows.begin(), Held->Rows.end(), [&](Entity row) {
			return store.Alive(row) && store.Has<scene::StreamingCellDeclaration>(row);
		});
		if (!stands) error = "the world changed while it was baked";
		return stands;
	}

	bool CellBaker::Finish(Store &store, std::string &error) {
		if (!Complete(store, error)) return false;
		const CellBakeReport &report = Held->Report;
		size_t next = 0;
		for (const Entity row : Held->Rows) {
			scene::StreamingCellDeclaration declared = *store.Get<scene::StreamingCellDeclaration>(row);
			const bool baked = next < report.Cells.size() && report.Cells[next].Row == row;
			const core::Name bundle = baked ? core::Name(report.Cells[next].Content) : core::Name{};
			const auto root = baked ? report.Cells[next].Root.Digest : decltype(declared.Root){};
			if (baked) next++;
			if (declared.Bundle == bundle && declared.Root == root) continue;
			declared.Bundle = bundle;
			declared.Root = root;
			store.Set(row, declared);
		}
		return true;
	}

	CellBakeReport CellBaker::Take() {
		return std::move(Held->Report);
	}

	bool BakeCells(
		Store &store,
		std::string_view world,
		const assets::Manifest *catalogue,
		CellBakeReport &out,
		std::string &error
	) {
		RegisterGameClasses();
		error.clear();
		const bool whole = store.Resource<CellPartition>() == nullptr;
		const uint64_t unplaced = whole ? scene::DeclareCells(store).Unplaced : 0;
		CellBaker baker(store, world, catalogue);
		baker.Advance(store, baker.Total());
		const bool finished = baker.Finish(store, error);
		out = baker.Take();
		out.Unplaced = unplaced;
		return finished;
	}

	bool BakeCell(
		Store &store,
		std::string_view world,
		Entity row,
		const assets::Manifest *catalogue,
		BakedCell &out,
		std::string &error
	) {
		CellBaker baker(store, world, catalogue);
		return baker.Encode(store, row, out, error);
	}

	bool WriteBakedCells(
		const std::filesystem::path &baked,
		std::string_view world,
		const CellBakeReport &report,
		std::string &error
	) {
		const std::filesystem::path folder = (baked / assets::CellBundleName(world, {0, 0, 0})).parent_path();
		std::error_code code;
		std::filesystem::create_directories(folder, code);
		if (code) {
			error = "could not make " + folder.string();
			return false;
		}
		std::unordered_set<std::string> kept;
		for (const BakedCell &cell : report.Cells) {
			const std::filesystem::path path = baked / cell.Content;
			kept.insert(path.filename().string());
			// Beside, then over: a bake that stops half way leaves whole files.
			const std::filesystem::path partial = path.string() + ".partial";
			{
				std::ofstream file(partial, std::ios::binary | std::ios::trunc);
				file.write(
					reinterpret_cast<const char *>(cell.Bytes.data()),
					static_cast<std::streamsize>(cell.Bytes.size())
				);
				if (!file.flush()) {
					error = "could not write " + path.string();
					return false;
				}
			}
			std::filesystem::rename(partial, path, code);
			if (code) {
				error = "could not write " + path.string();
				return false;
			}
		}
		for (const auto &entry : std::filesystem::directory_iterator(folder, code))
			if (entry.path().extension() == ".acell" && !kept.contains(entry.path().filename().string()))
				std::filesystem::remove(entry.path(), code);
		return true;
	}
}
