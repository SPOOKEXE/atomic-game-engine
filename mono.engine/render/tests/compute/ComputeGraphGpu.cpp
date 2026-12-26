#include "../RenderFixture.hpp"
#include "compute/ComputeGraph.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "presentation/GpuQueueBatch.hpp"

#include <engine/computegraph/Reference.hpp>
#include <engine/computegraph/Stock.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.computegraphgpu")
TEST_DEPENDS("engine.computegraph.runtime")
TEST_DEPENDS("engine.computegraph.reference")

namespace {
	namespace cg = engine::computegraph;
	using engine::render::ComputeGraph;
	using engine::render::ComputeGraphProgram;
	using engine::render::ComputeKernelCode;
	constexpr uint32_t GROUP = 64;
	constexpr uint32_t MAXIMUM_INPUT = 1024u * 1024u;
	constexpr uint32_t MAXIMUM_STOCK_CAPACITY = 65'535u * GROUP;
	constexpr uint64_t DEVICE_BUDGET = 256u * 1024u * 1024u;

	cg::Owner Owner() {
		return {"compute-gpu-fixture", 1, 1, UINT32_MAX};
	}
	uint32_t Groups(uint32_t count) {
		return count / GROUP + uint32_t(count % GROUP != 0);
	}
	cg::KernelPort Read(std::string name, uint32_t slot, bool scalar = false) {
		return {.Name = std::move(name), .Binding = slot, .MinimumBytes = scalar ? 4u : 0u};
	}
	cg::KernelPort Write(std::string name, uint32_t slot) {
		return {.Name = std::move(name), .Permission = cg::Access::Write, .Set = 1, .Binding = slot};
	}
	ComputeGraphProgram CompactProgram(uint32_t capacity) {
		ComputeGraphProgram program;
		cg::Diagnostic diagnostic;
		REQUIRE(cg::StockStableCompactU32(capacity, program, diagnostic) == cg::Status::Ok);
		program.Definition.Buffers.push_back(
			{.Name = "doubled", .Capacity = capacity, .CountBuffer = "count"}
		);
		program.Definition.Buffers.push_back(
			{.Name = "double-errors",
			 .Capacity = std::max(1u, Groups(capacity)),
			 .LogicalCount = std::max(1u, Groups(capacity))}
		);
		program.ErrorBuffers.push_back("double-errors");
		program.Definition.Kernels.push_back(
			{.Name = "double",
			 .Ports = {Read("Values", 0), Read("Count", 1, true), Write("Result", 0), Write("Errors", 1)}}
		);
		program.Kernels.push_back({.Name = "double", .BuiltIn = "compute-double.comp"});
		program.Definition.Passes.push_back(
			{.Name = "double",
			 .Kernel = "double",
			 .DispatchBuffer = "packed",
			 .Bindings = {
				 {"Values", "packed"}, {"Count", "count"}, {"Result", "doubled"}, {"Errors", "double-errors"}
			 }}
		);
		return program;
	}
	uint64_t ReadbackControlBytes(const ComputeGraphProgram &program) {
		std::vector<std::string_view> countBuffers;
		for (const auto &buffer : program.Definition.Buffers) {
			if (buffer.CountBuffer.empty()) continue;
			if (std::find(countBuffers.begin(), countBuffers.end(), buffer.CountBuffer) == countBuffers.end())
				countBuffers.push_back(buffer.CountBuffer);
		}
		uint64_t bytes = countBuffers.size() * sizeof(uint32_t);
		for (const auto &name : program.ErrorBuffers) {
			const auto buffer = std::find_if(
				program.Definition.Buffers.begin(),
				program.Definition.Buffers.end(),
				[&name](const auto &item) { return item.Name == name; }
			);
			REQUIRE(buffer != program.Definition.Buffers.end());
			bytes += uint64_t(buffer->LogicalCount) * buffer->Stride;
		}
		return bytes;
	}

	cg::Request Request(std::span<const uint32_t> values, uint32_t maximumResult = MAXIMUM_INPUT) {
		cg::Upload upload{.Buffer = "input", .Count = static_cast<uint32_t>(values.size())};
		upload.Bytes.resize(values.size_bytes());
		if (!values.empty()) std::memcpy(upload.Bytes.data(), values.data(), values.size_bytes());
		return {.Identity = Owner(), .Inputs = {std::move(upload)}, .Outputs = {{"doubled", maximumResult}}};
	}
	cg::Completion
	Finish(ComputeGraph &graph, uint64_t ticket, engine::render::ComputeGraphTiming *timing = nullptr) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		cg::Diagnostic diagnostic;
		cg::Completion completion;
		while (std::chrono::steady_clock::now() < deadline) {
			graph.Poll();
			const auto status = graph.Take(ticket, completion, diagnostic, timing);
			if (status == cg::Status::Ok) return completion;
			INFO(graph.LastError());
			REQUIRE(status == cg::Status::NotReady);
			SDL_Delay(1);
		}
		FAIL("compute graph fence or result did not complete within the fixture deadline");
		return {};
	}
	std::vector<uint32_t> Values(const cg::Completion &completion) {
		REQUIRE(completion.Code == cg::Status::Ok);
		REQUIRE(completion.Outputs.size() == 1);
		const auto &buffer = completion.Outputs.front();
		REQUIRE(buffer.Type == cg::ElementType::U32);
		REQUIRE(buffer.Bytes.size() == uint64_t(buffer.Count) * 4);
		std::vector<uint32_t> result(buffer.Count);
		if (!result.empty()) std::memcpy(result.data(), buffer.Bytes.data(), buffer.Bytes.size());
		return result;
	}
	void Drain(ComputeGraph &graph) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (graph.PendingGpuCount() && std::chrono::steady_clock::now() < deadline) {
			graph.Poll();
			if (graph.PendingGpuCount()) SDL_Delay(1);
		}
		REQUIRE(graph.PendingGpuCount() == 0);
	}
}

// The timing steps need Vulkan timestamps and the private cleanup capability,
// and skip the rest of their case without them, so they share a device apart
// from the execution steps below.
TEST_CASE(
	"standalone compute timing keeps bounded slots, exact retirement and size-tagged ABI prefixes",
	"[render][computegraph][gpu][timing]"
) {
	engine::render::test::FixtureDevice fixture;
	fixture.Initialise();

	// Standalone compute timing keeps bounded slots with exact ticket and fence retirement.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(65), diagnostic) == cg::Status::Ok);
		const std::array<uint32_t, 5> input{0, 2, 3, 0, 5};
		const std::vector<uint32_t> expected{4, 6, 10};
		const auto request = Request(input, 65);
		uint64_t ticket = 0;
		REQUIRE_FALSE(graph.Statistics().Enabled);
		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		engine::render::ComputeGraphTiming timing;
		CHECK(Values(Finish(graph, ticket, &timing)) == expected);
		CHECK(timing.Ticket == ticket);
		CHECK_FALSE(timing.Available);
		CHECK(graph.Statistics().AcceptedJobs == 0);
		if (!graph.EnableGpuTimings(true))
			SKIP(
				"requires Vulkan graphics timestamps and private cleanup capability; use "
				"ATOMIC_RENDER_GPU_QUEUES=serial"
			);

		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		timing.Ticket = 999;
		cg::Completion completion;
		CHECK(graph.Take(ticket, completion, diagnostic, &timing) == cg::Status::NotReady);
		CHECK(timing.Ticket == 999);
		CHECK_FALSE(graph.EnableGpuTimings(false));
		Drain(graph);
		// A ready result still owns its timing row until Take or cancellation.
		CHECK_FALSE(graph.EnableGpuTimings(false));
		REQUIRE(graph.Take(ticket, completion, diagnostic, &timing) == cg::Status::Ok);
		CHECK(Values(completion) == expected);
		CHECK(timing.Ticket == ticket);
		CHECK(timing.Available);
		CHECK(timing.CommandNanoseconds > 0);
		CHECK(timing.Dispatches == 6);
		CHECK(timing.Workgroups == 11);
		// Five input words, one count word and nine error words; readback reserves 65 output words.
		CHECK(timing.UploadBytes == 60);
		CHECK(timing.ReadbackBytes == 300);
		CHECK(timing.InstanceCopyBytes == 0);
		CHECK(graph.Statistics().AcceptedJobs == 1);
		CHECK(graph.Statistics().RetiredJobs == 1);
		CHECK(graph.Statistics().TimedJobs == 1);
		CHECK(graph.Statistics().DroppedTimings == 0);
		CHECK(graph.Statistics().BatchedJobs == 0);
		REQUIRE(graph.EnableGpuTimings(false));
		REQUIRE(graph.EnableGpuTimings(true));

		std::array<uint64_t, 8> tickets{};
		for (auto &accepted : tickets)
			REQUIRE(graph.Submit(request, accepted, diagnostic) == cg::Status::Ok);
		REQUIRE(graph.Cancel(tickets.front()));
		CHECK(graph.PendingGpuCount() == tickets.size());
		uint64_t refused = 0;
		CHECK(graph.Submit(request, refused, diagnostic) == cg::Status::LimitExceeded);
		CHECK(refused == 0);
		Drain(graph);
		for (size_t index = 1; index < tickets.size(); ++index) {
			CAPTURE(index);
			REQUIRE(graph.Take(tickets[index], completion, diagnostic, &timing) == cg::Status::Ok);
			CHECK(Values(completion) == expected);
			CHECK(timing.Ticket == tickets[index]);
			CHECK(timing.Available == (index < 4));
			CHECK(timing.Dispatches == 6);
		}
		const auto counts = graph.Statistics();
		CHECK(counts.AcceptedJobs == 8);
		CHECK(counts.RetiredJobs == 8);
		CHECK(counts.TimedJobs == 4);
		CHECK(counts.DroppedTimings == 4);
		CHECK(counts.CanceledRetirements == 1);
		CHECK(graph.ReservedDeviceBytes() == 0);

		// The same opted-in executor enters C04 without issuing its own reset or
		// timestamp commands on the controller's transfer/compute command buffers.
		auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
		auto *batch = static_cast<engine::render::GpuQueueBatch *>(SDL_GetPointerProperty(
			SDL_GetGPUDeviceProperties(device), engine::render::GpuQueueBatch::DEVICE_PROPERTY, nullptr
		));
		REQUIRE(batch != nullptr);
		SDL_GPUCommandBuffer *main = nullptr;
		REQUIRE(batch->Begin(&main));
		CHECK_FALSE(graph.EnableGpuTimings(false));
		main = batch->Api()->Acquire(device, ATOMIC_GPU_QUEUE_GRAPHICS);
		REQUIRE(main != nullptr);
		batch->BindView(&main);
		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		REQUIRE(batch->SubmitEarlier(main));
		const bool submitted = SDL_SubmitGPUCommandBuffer(main);
		CHECK(submitted);
		CHECK(batch->Complete(submitted));
		batch->EndScope();
		CHECK(Values(Finish(graph, ticket, &timing)) == expected);
		CHECK(timing.Ticket == ticket);
		CHECK_FALSE(timing.Available);
		CHECK(timing.CommandNanoseconds == 0);
		CHECK(graph.Statistics().BatchedJobs == 1);
		CHECK(graph.Statistics().TimedJobs == 4);
		CHECK(graph.Statistics().DroppedTimings == 4);
		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		CHECK(Values(Finish(graph, ticket, &timing)) == expected);
		CHECK(timing.Available);
		REQUIRE(graph.EnableGpuTimings(false));
		CHECK_FALSE(graph.Statistics().Enabled);
		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		CHECK(Values(Finish(graph, ticket, &timing)) == expected);
		CHECK_FALSE(timing.Available);
	}

	// Standalone compute timing accepts size-tagged private ABI prefixes.
	{
		auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
		const SDL_PropertiesID properties = SDL_GetGPUDeviceProperties(device);
		void *originalValue = SDL_GetPointerProperty(properties, ATOMIC_GPU_QUEUES_DEVICE_PROPERTY, nullptr);
		auto *liveApi = static_cast<AtomicGpuQueuesV1 *>(originalValue);
		if (liveApi == nullptr || liveApi->StructSize < sizeof(*liveApi))
			SKIP("requires the full private GPU queue API table");
		if (liveApi->AbiVersion != ATOMIC_GPU_QUEUES_ABI_VERSION || liveApi->DeferDeviceCleanup == nullptr)
			SKIP("requires the private GPU cleanup capability");
		AtomicGpuQueuesV1 apiCopy = *liveApi;
		const uint32_t apiPrefixSize =
			static_cast<uint32_t>(offsetof(AtomicGpuQueuesV1, BeginRecordingBatchWithPresentation));
		const uint32_t cleanupEnd = static_cast<uint32_t>(
			offsetof(AtomicGpuQueuesV1, DeferDeviceCleanup) + sizeof(apiCopy.DeferDeviceCleanup)
		);
		const uint32_t nativeCommandBufferEnd = static_cast<uint32_t>(
			offsetof(AtomicGpuQueuesV1, NativeCommandBuffer) + sizeof(apiCopy.NativeCommandBuffer)
		);
		struct RestoreQueueApi {
			SDL_PropertiesID Properties;
			void *Original;
			~RestoreQueueApi() {
				(void)SDL_SetPointerProperty(Properties, ATOMIC_GPU_QUEUES_DEVICE_PROPERTY, Original);
			}
		} restore{properties, originalValue};
		apiCopy.StructSize = apiPrefixSize;
		apiCopy.BeginRecordingBatchWithPresentation = nullptr;
		REQUIRE(SDL_SetPointerProperty(properties, ATOMIC_GPU_QUEUES_DEVICE_PROPERTY, &apiCopy));
		{
			ComputeGraph graph(device, Owner());
			cg::Diagnostic diagnostic;
			REQUIRE(graph.Install(CompactProgram(65), diagnostic) == cg::Status::Ok);
			REQUIRE(graph.EnableGpuTimings(true));
			const std::array<uint32_t, 5> input{0, 2, 3, 0, 5};
			const std::vector<uint32_t> expected{4, 6, 10};
			const auto request = Request(input, 65);
			uint64_t ticket = 0;
			REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
			engine::render::ComputeGraphTiming timing;
			CHECK(Values(Finish(graph, ticket, &timing)) == expected);
			CHECK(timing.Ticket == ticket);
			CHECK(timing.Available);
			REQUIRE(graph.EnableGpuTimings(false));

			apiCopy.StructSize = cleanupEnd - 1;
			CHECK_FALSE(graph.EnableGpuTimings(true));
			apiCopy.StructSize = nativeCommandBufferEnd - 1;
			engine::render::VulkanTimestamps timestamps;
			CHECK_FALSE(timestamps.Probe(device));
			apiCopy.StructSize = nativeCommandBufferEnd;
			REQUIRE(timestamps.Probe(device));
			timestamps.Shutdown();
			apiCopy.StructSize = apiPrefixSize;
		}
	}
}

// Each step installs its own program on a fresh ComputeGraph, so only the
// device is shared.
TEST_CASE(
	"typed compute on the renderer device compacts, holds its ceilings, refuses overflow and lies, and reads "
	"owner buffers",
	"[render][computegraph][gpu][boundary]"
) {
	engine::render::test::FixtureDevice fixture;
	fixture.Initialise();

	// Real typed compute compacts through hierarchical scans into a guarded GPU consumer.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(MAXIMUM_INPUT), diagnostic) == cg::Status::Ok);
		for (const uint32_t count : {0u, 1u, 65u, 4097u, 65537u, MAXIMUM_INPUT, 257u, 0u}) {
			CAPTURE(count);
			std::vector<uint32_t> input(count);
			for (uint32_t index = 0; index < count; ++index)
				input[index] = index % 3 == 0 ? 0 : index + 1;
			std::vector<uint32_t> expected;
			REQUIRE(
				cg::CompactDoubleU32(input, MAXIMUM_INPUT, MAXIMUM_INPUT, expected, diagnostic) ==
				cg::Status::Ok
			);
			uint64_t ticket = 0;
			REQUIRE(graph.Submit(Request(input), ticket, diagnostic) == cg::Status::Ok);
			cg::Completion pending;
			CHECK(graph.Take(ticket, pending, diagnostic) == cg::Status::NotReady);
			const auto actual = Values(Finish(graph, ticket));
			REQUIRE(actual.size() == expected.size());
			const auto difference = std::mismatch(actual.begin(), actual.end(), expected.begin());
			if (difference.first != actual.end()) {
				INFO("first differing output " << std::distance(actual.begin(), difference.first));
				INFO("actual " << *difference.first << ", expected " << *difference.second);
				CHECK(difference.first == actual.end());
			}
			CHECK(graph.ReservedDeviceBytes() == 0);
		}
		std::vector<uint32_t> zeros(4097, 0);
		uint64_t ticket = 0;
		REQUIRE(graph.Submit(Request(zeros), ticket, diagnostic) == cg::Status::Ok);
		CHECK(Values(Finish(graph, ticket)).empty());
		std::vector<uint32_t> oversized(MAXIMUM_INPUT + 1, 1);
		ticket = 91;
		CHECK(graph.Submit(Request(oversized), ticket, diagnostic) == cg::Status::InvalidCount);
		CHECK(ticket == 91);
		CHECK(graph.ReservedDeviceBytes() == 0);
	}

	// Native typed compute admits the exact full-result readback ceiling.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		const cg::RuntimeLimits limits;
		// Count and error readbacks leave less room for output than the dispatch capacity allows.
		constexpr uint32_t maximumOutput = 3'945'730;
		const auto program = CompactProgram(maximumOutput);
		const uint64_t controlBytes = ReadbackControlBytes(program);
		REQUIRE(controlBytes == 994'296);
		REQUIRE(controlBytes < limits.MaximumReadbackBytes);
		REQUIRE((limits.MaximumReadbackBytes - controlBytes) % sizeof(uint32_t) == 0);
		CHECK(controlBytes + uint64_t(maximumOutput) * sizeof(uint32_t) == limits.MaximumReadbackBytes);
		CHECK(controlBytes + uint64_t(maximumOutput + 1) * sizeof(uint32_t) > limits.MaximumReadbackBytes);

		REQUIRE(graph.Install(program, diagnostic) == cg::Status::Ok);
		std::vector<uint32_t> input(maximumOutput);
		for (uint32_t index = 0; index < maximumOutput; ++index)
			input[index] = index + 1;
		std::vector<uint32_t> expected;
		REQUIRE(
			cg::CompactDoubleU32(input, maximumOutput, maximumOutput, expected, diagnostic) == cg::Status::Ok
		);
		uint64_t ticket = 0;
		REQUIRE(graph.Submit(Request(input, maximumOutput), ticket, diagnostic) == cg::Status::Ok);
		const auto actual = Values(Finish(graph, ticket));
		REQUIRE(actual.size() == expected.size());
		const auto difference = std::mismatch(actual.begin(), actual.end(), expected.begin());
		if (difference.first != actual.end()) {
			INFO("first differing output " << std::distance(actual.begin(), difference.first));
			INFO("actual " << *difference.first << ", expected " << *difference.second);
			CHECK(difference.first == actual.end());
		}
		CHECK(graph.ReservedDeviceBytes() == 0);

		const auto oversizedProgram = CompactProgram(maximumOutput + 1);
		CHECK(ReadbackControlBytes(oversizedProgram) == controlBytes);
		REQUIRE(graph.Install(oversizedProgram, diagnostic) == cg::Status::Ok);
		const std::array<uint32_t, 1> one{1};
		ticket = 91;
		CHECK(graph.Submit(Request(one, maximumOutput + 1), ticket, diagnostic) == cg::Status::LimitExceeded);
		CHECK(ticket == 91);
		CHECK(graph.PendingGpuCount() == 0);
		CHECK(graph.ReservedDeviceBytes() == 0);
	}

	// Native typed compute executes the maximum stock dispatch with a sparse CPU oracle.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(MAXIMUM_STOCK_CAPACITY), diagnostic) == cg::Status::Ok);
		std::vector<uint32_t> input(MAXIMUM_STOCK_CAPACITY);
		for (uint32_t index = 0; index < MAXIMUM_STOCK_CAPACITY; ++index)
			input[index] = index % 3 == 0 ? 0 : index + 1;
		const uint32_t maximumResult = MAXIMUM_STOCK_CAPACITY / 3 * 2;
		std::vector<uint32_t> expected;
		REQUIRE(
			cg::CompactDoubleU32(input, MAXIMUM_STOCK_CAPACITY, maximumResult, expected, diagnostic) ==
			cg::Status::Ok
		);
		uint64_t ticket = 0;
		REQUIRE(graph.Submit(Request(input, maximumResult), ticket, diagnostic) == cg::Status::Ok);
		const auto actual = Values(Finish(graph, ticket));
		REQUIRE(actual.size() == expected.size());
		CHECK(actual.size() == maximumResult);
		const auto difference = std::mismatch(actual.begin(), actual.end(), expected.begin());
		if (difference.first != actual.end()) {
			INFO("first differing output " << std::distance(actual.begin(), difference.first));
			INFO("actual " << *difference.first << ", expected " << *difference.second);
			CHECK(difference.first == actual.end());
		}
		CHECK(graph.ReservedDeviceBytes() == 0);
	}

	// Zero authored capacity still produces a real zero GPU count with legal sentinels.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(0), diagnostic) == cg::Status::Ok);
		uint64_t ticket = 0;
		REQUIRE(graph.Submit(Request({}, 0), ticket, diagnostic) == cg::Status::Ok);
		CHECK(Values(Finish(graph, ticket)).empty());
	}

	// Real compute refuses diagnostic overflow and bounded readback without publishing partial output.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(257), diagnostic) == cg::Status::Ok);
		for (const auto &input : {std::vector<uint32_t>{3, 0, 7, 0, 9}, std::vector<uint32_t>{UINT32_MAX}}) {
			uint64_t ticket = 0;
			REQUIRE(graph.Submit(Request(input, 1), ticket, diagnostic) == cg::Status::Ok);
			const auto completion = Finish(graph, ticket);
			CHECK(completion.Code == cg::Status::OutputOverflow);
			CHECK(completion.Outputs.empty());
		}
	}

	// Compute device reservations include canceled in-flight jobs and outside renderer buffers.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(CompactProgram(257), diagnostic) == cg::Status::Ok);
		const std::vector<uint32_t> input{3, 0, 7};
		REQUIRE(graph.SetOutsideDeviceBytes(DEVICE_BUDGET));
		uint64_t ticket = 91;
		CHECK(graph.Submit(Request(input, 257), ticket, diagnostic) == cg::Status::LimitExceeded);
		CHECK(ticket == 91);
		REQUIRE(graph.SetOutsideDeviceBytes(0));
		REQUIRE(graph.Submit(Request(input, 257), ticket, diagnostic) == cg::Status::Ok);
		const auto reserved = graph.ReservedDeviceBytes();
		REQUIRE(reserved > 0);
		CHECK_FALSE(graph.SetOutsideDeviceBytes(DEVICE_BUDGET));
		REQUIRE(graph.SetOutsideDeviceBytes(DEVICE_BUDGET - reserved * 2 + 1));
		REQUIRE(graph.Cancel(ticket));
		CHECK(graph.ReservedDeviceBytes() == reserved);
		CHECK(graph.PendingGpuCount() == 1);
		uint64_t refused = 91;
		CHECK(graph.Submit(Request(input, 257), refused, diagnostic) == cg::Status::LimitExceeded);
		CHECK(refused == 91);
		Drain(graph);
		CHECK(graph.ReservedDeviceBytes() == 0);
		cg::Completion canceled;
		CHECK(graph.Take(ticket, canceled, diagnostic) == cg::Status::UnknownTicket);
		REQUIRE(graph.Submit(Request(input, 257), ticket, diagnostic) == cg::Status::Ok);
		CHECK(Values(Finish(graph, ticket)) == std::vector<uint32_t>{6, 14});
	}

	// Compute executable reflection refuses authored lies and preserves the installed kernel package.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		cg::Diagnostic diagnostic;
		const auto valid = CompactProgram(257);
		REQUIRE(graph.Install(valid, diagnostic) == cg::Status::Ok);
		auto wrong = valid;
		wrong.Definition.Kernels[0].Ports[0].Type = cg::ElementType::F32;
		CHECK(graph.Install(wrong, diagnostic) == cg::Status::ReflectionMismatch);
		CHECK_FALSE(graph.LastError().empty());
		wrong = valid;
		wrong.Definition.Kernels[0].Local[0] = 32;
		CHECK(graph.Install(wrong, diagnostic) == cg::Status::ReflectionMismatch);
		wrong = valid;
		wrong.Kernels[0].BuiltIn.clear();
		wrong.Kernels[0].Source = "#version 450\nthis is not a shader";
		CHECK(graph.Install(wrong, diagnostic) == cg::Status::ReflectionMismatch);
		CHECK_FALSE(graph.LastError().empty());
		uint64_t ticket = 0;
		REQUIRE(
			graph.Submit(Request(std::vector<uint32_t>{3, 0, 7}, 257), ticket, diagnostic) == cg::Status::Ok
		);
		CHECK(Values(Finish(graph, ticket)) == std::vector<uint32_t>{6, 14});
	}

	// Named authored typed kernels compile real GLSL and execute on the renderer device.
	{
		ComputeGraph graph(fixture.Render.Backend().Device, Owner());
		for (const auto type : {cg::ElementType::U32, cg::ElementType::F32, cg::ElementType::F32x4}) {
			CAPTURE(static_cast<int>(type));
			const auto stride = cg::ElementStride(type);
			ComputeGraphProgram program;
			program.Definition.Buffers = {
				{.Name = "input",
				 .Type = type,
				 .Stride = stride,
				 .Capacity = 1,
				 .LogicalCount = 1,
				 .Permission = cg::Access::Read,
				 .External = true},
				{.Name = "output", .Type = type, .Stride = stride, .Capacity = 1, .LogicalCount = 1},
			};
			program.Definition.Kernels = {
				{.Name = "authored",
				 .Ports = {
					 {.Name = "Values", .Type = type, .Stride = stride},
					 {.Name = "Result",
					  .Type = type,
					  .Stride = stride,
					  .Permission = cg::Access::Write,
					  .Set = 1},
				 }}
			};
			program.Definition.Passes = {
				{.Name = "invoke",
				 .Kernel = "authored",
				 .DispatchBuffer = "input",
				 .Bindings = {{"Values", "input"}, {"Result", "output"}}}
			};
			const std::string scalar = type == cg::ElementType::U32	  ? "uint"
									   : type == cg::ElementType::F32 ? "float"
																	  : "vec4";
			const std::string increment = type == cg::ElementType::U32	 ? "11u"
										  : type == cg::ElementType::F32 ? "11.0"
																		 : "vec4(11.0)";
			program.Kernels = {
				{.Name = "authored",
				 .Source = "#version 450\nlayout(local_size_x=64) in;\n"
						   "layout(set=0,binding=0,std430) readonly buffer Values { " +
						   scalar +
						   " Data[]; } values;\n"
						   "layout(set=1,binding=0,std430) writeonly buffer Result { " +
						   scalar +
						   " Data[]; } result;\n"
						   "layout(set=2,binding=0,std140) uniform ComputeParameters { uvec4 Dispatch; uvec4 "
						   "Buffers[32]; } parameters;\n"
						   "void main() { uint i=gl_GlobalInvocationID.x; if(i<parameters.Dispatch.x && "
						   "i<parameters.Buffers[0].x "
						   "&& i<parameters.Buffers[16].y) result.Data[i]=values.Data[i]+" +
						   increment + "; }\n"}
			};
			cg::Diagnostic diagnostic;
			INFO(graph.LastError());
			REQUIRE(graph.Install(program, diagnostic) == cg::Status::Ok);
			cg::Request request{
				.Identity = Owner(),
				.Inputs = {{.Buffer = "input", .Type = type, .Count = 1}},
				.Outputs = {{"output", 1}}
			};
			request.Inputs[0].Bytes.resize(stride);
			if (type == cg::ElementType::U32) {
				const uint32_t input = 31;
				std::memcpy(request.Inputs[0].Bytes.data(), &input, 4);
			} else {
				for (uint32_t offset = 0; offset < stride; offset += 4) {
					const float input = 31.0f;
					std::memcpy(request.Inputs[0].Bytes.data() + offset, &input, 4);
				}
			}
			uint64_t ticket = 0;
			REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
			const auto completion = Finish(graph, ticket);
			REQUIRE(completion.Code == cg::Status::Ok);
			REQUIRE(completion.Outputs.size() == 1);
			const auto &bytes = completion.Outputs[0].Bytes;
			REQUIRE(bytes.size() == stride);
			if (type == cg::ElementType::U32) {
				uint32_t output = 0;
				std::memcpy(&output, bytes.data(), 4);
				CHECK(output == 42);
			} else {
				for (uint32_t offset = 0; offset < stride; offset += 4) {
					float output = 0;
					std::memcpy(&output, bytes.data() + offset, 4);
					CHECK(output == 42.0f);
				}
			}
		}
	}

	// The reserved readonly instance input is copied from an actual owner-supplied GPU buffer.
	{
		using namespace engine::render;
		auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
		const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		info.size = 16;
		std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> instance(
			gpu::CreateBuffer(device, &info), releaseBuffer
		);
		SDL_GPUTransferBufferCreateInfo uploadInfo{};
		uploadInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		uploadInfo.size = 16;
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> transfer(
			gpu::CreateTransferBuffer(device, &uploadInfo), releaseTransfer
		);
		REQUIRE(instance);
		REQUIRE(transfer);
		const std::array<uint32_t, 4> source{31, 0, 0, 0};
		void *mapped = SDL_MapGPUTransferBuffer(device, transfer.get(), false);
		REQUIRE(mapped);
		std::memcpy(mapped, source.data(), sizeof(source));
		SDL_UnmapGPUTransferBuffer(device, transfer.get());
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		auto *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy);
		const SDL_GPUTransferBufferLocation upload{transfer.get(), 0};
		const SDL_GPUBufferRegion target{instance.get(), 0, 16};
		SDL_UploadToGPUBuffer(copy, &upload, &target, false);
		SDL_EndGPUCopyPass(copy);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		ComputeGraphProgram program;
		program.Definition.Buffers = {
			{.Name = "engineInstanceBuffer",
			 .Type = cg::ElementType::EngineInstance,
			 .Stride = 16,
			 .Capacity = 1,
			 .LogicalCount = 1,
			 .Permission = cg::Access::Read,
			 .External = true},
			{.Name = "output", .Capacity = 1, .LogicalCount = 1},
		};
		program.Definition.Kernels = {
			{.Name = "instance-read",
			 .Ports = {
				 {.Name = "engineInstanceBuffer", .Type = cg::ElementType::EngineInstance, .Stride = 16},
				 Write("Result", 0),
			 }}
		};
		program.Definition.Passes = {
			{.Name = "read-instance",
			 .Kernel = "instance-read",
			 .DispatchBuffer = "engineInstanceBuffer",
			 .Bindings = {{"engineInstanceBuffer", "engineInstanceBuffer"}, {"Result", "output"}}}
		};
		program.Kernels = {
			{.Name = "instance-read",
			 .Source = "#version 450\nlayout(local_size_x=64) in;\nstruct InstanceRow { uvec4 Words; };\n"
					   "layout(set=0,binding=0,std430) readonly buffer engineInstanceBuffer { InstanceRow "
					   "Data[]; } instances;\n"
					   "layout(set=1,binding=0,std430) writeonly buffer Result { uint Data[]; } result;\n"
					   "void main() { if(gl_GlobalInvocationID.x==0u) "
					   "result.Data[0]=instances.Data[0].Words.x+11u; }\n"}
		};
		ComputeGraph graph(device, Owner());
		cg::Diagnostic diagnostic;
		REQUIRE(graph.Install(program, diagnostic) == cg::Status::Ok);
		REQUIRE(graph.SetOutsideDeviceBytes(16));
		REQUIRE(graph.SetInstanceBuffer(instance.get(), 1, 16));
		cg::Request request{.Identity = Owner(), .Outputs = {{"output", 1}}};
		uint64_t ticket = 0;
		REQUIRE(graph.Submit(request, ticket, diagnostic) == cg::Status::Ok);
		CHECK_FALSE(graph.SetInstanceBuffer(nullptr, 0, 0));
		CHECK(Values(Finish(graph, ticket)) == std::vector<uint32_t>{42});
		CHECK(graph.SetInstanceBuffer(nullptr, 0, 0));
	}
}
