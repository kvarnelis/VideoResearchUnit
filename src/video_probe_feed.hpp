#pragma once

#include "render_service.hpp"
#include "video_probe_math.hpp"
#include <engine/Module.hpp>

struct VideoProbe;

namespace video_probe {

// Advances the Probe's picture independently of how its preview is displayed.
// The render service uses this object's address as the reader identity.
class PictureFeed {
public:
	explicit PictureFeed(rack::engine::Module* probe);
	~PictureFeed();
	PictureFeed(const PictureFeed&) = delete;
	PictureFeed& operator=(const PictureFeed&) = delete;

	void step();
	RenderService::Result frame();

private:
	VideoProbe* module;
	Analyzer analyzer;
	void ingest(const unsigned char* rgba);
};

} // namespace video_probe
