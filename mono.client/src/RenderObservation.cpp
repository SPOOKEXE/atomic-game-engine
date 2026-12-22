#include <engine/render/Renderer.hpp>

#include <algorithm>
#include <client/RenderObservation.hpp>
#include <type_traits>
#include <utility>
#include <vector>

namespace client {
	using engine::core::HookConsumer;
	using engine::core::HookFamily;
	using engine::core::HookMask;
	using namespace engine::render;
	using nlohmann::json;

	namespace {
		// Whether a record says where it came from. Asked of the type, because MSVC
		// answers no when a `requires` in a generic lambda names a local of it.
		template <class Record> concept HasSource = requires(const Record &record) { record.Source; };

		json Either(bool measured, json value) {
			return measured ? std::move(value) : json(nullptr);
		}

		json
		SourceJson(RenderBoundary boundary, const RenderRecordSource &source, const RenderFields &available) {
			return {
				{"hook", Describe(boundary)},
				{"sequence", source.Sequence},
				{"frame", source.Frame},
				{"world", source.WorldName.Text()},
				{"view_slot", Either(available.Has(RenderField::View), source.ViewSlot)},
				{"pipeline", Either(source.Pipeline.IsValid(), source.Pipeline.Text())},
			};
		}

		json WorkJson(const RenderWork &work) {
			return {
				{"draw_calls", work.DrawCalls},
				{"dispatches", work.Dispatches},
				{"triangles", work.Triangles},
				{"uploaded_bytes", work.UploadedBytes},
				{"downloaded_bytes", work.DownloadedBytes},
				{"allocated_bytes", work.AllocatedBytes},
				{"released_bytes", work.ReleasedBytes},
			};
		}

		const char *OutcomeName(RenderOutcome outcome) {
			switch (outcome) {
			case RenderOutcome::Skipped:
				return "skipped";
			case RenderOutcome::Submitted:
				return "submitted";
			case RenderOutcome::SubmittedAfterViewFailure:
				return "submitted-after-view-failure";
			case RenderOutcome::Aborted:
				return "aborted";
			}
			return "";
		}
	}

	json RenderRecordJson(const RenderStageRecord &record) {
		const auto has = [&](RenderField field) { return record.Available.Has(field); };
		json row = SourceJson(record.Boundary, record.Source, record.Available);
		row["outcome"] = Either(has(RenderField::Outcome), OutcomeName(record.Outcome));
		row["begin_milliseconds"] = Either(has(RenderField::CpuTime), record.BeginMilliseconds);
		row["cpu_milliseconds"] = Either(has(RenderField::CpuTime), record.CpuMilliseconds);
		row["work"] = Either(has(RenderField::Work), WorkJson(record.Work));
		row["visible_instances"] = Either(has(RenderField::Instances), record.Visible);
		row["culled_instances"] = Either(has(RenderField::Instances), record.Culled);
		row["frames_in_flight"] = Either(has(RenderField::Flight), record.FramesInFlight);
		row["frame_limit"] = Either(has(RenderField::Flight), record.FrameLimit);
		row["live_bytes"] = Either(has(RenderField::Memory), record.LiveBytes);
		row["peak_bytes"] = Either(has(RenderField::Memory), record.PeakBytes);
		json counters = json::object();
		for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++) {
			const auto counter = static_cast<RenderCounter>(index);
			if (BoundaryOf(counter) != record.Boundary) continue;
			const std::optional<uint64_t> count = record.Count(counter);
			counters[Describe(counter)] = Either(count.has_value(), count.value_or(0));
		}
		row["counters"] = std::move(counters);
		return row;
	}

	json RenderRecordJson(const RenderNodeRecord &record) {
		const auto has = [&](RenderField field) { return record.Available.Has(field); };
		json row = SourceJson(record.Boundary, record.Source, record.Available);
		row["name"] = record.Name.Text();
		row["accepted"] = record.Accepted;
		row["begin_milliseconds"] = Either(has(RenderField::CpuTime), record.BeginMilliseconds);
		row["cpu_milliseconds"] = Either(has(RenderField::CpuTime), record.CpuMilliseconds);
		row["gpu_milliseconds"] = Either(has(RenderField::GpuTime), record.GpuMilliseconds);
		row["work"] = Either(has(RenderField::Work), WorkJson(record.Work));
		return row;
	}

	json RenderRecordJson(const RenderReleaseRecord &record) {
		return {
			{"hook", Describe(RenderBoundary::ImageRelease)},
			{"sequence", record.Sequence},
			{"release", Describe(record.Release)},
			{"token", record.Token},
			{"applied", record.Applied},
		};
	}

	json RenderHookList() {
		json hooks = json::array();
		for (size_t index = 0; index < RENDER_BOUNDARY_COUNT; index++) {
			const auto boundary = static_cast<RenderBoundary>(index);
			json counters = json::array();
			for (size_t at = 0; at < RENDER_COUNTER_COUNT; at++) {
				const auto counter = static_cast<RenderCounter>(at);
				if (BoundaryOf(counter) == boundary) counters.push_back(Describe(counter));
			}
			hooks.push_back({{"hook", Describe(boundary)}, {"counters", std::move(counters)}});
		}
		return hooks;
	}

	engine::control::features::RenderObservationReply ReadRenderObservation(
		Renderer &renderer, const engine::control::features::RenderObservationRequest &request
	) {
		engine::control::features::RenderObservationReply reply;
		const HookMask asked = RenderHooks(renderer).AskedBy(HookConsumer::Control);
		reply.WasRecording = asked.Has(HookFamily::Render);
		reply.Overwritten = OverwrittenRenderRecords(renderer);
		reply.NextAfter = request.After;

		std::vector<std::pair<uint64_t, json>> found;
		const auto take = [&](const auto &records) {
			for (const auto &record : records) {
				uint64_t sequence = 0;
				std::string_view hook = Describe(RenderBoundary::ImageRelease);
				std::string_view world;
				if constexpr (HasSource<std::remove_cvref_t<decltype(record)>>) {
					sequence = record.Source.Sequence;
					hook = Describe(record.Boundary);
					world = record.Source.WorldName.Text();
				} else {
					sequence = record.Sequence;
				}
				if (!request.Hook.empty() && request.Hook != hook) continue;
				if (!request.World.empty() && request.World != world) continue;
				found.emplace_back(sequence, RenderRecordJson(record));
			}
		};
		take(RenderStageRecords(renderer, request.After));
		take(RenderNodeRecords(renderer, request.After));
		take(RenderReleaseRecords(renderer, request.After));
		std::ranges::sort(found, {}, &std::pair<uint64_t, json>::first);

		reply.More = found.size() > request.Limit;
		if (reply.More) found.resize(request.Limit);
		// Nothing was held back, so the next read can skip what the filters refused.
		reply.NextAfter =
			reply.More ? found.back().first : std::max(request.After, LatestRenderRecord(renderer));
		for (auto &[sequence, row] : found)
			reply.Records.push_back(std::move(row));

		AskRenderHooks(
			renderer,
			HookConsumer::Control,
			request.Subscribe ? asked | HookFamily::Render : asked.Without(HookFamily::Render)
		);
		return reply;
	}

	engine::control::HookLease ActivateRenderObservationHook(
		engine::control::HookRegistry &hooks, Renderer &renderer, std::string &failure
	) {
		return hooks.Activate(
			{
				.Id = "client.render-observation",
				.Revision = "v1",
				.Purpose = "Reads completed render pipeline records of this program's renderer.",
				.Dependencies = {},
				.Limits = {{"records", engine::control::features::RENDER_OBSERVATION_MAX_LIMIT}},
			},
			[&renderer](engine::control::HookRegistration &registration) {
				registration.Add(engine::control::features::RenderObservationHooksTool(RenderHookList));
				registration.Add(
					engine::control::features::RenderObservationRecordsTool(
						[&renderer](const engine::control::features::RenderObservationRequest &request) {
							return ReadRenderObservation(renderer, request);
						}
					)
				);
			},
			failure
		);
	}
}
