/*
 * StoryTellerActivities.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side pending activity for universal RPG gateway interactions.
 */
#include "StdInc.h"
#include "StoryTellerActivities.h"

#include "../CGameHandler.h"
#include "../../lib/networkPacks/PacksForServer.h"

RpgInteractionActivity::RpgInteractionActivity(CGameHandler * owner, PlayerColor player, std::string kind, Callback callback)
	: Activity(owner, TYPE)
	, kind(std::move(kind))
	, callback(std::move(callback))
{
	addPlayer(player);
}

RpgInteractionActivity::~RpgInteractionActivity() = default;

bool RpgInteractionActivity::endsByPlayerAnswer() const
{
	return true;
}

bool RpgInteractionActivity::blocksPack(const CPackForServer * pack) const
{
	return blockAllButReply(pack);
}

bool RpgInteractionActivity::acceptsAnswer(int32_t answer) const
{
	return false; // structured RpgInteractionAnswer only
}

bool RpgInteractionActivity::acceptsJsonAnswer() const
{
	return true;
}

bool RpgInteractionActivity::acceptsRpgResolution(const RpgResolution & resolution) const
{
	if(resolution.engine != "vcmi" && resolution.engine != "rpg-engine" && resolution.engine != "marinara")
		return false;
	if(!isRpgActionAllowed(kind, resolution.action))
		return false;
	if(resolution.paramsJson.empty() || resolution.paramsJson.size() > 16384)
		return false;
	if(resolution.optionId.size() > 128 || resolution.requestId.size() > 256)
		return false;
	return true;
}

void RpgInteractionActivity::onRemoval()
{
	if(callback && rpgAnswer)
		callback(*rpgAnswer);
}
