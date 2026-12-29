#pragma once

// NVIDIA DLSS as a method of the `upscale` node.
//
// NVIDIA's SDK is not in this repository and its licence keeps it out. A build that names a
// copy of it (`MONO_DLSS_SDK`) links its loader, and the network itself is a library of theirs
// found when the program runs: beside the program, or in that copy. Every other build compiles
// this file to refusals.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>

#include <string>

namespace engine::render {
	// What one view's network keeps between frames. Dropping it waits for the device once.
	struct DlssView;

	// Whether this build can run DLSS at all.
	bool DlssBuilt();

	// Asks a device about to be made for the extensions DLSS needs. A device without them is
	// made as if nobody had asked.
	void AskForDlss(SDL_PropertiesID deviceProperties);

	// Readies a new device to run DLSS and to give it back before the device goes. Call it once,
	// on the thread that made the device. Nothing of NVIDIA's starts until somebody asks.
	void OpenDlss(SDL_GPUDevice *device);

	// Why this device cannot run DLSS, or empty when it can. The first call loads NVIDIA's
	// library, which takes a moment.
	std::string WhyNoDlss(SDL_GPUDevice *device);
}
