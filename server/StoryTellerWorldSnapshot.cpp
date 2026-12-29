/*
 * StoryTellerWorldSnapshot.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: read-only world snapshot projection for the VCMI World Runtime API.
 */

#include "StdInc.h"
#include "StoryTellerWorldSnapshot.h"

#include "CGameHandler.h"
#include "CVCMIServer.h"
#include "StoryTellerWorldContent.h"

#include "../lib/CPlayerState.h"
#include "../lib/GameConstants.h"
#include "../lib/StoryTellerWorldContract.h"
#include "../lib/ResourceSet.h"
#include "../lib/StartInfo.h"
#include "../lib/constants/EntityIdentifiers.h"
#include "../lib/gameState/CGameState.h"
#include "../lib/mapping/CMap.h"
#include "../lib/mapping/TerrainTile.h"
#include "../lib/mapObjects/CGObjectInstance.h"
#include "../lib/mapObjects/MiscObjects.h"
#include "../lib/mapObjects/army/CArmedInstance.h"
#include "../lib/mapObjects/army/CStackInstance.h"

#include <algorithm>

namespace
{
	PlayerColor playerFromNumber(int number)
	{
		return PlayerColor(number);
	}

	const char * terrainName(TerrainId id)
	{
		switch (id.getNum())
		{
			case ETerrainId::DIRT: return "dirt";
			case ETerrainId::SAND: return "sand";
			case ETerrainId::GRASS: return "grass";
			case ETerrainId::SNOW: return "snow";
			case ETerrainId::SWAMP: return "swamp";
			case ETerrainId::ROUGH: return "rough";
			case ETerrainId::SUBTERRANEAN: return "subterranean";
			case ETerrainId::LAVA: return "lava";
			case ETerrainId::WATER: return "water";
			case ETerrainId::ROCK: return "rock";
			default: return "unknown";
		}
	}

	JsonNode positionJson(const int3 & pos)
	{
		JsonNode node = StoryTellerWorld::makeObject();
		node["x"] = JsonNode(pos.x);
		node["y"] = JsonNode(pos.y);
		node["z"] = JsonNode(pos.z);
		return node;
	}

	const char * objectKind(const CGObjectInstance * obj)
	{
		if (obj->ID == Obj::HERO)
			return "hero";
		if (obj->ID == Obj::TOWN)
			return "town";
		if (obj->ID == Obj::MONSTER)
			return "monster";
		return "object";
	}

	std::vector<int> visiblePlayers(const CGameState & gs, const CGObjectInstance * obj)
	{
		std::vector<int> result;
		for (const auto & [color, state] : gs.players)
			if (gs.isVisibleFor(obj, color))
				result.push_back(color.getNum());
		return result;
	}

	JsonNode buildObjectNode(const CGameState & gs, const CGObjectInstance * obj, bool simulationView)
	{
		JsonNode node = StoryTellerWorld::makeObject();
		const std::string storyId = StoryTellerWorld::storyIdFromInstanceName(obj->instanceName);
		node["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
		if (!storyId.empty())
			node["storyId"] = JsonNode(storyId);
		node["instanceName"] = JsonNode(obj->instanceName);
		node["kind"] = JsonNode(objectKind(obj));
		node["typeId"] = JsonNode(obj->ID.getNum());
		node["subTypeId"] = JsonNode(obj->subID.getNum());
		node["typeName"] = JsonNode(obj->getTypeName());
		node["subTypeName"] = JsonNode(obj->getSubtypeName());
		if (const auto * artifact = dynamic_cast<const CGArtifact *>(obj))
		{
			if (obj->ID == Obj::ARTIFACT || obj->ID == Obj::SPELL_SCROLL)
				node["artId"] = JsonNode(artifact->getArtifactType().getNum());
			node["rpgItem"] = JsonNode(artifact->isRpgItem());
		}
		node["position"] = positionJson(obj->visitablePos());
		node["anchorPosition"] = positionJson(obj->anchorPos());
		const PlayerColor owner = obj->getOwner();
		node["ownerValid"] = JsonNode(owner.isValidPlayer());
		node["owner"] = JsonNode(owner.isValidPlayer() ? owner.getNum() : -1);
		node["removable"] = JsonNode(obj->isRemovable());
		if (simulationView)
		{
			JsonNode visible = StoryTellerWorld::makeArray();
			for (int player : visiblePlayers(gs, obj))
				visible.Vector().push_back(JsonNode(player));
			node["visibleTo"] = visible;
		}
		if (const auto * armed = dynamic_cast<const CArmedInstance *>(obj))
		{
			JsonNode army = StoryTellerWorld::makeArray();
			for (const auto & [slot, stack] : armed->Slots())
			{
				if (!stack)
					continue;
				JsonNode entry = StoryTellerWorld::makeObject();
				entry["slot"] = JsonNode(slot.getNum());
				entry["creatureId"] = JsonNode(stack->getCreatureID().getNum());
				entry["count"] = JsonNode(static_cast<int64_t>(stack->getCount()));
				army.Vector().push_back(entry);
			}
			node["army"] = army;
		}
		return node;
	}

	JsonNode resourceJson(const TResources & resources)
	{
		JsonNode node = StoryTellerWorld::makeObject();
		node["gold"] = JsonNode(static_cast<int64_t>(resources[GameResID::GOLD]));
		node["wood"] = JsonNode(static_cast<int64_t>(resources[GameResID::WOOD]));
		node["mercury"] = JsonNode(static_cast<int64_t>(resources[GameResID::MERCURY]));
		node["ore"] = JsonNode(static_cast<int64_t>(resources[GameResID::ORE]));
		node["sulfur"] = JsonNode(static_cast<int64_t>(resources[GameResID::SULFUR]));
		node["crystal"] = JsonNode(static_cast<int64_t>(resources[GameResID::CRYSTAL]));
		node["gems"] = JsonNode(static_cast<int64_t>(resources[GameResID::GEMS]));
		return node;
	}
}

JsonNode buildStoryTellerWorldSnapshot(
	CVCMIServer & server,
	const StoryTellerWorldContentRegistry & content,
	const StoryTellerWorldSnapshotContext & context,
	const std::string & view,
	int playerNumber)
{
	JsonNode root = StoryTellerWorld::makeObject();
	root["protocolVersion"] = JsonNode(context.protocolVersion);
	root["manifestDigest"] = JsonNode(context.manifestDigest);
	root["revision"] = JsonNode(context.revision);
	root["lastEventSeq"] = JsonNode(context.lastEventSeq);
	root["view"] = JsonNode(view);
	if (!server.gh)
		return root;
	const CGameState & gs = server.gh->gameState();
	const CMap & map = gs.getMap();
	const bool simulationView = view == "simulation";
	const PlayerColor playerColor = simulationView ? PlayerColor::NEUTRAL : playerFromNumber(playerNumber);
	if (!simulationView)
		root["player"] = JsonNode(playerNumber);

	const StartInfo * si = gs.getStartInfo();
	const std::string mapRef = si ? (!si->mapname.empty() ? si->mapname : si->fileURI) : std::string();
	root["mapRef"] = JsonNode(mapRef);
	root["day"] = JsonNode(static_cast<int64_t>(gs.day));
	root["battleActive"] = JsonNode(!gs.currentBattles.empty());

	JsonNode mapNode = StoryTellerWorld::makeObject();
	mapNode["width"] = JsonNode(map.width);
	mapNode["height"] = JsonNode(map.height);
	mapNode["levels"] = JsonNode(map.levels());
	root["map"] = mapNode;

	JsonNode tiles = StoryTellerWorld::makeArray();
	for (int z = 0; z < map.levels(); ++z)
	{
		for (int y = 0; y < map.height; ++y)
		{
			for (int x = 0; x < map.width; ++x)
			{
				const int3 pos(x, y, z);
				const bool visible = simulationView || gs.isVisibleFor(pos, playerColor);
				if (!visible)
					continue;
				const TerrainTile & tile = map.getTile(pos);
				JsonNode entry = StoryTellerWorld::makeObject();
				entry["x"] = JsonNode(x);
				entry["y"] = JsonNode(y);
				entry["z"] = JsonNode(z);
				entry["terrain"] = JsonNode(terrainName(tile.getTerrainID()));
				entry["terrainView"] = JsonNode(static_cast<int64_t>(tile.terView));
				entry["extTileFlags"] = JsonNode(static_cast<int64_t>(tile.extTileFlags));
				entry["road"] = JsonNode(tile.hasRoad());
				entry["river"] = JsonNode(tile.hasRiver());
				entry["blocked"] = JsonNode(tile.blocked());
				entry["known"] = JsonNode(true);
				tiles.Vector().push_back(entry);
			}
		}
	}
	root["tiles"] = tiles;

	JsonNode objects = StoryTellerWorld::makeArray();
	JsonNode heroes = StoryTellerWorld::makeArray();
	JsonNode towns = StoryTellerWorld::makeArray();
	for (const auto & obj : map.objects)
	{
		if (!obj)
			continue;
		if (!simulationView && !gs.isVisibleFor(obj.get(), playerColor))
			continue;
		JsonNode objectNode = buildObjectNode(gs, obj.get(), simulationView);
		objects.Vector().push_back(objectNode);
		if (obj->ID == Obj::HERO)
			heroes.Vector().push_back(objectNode);
		else if (obj->ID == Obj::TOWN)
			towns.Vector().push_back(objectNode);
	}
	root["objects"] = objects;
	root["heroes"] = heroes;
	root["towns"] = towns;

	if (simulationView)
	{
		JsonNode players = StoryTellerWorld::makeArray();
		for (const auto & [color, state] : gs.players)
		{
			JsonNode entry = StoryTellerWorld::makeObject();
			entry["player"] = JsonNode(color.getNum());
			entry["human"] = JsonNode(state.human);
			entry["status"] = JsonNode(static_cast<int>(state.status));
			entry["resources"] = resourceJson(state.resources);
			players.Vector().push_back(entry);
		}
		root["players"] = players;
	}
	else
	{
		const auto * state = gs.getPlayerState(playerColor);
		if (state)
			root["resources"] = resourceJson(state->resources);
	}

	root["manifestLoaded"] = JsonNode(content.loaded());
	return root;
}
