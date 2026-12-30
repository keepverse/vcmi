/*
 * StoryTellerAssetCatalog.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: asset and animation index over the live VCMI filesystem.
 */
#pragma once

#include "../lib/json/JsonNode.h"

#include <string>

namespace StoryTellerAssetCatalog
{
	JsonNode buildIndex(const std::string & kind, const std::string & query);
	JsonNode buildCatalog();
	JsonNode describeAnimation(const std::string & animationId, int frameDurationMs);
	JsonNode describeImage(const std::string & imageId);
}
