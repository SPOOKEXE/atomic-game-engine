#include "LightProbeBaking.hpp"

#include "RecordedWrite.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <format>
#include <fstream>
#include <studio/Commands.hpp>
#include <system_error>
#include <utility>

namespace studio {
	using engine::ecs::Entity;
	using engine::ecs::Store;

	namespace {
		// Whether the probes stand where they stood.
		bool SamePlaces(
			const engine::core::CFrame &before,
			const engine::scene::LightProbes &one,
			const engine::core::CFrame &after,
			const engine::scene::LightProbes &other
		) {
			return one.Size == other.Size && one.Spacing == other.Spacing &&
				   before.Position == after.Position && before.LookVector() == after.LookVector() &&
				   before.UpVector() == after.UpVector();
		}

		bool WriteWhole(const std::filesystem::path &path, const std::vector<std::byte> &bytes) {
			std::error_code code;
			std::filesystem::create_directories(path.parent_path(), code);
			// Beside, then over, so a stopped write leaves a whole file.
			const std::filesystem::path partial = path.string() + ".partial";
			{
				std::ofstream file(partial, std::ios::binary | std::ios::trunc);
				file.write(
					reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
				);
				if (!file.flush()) return false;
			}
			std::filesystem::rename(partial, path, code);
			return !code;
		}
	}

	bool LightProbeBaking::Holds(const Asked &asked) const {
		return std::ranges::find(Queue, asked) != Queue.end();
	}

	void LightProbeBaking::Ask(engine::world::WorldId world, Entity volume) {
		if (Queue.empty()) Finished = Failed = 0, Status.clear();
		if (!Holds({world, volume})) Queue.push_back({world, volume});
	}

	size_t LightProbeBaking::AskAll(engine::world::WorldId world, const Store &store) {
		std::vector<Entity> volumes;
		const_cast<Store &>(store).Query<const engine::scene::LightProbes>().Each(
			[&](Entity entity, const engine::scene::LightProbes &) { volumes.push_back(entity); }
		);
		std::ranges::sort(volumes, {}, &Entity::Id);
		for (const Entity volume : volumes)
			Ask(world, volume);
		return volumes.size();
	}

	void LightProbeBaking::Cancel() {
		if (!Queue.empty()) Status = "stopped";
		Queue.clear();
		Bake.reset();
		Bytes.clear();
	}

	void LightProbeBaking::Drop(std::string why) {
		if (Queue.empty()) return;
		Queue.erase(Queue.begin());
		Bake.reset();
		Bytes.clear();
		++Failed;
		Status = std::move(why);
	}

	void LightProbeBaking::Step(
		engine::render::Renderer &renderer,
		Store &store,
		std::string_view world,
		const engine::render::View &drawn
	) {
		if (Queue.empty() || !Bytes.empty()) return;
		const Entity volume = Queue.front().Volume;
		const auto *probes = store.Alive(volume) ? store.Get<engine::scene::LightProbes>(volume) : nullptr;
		const auto *place = probes != nullptr ? store.Get<engine::scene::Transform>(volume) : nullptr;
		if (place == nullptr) {
			Drop("not baked: the volume is gone");
			return;
		}
		if (!Bake || !SamePlaces(Frame, Probes, place->Frame, *probes)) {
			Probes = *probes;
			Frame = place->Frame;
			Bake.emplace(Frame, Probes);
		}
		// What moves is lit by the probes and is not in them, and the eye counts for nothing.
		engine::render::StillRows(store, drawn.WorldName, drawn.Instances, Rows);
		(void)engine::render::CollectLights(store, Frame.Position, Lights);
		engine::render::View view = drawn;
		view.Instances = Rows;
		view.Lights = Lights;
		view.EyeRig = 0;
		view.EyeHiddenRows = {};
		view.CameraFrame = engine::core::CFrame(Frame.Position);
		view.Camera = {};
		view.Projection.reset();
		const engine::render::ProbeBakePhase phase = Bake->Advance(renderer, view);
		if (phase == engine::render::ProbeBakePhase::Failed) {
			Drop(
				"not baked: the device could not trace this world, or it never stood still. The log says more"
			);
			return;
		}
		if (phase == engine::render::ProbeBakePhase::Working) return;
		engine::core::ByteWriter writer;
		if (!engine::assets::Texture::Write(writer, Bake->Picture())) {
			Drop("not baked: the picture could not be written");
			return;
		}
		Content = engine::render::LightProbeContent(world, view, Frame, Probes);
		Bytes = writer.TakeBytes();
	}

	bool LightProbeBaking::Land(
		Store &store, CommandLog &commands, const std::filesystem::path &baked, std::string &error
	) {
		if (Queue.empty() || Bytes.empty() || !Bake) return false;
		const Asked done = Queue.front();
		const uint32_t probes = Bake->Probes(), buried = Bake->Buried();
		if (!store.Alive(done.Volume)) {
			error = "the volume is gone";
		} else if (!WriteWhole(baked / Content, Bytes)) {
			error = "could not write " + (baked / Content).string();
		}
		if (!error.empty()) {
			Drop("not baked: " + error);
			return false;
		}
		engine::game::PropertyValue value;
		value.Type = engine::ecs::PropertyType::Name;
		value.Name = engine::core::Name(Content);
		(void)WriteRecorded(store, done.World, done.Volume, "Baked", value, "Bake light probes", commands);
		const size_t bytes = Bytes.size();
		Queue.erase(Queue.begin());
		Bake.reset();
		Bytes.clear();
		++Finished;
		Status = std::format(
			"{} probes baked, {} of them inside of something, {} KB", probes, buried, (bytes + 1023) / 1024
		);
		return true;
	}
}
