/*
 * StoryTellerInteraction.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: human client handling for universal RPG gateway requests.
 */
#include "StdInc.h"
#include "CPlayerInterface.h"

#include "GameEngine.h"
#include "GameInstance.h"
#include "HeroMovementController.h"
#include "StoryTellerChoiceWindow.h"
#include "StoryTellerGateway.h"
#include "media/ISoundPlayer.h"
#include "windows/InfoWindows.h"
#include "gui/WindowHandler.h"

#include "../lib/CSoundBase.h"
#include "../lib/callback/CCallback.h"
#include "../lib/ConditionalWait.h"
#include "../lib/StoryTellerRpg.h"
#include "../lib/json/JsonNode.h"
#include "../lib/networkPacks/PacksForClient.h"
#include "../lib/networkPacks/PacksForServer.h"

#include <utility>

namespace
{
JsonNode parseJsonObjectOrDefault(const std::string & raw)
{
	if(raw.empty())
		return JsonNode(JsonMap{});
	try
	{
		JsonNode parsed(raw.data(), raw.size(), "storyteller-rpg");
		if(parsed.isStruct())
			return parsed;
	}
	catch(...)
	{
	}
	return JsonNode(JsonMap{});
}
}

void CPlayerInterface::showRpgInteraction(const RpgInteractionRequest & request)
{
	const std::string text = request.text.toString(&GAME->translator());
	const std::string sessionId = StoryTellerGateway::get().sessionId();
	const std::string requestId = (sessionId.empty() ? "test" : sessionId) + "-q" + std::to_string(request.questionID.getNum());

	JsonNode root;
	root["contractVersion"] = JsonNode(1);
	root["requestId"] = JsonNode(requestId);
	root["kind"] = JsonNode(request.kind);
	root["text"] = JsonNode(text);
	root["context"] = parseJsonObjectOrDefault(request.contextJson);
	root["defaultEngine"] = JsonNode(request.defaultEngine.empty() ? "vcmi" : request.defaultEngine);
	if(!request.defaultAction.empty())
		root["defaultAction"] = JsonNode(request.defaultAction);
	if(!sessionId.empty())
		root["sessionId"] = JsonNode(sessionId);

	JsonNode & optionsNode = root["defaultOptions"];
	optionsNode.setType(JsonNode::JsonType::DATA_VECTOR);
	for(const auto & option : request.defaultOptions)
	{
		JsonNode node;
		node["id"] = JsonNode(option.id);
		node["label"] = JsonNode(option.label.toString(&GAME->translator()));
		node["engine"] = JsonNode(option.engine.empty() ? "vcmi" : option.engine);
		node["action"] = JsonNode(option.action);
		node["params"] = parseJsonObjectOrDefault(option.paramsJson);
		optionsNode.Vector().push_back(std::move(node));
	}

	const std::string requestJson = root.toCompactString();
	StoryTellerGatewayResolution resolution = StoryTellerGateway::get().resolve(requestJson, 5000);
	const bool gatewayResolved = resolution.ok && !resolution.action.empty();

	struct ChoiceOption
	{
		std::string id;
		std::string label;
		std::string engine;
		std::string action;
		std::string paramsJson;
	};

	std::vector<ChoiceOption> choices;
	bool fallback = !gatewayResolved;
	std::string directEngine;
	std::string directAction;
	std::string directOptionId;
	std::string directParamsJson = "{}";

	if(gatewayResolved)
	{
		directEngine = resolution.engine;
		directAction = resolution.action;
		directOptionId = resolution.optionId;
		directParamsJson = resolution.paramsJson;
		fallback = resolution.fallback;
		for(const auto & option : resolution.options)
			choices.push_back({option.id, option.label, option.engine, option.action, option.paramsJson});
	}

	if(choices.empty() && (!gatewayResolved || directAction == "show_options"))
	{
		// Gateway unavailable/empty options: use VCMI defaults with structured IDs/actions.
		for(const auto & option : request.defaultOptions)
			choices.push_back({option.id, option.label.toString(&GAME->translator()), option.engine.empty() ? "vcmi" : option.engine, option.action, option.paramsJson});
		fallback = true;
		directEngine = request.defaultEngine.empty() ? "vcmi" : request.defaultEngine;
		directAction = request.defaultAction;
	}

	auto sendAnswer = [this](std::string requestIdValue, QuestionID questionID, const ChoiceOption * choice, std::string engine, std::string action, std::string optionId, std::string paramsJson, bool fallbackFlag)
	{
		RpgInteractionAnswer answer;
		answer.questionID = questionID;
		answer.requestId = std::move(requestIdValue);
		answer.engine = choice ? choice->engine : std::move(engine);
		answer.action = choice ? choice->action : std::move(action);
		answer.optionId = choice ? choice->id : std::move(optionId);
		answer.paramsJson = choice ? choice->paramsJson : std::move(paramsJson);
		answer.fallback = fallbackFlag;
		if(cb)
			cb->sendRpgInteractionAnswer(answer);
	};

	if(!choices.empty())
	{
		std::vector<std::string> labels;
		labels.reserve(choices.size());
		for(const auto & choice : choices)
			labels.push_back(choice.label);

		waitWhileDialog();
		closeActiveLevelUpDialog();
		movementController->requestMovementAbort();
		ENGINE->sound().playSound(static_cast<soundBase::soundID>(request.soundID));
		if(showingDialog)
			showingDialog->setBusy();

		auto callback = [this, requestId, questionID = request.questionID, choices, sendAnswer, fallback](int32_t answer) mutable
		{
			if(answer > 0 && static_cast<size_t>(answer) <= choices.size())
			{
				const ChoiceOption & choice = choices[static_cast<size_t>(answer - 1)];
				sendAnswer(requestId, questionID, &choice, {}, {}, {}, {}, fallback);
			}
			else
			{
				ChoiceOption leave{"leave", "Leave", "vcmi", "leave", "{}"};
				sendAnswer(requestId, questionID, &leave, {}, {}, {}, {}, true);
			}
		};
		ENGINE->windows().createAndPushWindow<StoryTellerChoiceWindow>(text, playerID, labels, request.questionID, request.cancel(), callback);
		return;
	}

	// No choices and no show_options resolution: answer immediately.
	if(directAction.empty())
	{
		directAction = isRpgActionAllowed(request.kind, "leave") ? "leave" : "fallback";
		directEngine = "vcmi";
		fallback = true;
	}
	// Avoid echoing show_options back to the server without options.
	if(directAction == "show_options")
	{
		directAction = "leave";
		directEngine = "vcmi";
		fallback = true;
	}
	sendAnswer(requestId, request.questionID, nullptr, directEngine.empty() ? "vcmi" : directEngine, directAction, directOptionId, directParamsJson, fallback);
}
