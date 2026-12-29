/*
 * StoryTellerRpgServer.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side gateway interaction, managed lifecycle,
 * respawn, provisioning and pre-battle routing. Kept out of upstream CGameHandler.cpp
 * to keep merge hooks thin.
 */
#include "StdInc.h"
#include "CGameHandler.h"

#include "CVCMIServer.h"
#include "StoryTellerWorldServer.h"
#include "IGameServer.h"
#include "activities/StoryTellerActivities.h"
#include "activities/ActivityProcessor.h"
#include "battles/BattleProcessor.h"
#include "processors/TurnOrderProcessor.h"

#include "../lib/CPlayerState.h"
#include "../lib/GameConstants.h"
#include "../lib/GameLibrary.h"
#include "../lib/IGameSettings.h"
#include "../lib/StartInfo.h"
#include "../lib/StoryTellerRpg.h"
#include "../lib/battle/BattleLayout.h"
#include "../lib/callback/GameRandomizer.h"
#include "../lib/entities/hero/CHeroClass.h"
#include "../lib/entities/hero/CHeroHandler.h"
#include "../lib/gameState/CGameState.h"
#include "../lib/gameState/TavernHeroesPool.h"
#include "../lib/json/JsonNode.h"
#include "../lib/mapping/CMap.h"
#include "../lib/mapping/TerrainTile.h"
#include "../lib/mapObjectConstructors/AObjectTypeHandler.h"
#include "../lib/mapObjectConstructors/CObjectClassesHandler.h"
#include "../lib/mapObjects/CGHeroInstance.h"
#include "../lib/mapObjects/CGTownInstance.h"
#include "../lib/networkPacks/PacksForClient.h"
#include "../lib/networkPacks/PacksForServer.h"
#include "../lib/networkPacks/StackLocation.h"

bool CGameHandler::grantRpgArtifact(const CGHeroInstance * h, ObjectInstanceID sourceObject, ArtifactID artId, ArtifactInstanceID instanceId)
{
	if(!h)
		return false;
	StoryTellerRpgArtifactPickup pack;
	pack.objectId = sourceObject;
	pack.heroId = h->id;
	pack.artId = artId;
	pack.instanceId = instanceId;
	sendAndApply(pack);
	return true;
}

void CGameHandler::showRpgInteraction(RpgInteractionRequest * request, std::function<void(const RpgResolution &)> callback)
{
	auto wrapped = [this, cb = std::move(callback)](const RpgResolution & resolution) mutable
	{
		struct DepthGuard
		{
			int & depth;
			DepthGuard(int & depth) : depth(depth) { ++depth; }
			~DepthGuard() { --depth; }
		} guard(rpgResolutionDepth);
		cb(resolution);
	};
	auto activity = std::make_shared<RpgInteractionActivity>(this, request->player, request->kind, std::move(wrapped));
	activities->addActivity(activity);
	request->questionID = activity->askQuestion();
	sendAndApply(*request);
}

#define COMPLAIN_RET(txt) {complain(txt); return false;}

namespace
{
JsonNode parseRpgParams(const std::string & paramsJson)
{
	if(paramsJson.empty())
		return JsonNode(JsonMap{});
	try
	{
		JsonNode parsed(paramsJson.data(), paramsJson.size(), "storyteller-rpg-params");
		if(parsed.isStruct())
			return parsed;
	}
	catch(...)
	{
	}
	return JsonNode(JsonMap{});
}

bool isPassableRpgHeroTile(const CMap & map, const int3 & pos)
{
	if(!map.isInTheMap(pos))
		return false;
	const TerrainTile & tile = map.getTile(pos);
	return tile.isLand() && tile.entrableTerrain() && !tile.blocked();
}

int3 parseRpgPosition(const JsonNode & node)
{
	if(!node.isStruct() || !node["x"].isNumber() || !node["y"].isNumber() || !node["z"].isNumber())
		return int3(-1, -1, -1);
	return int3(static_cast<int>(node["x"].Integer()), static_cast<int>(node["y"].Integer()), static_cast<int>(node["z"].Integer()));
}
}

void CGameHandler::showRpgLifecycle(const std::string & kind, PlayerColor player, const JsonNode & context)
{
	if(!isRpgManaged(gameState().getStartInfo()) || !player.isValidPlayer())
		return;

	RpgInteractionRequest request;
	request.player = player;
	request.kind = kind;
	JsonNode lifecycleContext = context;
	if(!lifecycleContext.isStruct())
		lifecycleContext = JsonNode(JsonMap{});
	lifecycleContext["player"] = JsonNode(player.getNum());
	request.contextJson = lifecycleContext.toCompactString();
	request.defaultEngine = "vcmi";
	// G4/ADR-0004: managed lifecycle never auto end_session; bridge emits hero.defeat
	// and GM agent/fallback suspend_map decides the outcome via Action Gateway.
	request.defaultAction = "continue";

	logGlobal->info("Story Teller RPG lifecycle event: kind=%s player=%s", kind, player.toString());
	showRpgInteraction(&request, [this, player, context](const RpgResolution & resolution)
	{
		if(resolution.action == "respawn_hero")
		{
			auto * serverObject = dynamic_cast<CVCMIServer *>(&server);
			if(serverObject && serverObject->worldRuntime() && serverObject->worldRuntime()->isEnabled())
			{
				logGlobal->info("Story Teller RPG lifecycle respawn_hero delegated to bridge World API for %s", player.toString());
			}
			else
			{
				JsonNode params = parseRpgParams(resolution.paramsJson);
				respawnRpgHero(player, context, params);
			}
		}
		else if(resolution.action == "end_session")
		{
			finalizeRpgSession(player, resolution.reason.empty() ? "fsm-end-session" : resolution.reason);
		}
		else if(resolution.action == "continue" || resolution.action == "leave" || resolution.action == "fallback")
		{
			logGlobal->info("Story Teller RPG lifecycle resolved as %s for %s (hero stays absent)", resolution.action, player.toString());
		}
		else
		{
			logGlobal->warn("Story Teller RPG lifecycle action %s not handled for %s", resolution.action, player.toString());
		}
	});
}

bool CGameHandler::respawnRpgHero(PlayerColor player, const JsonNode & context, const JsonNode & params, bool reportFailure)
{
	const PlayerState * playerState = gameInfo().tryGetPlayerState(player);
	if(!playerState || playerState->status != EPlayerStatus::INGAME)
		return false;

	CMap & map = gs->getMap();

	int32_t heroTypeNum = HeroTypeID::NONE.getNum();
	if(params.isStruct() && params["heroType"].isNumber())
		heroTypeNum = static_cast<int32_t>(params["heroType"].Integer());
	else if(context.isStruct() && context["heroType"].isNumber())
		heroTypeNum = static_cast<int32_t>(context["heroType"].Integer());

	HeroTypeID heroType;
	if(heroTypeNum >= 0 && heroTypeNum < LIBRARY->heroh->size())
		heroType = HeroTypeID(heroTypeNum);
	else
		heroType = gs->pickNextHeroType(getRandomGenerator(), player);

	int3 pos(-1, -1, -1);
	if(params.isStruct() && params["position"].isStruct())
		pos = parseRpgPosition(params["position"]);
	if(!isPassableRpgHeroTile(map, pos) && context.isStruct() && context["heroPos"].isStruct())
		pos = parseRpgPosition(context["heroPos"]);
	if(!isPassableRpgHeroTile(map, pos))
	{
		for(const auto * town : playerState->getTowns())
		{
			if(town && isPassableRpgHeroTile(map, town->visitablePos()))
			{
				pos = town->visitablePos();
				break;
			}
		}
	}
	if(!isPassableRpgHeroTile(map, pos))
	{
		bool found = false;
		for(int z = 0; z < map.levels() && !found; ++z)
			for(int x = 0; x < map.width && !found; ++x)
				for(int y = 0; y < map.height && !found; ++y)
				{
					int3 candidate(x, y, z);
					if(isPassableRpgHeroTile(map, candidate))
					{
						pos = candidate;
						found = true;
					}
				}
	}
	if(!isPassableRpgHeroTile(map, pos))
	{
		if(reportFailure)
			complain("RPG respawn: no passable hero position available!");
		else
			logGlobal->error("Story Teller RPG respawn: no passable hero position available");
		return false;
	}

	std::shared_ptr<CGHeroInstance> hero = map.tryTakeFromHeroPool(heroType);
	bool freshHero = !hero;
	if(!hero)
	{
		auto & handler = LIBRARY->objtypeh->getHandlerFor(Obj::HERO, heroType.toHeroType()->getHeroClass()->getIndex());
		auto object = handler.create(gs.get(), handler.getTemplates().front());
		hero = std::dynamic_pointer_cast<CGHeroInstance>(object);
		if(!hero)
		{
			if(reportFailure)
				complain("RPG respawn: failed to create hero object!");
			else
				logGlobal->error("Story Teller RPG respawn: failed to create hero object");
			return false;
		}
		hero->ID = Obj::HERO;
		hero->setHeroType(heroType);
		map.addToHeroPool(hero);
		hero->initHero(*randomizer, false, false);
	}
	else
	{
		// Put the previously removed hero object back into the map pool for HeroRecruited.
		map.addToHeroPool(hero);
	}

	if(!gs->heroesPool->isHeroInPool(heroType))
		gs->heroesPool->addHeroToPool(heroType);

	HeroRecruited recruit;
	recruit.hid = heroType;
	recruit.tid = ObjectInstanceID::NONE;
	recruit.player = player;
	recruit.tile = pos + hero->getVisitableOffset();
	recruit.boatId = ObjectInstanceID::NONE;
	sendAndApply(recruit);

	const auto * spawned = map.getHero(heroType);
	if(!spawned)
		return false;

	// Apply army/equipment changes through server packs after HeroRecruited so the client copy stays in sync.
	if(params.isStruct() && params["clearArtifacts"].isBool() && params["clearArtifacts"].Bool())
	{
		std::vector<ArtifactPosition> artSlots;
		for(const auto & [slot, info] : spawned->artifactsWorn)
			artSlots.push_back(slot);
		for(const auto & info : spawned->artifactsInBackpack)
		{
			if(const auto * art = info.getArt())
				artSlots.push_back(spawned->getArtPos(art));
		}
		if(!artSlots.empty())
			removeArtifact(spawned->id, artSlots);
	}
	if(params.isStruct() && params["clearSpells"].isBool() && params["clearSpells"].Bool())
	{
		const auto spells = spawned->getSpellsInSpellbook();
		if(!spells.empty())
			changeSpells(spawned, false, spells);
	}

	std::vector<SlotID> existingSlots;
	for(const auto & [slot, stack] : spawned->Slots())
		existingSlots.push_back(slot);
	for(const SlotID slot : existingSlots)
		eraseStack(StackLocation(spawned->id, slot), true);

	if(params.isStruct() && params["army"].isVector())
	{
		for(const JsonNode & entry : params["army"].Vector())
		{
			if(!entry.isStruct() || !entry["creature"].isNumber() || !entry["count"].isNumber())
				continue;
			const int32_t creatureId = static_cast<int32_t>(entry["creature"].Integer());
			const int64_t count = entry["count"].Integer();
			if(creatureId < 0 || count <= 0)
				continue;
			const CCreature * creature = CreatureID(creatureId).toCreature();
			if(!creature)
			{
				logGlobal->warn("RPG respawn: invalid creature %d in army params", creatureId);
				continue;
			}
			const SlotID slot = spawned->getSlotFor(creature);
			if(!slot.validSlot())
				continue;
			addToSlot(StackLocation(spawned->id, slot), creature, static_cast<TQuantity>(count));
		}
	}

	const auto * finalHero = map.getHero(heroType);
	if(!finalHero)
		return false;
	setManaPoints(finalHero->id, finalHero->manaLimit());
	setMovePoints(finalHero->id, finalHero->movementPointsLimit());
	changeFogOfWar(finalHero->getSightCenter(), finalHero->getSightRadius(), player, ETileVisibility::REVEALED);
	logGlobal->info("Story Teller RPG respawned hero %d (type %d) for %s at %s with %d stacks", finalHero->id.getNum(), heroType.getNum(), player.toString(), pos.toString(), finalHero->stacksCount());
	return true;
}

bool CGameHandler::applyRpgProvision(const RpgProvisionRequest & pack)
{
	if (auto * serverObject = dynamic_cast<CVCMIServer *>(&server))
	{
		if (serverObject->worldRuntime() && serverObject->worldRuntime()->isEnabled())
		{
			complain("Legacy RPG provision/mapoutcome console is disabled while the VCMI World API is active");
			return false;
		}
	}
	if(!isRpgManaged(gameState().getStartInfo()))
	{
		complain("RPG provision is only allowed in gateway-managed RPG mode!");
		return false;
	}
	if(!pack.player.isValidPlayer() || !gameInfo().tryGetPlayerState(pack.player))
	{
		complain("RPG provision: invalid player!");
		return false;
	}

	JsonNode params = parseRpgParams(pack.paramsJson);
	if(!params.isStruct() || !params["action"].isString())
	{
		complain("RPG provision: params.action is required!");
		return false;
	}
	const std::string action = params["action"].String();
	const bool hasRequestId = !pack.requestId.empty();
	auto & appliedRequestIds = rpgAppliedProvisionRequests[pack.player.getNum()];
	if(hasRequestId && appliedRequestIds.count(pack.requestId))
	{
		logGlobal->info("Story Teller RPG provision: duplicate requestId %s ignored for %s", pack.requestId, pack.player.toString());
		return true;
	}
	auto markApplied = [&]()
	{
		if(hasRequestId)
			appliedRequestIds.insert(pack.requestId);
	};

	if(action == "grant_town")
	{
		const CGTownInstance * town = nullptr;
		if(params["townId"].isNumber())
			town = gameInfo().getTown(ObjectInstanceID(static_cast<int>(params["townId"].Integer())));
		if(!town && params["position"].isStruct())
		{
			const int3 pos = parseRpgPosition(params["position"]);
			for(const auto * candidate : gameState().getMap().getObjects<CGTownInstance>())
			{
				if(candidate && (candidate->anchorPos() == pos || candidate->visitablePos() == pos))
				{
					town = candidate;
					break;
				}
			}
		}
		if(!town)
		{
			complain("RPG provision grant_town: town not found!");
			return false;
		}
		if(town->getOwner() != pack.player)
		{
			setOwner(town, pack.player);
			changeFogOfWar(town->getSightCenter(), town->getSightRadius(), pack.player, ETileVisibility::REVEALED);
		}
		logGlobal->info("Story Teller RPG provision: granted town %d to %s", town->id.getNum(), pack.player.toString());
		markApplied();
		return true;
	}

	if(action == "grant_units")
	{
		const CGHeroInstance * hero = nullptr;
		if(params["heroId"].isNumber())
			hero = dynamic_cast<const CGHeroInstance *>(gameInfo().getObjInstance(ObjectInstanceID(static_cast<int>(params["heroId"].Integer()))));
		if(!hero)
		{
			const auto * state = gameInfo().tryGetPlayerState(pack.player);
			const auto heroes = state ? state->getHeroes() : std::vector<const CGHeroInstance *>();
			if(!heroes.empty())
				hero = heroes.front();
		}
		if(!hero || hero->getOwner() != pack.player)
		{
			complain("RPG provision grant_units: owned hero not found!");
			return false;
		}
		if(!params["army"].isVector())
		{
			complain("RPG provision grant_units: army array is required!");
			return false;
		}
		bool granted = false;
		for(const JsonNode & entry : params["army"].Vector())
		{
			if(!entry.isStruct() || !entry["creature"].isNumber() || !entry["count"].isNumber())
				continue;
			const int32_t creatureId = static_cast<int32_t>(entry["creature"].Integer());
			const int64_t count = entry["count"].Integer();
			if(creatureId < 0 || count <= 0)
				continue;
			const CCreature * creature = CreatureID(creatureId).toCreature();
			if(!creature)
				continue;
			const SlotID slot = hero->getSlotFor(creature);
			if(!slot.validSlot())
				continue;
			addToSlot(StackLocation(hero->id, slot), creature, static_cast<TQuantity>(count));
			granted = true;
		}
		if(!granted)
			complain("RPG provision grant_units: no valid creature/stack could be granted!");
		if(granted)
			markApplied();
		return granted;
	}

	if(action == "grant_resources")
	{
		if(!params["resources"].isStruct())
		{
			complain("RPG provision grant_resources: resources object is required!");
			return false;
		}
		static const std::map<std::string, int32_t> resourceByName = {
			{"wood", GameResID::WOOD}, {"mercury", GameResID::MERCURY}, {"ore", GameResID::ORE},
			{"sulfur", GameResID::SULFUR}, {"crystal", GameResID::CRYSTAL}, {"gems", GameResID::GEMS},
			{"gold", GameResID::GOLD}
		};
		TResources resources;
		bool any = false;
		for(const auto & entry : params["resources"].Struct())
		{
			auto it = resourceByName.find(boost::algorithm::to_lower_copy(entry.first));
			if(it == resourceByName.end() || !entry.second.isNumber())
				continue;
			const int64_t amount = entry.second.Integer();
			if(amount == 0)
				continue;
			resources[GameResID(it->second)] += static_cast<int32_t>(amount);
			any = true;
		}
		if(!any)
		{
			complain("RPG provision grant_resources: no valid resource amount!");
			return false;
		}
		giveResources(pack.player, resources);
		logGlobal->info("Story Teller RPG provision: granted resources to %s", pack.player.toString());
		markApplied();
		return true;
	}

	if(action == "spawn_hero")
	{
		const bool ok = respawnRpgHero(pack.player, JsonNode(JsonMap{}), params);
		if(ok)
			markApplied();
		return ok;
	}

	if(action == "remove_object")
	{
		if(!params["objectId"].isNumber())
		{
			complain("RPG provision remove_object: objectId is required!");
			return false;
		}
		const int idNum = static_cast<int>(params["objectId"].Integer());
		if(idNum < 0)
		{
			complain("RPG provision remove_object: invalid objectId!");
			return false;
		}
		const ObjectInstanceID objectId(idNum);
		const CGObjectInstance * object = gameInfo().tryGetObj(objectId);
		if(!object)
		{
			// Already removed: replay is idempotent.
			logGlobal->info("Story Teller RPG provision: object %d already removed for %s", idNum, pack.player.toString());
			markApplied();
			return true;
		}
		if(object->ID == Obj::HERO || object->ID == Obj::TOWN)
		{
			complain("RPG provision remove_object: hero/town objects are not valid map-outcome targets!");
			return false;
		}
		const bool removed = removeObject(object, pack.player);
		if(removed)
		{
			logGlobal->info("Story Teller RPG provision: removed map object %d for %s", idNum, pack.player.toString());
			markApplied();
		}
		return removed;
	}

	complain("RPG provision: unsupported action " + action);
	return false;
}

void CGameHandler::finalizeRpgSession(PlayerColor player, const std::string & reason)
{
	const PlayerState * p = gameInfo().tryGetPlayerState(player);
	if(!p || p->status != EPlayerStatus::INGAME)
		return;

	logGlobal->info("Story Teller RPG session ends for %s: reason=%s", player.toString(), reason);
	auto result = EVictoryLossCheckResult::defeat(MetaString::createFromTextID("vcmi.rpg.heroDefeated"), MetaString::createFromTextID("core.genrltxt.8"));
	InfoWindow iw;
	getVictoryLossMessage(player, result, iw);
	sendAndApply(iw);

	PlayerEndsGame peg;
	peg.player = player;
	peg.victoryLossCheckResult = result;
	peg.statistic = *statistics;
	addStatistics(peg.statistic);
	sendAndApply(peg);
	turnOrder->removePlayer(player);

	auto heroes = p->getHeroes();
	for(const auto * hero : heroes)
		if(hero)
			removeObject(hero, player);

	for(const auto * obj : gameState().getMap().getObjects())
		if(obj && obj->tempOwner == player)
			setOwner(obj, PlayerColor::NEUTRAL);

	if(!checkNoPlayersLeftInGame() && gameServer().getState() != EServerState::SHUTDOWN)
		turnOrder->resumeTurnOrder();
}

bool CGameHandler::answerRpgInteraction(const RpgInteractionAnswer & pack)
{
	RpgResolution resolution;
	resolution.requestId = pack.requestId;
	resolution.engine = pack.engine;
	resolution.action = pack.action;
	resolution.optionId = pack.optionId;
	resolution.paramsJson = pack.paramsJson;
	resolution.fallback = pack.fallback;

	logGlobal->trace("Player %s answers RPG interaction %d with engine=%s action=%s option=%s", pack.player.toString(), pack.questionID, resolution.engine, resolution.action, resolution.optionId);

	switch(activities->submitRpgReply(pack.questionID, pack.player, resolution))
	{
		case ReplyOutcome::Accepted:
			if (auto * serverObject = dynamic_cast<CVCMIServer *>(&server))
			{
				if (serverObject->worldRuntime() && serverObject->worldRuntime()->isEnabled())
					serverObject->worldRuntime()->noteInteractionAnswered(pack.player.getNum(), resolution.engine, resolution.action);
			}
			return true;

		case ReplyOutcome::IgnoredAlreadyCompleted:
			complain(boost::str(boost::format("Player %s replied to RPG interaction %d that is already resolved") % pack.player.toString() % pack.questionID));
			return true;

		case ReplyOutcome::IgnoredAlreadyAnswered:
			complain(boost::str(boost::format("Player %s replied to RPG interaction %d more than once") % pack.player.toString() % pack.questionID));
			return true;

		case ReplyOutcome::RejectedWrongPlayer:
			logGlobal->warn("Player %s replied to RPG interaction %d that does not affect them!\nActivities:\n%s", pack.player, pack.questionID, activities->describeStacks());
			COMPLAIN_RET("Attempt to answer an RPG interaction of another player!");

		case ReplyOutcome::RejectedMissingAnswer:
		case ReplyOutcome::RejectedInvalidAnswer:
			logGlobal->warn("Player %s replied to RPG interaction %d with an invalid resolution!\nActivities:\n%s", pack.player, pack.questionID, activities->describeStacks());
			COMPLAIN_RET("This RPG interaction answer was not offered!");

		case ReplyOutcome::RejectedNotAnswerable:
			logGlobal->warn("Player %s replied to RPG interaction %d that cannot be ended by an answer!\nActivities:\n%s", pack.player, pack.questionID, activities->describeStacks());
			COMPLAIN_RET("This activity cannot be ended by player's answer!");

		case ReplyOutcome::RejectedUnknownActivity:
		default:
			logGlobal->error("Player %s replied to unknown RPG interaction %d!\nActivities:\n%s", pack.player, pack.questionID, activities->describeStacks());
			COMPLAIN_RET("Attempt to answer an RPG interaction that does not exist!");
	}
}

void CGameHandler::startBattle(const CArmedInstance *army1, const CArmedInstance *army2, int3 tile, const CGHeroInstance *hero1, const CGHeroInstance *hero2, const BattleLayout & layout, const CGTownInstance *town)
{
	if(isRpgManaged(gameState().getStartInfo()) && rpgResolutionDepth == 0)
	{
		PlayerColor player = PlayerColor::CANNOT_DETERMINE;
		if(hero1 && hero1->tempOwner.isValidPlayer())
			player = hero1->tempOwner;
		else if(hero2 && hero2->tempOwner.isValidPlayer())
			player = hero2->tempOwner;
		else if(army1 && army1->getOwner().isValidPlayer())
			player = army1->getOwner();
		else if(army2 && army2->getOwner().isValidPlayer())
			player = army2->getOwner();
		else
		{
			for(const auto & [color, state] : gameState().players)
			{
				if(state.isHuman())
				{
					player = color;
					break;
				}
			}
		}

		if(player.isValidPlayer())
		{
			RpgInteractionRequest request;
			request.player = player;
			request.kind = "battle.resolve";
			request.defaultEngine = "vcmi";
			request.defaultAction = "vcmi_battle";
			JsonNode context;
			context["attackerId"] = JsonNode(army1->id.getNum());
			context["defenderId"] = JsonNode(army2->id.getNum());
			context["heroAttackerId"] = JsonNode(hero1 ? hero1->id.getNum() : -1);
			context["heroDefenderId"] = JsonNode(hero2 ? hero2->id.getNum() : -1);
			context["townId"] = JsonNode(town ? town->id.getNum() : -1);
			context["tileX"] = JsonNode(tile.x);
			context["tileY"] = JsonNode(tile.y);
			context["tileZ"] = JsonNode(tile.z);
			request.contextJson = context.toCompactString();

			const ObjectInstanceID attackerId = army1->id;
			const ObjectInstanceID defenderId = army2->id;
			const ObjectInstanceID heroAttackerId = hero1 ? hero1->id : ObjectInstanceID::NONE;
			const ObjectInstanceID heroDefenderId = hero2 ? hero2->id : ObjectInstanceID::NONE;
			const ObjectInstanceID townId = town ? town->id : ObjectInstanceID::NONE;
			const BattleLayout capturedLayout = layout;
			showRpgInteraction(&request, [this, attackerId, defenderId, tile, heroAttackerId, heroDefenderId, townId, capturedLayout](const RpgResolution & resolution)
			{
				if(resolution.action == "rpg_combat" || resolution.action == "leave")
				{
					logGlobal->info("RPG battle.resolve handled by %s (no VCMI battle): action=%s", resolution.engine, resolution.action);
					return;
				}
				const auto * attacker = dynamic_cast<const CArmedInstance *>(gameInfo().getObjInstance(attackerId));
				const auto * defender = dynamic_cast<const CArmedInstance *>(gameInfo().getObjInstance(defenderId));
				const auto * h1 = heroAttackerId.hasValue() ? dynamic_cast<const CGHeroInstance *>(gameInfo().getObjInstance(heroAttackerId)) : nullptr;
				const auto * h2 = heroDefenderId.hasValue() ? dynamic_cast<const CGHeroInstance *>(gameInfo().getObjInstance(heroDefenderId)) : nullptr;
				const auto * townObj = townId.hasValue() ? dynamic_cast<const CGTownInstance *>(gameInfo().getObjInstance(townId)) : nullptr;
				if(!attacker || !defender)
					return;
				battles->startBattle(attacker, defender, tile, h1, h2, capturedLayout, townObj);
			});
			return;
		}
	}

	battles->startBattle(army1, army2, tile, hero1, hero2, layout, town);
}

void CGameHandler::startBattle(const CArmedInstance *army1, const CArmedInstance *army2 )
{
	const auto * h1 = army1 && army1->ID == Obj::HERO ? dynamic_cast<const CGHeroInstance *>(army1) : nullptr;
	const auto * h2 = army2 && army2->ID == Obj::HERO ? dynamic_cast<const CGHeroInstance *>(army2) : nullptr;
	startBattle(army1, army2, army2->visitablePos(), h1, h2, BattleLayout::createDefaultLayout(gameInfo(), army1, army2), nullptr);
}

