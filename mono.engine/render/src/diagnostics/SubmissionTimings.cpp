#include "diagnostics/SubmissionTimings.hpp"

#include <engine/core/GpuFrameGraph.hpp>

#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace engine::render {
	bool SubmissionTimestamps::Probe(SDL_GPUDevice *device) {
		return std::all_of(Banks.begin(), Banks.end(), [&](VulkanTimestamps &bank) {
			return bank.Probe(device);
		});
	}

	uint32_t SubmissionTimestamps::Begin(SDL_GPUCommandBuffer *command) {
		for (uint32_t bank = 0; bank < BANKS; ++bank) {
			const uint32_t slot = Banks[bank].Begin(command);
			if (slot == VulkanTimestamps::NO_SLOT) continue;
			Banks[bank].Mark(command);
			return bank * VulkanTimestamps::SLOTS + slot;
		}
		return NO_SLOT;
	}

	void SubmissionTimestamps::Mark(uint32_t slot, SDL_GPUCommandBuffer *command) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Mark(command);
	}

	void SubmissionTimestamps::Submitted(uint32_t slot) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Submitted(slot % VulkanTimestamps::SLOTS);
	}

	void SubmissionTimestamps::Abandon(uint32_t slot) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Abandon(slot % VulkanTimestamps::SLOTS);
	}

	bool SubmissionTimestamps::Pending(uint32_t slot) const {
		return slot < SLOTS && Banks[slot / VulkanTimestamps::SLOTS].Pending(slot % VulkanTimestamps::SLOTS);
	}

	bool SubmissionTimestamps::Collect(uint32_t slot, double *times, uint32_t &count) {
		return slot < SLOTS &&
			   Banks[slot / VulkanTimestamps::SLOTS].Collect(slot % VulkanTimestamps::SLOTS, times, count);
	}

	void SubmissionTimestamps::Shutdown() {
		for (VulkanTimestamps &bank : Banks)
			bank.Shutdown();
	}

	namespace {
		// What one device has timed. `Usable` is false where the device has no timestamps.
		struct TimedDevice {
			SubmissionTimestamps Stamps;
			std::array<std::string_view, SubmissionTimestamps::SLOTS> Names{};
			bool Usable = false;
		};

		// Renderers of different threads have devices of their own, and share only this list.
		std::mutex TimedLock;
		std::unordered_map<SDL_GPUDevice *, std::unique_ptr<TimedDevice>> &TimedDevices() {
			static std::unordered_map<SDL_GPUDevice *, std::unique_ptr<TimedDevice>> devices;
			return devices;
		}

		TimedDevice *FindTimed(SDL_GPUDevice *device) {
			const std::lock_guard guard(TimedLock);
			const auto found = TimedDevices().find(device);
			return found != TimedDevices().end() ? found->second.get() : nullptr;
		}

		TimedDevice *TimedFor(SDL_GPUDevice *device) {
			if (TimedDevice *const held = FindTimed(device)) return held;
			auto made = std::make_unique<TimedDevice>();
			made->Usable = made->Stamps.Probe(device);
			const std::lock_guard guard(TimedLock);
			return (TimedDevices()[device] = std::move(made)).get();
		}
	}

	SubmissionRange::SubmissionRange(
		SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::string_view name
	)
		: Command(command) {
		if (command == nullptr || !core::GpuFrameGraph::IsEnabled()) return;
		TimedDevice *const timed = TimedFor(device);
		if (!timed->Usable) return;
		Stamps = &timed->Stamps;
		Slot = Stamps->Begin(command);
		if (Slot == SubmissionTimestamps::NO_SLOT)
			core::GpuFrameGraph::ReportDropped(1);
		else
			timed->Names[Slot] = name;
	}

	SubmissionRange::~SubmissionRange() {
		if (Stamps != nullptr) Stamps->Abandon(Slot);
	}

	void SubmissionRange::End() {
		if (Stamps == nullptr) return;
		const uint32_t slot = std::exchange(Slot, SubmissionTimestamps::NO_SLOT);
		Stamps->Mark(slot, Command);
		Stamps->Submitted(slot);
	}

	void CollectSubmissionRanges(SDL_GPUDevice *device) {
		TimedDevice *const timed = FindTimed(device);
		if (timed == nullptr) return;
		for (uint32_t slot = 0; slot < SubmissionTimestamps::SLOTS; ++slot) {
			if (!timed->Stamps.Pending(slot)) continue;
			std::array<double, VulkanTimestamps::MARKS> times{};
			uint32_t count = 0;
			if (!timed->Stamps.Collect(slot, times.data(), count) || count < 2) continue;
			core::GpuFrameGraph::Report(
				timed->Names[slot],
				static_cast<float>(VulkanTimestamps::Between(times.data(), 0, count - 1) / 1.0e6)
			);
		}
	}

	void ReleaseSubmissionRanges(SDL_GPUDevice *device) {
		std::unique_ptr<TimedDevice> held;
		{
			const std::lock_guard guard(TimedLock);
			const auto found = TimedDevices().find(device);
			if (found == TimedDevices().end()) return;
			held = std::move(found->second);
			TimedDevices().erase(found);
		}
		held->Stamps.Shutdown();
	}
}
