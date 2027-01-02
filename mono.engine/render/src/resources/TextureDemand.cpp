// How much of each texture the views of a frame can show: the asking half of mip
// residency, which `TextureTable::UpdateStreaming` answers.

#include "RendererState.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>
#include <vector>

namespace engine::render {
	namespace {
		// How many frames ahead of a moving camera detail is asked for. Half a second at sixty.
		constexpr float LOOKAHEAD_FRAMES = 30;
		// A step longer than this many of the last ones, and than this many units, is a jump. The
		// step after a jump is measured against it, so steady flight at any speed is no jump.
		constexpr float JUMP_STEPS = 16, JUMP_UNITS = 8;
		// An authored shader may lay a texture its own way, so one is taken to stretch
		// over this many units at least.
		constexpr float AUTHORED_SPAN = 4;
		// What detail out of the picture, and detail the camera is on its way to, is worth
		// beside detail in the picture, and how much coarser detail out of the picture may be.
		constexpr float UNSEEN_WORTH = 0.25f, AHEAD_WORTH = 0.5f, UNSEEN_COARSER = 4;
		constexpr float NEAREST = 0.05f;
		// Rows one thread reads at a time. A row is near a microsecond, so few are worth sharing.
		constexpr size_t READ_GRAIN = 256;

		// One place the scene is drawn from.
		struct Eye {
			core::Vector3 Position, Forward, Right, Up;
			// Pixels one unit covers at distance one, or at any distance when flat.
			float Focal = 1;
			// Half the picture's width and height at depth one, and the cosine to its corner.
			// A flat picture is not culled.
			float Across = 1, Down = 1, Cosine = 0;
			bool Flat = false;
			// How far it will move from `Position` soon.
			core::Vector3 Sweep{};
		};

		float Length(const core::Vector3 &vector) {
			return std::sqrt(vector.X * vector.X + vector.Y * vector.Y + vector.Z * vector.Z);
		}

		Eye EyeOf(const core::CFrame &frame, const glm::mat4 &projection, uint32_t height) {
			Eye eye{
				.Position = frame.Position,
				.Forward = frame.LookVector(),
				.Right = frame.RightVector(),
				.Up = frame.UpVector(),
			};
			const float down = std::max(std::abs(projection[1][1]), 1e-4f);
			const float across = std::max(std::abs(projection[0][0]), 1e-4f);
			eye.Focal = down * float(height) * 0.5f;
			eye.Flat = projection[2][3] == 0;
			// The far corner of an off-centre picture is the one that counts.
			eye.Across = (1 + std::abs(projection[2][0])) / across;
			eye.Down = (1 + std::abs(projection[2][1])) / down;
			eye.Cosine = 1 / std::sqrt(1 + eye.Across * eye.Across + eye.Down * eye.Down);
			return eye;
		}

		float Dot(const core::Vector3 &a, const core::Vector3 &b) {
			return a.X * b.X + a.Y * b.Y + a.Z * b.Z;
		}

		// An instance's box with its axes in the world, so a test against an eye is dot products.
		struct Box {
			core::Vector3 Centre, Half;
			std::array<core::Vector3, 3> Axes;

			explicit Box(const scene::DrawInstance &instance)
				: Centre(instance.Frame.Position), Half(instance.HalfExtent),
				  Axes{instance.Frame.RightVector(), instance.Frame.UpVector(), instance.Frame.LookVector()} {
			}

			// Half the box's length along a direction.
			float Reach(const core::Vector3 &axis) const {
				return std::abs(Dot(axis, Axes[0])) * Half.X + std::abs(Dot(axis, Axes[1])) * Half.Y +
					   std::abs(Dot(axis, Axes[2])) * Half.Z;
			}
			// Distance from its middle plus `offset` to the box.
			float Distance(const core::Vector3 &offset) const {
				return Length(
					{std::max(std::abs(Dot(offset, Axes[0])) - Half.X, 0.0f),
					 std::max(std::abs(Dot(offset, Axes[1])) - Half.Y, 0.0f),
					 std::max(std::abs(Dot(offset, Axes[2])) - Half.Z, 0.0f)}
				);
			}
		};

		// Half a box's length along each axis of an eye.
		struct Span {
			float Deep = 0, Wide = 0, Tall = 0;
		};

		// How a box lies in an eye's picture from a point on its way.
		struct Placed {
			// The least depth at which any of it shows, or for one out of the picture its distance.
			float Depth = 1;
			bool Seen = true;
		};

		Placed Place(const Box &box, const Span &span, const Eye &eye, const core::Vector3 &from) {
			// A flat picture is the same size at any depth.
			if (eye.Flat) return {};
			const core::Vector3 offset = box.Centre - from;
			const float ahead = Dot(offset, eye.Forward);
			// A box to the side shows only from the depth at which the picture is wide enough.
			const float enters = std::max(
				(std::abs(Dot(offset, eye.Right)) - span.Wide) / eye.Across,
				(std::abs(Dot(offset, eye.Up)) - span.Tall) / eye.Down
			);
			const bool seen = ahead + span.Deep > std::max(enters, 0.0f);
			const float depth = std::max({ahead - span.Deep, enters, NEAREST});
			return {.Depth = seen ? depth : std::max(depth, box.Distance(offset) * eye.Cosine), .Seen = seen};
		}

		// World units for one mesh unit along the middle axis of the part's box. A flat mesh
		// has nothing to say about its missing axis.
		float ScaleOf(const core::Vector3 &half, const core::Vector3 &extent) {
			std::array<float, 3> scales{};
			size_t count = 0;
			for (const auto &[to, from] :
				 {std::pair{half.X, extent.X}, std::pair{half.Y, extent.Y}, std::pair{half.Z, extent.Z}})
				if (from > 1e-6f && to > 0) scales[count++] = to / from;
			const auto &[a, b, c] = scales;
			if (count == 3) return std::max(std::min(a, b), std::min(std::max(a, b), c));
			return count == 2 ? std::min(a, b) : count == 1 ? a : 1.0f;
		}

		// What the eyes make of one instance.
		struct Sight {
			// World units under one pixel where it is nearest, now and on the way ahead.
			float UnitsPerPixel = 1e30f, SoonUnitsPerPixel = 1e30f;
			// Pixels across at best, less for one no eye sees yet.
			float Worth = 0;
		};

		Sight Look(const scene::DrawInstance &instance, std::span<const Eye> eyes) {
			const Box box(instance);
			const float radius = Length(box.Half);
			Sight sight;
			for (const Eye &eye : eyes) {
				const Span span{box.Reach(eye.Forward), box.Reach(eye.Right), box.Reach(eye.Up)};
				const auto weigh = [&](const Placed &placed, float worth, float &finest) {
					// A picture magnifies by depth, not distance, so things near its edge show larger.
					const float units = placed.Depth / eye.Focal;
					finest = std::min(finest, placed.Seen ? units : units * UNSEEN_COARSER);
					sight.Worth = std::max(
						sight.Worth, 2 * radius / units * (placed.Seen ? 1.0f : UNSEEN_WORTH) * worth
					);
				};
				const Placed now = Place(box, span, eye, eye.Position);
				weigh(now, 1, sight.UnitsPerPixel);
				const float way = Dot(eye.Sweep, eye.Sweep);
				if (way <= 0) continue;
				// Where on its way the eye passes the box. The box may leave the picture before
				// then, and shows largest just as it does.
				const float when = std::clamp(Dot(box.Centre - eye.Position, eye.Sweep) / way, 0.0f, 1.0f);
				Placed soon = Place(box, span, eye, eye.Position + eye.Sweep * when);
				soon.Seen = soon.Seen || now.Seen;
				// What it passes next goes before what it passes last.
				weigh(soon, AHEAD_WORTH * (1.0f - 0.9f * when), sight.SoonUnitsPerPixel);
			}
			return sight;
		}
	}

	namespace {
		// A row for each mesh of a view's groups and each eye, where a point of the group could
		// stand nearest to it. Thousands of points ask for no more than that one.
		void NearestPoints(
			const View &view, const std::vector<Eye> &eyes, std::vector<scene::DrawInstance> &rows
		) {
			for (const InstanceGroupView &group : view.Groups)
				for (const InstanceMeshView &mesh : group.Meshes) {
					scene::DrawInstance row = mesh.Look;
					row.HalfExtent = row.HalfExtent *
									 (group.LargestScale * std::max(mesh.MaximumScale, mesh.MinimumScale));
					const float before = 2.0f * Length(row.HalfExtent);
					for (const Eye &eye : eyes) {
						const core::Vector3 wanted =
							group.Frame.PointToObjectSpace(eye.Position + eye.Forward * before);
						const auto within = [](float at, float low, float high) {
							return std::min(std::max(at, low), high);
						};
						const core::AABB &box = group.Bounds;
						row.Frame = core::CFrame(group.Frame.PointToWorldSpace(
							{within(wanted.X, box.Minimum.X, box.Maximum.X),
							 within(wanted.Y, box.Minimum.Y, box.Maximum.Y),
							 within(wanted.Z, box.Minimum.Z, box.Maximum.Z)}
						));
						rows.push_back(row);
					}
				}
		}
	}

	void Renderer::Impl::RequestTextureDetail(std::span<const View> views) {
		if (!Textures.Streaming()) return;
		ENGINE_PROFILE_CAT("texture demand", core::ProfileCategory::Assets);
		const uint64_t frame = ++DemandFrame;
		std::vector<Eye> eyes;
		std::vector<uint64_t> basis, content;
		size_t rowsRead = 0, rowsNamed = 0;
		// Ranges of rows are read at once, each into its own list, and asked for in order.
		std::vector<std::vector<DetailAsk>> asks;
		std::vector<std::vector<DetailSheet>> found;
		std::mutex tileSets;
		std::vector<scene::DrawInstance> nearest;
		for (const View &view : views) {
			if (view.Target == nullptr || view.Target->Height == 0) continue;
			eyes.clear();
			basis.clear();
			const auto look = [&](const core::CFrame &frame, const glm::mat4 &projection, uint32_t height) {
				eyes.push_back(EyeOf(frame, projection, height));
				const auto note = [&](const float *values, size_t count) {
					for (size_t index = 0; index < count; ++index)
						basis.push_back(std::bit_cast<uint32_t>(values[index]));
				};
				for (const core::Vector3 &axis :
					 {frame.Position, frame.LookVector(), frame.RightVector(), frame.UpVector()})
					note(std::array{axis.X, axis.Y, axis.Z}.data(), 3);
				note(&projection[0][0], 16);
				basis.push_back(height);
			};
			const float aspect = float(std::max(view.Target->Width, 1u)) / float(view.Target->Height);
			const glm::mat4 projection =
				view.Projection ? *view.Projection
								: scene::ResolveCamera(view.CameraFrame, view.Camera, aspect).Projection;
			look(view.CameraFrame, projection, view.Target->Height);
			for (const SurfaceView &surface : view.Surfaces)
				look(surface.Frame, surface.Projection, surface.Height);

			// Where this camera will be soon, from how far it came since it was last drawn.
			const uint64_t camera = std::hash<std::string>{}(view.CameraTemporalId) ^
									(view.World * 0x9E3779B97F4A7C15ull) ^ (uint64_t(view.Slot) << 1);
			EyeTrack &track = EyeTracks[camera];
			const core::Vector3 step = view.CameraFrame.Position - track.Position;
			const float moved = Length(step);
			const bool jumped =
				track.Frame == 0 || view.CameraCut || moved > std::max(track.Speed * JUMP_STEPS, JUMP_UNITS);
			track.Position = view.CameraFrame.Position;
			track.Speed = track.Frame == 0 || view.CameraCut ? 0.0f : moved;
			track.Frame = frame;
			track.World = view.World;
			track.WorldName = view.WorldName;
			const bool sweeps = !jumped && moved > 1e-4f;
			if (sweeps) eyes.front().Sweep = step * LOOKAHEAD_FRAMES;

			// The same rows seen from the same places ask for the same, so nothing is read again.
			// A revision of zero says that nobody knows whether the rows are the same.
			content.clear();
			if (view.InstanceRevision != 0) {
				const auto rows = reinterpret_cast<uintptr_t>(view.Instances.data());
				content = {
					uint64_t(rows),
					view.Instances.size(),
					view.InstanceRevision,
					ResourceEpoch,
					Textures.TimingRevision(),
					view.WorldName.Id(),
					view.ContentOwner.Id()
				};
				for (const auto &foreign : view.ForeignContentOwners)
					content.insert(content.end(), {foreign.World.Id(), foreign.Owner.Id()});
			}
			const bool still = !sweeps && !content.empty();
			if (still) {
				basis.insert(basis.end(), content.begin(), content.end());
				for (const InstanceGroupView &group : view.Groups) {
					basis.insert(basis.end(), {group.Source.Id, group.Revision});
					const core::Vector3 &at = group.Frame.Position;
					const glm::quat turn = group.Frame.Rotation();
					for (const float value : {at.X, at.Y, at.Z, turn.x, turn.y, turn.z, turn.w})
						basis.push_back(std::bit_cast<uint32_t>(value));
				}
				if (const auto known = std::ranges::find(track.Answers, basis, &EyeTrack::Answer::Basis);
					known != track.Answers.end()) {
					for (const DetailAsk &ask : known->Asks)
						Textures.RequestDetail(ask.Texture, ask.Texels, ask.Worth, ask.Soon);
					continue;
				}
			}
			nearest.clear();
			{
				ENGINE_PROFILE_CAT("texture demand.points", core::ProfileCategory::Assets);
				NearestPoints(view, eyes, nearest);
			}

			struct Worn {
				TextureTable::StreamHandle Texture;
				const MeshEntry *On;
				float Uv;
			};
			const auto tilesOf = [&](core::Name name) -> const std::vector<scene::UdimTile> & {
				// The parse is kept, so the first to meet a set adds to a shared table.
				const std::scoped_lock hold(tileSets);
				return TileSetOf(name);
			};
			// Lists what an instance wears, each with how much of it one world unit covers.
			const auto listSheets = [&](const scene::DrawInstance &instance,
										uint32_t row,
										std::vector<Worn> &worn,
										std::vector<DetailSheet> &sheetsWorn) {
				const std::array names{
					instance.Texture,
					instance.NormalMap,
					instance.RoughnessMap,
					instance.OcclusionMap,
					instance.HeightMap,
					instance.MetalnessMap,
					instance.EmissiveMap,
					instance.PackedPbrMap,
					instance.MaterialTexture0,
					instance.MaterialTexture1,
					instance.ScatterMap,
				};
				const core::Name owner = view.ContentOwnerOf(instance.SourceWorld);
				const MeshEntry &mesh = Meshes.Resolve(instance.Mesh, MeshContentOwner(instance.Mesh, owner));
				const bool named =
					std::any_of(names.begin(), names.end(), [](core::Name name) { return name.IsValid(); });
				// The mesh's own sheets show where the instance names none.
				const bool sheets = !instance.Texture.IsValid() && !mesh.Textures.empty();
				const bool levels = !instance.Texture.IsValid() && instance.LodLevels > 1;
				// Most rows of a busy scene name no texture; they stop here.
				if (!named && !sheets && !levels && !instance.LodBillboard.IsValid()) return;

				// What it wears that streams, each with the mesh it lies on and that mesh's density.
				// One that is not known lies once across.
				worn.clear();
				const auto wear = [&](core::Name name, const MeshEntry *on, float uv) {
					// Layer sets are drawn into arrays at full size, so what they read asks for itself.
					if (!name.IsValid() || scene::IsLayerSet(name.Text())) return;
					const auto one = [&](const core::Name &texture) {
						auto handle = Textures.StreamOf(texture, owner);
						if (!handle && owner.IsValid()) handle = Textures.StreamOf(texture, {});
						if (handle) worn.push_back({handle, on, uv});
					};
					if (!scene::IsTileSet(name.Text())) return one(name);
					for (const auto &tile : tilesOf(name))
						one(tile.Texture);
				};
				if (named)
					for (const core::Name &name : names)
						wear(name, &mesh, mesh.UvDensity);
				const auto wearSheets = [&](const MeshEntry &on) {
					for (size_t run = 0; run < on.Textures.size(); ++run)
						wear(on.Textures[run], &on, on.RunUvDensity[run]);
				};
				if (sheets) wearSheets(mesh);
				// The GPU picks the level it draws, so each one's sheets are asked for.
				if (levels)
					for (const core::Name &coarser : instance.LodMeshes)
						if (coarser.IsValid())
							wearSheets(Meshes.Resolve(coarser, MeshContentOwner(coarser, owner)));
				wear(instance.LodBillboard, nullptr, 0);
				if (worn.empty()) return;

				const float across =
					2 *
					std::max({instance.HalfExtent.X, instance.HalfExtent.Y, instance.HalfExtent.Z, 1e-4f});
				for (const Worn &sheet : worn) {
					// How much of the texture one world unit covers.
					float perUnit =
						sheet.Uv > 0 ? sheet.Uv / ScaleOf(instance.HalfExtent, sheet.On->Extent) : 1 / across;
					if (instance.Shader.IsValid() && sheet.On != nullptr)
						perUnit = std::min(perUnit, 1 / AUTHORED_SPAN);
					sheetsWorn.push_back({row, perUnit, sheet.Texture});
				}
			};
			// Asks for sheets, of which those of one row follow each other. Returns how many rows.
			const auto weigh = [&](std::span<const scene::DrawInstance> rows,
								   std::span<const DetailSheet> sheets,
								   std::vector<DetailAsk> &asked) {
				Sight sight;
				uint32_t row = UINT32_MAX;
				size_t looked = 0;
				for (const DetailSheet &sheet : sheets) {
					if (sheet.Row != row) {
						row = sheet.Row;
						sight = Look(rows[row], eyes);
						++looked;
					}
					asked.push_back(
						{sheet.Texture,
						 sheet.PerUnit * sight.UnitsPerPixel,
						 sight.Worth,
						 sheet.PerUnit * sight.SoonUnitsPerPixel}
					);
				}
				return looked;
			};
			auto wearing =
				content.empty() ? WornLists.end() : std::ranges::find(WornLists, content, &WornList::Basis);
			if (wearing == WornLists.end()) {
				wearing = std::ranges::min_element(WornLists, {}, &WornList::Frame);
				wearing->Basis = content;
				wearing->Sheets.clear();
				const size_t ranges = (view.Instances.size() + READ_GRAIN - 1) / READ_GRAIN;
				found.resize(std::max(found.size(), ranges));
				rowsNamed += view.Instances.size();
				parallel::Jobs::For(
					view.Instances.size(),
					READ_GRAIN,
					[&](size_t begin, size_t end) {
						std::vector<Worn> worn;
						std::vector<DetailSheet> &some = found[begin / READ_GRAIN];
						some.clear();
						for (size_t index = begin; index < end; ++index)
							listSheets(view.Instances[index], uint32_t(index), worn, some);
					},
					2 * READ_GRAIN
				);
				for (const auto &some : std::span(found).first(ranges))
					wearing->Sheets.insert(wearing->Sheets.end(), some.begin(), some.end());
			}
			// Without a promise the list serves this view alone, and is the next to go.
			wearing->Frame = content.empty() ? 0 : frame;
			const std::span<const DetailSheet> sheets = wearing->Sheets;
			asks.resize(std::max(asks.size(), sheets.size() / READ_GRAIN + 2));
			for (auto &asked : asks)
				asked.clear();
			std::atomic<size_t> looked = 0;
			parallel::Jobs::For(
				sheets.size(),
				READ_GRAIN,
				[&](size_t begin, size_t end) {
					looked.fetch_add(
						weigh(view.Instances, sheets.subspan(begin, end - begin), asks[begin / READ_GRAIN]),
						std::memory_order_relaxed
					);
				},
				2 * READ_GRAIN
			);
			rowsRead += looked;
			ENGINE_PROFILE_CAT("texture demand.ask", core::ProfileCategory::Assets);
			std::vector<Worn> worn;
			std::vector<DetailSheet> nearestSheets;
			for (size_t index = 0; index < nearest.size(); ++index)
				listSheets(nearest[index], uint32_t(index), worn, nearestSheets);
			rowsRead += weigh(nearest, nearestSheets, asks.back());
			for (const auto &list : asks)
				for (const DetailAsk &ask : list)
					Textures.RequestDetail(ask.Texture, ask.Texels, ask.Worth, ask.Soon);
			if (!still) continue;
			// The finest ask for a texture is the one that counts, so one for each is kept.
			EyeTrack::Answer &answer = track.Answers[track.Oldest];
			track.Oldest = (track.Oldest + 1) % track.Answers.size();
			answer.Basis = basis;
			std::vector<DetailAsk> &all = answer.Asks;
			all.clear();
			for (const auto &list : asks)
				all.insert(all.end(), list.begin(), list.end());
			std::ranges::sort(all, {}, &DetailAsk::Texture);
			size_t kept = 0;
			for (const DetailAsk &ask : all) {
				if (kept == 0 || all[kept - 1].Texture != ask.Texture) {
					all[kept++] = ask;
					continue;
				}
				DetailAsk &one = all[kept - 1];
				one.Texels = std::min(one.Texels, ask.Texels);
				one.Worth = std::max(one.Worth, ask.Worth);
				one.Soon = std::min(one.Soon, ask.Soon);
			}
			all.resize(kept);
		}
		// Rows that wear something, weighed against a camera, and rows asked what they wear.
		core::Metrics::SetGauge("textures.streaming.rows_read", double(rowsRead));
		core::Metrics::SetGauge("textures.streaming.rows_named", double(rowsNamed));
		if (frame % 256 == 0)
			std::erase_if(EyeTracks, [&](const auto &track) { return track.second.Frame + 256 < frame; });
		for (WornList &worn : WornLists)
			if (worn.Frame + 256 < frame) worn = {};
	}
}
