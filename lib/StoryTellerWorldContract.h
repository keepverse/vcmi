/*
 * StoryTellerWorldContract.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared constants/helpers for the VCMI World Runtime API.
 * Contract source of truth is srcs/story-teller/contracts/vcmi-world.schema.json; these
 * helpers must stay in sync with it (generated/checked in CI when the schema is added).
 */
#pragma once

#include "json/JsonNode.h"
#include "constants/EntityIdentifiers.h"

#include <cstdint>
#include <string>
#include <vector>

namespace StoryTellerWorld
{
	constexpr int PROTOCOL_VERSION = 1;
	constexpr size_t MAX_BATCH_OPS = 64;
	constexpr size_t OUTBOX_CAPACITY = 512;
	constexpr size_t IDEMPOTENCY_CAPACITY = 256;
	constexpr size_t MAX_BODY_BYTES = 1024 * 1024;
	constexpr size_t MAX_HEADER_BYTES = 16 * 1024;
	constexpr size_t MAX_TILE_EDIT_TILES = 512;

	DLL_LINKAGE bool isValidStoryId(const std::string & value);
	DLL_LINKAGE std::string storyIdFromInstanceName(const std::string & instanceName);
	DLL_LINKAGE std::string objectKeyFromInstanceName(const std::string & instanceName);
	DLL_LINKAGE std::string instanceNameFromObjectKey(const std::string & objectKey);
	DLL_LINKAGE std::string makeStoryInstanceName(const std::string & storyId, const std::string & uidSuffix);
	DLL_LINKAGE std::string uidSuffixFromInstanceName(const std::string & instanceName);
	DLL_LINKAGE bool terrainIdFromName(const std::string & name, TerrainId & out);
	DLL_LINKAGE const char * terrainName(TerrainId id);
	DLL_LINKAGE bool roadIdFromName(const std::string & name, RoadId & out);
	DLL_LINKAGE const char * roadName(RoadId id);
	DLL_LINKAGE bool riverIdFromName(const std::string & name, RiverId & out);
	DLL_LINKAGE const char * riverName(RiverId id);
	DLL_LINKAGE bool constantTimeEquals(const std::string & a, const std::string & b);
	DLL_LINKAGE std::string fnv1a64Hex(const std::string & data);

	DLL_LINKAGE JsonNode makeObject();
	DLL_LINKAGE JsonNode makeArray();
	DLL_LINKAGE JsonNode makeErrorEnvelope(const std::string & code, const std::string & message, const JsonNode & details = JsonNode(), bool resyncRequired = false);
	DLL_LINKAGE JsonNode makeRefusalResult(const std::string & code, const std::string & message, const JsonNode & details = JsonNode());
	DLL_LINKAGE std::string compactJson(const JsonNode & node);
	DLL_LINKAGE bool isValidJson(const std::string & text);
}
