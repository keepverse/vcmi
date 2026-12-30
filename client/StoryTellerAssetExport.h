/*
 * StoryTellerAssetExport.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: decode live VCMI images and animation frames to PNG bytes.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace StoryTellerAssetExport
{
	struct PngBytes
	{
		std::vector<std::uint8_t> bytes;
		int width = 0;
		int height = 0;
	};

	std::optional<PngBytes> exportAnimationFrame(
		const std::string & animationId,
		int group,
		int frame,
		const std::string & blitMode,
		std::optional<int> player);

	std::optional<PngBytes> exportImage(
		const std::string & imageId,
		const std::string & blitMode,
		std::optional<int> player);

	std::optional<std::vector<std::uint8_t>> exportRaw(const std::string & resourceName);
}
