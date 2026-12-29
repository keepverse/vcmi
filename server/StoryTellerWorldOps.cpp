/*
 * StoryTellerWorldOps.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: validation and execution of VCMI World Runtime patches.
 */

#include "StdInc.h"
#include "StoryTellerWorldOps.h"

#include "CGameHandler.h"
#include "CVCMIServer.h"
#include "StoryTellerWorldContent.h"
#include "StoryTellerWorldServer.h"

#include "../lib/CPlayerState.h"
#include "../lib/GameConstants.h"
#include "../lib/GameLibrary.h"
#include "../lib/StartInfo.h"
#include "../lib/entities/hero/CHeroHandler.h"
#include "../lib/networkPacks/PacksForClient.h"
#include "../lib/networkPacks/StackLocation.h"
#include "../lib/constants/EntityIdentifiers.h"
#include "../lib/gameState/CGameState.h"
#include "../lib/mapping/CMap.h"
#include "../lib/mapping/TerrainTile.h"
#include "../lib/mapObjects/CGCreature.h"
#include "../lib/mapObjects/CGObjectInstance.h"
#include "../lib/mapObjects/CGHeroInstance.h"
#include "../lib/mapObjects/CGTownInstance.h"
#include "../lib/mapObjects/MiscObjects.h"
#include "../lib/mapObjects/army/CArmedInstance.h"
#include "../lib/mapObjects/army/CStackInstance.h"
#include "../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../lib/mapping/CMap.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <vector>

namespace
{
	using StoryTellerWorldOpError = ::StoryTellerWorldOpError;

	bool isJsonInt(const JsonNode & node, int64_t & out)
	{
		if (!node.isNumber())
			return false;
		const double value = node.Float();
		if (!std::isfinite(value) || value != std::floor(value))
			return false;
		out = node.Integer();
		return true;
	}

	bool hasField(const JsonNode & node, const std::string & key)
	{
		return node.isStruct() && node.Struct().find(key) != node.Struct().end();
	}

	bool checkFields(const JsonNode & op, std::initializer_list<const char *> allowed, StoryTellerWorldOpError & error)
	{
		if (!op.isStruct())
		{
			error.code = "invalid_request";
			error.message = "operation must be an object";
			return false;
		}
		for (const auto & [key, value] : op.Struct())
		{
			bool known = false;
			for (const char * candidate : allowed)
				if (key == candidate)
					known = true;
			if (!known)
			{
				error.code = "invalid_field";
				error.message = "Unsupported field \"" + key + "\"";
				JsonNode details = StoryTellerWorld::makeObject();
				details["field"] = JsonNode(key);
				error.details = details;
				return false;
			}
		}
		return true;
	}

	bool readPoint(const JsonNode & node, int3 & out)
	{
		if (!node.isStruct())
			return false;
		if (node.Struct().size() != 3 || !hasField(node, "x") || !hasField(node, "y") || !hasField(node, "z"))
			return false;
		int64_t x, y, z;
		if (!isJsonInt(node["x"], x) || !isJsonInt(node["y"], y) || !isJsonInt(node["z"], z))
			return false;
		out = int3(static_cast<int>(x), static_cast<int>(y), static_cast<int>(z));
		return true;
	}

	bool validPlayer(const CGameState & gs, int player, PlayerColor & out)
	{
		if (player < 0)
			return false;
		const PlayerColor color(player);
		if (!color.isValidPlayer() || gs.players.find(color) == gs.players.end())
			return false;
		out = color;
		return true;
	}

	std::shared_ptr<CGObjectInstance> findObject(CGameState & gs, const std::string & objectKey)
	{
		for (const auto & obj : gs.getMap().objects)
		{
			if (!obj)
				continue;
			if (StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName) == objectKey)
				return obj;
		}
		return nullptr;
	}

	bool isLegacyNumericObjectRef(const std::string & objectKey)
	{
		const std::string prefix = "vcmi:object:";
		if (objectKey.rfind(prefix, 0) != 0 || objectKey.size() <= prefix.size())
			return false;
		for (size_t i = prefix.size(); i < objectKey.size(); ++i)
			if (objectKey[i] < '0' || objectKey[i] > '9')
				return false;
		return true;
	}

	bool storyIdExists(CGameState & gs, const std::string & storyId)
	{
		for (const auto & obj : gs.getMap().objects)
		{
			if (!obj)
				continue;
			if (StoryTellerWorld::storyIdFromInstanceName(obj->instanceName) == storyId)
				return true;
		}
		return false;
	}

	bool objectHasKey(const CGameState & gs, const std::string & instanceName)
	{
		for (const auto & obj : gs.getMap().objects)
			if (obj && obj->instanceName == instanceName)
				return true;
		return false;
	}

	bool passableHeroTile(const CMap & map, const int3 & pos)
	{
		if (!map.isInTheMap(pos))
			return false;
		const TerrainTile & tile = map.getTile(pos);
		return tile.isLand() && tile.entrableTerrain() && !tile.blocked();
	}

	bool validateTileEditTiles(const JsonNode & op, const CGameState & gs, std::vector<int3> & out, StoryTellerWorldOpError & error)
	{
		if (!op["tiles"].isVector() || op["tiles"].Vector().empty() || op["tiles"].Vector().size() > StoryTellerWorld::MAX_TILE_EDIT_TILES)
		{
			error = {"invalid_field", "tiles must contain between 1 and " + std::to_string(StoryTellerWorld::MAX_TILE_EDIT_TILES) + " coordinates", JsonNode()};
			return false;
		}
		const CMap & map = gs.getMap();
		out.clear();
		out.reserve(op["tiles"].Vector().size());
		for (const JsonNode & cell : op["tiles"].Vector())
		{
			int3 pos;
			if (!readPoint(cell, pos))
			{
				error = {"invalid_position", "tile must be integer {x,y,z}", JsonNode()};
				return false;
			}
			if (!map.isInTheMap(pos))
			{
				error = {"invalid_position", "tile is outside the map", JsonNode()};
				return false;
			}
			const TerrainTile & tile = map.getTile(pos);
			if (!tile.visitableObjects.empty() || !tile.blockingObjects.empty())
			{
				JsonNode details = StoryTellerWorld::makeObject();
				details["x"] = JsonNode(pos.x);
				details["y"] = JsonNode(pos.y);
				details["z"] = JsonNode(pos.z);
				error = {"occupied", "tile has objects and cannot be edited", details};
				return false;
			}
			out.push_back(pos);
		}
		return true;
	}

	bool readDirectionField(const JsonNode & op, ui8 & out, StoryTellerWorldOpError & error)
	{
		out = 0;
		if (!hasField(op, "direction"))
			return true;
		int64_t direction = 0;
		if (!isJsonInt(op["direction"], direction) || direction < 0 || direction > 3)
		{
			error = {"invalid_field", "direction must be an integer between 0 and 3", JsonNode()};
			return false;
		}
		out = static_cast<ui8>(direction);
		return true;
	}

	bool fillTilePositions(JsonNode & details, const std::vector<int3> & positions)
	{
		JsonNode changed = StoryTellerWorld::makeArray();
		for (const int3 & pos : positions)
		{
			JsonNode cell = StoryTellerWorld::makeObject();
			cell["x"] = JsonNode(pos.x);
			cell["y"] = JsonNode(pos.y);
			cell["z"] = JsonNode(pos.z);
			changed.Vector().push_back(cell);
		}
		details["changedTiles"] = changed;
		details["count"] = JsonNode(static_cast<int64_t>(positions.size()));
		return true;
	}

	bool resolveContentCreature(const WorldContentEntry & entry, int & creatureId)
	{
		if (entry.creatureId >= 0)
		{
			creatureId = entry.creatureId;
			return CreatureID(creatureId).toCreature() != nullptr;
		}
		if (!entry.creatureIdentifier.empty())
		{
			try
			{
				const si32 decoded = CreatureID::decode(entry.creatureIdentifier);
				if (decoded >= 0 && CreatureID(decoded).toCreature() != nullptr)
				{
					creatureId = decoded;
					return true;
				}
			}
			catch (const std::exception &)
			{
				return false;
			}
		}
		return false;
	}
}

StoryTellerWorldOps::StoryTellerWorldOps(StoryTellerWorldApi & api) : api(api)
{
	handlers["spawn_object"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSpawnObject(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySpawnObject(op, details, error); },
	};
	handlers["remove_object"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateRemoveObject(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyRemoveObject(op, details, error); },
	};
	handlers["move_object"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateMoveObject(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyMoveObject(op, details, error); },
	};
	handlers["update_object"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateUpdateObject(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyUpdateObject(op, details, error); },
	};
	handlers["grant_resources"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateGrantResources(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyGrantResources(op, details, error); },
	};
	handlers["grant_units"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateGrantUnits(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyGrantUnits(op, details, error); },
	};
	handlers["set_fog"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetFog(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetFog(op, details, error); },
	};
	handlers["set_hero_army"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetHeroArmy(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetHeroArmy(op, details, error); },
	};
	handlers["set_tile_terrain"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetTileTerrain(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetTileTerrain(op, details, error); },
	};
	handlers["set_tile_road"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetTileRoad(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetTileRoad(op, details, error); },
	};
	handlers["set_tile_river"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetTileRiver(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetTileRiver(op, details, error); },
	};
	handlers["set_tile_flags"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateSetTileFlags(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applySetTileFlags(op, details, error); },
	};
	handlers["spawn_hero"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateHeroOp(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyHeroOp(op, details, error); },
	};
	handlers["respawn_hero"] = {
		[this](const JsonNode & op, StoryTellerWorldOpError & error) { return validateHeroOp(op, error); },
		[this](const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error) { return applyHeroOp(op, details, error); },
	};
}

bool StoryTellerWorldOps::validateBatch(const JsonNode & ops, JsonNode & refusal)
{
	plannedStoryIds.clear();
	auto reject = [&](const StoryTellerWorldOpError & error)
	{
		refusal = StoryTellerWorld::makeRefusalResult(
			error.code.empty() ? "invalid_request" : error.code,
			error.message.empty() ? "operation validation failed" : error.message,
			error.details);
		return false;
	};
	if (!ops.isVector() || ops.Vector().empty())
		return reject({"invalid_request", "ops must be a non-empty array", JsonNode()});
	if (ops.Vector().size() > StoryTellerWorld::MAX_BATCH_OPS)
		return reject({"invalid_request", "too many operations in batch", JsonNode()});
	for (const JsonNode & op : ops.Vector())
	{
		if (!op.isStruct() || !op["op"].isString())
			return reject({"invalid_field", "each operation must be an object with a string \"op\"", JsonNode()});
		const std::string name = op["op"].String();
		auto it = handlers.find(name);
		if (it == handlers.end())
		{
			JsonNode details = StoryTellerWorld::makeObject();
			details["op"] = JsonNode(name);
			StoryTellerWorldOpError error{"unsupported_operation", "Unsupported operation \"" + name + "\"", details};
			return reject(error);
		}
		StoryTellerWorldOpError error;
		if (!it->second.validate(op, error))
			return reject(error);
	}
	return true;
}

bool StoryTellerWorldOps::applyBatch(const JsonNode & ops, JsonNode & results, StoryTellerWorldOpError & error)
{
	results = StoryTellerWorld::makeArray();
	for (const JsonNode & op : ops.Vector())
	{
		const std::string name = op["op"].String();
		auto it = handlers.find(name);
		if (it == handlers.end())
		{
			error = {"apply_failed", "handler disappeared for operation \"" + name + "\"", JsonNode()};
			return false;
		}
		// Test seam for deterministic post-validation apply_failed contract coverage.
		const char * failStoryId = std::getenv("STORY_TELLER_WORLD_TEST_FAIL_AT_STORY_ID");
		if (failStoryId && *failStoryId && op["storyId"].isString() && op["storyId"].String() == failStoryId)
		{
			error = {"apply_failed", "injected apply failure for operation \"" + name + "\"", JsonNode()};
			return false;
		}
		JsonNode details = StoryTellerWorld::makeObject();
		StoryTellerWorldOpError opError;
		bool ok = false;
		try
		{
			ok = it->second.apply(op, details, opError);
		}
		catch (const std::exception & e)
		{
			error = {"apply_failed", std::string("operation \"") + name + "\" failed: " + e.what(), JsonNode()};
			return false;
		}
		if (!ok)
		{
			error = opError.code.empty() ? StoryTellerWorldOpError{"apply_failed", "operation \"" + name + "\" failed", opError.details} : opError;
			return false;
		}
		results.Vector().push_back(details);
	}
	return true;
}

bool StoryTellerWorldOps::validateSpawnObject(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "contentRef", "position", "owner", "count", "storyId"}, error))
		return false;
	if (!op["contentRef"].isString())
	{
		error = {"invalid_field", "contentRef must be a string", JsonNode()};
		return false;
	}
	WorldContentEntry entry;
	if (!api.contentRegistry().resolve(op["contentRef"].String(), entry))
	{
		error = {"unknown_content", "Unknown contentRef \"" + op["contentRef"].String() + "\"", JsonNode()};
		return false;
	}
	if (entry.kind != "monster" && entry.kind != "object")
	{
		error = {"unknown_content", "contentRef is not spawnable", JsonNode()};
		return false;
	}
	int3 pos;
	if (!op["position"].isStruct() || !readPoint(op["position"], pos))
	{
		error = {"invalid_position", "position must be integer {x,y,z}", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	CGameState & gs = *gh->gs;
	const CMap & map = gs.getMap();
	if (!map.isInTheMap(pos))
	{
		error = {"invalid_position", "position is outside the map", JsonNode()};
		return false;
	}
	if (entry.kind == "monster")
	{
		int resolvedCreature = -1;
		if (!resolveContentCreature(entry, resolvedCreature))
		{
			error = {"unknown_content", "manifest creature is not loaded in VCMI", JsonNode()};
			return false;
		}
	}
	else if (entry.kind == "object")
	{
		if (entry.mapObjectId < 0)
		{
			error = {"unknown_content", "object manifest entry has no mapObjectId", JsonNode()};
			return false;
		}
		try
		{
			LIBRARY->objtypeh->getHandlerFor(MapObjectID(entry.mapObjectId), MapObjectSubID(entry.subTypeId));
		}
		catch (const std::exception &)
		{
			error = {"unknown_content", "manifest object type is not loaded in VCMI", JsonNode()};
			return false;
		}
		if (entry.rpgItem && entry.mapObjectId != Obj::ARTIFACT && entry.mapObjectId != Obj::SPELL_SCROLL)
		{
			error = {"unknown_content", "manifest rpgItem is only valid for artifact objects", JsonNode()};
			return false;
		}
	}
	const TerrainTile & tile = map.getTile(pos);
	if (tile.blocked())
	{
		error = {"occupied", "position is blocked", JsonNode()};
		return false;
	}
	if (!tile.entrableTerrain() || tile.isWater())
	{
		error = {"invalid_position", "position is not passable land", JsonNode()};
		return false;
	}
	if (hasField(op, "owner"))
	{
		int64_t owner;
		PlayerColor color;
		if (!isJsonInt(op["owner"], owner) || !validPlayer(gs, static_cast<int>(owner), color))
		{
			error = {"invalid_player", "owner is not a valid player in this game", JsonNode()};
			return false;
		}
	}
	long long count = 1;
	if (hasField(op, "count"))
	{
		if (entry.kind != "monster" || !isJsonInt(op["count"], count) || count < 1 || count > 1000000)
		{
			error = {"invalid_amount", "count must be an integer between 1 and 1000000 for monsters", JsonNode()};
			return false;
		}
	}
	std::string storyId;
	if (hasField(op, "storyId"))
	{
		if (!op["storyId"].isString() || !StoryTellerWorld::isValidStoryId(op["storyId"].String()))
		{
			error = {"invalid_field", "storyId must match [A-Za-z0-9-]{1,64}", JsonNode()};
			return false;
		}
		storyId = op["storyId"].String();
		if (storyIdExists(gs, storyId) || plannedStoryIds.count(storyId))
		{
			error = {"invalid_field", "storyId already exists", JsonNode()};
			return false;
		}
		plannedStoryIds.insert(storyId);
	}
	return true;
}

bool StoryTellerWorldOps::applySpawnObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	WorldContentEntry entry;
	if (!api.contentRegistry().resolve(op["contentRef"].String(), entry))
		return false;
	int3 pos;
	if (!readPoint(op["position"], pos))
		return false;
	long long count = 1;
	if (hasField(op, "count"))
		isJsonInt(op["count"], count);
	std::string storyId;
	if (hasField(op, "storyId"))
		storyId = op["storyId"].String();
	if (storyId.empty())
	{
		do
		{
			storyId = "auto-" + std::to_string(nextAutoStoryId++);
		} while (storyIdExists(*gh->gs, storyId));
	}
	std::shared_ptr<CGObjectInstance> created;
	if (entry.kind == "monster")
	{
		int resolvedCreature = -1;
		if (!resolveContentCreature(entry, resolvedCreature))
			return false;
		created = gh->createNewObject(pos, Obj::MONSTER, MapObjectSubID(resolvedCreature));
		auto armed = std::dynamic_pointer_cast<CArmedInstance>(created);
		if (!armed)
			return false;
		armed->addToSlot(SlotID(0), std::make_unique<CStackInstance>(&gh->gameInfo(), CreatureID(resolvedCreature), static_cast<TQuantity>(count)));
	}
	else if (entry.kind == "object")
	{
		created = gh->createNewObject(pos, MapObjectID(entry.mapObjectId), MapObjectSubID(entry.subTypeId));
		if (entry.rpgItem)
		{
			auto * artifact = dynamic_cast<CGArtifact *>(created.get());
			if (!artifact)
				return false;
			artifact->setRpgItem(true);
		}
	}
	else
		return false;
	if (!created)
		return false;
	std::string uid = StoryTellerWorld::uidSuffixFromInstanceName(created->instanceName);
	if (uid.empty())
	{
		do
		{
			uid = std::to_string(nextFallbackUid++);
		} while (objectHasKey(*gh->gs, StoryTellerWorld::makeStoryInstanceName(storyId, uid)));
	}
	const std::string instanceName = StoryTellerWorld::makeStoryInstanceName(storyId, uid);
	if (objectHasKey(*gh->gs, instanceName))
		return false;
	created->instanceName = instanceName;
	PlayerColor ownerColor = PlayerColor::NEUTRAL;
	bool hasOwner = false;
	if (hasField(op, "owner"))
	{
		int64_t owner = 0;
		if (isJsonInt(op["owner"], owner) && validPlayer(*gh->gs, static_cast<int>(owner), ownerColor))
			hasOwner = true;
	}
	if (hasOwner)
		created->setOwner(ownerColor);
	gh->newObject(created, hasOwner ? ownerColor : PlayerColor::NEUTRAL);
	if (hasOwner && created->getOwner() != ownerColor)
		gh->setOwner(created.get(), ownerColor);
	details["storyId"] = JsonNode(storyId);
	details["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(instanceName));
	details["instanceName"] = JsonNode(instanceName);
	return true;
}

bool StoryTellerWorldOps::validateRemoveObject(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "objectKey"}, error))
		return false;
	if (!op["objectKey"].isString() || op["objectKey"].String().empty())
	{
		error = {"invalid_field", "objectKey must be a non-empty string", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	const std::string key = op["objectKey"].String();
	if (isLegacyNumericObjectRef(key))
	{
		error = {"legacy_object_ref_unsupported", "Numeric vcmi:object:<id> references are not supported; use objectKey/storyId", JsonNode()};
		return false;
	}
	if (plannedStoryIds.count(key))
		return true;
	auto obj = findObject(*gh->gs, key);
	if (!obj)
	{
		error = {"unknown_object", "Object \"" + key + "\" was not found", JsonNode()};
		return false;
	}
	if (obj->ID == Obj::HERO || obj->ID == Obj::TOWN)
	{
		error = {"forbidden_object", "heroes and towns cannot be removed in V1", JsonNode()};
		return false;
	}
	const bool storyObject = !StoryTellerWorld::storyIdFromInstanceName(obj->instanceName).empty();
	if (!storyObject && obj->ID != Obj::MONSTER && !obj->isRemovable())
	{
		error = {"forbidden_object", "Object is not removable in V1", JsonNode()};
		return false;
	}
	return true;
}

bool StoryTellerWorldOps::applyRemoveObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
		return false;
	const PlayerColor initiator = obj->getOwner().isValidPlayer() ? obj->getOwner() : PlayerColor::NEUTRAL;
	if (!gh->removeObject(obj.get(), initiator))
		return false;
	details["removed"] = JsonNode(true);
	return true;
}

bool StoryTellerWorldOps::validateMoveObject(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "objectKey", "position"}, error))
		return false;
	if (!op["objectKey"].isString() || op["objectKey"].String().empty())
	{
		error = {"invalid_field", "objectKey must be a non-empty string", JsonNode()};
		return false;
	}
	int3 pos;
	if (!op["position"].isStruct() || !readPoint(op["position"], pos))
	{
		error = {"invalid_position", "position must be integer {x,y,z}", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	if (isLegacyNumericObjectRef(op["objectKey"].String()))
	{
		error = {"legacy_object_ref_unsupported", "Numeric vcmi:object:<id> references are not supported; use objectKey/storyId", JsonNode()};
		return false;
	}
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
	{
		error = {"unknown_object", "Object \"" + op["objectKey"].String() + "\" was not found", JsonNode()};
		return false;
	}
	if (obj->ID == Obj::HERO || obj->ID == Obj::TOWN)
	{
		error = {"forbidden_object", "heroes and towns cannot be moved in V1", JsonNode()};
		return false;
	}
	const bool storyObject = !StoryTellerWorld::storyIdFromInstanceName(obj->instanceName).empty();
	if (!storyObject && obj->ID != Obj::MONSTER)
	{
		error = {"forbidden_object", "Object is not movable in V1", JsonNode()};
		return false;
	}
	const CMap & map = gh->gameState().getMap();
	if (!map.isInTheMap(pos))
	{
		error = {"invalid_position", "position is outside the map", JsonNode()};
		return false;
	}
	if (pos != obj->visitablePos())
	{
		const TerrainTile & tile = map.getTile(pos);
		if (tile.blocked())
		{
			error = {"occupied", "destination is blocked", JsonNode()};
			return false;
		}
		if (!tile.entrableTerrain())
		{
			error = {"invalid_position", "destination is not passable terrain", JsonNode()};
			return false;
		}
	}
	return true;
}

bool StoryTellerWorldOps::applyMoveObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
		return false;
	int3 pos;
	if (!readPoint(op["position"], pos))
		return false;
	const int3 oldAnchor = obj->anchorPos();
	const PlayerColor initiator = obj->getOwner().isValidPlayer() ? obj->getOwner() : PlayerColor::NEUTRAL;
	gh->changeObjPos(obj->id, pos, initiator);
	CMap & map = gh->gs->getMap();
	const int3 newAnchor = obj->anchorPos();
	const int3 dimensions(obj->getWidth(), obj->getHeight(), 1);
	auto recalc = [&](const int3 & anchor)
	{
		map.calculateGuardingGreaturePositions(anchor - dimensions - int3(1, 1, 0), anchor + int3(1, 1, 0));
	};
	recalc(oldAnchor);
	recalc(newAnchor);
	details["position"] = op["position"];
	return true;
}

bool StoryTellerWorldOps::validateArmyField(const JsonNode & army, bool allowEmpty, StoryTellerWorldOpError & error) const
{
	if (!army.isVector())
	{
		error = {"invalid_field", "army must be an array", JsonNode()};
		return false;
	}
	if (!allowEmpty && army.Vector().empty())
	{
		error = {"invalid_field", "army must contain at least one stack", JsonNode()};
		return false;
	}
	if (army.Vector().size() > GameConstants::ARMY_SIZE)
	{
		error = {"invalid_field", "army has too many stacks", JsonNode()};
		return false;
	}
	for (const JsonNode & stack : army.Vector())
	{
		if (!stack.isStruct() || !hasField(stack, "creatureRef") || !hasField(stack, "count") || !stack["creatureRef"].isString())
		{
			error = {"invalid_field", "army entry must be {creatureRef, count}", JsonNode()};
			return false;
		}
		WorldContentEntry entry;
		int resolvedCreature = -1;
		if (!api.contentRegistry().resolve(stack["creatureRef"].String(), entry) || (entry.kind != "creature" && entry.kind != "monster"))
		{
			error = {"unknown_content", "Unknown creature contentRef \"" + stack["creatureRef"].String() + "\"", JsonNode()};
			return false;
		}
		if (!resolveContentCreature(entry, resolvedCreature))
		{
			error = {"unknown_content", "Creature for contentRef \"" + stack["creatureRef"].String() + "\" is not loaded", JsonNode()};
			return false;
		}
		int64_t count = 0;
		if (!isJsonInt(stack["count"], count) || count < 1 || count > 1000000)
		{
			error = {"invalid_amount", "count must be an integer between 1 and 1000000", JsonNode()};
			return false;
		}
		for (const auto & [key, value] : stack.Struct())
			if (key != "creatureRef" && key != "count")
			{
				error = {"invalid_field", "Unsupported army entry field \"" + key + "\"", JsonNode()};
				return false;
			}
	}
	return true;
}

bool StoryTellerWorldOps::validateUpdateObject(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "objectKey", "owner", "army"}, error))
		return false;
	if (!op["objectKey"].isString() || op["objectKey"].String().empty())
	{
		error = {"invalid_field", "objectKey must be a non-empty string", JsonNode()};
		return false;
	}
	const bool hasOwner = hasField(op, "owner");
	const bool hasArmy = hasField(op, "army");
	if (!hasOwner && !hasArmy)
	{
		error = {"invalid_field", "update_object requires owner or army", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	if (isLegacyNumericObjectRef(op["objectKey"].String()))
	{
		error = {"legacy_object_ref_unsupported", "Numeric vcmi:object:<id> references are not supported; use objectKey/storyId", JsonNode()};
		return false;
	}
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
	{
		error = {"unknown_object", "Object \"" + op["objectKey"].String() + "\" was not found", JsonNode()};
		return false;
	}
	if (obj->ID == Obj::HERO || obj->ID == Obj::TOWN)
	{
		error = {"forbidden_object", "heroes and towns cannot be updated in V1", JsonNode()};
		return false;
	}
	if (hasOwner)
	{
		int64_t owner = 0;
		PlayerColor color;
		if (!isJsonInt(op["owner"], owner) || !validPlayer(*gh->gs, static_cast<int>(owner), color))
		{
			error = {"invalid_player", "owner is not a valid player in this game", JsonNode()};
			return false;
		}
		if (!obj->asOwnable())
		{
			error = {"forbidden_object", "Object is not ownable", JsonNode()};
			return false;
		}
	}
	if (hasArmy)
	{
		if (!dynamic_cast<const CArmedInstance *>(obj.get()))
		{
			error = {"forbidden_object", "Object is not an armed instance", JsonNode()};
			return false;
		}
		if (!validateArmyField(op["army"], false, error))
			return false;
	}
	return true;
}

bool StoryTellerWorldOps::applyUpdateObject(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
		return false;
	if (hasField(op, "owner"))
	{
		int64_t owner = 0;
		PlayerColor color;
		if (!isJsonInt(op["owner"], owner) || !validPlayer(*gh->gs, static_cast<int>(owner), color))
			return false;
		gh->setOwner(obj.get(), color);
		details["owner"] = JsonNode(static_cast<int>(owner));
	}
	if (hasField(op, "army"))
	{
		auto * armed = dynamic_cast<CArmedInstance *>(obj.get());
		if (!armed)
			return false;
		std::vector<SlotID> existing;
		for (const auto & [slot, stack] : armed->Slots())
			if (stack)
				existing.push_back(slot);
		for (const SlotID slot : existing)
			gh->eraseStack(StackLocation(armed->id, slot), true);
		int slotIndex = 0;
		for (const JsonNode & stack : op["army"].Vector())
		{
			WorldContentEntry entry;
			if (!api.contentRegistry().resolve(stack["creatureRef"].String(), entry))
				return false;
			int resolvedCreature = -1;
			if (!resolveContentCreature(entry, resolvedCreature))
				return false;
			int64_t count = 0;
			if (!isJsonInt(stack["count"], count))
				return false;
			if (!gh->insertNewStack(StackLocation(armed->id, SlotID(slotIndex)), CreatureID(resolvedCreature).toCreature(), static_cast<TQuantity>(count)))
				return false;
			slotIndex++;
		}
		details["armyStacks"] = JsonNode(slotIndex);
	}
	return true;
}

bool StoryTellerWorldOps::validateGrantResources(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "player", "resources"}, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
	{
		error = {"invalid_player", "player is not a valid player in this game", JsonNode()};
		return false;
	}
	if (!op["resources"].isStruct() || op["resources"].Struct().empty())
	{
		error = {"invalid_field", "resources must be a non-empty object", JsonNode()};
		return false;
	}
	static const std::set<std::string> allowed = {"gold", "wood", "mercury", "ore", "sulfur", "crystal", "gems"};
	for (const auto & [key, value] : op["resources"].Struct())
	{
		if (!allowed.count(key))
		{
			error = {"invalid_field", "Unsupported resource \"" + key + "\"", JsonNode()};
			return false;
		}
		int64_t amount = 0;
		if (!isJsonInt(value, amount) || amount < 1 || amount > 1000000000LL)
		{
			error = {"invalid_amount", "Resource amount must be an integer between 1 and 1000000000", JsonNode()};
			return false;
		}
	}
	return true;
}

bool StoryTellerWorldOps::applyGrantResources(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
		return false;
	auto mapResource = [](const std::string & key) -> EGameResID
	{
		if (key == "gold") return EGameResID::GOLD;
		if (key == "wood") return EGameResID::WOOD;
		if (key == "mercury") return EGameResID::MERCURY;
		if (key == "ore") return EGameResID::ORE;
		if (key == "sulfur") return EGameResID::SULFUR;
		if (key == "crystal") return EGameResID::CRYSTAL;
		return EGameResID::GEMS;
	};
	TResources resources;
	for (const auto & [key, value] : op["resources"].Struct())
	{
		int64_t amount = 0;
		if (!isJsonInt(value, amount))
			return false;
		resources[GameResID(mapResource(key))] += static_cast<int32_t>(amount);
	}
	gh->giveResources(color, resources);
	details["granted"] = JsonNode(true);
	return true;
}

bool StoryTellerWorldOps::validateGrantUnits(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "player", "army"}, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
	{
		error = {"invalid_player", "player is not a valid player in this game", JsonNode()};
		return false;
	}
	const auto * state = gh->gameState().getPlayerState(color);
	if (!state || state->status != EPlayerStatus::INGAME)
	{
		error = {"invalid_player", "player is not in game", JsonNode()};
		return false;
	}
	const auto heroes = state->getHeroes();
	const auto * hero = heroes.empty() ? nullptr : dynamic_cast<const CGHeroInstance *>(heroes.front());
	if (!hero || hero->getOwner() != color)
	{
		error = {"invalid_player", "player has no owned hero for grant_units", JsonNode()};
		return false;
	}
	if (!op["army"].isVector() || op["army"].Vector().empty() || op["army"].Vector().size() > GameConstants::ARMY_SIZE)
	{
		error = {"invalid_field", "army must contain between 1 and 7 stacks", JsonNode()};
		return false;
	}
	std::set<CreatureID> existingCreatures;
	for (const auto & [slot, stack] : hero->Slots())
		if (stack)
			existingCreatures.insert(stack->getCreatureID());
	int freeSlots = GameConstants::ARMY_SIZE - static_cast<int>(existingCreatures.size());
	std::set<int> newCreatures;
	for (const JsonNode & stack : op["army"].Vector())
	{
		if (!stack.isStruct() || !hasField(stack, "creature") || !hasField(stack, "count"))
		{
			error = {"invalid_field", "army entry must be {creature, count}", JsonNode()};
			return false;
		}
		for (const auto & [key, value] : stack.Struct())
		{
			if (key != "creature" && key != "count")
			{
				error = {"invalid_field", "Unsupported army entry field \"" + key + "\"", JsonNode()};
				return false;
			}
		}
		int64_t creatureId = -1;
		int64_t count = 0;
		if (!isJsonInt(stack["creature"], creatureId) || creatureId < 0 || creatureId > 100000)
		{
			error = {"invalid_field", "army creature must be a non-negative integer id", JsonNode()};
			return false;
		}
		if (!isJsonInt(stack["count"], count) || count < 1 || count > 1000000)
		{
			error = {"invalid_amount", "army count must be an integer between 1 and 1000000", JsonNode()};
			return false;
		}
		const CCreature * creature = nullptr;
		try
		{
			creature = CreatureID(static_cast<int>(creatureId)).toCreature();
		}
		catch (const std::exception &)
		{
			creature = nullptr;
		}
		if (!creature)
		{
			error = {"unknown_content", "army creature is not a loaded VCMI creature", JsonNode()};
			return false;
		}
		const int creatureNum = static_cast<int>(creatureId);
		if (!existingCreatures.count(CreatureID(creatureNum)) && newCreatures.insert(creatureNum).second)
		{
			if (freeSlots <= 0)
			{
				error = {"invalid_field", "hero has no free army slot for grant_units", JsonNode()};
				return false;
			}
			freeSlots--;
		}
	}
	return true;
}

bool StoryTellerWorldOps::applyGrantUnits(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
		return false;
	const auto * state = gh->gameState().getPlayerState(color);
	const auto heroes = state ? state->getHeroes() : std::vector<const CGHeroInstance *>();
	auto * hero = heroes.empty() ? nullptr : dynamic_cast<CGHeroInstance *>(const_cast<CGHeroInstance *>(heroes.front()));
	if (!hero)
		return false;
	bool granted = false;
	for (const JsonNode & stack : op["army"].Vector())
	{
		int64_t creatureId = -1;
		int64_t count = 0;
		if (!isJsonInt(stack["creature"], creatureId) || !isJsonInt(stack["count"], count))
			return false;
		const CCreature * creature = CreatureID(static_cast<int>(creatureId)).toCreature();
		if (!creature)
			return false;
		const SlotID slot = hero->getSlotFor(creature);
		if (!slot.validSlot())
			return false;
		if (!gh->addToSlot(StackLocation(hero->id, slot), creature, static_cast<TQuantity>(count)))
			return false;
		granted = true;
	}
	if (!granted)
		return false;
	details["granted"] = JsonNode(true);
	details["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(hero->instanceName));
	details["armyStacks"] = JsonNode(static_cast<int64_t>(hero->stacksCount()));
	return true;
}

bool StoryTellerWorldOps::validateSetFog(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "player", "tiles", "visibility"}, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
	{
		error = {"invalid_player", "player is not a valid player in this game", JsonNode()};
		return false;
	}
	if (!op["visibility"].isString() || (op["visibility"].String() != "visible" && op["visibility"].String() != "hidden"))
	{
		error = {"invalid_field", "visibility must be \"visible\" or \"hidden\"", JsonNode()};
		return false;
	}
	if (!op["tiles"].isVector() || op["tiles"].Vector().empty() || op["tiles"].Vector().size() > 4096)
	{
		error = {"invalid_field", "tiles must contain between 1 and 4096 coordinates", JsonNode()};
		return false;
	}
	const CMap & map = gh->gameState().getMap();
	for (const JsonNode & cell : op["tiles"].Vector())
	{
		int3 pos;
		if (!readPoint(cell, pos))
		{
			error = {"invalid_position", "tile must be integer {x,y,z}", JsonNode()};
			return false;
		}
		if (!map.isInTheMap(pos))
		{
			error = {"invalid_position", "tile is outside the map", JsonNode()};
			return false;
		}
	}
	return true;
}

bool StoryTellerWorldOps::applySetFog(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
		return false;
	const bool visible = op["visibility"].String() == "visible";
	const ETileVisibility mode = visible ? ETileVisibility::REVEALED : ETileVisibility::HIDDEN;
	std::vector<int3> tiles;
	FowTilesType tileSet;
	for (const JsonNode & cell : op["tiles"].Vector())
	{
		int3 pos;
		if (!readPoint(cell, pos))
			return false;
		tiles.push_back(pos);
		tileSet.insert(pos);
	}
	std::vector<bool> before;
	before.reserve(tiles.size());
	for (const int3 & pos : tiles)
		before.push_back(gh->gameState().isVisibleFor(pos, color));
	gh->changeFogOfWar(tileSet, color, mode);
	JsonNode changedTiles = StoryTellerWorld::makeArray();
	for (size_t i = 0; i < tiles.size(); ++i)
	{
		const bool after = gh->gameState().isVisibleFor(tiles[i], color);
		if (after != before[i])
		{
			JsonNode entry = StoryTellerWorld::makeObject();
			entry["x"] = JsonNode(tiles[i].x);
			entry["y"] = JsonNode(tiles[i].y);
			entry["z"] = JsonNode(tiles[i].z);
			changedTiles.Vector().push_back(entry);
		}
	}
	details["changed"] = JsonNode(!changedTiles.Vector().empty());
	details["changedTiles"] = changedTiles;
	return true;
}

bool StoryTellerWorldOps::validateSetHeroArmy(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "objectKey", "army"}, error))
		return false;
	if (!op["objectKey"].isString() || op["objectKey"].String().empty())
	{
		error = {"invalid_field", "objectKey must be a non-empty string", JsonNode()};
		return false;
	}
	if (isLegacyNumericObjectRef(op["objectKey"].String()))
	{
		error = {"legacy_object_ref_unsupported", "Numeric vcmi:object:<id> references are not supported; use objectKey/storyId", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
	{
		error = {"unknown_object", "Object \"" + op["objectKey"].String() + "\" was not found", JsonNode()};
		return false;
	}
	if (obj->ID != Obj::HERO)
	{
		error = {"forbidden_object", "set_hero_army requires a hero object", JsonNode()};
		return false;
	}
	const auto * hero = dynamic_cast<const CGHeroInstance *>(obj.get());
	if (!hero)
	{
		error = {"forbidden_object", "set_hero_army requires a hero object", JsonNode()};
		return false;
	}
	if (!hero->getOwner().isValidPlayer())
	{
		error = {"forbidden_object", "set_hero_army requires an owned hero", JsonNode()};
		return false;
	}
	if (!hasField(op, "army") || !validateArmyField(op["army"], false, error))
		return false;
	return true;
}

bool StoryTellerWorldOps::validateSetTileTerrain(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "tiles", "terrain"}, error))
		return false;
	if (!op["terrain"].isString())
	{
		error = {"invalid_field", "terrain must be a string", JsonNode()};
		return false;
	}
	TerrainId terrain;
	if (!StoryTellerWorld::terrainIdFromName(op["terrain"].String(), terrain))
	{
		error = {"invalid_field", "Unsupported terrain \"" + op["terrain"].String() + "\"", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	std::vector<int3> positions;
	return validateTileEditTiles(op, *gh->gs, positions, error);
}

bool StoryTellerWorldOps::applySetTileTerrain(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	std::vector<int3> positions;
	if (!validateTileEditTiles(op, *gh->gs, positions, error))
		return false;
	TerrainId terrain;
	if (!StoryTellerWorld::terrainIdFromName(op["terrain"].String(), terrain))
		return false;
	StoryTellerWorldTileChange pack;
	for (const int3 & pos : positions)
	{
		StoryTellerWorldTileChangeEntry entry;
		entry.pos = pos;
		entry.setTerrain = true;
		entry.terrain = terrain;
		pack.tiles.push_back(entry);
	}
	gh->sendAndApply(pack);
	fillTilePositions(details, positions);
	details["terrain"] = JsonNode(op["terrain"].String());
	return true;
}

bool StoryTellerWorldOps::validateSetTileRoad(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "tiles", "road", "direction"}, error))
		return false;
	if (!op["road"].isString())
	{
		error = {"invalid_field", "road must be a string", JsonNode()};
		return false;
	}
	RoadId road;
	if (!StoryTellerWorld::roadIdFromName(op["road"].String(), road))
	{
		error = {"invalid_field", "Unsupported road \"" + op["road"].String() + "\"", JsonNode()};
		return false;
	}
	ui8 direction = 0;
	if (!readDirectionField(op, direction, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	std::vector<int3> positions;
	return validateTileEditTiles(op, *gh->gs, positions, error);
}

bool StoryTellerWorldOps::applySetTileRoad(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	std::vector<int3> positions;
	if (!validateTileEditTiles(op, *gh->gs, positions, error))
		return false;
	RoadId road;
	if (!StoryTellerWorld::roadIdFromName(op["road"].String(), road))
		return false;
	ui8 direction = 0;
	if (!readDirectionField(op, direction, error))
		return false;
	StoryTellerWorldTileChange pack;
	for (const int3 & pos : positions)
	{
		StoryTellerWorldTileChangeEntry entry;
		entry.pos = pos;
		entry.setRoad = true;
		entry.road = road;
		entry.roadDir = direction;
		pack.tiles.push_back(entry);
	}
	gh->sendAndApply(pack);
	fillTilePositions(details, positions);
	details["road"] = JsonNode(op["road"].String());
	details["direction"] = JsonNode(static_cast<int64_t>(direction));
	return true;
}

bool StoryTellerWorldOps::validateSetTileRiver(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "tiles", "river", "direction"}, error))
		return false;
	if (!op["river"].isString())
	{
		error = {"invalid_field", "river must be a string", JsonNode()};
		return false;
	}
	RiverId river;
	if (!StoryTellerWorld::riverIdFromName(op["river"].String(), river))
	{
		error = {"invalid_field", "Unsupported river \"" + op["river"].String() + "\"", JsonNode()};
		return false;
	}
	ui8 direction = 0;
	if (!readDirectionField(op, direction, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	std::vector<int3> positions;
	return validateTileEditTiles(op, *gh->gs, positions, error);
}

bool StoryTellerWorldOps::applySetTileRiver(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	std::vector<int3> positions;
	if (!validateTileEditTiles(op, *gh->gs, positions, error))
		return false;
	RiverId river;
	if (!StoryTellerWorld::riverIdFromName(op["river"].String(), river))
		return false;
	ui8 direction = 0;
	if (!readDirectionField(op, direction, error))
		return false;
	StoryTellerWorldTileChange pack;
	for (const int3 & pos : positions)
	{
		StoryTellerWorldTileChangeEntry entry;
		entry.pos = pos;
		entry.setRiver = true;
		entry.river = river;
		entry.riverDir = direction;
		pack.tiles.push_back(entry);
	}
	gh->sendAndApply(pack);
	fillTilePositions(details, positions);
	details["river"] = JsonNode(op["river"].String());
	details["direction"] = JsonNode(static_cast<int64_t>(direction));
	return true;
}

bool StoryTellerWorldOps::validateSetTileFlags(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "tiles", "terrainView", "terrainRotation", "riverRotation", "roadRotation", "coastal", "favorableWinds"}, error))
		return false;
	bool anyField = false;
	if (hasField(op, "terrainView"))
	{
		int64_t view = 0;
		if (!isJsonInt(op["terrainView"], view) || view < 0 || view > 255)
		{
			error = {"invalid_field", "terrainView must be an integer between 0 and 255", JsonNode()};
			return false;
		}
		anyField = true;
	}
	for (const char * rotationField : {"terrainRotation", "riverRotation", "roadRotation"})
	{
		if (!hasField(op, rotationField))
			continue;
		int64_t rotation = 0;
		if (!isJsonInt(op[rotationField], rotation) || rotation < 0 || rotation > 3)
		{
			error = {"invalid_field", std::string(rotationField) + " must be an integer between 0 and 3", JsonNode()};
			return false;
		}
		anyField = true;
	}
	for (const char * boolField : {"coastal", "favorableWinds"})
	{
		if (!hasField(op, boolField))
			continue;
		if (!op[boolField].isBool())
		{
			error = {"invalid_field", std::string(boolField) + " must be a boolean", JsonNode()};
			return false;
		}
		anyField = true;
	}
	if (!anyField)
	{
		error = {"invalid_field", "set_tile_flags requires at least one appearance field", JsonNode()};
		return false;
	}
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	std::vector<int3> positions;
	return validateTileEditTiles(op, *gh->gs, positions, error);
}

bool StoryTellerWorldOps::applySetTileFlags(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	if (!validateSetTileFlags(op, error))
		return false;
	std::vector<int3> positions;
	if (!validateTileEditTiles(op, *gh->gs, positions, error))
		return false;
	const bool setTerrainView = hasField(op, "terrainView");
	const bool setTerrainRotation = hasField(op, "terrainRotation");
	const bool setRiverRotation = hasField(op, "riverRotation");
	const bool setRoadRotation = hasField(op, "roadRotation");
	const bool setCoastal = hasField(op, "coastal");
	const bool setFavorableWinds = hasField(op, "favorableWinds");
	const ui8 terrainView = setTerrainView ? static_cast<ui8>(op["terrainView"].Integer()) : 0;
	const ui8 terrainRotation = setTerrainRotation ? static_cast<ui8>(op["terrainRotation"].Integer()) : 0;
	const ui8 riverRotation = setRiverRotation ? static_cast<ui8>(op["riverRotation"].Integer()) : 0;
	const ui8 roadRotation = setRoadRotation ? static_cast<ui8>(op["roadRotation"].Integer()) : 0;
	const bool coastal = setCoastal && op["coastal"].Bool();
	const bool favorableWinds = setFavorableWinds && op["favorableWinds"].Bool();
	const bool setExtFlags = setTerrainRotation || setRiverRotation || setRoadRotation || setCoastal || setFavorableWinds;
	StoryTellerWorldTileFlagsChange pack;
	const CMap & map = gh->gs->getMap();
	for (const int3 & pos : positions)
	{
		StoryTellerWorldTileFlagsChangeEntry entry;
		entry.pos = pos;
		entry.setTerrainView = setTerrainView;
		entry.terrainView = terrainView;
		if (setExtFlags)
		{
			ui8 flags = map.getTile(pos).extTileFlags;
			if (setTerrainRotation)
				flags = static_cast<ui8>((flags & 0xFC) | (terrainRotation & 0x03));
			if (setRiverRotation)
				flags = static_cast<ui8>((flags & 0xF3) | ((riverRotation & 0x03) << 2));
			if (setRoadRotation)
				flags = static_cast<ui8>((flags & 0xCF) | ((roadRotation & 0x03) << 4));
			if (setCoastal)
				flags = coastal ? static_cast<ui8>(flags | 0x40) : static_cast<ui8>(flags & ~0x40);
			if (setFavorableWinds)
				flags = favorableWinds ? static_cast<ui8>(flags | 0x80) : static_cast<ui8>(flags & ~0x80);
			entry.setExtFlags = true;
			entry.extTileFlags = flags;
		}
		pack.tiles.push_back(entry);
	}
	gh->sendAndApply(pack);
	fillTilePositions(details, positions);
	if (setTerrainView)
		details["terrainView"] = JsonNode(static_cast<int64_t>(terrainView));
	if (setTerrainRotation)
		details["terrainRotation"] = JsonNode(static_cast<int64_t>(terrainRotation));
	if (setRiverRotation)
		details["riverRotation"] = JsonNode(static_cast<int64_t>(riverRotation));
	if (setRoadRotation)
		details["roadRotation"] = JsonNode(static_cast<int64_t>(roadRotation));
	if (setCoastal)
		details["coastal"] = JsonNode(coastal);
	if (setFavorableWinds)
		details["favorableWinds"] = JsonNode(favorableWinds);
	return true;
}

bool StoryTellerWorldOps::applySetHeroArmy(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	auto obj = findObject(*gh->gs, op["objectKey"].String());
	if (!obj)
		return false;
	auto * armed = dynamic_cast<CArmedInstance *>(obj.get());
	if (!armed)
		return false;
	std::vector<SlotID> existing;
	for (const auto & [slot, stack] : armed->Slots())
		if (stack)
			existing.push_back(slot);
	for (const SlotID slot : existing)
		gh->eraseStack(StackLocation(armed->id, slot), true);
	int slotIndex = 0;
	for (const JsonNode & stack : op["army"].Vector())
	{
		WorldContentEntry entry;
		if (!api.contentRegistry().resolve(stack["creatureRef"].String(), entry))
			return false;
		int resolvedCreature = -1;
		if (!resolveContentCreature(entry, resolvedCreature))
			return false;
		int64_t count = 0;
		if (!isJsonInt(stack["count"], count))
			return false;
		if (!gh->insertNewStack(StackLocation(armed->id, SlotID(slotIndex)), CreatureID(resolvedCreature).toCreature(), static_cast<TQuantity>(count)))
			return false;
		slotIndex++;
	}
	details["objectKey"] = JsonNode(op["objectKey"].String());
	details["armyStacks"] = JsonNode(slotIndex);
	return true;
}

bool StoryTellerWorldOps::validateHeroOp(const JsonNode & op, StoryTellerWorldOpError & error)
{
	if (!checkFields(op, {"op", "player", "heroType", "position", "army"}, error))
		return false;
	auto gh = api.serverRef().gh;
	if (!gh)
	{
		error = {"not_ready", "game is not ready", JsonNode()};
		return false;
	}
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
	{
		error = {"invalid_player", "player is not a valid player in this game", JsonNode()};
		return false;
	}
	if (gh->gameState().getPlayerState(color)->status != EPlayerStatus::INGAME)
	{
		error = {"invalid_player", "player is not in game", JsonNode()};
		return false;
	}
	if (hasField(op, "heroType"))
	{
		int64_t heroType = -1;
		if (!isJsonInt(op["heroType"], heroType) || heroType < 0 || heroType >= LIBRARY->heroh->size())
		{
			error = {"invalid_field", "heroType is not a valid hero type", JsonNode()};
			return false;
		}
		try
		{
			if (!LIBRARY->heroh->getById(HeroTypeID(static_cast<int>(heroType))))
			{
				error = {"invalid_field", "heroType is not a valid hero type", JsonNode()};
				return false;
			}
		}
		catch (const std::exception &)
		{
			error = {"invalid_field", "heroType is not a valid hero type", JsonNode()};
			return false;
		}
	}
	if (hasField(op, "position"))
	{
		int3 pos;
		if (!readPoint(op["position"], pos) || !passableHeroTile(gh->gameState().getMap(), pos))
		{
			error = {"invalid_position", "position is not a passable hero tile", JsonNode()};
			return false;
		}
	}
	if (hasField(op, "army") && !validateArmyField(op["army"], true, error))
		return false;
	return true;
}

bool StoryTellerWorldOps::applyHeroOp(const JsonNode & op, JsonNode & details, StoryTellerWorldOpError & error)
{
	auto gh = api.serverRef().gh;
	if (!gh)
		return false;
	int64_t playerNum = 0;
	PlayerColor color;
	if (!isJsonInt(op["player"], playerNum) || !validPlayer(*gh->gs, static_cast<int>(playerNum), color))
		return false;
	std::set<std::string> existingHeroKeys;
	if (gh->gs)
	{
		for (const auto & obj : gh->gs->getMap().objects)
			if (obj && obj->ID == Obj::HERO && obj->getOwner().isValidPlayer() && obj->getOwner().getNum() == static_cast<int>(playerNum))
				existingHeroKeys.insert(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
	}
	JsonNode params = StoryTellerWorld::makeObject();
	if (hasField(op, "heroType"))
		params["heroType"] = op["heroType"];
	if (hasField(op, "position"))
		params["position"] = op["position"];
	if (hasField(op, "army"))
	{
		JsonNode army = StoryTellerWorld::makeArray();
		for (const JsonNode & stack : op["army"].Vector())
		{
			WorldContentEntry entry;
			if (!api.contentRegistry().resolve(stack["creatureRef"].String(), entry))
				return false;
			int resolvedCreature = -1;
			if (!resolveContentCreature(entry, resolvedCreature))
				return false;
			int64_t count = 0;
			if (!isJsonInt(stack["count"], count))
				return false;
			JsonNode converted = StoryTellerWorld::makeObject();
			converted["creature"] = JsonNode(resolvedCreature);
			converted["count"] = JsonNode(static_cast<int64_t>(count));
			army.Vector().push_back(converted);
		}
		params["army"] = army;
	}
	const bool ok = gh->respawnRpgHero(color, StoryTellerWorld::makeObject(), params, false);
	if (!ok)
		return false;
	details["spawned"] = JsonNode(true);
	if (gh->gs)
	{
		for (const auto & obj : gh->gs->getMap().objects)
		{
			if (!obj || obj->ID != Obj::HERO || !obj->getOwner().isValidPlayer() || obj->getOwner().getNum() != static_cast<int>(playerNum))
				continue;
			const std::string key = StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName);
			if (existingHeroKeys.count(key))
				continue;
			details["heroType"] = JsonNode(obj->subID.getNum());
			details["objectKey"] = JsonNode(key);
			const std::string storyId = StoryTellerWorld::storyIdFromInstanceName(obj->instanceName);
			if (!storyId.empty())
				details["storyId"] = JsonNode(storyId);
			details["instanceName"] = JsonNode(obj->instanceName);
			JsonNode pos = StoryTellerWorld::makeObject();
			pos["x"] = JsonNode(obj->visitablePos().x);
			pos["y"] = JsonNode(obj->visitablePos().y);
			pos["z"] = JsonNode(obj->visitablePos().z);
			details["position"] = pos;
			if (const auto * armed = dynamic_cast<const CArmedInstance *>(obj.get()))
				details["armyStacks"] = JsonNode(static_cast<int64_t>(armed->stacksCount()));
			break;
		}
	}
	return true;
}
