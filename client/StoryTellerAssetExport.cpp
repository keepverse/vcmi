/*
 * StoryTellerAssetExport.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: decode live VCMI images and animation frames to PNG bytes.
 */
#include "StdInc.h"
#include "StoryTellerAssetExport.h"

#include "render/CAnimation.h"
#include "render/CBitmapHandler.h"
#include "render/CDefFile.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "GameEngine.h"

#include "../lib/filesystem/Filesystem.h"
#include "../lib/filesystem/ResourcePath.h"
#include "../lib/VCMIDirs.h"
#include "../lib/GameConstants.h"
#include "../lib/Point.h"
#include "../lib/texts/TextOperations.h"

#ifdef VCMI_SDL3
#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>
#else
#include <SDL_surface.h>
#include <SDL_image.h>
#endif

#include <algorithm>
#include <atomic>
#include <fstream>

namespace
{
	std::atomic<int> exportSerial{0};

	EImageBlitMode parseBlitMode(const std::string & mode)
	{
		if(mode == "opaque")
			return EImageBlitMode::OPAQUE;
		if(mode == "colorkey")
			return EImageBlitMode::COLORKEY;
		if(mode == "shadow")
			return EImageBlitMode::WITH_SHADOW;
		return EImageBlitMode::SIMPLE;
	}

	AnimationPath resolveAnimationPath(const std::string & animationId)
	{
		AnimationPath direct = AnimationPath::builtin(animationId);
		if(CResourceHandler::get()->existsResource(direct))
			return direct;
		AnimationPath sprites = direct.addPrefix("SPRITES/");
		if(CResourceHandler::get()->existsResource(sprites))
			return sprites;
		return direct;
	}

	void applyPlayer(const std::shared_ptr<IImage> & image, std::optional<int> player)
	{
		if(!image || !player.has_value())
			return;
		if(*player < 0 || *player >= PlayerColor::PLAYER_LIMIT_I)
			return;
		image->playerColored(PlayerColor(*player));
	}

	void groupCanvas(const AnimationPath & path, int group, int & width, int & height)
	{
		width = 0;
		height = 0;
		try
		{
			CDefFile def(path);
			const auto entries = def.getEntries();
			auto it = entries.find(static_cast<size_t>(group));
			if(it == entries.end())
				return;
			for(size_t frame = 0; frame < it->second; ++frame)
			{
				const auto info = def.getFrameInfo(frame, static_cast<size_t>(group));
				width = std::max(width, static_cast<int>(info.fullWidth));
				height = std::max(height, static_cast<int>(info.fullHeight));
			}
		}
		catch(const std::exception &)
		{
		}
	}

	std::optional<StoryTellerAssetExport::PngBytes> writePng(const std::shared_ptr<IImage> & image, int canvasWidth, int canvasHeight)
	{
		if(!image)
			return std::nullopt;

		const int width = canvasWidth > 0 ? canvasWidth : image->width();
		const int height = canvasHeight > 0 ? canvasHeight : image->height();
		if(width <= 0 || height <= 0)
			return std::nullopt;

#ifdef VCMI_SDL3
		SDL_Surface * canvas = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
		if(!canvas)
			return std::nullopt;
		SDL_FillSurfaceRect(canvas, nullptr, 0);
#else
		SDL_Surface * canvas = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_RGBA32);
		if(!canvas)
			return std::nullopt;
		SDL_FillRect(canvas, nullptr, 0);
#endif
		image->draw(canvas, Point(0, 0), nullptr, 1);

		const auto dir = VCMIDirs::get().userCachePath() / "storyteller-assets";
		boost::filesystem::create_directories(dir);
		const auto file = dir / ("frame-" + std::to_string(++exportSerial) + ".png");
		IMG_SavePNG(canvas, TextOperations::filesystemPathToUtf8(file).c_str());

#ifdef VCMI_SDL3
		SDL_DestroySurface(canvas);
#else
		SDL_FreeSurface(canvas);
#endif

		std::ifstream in(file.c_str(), std::ios::binary);
		if(!in)
			return std::nullopt;
		std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		in.close();
		boost::system::error_code ignored;
		boost::filesystem::remove(file, ignored);
		if(bytes.size() < 8)
			return std::nullopt;

		StoryTellerAssetExport::PngBytes result;
		result.bytes = std::move(bytes);
		result.width = width;
		result.height = height;
		return result;
	}

	// Same PNG emission for a decoded SDL surface (BitmapHandler path below).
	std::optional<StoryTellerAssetExport::PngBytes> writePngSurface(SDL_Surface * surface)
	{
		if(!surface || surface->w <= 0 || surface->h <= 0)
			return std::nullopt;

#ifdef VCMI_SDL3
		SDL_Surface * canvas = SDL_CreateSurface(surface->w, surface->h, SDL_PIXELFORMAT_RGBA32);
		if(!canvas)
			return std::nullopt;
		SDL_FillSurfaceRect(canvas, nullptr, 0);
#else
		SDL_Surface * canvas = SDL_CreateRGBSurfaceWithFormat(0, surface->w, surface->h, 32, SDL_PIXELFORMAT_RGBA32);
		if(!canvas)
			return std::nullopt;
		SDL_FillRect(canvas, nullptr, 0);
#endif
		SDL_BlitSurface(surface, nullptr, canvas, nullptr);

		const auto dir = VCMIDirs::get().userCachePath() / "storyteller-assets";
		boost::filesystem::create_directories(dir);
		const auto file = dir / ("frame-" + std::to_string(++exportSerial) + ".png");
		IMG_SavePNG(canvas, TextOperations::filesystemPathToUtf8(file).c_str());

#ifdef VCMI_SDL3
		SDL_DestroySurface(canvas);
#else
		SDL_FreeSurface(canvas);
#endif

		std::ifstream in(file.c_str(), std::ios::binary);
		if(!in)
			return std::nullopt;
		std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		in.close();
		boost::system::error_code ignored;
		boost::filesystem::remove(file, ignored);
		if(bytes.size() < 8)
			return std::nullopt;

		StoryTellerAssetExport::PngBytes result;
		result.bytes = std::move(bytes);
		result.width = surface->w;
		result.height = surface->h;
		return result;
	}
}

std::optional<StoryTellerAssetExport::PngBytes> StoryTellerAssetExport::exportAnimationFrame(
	const std::string & animationId,
	int group,
	int frame,
	const std::string & blitMode,
	std::optional<int> player)
{
	if(!ENGINE || group < 0 || frame < 0)
		return std::nullopt;

	const AnimationPath path = resolveAnimationPath(animationId);
	int canvasWidth = 0;
	int canvasHeight = 0;
	groupCanvas(path, group, canvasWidth, canvasHeight);

	auto animation = ENGINE->renderHandler().loadAnimation(path, parseBlitMode(blitMode));
	if(!animation || animation->size(static_cast<size_t>(group)) <= static_cast<size_t>(frame))
		return std::nullopt;
	auto image = animation->getImage(static_cast<size_t>(frame), static_cast<size_t>(group));
	applyPlayer(image, player);
	return writePng(image, canvasWidth, canvasHeight);
}

std::optional<StoryTellerAssetExport::PngBytes> StoryTellerAssetExport::exportImage(
	const std::string & imageId,
	const std::string & blitMode,
	std::optional<int> player)
{
	if(!ENGINE)
		return std::nullopt;

	// Game loader first: BitmapHandler tries the bare name, then DATA/, then
	// SPRITES/ — exactly how the battlefield background (a bare DATA-lod .BMP)
	// loads in-game. The render-handler prefix checks below never try the bare
	// name and fall back to the 32x32 DEFAULT placeholder for such files.
	if(SDL_Surface * surface = BitmapHandler::loadBitmap(ImagePath::builtin(imageId)))
	{
		auto result = writePngSurface(surface);
#ifdef VCMI_SDL3
		SDL_DestroySurface(surface);
#else
		SDL_FreeSurface(surface);
#endif
		if(result)
			return result;
	}

	ImagePath path = ImagePath::builtin(imageId);
	if(!CResourceHandler::get()->existsResource(path))
	{
		ImagePath data = path.addPrefix("DATA/");
		ImagePath sprites = path.addPrefix("SPRITES/");
		if(CResourceHandler::get()->existsResource(data))
			path = data;
		else if(CResourceHandler::get()->existsResource(sprites))
			path = sprites;
		else
			return std::nullopt;
	}
	auto image = ENGINE->renderHandler().loadImage(path, parseBlitMode(blitMode));
	applyPlayer(image, player);
	return writePng(image, 0, 0);
}

std::optional<std::vector<std::uint8_t>> StoryTellerAssetExport::exportRaw(const std::string & resourceName)
{
	ResourcePath path(resourceName);
	if(!CResourceHandler::get()->existsResource(path))
	{
		AnimationPath animation = resolveAnimationPath(resourceName);
		if(!CResourceHandler::get()->existsResource(animation))
			return std::nullopt;
		path = animation;
	}
	auto loaded = CResourceHandler::get()->load(path)->readAll();
	if(!loaded.first || loaded.second == 0)
		return std::nullopt;
	const auto * begin = reinterpret_cast<const std::uint8_t *>(loaded.first.get());
	return std::vector<std::uint8_t>(begin, begin + loaded.second);
}
