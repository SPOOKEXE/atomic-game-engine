#include "resources/EditableConversions.hpp"
#include "resources/MeshDerived.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/MeshDecimate.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/AutomaticMeshLod.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/lod/InheritedLod.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace engine::render {
	std::vector<AutomaticMeshLodArtifact>
	BuildAutomaticMeshLods(ecs::Store &store, const core::Name &base, const assets::MeshData &mesh) {
		std::vector<AutomaticMeshLodArtifact> generated;
		if (!base.IsValid() || !mesh.IsValid()) return generated;
		scene::EachAutomaticLod(
			store, [&](ecs::Entity, const scene::Visual &visual, const scene::LODAuto &automatic) {
				if (visual.Mesh != base || (automatic.Strategy != scene::LodStrategy::Decimated &&
											automatic.Strategy != scene::LodStrategy::Reduced))
					return;
				const uint8_t levels =
					static_cast<uint8_t>(std::clamp<size_t>(automatic.Levels, 1, scene::LOD_LEVELS));
				for (size_t slot = 0; slot < scene::LOD_LEVELS - 1; slot++) {
					const uint8_t level = static_cast<uint8_t>(slot + 1);
					if (level >= levels || automatic.Meshes[slot].IsValid()) continue;
					const core::Name name = scene::AutoMeshLodArtifactName(
						base, level, automatic.Ratios[slot], automatic.Strategy
					);
					if (!name.IsValid() ||
						std::any_of(generated.begin(), generated.end(), [&](const auto &artifact) {
							return artifact.Name == name;
						}))
						continue;
					assets::MeshData output;
					const bool built = automatic.Strategy == scene::LodStrategy::Reduced
										   ? assets::ReduceMesh(mesh, automatic.Ratios[slot], output)
										   : assets::DecimateMesh(mesh, automatic.Ratios[slot], output);
					if (built) generated.push_back({name, std::move(output), {}, {}});
				}
			}
		);
		return generated;
	}

	std::vector<AutomaticMeshLodArtifact> BuildAutomaticMeshLods(
		world::Universe &universe,
		std::span<const world::WorldId> worlds,
		const core::Name &base,
		const assets::MeshData &mesh,
		const std::function<bool(const core::Name &)> &elsewhere
	) {
		std::vector<AutomaticMeshLodArtifact> generated;
		if (!base.IsValid() || !mesh.IsValid()) return generated;

		for (const world::WorldId id : worlds) {
			universe.Enter(id, [&](ecs::Store &store) {
				scene::EachAutomaticLod(
					store, [&](ecs::Entity, const scene::Visual &visual, const scene::LODAuto &automatic) {
						if (visual.Mesh != base || (automatic.Strategy != scene::LodStrategy::Decimated &&
													automatic.Strategy != scene::LodStrategy::Reduced))
							return;

						const uint8_t levels =
							static_cast<uint8_t>(std::clamp<size_t>(automatic.Levels, 1, scene::LOD_LEVELS));
						std::array<float, scene::LOD_LEVELS - 1> ratios;
						std::array<core::Name, scene::LOD_LEVELS - 1> names;
						size_t count = 0;
						for (size_t slot = 0; slot < scene::LOD_LEVELS - 1; slot++) {
							const uint8_t level = static_cast<uint8_t>(slot + 1);
							if (level >= levels || automatic.Meshes[slot].IsValid()) continue;
							const core::Name name = scene::AutoMeshLodArtifactName(
								base, level, automatic.Ratios[slot], automatic.Strategy
							);
							if (!name.IsValid() || (elsewhere && elsewhere(name))) continue;
							ratios[count] = automatic.Ratios[slot];
							names[count++] = name;
						}
						if (count == 0) return;

						std::array<assets::MeshData, scene::LOD_LEVELS - 1> ladder;
						const std::span<const float> wanted(ratios.data(), count);
						const std::span<assets::MeshData> outputs(ladder.data(), count);
						const bool built = automatic.Strategy == scene::LodStrategy::Reduced
											   ? assets::BuildReducedMeshLodLadder(mesh, wanted, outputs)
											   : assets::BuildMeshLodLadder(mesh, wanted, outputs);
						if (!built) {
							ENGINE_WARN("render: {} cannot build its automatic mesh LOD ladder", base.Text());
							return;
						}

						for (size_t slot = 0; slot < count; slot++) {
							auto found =
								std::find_if(generated.begin(), generated.end(), [&](const auto &row) {
									return row.Name == names[slot];
								});
							if (found == generated.end()) {
								generated.push_back({names[slot], std::move(ladder[slot]), {id}, {}});
							} else if (std::find(found->Worlds.begin(), found->Worlds.end(), id) ==
									   found->Worlds.end()) {
								found->Worlds.push_back(id);
							}
						}
					}
				);
			});
		}
		return generated;
	}

	// What a ladder is built from. One of `Mesh` and `Row` is there.
	struct AutomaticMeshLodUploader::Input {
		std::shared_ptr<const assets::MeshData> Mesh;
		// An editable mesh nobody holds converted, which the worker converts.
		std::optional<EditableSource> Row;
		core::SharedArray<uint32_t> Welds;
		uint32_t Triangles = 0;
		// Which revision of an editable mesh this is, zero for one nobody said.
		uint32_t Revision = 0;
		// Whether the levels are to follow the stream edits of an editable mesh, and
		// whether it is shown through a packed encoding.
		bool Editable = false;
		bool Packed = false;
	};

	// One finished level.
	struct AutomaticMeshLodUploader::Level {
		// Which of the asked for ratios it is of.
		size_t Slot = 0;
		assets::MeshData Data;
		std::shared_ptr<const assets::MeshVertexSources> Sources;
		MeshDerived Derived;
	};

	// The reduction of one mesh to every ratio asked of it. Jobs of several worlds may
	// wait for one.
	struct AutomaticMeshLodUploader::Build {
		std::shared_ptr<const Input> From;
		std::vector<Request> Requests;
		// How many jobs wait for it, and the call that last gave it to one.
		size_t Waiting = 0;
		uint64_t Used = 0;
		parallel::Arrival<std::vector<Level>> Levels{"mesh levels"};
		// Last: its destructor ends the task, which reads the rest.
		parallel::TaskScope Work{
			"render.mesh-lod", parallel::TaskLane::Background, core::ProfileCategory::Assets
		};

		std::vector<Level> Run() const;
	};

	AutomaticMeshLodUploader::AutomaticMeshLodUploader() = default;
	AutomaticMeshLodUploader::~AutomaticMeshLodUploader() = default;
	AutomaticMeshLodUploader::AutomaticMeshLodUploader(AutomaticMeshLodUploader &&) noexcept = default;
	AutomaticMeshLodUploader &
	AutomaticMeshLodUploader::operator=(AutomaticMeshLodUploader &&) noexcept = default;

	namespace {
		bool IsEditableName(core::Name base) {
			return base.Text().starts_with("editable-mesh://");
		}

		constexpr auto BY_NAME = [](core::Name left, core::Name right) { return left.Id() < right.Id(); };
	}

	AutomaticMeshLodUploader::Scope *AutomaticMeshLodUploader::FindScope(uint64_t world, core::Name owner) {
		const auto found = std::ranges::find_if(Scopes, [&](const Scope &scope) {
			return scope.World == world && scope.Owner == owner;
		});
		return found == Scopes.end() ? nullptr : &*found;
	}

	AutomaticMeshLodUploader::Scope &AutomaticMeshLodUploader::ScopeOf(uint64_t world, core::Name owner) {
		if (Scope *found = FindScope(world, owner)) return *found;
		Scope &scope = Scopes.emplace_back();
		scope.World = world;
		scope.Owner = owner;
		return scope;
	}

	size_t AutomaticMeshLodUploader::RefreshSource(
		ecs::Store &store,
		Renderer &renderer,
		const core::Name &base,
		const assets::MeshData &mesh,
		core::Name owner,
		std::span<const uint32_t> welds
	) {
		if (!base.IsValid() || !mesh.IsValid()) return 0;
		++Calls;
		Scope &scope = ScopeOf(store.Identity(), owner);
		const size_t uploaded = Collect(store, renderer, true);
		auto input = std::make_shared<Input>();
		input->Mesh = std::make_shared<const assets::MeshData>(mesh);
		input->Welds = std::vector<uint32_t>(welds.begin(), welds.end());
		input->Triangles = static_cast<uint32_t>(mesh.Indices.size() / 3);
		input->Editable = IsEditableName(base);
		scene::RecordMesh(store, base, input->Triangles);
		Source &source = scope.Sources[base.Id()];
		source.Base = base;
		source.Editable = input->Editable;
		ReadWishes(store, scope, true);
		const Wish *wish = WishFor(scope, base);
		return uploaded + RefreshStored(
							  store,
							  renderer,
							  source,
							  wish != nullptr ? wish->Levels : std::vector<Request>{},
							  owner,
							  std::move(input)
						  );
	}

	void AutomaticMeshLodUploader::OfferSource(
		ecs::Store &store,
		const core::Name &base,
		std::shared_ptr<const assets::MeshData> mesh,
		const scene::EditableMesh &row,
		core::Name owner
	) {
		auto input = std::make_shared<Input>();
		input->Triangles = static_cast<uint32_t>(row.Indices.size() / 3);
		scene::RecordMesh(store, base, input->Triangles);
		if (store.CountMatching<scene::LODAuto>() == 0) return;
		input->Mesh = std::move(mesh);
		uint64_t entity = 0;
		if (input->Mesh == nullptr && scene::EditableMeshInstanceOf(base, entity))
			input->Row = EditableSourceOf(store, ecs::Entity(entity), row);
		input->Welds = row.Welds;
		input->Revision = row.Revision;
		input->Editable = true;
		input->Packed = row.Packing.Enabled();
		ScopeOf(store.Identity(), owner).Offers.emplace_back(base, std::move(input));
	}

	namespace {
		// Where a blend reads vertices: an editable mesh, or what one converts to.
		//@{
		struct RowVertices {
			std::span<const core::Vector3> Positions, Normals;
			std::span<const core::Vector2> UVs;

			explicit RowVertices(const scene::EditableMesh &mesh)
				: Positions(mesh.Positions), Normals(mesh.Normals), UVs(mesh.UVs) {}

			size_t Count() const {
				return std::min({Positions.size(), Normals.size(), UVs.size()});
			}
			void Add(size_t from, float weight, float *position, float *normal, float *texCoord) const {
				const core::Vector3 &place = Positions[from], &up = Normals[from];
				position[0] += place.X * weight;
				position[1] += place.Y * weight;
				position[2] += place.Z * weight;
				normal[0] += up.X * weight;
				normal[1] += up.Y * weight;
				normal[2] += up.Z * weight;
				texCoord[0] += UVs[from].X * weight;
				texCoord[1] += UVs[from].Y * weight;
			}
		};
		struct ConvertedVertices {
			const assets::MeshData &Mesh;

			size_t Count() const {
				return Mesh.Vertices.size();
			}
			void Add(size_t from, float weight, float *position, float *normal, float *texCoord) const {
				const assets::MeshVertex &vertex = Mesh.Vertices[from];
				for (size_t axis = 0; axis < 3; axis++) {
					position[axis] += vertex.Position[axis] * weight;
					normal[axis] += vertex.Normal[axis] * weight;
				}
				texCoord[0] += vertex.TexCoord[0] * weight;
				texCoord[1] += vertex.TexCoord[1] * weight;
			}
		};
		//@}

		// One level's streams re-derived from an editable source, or false
		// when the blend names a vertex the source no longer has.
		template <class Vertices>
		bool BlendLevel(
			const assets::MeshVertexSources &sources,
			const Vertices &mesh,
			std::vector<float> &positions,
			std::vector<float> &normals,
			std::vector<float> &texCoords
		) {
			const size_t count = sources.Count();
			const size_t held = mesh.Count();
			positions.assign(count * 3, 0.0f);
			normals.assign(count * 3, 0.0f);
			texCoords.assign(count * 2, 0.0f);
			for (size_t vertex = 0; vertex < count; vertex++) {
				float *normal = normals.data() + vertex * 3;
				for (uint32_t at = sources.Offsets[vertex]; at < sources.Offsets[vertex + 1]; at++) {
					const uint32_t from = sources.Vertices[at];
					if (from >= held) return false;
					mesh.Add(
						from,
						sources.Weights[at],
						positions.data() + vertex * 3,
						normal,
						texCoords.data() + vertex * 2
					);
				}
				const float length =
					std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
				if (length > 0.0f)
					for (size_t axis = 0; axis < 3; axis++)
						normal[axis] /= length;
			}
			return true;
		}

		// Moves the vertices of a level to where the blend of `mesh` puts them. The level
		// stays as it is when it cannot.
		template <class Vertices>
		bool
		Reblend(assets::MeshData &level, const assets::MeshVertexSources &sources, const Vertices &mesh) {
			std::vector<float> positions, normals, texCoords;
			if (!BlendLevel(sources, mesh, positions, normals, texCoords)) return false;
			for (size_t vertex = 0; vertex < level.Vertices.size(); vertex++) {
				std::copy_n(positions.data() + vertex * 3, 3, level.Vertices[vertex].Position);
				std::copy_n(normals.data() + vertex * 3, 3, level.Vertices[vertex].Normal);
				std::copy_n(texCoords.data() + vertex * 2, 2, level.Vertices[vertex].TexCoord);
			}
			return true;
		}

		// The box an editable source is placed by, which its levels share.
		std::pair<core::Vector3, core::Vector3>
		BoxOf(const scene::EditableMesh &mesh, const scene::EditableMeshFit *fit) {
			if (fit != nullptr) return {fit->Minimum, fit->Maximum};
			if (mesh.Positions.empty()) return {};
			std::pair box(mesh.Positions.front(), mesh.Positions.front());
			for (const core::Vector3 &at : mesh.Positions) {
				box.first = box.first.Min(at);
				box.second = box.second.Max(at);
			}
			return box;
		}
	}

	bool AutomaticMeshLodUploader::FollowSource(
		ecs::Store &store,
		Renderer &renderer,
		const core::Name &base,
		const scene::EditableMesh &mesh,
		const scene::EditableMeshFit *fit,
		core::Name owner,
		size_t &patched
	) {
		Scope *const scope = FindScope(store.Identity(), owner);
		if (scope == nullptr) return true;
		const auto held = scope->Sources.find(base.Id());
		// No level was ever asked for, or one is being built and reads the
		// current streams when it completes.
		if (held == scope->Sources.end() || held->second.Next ||
			RunningFor(scope->World, owner, base) != nullptr ||
			std::ranges::any_of(scope->Offers, [&](const auto &offer) { return offer.first == base; }))
			return true;
		const Source *const source = &held->second;
		if (!source->UsesProvidedMesh || source->Levels.size() != source->Artifacts.size()) return false;
		std::vector<float> positions;
		std::vector<float> normals;
		std::vector<float> texCoords;
		const auto box = BoxOf(mesh, fit);
		for (const Followed &level : source->Levels) {
			if (!BlendLevel(*level.Sources, RowVertices{mesh}, positions, normals, texCoords)) return false;
			MeshVertexPatch patch;
			patch.Count = static_cast<uint32_t>(level.Sources->Count());
			patch.Positions = positions;
			patch.Normals = normals;
			patch.TexCoords = texCoords;
			patch.Fit = box;
			if (!renderer.PatchMesh(level.Name, patch, owner)) return false;
			patched++;
		}
		return true;
	}

	const AutomaticMeshLodUploader::Wish *
	AutomaticMeshLodUploader::WishFor(const Scope &scope, core::Name base) {
		const auto found = std::ranges::lower_bound(scope.Wishes, base, BY_NAME, &Wish::Base);
		return found != scope.Wishes.end() && found->Base == base ? &*found : nullptr;
	}

	void AutomaticMeshLodUploader::ReadWishes(ecs::Store &store, Scope &scope, bool includeEditable) {
		if (scope.Read == Calls) return;
		scope.Read = Calls;
		scope.Wishes.clear();
		// Most parts of one mesh have one policy, and a level's name costs more than the
		// look whether it was asked for already.
		struct Asked {
			size_t Wish = 0;
			scene::LODAuto Policy;
		};
		std::unordered_map<uint32_t, Asked> asked;
		const auto same = [](const scene::LODAuto &left, const scene::LODAuto &right) {
			return left.Strategy == right.Strategy && left.Levels == right.Levels &&
				   std::ranges::equal(left.Ratios, right.Ratios) &&
				   std::ranges::equal(left.Meshes, right.Meshes);
		};
		scene::EachAutomaticLod(
			store, [&](ecs::Entity, const scene::Visual &visual, const scene::LODAuto &automatic) {
				if (!visual.Mesh.IsValid()) return;
				const auto [entry, added] = asked.try_emplace(visual.Mesh.Id());
				if (!added && same(entry->second.Policy, automatic)) return;
				entry->second.Policy = automatic;
				if (added) {
					entry->second.Wish = scope.Wishes.size();
					scope.Wishes.push_back({visual.Mesh, {}});
				}
				if (automatic.Strategy != scene::LodStrategy::Decimated &&
					automatic.Strategy != scene::LodStrategy::Reduced)
					return;
				const uint8_t levels =
					static_cast<uint8_t>(std::clamp<size_t>(automatic.Levels, 1, scene::LOD_LEVELS));
				for (size_t slot = 0; slot < scene::LOD_LEVELS - 1; slot++) {
					const uint8_t level = static_cast<uint8_t>(slot + 1);
					if (level >= levels || automatic.Meshes[slot].IsValid()) continue;
					const core::Name name = scene::AutoMeshLodArtifactName(
						visual.Mesh, level, automatic.Ratios[slot], automatic.Strategy
					);
					if (name.IsValid())
						scope.Wishes[entry->second.Wish].Levels.push_back(
							{name, automatic.Ratios[slot], automatic.Strategy}
						);
				}
			}
		);
		if (!includeEditable)
			std::erase_if(scope.Wishes, [](const Wish &wish) { return IsEditableName(wish.Base); });
		for (Wish &wish : scope.Wishes) {
			std::ranges::sort(wish.Levels, BY_NAME, &Request::Name);
			const auto twice = std::ranges::unique(wish.Levels, {}, &Request::Name);
			wish.Levels.erase(twice.begin(), twice.end());
		}
		std::ranges::sort(scope.Wishes, BY_NAME, &Wish::Base);
	}

	std::vector<AutomaticMeshLodUploader::Level> AutomaticMeshLodUploader::Build::Run() const {
		const assets::MeshDecimationCancelToken cancel(Work.CancelFlag());
		std::shared_ptr<const assets::MeshData> mesh = From->Mesh;
		if (mesh == nullptr && From->Row)
			mesh = std::make_shared<const assets::MeshData>(BuildMeshData(
				From->Row->Mesh,
				From->Row->Fit ? &*From->Row->Fit : nullptr,
				From->Row->Morphs ? &*From->Row->Morphs : nullptr
			));
		std::vector<Level> levels;
		if (mesh == nullptr || !mesh->IsValid()) return levels;
		for (size_t slot = 0; slot < Requests.size(); slot++) {
			if (cancel.StopRequested()) return {};
			const Request &request = Requests[slot];
			Level level;
			level.Slot = slot;
			auto sources = std::make_shared<assets::MeshVertexSources>();
			const assets::MeshReductionOptions options{
				From->Welds.Read(), From->Editable ? sources.get() : nullptr
			};
			const bool built = assets::ReduceMesh(
				*mesh,
				request.Ratio,
				level.Data,
				request.Strategy == scene::LodStrategy::Reduced ? assets::MeshReduction::SurfaceArea
																: assets::MeshReduction::Decimation,
				cancel,
				options
			);
			if (cancel.StopRequested()) return {};
			if (!built) continue;
			// Through the blend that follows later stream edits, so the first of them
			// moves nothing it did not change.
			if (From->Editable && !From->Packed && !level.Data.Vertices.empty() &&
				sources->Count() == level.Data.Vertices.size() &&
				Reblend(level.Data, *sources, ConvertedVertices{*mesh})) {
				level.Data.Minimum = mesh->Minimum;
				level.Data.Maximum = mesh->Maximum;
			}
			level.Derived = DeriveMesh(level.Data);
			level.Sources = std::move(sources);
			levels.push_back(std::move(level));
		}
		return levels;
	}

	AutomaticMeshLodUploader::Job *
	AutomaticMeshLodUploader::RunningFor(uint64_t world, core::Name owner, core::Name base) {
		const auto found = std::ranges::find_if(Running, [&](const auto &job) {
			return !job->Cancelled && job->World == world && job->Owner == owner && job->Base == base;
		});
		return found == Running.end() ? nullptr : found->get();
	}

	void AutomaticMeshLodUploader::Cancel(Job &job) {
		if (std::exchange(job.Cancelled, true)) return;
		// Another world may still wait for the same ladder.
		if (--job.Work->Waiting == 0) job.Work->Work.Cancel();
	}

	void AutomaticMeshLodUploader::Cancel(uint64_t world, core::Name owner, core::Name base) {
		if (Job *running = RunningFor(world, owner, base)) Cancel(*running);
	}

	void AutomaticMeshLodUploader::StartQueued() {
		// Reductions are long and leave most background workers to what the next frame
		// waits for. Without workers the owner's own thread runs them, one at a time.
		const size_t together = parallel::Jobs::WorkerCount() == 0 ? 1 : 3;
		constexpr size_t RECENT = 16;
		constexpr uint64_t FORGOTTEN = 1200;
		while (Running.size() < together) {
			Scope *nextScope = nullptr;
			Source *nextSource = nullptr;
			for (Scope &scope : Scopes)
				for (auto &[_, source] : scope.Sources)
					if (source.Next &&
						(nextSource == nullptr || source.Next->Ticket < nextSource->Next->Ticket)) {
						nextScope = &scope;
						nextSource = &source;
					}
			if (nextSource == nullptr) break;
			const std::unique_ptr<Queued> queued = std::move(nextSource->Next);
			auto job = std::make_unique<Job>();
			job->World = nextScope->World;
			job->Owner = nextScope->Owner;
			job->Base = nextSource->Base;
			job->Generation = queued->Generation;
			job->SourceRevision = queued->SourceRevision;
			// The names differ from world to world, and the levels do not.
			const auto twin = std::ranges::find_if(Recent, [&](const auto &build) {
				return queued->From->Mesh != nullptr && build->From->Mesh == queued->From->Mesh &&
					   build->From->Editable == queued->From->Editable &&
					   build->From->Packed == queued->From->Packed && !build->Work.CancelFlag().load() &&
					   std::ranges::equal(
						   build->Requests,
						   nextSource->Requested,
						   [](const Request &left, const Request &right) {
							   return left.Ratio == right.Ratio && left.Strategy == right.Strategy;
						   }
					   );
			});
			if (twin != Recent.end()) {
				job->Work = *twin;
			} else {
				auto build = std::make_shared<Build>();
				build->From = queued->From;
				build->Requests = nextSource->Requested;
				build->Levels =
					build->Work.Start("render.mesh-lod.build", [made = build.get()] { return made->Run(); });
				++Builds;
				job->Work = build;
				// Any other source is copied anew each time and has no twin.
				if (Scopes.size() > 1 && build->From->Editable && build->From->Mesh != nullptr)
					Recent.push_back(std::move(build));
			}
			job->Work->Waiting++;
			job->Work->Used = Calls;
			Running.push_back(std::move(job));
		}
		std::erase_if(Recent, [&](const auto &build) { return Calls - build->Used > FORGOTTEN; });
		if (Recent.size() > RECENT)
			Recent.erase(Recent.begin(), Recent.end() - static_cast<ptrdiff_t>(RECENT));
	}

	size_t AutomaticMeshLodUploader::Collect(ecs::Store &store, Renderer &renderer, bool includeEditable) {
		// How much of finished ladders goes in at once. One always does.
		constexpr size_t BYTES = size_t{4} << 20;
		for (auto &job : Running) {
			job->Work->Work.Poll();
			if (job->Work->Levels.Ready()) Completed.push_back(std::move(job));
		}
		std::erase(Running, nullptr);
		StartQueued();

		size_t uploaded = 0;
		size_t bytes = 0;
		while (bytes < BYTES) {
			const auto completed = std::ranges::find_if(Completed, [&](const auto &job) {
				return job->World == store.Identity();
			});
			if (completed == Completed.end()) break;
			const std::unique_ptr<Job> job = std::move(*completed);
			Completed.erase(completed);
			if (!job->Cancelled) uploaded += Publish(store, renderer, *job, includeEditable, bytes);
		}
		return uploaded;
	}

	size_t AutomaticMeshLodUploader::Publish(
		ecs::Store &store, Renderer &renderer, const Job &job, bool includeEditable, size_t &bytes
	) {
		Scope *const scope = FindScope(job.World, job.Owner);
		if (scope == nullptr) return 0;
		const auto held = scope->Sources.find(job.Base.Id());
		if (held == scope->Sources.end() || held->second.Generation != job.Generation) return 0;
		Source &source = held->second;
		ReadWishes(store, *scope, includeEditable);
		const Wish *const wish = WishFor(*scope, source.Base);
		if ((wish != nullptr ? wish->Levels : std::vector<Request>{}) != source.Requested) {
			source.Changed = true;
			return 0;
		}
		if (!source.UsesProvidedMesh) {
			uint64_t currentRevision = 0;
			if (!SourceRevision(renderer, source, job.Owner, currentRevision) ||
				currentRevision != job.SourceRevision) {
				source.Changed = true;
				return 0;
			}
		}
		ENGINE_PROFILE_CAT("mesh levels", core::ProfileCategory::Assets);
		ENGINE_DELTA("render.meshes.levels.take");

		// A build that failed leaves no levels, and its source asks again.
		static const std::vector<Level> none;
		const bool failed = job.Work->Levels.Failed();
		const std::vector<Level> &result = failed ? none : job.Work->Levels.Value();
		std::vector<core::Name> released;
		for (const core::Name name : source.Artifacts)
			if (std::ranges::find(source.Requested, name, &Request::Name) == source.Requested.end())
				released.push_back(name);
		source.Artifacts.clear();
		source.Levels.clear();
		ReleaseArtifacts(store, renderer, job.Owner, released);

		// Stream edits since the build was queued only moved vertices, so the levels take
		// the current streams through their blends before upload. After any other edit the
		// mesh on the device is still the one the levels are of.
		const Input &from = *job.Work->From;
		const scene::EditableMesh *moved = nullptr;
		const scene::EditableMeshFit *fit = nullptr;
		if (uint64_t entity = 0; from.Editable && scene::EditableMeshInstanceOf(source.Base, entity)) {
			moved = store.Get<scene::EditableMesh>(ecs::Entity(entity));
			fit = store.Get<scene::EditableMeshFit>(ecs::Entity(entity));
			if (moved != nullptr &&
				(moved->Packing.Enabled() ||
				 (from.Revision != 0 && !moved->StreamChanges.Covers(from.Revision, moved->Revision))))
				moved = nullptr;
		}
		size_t uploaded = 0;
		bool following = from.Editable;
		bool refused = false;
		for (const Level &level : result) {
			const core::Name name = source.Requested[level.Slot].Name;
			const bool blended = !level.Data.Vertices.empty() && level.Sources != nullptr &&
								 level.Sources->Count() == level.Data.Vertices.size();
			bool accepted = false;
			if (moved != nullptr && blended) {
				assets::MeshData current = level.Data;
				if (Reblend(current, *level.Sources, RowVertices{*moved}))
					std::tie(current.Minimum, current.Maximum) = BoxOf(*moved, fit);
				accepted = renderer.AddMesh(name, current, job.Owner);
			} else {
				accepted = AddDerivedMesh(renderer, name, level.Data, level.Derived, job.Owner);
			}
			if (!accepted) {
				refused = true;
				continue;
			}
			scene::RecordMesh(store, name, static_cast<uint32_t>(level.Data.Indices.size() / 3));
			source.Artifacts.push_back(name);
			following = following && blended;
			if (following) source.Levels.push_back({name, level.Sources});
			bytes += level.Data.Vertices.size() * sizeof(assets::MeshVertex) +
					 level.Data.Indices.size() * sizeof(uint32_t);
			uploaded++;
		}
		if (!following) source.Levels.clear();
		// A level this mesh cannot have is not asked for again. One the renderer had no
		// room for is, after a while.
		constexpr uint64_t SHORTEST = 64, LONGEST = 4096;
		source.Changed = failed || refused;
		source.Backoff = source.Changed ? std::clamp(source.Backoff * 2, SHORTEST, LONGEST) : 0;
		source.RetryAt = Calls + source.Backoff;
		source.SourceRevision = job.SourceRevision;
		return uploaded;
	}

	size_t AutomaticMeshLodUploader::Refresh(
		ecs::Store &store, Renderer &renderer, core::Name owner, bool includeEditable
	) {
		++Calls;
		Scope &scope = ScopeOf(store.Identity(), owner);
		size_t uploaded = Collect(store, renderer, includeEditable);
		ReadWishes(store, scope, includeEditable);

		std::vector<core::Name> released;
		std::erase_if(scope.Sources, [&](const auto &held) {
			const Source &source = held.second;
			if (WishFor(scope, source.Base) != nullptr) return false;
			Cancel(scope.World, owner, source.Base);
			released.insert(released.end(), source.Artifacts.begin(), source.Artifacts.end());
			return true;
		});
		ReleaseArtifacts(store, renderer, owner, released);

		// The last offer of a mesh is its present shape.
		std::unordered_map<uint32_t, std::shared_ptr<const Input>> offered;
		for (auto &[base, input] : std::exchange(scope.Offers, {}))
			offered[base.Id()] = std::move(input);
		for (const Wish &wish : scope.Wishes) {
			Source &source = scope.Sources[wish.Base.Id()];
			if (!source.Base.IsValid()) {
				source.Base = wish.Base;
				source.Editable = IsEditableName(wish.Base);
			}
			const auto offer = offered.find(wish.Base.Id());
			uploaded += RefreshStored(
				store,
				renderer,
				source,
				wish.Levels,
				owner,
				offer != offered.end() ? std::move(offer->second) : nullptr
			);
		}
		return uploaded;
	}

	// What the levels of a source are built from now, or null when there is no such mesh
	// or it cannot be copied.
	std::shared_ptr<const AutomaticMeshLodUploader::Input> AutomaticMeshLodUploader::InputOf(
		ecs::Store &store, Renderer &renderer, const Source &source, core::Name owner
	) {
		auto input = std::make_shared<Input>();
		if (source.Editable) {
			uint64_t instance = 0;
			if (!scene::EditableMeshInstanceOf(source.Base, instance)) return nullptr;
			const ecs::Entity entity(instance);
			const auto *mesh = store.Get<scene::EditableMesh>(entity);
			if (mesh == nullptr) return nullptr;
			input->Row = EditableSourceOf(store, entity, *mesh);
			input->Welds = mesh->Welds;
			input->Triangles = static_cast<uint32_t>(mesh->Indices.size() / 3);
			input->Revision = mesh->Revision;
			input->Editable = true;
			input->Packed = mesh->Packing.Enabled();
			return input;
		}
		auto mesh = std::make_shared<assets::MeshData>();
		assets::BuiltinMesh builtin;
		if (assets::BuiltinFromName(source.Base.Text(), builtin))
			*mesh = assets::MakeBuiltin(builtin);
		else if (renderer.CopyMesh(source.Base, *mesh, 16 * 1024 * 1024, 48 * 1024 * 1024, owner) !=
				 MeshCopyStatus::Copied)
			return nullptr;
		input->Triangles = static_cast<uint32_t>(mesh->Indices.size() / 3);
		input->Mesh = std::move(mesh);
		return input;
	}

	bool AutomaticMeshLodUploader::SourceRevision(
		Renderer &renderer, const Source &source, core::Name owner, uint64_t &out
	) {
		assets::BuiltinMesh builtin;
		out = assets::BuiltinFromName(source.Base.Text(), builtin)
				  ? 1
				  : renderer.MeshRevision(source.Base, owner);
		return out != 0;
	}

	void AutomaticMeshLodUploader::InvalidateSource(
		ecs::Store &store, Renderer &renderer, Source &source, core::Name owner
	) {
		++source.Generation;
		Cancel(store.Identity(), owner, source.Base);
		source.Next.reset();
		const std::vector<core::Name> released = std::move(source.Artifacts);
		source.Artifacts.clear();
		source.Levels.clear();
		ReleaseArtifacts(store, renderer, owner, released);
	}

	// Queues a build when the source or what is asked of it changed.
	//
	// @param input Its new shape, or null when nobody handed one over.
	size_t AutomaticMeshLodUploader::RefreshStored(
		ecs::Store &store,
		Renderer &renderer,
		Source &source,
		const std::vector<Request> &wanted,
		core::Name owner,
		std::shared_ptr<const Input> input
	) {
		if (wanted.empty()) {
			InvalidateSource(store, renderer, source, owner);
			source.Requested.clear();
			source.Changed = false;
			return 0;
		}
		if (input == nullptr && source.Requested == wanted && (!source.Changed || Calls < source.RetryAt)) {
			if (source.UsesProvidedMesh) return 0;
			uint64_t revision = 0;
			if (SourceRevision(renderer, source, owner, revision) && source.SourceRevision == revision)
				return 0;
			if (revision == 0) {
				InvalidateSource(store, renderer, source, owner);
				source.Requested.clear();
				return 0;
			}
			// A base replacement changes only this source's revision. Its old
			// ladder is retired before a worker builds from the new source bytes.
		}
		const bool provided = input != nullptr || source.Editable;
		if (input == nullptr) {
			// An editable mesh that is not on the device yet comes with its first upload.
			if (source.Editable && renderer.MeshRevision(source.Base, owner) == 0) return 0;
			input = InputOf(store, renderer, source, owner);
		}
		if (input == nullptr) {
			// A source that cannot be copied must not leave its prior ladder drawn.
			// Keeping Changed true retries transient admission failures next refresh.
			InvalidateSource(store, renderer, source, owner);
			source.Requested.clear();
			source.Changed = true;
			return 0;
		}
		// Rebuilds replace source-derived bytes, never leave an old ladder visible
		// until the worker finishes. This also frees requests removed by a property edit.
		InvalidateSource(store, renderer, source, owner);
		scene::RecordMesh(store, source.Base, input->Triangles);
		source.Requested = wanted;
		source.UsesProvidedMesh = provided;
		source.SourceRevision = 0;
		if (provided)
			source.SourceRevision = source.Generation;
		else
			(void)SourceRevision(renderer, source, owner, source.SourceRevision);
		source.Changed = false;
		source.Next = std::make_unique<Queued>(
			Queued{++NextTicket, source.Generation, source.SourceRevision, std::move(input)}
		);
		return 0;
	}

	bool AutomaticMeshLodUploader::RetainsArtifact(core::Name owner, core::Name artifact) const {
		return std::any_of(Scopes.begin(), Scopes.end(), [&](const Scope &scope) {
			if (scope.Owner != owner) return false;
			return std::ranges::any_of(scope.Sources, [&](const auto &held) {
				return std::ranges::binary_search(held.second.Artifacts, artifact, BY_NAME);
			});
		});
	}

	bool
	AutomaticMeshLodUploader::RetainsArtifact(uint64_t world, core::Name owner, core::Name artifact) const {
		return std::any_of(Scopes.begin(), Scopes.end(), [&](const Scope &scope) {
			if (scope.World != world || scope.Owner != owner) return false;
			return std::ranges::any_of(scope.Sources, [&](const auto &held) {
				return std::ranges::binary_search(held.second.Artifacts, artifact, BY_NAME);
			});
		});
	}

	void AutomaticMeshLodUploader::ReleaseArtifacts(
		ecs::Store &store, Renderer &renderer, core::Name owner, std::span<const core::Name> artifacts
	) {
		for (const core::Name &artifact : artifacts) {
			if (!RetainsArtifact(owner, artifact)) (void)renderer.DropMesh(artifact, owner);
			if (!RetainsArtifact(store.Identity(), owner, artifact)) (void)scene::ForgetMesh(store, artifact);
		}
	}

	void AutomaticMeshLodUploader::ForgetWorld(uint64_t identity) {
		for (const auto &job : Running)
			if (job->World == identity) Cancel(*job);
		std::erase_if(Completed, [identity](const auto &job) { return job->World == identity; });
		std::erase_if(Scopes, [identity](const Scope &scope) { return scope.World == identity; });
	}

	void AutomaticMeshLodUploader::ForgetOwner(core::Name owner) {
		for (const auto &job : Running)
			if (job->Owner == owner) Cancel(*job);
		std::erase_if(Completed, [owner](const auto &job) { return job->Owner == owner; });
		std::erase_if(Scopes, [owner](const Scope &scope) { return scope.Owner == owner; });
	}

	size_t PublishAutomaticMeshLods(
		world::Universe &universe,
		Renderer &renderer,
		std::span<const core::Name> owners,
		std::span<const AutomaticMeshLodArtifact> artifacts
	) {
		size_t published = 0;
		for (const AutomaticMeshLodArtifact &artifact : artifacts) {
			const MeshDerived derived = DeriveMesh(artifact.Data);
			bool uploaded = false;
			for (const core::Name owner : owners) {
				uploaded = AddDerivedMesh(renderer, artifact.Name, artifact.Data, derived, owner) || uploaded;
			}
			if (!uploaded) continue;
			published++;
			const uint32_t triangles = static_cast<uint32_t>(artifact.Data.Indices.size() / 3);
			for (const world::WorldId id : artifact.Worlds) {
				universe.Enter(id, [&](ecs::Store &store) {
					scene::RecordMesh(store, artifact.Name, triangles);
				});
			}
		}
		return published;
	}
}
