/*
 * StoryTellerWorldOutbox.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side before/after apply capture, event outbox and revision.
 */

#include "StdInc.h"
#include "StoryTellerWorldServer.h"

#include "CGameHandler.h"
#include "CVCMIServer.h"

#include "../lib/StoryTellerWorldContract.h"
#include "../lib/StartInfo.h"
#include "../lib/gameState/CGameState.h"
#include "../lib/logging/CLogger.h"
#include "../lib/mapping/CMap.h"
#include "../lib/CPlayerState.h"
#include "../lib/mapObjects/CGCreature.h"
#include "../lib/mapObjects/CGObjectInstance.h"
#include "../lib/networkPacks/PacksForClient.h"
#include "../lib/networkPacks/PacksForClientBattle.h"

#include <algorithm>

namespace
{
	std::shared_ptr<CGObjectInstance> objectById(const CGameState & gs, ObjectInstanceID id)
	{
		if (id.getNum() < 0 || static_cast<size_t>(id.getNum()) >= gs.getMap().objects.size())
			return nullptr;
		return gs.getMap().objects[id.getNum()];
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

	JsonNode positionJson(const int3 & pos)
	{
		JsonNode node = StoryTellerWorld::makeObject();
		node["x"] = JsonNode(pos.x);
		node["y"] = JsonNode(pos.y);
		node["z"] = JsonNode(pos.z);
		return node;
	}

	JsonNode objectPayload(const CGameState & gs, const CGObjectInstance * obj)
	{
		JsonNode payload = StoryTellerWorld::makeObject();
		const std::string storyId = StoryTellerWorld::storyIdFromInstanceName(obj->instanceName);
		payload["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
		if (!storyId.empty())
			payload["storyId"] = JsonNode(storyId);
		payload["instanceName"] = JsonNode(obj->instanceName);
		payload["kind"] = JsonNode(objectKind(obj));
		payload["typeId"] = JsonNode(obj->ID.getNum());
		payload["subTypeId"] = JsonNode(obj->subID.getNum());
		payload["position"] = positionJson(obj->visitablePos());
		const PlayerColor owner = obj->getOwner();
		payload["ownerValid"] = JsonNode(owner.isValidPlayer());
		payload["owner"] = JsonNode(owner.isValidPlayer() ? owner.getNum() : -1);
		return payload;
	}

	std::vector<int> visiblePlayersFor(const CGameState & gs, const CGObjectInstance * obj)
	{
		std::vector<int> result;
		if (!obj)
			return result;
		for (const auto & [color, state] : gs.players)
			if (gs.isVisibleFor(obj, color))
				result.push_back(color.getNum());
		return result;
	}

	std::shared_ptr<CGObjectInstance> objectByKey(CGameState & gs, const std::string & key)
	{
		for (const auto & obj : gs.getMap().objects)
			if (obj && StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName) == key)
				return obj;
		return nullptr;
	}

	JsonNode resourcesPayload(const TResources & resources)
	{
		JsonNode node = StoryTellerWorld::makeObject();
		node["gold"] = JsonNode(static_cast<int64_t>(resources[EGameResID::GOLD]));
		node["wood"] = JsonNode(static_cast<int64_t>(resources[EGameResID::WOOD]));
		node["mercury"] = JsonNode(static_cast<int64_t>(resources[EGameResID::MERCURY]));
		node["ore"] = JsonNode(static_cast<int64_t>(resources[EGameResID::ORE]));
		node["sulfur"] = JsonNode(static_cast<int64_t>(resources[EGameResID::SULFUR]));
		node["crystal"] = JsonNode(static_cast<int64_t>(resources[EGameResID::CRYSTAL]));
		node["gems"] = JsonNode(static_cast<int64_t>(resources[EGameResID::GEMS]));
		return node;
	}
}

void StoryTellerWorldApi::beforeApply(CPackForClient & pack)
{
	if (!httpServer)
		return;
	PendingCapture capture;
	auto gh = server.gh;
	if (!gh || !gh->gs)
	{
		pendingCaptures.push_back(capture);
		return;
	}
	CGameState & gs = *gh->gs;
	if (auto * p = dynamic_cast<NewObject *>(&pack))
	{
		if (p->newObject)
		{
			capture.hasEvent = true;
			capture.eventType = "object.spawned";
			capture.payload = objectPayload(gs, p->newObject.get());
			capture.visiblePlayers = visiblePlayersFor(gs, p->newObject.get());
			capture.allVisible = false;
		}
	}
	else if (auto * p = dynamic_cast<RemoveObject *>(&pack))
	{
		auto obj = objectById(gs, p->objectID);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "object.removed";
			capture.payload = objectPayload(gs, obj.get());
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
			capture.preObjectKey = StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName);
		}
	}
	else if (auto * p = dynamic_cast<ChangeObjPos *>(&pack))
	{
		auto obj = objectById(gs, p->objid);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "object.moved";
			capture.payload = objectPayload(gs, obj.get());
			capture.payload["from"] = positionJson(obj->visitablePos());
			capture.payload["to"] = positionJson(p->nPos);
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
			capture.preObjectKey = StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName);
		}
	}
	else if (auto * p = dynamic_cast<SetObjectProperty *>(&pack))
	{
		auto obj = objectById(gs, p->id);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "object.updated";
			capture.payload = objectPayload(gs, obj.get());
			capture.payload["property"] = JsonNode(static_cast<int>(p->what));
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
			capture.preObjectKey = StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName);
		}
	}
	else if (auto * p = dynamic_cast<HeroRecruited *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "hero.recruited";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["player"] = JsonNode(p->player.isValidPlayer() ? p->player.getNum() : -1);
		capture.payload["heroType"] = JsonNode(p->hid.getNum());
		capture.payload["position"] = positionJson(p->tile);
		capture.preTypeId = p->hid.getNum();
		capture.preOwner = p->player.isValidPlayer() ? p->player.getNum() : -1;
		capture.allVisible = true;
	}
	else if (auto * p = dynamic_cast<SetResources *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "resources.changed";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["player"] = JsonNode(p->player.isValidPlayer() ? p->player.getNum() : -1);
		capture.payload["mode"] = JsonNode(static_cast<int>(p->mode));
		capture.payload["resources"] = resourcesPayload(p->res);
		capture.allVisible = false;
		if (p->player.isValidPlayer())
			capture.visiblePlayers.push_back(p->player.getNum());
	}
	else if (auto * p = dynamic_cast<ChangeStackCount *>(&pack))
	{
		auto obj = objectById(gs, p->army);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "army.changed";
			capture.payload = StoryTellerWorld::makeObject();
			capture.payload["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
			capture.payload["action"] = JsonNode("change_count");
			capture.payload["slot"] = JsonNode(p->slot.getNum());
			capture.payload["count"] = JsonNode(static_cast<int64_t>(p->count));
			capture.payload["mode"] = JsonNode(static_cast<int>(p->mode));
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
		}
	}
	else if (auto * p = dynamic_cast<SetStackType *>(&pack))
	{
		auto obj = objectById(gs, p->army);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "army.changed";
			capture.payload = StoryTellerWorld::makeObject();
			capture.payload["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
			capture.payload["action"] = JsonNode("set_type");
			capture.payload["slot"] = JsonNode(p->slot.getNum());
			capture.payload["creatureId"] = JsonNode(p->type.getNum());
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
		}
	}
	else if (auto * p = dynamic_cast<EraseStack *>(&pack))
	{
		auto obj = objectById(gs, p->army);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "army.changed";
			capture.payload = StoryTellerWorld::makeObject();
			capture.payload["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
			capture.payload["action"] = JsonNode("erase");
			capture.payload["slot"] = JsonNode(p->slot.getNum());
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
		}
	}
	else if (auto * p = dynamic_cast<InsertNewStack *>(&pack))
	{
		auto obj = objectById(gs, p->army);
		if (obj)
		{
			capture.hasEvent = true;
			capture.eventType = "army.changed";
			capture.payload = StoryTellerWorld::makeObject();
			capture.payload["objectKey"] = JsonNode(StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName));
			capture.payload["action"] = JsonNode("insert");
			capture.payload["slot"] = JsonNode(p->slot.getNum());
			capture.payload["creatureId"] = JsonNode(p->type.getNum());
			capture.payload["count"] = JsonNode(static_cast<int64_t>(p->count));
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
		}
	}
	else if (auto * p = dynamic_cast<FoWChange *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "fog.changed";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["player"] = JsonNode(p->player.isValidPlayer() ? p->player.getNum() : -1);
		capture.payload["mode"] = JsonNode(static_cast<int>(p->mode));
		capture.payload["tileCount"] = JsonNode(static_cast<int64_t>(p->tiles.size()));
		capture.allVisible = false;
		if (p->player.isValidPlayer())
			capture.visiblePlayers.push_back(p->player.getNum());
	}
	else if (auto * p = dynamic_cast<StoryTellerWorldTileChange *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "tile.changed";
		capture.payload = StoryTellerWorld::makeObject();
		JsonNode tiles = StoryTellerWorld::makeArray();
		for (const auto & entry : p->tiles)
		{
			JsonNode tile = positionJson(entry.pos);
			if (entry.setTerrain)
				tile["terrain"] = JsonNode(StoryTellerWorld::terrainName(entry.terrain));
			if (entry.setRoad)
			{
				tile["road"] = JsonNode(StoryTellerWorld::roadName(entry.road));
				tile["roadDir"] = JsonNode(static_cast<int64_t>(entry.roadDir));
			}
			if (entry.setRiver)
			{
				tile["river"] = JsonNode(StoryTellerWorld::riverName(entry.river));
				tile["riverDir"] = JsonNode(static_cast<int64_t>(entry.riverDir));
			}
			tiles.Vector().push_back(tile);
		}
		capture.payload["tiles"] = tiles;
		capture.visiblePlayers.clear();
		capture.allVisible = false;
	}
	else if (auto * p = dynamic_cast<StoryTellerWorldTileFlagsChange *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "tile.changed";
		capture.payload = StoryTellerWorld::makeObject();
		JsonNode tiles = StoryTellerWorld::makeArray();
		for (const auto & entry : p->tiles)
		{
			JsonNode tile = positionJson(entry.pos);
			if (entry.setTerrainView)
				tile["terrainView"] = JsonNode(static_cast<int64_t>(entry.terrainView));
			if (entry.setExtFlags)
				tile["extTileFlags"] = JsonNode(static_cast<int64_t>(entry.extTileFlags));
			tiles.Vector().push_back(tile);
		}
		capture.payload["tiles"] = tiles;
		capture.visiblePlayers.clear();
		capture.allVisible = false;
	}
	else if (auto * p = dynamic_cast<RpgInteractionRequest *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "interaction.opened";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["player"] = JsonNode(p->player.isValidPlayer() ? p->player.getNum() : -1);
		capture.payload["kind"] = JsonNode(p->kind);
		capture.payload["questionId"] = JsonNode(p->questionID.getNum());
		capture.allVisible = false;
		if (p->player.isValidPlayer())
			capture.visiblePlayers.push_back(p->player.getNum());
	}
	else if (auto * p = dynamic_cast<BattleStart *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "battle.started";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["battleId"] = JsonNode(p->battleID.getNum());
		capture.allVisible = true;
	}
	else if (auto * p = dynamic_cast<BattleEnded *>(&pack))
	{
		capture.hasEvent = true;
		capture.eventType = "battle.ended";
		capture.payload = StoryTellerWorld::makeObject();
		capture.payload["battleId"] = JsonNode(p->battleID.getNum());
		capture.payload["victor"] = JsonNode(p->victor.isValidPlayer() ? p->victor.getNum() : -1);
		capture.payload["loser"] = JsonNode(p->loser.isValidPlayer() ? p->loser.getNum() : -1);
		capture.allVisible = true;
	}
	pendingCaptures.push_back(capture);
}

void StoryTellerWorldApi::buildAfterApplyEvent(CPackForClient & pack, PendingCapture & capture)
{
	if (!capture.hasEvent)
		return;
	if (capture.eventType == "hero.recruited")
	{
		auto gh = server.gh;
		if (!gh || !gh->gs)
			return;
		CGameState & gs = *gh->gs;
		for (const auto & obj : gs.getMap().objects)
		{
			if (!obj || obj->ID != Obj::HERO)
				continue;
			if (capture.preTypeId >= 0 && obj->subID.getNum() != capture.preTypeId)
				continue;
			if (capture.preOwner >= 0 && (!obj->getOwner().isValidPlayer() || obj->getOwner().getNum() != capture.preOwner))
				continue;
			JsonNode payload = objectPayload(gs, obj.get());
			payload["player"] = capture.payload["player"];
			payload["heroType"] = capture.payload["heroType"];
			payload["position"] = capture.payload["position"];
			capture.payload = payload;
			capture.visiblePlayers = visiblePlayersFor(gs, obj.get());
			capture.allVisible = false;
			capture.preObjectKey = StoryTellerWorld::objectKeyFromInstanceName(obj->instanceName);
			break;
		}
	}
	else if (auto * p = dynamic_cast<SetObjectProperty *>(&pack))
	{
		auto gh = server.gh;
		if (gh && gh->gs && !capture.preObjectKey.empty())
		{
			auto obj = objectByKey(*gh->gs, capture.preObjectKey);
			if (obj)
			{
				JsonNode payload = objectPayload(*gh->gs, obj.get());
				payload["property"] = capture.payload["property"];
				capture.payload = payload;
				capture.visiblePlayers = visiblePlayersFor(*gh->gs, obj.get());
			}
		}
	}
}

void StoryTellerWorldApi::afterApply(CPackForClient & pack)
{
	if (!httpServer)
		return;
	PendingCapture capture;
	if (!pendingCaptures.empty())
	{
		capture = std::move(pendingCaptures.back());
		pendingCaptures.pop_back();
	}
	revision += 1;
	if (!capture.hasEvent)
		return;
	buildAfterApplyEvent(pack, capture);
	pushOutboxEvent(revision, capture.eventType, capture.payload, capture.visiblePlayers, capture.allVisible);
}

void StoryTellerWorldApi::afterApplyFailed(CPackForClient & pack)
{
	if (!httpServer)
		return;
	if (!pendingCaptures.empty())
		pendingCaptures.pop_back();
	outboxDegraded = true;
	logGlobal->error("Story Teller World: apply failed for pack %s; marked resyncRequired", typeid(pack).name());
}

void StoryTellerWorldApi::pushOutboxEvent(int64_t eventRevision, const std::string & type, const JsonNode & payload, const std::vector<int> & visiblePlayers, bool allVisible)
{
	try
	{
		OutboxEvent event;
		event.seq = nextSeq++;
		event.revision = eventRevision;
		event.visiblePlayers = visiblePlayers;
		event.allVisible = allVisible;
		event.event = StoryTellerWorld::makeObject();
		event.event["seq"] = JsonNode(event.seq);
		event.event["revision"] = JsonNode(event.revision);
		event.event["type"] = JsonNode(type);
		if (payload.isStruct())
		{
			for (const auto & [key, value] : payload.Struct())
			{
				if (key == "seq" || key == "revision" || key == "type")
					continue;
				event.event[key] = value;
			}
		}
		outbox.push_back(event);
		if (outbox.size() > StoryTellerWorld::OUTBOX_CAPACITY)
			outbox.erase(outbox.begin(), outbox.begin() + (outbox.size() - StoryTellerWorld::OUTBOX_CAPACITY));
	}
	catch (const std::exception & e)
	{
		outboxDegraded = true;
		logGlobal->error("Story Teller World: failed to append outbox event %s: %s", type, e.what());
	}
}

void StoryTellerWorldApi::noteInteractionOpened(int player, const std::string & kind)
{
	if (!httpServer)
		return;
	revision += 1;
	JsonNode payload = StoryTellerWorld::makeObject();
	payload["player"] = JsonNode(player);
	payload["kind"] = JsonNode(kind);
	pushOutboxEvent(revision, "interaction.opened", payload, {player}, false);
}

void StoryTellerWorldApi::noteInteractionAnswered(int player, const std::string & kind, const std::string & action)
{
	if (!httpServer)
		return;
	revision += 1;
	JsonNode payload = StoryTellerWorld::makeObject();
	payload["player"] = JsonNode(player);
	payload["kind"] = JsonNode(kind);
	payload["action"] = JsonNode(action);
	pushOutboxEvent(revision, "interaction.answered", payload, {player}, false);
}
