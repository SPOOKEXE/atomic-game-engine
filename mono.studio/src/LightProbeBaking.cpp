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
		using engine::scene::LightProbes;
		using engine::scene::ReflectionProbe;
		using Probes = decltype(LightProbeBaking::Probes);

		// What a volume asks to have baked, or nothing for what is no volume.
		std::optional<Probes> ProbesOn(const Store &store, Entity volume) {
			if (!store.Alive(volume)) return std::nullopt;
			if (const auto *light = store.Get<LightProbes>(volume)) return *light;
			if (const auto *reflection = store.Get<ReflectionProbe>(volume)) return *reflection;
			return std::nullopt;
		}

		bool SameFrame(const engine::core::CFrame &before, const engine::core::CFrame &after) {
			return before.Position == after.Position && before.LookVector() == after.LookVector() &&
				   before.UpVector() == after.UpVector();
		}

		// Whether a bake of one is a bake of the other.
		bool SameBake(const Probes &one, const Probes &other) {
			const auto *light = std::get_if<LightProbes>(&one), *next = std::get_if<LightProbes>(&other);
			if (light != nullptr && next != nullptr)
				return light->Size == next->Size && light->Spacing == next->Spacing;
			const auto *ball = std::get_if<ReflectionProbe>(&one),
					   *after = std::get_if<ReflectionProbe>(&other);
			return ball != nullptr && after != nullptr && ball->Offset == after->Offset &&
				   ball->Resolution == after->Resolution;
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
		const_cast<Store &>(store).Query<const engine::scene::ReflectionProbe>().Each(
			[&](Entity entity, const engine::scene::ReflectionProbe &) { volumes.push_back(entity); }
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
		const auto probes = ProbesOn(store, volume);
		const auto *place = probes ? store.Get<engine::scene::Transform>(volume) : nullptr;
		if (place == nullptr) {
			Drop("not baked: the volume is gone");
			return;
		}
		if (!Bake || !SameFrame(Frame, place->Frame) || !SameBake(Probes, *probes)) {
			Probes = *probes;
			Frame = place->Frame;
			std::visit([this](const auto &asked) { Bake.emplace(Frame, asked); }, Probes);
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
		const auto *light = std::get_if<LightProbes>(&Probes);
		Content = light != nullptr ? engine::render::LightProbeContent(world, view, Frame, *light)
								   : engine::render::ReflectionProbeContent(
										 world, view, Frame, std::get<ReflectionProbe>(Probes)
									 );
		Bytes = writer.TakeBytes();
	}

	bool LightProbeBaking::Land(
		Store &store, CommandLog &commands, const std::filesystem::path &baked, std::string &error
	) {
		if (Queue.empty() || Bytes.empty() || !Bake) return false;
		const Asked done = Queue.front();
		const uint32_t probes = Bake->Probes(), buried = Bake->Buried();
		const bool reflects = std::holds_alternative<ReflectionProbe>(Probes);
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
		Status = reflects ? std::format(
								"reflection probe baked{}, {} KB",
								buried != 0 ? ", but it stands inside of something: move its Offset" : "",
								(bytes + 1023) / 1024
							)
						  : std::format(
								"{} probes baked, {} of them inside of something, {} KB",
								probes,
								buried,
								(bytes + 1023) / 1024
							);
		return true;
	}
}
