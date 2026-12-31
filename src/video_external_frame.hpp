#pragma once

#include <memory>
#include <vector>

// External frames (Syphon In). Each receiver claims a frame id and releases it on destruction.
constexpr int kExternalFrameCount = 64;

struct ExternalVideoFrame {
	std::vector<unsigned char> rgba;
	int width = 0;
	int height = 0;
	double timestampSeconds = 0.0;
	bool preserveAspect = false;
	float pixelAspect = 1.f;
};

// Returns 0 when every id is in use.
int videoExternalFrameAllocate();
// Clears the frame and makes its id available again.
void videoExternalFrameRelease(int frameId);
void videoExternalFramePublish(int frameId, const unsigned char* rgba, int width, int height, double timestampSeconds);
void videoExternalFramePublish(int frameId, const unsigned char* rgba, int width, int height, double timestampSeconds, bool preserveAspect, float pixelAspect = 1.f);
// Copies the latest frame into frame, reusing its capacity. False when no frame is held.
bool videoExternalFrameRead(int frameId, ExternalVideoFrame& frame);
// Zero-copy shared read of the latest frame. Returns null when no frame is held.
std::shared_ptr<const ExternalVideoFrame> videoExternalFrameReadShared(int frameId);
void videoExternalFrameClear(int frameId);
// The size of the latest frame, without copying it. False when no frame is held.
bool videoExternalFrameSize(int frameId, int& width, int& height);
