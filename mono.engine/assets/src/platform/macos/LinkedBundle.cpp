#include <engine/assets/Bundle.hpp>

#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>

namespace engine::assets {
	namespace {
		// A section that `mono_bundle_program` made with the linker's `-sectcreate`.
		std::span<const std::byte> Section(const char *name) {
			unsigned long size = 0;
			const uint8_t *data = getsectiondata(&_mh_execute_header, "__ATOMIC", name, &size);
			return {reinterpret_cast<const std::byte *>(data), data == nullptr ? 0 : size};
		}
	}

	BundleArchives LinkedBundle() {
		return {.Files = Section("__files"), .Demos = Section("__demos")};
	}
}
