/*
 * StoryTellerWorldOps.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: validation and execution of VCMI World Runtime patches.
 */
#pragma once

#include "../lib/json/JsonNode.h"

#include <functional>
#include <map>
#include <set>
#include <string>

class StoryTellerWorldApi;

struct StoryTellerWorldOpError
{
	std::string code;
	std::string message;
	JsonNode details;
};

class StoryTellerWorldOps
{
public:
	explicit StoryTellerWorldOps(StoryTellerWorldApi & api);

	bool validateBatch(const JsonNode & ops, JsonNode & refusal);
	bool applyBatch(const JsonNode & ops, JsonNode & results, StoryTellerWorldOpError & error);

private:
	using ValidateFn = std::function<bool(const JsonNode &, StoryTellerWorldOpError &)>;
	using ApplyFn = std::function<bool(const JsonNode &, JsonNode &, StoryTellerWorldOpError &)>;
	struct Handler
	{
		ValidateFn validate;
		ApplyFn apply;
	};

	StoryTellerWorldApi & api;
	std::map<std::string, Handler> handlers;
	std::set<std::string> plannedStoryIds;
	int nextAutoStoryId = 1;
	int nextFallbackUid = 1;

	bool validateSpawnObject(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySpawnObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateRemoveObject(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyRemoveObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateMoveObject(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyMoveObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateUpdateObject(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyUpdateObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateGrantResources(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyGrantResources(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateGrantUnits(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyGrantUnits(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetFog(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetFog(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetTileTerrain(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetTileTerrain(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetTileRoad(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetTileRoad(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetTileRiver(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetTileRiver(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetTileFlags(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetTileFlags(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateSetHeroArmy(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applySetHeroArmy(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateHeroOp(const JsonNode & op, StoryTellerWorldOpError & error);
	bool applyHeroOp(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error);
	bool validateArmyField(const JsonNode & army, bool allowEmpty, StoryTellerWorldOpError & error) const;
};
