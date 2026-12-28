/*
 * StoryTellerCommands.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * agent automation and overlay console commands, kept out of upstream files.
 * See docs/adr/0004-direct-load-map-save-bridge-cli.md and 0011-web-overlay-ui-injection.md.
 */
#include "StdInc.h"
#include "StoryTellerCommands.h"

#include "Client.h"
#include "CPlayerInterface.h"
#include "GameEngine.h"
#include "GameInstance.h"
#include "PlayerLocalState.h"
#include "StoryTellerUi.h"
#include "../lib/json/JsonNode.h"
#include "battle/BattleResultWindow.h"
#include "gui/WindowHandler.h"
#include "widgets/Buttons.h"
#include "widgets/CComponent.h"
#include "windows/InfoWindows.h"
#include "../lib/CConfigHandler.h"
#include "../lib/CPlayerState.h"
#include "../lib/callback/CCallback.h"
#include "../lib/constants/EntityIdentifiers.h"
#include "../lib/logging/VisualLogger.h"
#include "../lib/mapObjects/CGHeroInstance.h"
#include "../lib/mapObjects/CGObjectInstance.h"
#include "../lib/networkPacks/PacksForServer.h"
#include "../lib/pathfinder/CGPathNode.h"

#include <chrono>
#include <limits>

namespace
{
void agentLog(const std::string & message)
{
	logGlobal->info("agent: %s", message);
}

bool clickButton(const std::shared_ptr<CButton> & button)
{
	if(!button || button->isBlocked())
		return false;
	Point cursor(0, 0);
	button->clickPressed(cursor);
	button->clickReleased(cursor);
	return true;
}

void agentAnswer(const std::string & rawAnswer)
{
	if(!GAME || !ENGINE)
		return;
	std::string answer = rawAnswer;
	for(char & c : answer)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	bool isNo = answer == "no" || answer == "n" || answer == "0" || answer == "cancel";
	bool isYes = answer == "yes" || answer == "y" || answer == "accept";
	int number = 0;
	if(!isYes && !isNo)
	{
		try
		{
			number = std::stoi(answer);
		}
		catch(...)
		{
			agentLog("answer: invalid value");
			return;
		}
		if(number > 0)
			isYes = true;
		else
			isNo = true;
	}
	else if(isYes)
	{
		number = 1;
	}
	auto windows = ENGINE->windows().findWindows<CInfoWindow>();
	if(windows.empty())
	{
		auto battleResults = ENGINE->windows().findWindows<BattleResultWindow>();
		if(!battleResults.empty())
		{
			auto resultWindow = battleResults.back();
			if(isNo)
				resultWindow->bRepeatf();
			else
				resultWindow->bExitf();
			agentLog("answer: battle result handled");
			return;
		}
		agentLog("answer: no info/selection window");
		return;
	}
	auto window = windows.back();
	if(auto sel = std::dynamic_pointer_cast<CSelWindow>(window))
	{
		if(isNo)
		{
			if(!sel->buttons.empty() && clickButton(sel->buttons.back()))
				agentLog("answer: cancel/close selection");
			else
				agentLog("answer: no cancel button");
			return;
		}
		const int index = number - 1;
		if(sel->components && sel->components->selectIndex(index))
		{
			if(!sel->buttons.empty() && clickButton(sel->buttons.front()))
				agentLog("answer: selected option " + std::to_string(index + 1));
			else
				agentLog("answer: no OK button");
		}
		else
		{
			agentLog("answer: cannot select option " + std::to_string(index + 1));
		}
		return;
	}
	if(window->buttons.empty())
	{
		window->close();
		agentLog("answer: closed window");
		return;
	}
	if(window->buttons.size() == 1)
	{
		clickButton(window->buttons.front());
		agentLog("answer: clicked OK");
		return;
	}
	size_t index = isNo ? 1 : 0;
	if(number > 1 && static_cast<size_t>(number) <= window->buttons.size())
		index = static_cast<size_t>(number - 1);
	if(clickButton(window->buttons[index]))
		agentLog("answer: clicked button " + std::to_string(index));
	else
		agentLog("answer: button unavailable");
}

void agentMove(bool hasCoords, int x, int y, int z)
{
	if(!GAME || !ENGINE)
		return;
	auto * iface = GAME->interface();
	if(!iface || !iface->cb || !iface->localState)
	{
		agentLog("move: no active player interface");
		return;
	}
	if(CPlayerInterface::battleInt)
	{
		agentLog("move: battle active");
		return;
	}
	if(!iface->makingTurn)
	{
		agentLog("move: not player's turn");
		return;
	}
	if(iface->showingDialog && iface->showingDialog->isBusy())
	{
		agentLog("move: dialog busy");
		return;
	}
	auto * state = iface->localState.get();
	const CGHeroInstance * hero = state->getCurrentHero();
	if(!hero)
	{
		const auto & heroes = state->getWanderingHeroes();
		if(!heroes.empty())
		{
			hero = heroes.front();
			state->setSelection(hero);
		}
	}
	if(!hero)
	{
		agentLog("move: no hero available");
		return;
	}
	auto paths = iface->getPathsInfo(hero);
	if(!paths)
	{
		agentLog("move: pathfinder unavailable");
		return;
	}
	int3 target(-1, -1, -1);
	if(hasCoords)
	{
		target = int3(x, y, z);
	}
	else
	{
		int bestCost = std::numeric_limits<int>::max();
		const int3 heroPos = hero->visitablePos();
		for(const CGObjectInstance * obj : iface->cb->getAllVisitableObjs())
		{
			if(!obj || obj->ID == Obj::HERO || obj->ID == Obj::EVENT || obj->ID == Obj::MONSTER)
				continue;
			const int3 pos = obj->visitablePos();
			if(pos == heroPos)
				continue;
			const CGPathNode * node = paths->getPathInfo(pos, EPathfindingLayer::LAND);
			if(!node || !node->reachable() || node->turns != 0)
				continue;
			CGPath path;
			if(!paths->getPath(path, pos, EPathfindingLayer::LAND))
				continue;
			if(path.nodes.size() <= 1 || path.nextNode().turns != 0)
				continue;
			bool guarded = false;
			for(const CGPathNode & pathNode : path.nodes)
			{
				if(pathNode.accessible == EPathAccessibility::GUARDED)
				{
					guarded = true;
					break;
				}
			}
			if(guarded)
				continue;
			int cost = static_cast<int>(path.nodes.size()) + (obj->ID == Obj::TOWN ? 10000 : 0);
			if(cost < bestCost)
			{
				bestCost = cost;
				target = pos;
			}
		}
		if(target.x < 0)
		{
			// Fallback: step to a reachable passable tile within a small radius.
			int bestLen = 0;
			for(int dx = -4; dx <= 4; ++dx)
			{
				for(int dy = -4; dy <= 4; ++dy)
				{
					if(dx == 0 && dy == 0)
						continue;
					const int3 pos(heroPos.x + dx, heroPos.y + dy, heroPos.z);
					if(pos.x < 0 || pos.y < 0 || pos.x >= paths->sizes.x || pos.y >= paths->sizes.y || pos.z < 0 || pos.z >= paths->sizes.z)
						continue;
					const CGPathNode * node = paths->getPathInfo(pos, EPathfindingLayer::LAND);
					if(!node || !node->reachable() || node->turns != 0)
						continue;
					CGPath path;
					if(!paths->getPath(path, pos, EPathfindingLayer::LAND))
						continue;
					if(path.nodes.size() <= 1 || path.nextNode().turns != 0)
						continue;
					bool guarded = false;
					for(const CGPathNode & pathNode : path.nodes)
					{
						if(pathNode.accessible == EPathAccessibility::GUARDED)
						{
							guarded = true;
							break;
						}
					}
					if(guarded)
						continue;
					if(static_cast<int>(path.nodes.size()) > bestLen)
					{
						bestLen = static_cast<int>(path.nodes.size());
						target = pos;
					}
				}
			}
		}
	}
	if(target.x < 0)
	{
		agentLog("move: no reachable target");
		return;
	}
	if(!state->setPath(hero, target, EPathfindingLayer::LAND) || !state->hasPath(hero))
	{
		agentLog("move: cannot build path to " + target.toString());
		return;
	}
	const CGPath & path = state->getPath(hero);
	if(path.nodes.size() <= 1 || path.nextNode().turns != 0)
	{
		agentLog("move: target beyond current movement");
		state->erasePath(hero);
		return;
	}
	iface->moveHero(hero, path);
	agentLog("move: requested to " + target.toString());
}

void agentAttack()
{
	if(!GAME || !ENGINE)
		return;
	auto * iface = GAME->interface();
	if(!iface || !iface->cb || !iface->localState)
	{
		agentLog("attack: no active player interface");
		return;
	}
	if(CPlayerInterface::battleInt)
	{
		agentLog("attack: battle active");
		return;
	}
	if(!iface->makingTurn)
	{
		agentLog("attack: not player's turn");
		return;
	}
	if(iface->showingDialog && iface->showingDialog->isBusy())
	{
		agentLog("attack: dialog busy");
		return;
	}
	auto * state = iface->localState.get();
	const CGHeroInstance * hero = state->getCurrentHero();
	if(!hero)
	{
		const auto & heroes = state->getWanderingHeroes();
		if(!heroes.empty())
		{
			hero = heroes.front();
			state->setSelection(hero);
		}
	}
	if(!hero)
	{
		agentLog("attack: no hero available");
		return;
	}
	auto paths = iface->getPathsInfo(hero);
	if(!paths)
	{
		agentLog("attack: pathfinder unavailable");
		return;
	}
	const int3 heroPos = hero->visitablePos();
	int3 target(-1, -1, -1);
	int bestCost = std::numeric_limits<int>::max();
	for(const CGObjectInstance * obj : iface->cb->getAllVisitableObjs())
	{
		if(!obj || obj->ID != Obj::MONSTER)
			continue;
		const int3 pos = obj->visitablePos();
		if(pos == heroPos)
			continue;
		const CGPathNode * node = paths->getPathInfo(pos, EPathfindingLayer::LAND);
		if(!node || !node->reachable() || node->turns != 0)
			continue;
		CGPath path;
		if(!paths->getPath(path, pos, EPathfindingLayer::LAND))
			continue;
		if(path.nodes.size() <= 1 || path.nextNode().turns != 0)
			continue;
		int cost = static_cast<int>(path.nodes.size());
		if(cost < bestCost)
		{
			bestCost = cost;
			target = pos;
		}
	}
	if(target.x < 0)
	{
		agentLog("attack: no reachable monster");
		return;
	}
	if(!state->setPath(hero, target, EPathfindingLayer::LAND) || !state->hasPath(hero))
	{
		agentLog("attack: cannot build path");
		return;
	}
	const CGPath & path = state->getPath(hero);
	if(path.nodes.size() <= 1 || path.nextNode().turns != 0)
	{
		agentLog("attack: monster beyond current movement");
		state->erasePath(hero);
		return;
	}
	iface->moveHero(hero, path);
	agentLog("attack: requested to monster at " + target.toString());
}
}

void StoryTellerCommands::handleAgentCommand(std::istringstream & singleWordBuffer)
{
	std::string subcommand;
	singleWordBuffer >> subcommand;
	for(char & c : subcommand)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if(!GAME || !ENGINE)
	{
		std::cout << "agent: no running game\n";
		return;
	}
	if(subcommand == "move")
	{
		int x = 0;
		int y = 0;
		int z = 0;
		bool hasCoords = static_cast<bool>(singleWordBuffer >> x);
		if(hasCoords && !(singleWordBuffer >> y))
			hasCoords = false;
		if(hasCoords && !(singleWordBuffer >> z))
			z = 0;
		ENGINE->dispatchMainThread([hasCoords, x, y, z]() { agentMove(hasCoords, x, y, z); });
	}
	else if(subcommand == "attack")
	{
		ENGINE->dispatchMainThread([]() { agentAttack(); });
	}
	else if(subcommand == "quickcombat")
	{
		ENGINE->dispatchMainThread([]() {
			Settings adventure = settings.write["adventure"];
			adventure["quickCombat"].Bool() = true;
			adventure["forceQuickCombat"].Bool() = true;
			agentLog("quickcombat: enabled");
		});
	}
	else if(subcommand == "answer")
	{
		std::string answer;
		singleWordBuffer >> answer;
		ENGINE->dispatchMainThread([answer]() { agentAnswer(answer); });
	}
	else if(subcommand == "endturn")
	{
		ENGINE->dispatchMainThread([]() {
			if(!GAME || !GAME->interface() || !GAME->interface()->cb)
				return;
			auto * iface = GAME->interface();
			if(CPlayerInterface::battleInt)
			{
				agentLog("endturn: battle active");
				return;
			}
			if(!iface->makingTurn)
			{
				agentLog("endturn: not player's turn");
				return;
			}
			iface->makingTurn = false;
			iface->cb->endTurn();
			agentLog("endturn: sent");
		});
	}
	else if(subcommand == "save")
	{
		std::string name;
		singleWordBuffer >> name;
		if(name.empty())
			name = "Saves/agent-p0";
		ENGINE->dispatchMainThread([name]() {
			if(!GAME || !GAME->interface() || !GAME->interface()->cb)
				return;
			GAME->interface()->cb->save(name, false);
			agentLog("save: requested " + name);
		});
	}
	else if(subcommand == "quit")
	{
		ENGINE->dispatchMainThread([]() {
			if(GAME)
				GAME->onShutdownRequested(false);
		});
	}
	else if(subcommand == "status")
	{
		ENGINE->dispatchMainThread([]() {
			if(!GAME || !GAME->interface())
			{
				agentLog("status: no player interface");
				return;
			}
			auto * iface = GAME->interface();
			const size_t heroes = iface->localState ? iface->localState->getWanderingHeroes().size() : 0;
			const size_t windows = ENGINE->windows().findWindows<CInfoWindow>().size();
			const PlayerState * state = iface->cb ? iface->cb->tryGetPlayerState(iface->playerID) : nullptr;
			int towns = -1;
			int ownedHeroes = -1;
			int armyStacks = 0;
			long long gold = -1;
			if(state)
			{
				towns = static_cast<int>(state->getTowns().size());
				ownedHeroes = static_cast<int>(state->getHeroes().size());
				for(const auto * hero : state->getHeroes())
					armyStacks += hero->stacksCount();
				gold = state->resources[EGameResID::GOLD];
			}
			std::string heroPos = "-";
			std::string nearestMonster = "-";
			const CGHeroInstance * activeHero = iface->localState && !iface->localState->getWanderingHeroes().empty()
				? iface->localState->getWanderingHeroes().front()
				: nullptr;
			if(activeHero && iface->cb)
			{
				const int3 pos = activeHero->visitablePos();
				heroPos = pos.toString() + "/move=" + std::to_string(activeHero->movementPointsRemaining());
				int best = std::numeric_limits<int>::max();
				for(const CGObjectInstance * obj : iface->cb->getAllVisitableObjs())
				{
					if(!obj || obj->ID != Obj::MONSTER)
						continue;
					const int3 mpos = obj->visitablePos();
					const int dist = std::abs(mpos.x - pos.x) + std::abs(mpos.y - pos.y) + std::abs(mpos.z - pos.z) * 100;
					if(dist < best)
					{
						best = dist;
						nearestMonster = mpos.toString() + "/dist=" + std::to_string(dist);
					}
				}
			}
			agentLog(
				"status: player=" + std::to_string(iface->playerID.getNum()) +
				" makingTurn=" + (iface->makingTurn ? "true" : "false") +
				" battle=" + (CPlayerInterface::battleInt ? "true" : "false") +
				" heroes=" + std::to_string(heroes) +
				" ownedHeroes=" + std::to_string(ownedHeroes) +
				" towns=" + std::to_string(towns) +
				" armyStacks=" + std::to_string(armyStacks) +
				" gold=" + std::to_string(gold) +
				" hero=" + heroPos +
				" nearestMonster=" + nearestMonster +
				" dialogs=" + std::to_string(windows));
		});
	}
	else
	{
		std::cout << "agent: unknown subcommand (move|attack|quickcombat|answer|endturn|save|quit|status)\n";
	}
}

void StoryTellerCommands::handleRpgCommand(std::istringstream & singleWordBuffer)
{
	std::string subcommand;
	singleWordBuffer >> subcommand;
	for(char & c : subcommand)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if(subcommand == "provision" || subcommand == "mapoutcome")
	{
		std::string json;
		std::getline(singleWordBuffer, json);
		const size_t first = json.find_first_not_of(" \t\r\n");
		if(first == std::string::npos)
		{
			std::cout << "rpg: " << subcommand << " json required\n";
			return;
		}
		json.erase(0, first);
		const std::string logPrefix = subcommand == "mapoutcome" ? "rpg mapoutcome" : "rpg provision";
		ENGINE->dispatchMainThread([json, logPrefix]() {
			if(!GAME || !GAME->interface() || !GAME->interface()->cb)
			{
				agentLog(logPrefix + ": no active player interface");
				return;
			}
			std::string requestId;
			try
			{
				JsonNode parsed(json.data(), json.size(), "rpg-provision");
				if(parsed.isStruct() && parsed["requestId"].isString())
					requestId = parsed["requestId"].String();
			}
			catch(...)
			{
			}
			if(requestId.empty())
				requestId = (logPrefix == "rpg mapoutcome" ? "mapoutcome-console-" : "provision-console-") + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
			RpgProvisionRequest pack;
			pack.requestId = requestId;
			pack.paramsJson = json;
			GAME->interface()->cb->sendRpgProvisionRequest(pack);
			agentLog(logPrefix + ": requested");
		});
		return;
	}
	std::cout << "rpg: unknown subcommand (provision|mapoutcome)\n";
}

void StoryTellerCommands::handleUiCommand(std::istringstream & singleWordBuffer)
{
	std::string subcommand;
	singleWordBuffer >> subcommand;
	for(char & c : subcommand)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if(subcommand.empty() || subcommand == "status")
	{
		if(ENGINE)
		{
			ENGINE->dispatchMainThread([]() {
				std::cout << "ui: status " << StoryTellerUi::statusJson() << "\n";
			});
		}
		else
		{
			std::cout << "ui: status " << StoryTellerUi::statusJson() << "\n";
		}
		return;
	}
	if(subcommand == "window")
	{
		if(ENGINE)
		{
			ENGINE->dispatchMainThread([]() {
				std::cout << "ui: window " << StoryTellerUi::windowInfoJson() << "\n";
			});
		}
		else
		{
			std::cout << "ui: window " << StoryTellerUi::windowInfoJson() << "\n";
		}
		return;
	}
	if(subcommand == "pause" || subcommand == "resume")
	{
		const bool paused = subcommand == "pause";
		std::string reason;
		singleWordBuffer >> reason;
		if(reason.empty())
			reason = "console";
		if(ENGINE)
		{
			ENGINE->dispatchMainThread([paused, reason]() {
				StoryTellerUi::setPaused(paused, reason);
				std::cout << "ui: " << (paused ? "paused" : "resumed") << " paused="
					<< (StoryTellerUi::isPaused() ? "true" : "false") << "\n";
			});
		}
		else
		{
			StoryTellerUi::setPaused(paused, reason);
			std::cout << "ui: " << (paused ? "paused" : "resumed") << " paused="
				<< (StoryTellerUi::isPaused() ? "true" : "false") << "\n";
		}
		return;
	}
	std::cout << "ui: unknown subcommand (pause|resume|status|window)\n";
}
