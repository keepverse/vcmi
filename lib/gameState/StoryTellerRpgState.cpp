/*
 * StoryTellerRpgState.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: RPG mode world and hero normalization at new-game start.
 */
#include "StdInc.h"
#include "CGameState.h"

#include "../CPlayerState.h"
#include "../GameLibrary.h"
#include "../StartInfo.h"
#include "../StoryTellerRpg.h"
#include "../callback/IGameRandomizer.h"
#include "../mapObjects/CGHeroInstance.h"
#include "../mapObjects/CGTownInstance.h"
#include "../mapping/CMap.h"
#include "../mapping/CMapEditManager.h"
#include "../mapping/CMapHeader.h"
#include "../mapping/TerrainTile.h"

namespace
{
PlayerColor findHumanPlayer(const StartInfo & startInfo)
{
	for(const auto & [color, settings] : startInfo.playerInfos)
	{
		if(settings.isControlledByHuman())
			return color;
	}
	return PlayerColor::CANNOT_DETERMINE;
}

int3 findFallbackHeroPosition(const CGameState & state)
{
	const CMap & map = state.getMap();

	for(const auto & townID : map.getAllTowns())
	{
		if(const auto * town = state.getTown(townID))
			return town->anchorPos();
	}

	for(int z = 0; z < map.levels(); ++z)
	{
		for(int x = 0; x < map.width; ++x)
		{
			for(int y = 0; y < map.height; ++y)
			{
				const int3 pos(x, y, z);
				const TerrainTile & tile = map.getTile(pos);
				if(tile.isLand() && tile.entrableTerrain() && !tile.blocked() && !tile.visitable())
					return pos;
			}
		}
	}

	throw std::runtime_error("Story Teller RPG mode: cannot find a starting position for the hero");
}
}

void CGameState::prepareRpgStart(IGameRandomizer & gameRandomizer)
{
	assert(scenarioOps);
	const PlayerColor rpgPlayer = findHumanPlayer(*scenarioOps);
	if(!rpgPlayer.isValidPlayer())
		throw std::runtime_error("Story Teller RPG mode requires a human player");

	CGHeroInstance * protagonist = nullptr;
	for(const ObjectInstanceID heroID : map->getHeroesOnMap())
	{
		CGHeroInstance * hero = getHero(heroID);
		if(hero && hero->ID == Obj::HERO && hero->getOwner() == rpgPlayer)
		{
			protagonist = hero;
			break;
		}
	}

	// The RPG world has one player-owned hero and no other player-owned objects.
	std::vector<ObjectInstanceID> heroesToRemove;
	for(auto & object : map->objects)
	{
		if(!object)
			continue;

		if(auto * hero = dynamic_cast<CGHeroInstance *>(object.get()))
		{
			if(hero != protagonist)
				heroesToRemove.push_back(hero->id);
			continue;
		}

		if(auto * town = dynamic_cast<CGTownInstance *>(object.get()))
		{
			if(town->getOwner().isValidPlayer())
				static_cast<CGObjectInstance *>(town)->setOwner(PlayerColor::NEUTRAL);
			town->alignmentToPlayer = PlayerColor::NEUTRAL;
			continue;
		}

		if(object->getOwner().isValidPlayer())
			object->setOwner(PlayerColor::NEUTRAL);
	}

	for(const ObjectInstanceID heroID : heroesToRemove)
	{
		if(auto * hero = dynamic_cast<CGHeroInstance *>(getObjInstance(heroID)))
		{
			static_cast<CGObjectInstance *>(hero)->setOwner(PlayerColor::NEUTRAL);
			map->eraseObject(heroID);
		}
	}

	for(size_t i = 0; i < map->players.size(); ++i)
	{
		if(PlayerColor(i) != rpgPlayer)
		{
			map->players[i].canHumanPlay = false;
			map->players[i].canComputerPlay = false;
		}
	}

	for(auto it = scenarioOps->playerInfos.begin(); it != scenarioOps->playerInfos.end();)
	{
		if(it->first == rpgPlayer)
			++it;
		else
			it = scenarioOps->playerInfos.erase(it);
	}
	if(initialOpts)
	{
		for(auto it = initialOpts->playerInfos.begin(); it != initialOpts->playerInfos.end();)
		{
			if(it->first == rpgPlayer)
				++it;
			else
				it = initialOpts->playerInfos.erase(it);
		}
	}

	for(auto it = players.begin(); it != players.end();)
	{
		if(it->first == rpgPlayer)
			++it;
		else
			it = players.erase(it);
	}
	for(auto it = teams.begin(); it != teams.end();)
	{
		auto & team = it->second;
		for(auto member = team.players.begin(); member != team.players.end();)
		{
			if(*member == rpgPlayer)
				++member;
			else
				member = team.players.erase(member);
		}
		if(team.players.empty())
			it = teams.erase(it);
		else
			++it;
	}

	// RPG mode has no map victory or defeat conditions; only hero death defeats the player.
	map->triggeredEvents.clear();
	map->victoryMessage.clear();
	map->defeatMessage.clear();
	map->victoryIconIndex = 0;
	map->defeatIconIndex = 0;

	if(!protagonist)
	{
		PlayerInfo & playerInfo = map->players[rpgPlayer.getNum()];
		int3 spawnPos = playerInfo.posOfMainTown;
		if(!spawnPos.isValid() || !map->isInTheMap(spawnPos))
			spawnPos = findFallbackHeroPosition(*this);

		HeroTypeID heroTypeId = pickNextHeroType(gameRandomizer.getDefault(), rpgPlayer);
		PlayerSettings & playerSettings = scenarioOps->playerInfos.at(rpgPlayer);
		if(playerSettings.hero == HeroTypeID::NONE || playerSettings.hero == HeroTypeID::RANDOM)
			playerSettings.hero = heroTypeId;

		placeStartingHero(rpgPlayer, heroTypeId, spawnPos);
	}

	logGlobal->info("Story Teller RPG mode: player %s starts with one hero, no towns or other players", rpgPlayer.toString());
}
