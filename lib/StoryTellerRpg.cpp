/*
 * StoryTellerRpg.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared helpers for Story Teller RPG mode.
 */
#include "StdInc.h"
#include "StoryTellerRpg.h"

#include "StartInfo.h"

#include <algorithm>
#include <array>

bool isRpgMode(const StartInfo * startInfo)
{
	return startInfo && startInfo->extraOptionsInfo.rpgMode;
}

bool isRpgManaged(const StartInfo * startInfo)
{
	return startInfo && startInfo->extraOptionsInfo.rpgMode && startInfo->extraOptionsInfo.rpgManaged;
}

bool isRpgActionAllowed(const std::string & kind, const std::string & action)
{
	static const std::array<std::string, 6> base = {"show_options", "leave", "fallback", "default", "continue", "noop"};
	if(std::find(base.begin(), base.end(), action) != base.end())
		return true;

	static const std::array<std::string, 4> battleExtra = {"vcmi_battle", "rpg_combat", "siege", "capture"};
	static const std::array<std::string, 2> townExtra = {"go_alone", "lead_army"};
	static const std::array<std::string, 2> heroExtra = {"respawn_hero", "end_session"};
	static const std::array<std::string, 6> provisionExtra = {"grant_town", "grant_units", "grant_resources", "spawn_hero", "respawn_hero", "set_race"};

	static const std::array<std::string, 8> objectActions = {"interact", "attack", "enter", "use", "recruit", "capture", "collect", "flag"};
	if(kind == "object.interaction")
		return std::find(objectActions.begin(), objectActions.end(), action) != objectActions.end();
	if(kind == "monster.encounter")
		return std::find(battleExtra.begin(), battleExtra.begin() + 2, action) != battleExtra.begin() + 2;
	if(kind == "battle.resolve")
		return std::find(battleExtra.begin(), battleExtra.begin() + 2, action) != battleExtra.begin() + 2;
	if(kind == "town.interaction")
	{
		if(std::find(townExtra.begin(), townExtra.end(), action) != townExtra.end())
			return true;
		return action == "siege" || action == "capture";
	}
	if(kind == "hero.death" || kind == "hero.retreat" || kind == "hero.surrender")
		return std::find(heroExtra.begin(), heroExtra.end(), action) != heroExtra.end();
	if(kind == "provision.request")
		return std::find(provisionExtra.begin(), provisionExtra.end(), action) != provisionExtra.end();
	return false;
}
