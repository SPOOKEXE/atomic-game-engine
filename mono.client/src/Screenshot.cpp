#include <engine/assets/LocalStore.hpp>
#include <engine/core/Log.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/parallel/Tasks.hpp>

#include <client/Screenshot.hpp>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <span>
#include <vector>

namespace client {
	namespace {
		engine::parallel::TaskScope &Saves() {
			static engine::parallel::TaskScope saves(
				"client.screenshot",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Assets
			);
			return saves;
		}
	}

	std::filesystem::path ScreenshotDirectory() {
		// The store's root is `~/Documents/atomic-game-engine/cdn`; screenshots
		// sit beside it so the home lookup lives in one place.
		return engine::assets::DefaultLocalPaths().Root.parent_path() / "screenshots";
	}

	std::filesystem::path
	NextScreenshotPath(const std::filesystem::path &directory, std::chrono::system_clock::time_point now) {
		const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
		const auto millis =
			std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
		std::tm local{};
#if defined(_WIN32)
		localtime_s(&local, &seconds);
#else
		localtime_r(&seconds, &local);
#endif
		char stamp[64];
		std::snprintf(
			stamp,
			sizeof(stamp),
			"screenshot-%04d%02d%02d-%02d%02d%02d-%03d",
			local.tm_year + 1900,
			local.tm_mon + 1,
			local.tm_mday,
			local.tm_hour,
			local.tm_min,
			local.tm_sec,
			static_cast<int>(millis)
		);
		std::filesystem::path path = directory / (std::string(stamp) + ".png");
		std::error_code error;
		for (int suffix = 1; std::filesystem::exists(path, error) && suffix < 1000; ++suffix)
			path = directory / (std::string(stamp) + "-" + std::to_string(suffix) + ".png");
		return path;
	}

	bool WriteScreenshotPng(
		const std::filesystem::path &path,
		const engine::render::SceneCaptureResult &shot,
		std::string &failure
	) {
		using engine::render::ResourceImageFormat;
		if (shot.Format != ResourceImageFormat::RGBA8_UNorm &&
			shot.Format != ResourceImageFormat::RGBA8_SRGB) {
			failure = "capture is not 8-bit RGBA";
			return false;
		}
		const size_t bytes = static_cast<size_t>(shot.Width) * shot.Height * 4;
		if (shot.Width == 0 || shot.Height == 0 || shot.Pixels.size() != bytes) {
			failure = "capture has no pixels";
			return false;
		}

		// The scene target's alpha is not coverage, so a viewer would show
		// holes. A screenshot is opaque.
		std::vector<std::byte> pixels(bytes);
		for (size_t index = 0; index < bytes; index += 4) {
			pixels[index + 0] = static_cast<std::byte>(shot.Pixels[index + 0]);
			pixels[index + 1] = static_cast<std::byte>(shot.Pixels[index + 1]);
			pixels[index + 2] = static_cast<std::byte>(shot.Pixels[index + 2]);
			pixels[index + 3] = std::byte{255};
		}

		engine::imagecodec::Limits limits;
		limits.MaximumWidth = shot.Width;
		limits.MaximumHeight = shot.Height;
		limits.MaximumPixelBytes = bytes;
		limits.MaximumEncodedBytes = bytes * 2 + 4096;
		std::vector<std::byte> encoded;
		if (!engine::imagecodec::EncodePng(shot.Width, shot.Height, pixels, encoded, failure, 3, limits))
			return false;

		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		if (error) {
			failure = "could not create " + path.parent_path().string() + ": " + error.message();
			return false;
		}
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file.write(
			reinterpret_cast<const char *>(encoded.data()), static_cast<std::streamsize>(encoded.size())
		);
		if (!file) {
			failure = "could not write " + path.string();
			return false;
		}
		return true;
	}

	bool SaveScreenshot(engine::render::SceneCaptureResult shot, std::string &failure) {
		using engine::render::SceneCaptureStatus;
		if (shot.Status != SceneCaptureStatus::Ready) {
			failure = shot.Status == SceneCaptureStatus::OverBudget ? "screenshot is over the capture budget"
																	: "screenshot capture failed";
			return false;
		}
		const std::filesystem::path path =
			NextScreenshotPath(ScreenshotDirectory(), std::chrono::system_clock::now());

		(void)Saves().Start("client.screenshot", [path, shot = std::move(shot)] {
			std::string error;
			if (WriteScreenshotPng(path, shot, error))
				ENGINE_INFO("screenshot saved to {}", path.string());
			else
				ENGINE_ERROR("screenshot not saved: {}", error);
		});
		Saves().Poll();
		return true;
	}

	void FinishScreenshots() {
		Saves().Join();
	}
}
