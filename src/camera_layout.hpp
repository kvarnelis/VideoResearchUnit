#pragma once

constexpr float kCameraPanelWidth = 35.56f;
constexpr float kCameraReadout[4] = {3.5f, 22.f, 28.56f, 23.f};
// Sized so every status readout (including NO PERMISSION and HELPER FAILED) fits whole.
constexpr float kCameraStatusTextMm = 3.6f;

#define CAMERA_LAYOUT(X) \
	X(LIGHT, 17.78f, 54.f, "", Camera::STATUS_LIGHT, 0.f) \
	X(SW2, 14.78f, 68.f, "MIRROR|ON|OFF", Camera::MIRROR_PARAM, 0.f) \
	X(SW2, 14.78f, 83.f, "FIT|ON|OFF", Camera::FIT_PARAM, 0.f) \
	X(BUTTON, 9.5f, 99.f, "FREEZE", Camera::FREEZE_PARAM, 0.f) \
	X(JACK, 26.f, 99.f, "GATE", Camera::FREEZE_INPUT, 0.f) \
	X(OUT, 17.78f, 117.f, "BUS", Camera::VIDEO_BUS_OUTPUT, 13.f)
